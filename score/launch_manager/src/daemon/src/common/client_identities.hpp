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

#ifndef SCORE_LCM_CLIENT_IDENTITIES_HPP_INCLUDED
#define SCORE_LCM_CLIENT_IDENTITIES_HPP_INCLUDED

#include <sys/types.h>
#include <optional>

#include "score/mw/launch_manager/common/identifier_hash.hpp"

namespace score::mw::lifecycle::internal
{

/// @brief Tells which component a process was launched for.
/// @details Used by IPC endpoints of the Launch Manager to identify a connecting process by the pid the kernel reports
///          for the connection.
class IClientIdentities
{
  public:
    virtual ~IClientIdentities() = default;

    /// @brief Identify a process by its pid.
    /// @details Thread-safe.
    /// @param pid The process ID to look up.
    /// @return The component the process was launched for, or std::nullopt if the Launch Manager does not track a
    ///         process with this pid (not launched by the Launch Manager, not tracked yet, or already terminated).
    [[nodiscard]] virtual std::optional<IdentifierHash> identify(pid_t pid) const = 0;

  protected:
    IClientIdentities() = default;
    IClientIdentities(const IClientIdentities&) = default;
    IClientIdentities(IClientIdentities&&) = default;
    IClientIdentities& operator=(const IClientIdentities&) = default;
    IClientIdentities& operator=(IClientIdentities&&) = default;
};

}  // namespace score::mw::lifecycle::internal

#endif  // SCORE_LCM_CLIENT_IDENTITIES_HPP_INCLUDED
