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

#ifndef SCORE_LCM_CONTROL_SERVER_HPP_INCLUDED
#define SCORE_LCM_CONTROL_SERVER_HPP_INCLUDED

#include "score/message_passing/i_server.h"
#include "score/message_passing/i_server_connection.h"
#include "score/message_passing/i_server_factory.h"
#include "score/message_passing/server_types.h"
#include "score/mw/launch_manager/common/client_identities.hpp"
#include "score/mw/launch_manager/common/identifier_hash.hpp"
#include "score/mw/launch_manager/process_group_manager/irun_target_control.hpp"
#include "score/mw/lifecycle/details/lm_control_protocol.hpp"
#include "score/mw/lifecycle/run_target_activation_source.hpp"

#include <score/memory.hpp>
#include <score/span.hpp>

#include <mutex>
#include <string>
#include <vector>

namespace score::mw::lifecycle::internal
{

/// @brief Serves the LmControl interface (ILmControl) of the State Manager over message_passing.
/// @details A connection is accepted only from a process the Launch Manager launched for a State_Manager component,
///          and only while no State Manager is admitted. The process is identified by the pid the kernel reports for
///          the connection. Every other connection is rejected in the connect callback, so it is never kept.
///          The first request admits an accepted connection. If another State Manager connection was admitted in
///          between, the request is answered with lm_control::Status::kRejected and the connection is closed (on
///          QNX by the client). Only the admitted connection receives activation results.
///          The connection is not admitted in the connect callback already, because message_passing may still drop it
///          after that callback without calling the disconnect callback (QNX).
///          Requests are served on the engine thread of the server factory. Activation results are sent by the
///          thread that settles the activation (the main loop) to the admitted connection. Both take
///          admitted_mutex_, so a disconnect cannot remove the connection while a result is sent to it.
class ControlServer final
{
  public:
    /// @param factory Creates the endpoint; its engine thread serves the requests. Must outlive the server.
    /// @param identities Identifies connecting processes. Must outlive the server.
    /// @param run_targets Serves the requests and reports settled activations. Must outlive the server.
    /// @param state_managers The components of type State_Manager; only their processes are admitted.
    /// @param endpoint Name of the endpoint.
    ControlServer(
        score::message_passing::IServerFactory& factory,
        const IClientIdentities& identities,
        IRunTargetControl& run_targets,
        std::vector<IdentifierHash> state_managers,
        std::string endpoint = std::string{lm_control::kEndpoint});

    /// @brief Closes the endpoint and all connections; waits for a running request to finish.
    /// @details Replaces the activation result callback registered by startListening() with one that does nothing.
    /// @warning Registering a callback is not synchronized with settling an activation, so destroy the server only
    ///          once no activation can settle concurrently (after the main loop has ended).
    ~ControlServer();

    ControlServer(const ControlServer&) = delete;
    ControlServer& operator=(const ControlServer&) = delete;
    ControlServer(ControlServer&&) = delete;
    ControlServer& operator=(ControlServer&&) = delete;

    /// @brief Creates the endpoint and subscribes to activation results.
    /// @return False if the endpoint could not be created (logged).
    [[nodiscard]] bool startListening();

    /// @brief Sends the settled activation to the admitted State Manager, if one is connected.
    /// @details Called by the thread that settles the activation. A failure to send is logged; the State Manager
    ///          stays admitted.
    void onActivationSettled(IdentifierHash run_target, RunTargetActivationSource source);

  private:
    score::cpp::expected<score::message_passing::UserData, score::os::Error> onConnect(
        score::message_passing::IServerConnection& connection);
    void onDisconnect(score::message_passing::IServerConnection& connection);
    score::cpp::expected_blank<score::os::Error> onRequest(
        score::message_passing::IServerConnection& connection,
        score::cpp::span<const std::uint8_t> message);

    /// @brief Replies kRejected and returns @p error, which closes the connection (Linux).
    /// @details Always reply before failing: on QNX an error from the request callback sends no reply and does not
    ///          close the connection, so the client would wait for the reply forever.
    static score::cpp::expected_blank<score::os::Error> reject(
        score::message_passing::IServerConnection& connection,
        std::int32_t error);

    /// @brief Admits @p connection on its first request. Returns false if another connection is admitted.
    bool admit(score::message_passing::IServerConnection& connection);
    lm_control::Reply activate(const lm_control::Request& request);
    lm_control::Reply getActive();

    [[nodiscard]] bool isStateManager(IdentifierHash component) const;

    score::message_passing::IServerFactory& factory_;
    const IClientIdentities& identities_;
    IRunTargetControl& run_targets_;
    const std::vector<IdentifierHash> state_managers_;
    const std::string endpoint_;

    /// @brief Guards client_. The only lock shared between the engine thread and the main loop.
    std::mutex admitted_mutex_;
    /// @brief The admitted connection, or nullptr.
    score::message_passing::IServerConnection* client_{nullptr};

    score::cpp::pmr::unique_ptr<score::message_passing::IServer> server_;
};

}  // namespace score::mw::lifecycle::internal

#endif  // SCORE_LCM_CONTROL_SERVER_HPP_INCLUDED
