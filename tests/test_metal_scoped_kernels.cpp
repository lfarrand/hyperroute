// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/metal_scoped_kernels.hpp"
#include "kr/input_sha256.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <iostream>
#include <random>
#include <stdexcept>

namespace {
using namespace kr::scoped;
using U = std::uint32_t;
constexpr auto cpu = Tier::CpuAuthoritative;
constexpr auto metal = Tier::AppleMetal;
constexpr auto lo = INT32_MIN, hi = INT32_MAX;

void check(const Report& r, const Answers& expected) {
    INFO(r.error);
    REQUIRE(r.parity.missed_edges == 0);
    REQUIRE(r.parity.extra_edges == 0);
    REQUIRE(r.parity.mismatched_cells == 0);
    REQUIRE(r.parity.missed_pairs == 0);
    REQUIRE(r.parity.passed());
    REQUIRE(r.answers == expected);
}

std::string digest(const Report& r) {
    // Fixed little-endian lengths and words, including raw traversal bits
    // expanded to pairs. Never hash padding or a traversal-dependent ordering.
    std::string bytes;
    auto word = [&](U x) {
        for (unsigned i = 0; i < 32; i += 8) bytes.push_back(static_cast<char>(x >> i));
    };
    auto pairs = [&](const Pairs& rows) {
        word(static_cast<U>(rows.size()));
        for (auto [a, b] : rows) { word(a); word(b); }
    };
    pairs(r.answers.edges);
    word(static_cast<U>(r.answers.cells.size()));
    for (U x : r.answers.cells) word(x);
    pairs(r.candidates);
    pairs(r.answers.contacts);
    return kr::input_sha256(bytes);
}

TEST_CASE("Scoped adapters require availability and class evidence in either device order", "[scoped]") {
    static_assert(graph_class == kr::gpu::ResultClass::Exact);
    static_assert(raster_class == kr::gpu::ResultClass::Exact);
    static_assert(traversal_class == kr::gpu::ResultClass::Filter);
    Adapter devices[] = {{metal, true, true, false, 1}, {Tier::AmdHipVulkan, true, true, true, 9},
                         {Tier::NvidiaCuda, false, true, true, 1}, {Tier::IntelLevelZero, true, false, true, 1}};
    for (int pass = 0; pass < 2; ++pass) {
        CHECK(select(devices).tier == Tier::AmdHipVulkan);
        CHECK(select(devices, "metal").tier == metal);
        CHECK(select(devices, "hip").tier == Tier::AmdHipVulkan);
        CHECK(select(devices, "cuda").unavailable);
        CHECK(select(devices, "level-zero").unavailable);
        CHECK(select(devices, "unknown").unavailable);
        CHECK(select(devices, "cpu").tier == cpu);
        std::reverse(std::begin(devices), std::end(devices));
    }
    devices[2].available = devices[3].verified = true;
    CHECK(select(devices).tier == Tier::NvidiaCuda);
    CHECK(select(devices, "level-zero").tier == Tier::IntelLevelZero);
    CHECK(select(devices, "cuda").tier == Tier::NvidiaCuda);
    CHECK(engine(cpu) == "cpu");
    CHECK(select(std::span<const Adapter>{}).tier == cpu);
    CHECK_FALSE(select(std::span<const Adapter>{}).unavailable);
}

TEST_CASE("Scoped empty inputs do not claim a dispatch and bad grid arithmetic is rejected", "[scoped]") {
    auto r = run({});
    check(r, {});
    CHECK(r.graph == cpu);
    CHECK(r.raster == cpu);
    CHECK(r.traversal == cpu);
    Segment only[] = {{{1, 1}, {1, 1}, 0, 1, 0}};
    Batch b{only, {{}, 1, 2, 2}, {}, only, {}};
    check(run(b), {{}, Cells(4), {}});
    b.grid = {{hi, 0}, 1, 2, 1};
    CHECK_THROWS_AS(run(b), std::invalid_argument);
    b.grid = {{0, hi}, UINT32_MAX, 1, 2};
    CHECK_THROWS_AS(reference(b), std::invalid_argument);
    b.grid = {{}, 0, 1, 1};
    CHECK_THROWS_AS(run(b), std::invalid_argument);
    b.grid = {{}, 1, 65536, 65536};
    CHECK_THROWS_AS(run(b), std::invalid_argument);
}

TEST_CASE("Class A closed boxes include one-nm ties and exclude same-net and separate layers", "[scoped]") {
    Segment s[] = {{{5, 5}, {0, 0}, 1, 1, 3}, {{8, 8}, {8, 8}, 2, 2, 1},
                   {{9, 9}, {9, 9}, 2, 2, 1}, {{0, 0}, {5, 5}, 0, 1, 2},
                   {{hi, hi}, {hi, hi}, UINT32_MAX, 3, 4}, {{lo, lo}, {lo, lo}, 0, 4, 4},
                   {{0, 0}, {0, 0}, UINT32_MAX, 5, 0}};
    auto r = run({s}, {});
    check(r, {{{0, 1}, {4, 5}}, {}, {}});
    if (probe().compute_ready) CHECK(r.graph == metal);
}

TEST_CASE("Class A pad, segment and reversed zone combine on boundary cells", "[scoped]") {
    Stamp stamps[] = {{{0, 0}, {0, 0}, 1, 1}, {{-1, 0}, {1, 0}, 0, 2},
                      {{1, 1}, {0, 0}, 0, 0x80000000u, Shape::Zone}};
    auto r = run({{}, {{-1, -1}, 1, 3, 3}, stamps}, {});
    check(r, {{}, {0, 1, 0, 3, 0x80000003u, 0x80000003u, 0, 0x80000001u, 0x80000000u}, {}});
    if (probe().compute_ready) CHECK(r.raster == metal);
}

TEST_CASE("Class A full int32 diagonals need wide products and a 65-bit squared length", "[scoped]") {
    Stamp stamps[] = {{{lo, lo}, {hi, hi}, 0, 1}, {{hi, lo}, {lo, hi}, 3037000499u, 2},
                      {{lo, lo}, {lo, lo}, UINT32_MAX, 4}, {{lo, hi}, {hi, lo}, UINT32_MAX, 8},
                      {{hi, hi}, {lo, lo}, 3037000500u, 16}};
    Batch b{{}, {{lo, lo}, UINT32_MAX, 2, 2}, stamps};
    auto r = run(b, {});
    check(r, reference(b));
    CHECK(r.answers.cells[0] == (1u | 4u | 8u | 16u));
    if (probe().compute_ready) CHECK(r.raster == metal);
}

TEST_CASE("Class B point, tangent, crossing, overlap and near miss use exact segment distance", "[scoped]") {
    Segment q[] = {{{0, 0}, {100000, 0}, 2, 1, 1}, {{hi, lo}, {hi, lo}, 2, 1, 2}};
    Segment c[] = {{{50000, 5}, {50000, 5}, 3, 2, 1}, {{50000, 6}, {50000, 6}, 3, 2, 1},
                   {{40000, -100}, {40000, 100}, 0, 3, 1}, {{100003, 0}, {5000, 0}, 0, 3, 1},
                   {{100003, 4}, {100003, 4}, 3, 4, 1}, {{hi-3, lo+4}, {hi-3, lo+4}, 3, 2, 2},
                   {{0, 0}, {0, 0}, 0, 1, 1}, {{0, 0}, {0, 0}, 0, 2, 2}};
    auto r = run({{}, {}, {}, q, c}, {});
    check(r, {{}, {}, {{0, 0}, {0, 2}, {0, 3}, {0, 4}, {1, 5}}});
    if (probe().ray_ready) {
        CHECK(r.traversal == metal);
        CHECK(r.candidates.size() > r.answers.contacts.size());
    }
}

TEST_CASE("Parity rejects corrupt Class A and B results before using them", "[scoped]") {
    Segment s[] = {{{0, 0}, {0, 0}, 0, 1, 1}, {{0, 0}, {0, 0}, 0, 2, 1}};
    Batch b{s, {{}, 1, 2, 1}, {}, s, s};
    const auto expected = reference(b);
    Trial bad{true, true, true, {{1, 0}}, {1}, {{0, 0}, {0, 1}}, {}};
    auto r = finish(b, bad);
    CHECK_FALSE(r.parity.passed());
    CHECK(r.parity.missed_edges == 1);
    CHECK(r.parity.extra_edges == 1);
    CHECK(r.parity.mismatched_cells == 2);
    CHECK(r.parity.missed_pairs == 1);
    CHECK(r.graph == cpu);
    CHECK(r.raster == cpu);
    CHECK(r.traversal == cpu);
    CHECK(r.answers == expected);
    bad.edges = {{0, 1}, {0, 1}};
    bad.candidates = {{1, 0}, {0, 1}, {3, 7}};
    r = finish(b, bad);
    CHECK_FALSE(r.parity.canonical);
    CHECK(r.parity.extra_edges == 1);
    CHECK(r.answers == expected);
    bad = {};
    bad.error = "command did not complete";
    bad.edges = {{1, 1}};
    r = finish(b, bad);
    CHECK(r.error == bad.error);
    CHECK(r.answers == expected);
    CHECK(r.graph == cpu);
}

TEST_CASE("Scoped Metal probe reports native capabilities or fails closed", "[scoped]") {
    const auto p = probe();
    std::cout << p.name << " " << p.driver << " unified=" << p.unified << " Apple7/8/9="
              << p.apple7 << "/" << p.apple8 << "/" << p.apple9 << " raytracing=" << p.raytracing
              << " SIMD=" << p.simd_width << " threads=" << p.max_threads
              << " shared=" << p.shared_bytes << " max_buffer=" << p.max_buffer << '\n';
    INFO(p.error);
#if defined(__APPLE__) && defined(KR_ENABLE_METAL)
    if (p.apple7 && p.unified) {
        REQUIRE(p.compute_ready);
        CHECK(p.max_threads >= 128);
        CHECK(p.shared_bytes >= 512);
        CHECK(p.simd_width > 0);
    }
    if (p.apple9 && p.raytracing) REQUIRE(p.ray_ready);
#ifdef KR_REQUIRE_M4_PRO
    REQUIRE(p.name == "Apple M4 Pro");
    REQUIRE(p.unified);
    REQUIRE(p.apple7);
    REQUIRE(p.apple8);
    REQUIRE(p.apple9);
    REQUIRE(p.raytracing);
    REQUIRE(p.ray_ready);
    REQUIRE(p.compute_ready);
#endif
#else
    CHECK_FALSE(p.compute_ready);
    CHECK_FALSE(p.ray_ready);
#endif
}

TEST_CASE("Explicit engine requests report absence, automatic mode can fall back", "[scoped]") {
    Segment s[] = {{{0, 0}, {10, 10}, 0, 1, 1}, {{10, 0}, {0, 10}, 0, 2, 1}};
    Batch b{s};
    const auto expected = reference(b);
    for (auto name : {"cpu", "hip", "cuda", "level-zero", "unknown", "metal"}) {
        const auto r = run(b, name);
        check(r, expected);
        const bool supported = name == engine(metal) && probe().compute_ready;
        CHECK(r.graph == (supported ? metal : cpu));
        CHECK(r.error.empty() == (supported || name == engine(cpu)));
    }
    // More than 256 MiB of scratch must be declined before allocation.
    std::vector<Segment> oversized(8193, s[0]);
    const auto r = run({oversized}, {});
    CHECK(r.graph == cpu);
    CHECK(r.answers.edges.empty());
    if (probe().compute_ready) CHECK(r.error == "conflict scratch limit");
}

TEST_CASE("Class A arbitrary signed endpoints and radii match independent wide geometry", "[scoped]") {
    std::mt19937 random(202);
    auto point = [&] { return Point{std::int32_t(random()), std::int32_t(random())}; };
    for (int round = 0; round < 5; ++round) {
        std::vector<Stamp> stamps;
        for (U i = 0; i < 32; ++i)
            stamps.push_back({point(), point(), U(random()), 1u << i});
        Batch b{{}, {{lo, lo}, UINT32_MAX/16, 17, 17}, stamps};
        auto r = run(b, {});
        check(r, reference(b));
        if (probe().compute_ready) CHECK(r.raster == metal);
    }
}

TEST_CASE("Class B retains all 10000 coincident primitives in a single point query", "[scoped]") {
    std::vector<Segment> copper(10000, {{hi, hi}, {hi, hi}, 0, 1, 1});
    Segment q[] = {{{hi, hi}, {hi, hi}, 0, 2, 1}};
    Batch b{{}, {}, {}, q, copper};
    auto r = run(b, {});
    check(r, reference(b));
    REQUIRE(r.answers.contacts.size() == copper.size());
    if (probe().ray_ready) {
        REQUIRE(r.traversal == metal);
        CHECK(r.candidates == r.answers.contacts);
    }
}

#if defined(__APPLE__) && defined(KR_ENABLE_METAL)
TEST_CASE("Whole-page shared input remains owned by the caller through completion", "[scoped]") {
    alignas(16384) std::array<Stamp, 4096> stamps{};
    stamps.back() = {{0, 0}, {0, 0}, 0, 8};
    auto r = run({{}, {{}, 1, 1, 1}, stamps}, {});
    check(r, {{}, {8}, {}});
    if (probe().compute_ready) CHECK(r.raster == metal);
    CHECK(stamps.back().layers == 8);
}
#endif

TEST_CASE("Wide Class A and Class B batches give identical SHA-256 on five submissions", "[scoped]") {
    std::vector<Segment> routes, copper, queries;
    std::vector<Stamp> stamps;
    for (int i = 0; i < 2051; ++i) {
        const int x = i%23 * 4000, y = i%17 * 4000;
        routes.push_back({{x, y}, {x+20000, y+28000}, U(i%7)*1000, U(i%29), U(1+i%7)});
    }
    for (int i = 0; i < 10000; ++i) {
        const int x = i%100 * 200000, y = i/100 * 200000;
        copper.push_back({{x, y}, {x+80000, y+60000}, 4000, U(i), U(1+i%3)});
    }
    for (int i = 0; i < 67; ++i) {
        const int y = i * 200000;
        queries.push_back({{-100, y}, {20000000, y+60000}, U(i)*50, UINT32_MAX, 3});
        stamps.push_back({{i*230-7000, 10500-i*510}, {i*460-8400, i*170-4500},
                          U(i%6)*111, 1u<<(i%32), i%7 ? Shape::Capsule : Shape::Zone});
    }
    Batch b{routes, {{-13000, -9000}, 400, 69, 47}, stamps, queries, copper};
    const auto expected = reference(b);
    REQUIRE(expected.edges.size() > 100000);
    REQUIRE(expected.contacts.size() > 1000);
    const auto p = probe();
    std::string first;
    for (int i = 0; i < 5; ++i) {
        auto r = run(b, {});
        INFO(r.error);
        check(r, expected);
        REQUIRE(r.graph == (p.compute_ready ? metal : cpu));
        REQUIRE(r.raster == (p.compute_ready ? metal : cpu));
        REQUIRE(r.traversal == (p.ray_ready ? metal : cpu));
        if (p.ray_ready) {
            REQUIRE(r.candidates.size() >= expected.contacts.size());
            REQUIRE(r.candidates.size() < copper.size()*queries.size()/4);
        }
        auto hash = digest(r);
        if (!i) first = hash;
        REQUIRE(hash == first);
        std::cout << "run=" << i+1 << " edges=" << r.answers.edges.size() << " cells=" << r.answers.cells.size()
                  << " candidates=" << r.candidates.size() << " contacts=" << r.answers.contacts.size()
                  << " sha256=" << hash << '\n';
    }
}
}  // namespace
