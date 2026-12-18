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

#include "score/mw/launch_manager/control/control_server.hpp"

#include "score/message_passing/client_factory.h"
#include "score/message_passing/mock/server_connection_mock.h"
#include "score/message_passing/mock/server_factory_mock.h"
#include "score/message_passing/mock/server_mock.h"
#include "score/message_passing/server_factory.h"
#include "score/mw/launch_manager/common/client_identities.hpp"
#include "score/mw/launch_manager/common/identifier_hash.hpp"
#include "score/mw/launch_manager/process_group_manager/irun_target_control.hpp"
#include "score/mw/lifecycle/details/lm_control_impl.hpp"
#include "score/mw/lifecycle/details/lm_control_protocol.hpp"

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <unistd.h>

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace score::mw::lifecycle::internal
{
namespace
{

using lm_control::Command;
using lm_control::Status;
using ::testing::_;
using namespace std::chrono_literals;

const IdentifierHash kStateManager{"control_server_ut_state_manager"};
const IdentifierHash kOtherComponent{"control_server_ut_other_component"};
const IdentifierHash kStartup{"control_server_ut_Startup"};
const IdentifierHash kRunning{"control_server_ut_Running"};

constexpr pid_t kStateManagerPid{100};
constexpr pid_t kSecondStateManagerPid{101};
constexpr pid_t kOtherPid{200};
constexpr pid_t kUntrackedPid{300};

/// @brief Identifies processes from a map the test fills.
class FakeIdentities final : public IClientIdentities
{
  public:
    std::optional<IdentifierHash> identify(pid_t pid) const override
    {
        std::lock_guard lock{mutex_};
        const auto it = components_.find(pid);
        if (it == components_.end())
        {
            return std::nullopt;
        }
        return it->second;
    }

    void track(pid_t pid, IdentifierHash component)
    {
        std::lock_guard lock{mutex_};
        components_.insert_or_assign(pid, component);
    }

  private:
    mutable std::mutex mutex_;
    std::map<pid_t, IdentifierHash> components_;
};

/// @brief Records requested Run Targets and lets the test settle activations.
class FakeRunTargets final : public IRunTargetControl
{
  public:
    score::Result<IdentifierHash> getActiveRunTarget() const noexcept override
    {
        std::lock_guard lock{mutex_};
        if (active_error_.has_value())
        {
            return score::MakeUnexpected(active_error_.value());
        }
        return active_;
    }

    score::Result<void> setRequestedRunTarget(IdentifierHash run_target, bool force) noexcept override
    {
        std::lock_guard lock{mutex_};
        requests_.emplace_back(run_target, force);
        if (request_error_.has_value())
        {
            return score::MakeUnexpected(request_error_.value());
        }
        return {};
    }

    void registerActiveRunTargetCallback(ActivationCallbackT callback) noexcept override
    {
        std::lock_guard lock{mutex_};
        callback_ = std::move(callback);
    }

    /// @brief An activation settles, like on the main loop.
    void settle(IdentifierHash run_target, RunTargetActivationSource source)
    {
        ActivationCallbackT callback;
        {
            std::lock_guard lock{mutex_};
            callback = callback_;
        }
        ASSERT_TRUE(callback);
        callback(run_target, source);
    }

    std::vector<std::pair<IdentifierHash, bool>> requests() const
    {
        std::lock_guard lock{mutex_};
        return requests_;
    }

    void setActive(IdentifierHash active)
    {
        std::lock_guard lock{mutex_};
        active_ = active;
        active_error_.reset();
    }

    void setActiveError(ExecErrc error)
    {
        std::lock_guard lock{mutex_};
        active_error_ = error;
    }

    void setRequestError(ExecErrc error)
    {
        std::lock_guard lock{mutex_};
        request_error_ = error;
    }

  private:
    mutable std::mutex mutex_;
    IdentifierHash active_{kStartup};
    std::optional<ExecErrc> active_error_;
    std::optional<ExecErrc> request_error_;
    std::vector<std::pair<IdentifierHash, bool>> requests_;
    ActivationCallbackT callback_;
};

/// @brief One connection to a MockedServerEndpoint. Records the replies and notifications sent to it.
class MockedServerConnection
{
  public:
    explicit MockedServerConnection(pid_t pid) : identity{pid, 0, 0}
    {
        using ::testing::_;
        ON_CALL(mock, GetClientIdentity()).WillByDefault(::testing::ReturnRef(identity));
        ON_CALL(mock, GetUserData()).WillByDefault(::testing::ReturnRef(user_data));
        ON_CALL(mock, Reply(_))
            .WillByDefault(
                [this](score::cpp::span<const std::uint8_t> message) -> score::cpp::expected_blank<score::os::Error> {
                    std::lock_guard lock{mutex_};
                    replies_.emplace_back(message.begin(), message.end());
                    return {};
                });
        ON_CALL(mock, Notify(_))
            .WillByDefault(
                [this](score::cpp::span<const std::uint8_t> message) -> score::cpp::expected_blank<score::os::Error> {
                    std::lock_guard lock{mutex_};
                    notifications_.emplace_back(message.begin(), message.end());
                    return {};
                });
    }

    /// @brief The last reply, or std::nullopt if there is none or it has another size.
    template <class Reply>
    std::optional<Reply> lastReply() const
    {
        std::lock_guard lock{mutex_};
        if (replies_.empty())
        {
            return std::nullopt;
        }
        return lm_control::messageFrom<Reply>(replies_.back());
    }

    /// @brief All notifications of type @p Message, in the order they were sent.
    template <class Message>
    std::vector<Message> notifications() const
    {
        std::lock_guard lock{mutex_};
        std::vector<Message> result;
        for (const auto& bytes : notifications_)
        {
            const auto message = lm_control::messageFrom<Message>(bytes);
            if (message.has_value())
            {
                result.push_back(message.value());
            }
        }
        return result;
    }

    std::size_t replyCount() const
    {
        std::lock_guard lock{mutex_};
        return replies_.size();
    }

    ::testing::NiceMock<score::message_passing::ServerConnectionMock> mock;
    score::message_passing::ClientIdentity identity;
    score::message_passing::UserData user_data{static_cast<void*>(nullptr)};

  private:
    mutable std::mutex mutex_;
    std::vector<std::vector<std::uint8_t>> replies_;
    std::vector<std::vector<std::uint8_t>> notifications_;
};

/// @brief Hands the server to the class under test and dispatches to a ServerMock owned by the test.
class ServerMockFacade final : public score::message_passing::IServer
{
  public:
    explicit ServerMockFacade(score::message_passing::ServerMock& server) : server_{server}
    {
    }

    score::cpp::expected_blank<score::os::Error> StartListening(
        score::message_passing::ConnectCallback connect_callback,
        score::message_passing::DisconnectCallback disconnect_callback,
        score::message_passing::MessageCallback sent_callback,
        score::message_passing::MessageCallback sent_with_reply_callback) noexcept override
    {
        return server_.StartListening(
            std::move(connect_callback),
            std::move(disconnect_callback),
            std::move(sent_callback),
            std::move(sent_with_reply_callback));
    }

    void StopListening() noexcept override
    {
        server_.StopListening();
    }

  private:
    score::message_passing::ServerMock& server_;
};

/// @brief The server side of an endpoint: a factory creating a server that dispatches to a ServerMock.
/// @details The callbacks passed to StartListening() are kept, so the test can drive the server under test with
///          connect(), request() and disconnect(), like the engine thread would.
class MockedServerEndpoint
{
  public:
    MockedServerEndpoint()
    {
        using ::testing::_;
        ON_CALL(factory, Create(_, _))
            .WillByDefault([this](
                               const score::message_passing::ServiceProtocolConfig& protocol,
                               const score::message_passing::IServerFactory::ServerConfig&) {
                endpoint_name = std::string{protocol.identifier};
                return score::cpp::pmr::unique_ptr<score::message_passing::IServer>{
                    score::cpp::pmr::make_unique<ServerMockFacade>(score::cpp::pmr::get_default_resource(), server)};
            });
        ON_CALL(server, StartListening(_, _, _, _))
            .WillByDefault(
                [this](
                    score::message_passing::ConnectCallback connect_callback,
                    score::message_passing::DisconnectCallback disconnect_callback,
                    score::message_passing::MessageCallback,
                    score::message_passing::MessageCallback request_callback)
                    -> score::cpp::expected_blank<score::os::Error> {
                    connect_ = std::move(connect_callback);
                    disconnect_ = std::move(disconnect_callback);
                    request_ = std::move(request_callback);
                    return {};
                });
    }

    /// @brief A client connects. Returns false if the server refused the connection.
    bool connect(MockedServerConnection& connection)
    {
        auto user_data = connect_(connection.mock);
        if (!user_data.has_value())
        {
            return false;
        }
        connection.user_data = std::move(user_data).value();
        return true;
    }

    /// @brief The client sends a request.
    template <class Message>
    score::cpp::expected_blank<score::os::Error> request(MockedServerConnection& connection, const Message& message)
    {
        return request_(connection.mock, lm_control::bytesOf(message));
    }

    /// @brief The client sends raw bytes as a request.
    score::cpp::expected_blank<score::os::Error> requestBytes(
        MockedServerConnection& connection,
        score::cpp::span<const std::uint8_t> bytes)
    {
        return request_(connection.mock, bytes);
    }

    /// @brief The connection is closed.
    void disconnect(MockedServerConnection& connection)
    {
        if (!disconnect_.empty())
        {
            disconnect_(connection.mock);
        }
    }

    ::testing::NiceMock<score::message_passing::ServerFactoryMock> factory;
    ::testing::NiceMock<score::message_passing::ServerMock> server;
    std::string endpoint_name;

  private:
    score::message_passing::ConnectCallback connect_;
    score::message_passing::DisconnectCallback disconnect_;
    score::message_passing::MessageCallback request_;
};

lm_control::Request request(Command command)
{
    return lm_control::Request{command, ActivationType::Queued, lm_control::WireRunTarget{}};
}

lm_control::Request activate(std::string_view run_target, ActivationType type)
{
    return lm_control::Request{Command::kActivate, type, lm_control::toWire(run_target)};
}

// ---------------------------------------------------------------------------
// With mocks: the test plays the engine thread.
// ---------------------------------------------------------------------------

class ControlServerTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        RecordProperty("TestType", "interface-test");
        RecordProperty("DerivationTechnique", "explorative-testing");

        identities_.track(kStateManagerPid, kStateManager);
        identities_.track(kSecondStateManagerPid, kStateManager);
        identities_.track(kOtherPid, kOtherComponent);
        ASSERT_TRUE(server_.startListening());
    }

    /// @brief Connects @p connection and admits it with a first request, like the client's probe.
    void admit(MockedServerConnection& connection)
    {
        ASSERT_TRUE(endpoint_.connect(connection));
        ASSERT_TRUE(endpoint_.request(connection, request(Command::kGetActive)).has_value());
        const auto reply = connection.lastReply<lm_control::Reply>();
        ASSERT_TRUE(reply.has_value());
        ASSERT_EQ(reply->status, Status::kOk);
    }

    /// @brief Sends @p message and returns the reply.
    template <class Message>
    std::optional<lm_control::Reply> send(MockedServerConnection& connection, const Message& message)
    {
        const auto result = endpoint_.request(connection, message);
        EXPECT_TRUE(result.has_value());
        return connection.lastReply<lm_control::Reply>();
    }

    MockedServerEndpoint endpoint_;
    FakeIdentities identities_;
    FakeRunTargets run_targets_;
    ControlServer server_{endpoint_.factory, identities_, run_targets_, {kStateManager}};
};

