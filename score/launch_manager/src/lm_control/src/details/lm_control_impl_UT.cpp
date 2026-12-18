/********************************************************************************
 * Copyright (c) 2026 Contributors to the Eclipse Foundation
 *
 * See the NOTICE file(s) distributed with this work for additional
 * information regarding copyright ownership.
 *
 * This program and the accompanying materials are made available under the
 * terms of the Apache License Version 2.0 which is available at
 * https://www.apache.org/licenses/LICENSE-2.0
 *
 * SPDX-License-Identifier: Apache-2.0
 ********************************************************************************/

#include "score/mw/lifecycle/details/lm_control_impl.hpp"

#include "score/message_passing/mock/client_connection_mock.h"
#include "score/message_passing/mock/client_factory_mock.h"
#include "score/mw/lifecycle/details/lm_control_protocol.hpp"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <score/stop_token.hpp>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <future>
#include <mutex>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace score::mw::lifecycle::internal
{
namespace
{

using lm_control::Command;
using lm_control::Status;
using State = score::message_passing::IClientConnection::State;
using namespace std::chrono_literals;

/// @brief The Launch Manager's endpoint, seen from the client: a factory whose connections all dispatch to one ClientConnectionMock.
/// @details A started connection takes the state @c start_state (kReady by default, i.e. the server is reachable).
///          The test sends notifications with notify() and closes the connection from the server side with
///          closeByServer(). Replies are set up with EXPECT_CALL(connection, SendWaitReply) and replyWith().
class MockedClientEndpoint
{
  public:
    using State = score::message_passing::IClientConnection::State;

    MockedClientEndpoint()
    {
        using ::testing::_;
        ON_CALL(factory, Create(_, _))
            .WillByDefault([this](
                               const score::message_passing::ServiceProtocolConfig& protocol,
                               const score::message_passing::IClientFactory::ClientConfig&) {
                {
                    std::lock_guard lock{mutex_};
                    endpoint_name_ = std::string{protocol.identifier};
                }
                ++connections_created;
                return score::cpp::pmr::unique_ptr<score::message_passing::IClientConnection>{
                    score::cpp::pmr::make_unique<score::message_passing::ClientConnectionMockFacade>(
                        score::cpp::pmr::get_default_resource(), connection)};
            });
        ON_CALL(connection, Start(_, _))
            .WillByDefault([this](
                               score::message_passing::IClientConnection::StateCallback state_callback,
                               score::message_passing::IClientConnection::NotifyCallback notify_callback) {
                std::lock_guard lock{mutex_};
                state_callback_ = std::move(state_callback);
                notify_callback_ = std::move(notify_callback);
                state = start_state.load();
            });
        ON_CALL(connection, GetState()).WillByDefault([this]() {
            return state.load();
        });
        ON_CALL(connection, Stop()).WillByDefault([this]() {
            state = State::kStopped;
        });
    }

    /// @brief Delivers @p message as a notification from the server, on the calling thread.
    template <class Message>
    void notify(const Message& message)
    {
        notifyBytes(lm_control::bytesOf(message));
    }

    /// @brief Delivers raw bytes as a notification from the server, on the calling thread.
    void notifyBytes(score::cpp::span<const std::uint8_t> bytes)
    {
        score::message_passing::IClientConnection::NotifyCallback* callback{nullptr};
        {
            std::lock_guard lock{mutex_};
            callback = &notify_callback_;
        }
        if (!callback->empty())
        {
            (*callback)(bytes);
        }
    }

    /// @brief The connection that is starting gets connected, like message_passing's background retry does once
    ///        the server listens: the state changes to kReady and the state callback runs, on the calling thread.
    void becomeReady()
    {
        start_state = State::kReady;
        state = State::kReady;
        std::lock_guard lock{mutex_};
        if (!state_callback_.empty())
        {
            state_callback_(State::kReady);
        }
    }

    /// @brief The server closed the connection.
    void closeByServer()
    {
        state = State::kStopped;
    }

    /// @brief Name of the endpoint of the last created connection.
    std::string endpointName() const
    {
        std::lock_guard lock{mutex_};
        return endpoint_name_;
    }

    ::testing::NiceMock<score::message_passing::ClientFactoryMock> factory;
    ::testing::NiceMock<score::message_passing::ClientConnectionMock> connection;
    /// @brief State a connection takes when it is started.
    std::atomic<State> start_state{State::kReady};
    /// @brief Current state of the connection.
    std::atomic<State> state{State::kStopped};
    /// @brief Number of connections created by the factory.
    std::atomic<int> connections_created{0};

  private:
    mutable std::mutex mutex_;
    std::string endpoint_name_;
    score::message_passing::IClientConnection::StateCallback state_callback_;
    score::message_passing::IClientConnection::NotifyCallback notify_callback_;
};


/// @brief Answers the requests of the client like the ControlServer of the Launch Manager would.
class FakeLaunchManager
{
  public:
    explicit FakeLaunchManager(MockedClientEndpoint& endpoint)
    {
        using ::testing::_;
        ON_CALL(endpoint.connection, SendWaitReply(_, _))
            .WillByDefault([this](score::cpp::span<const std::uint8_t> message, score::cpp::span<std::uint8_t> buffer) {
                return handle(message, buffer);
            });
    }

    /// @brief The next @p count requests fail like on a connection the Launch Manager rejected (Linux).
    void reject(int count)
    {
        std::lock_guard lock{mutex_};
        rejections_ = count;
    }

    /// @brief The next @p count requests are answered with kRejected, like on a connection that lost the admission to
    ///        another State Manager connection.
    void rejectWithReply(int count)
    {
        std::lock_guard lock{mutex_};
        rejections_with_reply_ = count;
    }

    /// @brief All requests fail like on a connection the Launch Manager rejected (Linux), until called with false.
    void rejectAll(bool reject_all)
    {
        std::lock_guard lock{mutex_};
        reject_all_ = reject_all;
    }

    void setReply(Command command, const lm_control::Reply& reply)
    {
        std::lock_guard lock{mutex_};
        (command == Command::kActivate ? activate_reply_ : get_active_reply_) = reply;
    }

    /// @brief The next request (of any command) fails with @p error_number.
    void failNext(int error_number)
    {
        std::lock_guard lock{mutex_};
        fail_next_ = error_number;
    }

    std::vector<lm_control::Request> requests() const
    {
        std::lock_guard lock{mutex_};
        return requests_;
    }

    std::size_t count(Command command) const
    {
        std::lock_guard lock{mutex_};
        return static_cast<std::size_t>(
            std::count_if(requests_.begin(), requests_.end(), [command](const lm_control::Request& request) {
                return request.command == command;
            }));
    }

  private:
    score::cpp::expected<score::cpp::span<const std::uint8_t>, score::os::Error> handle(
        score::cpp::span<const std::uint8_t> message,
        score::cpp::span<std::uint8_t> buffer)
    {
        const auto request = lm_control::messageFrom<lm_control::Request>(message);
        if (!request.has_value())
        {
            return score::cpp::make_unexpected(score::os::Error::createFromErrno(EPROTO));
        }

        lm_control::Reply reply{};
        {
            std::lock_guard lock{mutex_};
            requests_.push_back(request.value());
            if (reject_all_ || (rejections_ > 0))
            {
                rejections_ = std::max(0, rejections_ - 1);
                return score::cpp::make_unexpected(score::os::Error::createFromErrno(ECONNRESET));
            }
            if (rejections_with_reply_ > 0)
            {
                --rejections_with_reply_;
                reply = lm_control::makeReply(Status::kRejected);
            }
            else if (fail_next_.has_value())
            {
                const int error_number = fail_next_.value();
                fail_next_.reset();
                return score::cpp::make_unexpected(score::os::Error::createFromErrno(error_number));
            }
            else
            {
                reply = (request->command == Command::kActivate) ? activate_reply_ : get_active_reply_;
            }
        }
        const auto bytes = lm_control::bytesOf(reply);
        std::copy(bytes.begin(), bytes.end(), buffer.begin());
        return score::cpp::span<const std::uint8_t>{buffer.data(), bytes.size()};
    }

    mutable std::mutex mutex_;
    int rejections_{0};
    int rejections_with_reply_{0};
    bool reject_all_{false};
    lm_control::Reply activate_reply_{lm_control::makeReply(Status::kOk)};
    lm_control::Reply get_active_reply_{lm_control::makeReply(Status::kOk)};
    std::optional<int> fail_next_;
    std::vector<lm_control::Request> requests_;
};

lm_control::ActivationResult activationResult(RunTargetActivationSource source, std::string_view run_target)
{
    return lm_control::ActivationResult{source, lm_control::toWire(run_target)};
}

class LmControlImplTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        RecordProperty("TestType", "interface-test");
        RecordProperty("DerivationTechnique", "explorative-testing");
    }

    MockedClientEndpoint endpoint_;
    FakeLaunchManager launch_manager_{endpoint_};
    LmControlImpl lm_control_{std::string{lm_control::kEndpoint}, &endpoint_.factory};
};

