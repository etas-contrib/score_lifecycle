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

#include "score/message_passing/service_protocol_config.h"
#include "score/mw/launch_manager/common/log.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <exception>
#include <thread>
#include <utility>

namespace score::mw::lifecycle::internal
{

namespace
{

/// @brief The instance whose activation callback the calling thread is running, or nullptr.
thread_local const LmControlImpl* t_callback_owner{nullptr};

/// @brief Marks the calling thread as running the activation callback of an instance.
class CallbackScope final
{
  public:
    explicit CallbackScope(const LmControlImpl* owner) noexcept : previous_{t_callback_owner}
    {
        t_callback_owner = owner;
    }
    ~CallbackScope() noexcept
    {
        t_callback_owner = previous_;
    }
    CallbackScope(const CallbackScope&) = delete;
    CallbackScope& operator=(const CallbackScope&) = delete;
    CallbackScope(CallbackScope&&) = delete;
    CallbackScope& operator=(CallbackScope&&) = delete;

  private:
    const LmControlImpl* previous_;
};

using score::message_passing::IClientConnection;

/// @brief Only synchronous requests, no client-side queue.
/// @details The first connection attempt runs on the engine thread (sync_first_connect is false). With a synchronous
///          first attempt, message_passing (0.7.0) can set kReady after the engine thread already stopped the
///          connection because the server closed it at once (a rejected connection), and destroying the connection
///          then never returns.
constexpr score::message_passing::IClientFactory::ClientConfig kClientConfig{
    0U,     // max_async_replies
    0U,     // max_queued_sends
    false,  // fully_ordered
    false,  // truly_async
    false,  // sync_first_connect
};

/// @brief Creates the message_passing engine of an instance. It logs warnings and errors only.
std::shared_ptr<score::message_passing::Engine> makeEngine()
{
    using score::message_passing::LogSeverity;
    return std::make_shared<score::message_passing::Engine>(
        score::cpp::pmr::get_default_resource(), [](LogSeverity severity, score::message_passing::LogItems items) {
            if (severity <= LogSeverity::kWarn)
            {
                score::message_passing::GetCerrLogger()(severity, items);
            }
        });
}

/// @brief Longest wait for a state change before the stop token is checked again.
constexpr std::chrono::milliseconds kStopCheckInterval{10};

/// @brief Returns now + @p timeout, saturated at the latest representable time point.
/// @details Adding a large timeout (e.g. milliseconds::max()) to now() directly would overflow the clock's
///          representation (nanoseconds).
std::chrono::steady_clock::time_point deadlineAfter(std::chrono::milliseconds timeout) noexcept
{
    using Clock = std::chrono::steady_clock;
    const Clock::time_point now = Clock::now();
    const auto latest = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::time_point::max() - now);
    return (timeout >= latest) ? Clock::time_point::max() : (now + timeout);
}

lm_control::Request makeRequest(lm_control::Command command) noexcept
{
    return lm_control::Request{command, ActivationType::Queued, lm_control::WireRunTarget{}};
}

}  // namespace

LmControlImpl::LmControlImpl(std::string endpoint, score::message_passing::IClientFactory* factory)
    : engine_{(factory == nullptr) ? makeEngine() : nullptr},
      factory_{(factory != nullptr) ? *factory : owned_factory_.emplace(engine_)},
      endpoint_{std::move(endpoint)}
{
}

LmControlImpl::~LmControlImpl() noexcept = default;

score::Result<void> LmControlImpl::wait_for_connection(
    std::chrono::milliseconds timeout,
    const score::cpp::stop_token& stop_token)
{
    if (inCallback())
    {
        return score::MakeUnexpected(ExecErrc::kCommunicationError);
    }

    const auto deadline = deadlineAfter(timeout);
    for (;;)
    {
        {
            std::lock_guard lock{mutex_};
            if (tryConnectLocked(deadline, stop_token))
            {
                return {};
            }
        }
        const auto now = std::chrono::steady_clock::now();
        if (stop_token.stop_requested() || (now >= deadline))
        {
            LM_LOG_ERROR() << "LmControl: not connected to the Launch Manager. Only one process launched for a "
                              "State_Manager component is admitted";
            return score::MakeUnexpected(ExecErrc::kCommunicationError);
        }
        std::this_thread::sleep_for(
            std::min<std::chrono::steady_clock::duration>(kConnectRetryInterval, deadline - now));
    }
}