TEST_F(ControlServerTest, ListensOnTheLmControlEndpoint)
{
    RecordProperty("Description", "The server listens on lm/lm_control.");

    EXPECT_EQ(endpoint_.endpoint_name, "lm/lm_control");
}

TEST_F(ControlServerTest, StartListeningFailsIfTheEndpointCannotBeCreated)
{
    RecordProperty("Description", "startListening() returns false if the endpoint cannot be created.");

    MockedServerEndpoint endpoint;
    ON_CALL(endpoint.server, StartListening(_, _, _, _))
        .WillByDefault(::testing::Return(score::cpp::make_unexpected(score::os::Error::createFromErrno(EADDRINUSE))));
    ControlServer server{endpoint.factory, identities_, run_targets_, {kStateManager}};

    EXPECT_FALSE(server.startListening());
}

TEST_F(ControlServerTest, OnlyTheStateManagerCanConnect)
{
    RecordProperty(
        "Description",
        "An untracked pid and another component are rejected when they connect; the State Manager is accepted.");

    MockedServerConnection untracked{kUntrackedPid};
    EXPECT_FALSE(endpoint_.connect(untracked));

    // Tracked later: a new connection is accepted.
    identities_.track(kUntrackedPid, kStateManager);
    MockedServerConnection tracked{kUntrackedPid};
    admit(tracked);
    endpoint_.disconnect(tracked);

    MockedServerConnection other{kOtherPid};
    EXPECT_FALSE(endpoint_.connect(other));

    MockedServerConnection state_manager{kStateManagerPid};
    admit(state_manager);
    EXPECT_TRUE(run_targets_.requests().empty());
}

