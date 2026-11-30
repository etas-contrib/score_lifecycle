# *******************************************************************************
# Copyright (c) 2026 Contributors to the Eclipse Foundation
#
# See the NOTICE file(s) distributed with this work for additional
# information regarding copyright ownership.
#
# This program and the accompanying materials are made available under the
# terms of the Apache License Version 2.0 which is available at
# https://www.apache.org/licenses/LICENSE-2.0
#
# SPDX-License-Identifier: Apache-2.0
# *******************************************************************************
load("@rules_cc//cc:defs.bzl", "cc_library")
load("//tests/utils/bazel:unit_test.bzl", "lm_cc_test")

# Shared by the default watchdog (writer) and the heartbeat client (reader).
cc_library(
    name = "heartbeat_layout",
    hdrs = ["src/details/heartbeat_layout.hpp"],
    include_prefix = "score/mw/lifecycle",
    strip_include_prefix = "/score/launch_manager/src/lm_heartbeat/src",
    visibility = ["//score/launch_manager:__subpackages__"],
)

cc_library(
    name = "lm_heartbeat",
    srcs = ["src/details/iheartbeat_reader.cpp"],
    hdrs = [
        "src/details/heartbeat_reader_impl.hpp",
        "src/heartbeat_error.hpp",
        "src/iheartbeat_reader.hpp",
    ],
    include_prefix = "score/mw/lifecycle",
    strip_include_prefix = "/score/launch_manager/src/lm_heartbeat/src",
    visibility = ["//score/launch_manager:__subpackages__"],
    deps = [
        ":heartbeat_layout",
        "@score_baselibs//score/result",
        "@score_communication//score/memory/shared",
    ],
)

lm_cc_test(
    name = "heartbeat_layout_UT",
    srcs = ["src/details/heartbeat_layout_UT.cpp"],
    deps = [
        ":heartbeat_layout",
        "@googletest//:gtest_main",
    ],
)

lm_cc_test(
    name = "iheartbeat_reader_UT",
    srcs = ["src/details/iheartbeat_reader_UT.cpp"],
    deps = [
        ":lm_heartbeat",
        "@googletest//:gtest_main",
        "@score_communication//score/memory/shared",
        "@score_communication//score/memory/shared:shared_memory_factory_mock",
        "@score_communication//score/memory/shared:shared_memory_resource_mock",
    ],
)
