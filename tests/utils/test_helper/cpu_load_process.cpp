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
 * This process will act as a CPU load.
 * This is useful for performance testing, where a realistic CPU load is required
 * to represent a real world calculation. CPU utilization is controlled by the duty cycle argument.
 * We use a prime number algorithm, this is chosen
 * over alternatives such as CRC, fibonacci, SHA because it cannot easily be optimized by specific hardware instructions
 * or vectorization.
 *
 * Memory utilization is bounded to MEMORY_LIMIT.
 * The standard algorithm uses O(N) memory, which is not suitable for memory constrained devices.
 * To address this we can use a segmented "Sieve of Eratosthenes" algorithm,
 * where we can introduce memory bounds.
 *
 * An optional parameter can be passed to configure the maximum prime to calculate (--max-prime).
 * The process will continuously calculate primes until the timeout is reached (--timeout),
 * or the configured number of iterations (--iterations) is reached.
 */

#include "tests/utils/test_helper/arg_parser.hpp"
#include <score/mw/lifecycle/report_running.h>
#include <score/stop_token.hpp>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <thread>
#include <vector>

// Define types for configurable parameters
using HelpType = bool;
using PrimeType = std::uint64_t;
using TimeoutType = std::uint64_t;
using IterationsType = std::uint64_t;
using ReportRunningType = bool;
using DutyCycleType = std::uint32_t;

// Define default values
static constexpr PrimeType DEFAULT_MAX_PRIME = 1'000'000;
static constexpr TimeoutType DEFAULT_TIMEOUT_SECONDS = 0;
static constexpr TimeoutType DEFAULT_ITERATIONS = 0;
static constexpr DutyCycleType DEFAULT_DUTY_CYCLE = 100;
static constexpr std::size_t MEMORY_LIMIT = 1024 * 64;  // 64KiB

using namespace std::chrono_literals;

namespace
{
/// @brief Program argument for help menu
struct HelpArg
{
    static constexpr std::string_view name = "--help";
    using type = HelpType;
};

/// @brief Program argument for maximum limit of prime calculation
struct MaxPrimeArg
{
    static constexpr std::string_view name = "--prime-max";
    using type = PrimeType;
    static constexpr type default_value = DEFAULT_MAX_PRIME;
};

/// @brief Program argument for timeout in seconds
struct TimeoutArg
{
    static constexpr std::string_view name = "--timeout";
    using type = TimeoutType;
    static constexpr type default_value = DEFAULT_TIMEOUT_SECONDS;
};

/// @brief Program argument for number of iterations
struct IterationsArg
{
    static constexpr std::string_view name = "--iterations";
    using type = IterationsType;
    static constexpr type default_value = DEFAULT_ITERATIONS;
};

/// @brief Program argument to report running state using LM API
struct ReportRunningArg
{
    static constexpr std::string_view name = "--report-running";
    using type = ReportRunningType;
};

/// @brief Program argument for duty cycle percentage (1 to 100)
struct DutyCycleArg
{
    static constexpr std::string_view name = "--duty-cycle";
    using type = DutyCycleType;
    static constexpr type default_value = DEFAULT_DUTY_CYCLE;
};

score::cpp::stop_source* global_stop_source = nullptr;
std::condition_variable cv_shutdown;
std::mutex mutex_shutdown;

/// @brief Signal handler callback
void signal_handler(int)
{
    if (global_stop_source != nullptr)
    {
        global_stop_source->request_stop();
    }
}
}  // namespace

void simpleSieve(int limit, std::vector<int>& primes, const score::cpp::stop_token& stop_token)
{
    std::vector<bool> isPrime(limit + 1, true);
    for (int p = 2; p * p <= limit; p++)
    {
        if (stop_token.stop_requested())
        {
            return;
        }

        if (isPrime[p])
        {
            for (int i = p * p; i <= limit; i += p)
            {
                isPrime[i] = false;
            }
        }
    }
    for (int p = 2; p <= limit; p++)
    {
        if (isPrime[p])
        {
            primes.push_back(p);
        }
    }
}