TEST_F(ControlServerTest, SecondStateManagerIsRejectedWhileOneIsAdmitted)
{
    RecordProperty(
        "Description",
        "A second State Manager is rejected when it connects; the first one stays admitted and keeps receiving "
        "results.");

    MockedServerConnection first{kStateManagerPid};
    admit(first);

    MockedServerConnection second{kSecondStateManagerPid};
    EXPECT_FALSE(endpoint_.connect(second));

    run_targets_.settle(kRunning, RunTargetActivationSource::kStateManagerRequest);
    EXPECT_EQ(first.notifications<lm_control::ActivationResult>().size(), 1U);
    EXPECT_TRUE(second.notifications<lm_control::ActivationResult>().empty());

    const auto active = send(first, request(Command::kGetActive));
    ASSERT_TRUE(active.has_value());
    EXPECT_EQ(active->status, Status::kOk);
}

TEST_F(ControlServerTest, OfTwoAcceptedConnectionsTheFirstToRequestIsAdmitted)
{
    RecordProperty(
        "Description",
        "If two State Manager connections were accepted before either sent a request, the first request admits its "
        "connection; the request of the other one is answered with kRejected, so the client does not wait forever "
        "(QNX), and fails, which closes the connection (Linux).");

    MockedServerConnection first{kStateManagerPid};
    MockedServerConnection second{kSecondStateManagerPid};
    ASSERT_TRUE(endpoint_.connect(first));
    ASSERT_TRUE(endpoint_.connect(second));

    ASSERT_TRUE(endpoint_.request(second, request(Command::kGetActive)).has_value());
    const auto failed = endpoint_.request(first, request(Command::kGetActive));

    ASSERT_FALSE(failed.has_value());
    EXPECT_EQ(failed.error(), score::os::Error::createFromErrno(EACCES));
    ASSERT_EQ(first.replyCount(), 1U);
    const auto rejected = first.lastReply<lm_control::Reply>();
    ASSERT_TRUE(rejected.has_value());
    EXPECT_EQ(rejected->status, Status::kRejected);

    run_targets_.settle(kRunning, RunTargetActivationSource::kStateManagerRequest);
    EXPECT_TRUE(first.notifications<lm_control::ActivationResult>().empty());
    EXPECT_EQ(second.notifications<lm_control::ActivationResult>().size(), 1U);
}