score::Result<void> LmControlImpl::activate_run_target(RunTargetName runTargetName, ActivationType activation_type)
{
    LM_LOG_DEBUG() << "LmControl: activate_run_target:" << runTargetName
                   << " activation_type=" << to_string(activation_type);

    lm_control::Request request = makeRequest(lm_control::Command::kActivate);
    request.activation_type = activation_type;
    request.run_target = lm_control::toWire(runTargetName.as_string_view());

    const score::Result<lm_control::Reply> reply = call(request);
    if (!reply.has_value())
    {
        return score::MakeUnexpected<void>(reply.error());
    }
    if (reply->status == lm_control::Status::kFailed)
    {
        LM_LOG_DEBUG() << "LmControl: activate_run_target: rejected by LM with code" << reply->error;
        return score::MakeUnexpected(static_cast<ExecErrc>(reply->error));
    }
    return {};
}

score::Result<void> LmControlImpl::register_run_target_activation_callback(ActivationCallback callback)
{
    if (!callback)
    {
        return score::MakeUnexpected(ExecErrc::kInvalidArguments);
    }
    std::lock_guard lock{callback_mutex_};
    callback_ = std::move(callback);
    return {};
}

score::Result<RunTargetName> LmControlImpl::get_active_run_target()
{
    const score::Result<lm_control::Reply> reply = call(makeRequest(lm_control::Command::kGetActive));
    if (!reply.has_value())
    {
        return score::MakeUnexpected<RunTargetName>(reply.error());
    }
    if (reply->status == lm_control::Status::kFailed)
    {
        LM_LOG_DEBUG() << "LmControl: get_active_run_target: failed with code" << reply->error;
        return score::MakeUnexpected(static_cast<ExecErrc>(reply->error));
    }
    const RunTargetName run_target = lm_control::fromWire(reply->run_target);
    LM_LOG_DEBUG() << "LmControl: get_active_run_target:" << run_target;
    return run_target;
}

bool LmControlImpl::tryConnectLocked(std::chrono::steady_clock::time_point deadline,
                                     const score::cpp::stop_token& stop_token)
{
    if (admitted_ && (connection_ != nullptr) && (connection_->GetState() == IClientConnection::State::kReady))
    {
        return true;
    }
    admitted_ = false;

    // Keep a connection that is still connecting (message_passing keeps trying in the background); replace any other.
    if ((connection_ != nullptr) && (connection_->GetState() != IClientConnection::State::kStarting))
    {
        // The destructor of a connection stops it and waits until it is stopped.
        connection_.reset();
    }
    if (connection_ == nullptr)
    {
        const score::message_passing::ServiceProtocolConfig protocol{
            endpoint_, lm_control::kMaxRequestSize, lm_control::kMaxReplySize, lm_control::kMaxNotifySize};
        connection_ = factory_.Create(protocol, kClientConfig);
        if (connection_ == nullptr)
        {
            return false;
        }
        connection_->Start(
            [this](IClientConnection::State) {
                {
                    std::lock_guard lock{state_mutex_};
                }
                state_changed_.notify_all();
            },
            [this](score::cpp::span<const std::uint8_t> message) {
                onNotify(message);
            });
    }

    const IClientConnection::State state = waitWhileStarting(deadline, stop_token);
    if (state == IClientConnection::State::kStarting)
    {
        // Not connected yet (the Launch Manager does not listen, or the engine thread did not get to it): keep the
        // connection, message_passing keeps trying.
        return false;
    }
    if (state != IClientConnection::State::kReady)
    {
        // Rejected (QNX) or closed.
        connection_.reset();
        return false;
    }

    // Any reply but kRejected proves that the connection is admitted. A connection rejected when it was opened fails
    // here (Linux); one that lost the admission to another State Manager connection gets kRejected.
    const auto probe = sendLocked(makeRequest(lm_control::Command::kGetActive));
    if (!probe.has_value())
    {
        LM_LOG_DEBUG() << "LmControl: connection not admitted:" << probe.error().ToString();
        connection_.reset();
        return false;
    }
    if (probe->status == lm_control::Status::kRejected)
    {
        LM_LOG_DEBUG() << "LmControl: connection not admitted";
        connection_.reset();
        return false;
    }
    admitted_ = true;
    LM_LOG_DEBUG() << "LmControl: connected to the Launch Manager";
    return true;
}