TEST_F(LmControlImplTest, DoesNotConnectOnConstruction)
{
    RecordProperty("Description", "Creating the instance does not connect to the Launch Manager.");

    EXPECT_EQ(endpoint_.connections_created, 0);
}

TEST_F(LmControlImplTest, WaitForConnectionProbesTheConnection)
{
    RecordProperty(
        "Description", "wait_for_connection() connects to lm/lm_control and proves the admission with kGetActive.");

    ASSERT_TRUE(lm_control_.wait_for_connection(100ms, {}).has_value());

    EXPECT_EQ(endpoint_.endpointName(), "lm/lm_control");
    EXPECT_EQ(launch_manager_.count(Command::kGetActive), 1U);

    // Connected already: no second probe.
    ASSERT_TRUE(lm_control_.wait_for_connection(100ms, {}).has_value());
    EXPECT_EQ(launch_manager_.count(Command::kGetActive), 1U);
    EXPECT_EQ(endpoint_.connections_created, 1);
}

TEST_F(LmControlImplTest, ReconnectsWhileRejected)
{
    RecordProperty(
        "Description",
        "While the Launch Manager rejects the connection (e.g. it does not know the process yet), the client "
        "connects again.");

    launch_manager_.reject(3);

    ASSERT_TRUE(lm_control_.wait_for_connection(1s, {}).has_value());
    EXPECT_EQ(launch_manager_.count(Command::kGetActive), 4U);
    EXPECT_EQ(endpoint_.connections_created, 4);
}