TEST_F(ControlServerTest, ActivationIsPassedToTheRunTargets)
{
    RecordProperty(
        "Description", "An activation request is passed on with its activation type; errors come back in the reply.");

    MockedServerConnection connection{kStateManagerPid};
    admit(connection);

    auto reply = send(connection, activate("control_server_ut_Startup", ActivationType::Queued));
    ASSERT_TRUE(reply.has_value());
    EXPECT_EQ(reply->status, Status::kOk);

    reply = send(connection, activate("control_server_ut_Running", ActivationType::Forced));
    ASSERT_TRUE(reply.has_value());
    EXPECT_EQ(reply->status, Status::kOk);

    const auto requests = run_targets_.requests();
    ASSERT_EQ(requests.size(), 2U);
    EXPECT_EQ(requests[0], std::make_pair(kStartup, false));
    EXPECT_EQ(requests[1], std::make_pair(kRunning, true));

    reply = send(connection, activate("control_server_ut_does_not_exist", ActivationType::Queued));
    ASSERT_TRUE(reply.has_value());
    EXPECT_EQ(reply->status, Status::kFailed);
    EXPECT_EQ(reply->error, static_cast<std::int32_t>(ExecErrc::kRunTargetDoesntExist));
    EXPECT_EQ(run_targets_.requests().size(), 2U);

    run_targets_.setRequestError(ExecErrc::kRequestQueueIsFull);
    reply = send(connection, activate("control_server_ut_Startup", ActivationType::Queued));
    ASSERT_TRUE(reply.has_value());
    EXPECT_EQ(reply->status, Status::kFailed);
    EXPECT_EQ(reply->error, static_cast<std::int32_t>(ExecErrc::kRequestQueueIsFull));
}

