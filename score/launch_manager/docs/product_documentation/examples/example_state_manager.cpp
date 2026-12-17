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

#include <score/mw/lifecycle/ilm_control.hpp>
#include <score/mw/lifecycle/report_running.h>
#include <unistd.h>
#include <stdlib.h>
#include <atomic>
#include <chrono>
#include <csignal>
#include <iostream>
#include <memory>
#include <string_view>
#include <utility>
#include <vector>

#include "score/mw/lifecycle/fixed_string.hpp"
#include "score/mw/lifecycle/run_target_activation_source.hpp"
#include "score/result/error.h"
#include "score/result/result.h"

using namespace std::literals::chrono_literals;

/// Used to signal if the startup run target switch was succesfull.
std::atomic<bool> startup_finished{false};

/// Used if a termination was requested from a signal.
volatile std::sig_atomic_t exitRequested{0};

void signalHandler(int /*signal*/)
{
    exitRequested = 1;
}

int main()
{
    // register signal handler
    if (std::signal(SIGTERM, signalHandler) == SIG_ERR)
    {
        std::cerr << "Failed to register SIGTERM handler" << std::endl;
        return EXIT_FAILURE;
    }

    // create a client; the instance specifier must not be empty, its value is ignored
    auto client_result = score::mw::lifecycle::ILmControl::Create("StateManager/LaunchManager/Instance");
    if (!client_result.has_value())
    {
        std::cerr << "Failed to create client " << client_result.error() << std::endl;
        return EXIT_FAILURE;
    }

    // get the client from the result
    std::unique_ptr<score::mw::lifecycle::ILmControl> client = std::move(client_result).value();

    // register a method that gets called when a run target is switched
    const auto register_result = client->register_run_target_activation_callback(
        []([[maybe_unused]] score::mw::lifecycle::RunTargetActivationSource source,
           score::mw::lifecycle::RunTargetName target) {
            // signal that the startup was completed
            if (source == score::mw::lifecycle::RunTargetActivationSource::kInitialActivation)
            {
                std::cout << "Initial activation succesfull! activated run target " << target << std::endl;
                startup_finished.store(true);
            }
            else
            {
                std::cout << "Successfully activated Run Target " << target << std::endl;
            }
        });
    if (!register_result.has_value())
    {
        std::cerr << "Failed to register activation callback " << register_result.error() << std::endl;
        return EXIT_FAILURE;
    }

    // connect to the Launch Manager before reporting kRunning: results are not buffered, so the result of the initial
    // activation would be missed otherwise
    const auto connection_result = client->wait_for_connection(std::chrono::seconds{1});
    if (!connection_result.has_value())
    {
        std::cerr << "Failed to connect to the Launch Manager " << connection_result.error() << std::endl;
        return EXIT_FAILURE;
    }

    // report running to LM
    score::mw::lifecycle::report_running();

    // This activation will be queued until the initial run target activation is complete
    const auto result = client->activate_run_target(
        score::mw::lifecycle::RunTargetName{"Running"}, score::mw::lifecycle::ActivationType::Queued);
    if (result.has_value())
    {
        std::cout << "Successfully requested Run Target " << std::endl;
    }
    else
    {
        std::cerr << "Requesting Run Target "
                  << " failed with error: " << result.error().Message() << std::endl;
    }

    // wait until lm wants to terminate
    while (exitRequested == 0)
    {
        pause();
    }

    return EXIT_SUCCESS;
}
