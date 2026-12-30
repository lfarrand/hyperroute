// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Standalone C++20 Catch2 tests. Link input_sha256.cpp and the RDNA source.
// For live gates add KR_RDNA_REQUIRE_LIVE and the backend switches from the
// header. Link Vulkan, glslang, glslang-default-resource-limits and SPIRV.
// On RADV set RADV_EXPERIMENTAL=transfer_queue to expose the SDMA queue.
// Define KR_RDNA_REQUIRE_SDMA to gate on GPU timestamps and the dedicated queue.
// Example with Catch2 v3 on the include and library paths (join the lines):
// hipcc --offload-arch=gfx1100 -std=c++20 -O3 -Wall -Wextra -Werror -Iinclude
//   -DKR_RDNA_HIP -DKR_RDNA_VULKAN -DKR_RDNA_REQUIRE_LIVE -DKR_RDNA_REQUIRE_SDMA
//   src/amd_rdna_squeeze.hip src/amd_rdna_squeeze_vulkan.cpp
//   src/input_sha256.cpp tests/test_phase_cq_amd_rdna.cpp -lCatch2Main -lCatch2
//   -lglslang -lglslang-default-resource-limits -lSPIRV $(pkg-config --libs glslang spirv)
//   -lvulkan -ldl -o rdna-tests
#include "kr/amd_rdna_squeeze.hpp"
#include "kr/input_sha256.hpp"
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <iostream>
#include <numeric>