TEST_F(ControlServerTest, GetActiveReturnsTheRunTargetOrTheError)
{
    RecordProperty("Description", "kGetActive returns the active Run Target, or the error of the Run Targets.");

    MockedServerConnection connection{kStateManagerPid};
    admit(connection);

    run_targets_.setActive(kRunning);
    auto reply = send(connection, request(Command::kGetActive));
    ASSERT_TRUE(reply.has_value());
    EXPECT_EQ(reply->status, Status::kOk);
    EXPECT_EQ(lm_control::fromWire(reply->run_target).as_string_view(), "control_server_ut_Running");

    for (const ExecErrc error : {ExecErrc::kActivationInProgress, ExecErrc::kShuttingDown})
    {
        run_targets_.setActiveError(error);
        reply = send(connection, request(Command::kGetActive));
        ASSERT_TRUE(reply.has_value());
        EXPECT_EQ(reply->status, Status::kFailed);
        EXPECT_EQ(reply->error, static_cast<std::int32_t>(error));
    }
}

TEST_F(ControlServerTest, UnknownCommandOfTheStateManagerFails)
{
    RecordProperty("Description", "An unknown command of the admitted State Manager fails with kInvalidArguments.");

    MockedServerConnection connection{kStateManagerPid};
    admit(connection);

    const auto reply = send(connection, request(static_cast<Command>(99U)));

    ASSERT_TRUE(reply.has_value());
    EXPECT_EQ(reply->status, Status::kFailed);
    EXPECT_EQ(reply->error, static_cast<std::int32_t>(ExecErrc::kInvalidArguments));
}

TEST_F(ControlServerTest, MalformedRequestIsAProtocolError)
{
    RecordProperty(
        "Description",
        "A request of the wrong size is answered with kRejected and fails with EPROTO, which closes the connection.");

    MockedServerConnection connection{kStateManagerPid};
    ASSERT_TRUE(endpoint_.connect(connection));
    const std::uint8_t bytes[3]{1U, 0U, 0U};

    const auto result = endpoint_.requestBytes(connection, score::cpp::span<const std::uint8_t>{bytes, sizeof(bytes)});

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), score::os::Error::createFromErrno(EPROTO));
    ASSERT_EQ(connection.replyCount(), 1U);
    const auto rejected = connection.lastReply<lm_control::Reply>();
    ASSERT_TRUE(rejected.has_value());
    EXPECT_EQ(rejected->status, Status::kRejected);
    EXPECT_TRUE(run_targets_.requests().empty());
}

TEST_F(ControlServerTest, ResultCarriesRunTargetAndSource)
{
    RecordProperty("Description", "A settled activation is sent to the State Manager with Run Target and source.");

    MockedServerConnection connection{kStateManagerPid};
    admit(connection);

    run_targets_.settle(kStartup, RunTargetActivationSource::kInitialActivation);
    run_targets_.settle(kRunning, RunTargetActivationSource::kRecoveryAction);

    const auto results = connection.notifications<lm_control::ActivationResult>();
    ASSERT_EQ(results.size(), 2U);
    EXPECT_EQ(results[0].source, RunTargetActivationSource::kInitialActivation);
    EXPECT_EQ(lm_control::fromWire(results[0].run_target).as_string_view(), "control_server_ut_Startup");
    EXPECT_EQ(results[1].source, RunTargetActivationSource::kRecoveryAction);
    EXPECT_EQ(lm_control::fromWire(results[1].run_target).as_string_view(), "control_server_ut_Running");
}