IClientConnection::State LmControlImpl::waitWhileStarting(std::chrono::steady_clock::time_point deadline,
                                                          const score::cpp::stop_token& stop_token)
{
    std::unique_lock lock{state_mutex_};
    for (;;)
    {
        const IClientConnection::State state = connection_->GetState();
        const auto now = std::chrono::steady_clock::now();
        if ((state != IClientConnection::State::kStarting) || stop_token.stop_requested() || (now >= deadline))
        {
            return state;
        }
        const auto wake_up = (deadline - now > kStopCheckInterval) ? (now + kStopCheckInterval) : deadline;
        static_cast<void>(state_changed_.wait_until(lock, wake_up));
    }
}

score::cpp::expected<lm_control::Reply, score::os::Error> LmControlImpl::sendLocked(const lm_control::Request& request)
{
    // One byte more than expected, so a longer reply is detected as such.
    std::array<std::uint8_t, sizeof(lm_control::Reply) + 1U> buffer{};
    const auto reply = connection_->SendWaitReply(lm_control::bytesOf(request), buffer);
    if (!reply.has_value())
    {
        return score::cpp::make_unexpected(reply.error());
    }
    const auto message = lm_control::messageFrom<lm_control::Reply>(reply.value());
    if (!message.has_value())
    {
        return score::cpp::make_unexpected(score::os::Error::createFromErrno(EPROTO));
    }
    return message.value();
}

score::Result<lm_control::Reply> LmControlImpl::call(const lm_control::Request& request)
{
    if (inCallback())
    {
        LM_LOG_ERROR() << "LmControl: requests from inside the activation callback are not supported";
        return score::MakeUnexpected(ExecErrc::kCommunicationError);
    }

    std::lock_guard lock{mutex_};
    if (!tryConnectLocked(deadlineAfter(kRequestConnectTimeout), score::cpp::stop_token{}))
    {
        LM_LOG_ERROR() << "LmControl: not connected to the Launch Manager";
        return score::MakeUnexpected(ExecErrc::kCommunicationError);
    }
    const auto reply = sendLocked(request);
    if (!reply.has_value())
    {
        LM_LOG_ERROR() << "LmControl: request failed:" << reply.error().ToString();
        connection_.reset();
        return score::MakeUnexpected(ExecErrc::kCommunicationError);
    }
    if ((reply->status != lm_control::Status::kOk) && (reply->status != lm_control::Status::kFailed))
    {
        LM_LOG_ERROR() << "LmControl: the Launch Manager rejected the request, status"
                       << static_cast<std::uint32_t>(reply->status);
        connection_.reset();
        return score::MakeUnexpected(ExecErrc::kCommunicationError);
    }
    return reply.value();
}

bool LmControlImpl::inCallback() const noexcept
{
    return t_callback_owner == this;
}

void LmControlImpl::onNotify(score::cpp::span<const std::uint8_t> message)
{
    const std::optional<lm_control::ActivationResult> result = lm_control::messageFrom<lm_control::ActivationResult>(message);
    if (!result.has_value())
    {
        LM_LOG_ERROR() << "LmControl: malformed activation result of size" << message.size();
        return;
    }
    const RunTargetName run_target = lm_control::fromWire(result->run_target);
    LM_LOG_DEBUG() << "LmControl: activation_result received: run_target=" << run_target << "source=" << result->source;

    ActivationCallback callback;
    {
        std::lock_guard lock{callback_mutex_};
        callback = callback_;
    }
    if (!callback)
    {
        LM_LOG_WARN() << "LmControl: activation_result: no callback registered, result dropped";
        return;
    }

    const CallbackScope scope{this};
    try
    {
        callback(result->source, run_target);
    }
    catch (const std::exception& e)
    {
        LM_LOG_ERROR() << "LmControl: activation callback threw:" << std::string_view{e.what()};
    }
    catch (...)
    {
        LM_LOG_ERROR() << "LmControl: activation callback threw an unknown exception";
    }
}

score::Result<std::unique_ptr<ILmControl>> CreateLmControl(std::string_view instance_specifier) noexcept
{
    if (instance_specifier.empty())
    {
        LM_LOG_ERROR() << "LmControl: the instance specifier must not be empty";
        return score::MakeUnexpected(ExecErrc::kInvalidArguments);
    }
    try
    {
        return std::unique_ptr<ILmControl>{std::make_unique<LmControlImpl>()};
    }
    catch (const std::exception& e)
    {
        LM_LOG_ERROR() << "LmControl: creation failed:" << std::string_view{e.what()};
    }
    catch (...)
    {
        LM_LOG_ERROR() << "LmControl: creation failed with an unknown exception";
    }
    return score::MakeUnexpected(ExecErrc::kGeneralError);
}

}  // namespace score::mw::lifecycle::internal
