// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "hip_library.hpp"

#include <catch2/catch_test_macros.hpp>

TEST_CASE("The HIP loader skips missing libraries and checks the requested symbol", "[hip_library]") {
    using kr::amd_bvh::detail::exports_symbol;
#ifdef _WIN32
    constexpr auto missing = L"kr_missing_hip_library.dll";
    constexpr auto library = L"kernel32.dll";
    constexpr auto symbol = "GetCurrentProcessId";
#else
    constexpr auto missing = "libkr_missing_hip_library.so";
#ifdef __APPLE__
    constexpr auto library = "/usr/lib/libSystem.B.dylib";
#else
    constexpr auto library = "libc.so.6";
#endif
    constexpr auto symbol = "getpid";
#endif
    CHECK_FALSE(exports_symbol({missing}, symbol));
    CHECK_FALSE(exports_symbol({library}, "hiprtCreateContext"));
    CHECK(exports_symbol({missing, library}, symbol));
}