TEST_F(ControlServerTest, ResultsStopAfterADisconnect)
{
    RecordProperty(
        "Description",
        "Results go only to an admitted connection; after its disconnect, another State Manager is "
        "admitted.");

    MockedServerConnection not_admitted{kStateManagerPid};
    ASSERT_TRUE(endpoint_.connect(not_admitted));
    run_targets_.settle(kStartup, RunTargetActivationSource::kInitialActivation);
    EXPECT_TRUE(not_admitted.notifications<lm_control::ActivationResult>().empty());

    MockedServerConnection first{kStateManagerPid};
    admit(first);
    run_targets_.settle(kStartup, RunTargetActivationSource::kStateManagerRequest);
    EXPECT_EQ(first.notifications<lm_control::ActivationResult>().size(), 1U);

    endpoint_.disconnect(first);
    run_targets_.settle(kRunning, RunTargetActivationSource::kStateManagerRequest);
    EXPECT_EQ(first.notifications<lm_control::ActivationResult>().size(), 1U);

    MockedServerConnection restarted{kSecondStateManagerPid};
    admit(restarted);
    run_targets_.settle(kRunning, RunTargetActivationSource::kStateManagerRequest);
    EXPECT_EQ(restarted.notifications<lm_control::ActivationResult>().size(), 1U);
}

TEST_F(ControlServerTest, StateManagerStaysAdmittedAfterAFailedNotify)
{
    RecordProperty("Description", "A failed notification is logged; the State Manager stays admitted.");

    MockedServerConnection connection{kStateManagerPid};
    admit(connection);
    EXPECT_CALL(connection.mock, Notify(_))
        .WillOnce(::testing::Return(score::cpp::make_unexpected(score::os::Error::createFromErrno(EAGAIN))));

    run_targets_.settle(kStartup, RunTargetActivationSource::kInitialActivation);

    const auto reply = send(connection, request(Command::kGetActive));
    ASSERT_TRUE(reply.has_value());
    EXPECT_EQ(reply->status, Status::kOk);

    MockedServerConnection second{kSecondStateManagerPid};
    EXPECT_FALSE(endpoint_.connect(second));
}

TEST_F(ControlServerTest, DisconnectWaitsForAResultBeingSent)
{
    RecordProperty(
        "Description", "A disconnect of the State Manager waits until a result being sent to it has been sent.");

    MockedServerConnection connection{kStateManagerPid};
    admit(connection);

    std::promise<void> entered;
    std::promise<void> release;
    auto release_future = release.get_future().share();
    EXPECT_CALL(connection.mock, Notify(_))
        .WillOnce(
            [&entered,
             release_future](score::cpp::span<const std::uint8_t>) -> score::cpp::expected_blank<score::os::Error> {
                entered.set_value();
                release_future.wait();
                return {};
            });

    std::thread main_loop{[this]() {
        run_targets_.settle(kStartup, RunTargetActivationSource::kInitialActivation);
    }};
    entered.get_future().wait();

    std::atomic<bool> disconnected{false};
    std::thread engine{[this, &connection, &disconnected]() {
        endpoint_.disconnect(connection);
        disconnected = true;
    }};
    std::this_thread::sleep_for(50ms);
    EXPECT_FALSE(disconnected);

    release.set_value();
    main_loop.join();
    engine.join();
    EXPECT_TRUE(disconnected);
}

// ---------------------------------------------------------------------------
// With a real message_passing endpoint and the real client (LmControlImpl). The test process is the client, so its
// own pid is tracked.
// ---------------------------------------------------------------------------

class ControlServerEndpointTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        RecordProperty("TestType", "interface-test");
        RecordProperty("DerivationTechnique", "explorative-testing");

        // Test runs may share a pid (sandbox PID namespaces) but not the abstract socket namespace.
        endpoint_ = "lm_test/" + std::to_string(::getpid()) + "_" + std::to_string(std::random_device{}()) + "/" +
                    ::testing::UnitTest::GetInstance()->current_test_info()->name();
        server_.emplace(
            server_factory_, identities_, run_targets_, std::vector<IdentifierHash>{kStateManager}, endpoint_);
        ASSERT_TRUE(server_->startListening());
    }

    void TearDown() override
    {
        server_.reset();
    }

    std::unique_ptr<LmControlImpl> client()
    {
        return std::make_unique<LmControlImpl>(endpoint_, &client_factory_);
    }

    FakeIdentities identities_;
    FakeRunTargets run_targets_;
    score::message_passing::ServerFactory server_factory_;
    score::message_passing::ClientFactory client_factory_;
    std::string endpoint_;
    std::optional<ControlServer> server_;
};

