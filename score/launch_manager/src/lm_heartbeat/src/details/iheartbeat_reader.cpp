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
#include "score/mw/lifecycle/iheartbeat_reader.hpp"

#include "score/mw/lifecycle/details/heartbeat_layout.hpp"
#include "score/mw/lifecycle/details/heartbeat_reader_impl.hpp"
#include "score/mw/lifecycle/heartbeat_error.hpp"

#include "score/memory/shared/shared_memory_factory.h"

#include <memory>
#include <utility>

namespace score::mw::lifecycle
{

score::Result<std::unique_ptr<IHeartbeatReader>> IHeartbeatReader::Open(std::string_view instance_name) noexcept
{
    const auto region_name = details::heartbeatRegionName(instance_name);
    if (!region_name.has_value())
    {
        return score::MakeUnexpected(HeartbeatErrc::kInvalidInstanceName);
    }

    auto resource = score::memory::shared::SharedMemoryFactory::Open(*region_name, false);
    if ((resource == nullptr) || (resource->getUsableBaseAddress() == nullptr))
    {
        return score::MakeUnexpected(HeartbeatErrc::kNotAvailable);
    }
    return std::unique_ptr<IHeartbeatReader>{std::make_unique<internal::HeartbeatReaderImpl>(std::move(resource))};
}

}  // namespace score::mw::lifecycle