TEST_F(LmControlImplTest, RejectedProbeIsNotAdmitted)
{
    RecordProperty(
        "Description",
        "A probe answered with kRejected (another State Manager connection was admitted first) does not count as "
        "admitted: the connection is closed and wait_for_connection() connects again.");

    launch_manager_.rejectWithReply(2);

    ASSERT_TRUE(lm_control_.wait_for_connection(1s, {}).has_value());
    EXPECT_EQ(launch_manager_.count(Command::kGetActive), 3U);
    EXPECT_EQ(endpoint_.connections_created, 3);
}

TEST_F(LmControlImplTest, RejectedRequestDropsTheConnection)
{
    RecordProperty(
        "Description", "A request answered with kRejected returns kCommunicationError and drops the connection.");

    ASSERT_TRUE(lm_control_.wait_for_connection(100ms, {}).has_value());
    launch_manager_.rejectWithReply(1);

    const auto failed = lm_control_.activate_run_target(RunTargetName{"Startup"}, ActivationType::Queued);
    ASSERT_FALSE(failed.has_value());
    EXPECT_EQ(failed.error(), ExecErrc::kCommunicationError);

    // The connection was dropped: the next request connects again.
    EXPECT_TRUE(lm_control_.activate_run_target(RunTargetName{"Startup"}, ActivationType::Queued).has_value());
    EXPECT_EQ(endpoint_.connections_created, 2);
}

