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
#ifndef SCORE_MW_LIFECYCLE_DETAILS_HEARTBEAT_LAYOUT_HPP_INCLUDED
#define SCORE_MW_LIFECYCLE_DETAILS_HEARTBEAT_LAYOUT_HPP_INCLUDED

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>

namespace score::mw::lifecycle
{

inline constexpr std::string_view kDefaultInstanceName{"launch_manager"};

namespace details
{

/// @brief Shared between the Launch Manager (writer) and IHeartbeatReader. Changing it breaks existing readers.
struct Heartbeat
{
    std::atomic<std::uint64_t> counter{0U};
};

static_assert(std::atomic<std::uint64_t>::is_always_lock_free, "The heartbeat counter must be lock-free.");
static_assert(std::is_standard_layout_v<Heartbeat>, "The heartbeat must have a stable layout.");

inline constexpr std::size_t kMaxInstanceNameLength{64U};

/// @return The shared memory region name of the instance, or std::nullopt if the instance name is invalid.
inline std::optional<std::string> heartbeatRegionName(std::string_view instance_name)
{
    const auto is_allowed = [](char c) {
        return ((c >= 'a') && (c <= 'z')) || ((c >= 'A') && (c <= 'Z')) || ((c >= '0') && (c <= '9')) || (c == '_') ||
               (c == '-');
    };
    if (instance_name.empty() || (instance_name.size() > kMaxInstanceNameLength) ||
        !std::all_of(instance_name.begin(), instance_name.end(), is_allowed))
    {
        return std::nullopt;
    }
    return "/" + std::string{instance_name} + "_heartbeat";
}

}  // namespace details
}  // namespace score::mw::lifecycle

#endif  // SCORE_MW_LIFECYCLE_DETAILS_HEARTBEAT_LAYOUT_HPP_INCLUDED
