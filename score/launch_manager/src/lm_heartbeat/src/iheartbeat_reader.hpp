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
#ifndef SCORE_MW_LIFECYCLE_IHEARTBEAT_READER_HPP_INCLUDED
#define SCORE_MW_LIFECYCLE_IHEARTBEAT_READER_HPP_INCLUDED

#include "score/mw/lifecycle/details/heartbeat_layout.hpp"
#include "score/mw/lifecycle/heartbeat_error.hpp"  // IWYU pragma: export
#include "score/result/result.h"

#include <cstdint>
#include <memory>
#include <string_view>

namespace score::mw::lifecycle
{

/// @brief Public interface for reading the heartbeat of the Launch Manager.
///
/// The heartbeat is a counter in shared memory, which the default watchdog implementation of the Launch Manager
/// increments once per main loop iteration. As long as it increases, the Launch Manager is considered
/// healthy. Callers obtain an instance via IHeartbeatReader::Open().
///
/// @par Usage
/// ```cpp
/// auto result = IHeartbeatReader::Open();
/// if (!result.has_value()) { /* handle error */ }
/// std::unique_ptr<IHeartbeatReader> reader = std::move(result).value();
/// const std::uint64_t heartbeat = reader->Read();
/// ```
///
class IHeartbeatReader
{
  public:
    /// @brief Factory method - open the heartbeat of a Launch Manager instance.
    ///
    /// The reader stays bound to the Launch Manager that was running when it was opened. If that Launch Manager
    /// terminates, the heartbeat does not increase anymore.
    ///
    /// @pre The Launch Manager runs with the default watchdog implementation. Custom implementations do not provide
    ///      the heartbeat.
    ///
    /// @param[in] instance_name  Name of the Launch Manager instance.
    ///                           Currently, only the default instance is supported.
    ///
    /// @returns A unique_ptr to the IHeartbeatReader instance on success.
    ///
    /// @error kInvalidInstanceName instance_name is not a valid instance name.
    /// @error kNotAvailable The heartbeat does not exist, e.g. because the Launch Manager has not started yet.
    static score::Result<std::unique_ptr<IHeartbeatReader>> Open(
        std::string_view instance_name = kDefaultInstanceName) noexcept;

    /// @brief Virtual destructor for safe deletion through this interface.
    virtual ~IHeartbeatReader() = default;

    // Non-copyable and non-movable.
    // Transfer ownership via std::unique_ptr<IHeartbeatReader> instead.
    IHeartbeatReader(const IHeartbeatReader&) = delete;
    IHeartbeatReader& operator=(const IHeartbeatReader&) = delete;
    IHeartbeatReader(IHeartbeatReader&&) = delete;
    IHeartbeatReader& operator=(IHeartbeatReader&&) = delete;

    /// @brief Read the current heartbeat.
    ///
    /// Lock-free and does not block.
    ///
    /// @returns The current value of the heartbeat counter. Only changes of the value are meaningful, not the value
    ///          itself.
    virtual std::uint64_t Read() const noexcept = 0;

  protected:
    IHeartbeatReader() = default;
};

}  // namespace score::mw::lifecycle

#endif  // SCORE_MW_LIFECYCLE_IHEARTBEAT_READER_HPP_INCLUDED
