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
#ifndef SCORE_MW_LIFECYCLE_ILM_CONTROL_H_
#define SCORE_MW_LIFECYCLE_ILM_CONTROL_H_

#include <chrono>
#include <cstddef>
#include <functional>
#include <memory>
#include <string_view>

#include "score/mw/lifecycle/activation_type.hpp"  // IWYU pragma: export
#include "score/mw/lifecycle/execution_error.h"    // IWYU pragma: export
#include "score/mw/lifecycle/fixed_string.hpp"
#include "score/mw/lifecycle/run_target_activation_source.hpp"
#include "score/result/result.h"

#include <score/stop_token.hpp>

namespace score::mw::lifecycle
{

/// @brief Maximum number of usable characters in a RunTargetName, excluding the null terminator.
///
/// Names longer than this are silently truncated. The internal storage is
/// `kMaxRunTargetNameLength + 1` bytes to always accommodate the terminator.
inline constexpr std::size_t kMaxRunTargetNameLength = 128U;

/// @brief Alias for the Run Target name type used throughout the lifecycle API.
using RunTargetName = FixedString<kMaxRunTargetNameLength>;

/// @brief Public interface for controlling the Launch Manager from a State Manager.
///
/// Callers obtain an instance via ILmControl::Create() and interact with the
/// Launch Manager exclusively through this interface. The concrete implementation
/// is an internal detail - it is not visible in this header.
///
/// @par Connection
/// The instance connects to the Launch Manager over message_passing in
/// wait_for_connection(). A request without a connection makes one attempt to
/// connect and waits up to 500 ms for it. Call wait_for_connection() before reporting kRunning: activation
/// results are not buffered. The Launch Manager admits only a process it
/// launched for a `State_Manager` component, one at a time; use one instance per
/// process.
/// The State Manager and the Launch Manager must come from the same release.
///
/// @par Usage
/// ```cpp
/// auto result = ILmControl::Create();
/// if (!result.has_value()) { /* handle error */ }
/// std::unique_ptr<ILmControl> lm = std::move(result).value();
/// ```
///
/// @par Ownership
/// Instances are owned through `std::unique_ptr<ILmControl>`. The interface is
/// non-copyable and non-movable to prevent slicing; transfer ownership via the
/// unique_ptr instead.
class ILmControl
{
  public:
    /// @brief Callback fired when a Run Target activation settles.
    ///
    /// Activation cannot fail: it always resolves into some Run Target,
    /// though not necessarily the one that was requested (e.g. a
    /// recovery action may activate a different Run Target).
    /// The subscriber sees every settling.
    ///
    /// @note The callback must not throw exceptions.
    /// @note The callback runs on the IPC thread of the client. Requests to the
    ///       Launch Manager from inside the callback fail with kCommunicationError.
    ///       The callback may run before activate_run_target() returns.
    ///
    /// @param[in] activationSource   What caused the activation to occur.
    /// @param[in] activatedRunTarget The Run Target that was activated - may
    ///                               differ from the one originally requested.
    using ActivationCallback =
        std::function<void(RunTargetActivationSource activationSource, RunTargetName activatedRunTarget)>;

    /// @brief Factory method - create a ILmControl instance.
    ///
    /// @warning **Work in progress  API shape not yet finalised.**
    ///          The signature and behaviour of this method may change. In
    ///          particular, the instance specifier is kept for source
    ///          compatibility only.
    ///
    /// Does not connect yet; see the connection notes of the class. No mw::com
    /// set-up is needed.
    ///
    /// @param[in] instance_specifier  Must not be empty. Its value is ignored.
    ///
    /// @returns A unique_ptr to the ILmControl instance on success.
    ///
    /// @error kInvalidArguments instance_specifier is empty.
    /// @error kGeneralError     The instance could not be created.
    static score::Result<std::unique_ptr<ILmControl>> Create(std::string_view instance_specifier);

    /// @brief Blocks until the client is connected to the Launch Manager.
    ///
    /// Connects and repeats the attempt until the Launch Manager admitted the
    /// connection, the timeout expired, or a stop is requested via the stop
    /// token. Returns at once if connected already. Call it before reporting
    /// kRunning, so that the result of the initial activation is not lost; a
    /// just launched State Manager may need a few attempts until the Launch
    /// Manager knows its process.
    ///
    /// An attempt waits for the connection until the timeout or a stop request.
    /// A connection that is still connecting then is kept: while the Launch
    /// Manager does not listen, message_passing keeps trying in the background,
    /// at intervals growing from 50 ms to 5 s. A rejected attempt is followed
    /// by a new one after a 5 ms pause. The call may return later than the
    /// timeout: the stop token is checked at least every 10 ms, closing a
    /// rejected connection takes 10 ms or more, and an accepted attempt waits
    /// for the Launch Manager's reply without a timeout.
    ///
    /// @param[in] timeout     How long to wait for the connection; no attempt is
    ///                        started after it.
    /// @param[in] stop_token  Allows another thread to end the wait early. A default
    ///                        constructed token can never be stopped.
    ///
    /// @returns void once connected.
    ///
    /// @error kCommunicationError The connection was not admitted within the timeout, or
    ///                            the wait was stopped via the stop token. A process the
    ///                            Launch Manager does not admit fails only at the timeout.
    virtual score::Result<void> wait_for_connection(
        std::chrono::milliseconds timeout = std::chrono::milliseconds(500),
        const score::cpp::stop_token& stop_token = score::cpp::stop_token{}) = 0;

