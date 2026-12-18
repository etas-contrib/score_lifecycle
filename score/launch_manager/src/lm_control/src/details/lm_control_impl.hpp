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

#ifndef SCORE_MW_LIFECYCLE_LM_CONTROL_IMPL_HPP
#define SCORE_MW_LIFECYCLE_LM_CONTROL_IMPL_HPP

#include "score/message_passing/client_factory.h"
#include "score/message_passing/engine.h"
#include "score/message_passing/i_client_connection.h"
#include "score/message_passing/i_client_factory.h"
#include "score/mw/lifecycle/details/lm_control_protocol.hpp"
#include "score/mw/lifecycle/ilm_control.hpp"

#include <score/expected.hpp>
#include <score/memory.hpp>
#include <score/span.hpp>
#include <score/stop_token.hpp>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

namespace score::mw::lifecycle::internal
{

/// @brief ILmControl over message_passing, see lm_control_protocol.hpp.
/// @details wait_for_connection() connects, trying again every kConnectRetryInterval until the Launch Manager
///          admitted the connection or the timeout expired. A request without a connection makes one attempt.
///          register_run_target_activation_callback() only stores the callback.
///          After connecting, the client sends kGetActive: any reply proves that the Launch Manager admitted the
///          connection (on Linux a rejected connection is only noticed when a request fails).
///          Locks: mutex_ guards the connection and serializes connecting and requests; callback_mutex_ guards
///          callback_. They are never held together, and neither is held while the activation callback runs.
///          The activation callback runs on the engine thread of the client factory. Requests from inside it fail
///          with kCommunicationError.
class LmControlImpl final : public ILmControl
{
  public:
    /// @brief Pause between two connection attempts in wait_for_connection().
    static constexpr std::chrono::milliseconds kConnectRetryInterval{5};
    /// @brief How long a request without a connection waits for its one connection attempt.
    static constexpr std::chrono::milliseconds kRequestConnectTimeout{500};

    /// @param endpoint Name of the Launch Manager's endpoint.
    /// @param factory  Creates the connections; must outlive this object. For tests only: by default the instance
    ///                 owns a message_passing engine and client factory.
    explicit LmControlImpl(
        std::string endpoint = std::string{lm_control::kEndpoint},
        score::message_passing::IClientFactory* factory = nullptr);

    ~LmControlImpl() noexcept override;

    score::Result<void> wait_for_connection(std::chrono::milliseconds timeout, const score::cpp::stop_token& stop_token)
        override;
    score::Result<void> activate_run_target(RunTargetName runTargetName, ActivationType activation_type) override;
    score::Result<void> register_run_target_activation_callback(ActivationCallback callback) override;
    score::Result<RunTargetName> get_active_run_target() override;

  private:
    /// @brief One connection attempt, unless admitted already. The caller holds mutex_.
    /// @details Waits for the outcome until @p deadline or a stop request. A connection that is still connecting then
    ///          is kept (message_passing keeps trying in the background), and the next attempt waits for it again.
    /// @return True if the connection is admitted.
    bool tryConnectLocked(std::chrono::steady_clock::time_point deadline, const score::cpp::stop_token& stop_token);

    /// @brief Waits until connection_ is no longer kStarting, @p deadline passed or a stop is requested.
    /// @return The state of connection_.
    score::message_passing::IClientConnection::State waitWhileStarting(
        std::chrono::steady_clock::time_point deadline,
        const score::cpp::stop_token& stop_token);

    /// @brief Sends @p request and waits for the reply. The caller holds mutex_ and has a connection.
    /// @return The reply, or an error: EPROTO if the reply does not have the size of a Reply, or the transport error.
    score::cpp::expected<lm_control::Reply, score::os::Error> sendLocked(const lm_control::Request& request);

    /// @brief Sends @p request on the admitted connection. Without a connection, makes one attempt to connect first.
    score::Result<lm_control::Reply> call(const lm_control::Request& request);

    /// @brief Whether the calling thread is running the activation callback of this instance.
    [[nodiscard]] bool inCallback() const noexcept;

    void onNotify(score::cpp::span<const std::uint8_t> message);

    /// @brief Set if no factory was passed to the constructor. Declared first, destroyed last.
    std::shared_ptr<score::message_passing::Engine> engine_;
    std::optional<score::message_passing::ClientFactory> owned_factory_;
    score::message_passing::IClientFactory& factory_;
    const std::string endpoint_;

    /// @brief Guards connection_ and admitted_; serializes connecting and requests.
    std::mutex mutex_;
    /// @brief Whether connection_ passed the probe.
    bool admitted_{false};

    /// @brief Signalled by the state callback of connection_ (engine thread) on every state change.
    std::mutex state_mutex_;
    std::condition_variable state_changed_;

    /// @brief Guards callback_. Taken on the engine thread, so never while waiting for a reply.
    std::mutex callback_mutex_;
    ActivationCallback callback_;

    /// @brief The connection, admitted or still connecting. Declared last: destroyed first, which waits for a running
    ///        notification or state callback.
    score::cpp::pmr::unique_ptr<score::message_passing::IClientConnection> connection_;
};

/// @brief Factory body behind ILmControl::Create().
/// @param instance_specifier Must not be empty; its value is ignored (kept for source compatibility).
score::Result<std::unique_ptr<ILmControl>> CreateLmControl(std::string_view instance_specifier) noexcept;

}  // namespace score::mw::lifecycle::internal

#endif  // SCORE_MW_LIFECYCLE_LM_CONTROL_IMPL_HPP
