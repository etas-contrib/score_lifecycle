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

#include "score/memory/shared/shared_memory_factory.h"
#include "score/memory/shared/shared_memory_factory_mock.h"
#include "score/memory/shared/shared_memory_resource_mock.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstddef>
#include <memory>
#include <new>

namespace score::mw::lifecycle
{
namespace
{

using score::memory::shared::SharedMemoryFactory;
using score::memory::shared::SharedMemoryFactoryMock;
using score::memory::shared::SharedMemoryResourceMock;
using ::testing::_;
using ::testing::Eq;
using ::testing::NiceMock;
using ::testing::Return;
using ::testing::StrictMock;

class HeartbeatReaderTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        SharedMemoryFactory::InjectMock(&factory_mock_);
        ON_CALL(*resource_mock_, getUsableBaseAddress()).WillByDefault(Return(static_cast<void*>(storage_)));
    }

    void TearDown() override
    {
        // The injected mock is process-global, so it must not outlive this fixture.
        SharedMemoryFactory::InjectMock(nullptr);
    }

    details::Heartbeat& heartbeat()
    {
        return *heartbeat_;
    }

    StrictMock<SharedMemoryFactoryMock> factory_mock_{};
    std::shared_ptr<NiceMock<SharedMemoryResourceMock>> resource_mock_{
        std::make_shared<NiceMock<SharedMemoryResourceMock>>()};
    alignas(details::Heartbeat) std::byte storage_[sizeof(details::Heartbeat)]{};
    details::Heartbeat* heartbeat_{new (storage_) details::Heartbeat{}};
};

TEST_F(HeartbeatReaderTest, Open_DefaultInstance_ReadsHeartbeat)
{
    RecordProperty("Description", "Open() opens the default region read-only and Read() returns the counter.");
    EXPECT_CALL(factory_mock_, Open(Eq("/launch_manager_heartbeat"), false, _)).WillOnce(Return(resource_mock_));

    auto reader = IHeartbeatReader::Open();
    ASSERT_TRUE(reader.has_value()) << reader.error().Message();

    EXPECT_EQ((*reader)->Read(), 0U);
    heartbeat().counter.store(42U);
    EXPECT_EQ((*reader)->Read(), 42U);
}

TEST_F(HeartbeatReaderTest, Open_GivenInstance_OpensRegionOfInstance)
{
    RecordProperty("Description", "Open() opens the region of the given instance.");
    EXPECT_CALL(factory_mock_, Open(Eq("/lm_2_heartbeat"), false, _)).WillOnce(Return(resource_mock_));

    EXPECT_TRUE(IHeartbeatReader::Open("lm_2").has_value());
}

TEST_F(HeartbeatReaderTest, Open_InvalidInstanceName_Fails)
{
    RecordProperty("Description", "Open() rejects an invalid instance name without accessing shared memory.");
    // StrictMock: any call to the factory fails the test.
    const auto reader = IHeartbeatReader::Open("lm/1");

    ASSERT_FALSE(reader.has_value());
    EXPECT_EQ(reader.error(), HeartbeatErrc::kInvalidInstanceName);
}

TEST_F(HeartbeatReaderTest, Open_RegionDoesNotExist_Fails)
{
    RecordProperty("Description", "Open() fails if the Launch Manager has not created the region.");
    EXPECT_CALL(factory_mock_, Open(_, false, _)).WillOnce(Return(nullptr));

    const auto reader = IHeartbeatReader::Open();

    ASSERT_FALSE(reader.has_value());
    EXPECT_EQ(reader.error(), HeartbeatErrc::kNotAvailable);
}

}  // namespace
}  // namespace score::mw::lifecycle