TEST_F(LmControlImplTest, RequestsTryToConnectOnce)
{
    RecordProperty(
        "Description",
        "Without a connection, a request makes one connection attempt; if it is rejected, the request fails with "
        "kCommunicationError and nothing is sent.");

    launch_manager_.reject(1);

    const auto failed = lm_control_.activate_run_target(RunTargetName{"Startup"}, ActivationType::Queued);
    ASSERT_FALSE(failed.has_value());
    EXPECT_EQ(failed.error(), ExecErrc::kCommunicationError);
    EXPECT_EQ(endpoint_.connections_created, 1);
    EXPECT_EQ(launch_manager_.count(Command::kGetActive), 1U);
    EXPECT_EQ(launch_manager_.count(Command::kActivate), 0U);

    EXPECT_TRUE(lm_control_.activate_run_target(RunTargetName{"Startup"}, ActivationType::Queued).has_value());
    EXPECT_EQ(endpoint_.connections_created, 2);
}

TEST_F(LmControlImplTest, WaitForConnectionEndsAtTheTimeoutWhenRejected)
{
    RecordProperty("Description", "wait_for_connection() fails at its timeout while the connection is rejected.");

    launch_manager_.rejectAll(true);

    const auto start = std::chrono::steady_clock::now();
    const auto result = lm_control_.wait_for_connection(50ms, {});

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), ExecErrc::kCommunicationError);
    EXPECT_GE(std::chrono::steady_clock::now() - start, 50ms);
    EXPECT_LT(std::chrono::steady_clock::now() - start, 5s);
}

TEST_F(LmControlImplTest, WaitForConnectionEndsAtTheTimeoutOrOnStop)
{
    RecordProperty(
        "Description",
        "Without a Launch Manager, wait_for_connection() waits for the connection that is still connecting until the "
        "timeout or a stop request, and keeps it for the next attempt.");

    endpoint_.start_state = State::kStarting;

    const auto start = std::chrono::steady_clock::now();
    const auto timed_out = lm_control_.wait_for_connection(50ms, {});
    ASSERT_FALSE(timed_out.has_value());
    EXPECT_EQ(timed_out.error(), ExecErrc::kCommunicationError);
    EXPECT_GE(std::chrono::steady_clock::now() - start, 50ms);
    EXPECT_EQ(endpoint_.connections_created, 1);

    score::cpp::stop_source stop_source;
    std::thread stopper{[&stop_source]() {
        std::this_thread::sleep_for(50ms);
        stop_source.request_stop();
    }};
    const auto stop_start = std::chrono::steady_clock::now();
    const auto stopped = lm_control_.wait_for_connection(60s, stop_source.get_token());
    stopper.join();
    ASSERT_FALSE(stopped.has_value());
    EXPECT_EQ(stopped.error(), ExecErrc::kCommunicationError);
    EXPECT_LT(std::chrono::steady_clock::now() - stop_start, 30s);
    EXPECT_EQ(endpoint_.connections_created, 1);
}

TEST_F(LmControlImplTest, WaitForConnectionWithTheLargestTimeoutWaitsUntilStopped)
{
    RecordProperty(
        "Description",
        "A timeout of milliseconds::max() does not overflow the deadline: wait_for_connection() keeps trying until "
        "a stop is requested, and connects at once if admitted.");

    launch_manager_.rejectAll(true);
    score::cpp::stop_source stop_source;
    std::thread stopper{[&stop_source]() {
        std::this_thread::sleep_for(100ms);
        stop_source.request_stop();
    }};

    const auto start = std::chrono::steady_clock::now();
    const auto stopped = lm_control_.wait_for_connection(std::chrono::milliseconds::max(), stop_source.get_token());
    stopper.join();

    ASSERT_FALSE(stopped.has_value());
    EXPECT_GE(std::chrono::steady_clock::now() - start, 100ms);
    EXPECT_GT(launch_manager_.count(Command::kGetActive), 1U);

    launch_manager_.rejectAll(false);
    EXPECT_TRUE(lm_control_.wait_for_connection(std::chrono::milliseconds::max(), {}).has_value());
}

TEST_F(LmControlImplTest, WaitForConnectionConnectsOnceTheLaunchManagerListens)
{
    RecordProperty("Description", "wait_for_connection() connects once the endpoint of the Launch Manager exists.");

    endpoint_.start_state = State::kStarting;
    std::thread starter{[this]() {
        std::this_thread::sleep_for(50ms);
        endpoint_.becomeReady();
    }};

    const auto result = lm_control_.wait_for_connection(30s, {});
    starter.join();

    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(endpoint_.connections_created, 1);
}

