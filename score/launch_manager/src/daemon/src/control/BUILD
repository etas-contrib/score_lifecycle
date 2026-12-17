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

cc_library(
    name = "control_server",
    srcs = ["control_server.cpp"],
    hdrs = ["control_server.hpp"],
    include_prefix = "score/mw/launch_manager/control",
    strip_include_prefix = "/score/launch_manager/src/daemon/src/control",
    visibility = ["//score/launch_manager/src/daemon:__pkg__"],
    deps = [
        "//score/launch_manager:error",
        "//score/launch_manager/src/daemon/src/common:client_identities",
        "//score/launch_manager/src/daemon/src/common:identifier_hash",
        "//score/launch_manager/src/daemon/src/common:log",
        "//score/launch_manager/src/daemon/src/process_group_manager:irun_target_control",
        "//score/launch_manager/src/lm_control:lm_control_api",
        "//score/launch_manager/src/lm_control:lm_control_protocol",
        "@score_baselibs//score/language/futurecpp",
        "@score_communication//score/message_passing",
    ],
)

lm_cc_test(
    name = "control_server_UT",
    srcs = ["control_server_UT.cpp"],
    deps = [
        ":control_server",
        "//score/launch_manager:error",
        "//score/launch_manager/src/daemon/src/common:client_identities",
        "//score/launch_manager/src/daemon/src/common:identifier_hash",
        "//score/launch_manager/src/daemon/src/process_group_manager:irun_target_control",
        "//score/launch_manager/src/lm_control",
        "//score/launch_manager/src/lm_control:lm_control_protocol",
        "@googletest//:gtest_main",
        "@score_communication//score/message_passing",
        "@score_communication//score/message_passing:mock",
    ],
)