TEST_F(ControlServerEndpointTest, AdmitsTheStateManager)
{
    RecordProperty(
        "Description", "The State Manager is admitted; activation requests and results pass in both directions.");

    identities_.track(::getpid(), kStateManager);
    auto lm_control = client();
    std::promise<std::pair<RunTargetActivationSource, RunTargetName>> result;
    ASSERT_TRUE(lm_control
                    ->register_run_target_activation_callback(
                        [&result](RunTargetActivationSource source, RunTargetName run_target) {
                            result.set_value({source, run_target});
                        })
                    .has_value());

    ASSERT_TRUE(lm_control->activate_run_target(RunTargetName{"control_server_ut_Running"}, ActivationType::Forced)
                    .has_value());
    const auto requests = run_targets_.requests();
    ASSERT_EQ(requests.size(), 1U);
    EXPECT_EQ(requests[0], std::make_pair(kRunning, true));

    run_targets_.setActive(kRunning);
    const auto active = lm_control->get_active_run_target();
    ASSERT_TRUE(active.has_value());
    EXPECT_EQ(active.value().as_string_view(), "control_server_ut_Running");

    run_targets_.settle(kRunning, RunTargetActivationSource::kStateManagerRequest);
    auto result_future = result.get_future();
    ASSERT_EQ(result_future.wait_for(5s), std::future_status::ready);
    const auto received = result_future.get();
    EXPECT_EQ(received.first, RunTargetActivationSource::kStateManagerRequest);
    EXPECT_EQ(received.second.as_string_view(), "control_server_ut_Running");
}

TEST_F(ControlServerEndpointTest, ConnectingBeforeTheProcessIsTrackedIsAdmittedOnceTracked)
{
    RecordProperty("Description", "A client that connects before the LM tracks its process is admitted once it does.");

    std::thread launcher{[this]() {
        std::this_thread::sleep_for(50ms);
        identities_.track(::getpid(), kStateManager);
    }};
    auto lm_control = client();

    const auto result = lm_control->wait_for_connection(5s, {});
    launcher.join();

    EXPECT_TRUE(result.has_value());
}

TEST_F(ControlServerEndpointTest, SeveralThreadsConnectingAtOnceAdmitOne)
{
    RecordProperty("Description", "Of several instances connecting at once, exactly one is admitted.");

    identities_.track(::getpid(), kStateManager);
    constexpr int kClients{4};
    std::vector<std::unique_ptr<LmControlImpl>> clients;
    for (int i = 0; i < kClients; ++i)
    {
        clients.push_back(client());
    }

    std::atomic<int> admitted{0};
    std::vector<std::thread> threads;
    for (auto& lm_control : clients)
    {
        threads.emplace_back([&lm_control, &admitted]() {
            if (lm_control->wait_for_connection(2s, {}).has_value())
            {
                ++admitted;
            }
        });
    }
    for (auto& thread : threads)
    {
        thread.join();
    }

    EXPECT_EQ(admitted, 1);
}

TEST_F(ControlServerEndpointTest, UntrackedProcessIsNotAdmitted)
{
    RecordProperty("Description", "A process the LM does not track is not admitted.");

    auto lm_control = client();

    EXPECT_FALSE(lm_control->wait_for_connection(0ms, {}).has_value());
    EXPECT_TRUE(run_targets_.requests().empty());
}

TEST_F(ControlServerEndpointTest, AnotherComponentIsRejected)
{
    RecordProperty("Description", "A process of another component is rejected.");

    identities_.track(::getpid(), kOtherComponent);
    auto lm_control = client();

    EXPECT_FALSE(lm_control->wait_for_connection(100ms, {}).has_value());

    const auto activated =
        lm_control->activate_run_target(RunTargetName{"control_server_ut_Startup"}, ActivationType::Queued);
    ASSERT_FALSE(activated.has_value());
    EXPECT_TRUE(run_targets_.requests().empty());
}

TEST_F(ControlServerEndpointTest, SecondStateManagerIsRejectedUntilTheFirstDisconnects)
{
    RecordProperty("Description", "A second State Manager is rejected until the first one disconnects.");

    identities_.track(::getpid(), kStateManager);
    auto first = client();
    ASSERT_TRUE(first->wait_for_connection(2s, {}).has_value());

    auto second = client();
    EXPECT_FALSE(second->wait_for_connection(100ms, {}).has_value());

    // The server handles the disconnect asynchronously; wait_for_connection() retries until it has.
    first.reset();
    EXPECT_TRUE(second->wait_for_connection(10s, {}).has_value());
}

}  // namespace
}  // namespace score::mw::lifecycle::internal