TEST_F(LmControlImplTest, RequestWaitsForTheConnectionThatIsStillConnecting)
{
    RecordProperty(
        "Description",
        "A request without a connection waits for its connection attempt (up to 500 ms), so a slow connection "
        "under load does not fail the request.");

    endpoint_.start_state = State::kStarting;
    std::thread starter{[this]() {
        std::this_thread::sleep_for(100ms);
        endpoint_.becomeReady();
    }};

    const auto active = lm_control_.get_active_run_target();
    starter.join();

    ASSERT_TRUE(active.has_value());
    EXPECT_EQ(endpoint_.connections_created, 1);
}

TEST_F(LmControlImplTest, RequestsFailWithoutLaunchManager)
{
    RecordProperty("Description", "Requests fail with kCommunicationError while the Launch Manager is not reachable.");

    endpoint_.start_state = State::kStarting;

    const auto start = std::chrono::steady_clock::now();
    const auto activated = lm_control_.activate_run_target(RunTargetName{"Startup"}, ActivationType::Queued);
    ASSERT_FALSE(activated.has_value());
    EXPECT_EQ(activated.error(), ExecErrc::kCommunicationError);
    EXPECT_GE(std::chrono::steady_clock::now() - start, 500ms);

    const auto active = lm_control_.get_active_run_target();
    ASSERT_FALSE(active.has_value());
    EXPECT_EQ(active.error(), ExecErrc::kCommunicationError);
}

TEST_F(LmControlImplTest, ActivateConnectsLazilyAndSendsNameAndType)
{
    RecordProperty(
        "Description", "activate_run_target() connects on first use and sends the Run Target and the activation type.");

    ASSERT_TRUE(lm_control_.activate_run_target(RunTargetName{"Startup"}, ActivationType::Queued).has_value());
    ASSERT_TRUE(lm_control_.activate_run_target(RunTargetName{"Running"}, ActivationType::Forced).has_value());

    const auto requests = launch_manager_.requests();
    ASSERT_EQ(requests.size(), 3U);
    EXPECT_EQ(requests[0].command, Command::kGetActive);
    EXPECT_EQ(requests[1].command, Command::kActivate);
    EXPECT_EQ(requests[1].activation_type, ActivationType::Queued);
    EXPECT_EQ(lm_control::fromWire(requests[1].run_target), RunTargetName{"Startup"});
    EXPECT_EQ(requests[2].command, Command::kActivate);
    EXPECT_EQ(requests[2].activation_type, ActivationType::Forced);
    EXPECT_EQ(lm_control::fromWire(requests[2].run_target), RunTargetName{"Running"});
}

TEST_F(LmControlImplTest, ActivateRejectionCarriesTheError)
{
    RecordProperty("Description", "A rejected activation returns the error code of the Launch Manager.");

    launch_manager_.setReply(Command::kActivate, lm_control::makeFailure(ExecErrc::kRequestQueueIsFull));

    const auto result = lm_control_.activate_run_target(RunTargetName{"Startup"}, ActivationType::Queued);

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), ExecErrc::kRequestQueueIsFull);
}

TEST_F(LmControlImplTest, TransportErrorReturnsCommunicationErrorAndReconnects)
{
    RecordProperty(
        "Description", "A failed request returns kCommunicationError; the next request connects and says hello again.");

    ASSERT_TRUE(lm_control_.wait_for_connection(100ms, {}).has_value());
    launch_manager_.failNext(EPIPE);

    const auto failed = lm_control_.activate_run_target(RunTargetName{"Startup"}, ActivationType::Queued);
    ASSERT_FALSE(failed.has_value());
    EXPECT_EQ(failed.error(), ExecErrc::kCommunicationError);

    EXPECT_TRUE(lm_control_.activate_run_target(RunTargetName{"Startup"}, ActivationType::Queued).has_value());
    EXPECT_EQ(endpoint_.connections_created, 2);
    EXPECT_EQ(launch_manager_.count(Command::kGetActive), 2U);
}

