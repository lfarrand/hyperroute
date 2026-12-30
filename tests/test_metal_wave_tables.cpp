// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/input_sha256.hpp"
#include "kr/metal_wave_tables.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <utility>

// To test device refusal, compile this test as Objective-C++ and the Metal
// source with -DMTLCreateSystemDefaultDevice=kr_no_wave_device on both.
// The normal build always requires live Metal on Apple Silicon.
#if defined(MTLCreateSystemDefaultDevice)
#import <Metal/Metal.h>
id<MTLDevice> kr_no_wave_device() { return nil; }
#elif defined(__APPLE__) && !defined(KR_WAVE_CPU_ONLY)
#include <mach/vm_page_size.h>
#endif

namespace {
using namespace kr::wave_tables;

Snapshot freeze(FrozenWave w) { return std::make_shared<const FrozenWave>(std::move(w)); }

std::string digest(const Tables& t) {
    std::string bytes;
    auto add = [&](const auto& array) {
        for (auto n : array)
            for (std::size_t k = 0; k < sizeof(n); ++k) bytes.push_back(static_cast<char>(n >> (8 * k)));
    };
    add(t.count);
    add(t.occupancy);
    add(t.distance_nm);
    return kr::input_sha256(bytes);
}

void check_backend(const FrozenWave& w, const Tables& t) {
    const auto& r = t.report;
    INFO(r.reason);
    REQUIRE(t.stamp == w.stamp);
#if defined(__APPLE__) && !defined(KR_WAVE_CPU_ONLY) && !defined(MTLCreateSystemDefaultDevice)
    REQUIRE(r.backend == Backend::Metal);
    REQUIRE(r.zero_copy_verified);
    REQUIRE_FALSE(r.device_name.empty());
    REQUIRE(r.page_size_bytes == vm_page_size);
    auto bytes = [&](const auto& array) {
        const auto page = r.page_size_bytes;
        if (!array.empty()) REQUIRE(reinterpret_cast<std::uintptr_t>(array.data()) % page == 0);
        return ((std::max<std::size_t>(array.size(), 1) * sizeof(array[0]) + page - 1) / page) * page;
    };
    const auto expected = bytes(w.copper) + bytes(t.count) + bytes(t.occupancy) + bytes(t.distance_nm);
    REQUIRE(r.aligned_bytes == expected);
#else
    REQUIRE(r.backend == Backend::CpuFallback);
    REQUIRE_FALSE(r.reason.empty());
    REQUIRE_FALSE(r.zero_copy_verified);
#endif
}

Tables check(const Snapshot& w) {
    WaveTableRing<2> ring;
    ring.prefetch(w);
    const auto cpu = reference(*w);
    REQUIRE(cpu.report.backend == Backend::CpuReference);
    auto t = ring.acquire([&] { return w; });
    check_backend(*w, t);
    REQUIRE(compare(cpu, t).ok());
    return t;
}

FrozenWave sample() {
    return {{7, 11, 1}, {-30, -30, 1, 61, 61, 4},
            {{-22, -22, 22, 22, 7, 1, 3, 0, Kind::Segment},
             {19, -20, -21, 20, 2, 0, 1, 1, Kind::Segment},
             {-15, -1, 22, 13, 6, 1, 4, 5, Kind::Segment},
             {10, 10, -25, -20, 6, 2, 7, 0, Kind::Via},
             {10, 10, -10, -10, 0, 3, 3, 1, Kind::Pad},
             {-13, 8, 11, 11, 0, 0, 1, -1, Kind::Zone},
             {0, 0, 0, 0, 3, 0, 4, 3, Kind::Segment}}};
}

// Independent closest-point oracle for small coordinates. No rounding of
// the radius, including odd widths. The exact CPU path uses no floating point.
double separation(const Copper& c, double x, double y) {
    double px = c.ax, py = c.ay;
    if (c.kind == Kind::Segment) {
        const double dx = c.bx - px, dy = c.by - py;
        if (dx || dy) {
            const double t = std::clamp(((x - px) * dx + (y - py) * dy) / (dx * dx + dy * dy), 0.0, 1.0);
            px += t * dx;
            py += t * dy;
        }
    } else if (c.kind != Kind::Via) {
        px = std::clamp<double>(x, std::min(c.ax, c.bx), std::max(c.ax, c.bx));
        py = std::clamp<double>(y, std::min(c.ay, c.by), std::max(c.ay, c.by));
    }
    return std::hypot(x - px, y - py) - c.width / 2.0 - c.clearance;
}

TEST_CASE("Wave occupancy includes tangency, rounded corners and point segments", "[wave_tables]") {
    const auto w = freeze(sample());
    const auto t = check(w);
    for (std::size_t i = 0; i < t.count.size(); ++i) {
        const auto& g = w->grid;
        const auto layer = i / g.nx / g.ny;
        const int x = g.x0 + int(i % g.nx), y = g.y0 + int(i / g.nx % g.ny);
        unsigned count = 0, flags = 0;
        double nearest = UINT32_MAX;
        for (const auto& c : w->copper) {
            if (!(c.layers & (1u << layer))) continue;
            const double d = separation(c, x, y);
            nearest = std::min(nearest, std::max(0.0, d));
            if (d <= 1e-10) {
                ++count;
                flags |= static_cast<unsigned>(c.kind);
            }
        }
        CAPTURE(i, x, y, layer);
        REQUIRE(t.count[i] == count);
        REQUIRE(t.occupancy[i] == flags);
        REQUIRE(t.distance_nm[i] <= nearest + 1e-10);
    }
    REQUIRE(t.count[40 * 61 + 40] == 4);
    auto own = *w;
    own.exclude_net(0);
    const auto corrected = check(freeze(own));
    REQUIRE(corrected.count[40 * 61 + 40] == 2);
    REQUIRE(corrected.occupancy[40 * 61 + 40] == 12);
    REQUIRE_THROWS_AS(own.exclude_net(-1), std::invalid_argument);
}

TEST_CASE("Empty layers and full-range integer geometry", "[wave_tables]") {
    constexpr auto a = INT32_MIN, b = INT32_MAX;
    auto w = FrozenWave{{}, {a, a, UINT32_MAX, 2, 2, 32}, {}};
    const auto empty = check(freeze(w));
    REQUIRE(std::ranges::all_of(empty.distance_nm, [](auto n) { return n == UINT32_MAX; }));
    w.copper = {{a, a, b, b, UINT32_MAX, 0, 1u << 31, 0, Kind::Segment},
                {a, b, b, a, 0, 0, 1, 42, Kind::Segment},
                {b, b, 0, 0, 0, 0, 2, 4, Kind::Via}};
    const auto t = check(freeze(w));
    for (unsigned i = 0; i < 4; ++i) {
        REQUIRE(t.count[124 + i] == std::uint32_t(i == 0 || i == 3));
        REQUIRE(t.count[i] == std::uint32_t(i == 1 || i == 2));
    }
    REQUIRE(t.distance_nm[4] == UINT32_MAX);
    REQUIRE(t.distance_nm[7] == 0);
    // Interior projections with a 65-bit squared length and products
    // beyond 64 bits. One-nanometre changes straddle the diagonal.
    w.grid = {-1, -1, 1, 3, 3, 1};
    w.copper = {{a, a, b, b, 1, 0, 1, -1, Kind::Segment}};
    auto narrow = check(freeze(w));
    for (unsigned i = 0; i < 9; ++i) REQUIRE(narrow.count[i] == std::uint32_t(i % 4 == 0));
    w.copper[0].width = 2;
    auto wide = check(freeze(w));
    for (unsigned i = 0; i < 9; ++i) REQUIRE(wide.count[i] == std::uint32_t(i != 2 && i != 6));
    w.grid = {-2000000000, -2000000000, 100000000, 41, 41, 1};
    w.copper[0].width = UINT32_MAX;
    auto huge = check(freeze(w));
    for (int i = 0; i < 41 * 41; ++i) REQUIRE(huge.count[i] == std::uint32_t(std::abs(i % 41 - i / 41) <= 30));
}

TEST_CASE("Wave count preserves overlapping primitives and order does not affect the table", "[wave_tables]") {
    auto w = sample();
    const auto baseline = check(freeze(w));
    std::reverse(w.copper.begin(), w.copper.end());
    REQUIRE(compare(baseline, check(freeze(w))).ok());
    w.grid = {0, 0, 1, 1, 1, 1};
    w.copper.assign(65537, {0, 0, 0, 0, 0, 0, 1, 0, Kind::Via});
    const auto many = check(freeze(std::move(w)));
    REQUIRE(many.count[0] == 65537);
    REQUIRE(many.occupancy[0] == 2);
    REQUIRE(many.distance_nm[0] == 0);
}

TEST_CASE("Parity rejects corrupted cells, shortened arrays and wrong revisions", "[wave_tables]") {
    const auto cpu = reference(sample());
    auto t = cpu;
    t.count[1]++;
    t.occupancy[1] ^= 1;
    t.occupancy[2] ^= 4;
    t.distance_nm[0]--;
    t.distance_nm[1]++;
    auto p = compare(cpu, t);
    REQUIRE_FALSE(p.ok());
    REQUIRE(p.mismatched_cells == 2);
    REQUIRE(p.distance_mismatches == 2);
    REQUIRE(p.overestimated_cells == 1);
    t.stamp.revision++;
    REQUIRE_THROWS_AS(compare(cpu, t), std::invalid_argument);
    t.stamp = cpu.stamp;
    t.distance_nm.pop_back();
    REQUIRE_THROWS_AS(compare(cpu, t), std::invalid_argument);
}

TEST_CASE("Wave input validation precedes dispatch and Metal refusal falls back", "[wave_tables]") {
    WaveTableRing<2> ring(0);
    const auto w = freeze(sample());
    auto t = ring.acquire([&] { return w; });
    REQUIRE(t.report.backend == Backend::CpuFallback);
    REQUIRE_FALSE(t.report.zero_copy_verified);
    REQUIRE_FALSE(t.report.reason.empty());
    REQUIRE(compare(reference(*w), t).ok());
    REQUIRE_THROWS_AS(ring.prefetch(nullptr), std::invalid_argument);
    for (Grid g : {Grid{}, Grid{0, 0, 1, 0, 1, 1}, Grid{0, 0, 1, 1, 1, 33},
                   Grid{INT32_MAX, 0, 1, 2, 1, 1}, Grid{0, 0, 1, 65536, 65536, 1}}) {
        REQUIRE_THROWS_AS(ring.prefetch(freeze({{}, g, {}})), std::invalid_argument);
    }
    auto bad = *w;
    bad.copper.front().clearance = UINT32_MAX;
    REQUIRE_THROWS_AS(reference(bad), std::invalid_argument);
    bad.copper.front().clearance = 0;
    bad.copper.front().kind = static_cast<Kind>(3);
    REQUIRE_THROWS_AS(reference(bad), std::invalid_argument);
}

TEST_CASE("Prefetch overlaps CPU work and fences both revision and epoch", "[wave_tables]") {
    WaveTableRing<2> ring;
    const auto first = freeze(sample());
    auto next = *first;
    next.stamp.wave++;
    next.copper.clear();
    const auto second = freeze(next);
    ring.prefetch(first);
    ring.prefetch(second);
    const auto expected = reference(*first);
    const auto result = ring.acquire([&] { return first; });
    check_backend(*first, result);
    REQUIRE(compare(expected, result).ok());
    REQUIRE(ring.discarded() == 0);

    ++next.stamp.revision;
    next.copper.push_back({0, 0, 0, 0, 10, 0, 1, 3, Kind::Via});
    auto revised = freeze(next);
    ++next.stamp.epoch;
    next.copper[0].width = 18;
    auto latest = freeze(next);
    // Second is already queued. The source changes once before the wait
    // and again across it, deterministically, without relying on a timer.
    int reads = 0;
    const auto final = ring.acquire([&] { return ++reads == 1 ? revised : latest; });
    REQUIRE(ring.discarded() == 2);
    REQUIRE(reads == 4);
    check_backend(*latest, final);
    REQUIRE(compare(reference(*latest), final).ok());
    REQUIRE(compare(expected, result).ok());
    // A replacement snapshot also invalidates a prediction with the
    // same stamp. A revision counter alone cannot identify its contents.
    ring.prefetch(latest);
    next.copper.clear();
    const auto replacement = freeze(next);
    auto replaced = ring.acquire([&] { return replacement; });
    REQUIRE(ring.discarded() == 3);
    REQUIRE(compare(reference(*replacement), replaced).ok());
    ring.prefetch(first);  // destruction with outstanding work drains it
}

FrozenWave dense(unsigned side, int n) {
    FrozenWave w{{1, 0, 1}, {0, 0, 10000, side, side, 4}, {}};
    w.copper.reserve(n);
    std::uint32_t state = 391;
    auto coord = [&] {
        state = 1664525u * state + 1013904223u;
        return int((state >> 8) % (side * 10000));
    };
    for (int j = 0; j < n; ++j) {
        int x = coord(), y = coord(), d = coord() % 150000 - 75000;
        w.copper.push_back({x, y, x + d, y + (j % 3 ? d : -d), unsigned(j % 4500 + 2000),
                            unsigned(j % 5000), j % 5 ? 1u << (j % 4) : 15u, j / 5, static_cast<Kind>(1u << (j / 4 % 4))});
    }
    return w;
}

TEST_CASE("Medium wave and five independent dense wave submissions have identical hashes", "[wave_tables]") {
    check(freeze(dense(97, 377)));
    const auto w = freeze(dense(256, 2048));
    WaveTableRing<2> ring;
    ring.prefetch(w);
    const auto cpu = reference(*w);
    const auto sha = digest(cpu);
    REQUIRE(sha == "cb686918c9afd5baeef81fa2a8b47715aef85eace33088f986ac27f064e61d37");
    REQUIRE(cpu.count.size() == 262144);
    REQUIRE(std::ranges::any_of(cpu.count, [](auto c) { return c > 1; }));
    for (int run = 1; run <= 5; ++run) {
        CAPTURE(run);
        auto t = ring.acquire([&] { return w; });
        check_backend(*w, t);
        const auto p = compare(cpu, t);
        REQUIRE(p.mismatched_cells == 0);
        REQUIRE(p.distance_mismatches == 0);
        REQUIRE(p.overestimated_cells == 0);
        const auto actual = digest(t);
        REQUIRE(actual == sha);
        std::cout << "wave " << run << " " << t.report.device_name << " page=" << t.report.page_size_bytes
                  << " aligned=" << t.report.aligned_bytes << " zero_copy=" << t.report.zero_copy_verified
                  << " sha256=" << actual << '\n';
    }
}
}  // namespace