namespace {
using namespace kr::rdna;

template <class T> void append(std::string& bytes, const std::vector<T>& values) {
    if (!values.empty())
        bytes.append(reinterpret_cast<const char*>(values.data()), values.size() * sizeof(T));
}

void check_backend(const Execution& result) {
    INFO(result.fallback);
#ifdef KR_RDNA_REQUIRE_LIVE
    REQUIRE(result.live);
    REQUIRE(result.device.find("7900 XTX") != std::string::npos);
#else
    REQUIRE((result.live || !result.fallback.empty()));
#endif
}

std::string digest(const Reduction& rows) {
    std::string bytes;
    append(bytes, rows.edges);
    append(bytes, rows.stencil);
    append(bytes, rows.minima);
    return kr::input_sha256(bytes);
}

TEST_CASE("Wave32 stable conflict compaction, signed halo and min envelope", "[rdna][wave]") {
    REQUIRE_THROWS(reduce({}, 0));
    REQUIRE_THROWS(reduce(std::array{1, 2, 3}, 2));
    REQUIRE(reduce({}, 1).edges.empty());
    const auto small = reduce(std::array{-1, 2, 0, -3}, 2, Backend::cpu);
    REQUIRE(small.edges == std::vector<Index>{0, 3});
    REQUIRE(small.minima == std::vector<int>{-1, -3});
    REQUIRE(small.stencil == std::vector<std::int64_t>{6, -12, -4, 14});
    for (Index columns : {1, 15, 16, 17, 31, 32, 33, 63, 64, 65, 1027}) {
        CAPTURE(columns);
        std::vector<int> grid(columns * (columns == 1027 ? 512 : 17));
        Index state = 1;
        for (auto& cell : grid) {
            state = state * 1664525u + 1013904223u;
            cell = int(state % 1009) - 777;
        }
        std::fill_n(grid.begin(), columns, INT_MAX);
        std::fill_n(grid.begin() + columns, columns, INT_MIN);
        const auto oracle = reduce(grid, columns, Backend::cpu);
        const auto expected = digest(oracle);
        const int runs = columns == 1027 ? 5 : 1;
        for (int i = 0; i < runs; ++i) {
            const auto actual = reduce(grid, columns);
            check_backend(actual);
            REQUIRE(actual.edges == oracle.edges);
            REQUIRE(actual.minima == oracle.minima);
            REQUIRE(actual.stencil == oracle.stencil);
            const auto hash = digest(actual);
            REQUIRE(hash == expected);
            if (runs > 1)
                std::cout << "wave " << actual.device << " pass " << i + 1 << " edges=" << actual.edges.size()
                          << " cells=" << actual.stencil.size() << " sha256=" << hash << '\n';
        }
    }
}

TEST_CASE("Integer clearance includes equality and spans the signed coordinate range", "[rdna][ray]") {
    REQUIRE(violates({0, 0, 1}, {3, -4, 2}, 2));
    REQUIRE_FALSE(violates({0, 0, 1}, {3, -4, 2}, 1));
    REQUIRE_FALSE(violates({INT_MIN, INT_MIN, 0}, {INT_MAX, INT_MAX, 0}, UINT_MAX));
    REQUIRE(violates({INT_MIN, INT_MIN, UINT_MAX}, {INT_MAX, INT_MAX, UINT_MAX}, UINT_MAX));
    REQUIRE_FALSE(violates({INT_MIN, INT_MIN, 1}, {INT_MAX, INT_MAX, 0}, UINT_MAX));
    REQUIRE(violates({INT_MIN, INT_MIN, 1800000000}, {INT_MAX, INT_MAX, 0}, UINT_MAX));
    REQUIRE(query({}, 1).rounds.empty());
    REQUIRE(query(std::array<Board, 1>{}, 1).rounds.front().pairs.empty());
    REQUIRE_THROWS(query(std::array{Board{}, Board(1)}, 1));
    const Board boundary{{INT_MIN, INT_MAX, 1},    {INT_MIN + 3, INT_MAX - 4, 2}, {INT_MAX, 0, 0},
                         {16777217, -16777218, 0}, {16777219, -16777218, 0},      {INT_MAX, 0, 0}};
    const auto result = query(std::array{boundary}, 2);
    check_backend(result);
    REQUIRE(result.rounds[0].pairs == std::vector<Pair>{{0, 1}, {2, 5}, {3, 4}});
}

TEST_CASE("Mixed coordinate scales and coincident points survive refits", "[rdna][ray]") {
    Board mixed{{INT_MAX, INT_MIN, 0}, {INT_MIN, INT_MAX, 0}, {0, 0, 0}, {0, 0, 0}};
    for (int i = 0; i < 30; ++i) {
        const int x = 1 << i;
        mixed.push_back({x, -x, 1});
        mixed.push_back({x + 3, -x + 4, 4});
    }
    std::array boards{mixed, mixed, mixed};
    for (size_t i = 4; i < mixed.size(); i += 2) {
        boards[1][i].x -= 1;
        boards[2][i].y += 1;
    }
    const auto actual = query(boards, 0);
    check_backend(actual);
    for (Index i = 0; i < boards.size(); ++i)
        REQUIRE(actual.rounds[i].pairs == exhaustive(boards[i], 0));
}

TEST_CASE("In-place updates retain every exact pair over three 20 percent moves", "[rdna][ray]") {
    constexpr Index n = 5120;
    constexpr Index gap = 7;
    std::array<Board, 4> boards;
    for (Index i = 0; i < n; ++i)
        boards[0].push_back({int(i % 80) * 37 - 1480, int(i / 80) * 39 - 1248, 10 + (i * 13) % 18});
    for (Index r = 1; r <= 3; ++r) {
        boards[r] = boards[r - 1];
        Index moved = 0;
        for (Index i = r; i < n; i += 5) {
            boards[r][i].x += 63 + int(i % 31);
            boards[r][i].y -= 24 + int(i % 13);
            ++moved;
        }
        REQUIRE(moved == n / 5);
    }
    const auto control = query(boards, gap, false);
    const auto oracle = query(boards, gap, false, Backend::cpu);
    check_backend(control);
    REQUIRE(control.rounds.size() == boards.size());
    std::string expected;
    for (int pass = 1; pass <= 5; ++pass) {
        const auto updated = query(boards, gap, true);
        check_backend(updated);
        REQUIRE(updated.rounds.size() == boards.size());
        std::string bytes;
        for (Index r = 0; r < boards.size(); ++r) {
            CAPTURE(r, pass);
            const auto& pairs = updated.rounds[r].pairs;
            const auto& exact = oracle.rounds[r].pairs;
            REQUIRE_FALSE(control.rounds[r].updated);
            REQUIRE(updated.rounds[r].updated == (updated.live && r != 0));
            REQUIRE(exact.size() > n);
            if (r) REQUIRE(exact != oracle.rounds[r - 1].pairs);
            std::vector<Pair> missed;
            std::ranges::set_difference(exact, pairs, std::back_inserter(missed));
            REQUIRE(missed.empty());
            REQUIRE(pairs == exact);
            REQUIRE(pairs == control.rounds[r].pairs);
            if (updated.live) REQUIRE(updated.rounds[r].candidates > pairs.size());
            for (auto [i, j] : pairs) {
                bytes.append(reinterpret_cast<const char*>(&i), sizeof(i));
                bytes.append(reinterpret_cast<const char*>(&j), sizeof(j));
            }
            if (pass == 1)
                std::cout << updated.device << " round=" << r << " updated=" << updated.rounds[r].updated
                          << " candidates=" << updated.rounds[r].candidates << " exact=" << exact.size()
                          << " missed_pairs=" << missed.size() << '\n';
        }
        const auto hash = kr::input_sha256(bytes);
        if (pass == 1) expected = hash;
        REQUIRE(hash == expected);
        std::cout << "queries pass " << pass << " sha256=" << hash << '\n';
    }
}

TEST_CASE("Projection reports cooperative modes and checks all output tiles", "[rdna][matrix]") {
    REQUIRE_THROWS(project({}, {}, 0, 1, 1));
    REQUIRE_THROWS(project({}, {}, 2, 2, 2));
    const std::array small{2.f, 3.f, -1.f};
    const auto tail = project(small, small, 1, 1, 3);
    REQUIRE_FALSE(tail.live);
    REQUIRE_FALSE(tail.fallback.empty());
    REQUIRE(tail.values == std::vector<double>{14});
    constexpr Index m = 48, n = 32, k = 64;
    std::vector<float> a(m * k), b(k * n);
    for (Index i = 0; i < a.size(); ++i)
        a[i] = float(int(i * 31 % 127) - 63) / 317;
    for (Index i = 0; i < b.size(); ++i)
        b[i] = float(int(i * 13 % 73) - 36) / 127;
    auto large = a;
    large.front() = 70000;
    auto overflow = project(large, b, m, n, k);
    REQUIRE_FALSE(overflow.live);
    REQUIRE_FALSE(overflow.fallback.empty());
    REQUIRE(overflow.values == project(large, b, m, n, k, Backend::cpu).values);
    const auto reference = project(a, b, m, n, k, Backend::cpu);
    std::string expected;
    for (int pass = 1; pass <= 5; ++pass) {
        const auto actual = project(a, b, m, n, k);
        check_backend(actual);
        if (pass == 1) {
            std::cout << "cooperative matrix " << actual.device << " fallback=" << actual.fallback << '\n';
            for (const auto& mode : actual.modes)
                std::cout << mode.m << 'x' << mode.n << 'x' << mode.k << ' ' << mode.a << ' ' << mode.b << ' '
                          << mode.c << " -> " << mode.result << " saturate=" << mode.saturating
                          << " scope=" << mode.scope << '\n';
        }
        if (actual.live) REQUIRE_FALSE(actual.modes.empty());
        REQUIRE(actual.values.size() == reference.values.size());
        double error = 0;
        for (Index i = 0; i < m * n; ++i) {
            REQUIRE(std::isfinite(actual.values[i]));
            error = std::max(error, std::abs(actual.values[i] - reference.values[i]));
        }
        REQUIRE(error <= 1e-2);
        std::string bytes;
        append(bytes, actual.values);
        const auto hash = kr::input_sha256(bytes);
        if (pass == 1) expected = hash;
        REQUIRE(hash == expected);
        std::cout << "projection pass " << pass << " max_error=" << error << " sha256=" << hash << '\n';
    }
}

TEST_CASE("Watchdog budgets split deterministically and reject impossible work", "[rdna][stream]") {
    REQUIRE(plan(0, 1, 1).empty());
    REQUIRE(plan(10, 7, 23) == std::vector<Chunk>{{0, 3, 21}, {3, 3, 21}, {6, 3, 21}, {9, 1, 7}});
    REQUIRE(plan(UINT_MAX, 1, 1999999999).back() == Chunk{3999999998u, 294967297u, 294967297u});
    REQUIRE_THROWS(plan(1, 0, 1));
    REQUIRE_THROWS(plan(1, 3, 2));
    REQUIRE_THROWS(plan(1, 1, 2000000000));
    REQUIRE_THROWS(plan(1, UINT64_MAX, UINT64_MAX));
    REQUIRE_THROWS(stream(std::array<Index, 1>{}, {}, 1, 2));
    REQUIRE(stream({}, {}, 1, 2).values.empty());
}

TEST_CASE("Mapped wave deltas survive slot reuse and cross-queue readback", "[rdna][stream]") {
    constexpr Index width = 1u << 19;
    constexpr Index count = width * 8 + 37;
    constexpr Index budget = width * 1000;
    std::vector<Index> base(count), deltas(count);
    std::iota(base.begin(), base.end(), UINT_MAX - 3);
    for (Index i = 0; i < count; ++i)
        deltas[i] = i * 7919u + 13;
    const auto oracle = stream(base, deltas, 1000, budget, Backend::cpu);
    const auto chunks = plan(count, 1000, budget);
    REQUIRE(chunks.size() == 9);
    REQUIRE(chunks == plan(count, 1000, budget));
    std::string expected;
    for (int pass = 1; pass <= 5; ++pass) {
        const auto actual = stream(base, deltas, 1000, budget);
        check_backend(actual);
        REQUIRE(actual.values == oracle.values);
#ifdef KR_RDNA_REQUIRE_SDMA
        REQUIRE(actual.live);
        REQUIRE(actual.dedicated_transfer);
        REQUIRE(actual.visible_local_bytes > (1ULL << 34));
        REQUIRE(actual.timestamp_overlap);
#endif
        if (actual.live) {
            REQUIRE(actual.visible_local_bytes >= 2 * width * sizeof(Index));
            REQUIRE(actual.completed == chunks.size());
            REQUIRE(actual.max_submit_ns > 0);
            REQUIRE(actual.max_submit_ns < budget);
        }
        std::string bytes;
        append(bytes, actual.values);
        const auto hash = kr::input_sha256(bytes);
        if (pass == 1) expected = hash;
        REQUIRE(hash == expected);
        std::cout << "stream pass " << pass << " visible_local_bytes=" << actual.visible_local_bytes
                  << " dedicated=" << actual.dedicated_transfer << " completed=" << actual.completed
                  << " timestamp_overlap=" << actual.timestamp_overlap
                  << " max_submit_ns=" << actual.max_submit_ns << " sha256=" << hash << '\n';
    }
}
} // namespace