TEST_F(LmControlImplTest, ReconnectsAfterTheLaunchManagerClosedTheConnection)
{
    RecordProperty("Description", "Once the Launch Manager closed the connection, the next request reconnects.");

    ASSERT_TRUE(lm_control_.wait_for_connection(100ms, {}).has_value());
    endpoint_.closeByServer();

    EXPECT_TRUE(lm_control_.get_active_run_target().has_value());
    EXPECT_EQ(endpoint_.connections_created, 2);
    // Two probes and the request.
    EXPECT_EQ(launch_manager_.count(Command::kGetActive), 3U);
}

TEST_F(LmControlImplTest, GetActiveRunTargetReturnsTheName)
{
    RecordProperty("Description", "get_active_run_target() returns the Run Target the Launch Manager reports.");

    lm_control::Reply reply = lm_control::makeReply(Status::kOk);
    reply.run_target = lm_control::toWire("Running");
    launch_manager_.setReply(Command::kGetActive, reply);

    const auto result = lm_control_.get_active_run_target();

    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value(), RunTargetName{"Running"});
}

TEST_F(LmControlImplTest, GetActiveRunTargetCarriesTheError)
{
    RecordProperty(
        "Description",
        "get_active_run_target() returns kActivationInProgress or kShuttingDown as reported by the LM. A failure reply "
        "to the probe still proves the admission.");

    for (const ExecErrc error : {ExecErrc::kActivationInProgress, ExecErrc::kShuttingDown})
    {
        launch_manager_.setReply(Command::kGetActive, lm_control::makeFailure(error));

        const auto result = lm_control_.get_active_run_target();

        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error(), error);
    }
}

TEST_F(LmControlImplTest, RegisterEmptyCallbackIsRejected)
{
    RecordProperty("Description", "An empty callback is rejected with kInvalidArguments, without connecting.");

    const auto result = lm_control_.register_run_target_activation_callback({});

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), ExecErrc::kInvalidArguments);
    EXPECT_EQ(endpoint_.connections_created, 0);
}

TEST_F(LmControlImplTest, RegisterOnlyStoresTheCallback)
{
    RecordProperty(
        "Description",
        "register_run_target_activation_callback() does not connect; results arrive once wait_for_connection() "
        "connected.");

    std::vector<RunTargetName> results;
    ASSERT_TRUE(lm_control_
                    .register_run_target_activation_callback(
                        [&results](RunTargetActivationSource, RunTargetName run_target) {
                            results.push_back(run_target);
                        })
                    .has_value());
    EXPECT_EQ(endpoint_.connections_created, 0);

    ASSERT_TRUE(lm_control_.wait_for_connection(100ms, {}).has_value());
    endpoint_.notify(activationResult(RunTargetActivationSource::kInitialActivation, "Startup"));

    ASSERT_EQ(results.size(), 1U);
    EXPECT_EQ(results[0], RunTargetName{"Startup"});
}

TEST_F(LmControlImplTest, ActivationResultInvokesTheCallback)
{
    RecordProperty("Description", "An activation result passes its source and Run Target to the callback.");

    std::vector<std::pair<RunTargetActivationSource, RunTargetName>> results;
    ASSERT_TRUE(lm_control_
                    .register_run_target_activation_callback(
                        [&results](RunTargetActivationSource source, RunTargetName run_target) {
                            results.emplace_back(source, run_target);
                        })
                    .has_value());

    ASSERT_TRUE(lm_control_.wait_for_connection(100ms, {}).has_value());
    endpoint_.notify(activationResult(RunTargetActivationSource::kInitialActivation, "Startup"));
    endpoint_.notify(activationResult(RunTargetActivationSource::kRecoveryAction, "Recovery"));

    ASSERT_EQ(results.size(), 2U);
    EXPECT_EQ(results[0].first, RunTargetActivationSource::kInitialActivation);
    EXPECT_EQ(results[0].second, RunTargetName{"Startup"});
    EXPECT_EQ(results[1].first, RunTargetActivationSource::kRecoveryAction);
    EXPECT_EQ(results[1].second, RunTargetName{"Recovery"});
}

