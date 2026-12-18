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

#include "score/message_passing/service_protocol_config.h"
#include "score/mw/launch_manager/common/log.hpp"
#include "score/mw/lifecycle/execution_error.h"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <optional>
#include <utility>
#include <variant>

namespace score::mw::lifecycle::internal
{

namespace
{

using score::message_passing::IServerConnection;
using score::message_passing::UserData;
using lm_control::bytesOf;

/// @brief One request at a time: the client waits for each reply.
constexpr std::uint32_t kMaxQueuedRequests{1U};
/// @brief Connections are allocated on the heap when they connect.
constexpr std::uint32_t kPreAllocatedConnections{0U};
/// @brief Notifications queued per connection (QNX); further ones fail until the client read them.
constexpr std::uint32_t kMaxQueuedNotifications{16U};

/// @brief User data of an accepted connection that has not sent a request yet.
constexpr std::uintptr_t kNotAdmitted{0U};
/// @brief User data of the admitted connection.
constexpr std::uintptr_t kAdmitted{1U};

bool isAdmitted(IServerConnection& connection)
{
    const auto* const marker = std::get_if<std::uintptr_t>(&connection.GetUserData());
    return (marker != nullptr) && (*marker == kAdmitted);
}

}  // namespace

ControlServer::ControlServer(
    score::message_passing::IServerFactory& factory,
    const IClientIdentities& identities,
    IRunTargetControl& run_targets,
    std::vector<IdentifierHash> state_managers,
    std::string endpoint)
    : factory_{factory},
      identities_{identities},
      run_targets_{run_targets},
      state_managers_{std::move(state_managers)},
      endpoint_{std::move(endpoint)}
{
}

ControlServer::~ControlServer()
{
    if (server_ != nullptr)
    {
        // The registered callback refers to this object: replace it, in case an activation settles later.
        run_targets_.registerActiveRunTargetCallback([](IdentifierHash, RunTargetActivationSource) {
        });
        server_->StopListening();
        server_.reset();
    }
}

bool ControlServer::startListening()
{
    const score::message_passing::ServiceProtocolConfig protocol{
        endpoint_, lm_control::kMaxRequestSize, lm_control::kMaxReplySize, lm_control::kMaxNotifySize};
    const score::message_passing::IServerFactory::ServerConfig config{
        kMaxQueuedRequests, kPreAllocatedConnections, kMaxQueuedNotifications};
    server_ = factory_.Create(protocol, config);
    if (server_ == nullptr)
    {
        LM_LOG_ERROR() << "Failed to create the server for endpoint" << endpoint_;
        return false;
    }

    const auto started = server_->StartListening(
        [this](IServerConnection& connection) {
            return onConnect(connection);
        },
        [this](IServerConnection& connection) {
            onDisconnect(connection);
        },
        // The protocol has no messages without a reply; such a message closes the connection.
        [](IServerConnection&, score::cpp::span<const std::uint8_t>) -> score::cpp::expected_blank<score::os::Error> {
            return score::cpp::make_unexpected(score::os::Error::createFromErrno(EPROTO));
        },
        [this](IServerConnection& connection, score::cpp::span<const std::uint8_t> message) {
            return onRequest(connection, message);
        });
    if (!started.has_value())
    {
        LM_LOG_ERROR() << "Failed to listen on endpoint" << endpoint_ << ":" << started.error().ToString();
        server_.reset();
        return false;
    }

    run_targets_.registerActiveRunTargetCallback([this](IdentifierHash run_target, RunTargetActivationSource source) {
        onActivationSettled(run_target, source);
    });
    return true;
}

void ControlServer::onActivationSettled(IdentifierHash run_target, RunTargetActivationSource source)
{
    const lm_control::ActivationResult result{source, lm_control::toWire(run_target.get_name())};

    std::lock_guard lock{admitted_mutex_};
    if (client_ == nullptr)
    {
        LM_LOG_DEBUG() << "No State Manager connected, activation result of" << run_target << "not sent";
        return;
    }
    const auto sent = client_->Notify(bytesOf(result));
    if (!sent.has_value())
    {
        LM_LOG_ERROR() << "Failed to send the activation result of" << run_target
                       << "to the State Manager:" << sent.error().ToString();
    }
}

score::cpp::expected<UserData, score::os::Error> ControlServer::onConnect(IServerConnection& connection)
{
    const pid_t pid = connection.GetClientIdentity().pid;
    const std::optional<IdentifierHash> component = identities_.identify(pid);
    if (!component.has_value())
    {
        LM_LOG_DEBUG() << "lm_control: rejected connection for unknown pid" << pid;
        return score::cpp::make_unexpected(score::os::Error::createFromErrno(EACCES));
    }
    if (!isStateManager(component.value()))
    {
        LM_LOG_ERROR() << "lm_control: rejected pid" << pid << "of component" << component.value()
                       << "which is not configured as a State Manager";
        return score::cpp::make_unexpected(score::os::Error::createFromErrno(EACCES));
    }
    {
        std::lock_guard lock{admitted_mutex_};
        if (client_ != nullptr)
        {
            LM_LOG_ERROR() << "lm_control: rejected pid" << pid << "of component" << component.value()
                           << ", only a single State Manager connection is supported";
            return score::cpp::make_unexpected(score::os::Error::createFromErrno(EACCES));
        }
    }
    // Connection is accepted, but not admitted yet. It will be admitted on its first request.
    return UserData{kNotAdmitted};
}

void ControlServer::onDisconnect(IServerConnection& connection)
{
    std::lock_guard lock{admitted_mutex_};
    if (client_ == &connection)
    {
        LM_LOG_INFO() << "State Manager (pid" << connection.GetClientIdentity().pid << ") disconnected";
        client_ = nullptr;
    }
}

score::cpp::expected_blank<score::os::Error> ControlServer::onRequest(
    IServerConnection& connection,
    score::cpp::span<const std::uint8_t> message)
{
    const std::optional<lm_control::Request> request = lm_control::messageFrom<lm_control::Request>(message);
    if (!request.has_value())
    {
        LM_LOG_ERROR() << "Malformed lm_control request of size" << message.size() << "from pid"
                       << connection.GetClientIdentity().pid;
        return reject(connection, EPROTO);
    }

    if (!isAdmitted(connection) && !admit(connection))
    {
        return reject(connection, EACCES);
    }

    lm_control::Reply reply{};
    switch (request->command)
    {
        case lm_control::Command::kActivate:
            reply = activate(request.value());
            break;
        case lm_control::Command::kGetActive:
            reply = getActive();
            break;
        default:
            LM_LOG_ERROR() << "Unknown lm_control command" << static_cast<std::uint32_t>(request->command);
            reply = lm_control::makeFailure(ExecErrc::kInvalidArguments);
            break;
    }
    return connection.Reply(bytesOf(reply));
}

score::cpp::expected_blank<score::os::Error> ControlServer::reject(IServerConnection& connection, std::int32_t error)
{
    // The rejection is final whether or not the reply reaches the client. On Linux the returned error closes the
    // connection; on QNX it is ignored, and the client closes the connection when it receives kRejected.
    static_cast<void>(connection.Reply(bytesOf(lm_control::makeReply(lm_control::Status::kRejected))));
    return score::cpp::make_unexpected(score::os::Error::createFromErrno(error));
}

bool ControlServer::admit(IServerConnection& connection)
{
    const pid_t pid = connection.GetClientIdentity().pid;
    std::lock_guard lock{admitted_mutex_};
    if (client_ != nullptr)
    {
        LM_LOG_ERROR() << "lm_control: request of pid" << pid << "failed, another State Manager is connected";
        return false;
    }
    client_ = &connection;
    connection.GetUserData() = UserData{kAdmitted};
    LM_LOG_INFO() << "State Manager (pid" << pid << ") connected";
    return true;
}

lm_control::Reply ControlServer::activate(const lm_control::Request& request)
{
    const RunTargetName name = lm_control::fromWire(request.run_target);
    const std::optional<IdentifierHash> run_target = IdentifierHash::if_exists(name.as_string_view());
    if (!run_target.has_value())
    {
        LM_LOG_ERROR() << "Activation request failed: Run Target" << name << "does not exist";
        return lm_control::makeFailure(ExecErrc::kRunTargetDoesntExist);
    }

    const score::Result<void> result =
        run_targets_.setRequestedRunTarget(run_target.value(), request.activation_type == ActivationType::Forced);
    if (!result.has_value())
    {
        LM_LOG_ERROR() << "Activation request failed:" << result.error().Message();
        return lm_control::makeFailure(static_cast<ExecErrc>(*result.error()));
    }
    return lm_control::makeReply(lm_control::Status::kOk);
}

lm_control::Reply ControlServer::getActive()
{
    const score::Result<IdentifierHash> result = run_targets_.getActiveRunTarget();
    if (!result.has_value())
    {
        return lm_control::makeFailure(static_cast<ExecErrc>(*result.error()));
    }
    lm_control::Reply reply = lm_control::makeReply(lm_control::Status::kOk);
    reply.run_target = lm_control::toWire(result.value().get_name());
    return reply;
}

bool ControlServer::isStateManager(IdentifierHash component) const
{
    return std::find(state_managers_.begin(), state_managers_.end(), component) != state_managers_.end();
}

}  // namespace score::mw::lifecycle::internal
