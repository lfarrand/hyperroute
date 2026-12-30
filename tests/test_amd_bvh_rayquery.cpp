// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Standalone C++20 Catch2 test. Link kr_core, kr_worker_io and Catch2WithMain.
// KR_AMD_BVH_VULKAN enables Vulkan-Hpp, KR_AMD_BVH_HIP adds the hipcc object.
// Define KR_AMD_BVH_TEST_XTX for the live gate (rejects any fallback).
#include "kr/amd_bvh_rayquery.hpp"
#include "kr/exact_geometry.hpp"
#include "kr/input_sha256.hpp"
#include "kr/kicad_pcb.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <iterator>
#include <random>
#include <stdexcept>

#if defined(KR_AMD_BVH_TEST_XTX) && (!defined(KR_AMD_BVH_VULKAN) || !defined(KR_AMD_BVH_HIP))
#error "The RX 7900 XTX gate requires both GPU backends"
#endif

#ifndef KR_SOURCE_DIR
#define KR_SOURCE_DIR "."
#endif

namespace {
using namespace kr::amd_bvh;
using I = std::int64_t;
using Pairs = std::vector<Pair>;

std::string digest(const Pairs& pairs) {
    // Fixed-width little endian, independent of ABI padding and endianness.
    std::string bytes;
    bytes.reserve(pairs.size() * 8);
    for (auto pair : pairs)
        for (auto v : {pair.query_idx, pair.prim_idx})
            for (int shift = 0; shift < 32; shift += 8)
                bytes.push_back(static_cast<char>((v >> shift) & 255));
    return kr::input_sha256(bytes);
}

// The HIP traversal should return exactly the closed AABB overlaps,
// including false positives that the exact segment test later rejects.
#ifdef KR_AMD_BVH_HIP
Pairs overlaps(Primitives copper, Queries queries) {
    Pairs pairs;
    for (std::uint32_t i = 0; i < copper.size(); ++i) {
        Box b = expanded(copper[i]);
        for (std::uint32_t q = 0; q < queries.size(); ++q) {
            auto s = queries[q];
            if (std::max(s.x0, s.x1) >= b.xmin && std::min(s.x0, s.x1) <= b.xmax &&
                std::max(s.y0, s.y1) >= b.ymin && std::min(s.y0, s.y1) <= b.ymax)
                pairs.push_back({q, i});
        }
    }
    std::sort(pairs.begin(), pairs.end());
    return pairs;
}
#endif

void compare(const std::string& name, Primitives copper, Queries queries) {
    INFO(name);
    const auto cpu = exhaustive(copper, queries);
    REQUIRE(cpu.backend == Backend::CpuOracle);
    REQUIRE(cpu.candidates == cpu.exact);
    const auto exact_hash = digest(cpu.exact);
    std::cout << name << " N=" << copper.size() << " Q=" << queries.size() << " exact=" << cpu.exact.size()
              << " sha256=" << exact_hash << '\n';

    auto repeat = [&](const char* label, auto filter, Backend requested) {
        INFO(label);
        std::string first;
        for (int run = 0; run < 5; ++run) {
            CAPTURE(run);
            auto result = filter(copper, queries);
            INFO(result.device << " " << result.fallback_reason);
            if (copper.empty() || queries.empty()) {
                REQUIRE(result.backend == Backend::CpuOracle);
            } else if (requested == Backend::VulkanRayQuery) {
#ifdef KR_AMD_BVH_TEST_XTX
                REQUIRE(result.backend == requested);
                REQUIRE(result.device.find("7900 XTX") != std::string::npos);
#endif
                if (result.backend == Backend::CpuFallback) {
                    REQUIRE_FALSE(result.fallback_reason.empty());
                    REQUIRE(result.candidates == cpu.exact);
                } else {
                    REQUIRE(result.backend == requested);
                    REQUIRE(result.acceleration_structure);
                    REQUIRE(result.ray_query);
                    REQUIRE(result.deferred_host_operations);
                    REQUIRE(result.buffer_device_address);
                }
#ifndef KR_AMD_BVH_VULKAN
                REQUIRE(result.backend == Backend::CpuFallback);
#endif
            } else {
                REQUIRE(result.backend == Backend::HipLbvh);
#ifdef KR_AMD_BVH_TEST_XTX
                REQUIRE(result.device.find("7900 XTX") != std::string::npos);
                REQUIRE(result.architecture.starts_with("gfx1100"));
#endif
            }
            const auto& candidates = result.candidates;
            REQUIRE(std::is_sorted(candidates.begin(), candidates.end()));
            REQUIRE(std::adjacent_find(candidates.begin(), candidates.end()) == candidates.end());
            Pairs missed;
            std::set_difference(cpu.exact.begin(), cpu.exact.end(), candidates.begin(), candidates.end(),
                                std::back_inserter(missed));
            if (!missed.empty()) {
                FAIL("missed_pairs=" << missed.size() << " first=(" << missed[0].query_idx << ','
                                     << missed[0].prim_idx << ')');
            }
            REQUIRE(result.exact == cpu.exact);
#ifdef KR_AMD_BVH_HIP
            if (run == 0 && result.backend == Backend::HipLbvh)
                REQUIRE(candidates == overlaps(copper, queries));
#endif
            REQUIRE(digest(result.exact) == exact_hash);
            const auto hash = digest(candidates);
            if (run == 0) first = hash;
            REQUIRE(hash == first);
            if (run == 4) {
                std::cout << "  " << label << " device=" << result.device << ' ' << result.architecture;
                if (result.backend == Backend::VulkanRayQuery)
                    std::cout << " as=" << result.acceleration_structure << " rq=" << result.ray_query
                              << " deferred=" << result.deferred_host_operations
                              << " bda=" << result.buffer_device_address;
                if (result.backend == Backend::HipLbvh)
                    std::cout << " hiprt_available=" << (result.hiprt_available ? "true" : "false");
                if (result.backend == Backend::CpuFallback)
                    std::cout << " CpuFallback=" << result.fallback_reason;
                std::cout << " candidates=" << candidates.size() << " missed_pairs=0 5/5 sha256=" << hash
                          << '\n';
            }
        }
    };
    repeat("Vulkan", vulkan, Backend::VulkanRayQuery);
#ifdef KR_AMD_BVH_HIP
    repeat("HIP", hip_lbvh, Backend::HipLbvh);
#endif
}

TEST_CASE("Closed clearance boxes handle invalid and saturated radii", "[amd_bvh]") {
    REQUIRE_THROWS_AS(expanded({{2, 0, 1, 0}}), std::invalid_argument);
    REQUIRE_THROWS_AS(expanded({{0, 2, 0, 1}}), std::invalid_argument);
    REQUIRE_THROWS_AS(expanded({{}, -1, 0}), std::invalid_argument);
    REQUIRE_THROWS_AS(expanded({{}, 1, -1}), std::invalid_argument);
    REQUIRE(expanded({{}, INT64_MAX, INT64_MAX}) == Box{INT64_MIN, INT64_MIN, INT64_MAX, INT64_MAX});
    REQUIRE(expanded({{1, 2, 3, 4}, 2, 3}) == Box{-4, -3, 8, 9});
    const Box point{0, 0, 0, 0};
    REQUIRE(intersects({INT64_MIN, INT64_MIN, INT64_MAX, INT64_MAX}, point));
    REQUIRE_FALSE(intersects({INT64_MIN, INT64_MIN, INT64_MAX, INT64_MAX - 1}, point));
    REQUIRE_FALSE(intersects({INT64_MAX, INT64_MAX - 1, INT64_MIN, INT64_MIN}, point));
    REQUIRE_FALSE(intersects({-10, 8, 8, -10}, {0, 0, 9, 9}));
    REQUIRE(intersects({-10, 10, 10, -10}, {0, 0, 9, 9}));
}

TEST_CASE("GPU readback preserves row and bit order and rejects nonzero padding", "[amd_bvh]") {
    std::vector<Copper> copper(33, Copper{{0, 0, 1, 1}});
    const Segment queries[] = {{0, 0, 0, 0}, {2, 2, 2, 2}};
    const detail::Batch batch(copper, queries);
    REQUIRE(batch.words == 2);
    const std::uint32_t bits[] = {0x80000001u, 1, 0, 1};
    Result out;
    batch.confirm(out, queries, bits);
    REQUIRE(out.candidates == Pairs{{0, 0}, {0, 31}, {0, 32}, {1, 32}});
    REQUIRE(out.exact == Pairs{{0, 0}, {0, 31}, {0, 32}});
    const std::uint32_t corrupt[] = {0, 2, 0, 0};
    Result invalid;
    REQUIRE_THROWS_AS(batch.confirm(invalid, queries, corrupt), std::out_of_range);
}

TEST_CASE("Rational clipping agrees with exact segment crossings", "[amd_bvh]") {
    using kr::exact::Point;
    std::mt19937_64 random(216);
    auto coord = [&]() { return static_cast<I>(random()); };
    for (int i = 0; i < 4096; ++i) {
        I x = coord(), y = coord(), u = coord(), v = coord();
        Box b{std::min(x, u), std::min(y, v), std::max(x, u), std::max(y, v)};
        Point a{coord(), coord()}, z{coord(), coord()};
        auto edge = [&](Point left, Point right) {
            return kr::exact::crossing(a, z, left, right) != kr::exact::Crossing::Apart;
        };
        auto inside = [&](Point p) {
            return b.xmin <= p.x && p.x <= b.xmax && b.ymin <= p.y && p.y <= b.ymax;
        };
        bool expected = inside(a) || inside(z) || edge({x, y}, {x, v}) || edge({x, v}, {u, v}) ||
                        edge({u, v}, {u, y}) || edge({u, y}, {x, y});
        REQUIRE(intersects({a.x, a.y, z.x, z.y}, b) == expected);
    }
}

TEST_CASE("Empty trees, points, collinear overlap and one nm either side", "[amd_bvh]") {
    const Copper copper[] = {{{0, 0, 10, 10}, 2, 3}};
    const Segment queries[] = {{-10, 14, 20, 14}, {20, 15, -10, 15}, {-10, 16, 20, 16}, {15, 15, 15, 15},
                               {16, 15, 16, 15},  {-7, -7, 21, 21},  {15, -9, 15, 19},  {-6, -4, -4, -6},
                               {-7, -4, -4, -7},  {0, 0, 0, 0}};
    const Pairs expected{{0, 0}, {1, 0}, {3, 0}, {5, 0}, {6, 0}, {7, 0}, {9, 0}};
    REQUIRE(exhaustive(copper, queries).exact == expected);
    compare("empty", {}, queries);
    compare("no queries", copper, {});
    compare("single", copper, queries);
    compare("coincident", std::vector<Copper>(1031, copper[0]), queries);
}

TEST_CASE("Full-range diagonals and FP32 rounding at powers of two", "[amd_bvh]") {
    constexpr I lo = INT64_MIN, hi = INT64_MAX;
    std::vector<Copper> copper{{{lo, lo, lo, lo}, 1, 2}, {{hi, hi, hi, hi}, 2, 3}, {{0, 0, 0, 0}},
                               {{hi, lo, hi, lo}},       {{lo, hi, lo, hi}},       {{}, hi, hi}};
    std::vector<Segment> queries{{lo, lo, hi, hi},        {hi, hi - 1, lo, lo}, {lo, hi, hi, lo},
                                 {hi, lo, lo, hi},        {lo, lo, lo, lo},     {hi, hi, hi, hi},
                                 {hi, hi - 5, hi - 5, hi}};
    for (int n = 24; n < 63; ++n) {
        I v = I{1} << n;
        copper.push_back({{v + 1, -v - 1, v + 1, -v - 1}});
        queries.push_back({-v, v, v + 1, -v - 1});
        queries.push_back({v, -v, v + 2, -v - 2});
    }
    compare("extremes", copper, queries);
}

TEST_CASE("Twenty million logical pairs with long and short diagonals", "[amd_bvh]") {
    std::mt19937 random(216);
    auto coordinate = [&]() -> I { return random() % 100000000; };
    std::vector<Copper> copper;
    for (int i = 0; i < 10000; ++i) {
        I x = coordinate(), y = coordinate();
        copper.push_back({{x, y, x + 250000, y + 125000}, 75000, 100000});
    }
    std::vector<Segment> queries;
    for (int i = 0; i < 2000; ++i) {
        I x = coordinate(), y = coordinate();
        if (i % 10 == 0)
            queries.push_back({x, y, coordinate(), coordinate()});
        else
            queries.push_back({x, y, x + coordinate() / 8, y - coordinate() / 8});
    }
    REQUIRE(copper.size() * queries.size() == 20000000);
    compare("stress", copper, queries);
}

TEST_CASE("All KRT boards and routed power boards", "[amd_bvh][corpus]") {
    namespace fs = std::filesystem;
    const auto root = fs::path(KR_SOURCE_DIR) / "bench" / "corpus";
    std::vector<fs::path> boards;
    for (const auto& file : fs::directory_iterator(root / "krt"))
        if (file.path().extension() == ".kicad_pcb") boards.push_back(file.path());
    REQUIRE(boards.size() >= 21);
    for (const auto& id : {"c1", "r5", "x1"})
        boards.push_back(root / "power" / "hw" / id / (std::string("moteus_") + id + ".kicad_pcb"));
    std::sort(boards.begin(), boards.end());
    for (const auto& path : boards) {
        CAPTURE(path);
        const auto pcb = kr::read_kicad_pcb_file(path.string());
        std::vector<Copper> copper;
        std::vector<Segment> queries;
        auto nm = [](double um) -> I { return std::llround(um * 1000); };
        // Project all layers onto one plane. Unrouted boards get a
        // horizontal probe through each pad. This tests geometry only.
        for (const auto& fp : pcb.footprints) {
            for (const auto& pad : fp.pads) {
                if (pad.copper_layers.empty()) continue;
                auto b = pad.copper_shape_world().bbox();
                Box box{nm(b.x0), nm(b.y0), nm(b.x1), nm(b.y1)};
                copper.push_back({box, 0, 100000});
                if (pcb.segments.empty()) {
                    I y = nm((b.y0 + b.y1) / 2);
                    queries.push_back({box.xmin - 100000, y, box.xmax + 100000, y});
                }
            }
        }
        for (const auto& s : pcb.segments) {
            I x = nm(s.start_um.x), y = nm(s.start_um.y);
            I u = nm(s.end_um.x), v = nm(s.end_um.y);
            queries.push_back({x, y, u, v});
            copper.push_back({{std::min(x, u), std::min(y, v), std::max(x, u), std::max(y, v)},
                              (nm(s.width_um) + 1) / 2,
                              100000});
        }
        REQUIRE_FALSE(copper.empty());
        REQUIRE_FALSE(queries.empty());
        compare(path.stem().string() + (pcb.segments.empty() ? "/pad" : "/track"), copper, queries);
    }
}
}  // namespace