TEST_F(LmControlImplTest, ActivationResultWithoutCallbackOrMalformedIsDropped)
{
    RecordProperty("Description", "Results without a callback and malformed notifications are dropped safely.");

    ASSERT_TRUE(lm_control_.wait_for_connection(100ms, {}).has_value());
    endpoint_.notify(activationResult(RunTargetActivationSource::kInitialActivation, "Startup"));

    int calls{0};
    ASSERT_TRUE(lm_control_
                    .register_run_target_activation_callback([&calls](auto, auto) {
                        ++calls;
                    })
                    .has_value());
    const std::uint8_t garbage[3]{1U, 2U, 3U};
    endpoint_.notifyBytes(score::cpp::span<const std::uint8_t>{garbage, sizeof(garbage)});

    EXPECT_EQ(calls, 0);
}

TEST_F(LmControlImplTest, ThrowingCallbackIsContained)
{
    RecordProperty("Description", "Exceptions thrown by the callback are caught and do not stop later results.");

    int calls{0};
    ASSERT_TRUE(lm_control_
                    .register_run_target_activation_callback([&calls](auto, auto) {
                        ++calls;
                        if (calls == 1)
                        {
                            throw std::runtime_error{"boom"};
                        }
                        throw 42;
                    })
                    .has_value());

    ASSERT_TRUE(lm_control_.wait_for_connection(100ms, {}).has_value());
    EXPECT_NO_THROW(endpoint_.notify(activationResult(RunTargetActivationSource::kInitialActivation, "Startup")));
    EXPECT_NO_THROW(endpoint_.notify(activationResult(RunTargetActivationSource::kStateManagerRequest, "Running")));
    EXPECT_EQ(calls, 2);
}

TEST_F(LmControlImplTest, RequestsFromInsideTheCallbackFail)
{
    RecordProperty(
        "Description",
        "Requests from inside the callback fail with kCommunicationError without sending anything; "
        "re-registering from inside the callback works.");

    std::vector<ExecErrc> errors;
    bool reregistered{false};
    int second_callback_calls{0};
    ASSERT_TRUE(lm_control_
                    .register_run_target_activation_callback([&](auto, auto) {
                        const auto activated =
                            lm_control_.activate_run_target(RunTargetName{"Running"}, ActivationType::Queued);
                        errors.push_back(static_cast<ExecErrc>(*activated.error()));
                        errors.push_back(static_cast<ExecErrc>(*lm_control_.get_active_run_target().error()));
                        errors.push_back(static_cast<ExecErrc>(*lm_control_.wait_for_connection(10ms, {}).error()));
                        reregistered =
                            lm_control_
                                .register_run_target_activation_callback([&second_callback_calls](auto, auto) {
                                    ++second_callback_calls;
                                })
                                .has_value();
                    })
                    .has_value());
    ASSERT_TRUE(lm_control_.wait_for_connection(100ms, {}).has_value());
    const auto requests_before = launch_manager_.requests().size();

    endpoint_.notify(activationResult(RunTargetActivationSource::kInitialActivation, "Startup"));

    EXPECT_EQ(
        errors,
        (std::vector<ExecErrc>{
            ExecErrc::kCommunicationError, ExecErrc::kCommunicationError, ExecErrc::kCommunicationError}));
    EXPECT_TRUE(reregistered);
    EXPECT_EQ(launch_manager_.requests().size(), requests_before);

    endpoint_.notify(activationResult(RunTargetActivationSource::kStateManagerRequest, "Running"));
    EXPECT_EQ(second_callback_calls, 1);
}

TEST_F(LmControlImplTest, LatestRegisteredCallbackWins)
{
    RecordProperty("Description", "A second registration replaces the first callback.");

    int first{0};
    int second{0};
    ASSERT_TRUE(lm_control_
                    .register_run_target_activation_callback([&first](auto, auto) {
                        ++first;
                    })
                    .has_value());
    ASSERT_TRUE(lm_control_
                    .register_run_target_activation_callback([&second](auto, auto) {
                        ++second;
                    })
                    .has_value());

    ASSERT_TRUE(lm_control_.wait_for_connection(100ms, {}).has_value());
    endpoint_.notify(activationResult(RunTargetActivationSource::kInitialActivation, "Startup"));

    EXPECT_EQ(first, 0);
    EXPECT_EQ(second, 1);
}

