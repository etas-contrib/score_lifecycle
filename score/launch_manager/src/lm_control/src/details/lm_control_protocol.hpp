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

#ifndef SCORE_MW_LIFECYCLE_LM_CONTROL_PROTOCOL_HPP
#define SCORE_MW_LIFECYCLE_LM_CONTROL_PROTOCOL_HPP

#include "score/mw/lifecycle/activation_type.hpp"
#include "score/mw/lifecycle/ilm_control.hpp"
#include "score/mw/lifecycle/run_target_activation_source.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string_view>
#include <type_traits>

#include <score/span.hpp>

/// @file Protocol between ILmControl (client in the State Manager) and the ControlServer of the Launch Manager on the
///       endpoint "lm/lm_control". The messages are fixed-size structs without padding bytes and are sent as their
///       raw bytes. Client and Launch Manager must come from the same release: there is no version field.

namespace score::mw::lifecycle::internal::lm_control
{

/// @brief Name of the Launch Manager's endpoint.
/// @details On Linux an abstract Unix domain socket of this name, on QNX the resource manager path
///          /mw_com/message_passing/lm/lm_control.
inline constexpr std::string_view kEndpoint{"lm/lm_control"};

/// @brief Size of a Run Target name on the wire, including the terminating null character.
inline constexpr std::size_t kRunTargetFieldSize{kMaxRunTargetNameLength + 1U};

/// @brief A Run Target name on the wire. Always null-terminated.
using WireRunTarget = std::array<char, kRunTargetFieldSize>;

/// @brief Command of a request.
enum class Command : std::uint8_t
{
    /// @brief Request the activation of a Run Target.
    kActivate = 1U,
    /// @brief Query the active Run Target. The client also sends it right after connecting: any reply proves that
    ///        the Launch Manager admitted the connection.
    kGetActive = 2U,
};

/// @brief Status of a reply.
enum class Status : std::uint8_t
{
    /// @brief The request succeeded.
    kOk = 0U,
    /// @brief The request failed; Reply::error tells why.
    kFailed = 1U,
    /// @brief The connection is not admitted (another State Manager was admitted first) or the request was malformed.
    ///        Nothing was done, and the connection is closed. Sent so that the client never waits for a reply that
    ///        does not come: on QNX the server cannot close the connection, and an error from the request callback
    ///        sends no reply.
    kRejected = 2U,
};

/// @brief Request from the client.
struct Request
{
    Command command;
    /// @brief kActivate only.
    ActivationType activation_type;
    /// @brief kActivate only: the requested Run Target.
    WireRunTarget run_target;
};

/// @brief Reply of the Launch Manager to a Request.
struct Reply
{
    /// @brief The ExecErrc value if status is Status::kFailed, 0 otherwise.
    std::int32_t error;
    Status status;
    /// @brief kGetActive only: the active Run Target.
    WireRunTarget run_target;
    /// @brief Explicit padding, always zero.
    std::array<std::uint8_t, 2> reserved;
};

/// @brief Notification of the Launch Manager when a Run Target activation settled.
struct ActivationResult
{
    RunTargetActivationSource source;
    /// @brief The activated Run Target.
    WireRunTarget run_target;
};

static_assert(
    std::is_trivially_copyable_v<Request> && std::has_unique_object_representations_v<Request>,
    "Request must not contain padding bytes");
static_assert(
    std::is_trivially_copyable_v<Reply> && std::has_unique_object_representations_v<Reply>,
    "Reply must not contain padding bytes");
static_assert(
    std::is_trivially_copyable_v<ActivationResult> && std::has_unique_object_representations_v<ActivationResult>,
    "ActivationResult must not contain padding bytes");
static_assert(sizeof(score::result::ErrorCode) == sizeof(std::int32_t), "ExecErrc must fit into Reply::error");

/// @brief Maximum message sizes of the endpoint.
inline constexpr std::uint32_t kMaxRequestSize{sizeof(Request)};
inline constexpr std::uint32_t kMaxReplySize{sizeof(Reply)};
inline constexpr std::uint32_t kMaxNotifySize{sizeof(ActivationResult)};

/// @brief Returns the raw bytes of @p message for sending.
template <class Message>
score::cpp::span<const std::uint8_t> bytesOf(const Message& message) noexcept
{
    static_assert(std::is_trivially_copyable_v<Message> && std::has_unique_object_representations_v<Message>);
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast) inspecting the object representation is intended
    return {reinterpret_cast<const std::uint8_t*>(&message), sizeof(Message)};
}

/// @brief Reads a message from received bytes.
/// @return The message, or std::nullopt if the size of @p bytes does not match the size of @p Message.
template <class Message>
std::optional<Message> messageFrom(score::cpp::span<const std::uint8_t> bytes) noexcept
{
    static_assert(std::is_trivially_copyable_v<Message> && std::has_unique_object_representations_v<Message>);
    if (bytes.size() != sizeof(Message))
    {
        return std::nullopt;
    }
    Message message{};
    std::memcpy(&message, bytes.data(), sizeof(Message));
    return message;
}

/// @brief Converts a Run Target name for the wire. Longer names are truncated; the result is null-terminated.
inline WireRunTarget toWire(std::string_view name) noexcept
{
    WireRunTarget wire{};
    const std::size_t length = std::min(name.size(), kMaxRunTargetNameLength);
    std::copy_n(name.data(), length, wire.begin());
    return wire;
}

/// @brief Reads a Run Target name from the wire. Stops at the first null character or at the end of the field.
inline RunTargetName fromWire(const WireRunTarget& wire) noexcept
{
    const auto end = std::find(wire.begin(), wire.end(), '\0');
    const auto length = static_cast<std::size_t>(std::distance(wire.begin(), end));
    return RunTargetName{std::string_view{wire.data(), std::min(length, kMaxRunTargetNameLength)}};
}

/// @brief Creates a reply with @p status and no error.
inline Reply makeReply(Status status) noexcept
{
    return Reply{0, status, WireRunTarget{}, {}};
}

/// @brief Creates a failure reply carrying @p error.
inline Reply makeFailure(ExecErrc error) noexcept
{
    return Reply{static_cast<std::int32_t>(error), Status::kFailed, WireRunTarget{}, {}};
}

}  // namespace score::mw::lifecycle::internal::lm_control

#endif  // SCORE_MW_LIFECYCLE_LM_CONTROL_PROTOCOL_HPP
