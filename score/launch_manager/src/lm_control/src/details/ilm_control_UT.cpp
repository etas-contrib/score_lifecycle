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

#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "score/mw/lifecycle/ilm_control.hpp"

namespace score::mw::lifecycle
{
namespace
{

constexpr std::string_view kValidSpecifier = "StateManager/LaunchManager/Instance";

/// @brief ILmControl that records the arguments of activate_run_target() and returns a scripted result.
class RecordingLmControl final : public ILmControl
{
  public:
    score::Result<void> wait_for_connection(std::chrono::milliseconds, const score::cpp::stop_token&) override
    {
        return {};
    }

    score::Result<void> activate_run_target(RunTargetName run_target_name, ActivationType activation_type) override
    {
        last_run_target_name = std::string{run_target_name.as_string_view()};
        last_activation_type = activation_type;
        if (next_error.has_value())
        {
            return score::MakeUnexpected(next_error.value());
        }
        return {};
    }

    score::Result<void> register_run_target_activation_callback(ActivationCallback) override
    {
        return {};
    }

    score::Result<RunTargetName> get_active_run_target() override
    {
        return RunTargetName{kValidSpecifier};
    }

    std::string last_run_target_name{};
    std::optional<ActivationType> last_activation_type{};
    std::optional<ExecErrc> next_error{};
};

class ILmControlUT : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        RecordProperty("TestType", "interface-test");
        RecordProperty("DerivationTechnique", "equivalence-classes");

        // The following two equivalence classes are tested here:
        // * Return a valid instance
        // * Return an error
        // The behaviour of the instance is tested in the LmControlImpl unit tests.
    }
};

TEST_F(ILmControlUT, ReturnsValidInstanceForANonEmptySpecifier)
{
    RecordProperty(
        "Description",
        "ILmControl::Create returns a valid instance for any non-empty instance specifier. It does not connect, so "
        "no Launch Manager is required.");

    auto result = ILmControl::Create(kValidSpecifier);

    ASSERT_TRUE(result.has_value());
    EXPECT_NE(result.value(), nullptr);
}

TEST_F(ILmControlUT, ReturnsInitErrorForInvalidSpecifier)
{
    RecordProperty(
        "Description", "ILmControl::Create returns kInvalidArguments error for an empty instance specifier.");

    auto result = ILmControl::Create("");

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), ExecErrc::kInvalidArguments);
}

TEST_F(ILmControlUT, DeprecatedBoolActivationMapsToActivationType)
{
    RecordProperty(
        "Description",
        "The deprecated activate_run_target(RunTargetName, bool) forwards the Run Target name, maps false to "
        "ActivationType::Queued and true to ActivationType::Forced.");

    RecordingLmControl lm_control{};
    ILmControl& client = lm_control;

    EXPECT_TRUE(client.activate_run_target("queued_run_target", false).has_value());
    EXPECT_EQ(lm_control.last_run_target_name, "queued_run_target");
    EXPECT_EQ(lm_control.last_activation_type, ActivationType::Queued);

    EXPECT_TRUE(client.activate_run_target("forced_run_target", true).has_value());
    EXPECT_EQ(lm_control.last_run_target_name, "forced_run_target");
    EXPECT_EQ(lm_control.last_activation_type, ActivationType::Forced);
}

TEST_F(ILmControlUT, DeprecatedBoolActivationForwardsError)
{
    RecordProperty("Description", "The deprecated activate_run_target(RunTargetName, bool) returns the error it gets.");

    RecordingLmControl lm_control{};
    lm_control.next_error = ExecErrc::kRequestQueueIsFull;
    ILmControl& client = lm_control;

    const auto result = client.activate_run_target("run_target", true);

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), ExecErrc::kRequestQueueIsFull);
}

}  // namespace
}  // namespace score::mw::lifecycle
