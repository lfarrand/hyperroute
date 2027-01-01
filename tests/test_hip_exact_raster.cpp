// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "exact_raster.hpp"
#include "kr/hip_exact_raster.hpp"
#include "kr/input_sha256.hpp"

#ifdef KR_ENABLE_HIP_EXACT_RASTER
#include <hip/hip_runtime.h>
#endif

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using namespace kr::hip_raster;
namespace ref = kr::raster;
using I64 = std::int64_t;

Board board(int nx, int ny, int layers = 1, I64 pitch = 1) {
    return {nx, ny, {0, 0}, pitch, std::vector<Layer>(layers)};
}

Path box(I64 x0, I64 y0, I64 x1, I64 y1) {
    return {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
}

kr::Vec2 vec(Point p) { return {static_cast<double>(p.x), static_cast<double>(p.y)}; }

kr::Shape geometry(const Stamp& s) {
    if (s.path.size() == 1) return kr::Shape::circle(vec(s.path[0]), static_cast<double>(s.radius));
    if (s.path.size() == 2) return kr::Shape::capsule(vec(s.path[0]), vec(s.path[1]), static_cast<double>(s.radius));
    auto vertices = [](const Path& path) {
        std::vector<kr::Vec2> out;
        for (auto v : path) out.push_back(vec(v));
        return out;
    };
    std::vector<std::vector<kr::Vec2>> holes;
    for (const auto& hole : s.holes) holes.push_back(vertices(hole));
    return kr::Shape::polygon(vertices(s.path), holes);
}

// The original router is the oracle for masks, four-connected IDs and
// (on small or sparse fixtures) every distance via exhaustive search.
void check_router(const Board& b, const Result& result, bool brute = true) {
    ref::Audit audit;
    audit.request_metal = false;
    const ref::Grid grid{b.nx, b.ny, vec(b.first), static_cast<double>(b.pitch)};
    const auto ids = result.router_ids();
    const int n = b.nx * b.ny;
    int base = 0;
    for (const auto& layer : b.layers) {
        const auto mask = [&](const std::vector<Stamp>& shapes) {
            ref::Mask out(n);
            for (const auto& s : shapes) {
                const auto test = s.test == Test::Closed ? ref::Test::Closed :
                                  s.test == Test::Ring ? ref::Test::Ring : ref::Test::Clearance;
                const auto m = ref::mask(audit, grid, geometry(s), test, static_cast<double>(s.clearance));
                for (int i = 0; i < n; ++i) out[i] |= m[i];
            }
            return out;
        };
        const auto copper = mask(layer.copper), zones = mask(layer.zones);
        REQUIRE(std::equal(copper.begin(), copper.end(), result.copper.begin() + base));
        REQUIRE(std::equal(zones.begin(), zones.end(), result.zones.begin() + base));
        ref::Mask sites(n);
        for (int i = 0; i < n; ++i)
            sites[i] = (b.source != Source::Zones && copper[i]) || (b.source != Source::Copper && zones[i]);
        if (b.connectivity == Connectivity::Four) {
            const auto islands = ref::cpu_islands(b.nx, b.ny, sites);
            REQUIRE(std::equal(islands.ids.begin(), islands.ids.end(), ids.begin() + base));
        }
        if (brute) {
            const auto d = ref::edt(audit, b.nx, b.ny, sites);
            REQUIRE(std::equal(d.begin(), d.end(), result.squared.begin() + base));
        }
        base += n;
    }
}

Result run(const Board& b) {
#ifdef KR_ENABLE_HIP_EXACT_RASTER
    return verified_gpu(b);
#else
    REQUIRE_THROWS_AS(verified_gpu(b), std::runtime_error);
    return cpu(b);
#endif
}

TEST_CASE("HIP exact stamps match router boundaries and wide capsule products", "[hip_exact_raster]") {
    auto b = board(41, 33);
    b.first = {-20, -16};
    const Path paths[] = {{{0, 0}}, {{-20, -16}}, {{-16, -16}, {16, 16}}, {{4, 5}, {4, 5}},
                          {{17, -8}, {-13, 9}}, {{20, -16}, {20, 16}}, box(-8, -5, 8, 5),
                          {{-19, -12}, {19, -12}, {-18, -11}},
                          {{0, 0}, {10, 0}, {8, 6}, {6, 8}, {0, 10}}};
    for (const auto& path : paths) {
        for (auto test : {Test::Clearance, Test::Closed}) {
            for (int margin : {0, 1, 5}) {
                b.layers[0].copper = {{path, test, path.size() < 3 ? 3 : 0, margin}};
                check_router(b, run(b));
            }
        }
    }
    b = board(23, 17, 1, 40000000);
    b.layers[0].copper = {{{{-900000000, 300000000}, {920000000, 800000000}},
                           Test::Clearance, 50000000, 25000000}};
    check_router(b, run(b));
    // At the middle cell the two 128-bit products are exactly equal.
    b = board(1, 3);
    for (const auto test : {Test::Clearance, Test::Closed}) {
        b.layers[0].copper = {{{{-900000000, 500000001}, {900000000, 500000001}},
                               test, 499999999, 1}};
        const auto r = run(b);
        check_router(b, r);
        CHECK(r.copper[0] == 0);
        CHECK(r.copper[1] == std::uint8_t(test == Test::Closed));
        CHECK(r.copper[2] == 1);
    }
    // Translate past the range in which a double can resolve single nanometres.
    b = board(3, 2);
    b.first = {INT64_MIN, INT64_MAX - 1};
    b.layers[0].copper = {{{{INT64_MIN + 1, INT64_MAX}}, Test::Closed}};
    REQUIRE(run(b).copper == std::vector<std::uint8_t>{0, 0, 0, 0, 1, 0});
}

TEST_CASE("HIP exact zones subtract each hole locally with either winding", "[hip_exact_raster]") {
    auto b = board(43, 29);
    auto& l = b.layers[0];
    l.copper = {{{{2, 0}, {30, 25}}, Test::Clearance, 1, 1}};
    l.zones = {{{{0, 0}, {34, 0}, {34, 24}, {20, 24}, {20, 16}, {0, 24}}, Test::Ring, 0, 0,
                {box(2, 2, 10, 8), box(4, 4, 12, 10), {{22, 8}, {30, 12}, {22, 16}}}},
               {box(5, 5, 6, 6)}, {box(38, 0, 42, 28)}};
    for (auto source : {Source::Copper, Source::Zones, Source::Union}) {
        b.source = source;
        const auto r = run(b);
        REQUIRE(r.zones[7 * b.nx + 7] == 0);
        REQUIRE(r.zones[6 * b.nx + 6] == 1);
        REQUIRE(r.zones.back() == 1);
        check_router(b, r);
        std::reverse(l.zones[0].path.begin(), l.zones[0].path.end());
    }
}

TEST_CASE("HIP exact component ranks restart on each layer and join diagonal neighbours on request",
          "[hip_exact_raster]") {
    auto b = board(37, 23, 4);
    b.layers[1].zones = {{box(0, 0, 36, 22)}};
    for (int y = 0; y < b.ny; ++y) {
        for (int x = 0; x < b.nx; ++x) {
            if ((x + y) % 2) b.layers[2].copper.push_back({{{x, y}}});
            if ((x * 127 + y * 31 + x * y) % 61 < 23) b.layers[3].zones.push_back({{{x, y}}});
        }
    }
    for (auto connectivity : {Connectivity::Four, Connectivity::Eight}) {
        b.connectivity = connectivity;
        const auto r = run(b);
        check_router(b, r);
        const int n = b.nx * b.ny;
        REQUIRE(r.squared[n - 1] == UINT64_MAX);
        REQUIRE(r.squared[n] == 0);
        REQUIRE(r.labels[n - 1] == 0);
        REQUIRE(r.labels[n] == 1);
        REQUIRE(r.labels[3 * n - 2] == (connectivity == Connectivity::Four ? n / 2 : 1));
    }
}

TEST_CASE("HIP exact raster exhausts all three by three masks", "[hip_exact_raster]") {
    auto b = board(3, 3, 512);
    for (int mask = 0; mask < 512; ++mask) {
        for (int i = 0; i < 9; ++i)
            if (mask & (1 << i)) b.layers[mask].copper.push_back({{{i % 3, i / 3}}});
    }
    check_router(b, run(b));
    b.connectivity = Connectivity::Eight;
    check_router(b, run(b));
}

TEST_CASE("HIP exact envelope handles singleton axes, wide distances, ties and empty columns",
          "[hip_exact_raster]") {
    for (auto b : {board(1, 1), board(1, 65538), board(65538, 1), board(11, 19)}) {
        b.layers[0].copper = {{{{0, 0}}}};
        auto r = run(b);
        check_router(b, r);
        const I64 x = b.nx - 1, y = b.ny - 1;
        REQUIRE(r.squared.back() == static_cast<std::uint64_t>(x * x + y * y));
    }
    auto b = board(17, 39);
    b.layers[0].zones = {{{{0, 38}}}, {{{1, 0}}}, {{{2, 38}}}, {{{4, 19}}}, {{{16, 19}}}};
    check_router(b, run(b));
    auto empty = board(9, 11);
    check_router(empty, run(empty));
}

TEST_CASE("HIP exact raster rejects invalid inputs and counts all divergent cells", "[hip_exact_raster]") {
    for (auto b : {board(0, 3), board(2, -1), board(3, 3, 0), board(INT32_MAX, 2),
                   board(3, 1, 1, 1 << 29), board(1, 1, 1, 0), board(1, 1, 1, INT64_MAX)})
        REQUIRE_THROWS_AS(cpu(b), std::invalid_argument);
    auto b = board(5, 5);
    b.first = {INT64_MAX, 0};
    REQUIRE_THROWS_AS(cpu(b), std::invalid_argument);
    b.first = {0, INT64_MAX};
    REQUIRE_THROWS_AS(cpu(b), std::invalid_argument);
    b.first = {};
    const Stamp bad[] = {{}, {{{1, 1}}, Test::Ring}, {{{1, 1}}, Test::Closed, -1},
                         {{{0, 0}}, Test::Closed, 1, INT64_MAX}, {{{INT64_MIN, 0}}},
                         {box(1, 1, 4, 4), Test::Closed, 1},
                         {box(1, 1, 4, 4), Test::Ring, 0, 0, {{{1, 1}, {2, 2}}}},
                         {box(1, 1, 4, 4), Test::Closed, 0, 0, {box(2, 2, 3, 3)}}};
    for (const auto& s : bad) {
        b.layers[0].copper = {s};
        REQUIRE_THROWS_AS(cpu(b), std::invalid_argument);
    }
    b.layers[0].copper.clear();
    const auto r = cpu(b);
    auto other = r;
    REQUIRE(compare(r, other).equal());
    other.copper[0] = other.copper[24] = other.zones[3] = 1;
    other.labels[2] = 3;
    other.squared.back() = 0;
    const auto d = compare(r, other);
    CHECK_FALSE(d.equal());
    CHECK(d.copper == 2);
    CHECK(d.zones == 1);
    CHECK(d.labels == 1);
    CHECK(d.squared == 1);
    other.labels[0] = INT32_MIN;
    REQUIRE_THROWS_AS(other.router_ids(), std::invalid_argument);
    other.zones.pop_back();
    REQUIRE_THROWS_AS(compare(r, other), std::invalid_argument);
}

Board multilayer() {
    auto b = board(400, 402, 4, 100000);
    for (int i = 0; i < 4; ++i) {
        auto& l = b.layers[i];
        const I64 y = (i + 1) * 5000000LL;
        l.copper = {{{{0, y}}, Test::Clearance, 250000, 50000},
                    {{{3200000, 3400000}, {38000000, y}}, Test::Clearance, 90000, 10000},
                    {{{19500000, 19900000}}, Test::Closed, 230000},
                    {box(38000000, y, 39900000, y + 1000000)}};
        // A one-cell neck bridges two lobes. A third island touches the edge.
        l.zones = {{{{0, 0}, {15000000, 0}, {15000000, y}, {18000000, y}, {18000000, 0},
                     {33000000, 0}, {33000000, 39000000}, {18000000, 39000000},
                     {18000000, y + 100000}, {15000000, y + 100000}, {15000000, 39000000},
                     {0, 39000000}}, Test::Ring, 0, 0,
                    {box(2000000, 2000000, 8000000, 23000000),
                     {{19000000, y}, {30000000, 29000000}, {24000000, 32000000}}}},
                   {box(36000000, 35000000, 39900000, 40100000)}};
    }
    return b;
}

#ifdef KR_ENABLE_HIP_EXACT_RASTER
std::string digest(const Result& result) {
    std::string bytes;
    auto append = [&](const auto& values) {
        for (auto value : values)
            for (unsigned i = 0; i < sizeof(value); ++i)
                bytes.push_back(static_cast<char>((value >> (8 * i)) & 255));
    };
    append(result.copper);
    append(result.zones);
    append(result.labels);
    append(result.squared);
    return kr::input_sha256(bytes);
}
#endif

TEST_CASE("HIP exact raster matches CPU on four layers for five consecutive runs", "[hip_exact_raster]") {
    const auto b = multilayer();
    const auto reference = cpu(b);
    REQUIRE(reference.copper.size() == 643200);
    check_router(b, reference, false);
#ifdef KR_ENABLE_HIP_EXACT_RASTER
    int device = -1;
    hipDeviceProp_t prop{};
    REQUIRE(hipGetDevice(&device) == hipSuccess);
    REQUIRE(hipGetDeviceProperties(&prop, device) == hipSuccess);
    std::cout << prop.name << " / " << prop.gcnArchName << '\n';
    const auto expected = digest(reference);
    for (int i = 1; i <= 5; ++i) {
        const auto result = gpu(b);
        const auto diff = compare(reference, result);
        const auto hash = digest(result);
        std::cout << "run=" << i << " cells=" << result.labels.size() << " mismatches copper="
                  << diff.copper << " zones=" << diff.zones << " labels=" << diff.labels
                  << " squared=" << diff.squared << " sha256=" << hash << '\n';
        REQUIRE(diff.equal());
        REQUIRE(hash == expected);
    }
#else
    REQUIRE_THROWS_AS(gpu(b), std::runtime_error);
#endif
}
}  // namespace