TEST_F(LmControlImplTest, ConcurrentRequestsConnectOnce)
{
    RecordProperty("Description", "Requests from several threads share one connection and one hello.");

    std::vector<std::thread> threads;
    std::atomic<int> succeeded{0};
    for (int i = 0; i < 8; ++i)
    {
        threads.emplace_back([this, &succeeded]() {
            if (lm_control_.activate_run_target(RunTargetName{"Startup"}, ActivationType::Queued).has_value())
            {
                ++succeeded;
            }
        });
    }
    for (auto& thread : threads)
    {
        thread.join();
    }

    EXPECT_EQ(succeeded, 8);
    EXPECT_EQ(endpoint_.connections_created, 1);
    EXPECT_EQ(launch_manager_.count(Command::kGetActive), 1U);
}

TEST(LmControlProtocolTest, RunTargetNamesAreTruncatedAndNullTerminated)
{
    RecordProperty("TestType", "interface-test");
    RecordProperty("DerivationTechnique", "boundary-values");
    RecordProperty("Description", "toWire() truncates to kMaxRunTargetNameLength and always null-terminates.");

    const std::string long_name(kMaxRunTargetNameLength + 10U, 'x');
    const auto wire = lm_control::toWire(long_name);
    EXPECT_EQ(wire.back(), '\0');
    EXPECT_EQ(
        lm_control::fromWire(wire).as_string_view(), std::string_view(long_name).substr(0, kMaxRunTargetNameLength));

    lm_control::WireRunTarget unterminated{};
    unterminated.fill('y');
    EXPECT_EQ(lm_control::fromWire(unterminated).as_string_view().size(), kMaxRunTargetNameLength);

    EXPECT_EQ(lm_control::fromWire(lm_control::toWire("")).as_string_view(), "");
}

// ---------------------------------------------------------------------------
// RunTargetActivationSource stringification
// ---------------------------------------------------------------------------

TEST(RunTargetActivationSourceUT, StreamInsertionRendersEachSourceAsItsName)
{
    RecordProperty("Description", "operator<< renders every RunTargetActivationSource value as its enumerator name.");

    auto to_string = [](RunTargetActivationSource source) {
        std::ostringstream oss;
        oss << source;
        return oss.str();
    };

    EXPECT_EQ(to_string(RunTargetActivationSource::kInitialActivation), "kInitialActivation");
    EXPECT_EQ(to_string(RunTargetActivationSource::kStateManagerRequest), "kStateManagerRequest");
    EXPECT_EQ(to_string(RunTargetActivationSource::kRecoveryAction), "kRecoveryAction");
}

TEST(RunTargetActivationSourceUT, StreamInsertionRendersUnknownSourceAsNumericValue)
{
    RecordProperty(
        "Description", "operator<< falls back to the numeric value for an out-of-range RunTargetActivationSource.");

    std::ostringstream oss;
    oss << static_cast<RunTargetActivationSource>(99U);
    EXPECT_EQ(oss.str(), "99");
}

// ---------------------------------------------------------------------------
// ActivationType stringification
// ---------------------------------------------------------------------------

TEST(ActivationTypeUT, ToStringReturnsTheNameOfEachActivationType)
{
    RecordProperty("Description", "to_string returns the enumerator name of every ActivationType value.");

    EXPECT_EQ(to_string(ActivationType::Queued), "Queued");
    EXPECT_EQ(to_string(ActivationType::Forced), "Forced");
}

TEST(ActivationTypeUT, ToStringReturnsUnknownForAnOutOfRangeValue)
{
    RecordProperty("Description", "to_string returns \"Unknown\" for an out-of-range ActivationType value.");

    EXPECT_EQ(to_string(static_cast<ActivationType>(99U)), "Unknown");
}

}  // namespace
}  // namespace score::mw::lifecycle::internal