/// @brief This is a segmented "Sieve of Eratosthenes" algorithm, which calculates prime numbers up to a limit.
/// @details
///
std::uint64_t calcPrimes(PrimeType n, const score::cpp::stop_token& stop_token)
{
    std::uint64_t number_of_primes = 0U;

    int limit = static_cast<int>(std::sqrt(n)) + 1;
    if (limit > static_cast<int>(MEMORY_LIMIT))
    {
        limit = MEMORY_LIMIT;
    }

    std::vector<int> primes;
    primes.reserve(limit);

    simpleSieve(limit, primes, stop_token);

    if (stop_token.stop_requested())
    {
        return 0;
    }

    long long low = limit + 1;
    long long high = 2 * limit;

    // Count primes found in the initial simple sieve
    number_of_primes += primes.size();

    // Process one segment of size 'limit' at a time
    while (low <= static_cast<long long>(n))
    {
        if (stop_token.stop_requested())
        {
            return 0;
        }

        if (high >= static_cast<long long>(n))
        {
            high = n;
        }

        // isPrime array for the current segment [low, high]
        std::vector<bool> isPrime(high - low + 1, true);

        // Mark multiples of primes found in simpleSieve
        for (size_t i = 0; i < primes.size(); i++)
        {
            if (stop_token.stop_requested())
            {
                return 0;
            }
            int p = primes[i];

            // Find the minimum number in [low, high] that is a multiple of p
            long long base = (low / p) * p;
            if (base < low)
            {
                base += p;
            }
            if (base == p)
            {
                base += p;
            }

            // Mark all multiples of p in [low, high] as composite (false)
            for (long long j = base; j <= high; j += p)
            {
                isPrime[j - low] = false;
            }
        }

        // Count primes found in the current segment
        for (long long i = low; i <= high; i++)
        {
            if (isPrime[i - low])
            {
                number_of_primes++;
            }
        }

        // Slide the window to the next segment
        low = low + limit;
        high = high + limit;
    }

    return number_of_primes;
}

