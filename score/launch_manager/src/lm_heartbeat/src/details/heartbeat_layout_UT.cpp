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
#include "score/mw/lifecycle/details/heartbeat_layout.hpp"

#include <gtest/gtest.h>

#include <string>

namespace score::mw::lifecycle::details
{
namespace
{

TEST(HeartbeatRegionNameTest, DefaultInstance_KeepsCompatibleRegionName)
{
    RecordProperty("Description", "The default instance uses the region name existing readers rely on.");
    EXPECT_EQ(heartbeatRegionName(kDefaultInstanceName), "/launch_manager_heartbeat");
}

TEST(HeartbeatRegionNameTest, ValidInstanceName_IsMappedToRegionName)
{
    RecordProperty("Description", "Letters, digits, '_' and '-' are allowed up to the maximum length.");
    EXPECT_EQ(heartbeatRegionName("Lm_2-b"), "/Lm_2-b_heartbeat");
    EXPECT_TRUE(heartbeatRegionName(std::string(kMaxInstanceNameLength, 'a')).has_value());
}

TEST(HeartbeatRegionNameTest, InvalidInstanceName_IsRejected)
{
    RecordProperty("Description", "Empty, too long names and names with other characters are rejected.");
    EXPECT_FALSE(heartbeatRegionName("").has_value());
    EXPECT_FALSE(heartbeatRegionName(std::string(kMaxInstanceNameLength + 1U, 'a')).has_value());
    EXPECT_FALSE(heartbeatRegionName("lm/other").has_value());
    EXPECT_FALSE(heartbeatRegionName("lm.1").has_value());
    EXPECT_FALSE(heartbeatRegionName("lm 1").has_value());
}

}  // namespace
}  // namespace score::mw::lifecycle::details
