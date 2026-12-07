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
/*
 * One-shot process which asks Launch Manager to activate a Run Target using the Control API, then exits.
 * Used to chain Run Targets together in performance tests, so that launching the startup Run Target
 * triggers a sequence of transitions through every Run Target in the configuration.
 *
 * --target <name>    Run Target to switch to (required)
 * --delay <seconds>  Optional delay before requesting the switch, to help with transition timing
 */

#include "tests/utils/test_helper/arg_parser.hpp"
#include <score/mw/lifecycle/ilm_control.hpp>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string_view>
#include <thread>

namespace
{
using HelpType = bool;
using DelayType = std::uint64_t;

struct HelpArg
{
    static constexpr std::string_view name = "--help";
    using type = HelpType;
};

struct DelayArg
{
    static constexpr std::string_view name = "--delay";
    using type = DelayType;
    static constexpr type default_value = 0;
};

constexpr std::string_view kTargetArgName = "--target";
}  // namespace

int main(int argc, char** argv)
{
    using namespace score::mw::lifecycle;

    const auto [help, delay_seconds] = test::ParseArgs<HelpArg, DelayArg>(argc, argv);

    if (help)
    {
        std::printf("Usage: ./switch_run_target --target <run_target> [--delay <seconds>] [--help]\n");
        std::printf("  --target  Run Target to switch to (required)\n");
        std::printf("  --delay   Seconds to wait before requesting the switch (default: 0)\n");
        std::printf("  --help    Show this help message\n");
        return 0;
    }

    const char* target = test::FindArg(argc, argv, kTargetArgName);
    if (target == nullptr || std::string_view{target}.empty())
    {
        std::fprintf(stderr, "Error: --target is required\n");
        return 1;
    }
    if (std::string_view{target}.size() > kMaxRunTargetNameLength)
    {
        std::fprintf(stderr, "Error: --target exceeds %zu characters\n", kMaxRunTargetNameLength);
        return 1;
    }

    if (delay_seconds > 0)
    {
        std::this_thread::sleep_for(std::chrono::seconds(delay_seconds));
    }

    auto client_result = ILmControl::Create("StateManager/LaunchManager/Instance");
    if (!client_result.has_value())
    {
        std::fprintf(stderr, "Error: failed to create ILmControl: %s\n", client_result.error().Message().data());
        return 1;
    }
    auto client = std::move(client_result).value();

    const auto connection_result = client->wait_for_connection();
    if (!connection_result.has_value())
    {
        std::fprintf(
            stderr, "Error: failed to connect to Launch Manager: %s\n", connection_result.error().Message().data());
        return 1;
    }

    const auto activate_result = client->activate_run_target(RunTargetName{std::string_view{target}});
    if (!activate_result.has_value())
    {
        std::fprintf(stderr, "Error: failed to activate '%s': %s\n", target, activate_result.error().Message().data());
        return 1;
    }

    std::printf("Requested switch to Run Target '%s'\n", target);
    return 0;
}
