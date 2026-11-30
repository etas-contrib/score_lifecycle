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
#ifndef SCORE_MW_LIFECYCLE_DETAILS_HEARTBEAT_READER_IMPL_HPP_INCLUDED
#define SCORE_MW_LIFECYCLE_DETAILS_HEARTBEAT_READER_IMPL_HPP_INCLUDED

#include "score/mw/lifecycle/details/heartbeat_layout.hpp"
#include "score/mw/lifecycle/iheartbeat_reader.hpp"

#include "score/memory/shared/i_shared_memory_resource.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <utility>

namespace score::mw::lifecycle::internal
{

class HeartbeatReaderImpl final : public IHeartbeatReader
{
  public:
    explicit HeartbeatReaderImpl(std::shared_ptr<score::memory::shared::ISharedMemoryResource> resource) noexcept
        : resource_{std::move(resource)},
          // The heartbeat is the only object in the region, at the start of the usable memory (not of the region).
          heartbeat_{static_cast<const details::Heartbeat*>(resource_->getUsableBaseAddress())}
    {
    }

    std::uint64_t Read() const noexcept override
    {
        return heartbeat_->counter.load(std::memory_order_relaxed);
    }

  private:
    std::shared_ptr<score::memory::shared::ISharedMemoryResource> resource_;
    const details::Heartbeat* heartbeat_;
};

}  // namespace score::mw::lifecycle::internal

#endif  // SCORE_MW_LIFECYCLE_DETAILS_HEARTBEAT_READER_IMPL_HPP_INCLUDED