int main(int argc, char** argv)
{
    std::signal(SIGTERM, signal_handler);
    std::signal(SIGINT, signal_handler);

    auto [help, max_prime, timeout_seconds, iterations, report_running_enabled, duty_cycle] = score::mw::lifecycle::
        test::ParseArgs<HelpArg, MaxPrimeArg, TimeoutArg, IterationsArg, ReportRunningArg, DutyCycleArg>(argc, argv);

    if (help)
    {
        std::printf(
            "Usage: ./cpu_load_process [--help] [--prime-max <max_prime>] [--timeout <seconds> | "
            "--iterations <count>] [--report-running] [--duty-cycle <1-100>]\n");
        std::printf("  --help            Show this help message\n");
        std::printf(
            "  --prime-max       Maximum prime number to calculate (default: %llu)\n",
            static_cast<unsigned long long>(DEFAULT_MAX_PRIME));
        std::printf(
            "  --timeout         Timeout in seconds (default: %lu if no iterations specified)\n",
            DEFAULT_TIMEOUT_SECONDS);
        std::printf("  --iterations      Number of iterations to run\n");
        std::printf("  --report-running  Report running status via LM API before execution\n");
        std::printf("  --duty-cycle      Target CPU utilization percentage 1-100 (default: %u)\n", DEFAULT_DUTY_CYCLE);
        std::printf("\nNote: Only one of --timeout or --iterations can be specified.\n");
        return 0;
    }

    // Validate that only one of timeout or iterations is specified
    const bool timeout_specified = timeout_seconds > 0;
    const bool iterations_specified = iterations > 0;
    if (timeout_specified && iterations_specified)
    {
        std::fprintf(stderr, "Error: Cannot specify both --timeout and --iterations\n");
        return 1;
    }

    // Validate duty cycle limits
    if (duty_cycle < 1 || duty_cycle > 100)
    {
        std::fprintf(stderr, "Error: --duty-cycle must be an integer between 1 and 100\n");
        return 1;
    }

    // Default to timeout mode if neither specified
    if (!timeout_specified && !iterations_specified)
    {
        timeout_seconds = DEFAULT_TIMEOUT_SECONDS;
    }

    // Report running to Lifecycle Management API if requested before starting any load
    if (report_running_enabled)
    {
        std::cout << "Reporting running state to LM API...\n";
        score::mw::lifecycle::report_running();
    }

    score::cpp::stop_source stop_source;
    score::cpp::stop_token stop_token = stop_source.get_token();
    global_stop_source = &stop_source;

    std::thread timeout_thread;
    const bool use_timeout_mode = timeout_seconds > 0;
    if (use_timeout_mode)
    {
        std::cout << "Segmented Sieve of Eratosthenes (Max Prime = " << max_prime << ", Timeout = " << timeout_seconds
                  << "s, Duty Cycle = " << duty_cycle << "%)\n";

        // Start a thread that sleeps adaptively and requests stop
        timeout_thread = std::thread([&stop_source, stop_token, timeout_seconds]() {
            std::unique_lock<std::mutex> lock(mutex_shutdown);
            // Wait up to timeout_seconds OR until notified via signal handler
            cv_shutdown.wait_for(lock, std::chrono::seconds(timeout_seconds), [&stop_token]() {
                return stop_token.stop_requested();
            });
            stop_source.request_stop();
        });
    }
    else
    {
        std::cout << "Segmented Sieve of Eratosthenes (Max Prime = " << max_prime << ", Iterations = " << iterations
                  << ", Duty Cycle = " << duty_cycle << "%)\n";
    }

    // By defining this as volatile, we force the compiler to write to this variable each iteration,
    // preventing the entire calculation being optimized away
    volatile std::uint64_t last_successful_result = 0U;
    std::uint64_t iteration_count = 0U;

    // Continuously calculate primes until timeout, iteration limit, or SIGTERM/SIGINT is received
    while (!stop_token.stop_requested())
    {
        auto start_time = std::chrono::steady_clock::now();
        std::uint64_t result = calcPrimes(max_prime, stop_token);
        auto end_time = std::chrono::steady_clock::now();

        if (result > 0)
        {
            last_successful_result = result;
            iteration_count++;

            // Add sleep to control duty cycle if less than 100% is configured
            if (duty_cycle < 100)
            {
                auto compute_duration = std::chrono::duration_cast<std::chrono::microseconds>(end_time - start_time);

                // Formula: Sleep duration = Compute duration * ((100 - DutyCycle) / DutyCycle)
                double sleep_ratio = static_cast<double>(100 - duty_cycle) / static_cast<double>(duty_cycle);
                double total_sleep_us = static_cast<double>(compute_duration.count()) * sleep_ratio;
                auto sleep_duration = std::chrono::microseconds(static_cast<std::int64_t>(total_sleep_us));

                // Sleep in small increments to remain highly responsive to incoming stop signals
                auto sleep_start = std::chrono::steady_clock::now();
                while (!stop_token.stop_requested() &&
                       (std::chrono::steady_clock::now() - sleep_start) < sleep_duration)
                {
                    std::this_thread::sleep_for(1ms);
                }
            }

            // Check if we've reached the iteration limit (iterations mode only)
            if (!use_timeout_mode && iteration_count >= iterations)
            {
                break;
            }
        }
    }

    // Reset signal handlers to default behavior to avoid recursion issues
    std::signal(SIGTERM, SIG_DFL);
    std::signal(SIGINT, SIG_DFL);
    global_stop_source = nullptr;
    cv_shutdown.notify_all();

    if (timeout_thread.joinable())
    {
        timeout_thread.join();
    }

    std::cout << "\nDone! Completed " << iteration_count << " iterations. Last result: " << last_successful_result
              << " primes\n";

    return 0;
}