    /// @brief Virtual destructor for safe deletion through this interface.
    virtual ~ILmControl() noexcept = default;

    // Non-copyable and non-movable.
    // Transfer ownership via std::unique_ptr<ILmControl> instead.
    ILmControl(const ILmControl&) = delete;
    ILmControl& operator=(const ILmControl&) = delete;
    ILmControl(ILmControl&&) = delete;
    ILmControl& operator=(ILmControl&&) = delete;

    /// @brief Request Run Target activation.
    ///
    /// Posts the request into the Launch Manager's fixed-capacity FIFO queue
    /// and returns as soon as the request is accepted. The Launch Manager
    /// executes activations one at a time in FIFO order. Completion is
    /// notified asynchronously via the callback registered with
    /// register_run_target_activation_callback().
    /// If the queue is full, kRequestQueueIsFull is returned immediately
    /// and the request is discarded.
    ///
    /// @param[in] runTargetName  Name of a Run Target configured in the Launch Manager.
    /// @param[in] activation_type  ActivationType::Queued (default): the request is queued behind
    ///                             any in-progress activation and executed afterwards.
    ///                             ActivationType::Forced: the queue is cleared, and an in-progress
    ///                             activation of a different Run Target is cancelled, so that this
    ///                             activation starts immediately.
    ///
    /// @returns void when the Launch Manager accepted the request.
    ///
    /// @error kRequestQueueIsFull   Activation was rejected because Launch Manager cannot accept another activation
    /// request.
    /// @error kRunTargetDoesntExist Name of the requested Run Target does not exist in current configuration.
    /// @error kCommunicationError         Not connected, and the one connection attempt failed; or the connection failed
    /// while sending. Nothing was requested.
    virtual score::Result<void> activate_run_target(
        RunTargetName runTargetName,
        ActivationType activation_type = ActivationType::Queued) = 0;

    /// @brief Request Run Target activation.
    ///
    /// @deprecated Use activate_run_target(RunTargetName, ActivationType) instead.
    ///             `force == true` maps to ActivationType::Forced, `force == false` to ActivationType::Queued.
    [[deprecated("Use activate_run_target(RunTargetName, ActivationType) instead.")]] score::Result<void>
    activate_run_target(RunTargetName runTargetName, bool force)
    {
        return activate_run_target(runTargetName, force ? ActivationType::Forced : ActivationType::Queued);
    }

    /// @brief Register a callback invoked whenever Launch Manager finishes a Run Target activation.
    ///
    /// Only a single subscriber is supported. The expected usage is
    /// register-once during setup, leaving the callback in place until
    /// the ILmControl instance is destroyed. Re-registration is
    /// supported defensively: a second call overrides the previous
    /// setting. There is no un-register path; empty callbacks are rejected.
    ///
    /// Only stores the callback; it does not connect. Results arrive only while
    /// connected and are not buffered: register the callback and call
    /// wait_for_connection() before reporting kRunning, so that the result of
    /// the initial activation is not lost.
    ///
    /// @param[in] callback The callback to invoke when Run Target activation finishes.
    ///
    /// @returns void on success.
    ///
    /// @error kInvalidArguments   The callback is empty.
    virtual score::Result<void> register_run_target_activation_callback(ActivationCallback callback) = 0;

    /// @brief Query the Launch Manager for the currently active Run Target.
    ///
    /// Sends a synchronous request to the Launch Manager and returns the name of
    /// the Run Target the Launch Manager has settled on. If an activation is in
    /// progress, the Launch Manager has not settled on any single Run Target yet
    /// and the call returns kActivationInProgress instead. In that case, the caller
    /// should wait for the activation completion callback and retry if needed.
    ///
    /// @returns the name of the currently active Run Target.
    ///
    /// @error kActivationInProgress Launch Manager is currently executing a Run Target
    ///                              activation and thus there is no single Run Target active.
    /// @error kShuttingDown         Launch Manager is shutting down.
    /// @error kCommunicationError   Not connected, and the one connection attempt failed; or
    ///                              the connection failed while sending.
    virtual score::Result<RunTargetName> get_active_run_target() = 0;

  protected:
    ILmControl() = default;
};

}  // namespace score::mw::lifecycle

#endif  // SCORE_MW_LIFECYCLE_ILM_CONTROL_H_
