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

#ifndef SCORE_MW_LAUNCH_MANAGER_WATCHDOG_DEFAULT_DEFAULT_WATCHDOG_HPP_INCLUDED
#define SCORE_MW_LAUNCH_MANAGER_WATCHDOG_DEFAULT_DEFAULT_WATCHDOG_HPP_INCLUDED

#include "score/mw/launch_manager/watchdog/iwatchdog.hpp"
#include "score/mw/lifecycle/details/heartbeat_layout.hpp"

#include "score/memory/shared/i_shared_memory_resource.h"

#include <memory>
#include <string>

namespace score::mw::lifecycle::internal::watchdog
{

using Heartbeat = score::mw::lifecycle::details::Heartbeat;

/// @brief Default watchdog implementation.
/// @details Does not service any hardware watchdog. Instead, it publishes a heartbeat counter in shared memory, which
/// can be read with IHeartbeatReader (//score/launch_manager:heartbeat_cc).
///
/// The default watchdog does not reset the machine. The Launch Manager can only detect some failures itself, so the
/// integrator is responsible for an external monitor (e.g. observing the heartbeat or the Launch Manager process)
/// that brings the system into a safe state.
class DefaultWatchdog final : public IWatchdog
{
  public:
    /// @param heartbeat_path Name of the heartbeat shared memory region.
    explicit DefaultWatchdog(std::string heartbeat_path);

    /// @brief Creates the heartbeat shared memory region. A stale region left by a previous run is removed first.
    /// @return false if the region cannot be created.
    bool init() noexcept override;

    /// @brief Increments the heartbeat counter.
    void serviceWatchdog() noexcept override;

    /// @brief Removes the heartbeat shared memory region.
    void deinit() noexcept override;

  private:
    std::string heartbeat_path_;
    std::shared_ptr<score::memory::shared::ISharedMemoryResource> heartbeat_resource_{};
    /// @brief Points into heartbeat_resource_. nullptr before init() and after deinit().
    Heartbeat* heartbeat_{nullptr};
};

}  // namespace score::mw::lifecycle::internal::watchdog

#endif  // SCORE_MW_LAUNCH_MANAGER_WATCHDOG_DEFAULT_DEFAULT_WATCHDOG_HPP_INCLUDED
