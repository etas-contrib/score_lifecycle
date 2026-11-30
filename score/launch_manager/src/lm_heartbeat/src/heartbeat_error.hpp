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
#ifndef SCORE_MW_LIFECYCLE_HEARTBEAT_ERROR_HPP_INCLUDED
#define SCORE_MW_LIFECYCLE_HEARTBEAT_ERROR_HPP_INCLUDED

#include "score/result/result.h"

#include <string_view>

namespace score::mw::lifecycle
{

enum class HeartbeatErrc : score::result::ErrorCode
{
    kInvalidInstanceName = 1,
    kNotAvailable = 2,
};

class HeartbeatErrorDomain final : public score::result::ErrorDomain
{
  public:
    [[nodiscard]] std::string_view MessageFor(const score::result::ErrorCode& code) const noexcept override
    {
        switch (static_cast<HeartbeatErrc>(code))
        {
            case HeartbeatErrc::kInvalidInstanceName:
                return "The instance name is invalid";
            case HeartbeatErrc::kNotAvailable:
                return "The heartbeat of the Launch Manager instance is not available";
            default:
                return "Unknown error";
        }
    }
};

inline constexpr HeartbeatErrorDomain g_HeartbeatErrorDomain{};

constexpr score::result::Error MakeError(HeartbeatErrc code, const std::string_view user_message = "") noexcept
{
    return score::result::Error{static_cast<score::result::ErrorCode>(code), g_HeartbeatErrorDomain, user_message};
}

}  // namespace score::mw::lifecycle

#endif  // SCORE_MW_LIFECYCLE_HEARTBEAT_ERROR_HPP_INCLUDED
