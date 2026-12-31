// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/apple_silicon_cpu_squeeze.hpp"
#include "kr/metal4_timeline_bvh_refit.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <iostream>
#include <numeric>
#include <random>
#include <stdexcept>
#include <thread>
#include <utility>

#if defined(__APPLE__) && !defined(KR_CQ_PORTABLE)
#include <CommonCrypto/CommonDigest.h>
#include <pthread/qos.h>
#include <sys/sysctl.h>
#endif

namespace {
using namespace kr::cq;

Scene board() {
    Scene boxes;
    // Four overlapping layers, alternating horizontal and vertical tracks.
    for (int layer = 0; layer < 4; ++layer)
        for (int y = -16; y < 16; ++y)
            for (int x = -20; x < 20; ++x) {
                const bool vertical = (x + y) % 2 != 0;
                boxes.push_back({x * 10, y * 10, x * 10 + (vertical ? 1 : 10),
                                 y * 10 + (vertical ? 12 : 1), layer});
            }
    return boxes;
}

template<class A, class B>
double max_error(const A& values, const B& reference) {
    REQUIRE(values.size() == reference.size());
    double error = 0;
    for (std::size_t i = 0; i < values.size(); ++i) {
        const double delta = std::abs(double(values[i]) - reference[i]);
        if (!std::isfinite(delta))
            return INFINITY;
        error = std::max(error, delta);
    }
    return error;
}

TEST_CASE("CQ live Apple tiers and portable selection", "[cq]") {
    auto d = probe();
    std::cout << "Device " << d.name << " family " << d.apple_family << " Metal4 " << d.metal4
              << " residency " << d.residency << " RT " << d.raytracing
              << " simdgroup " << d.simdgroup_matrix << " tensor tier " << d.cooperative_tensor << '\n';
#if defined(__APPLE__) && !defined(KR_CQ_PORTABLE)
    REQUIRE_FALSE(d.name.empty());
    const bool paravirtual = d.name.find("Paravirtual") != std::string::npos;
    if (!paravirtual) {
        REQUIRE(d.apple_family >= 7);
        CHECK(d.simdgroup_matrix);
        CHECK(d.raytracing);
        if (__builtin_available(macOS 26.0, *)) {
            CHECK(d.metal4);
            CHECK(d.residency);
        }
    } else {
        CHECK(d.simdgroup_matrix == (d.apple_family >= 7));
    }
    CHECK(d.cooperative_tensor == (d.metal4 && d.apple_family >= 10));
#else
    CHECK(d.name.empty());
#endif
}

TEST_CASE("CQ Class A compacts partial waves, inactive waves and duplicate edges", "[cq]") {
    auto boxes = board();
    boxes.push_back({INT32_MIN, INT32_MIN, INT32_MAX, INT32_MAX, 0});
    std::vector<Candidate> candidates;
    for (unsigned i = 0; i < 5119; ++i) {
        candidates.push_back({i, i + 1, i % 7});
        candidates.push_back({i, i + 1, 1});
        candidates.push_back({i, 5120, i % 3});
        candidates.push_back({i, i, 1});
        candidates.push_back({i, (i + 1280) % 5120, 1});
    }
    auto expected = reference_edges(boxes, candidates);
    REQUIRE(expected.size() > 4000);
    for (unsigned pass = 0; pass < 5; ++pass) {
        auto actual = compact_edges(boxes, candidates);
        REQUIRE(actual == expected);
    }
    std::cout << "Class A " << candidates.size() << " candidates, " << expected.size()
              << " edges, 5/5 exact\n";
    for (auto& c : candidates)
        c.active = 0;
    CHECK(compact_edges(boxes, candidates).empty());
    CHECK(compact_edges({}, {}).empty());
    const Candidate last{0, 5120, 1};
    CHECK(compact_edges(boxes, {&last, 1}) == Edges{{0, 5120}});
    CHECK_THROWS_AS(compact_edges({}, {&last, 1}), std::out_of_range);
}

TEST_CASE("CQ Class B refits the same tree through four 20 percent moves", "[cq]") {
#if defined(__APPLE__) && !defined(KR_CQ_PORTABLE)
    if (!probe().raytracing)
        SKIP("Metal ray tracing unavailable on this host");
#endif
    std::vector<Scene> scenes{board()};
    for (int pass = 0; pass < 4; ++pass) {
        auto next = scenes.back();
        for (std::size_t i = pass; i < next.size(); i += 5) {
            auto& b = next[i];
            int dx = (pass % 2 ? -47 : 31), dy = (i % 2 ? 13 : -11);
            b.left += dx;
            b.right += dx;
            b.bottom += dy;
            b.top += dy;
        }
        scenes.push_back(std::move(next));
    }
    auto results = refit_series(scenes);
    REQUIRE(results.size() == scenes.size());
    Edges previous;
    for (std::size_t pass = 0; pass < scenes.size(); ++pass) {
        CAPTURE(pass);
        const auto& [refit, rebuild] = results[pass];
        auto oracle = exhaustive_pairs(scenes[pass]);
        REQUIRE_FALSE(oracle.empty());
        REQUIRE(oracle != previous);
        const auto delta = compare_pairs(oracle, refit);
        std::cout << "Class B pass " << pass << " boxes " << scenes[pass].size() << " pairs "
                  << oracle.size() << " missed " << delta.missed_pairs << " extra " << delta.extra_pairs << '\n';
        REQUIRE(delta.missed_pairs == 0);
        REQUIRE(delta.extra_pairs == 0);
        REQUIRE(rebuild == oracle);
        REQUIRE(refit == rebuild);
        previous = std::move(oracle);
    }
}

TEST_CASE("CQ BVH covers point boxes, extreme coordinates, row tails and validation", "[cq]") {
    constexpr int m = 1 << 21;
    Scene s{{-m, -m, m, m, -m}, {m, m, m, m, -m}, {-m, -m, -m, -m, -m},
            {m, m, m, m, m}, {m, m, m, m, m}};
    CHECK(refit_series({}).empty());
    std::array invalid{Scene{}, s};
    CHECK(refit_series({invalid.data(), 1}).front().refitted.empty());
    CHECK_THROWS_AS(refit_series(invalid), std::invalid_argument);
    auto bad = s;
    bad.back().right++;
    CHECK_THROWS_AS(refit_series({&bad, 1}), std::invalid_argument);
    auto diff = compare_pairs({{0, 1}, {1, 2}, {2, 3}}, {{0, 2}, {1, 2}, {4, 5}});
    CHECK(diff.missed_pairs == 2);
    CHECK(diff.extra_pairs == 2);
#if defined(__APPLE__) && !defined(KR_CQ_PORTABLE)
    if (!probe().raytracing) {
        CHECK_THROWS_AS(refit_series({&s, 1}), std::runtime_error);
        SKIP("Metal ray tracing unavailable on this host");
    }
#endif
    auto results = refit_series({&s, 1});
    REQUIRE(results[0].refitted == Edges{{0, 1}, {0, 2}, {3, 4}});
    CHECK(results[0].rebuilt == results[0].refitted);
}

TEST_CASE("CQ feature projection agrees with FP64 and repeats byte for byte", "[cq]") {
    Tile a, b;
    std::array<double, 256> expected{};
    for (int i = 0; i < 256; ++i) {
        a[i] = (i * 17 % 53 - 26) / 47.0f;
        b[i] = (i * 13 % 37 - 18) / 31.0f;
    }
    for (int i = 0; i < 16; ++i)
        for (int j = 0; j < 16; ++j)
            for (int k = 0; k < 16; ++k)
                expected[i * 16 + j] += double(a[i * 16 + k]) * b[k * 16 + j];
    Tile first{};
#if defined(__APPLE__) && !defined(KR_CQ_PORTABLE)
    std::array<unsigned char, CC_SHA256_DIGEST_LENGTH> hash{};
#endif
    for (int run = 0; run < 5; ++run) {
        auto out = project(a, b);
        if (!run)
            first = out;
        REQUIRE(out == first);
        REQUIRE(max_error(out, expected) <= 1e-2);
#if defined(__APPLE__) && !defined(KR_CQ_PORTABLE)
        decltype(hash) digest{};
        CC_SHA256(out.data(), sizeof(out), digest.data());
        if (!run)
            hash = digest;
        REQUIRE(digest == hash);
#endif
    }
    std::cout << "Projection max error " << max_error(first, expected);
#if defined(__APPLE__) && !defined(KR_CQ_PORTABLE)
    std::cout << " 5/5 SHA-256 ";
    for (auto byte : hash)
        std::cout << "0123456789abcdef"[byte >> 4] << "0123456789abcdef"[byte & 15];
    CHECK(max_error(project(a, b, Projection::simdgroup), expected) <= 1e-2);
    if (probe().metal4) {
        double error = max_error(project(a, b, Projection::cooperative), expected);
        std::cout << " cooperative max error " << error;
        CHECK(error <= 1e-2);
    }
#endif
    std::cout << '\n';
}

TEST_CASE("CQ wave defaults to performance cores and respects an explicit override", "[cq]") {
    const unsigned cores = performance_cores();
    REQUIRE(cores > 0);
    CHECK(wave_workers(0) == 0);
    CHECK(wave_workers(1) == 1);
    CHECK(wave_workers(cores + 3) == cores);
    CHECK(wave_workers(cores + 3, cores + 2) == cores + 2);
    CHECK(wave_workers(2, 10) == 2);
#if defined(__APPLE__) && !defined(KR_CQ_PORTABLE)
    unsigned raw = 0;
    std::size_t size = sizeof(raw);
    REQUIRE(sysctlbyname("hw.perflevel0.physicalcpu", &raw, &size, nullptr, 0) == 0);
    REQUIRE(raw == cores);
    std::cout << "Performance cores " << cores << '\n';
#endif

    constexpr unsigned workers = 12;
    std::vector<WorkerSlot128> slots(workers);
    std::atomic<unsigned> ready{0};
    std::array<bool, workers> interactive{};
    std::vector<std::thread> threads;
    for (unsigned w = 0; w < workers; ++w) {
        threads.emplace_back([&, w] {
            auto& slot = slots[w];
            bool qos = set_wave_qos();
#if defined(__APPLE__) && !defined(KR_CQ_PORTABLE)
            qos = qos && qos_class_self() == QOS_CLASS_USER_INTERACTIVE;
#endif
            ++ready;
            while (ready.load() < workers)
                std::this_thread::yield();
            for (unsigned step = 0; step < 10001; ++step) {
                ++slot.expansions;
                ++slot.pops;
                slot.pushes += w + 1;
                slot.frontier[step % slot.frontier.size()] += w + 1;
            }
            interactive[w] = qos;
        });
    }
    for (auto& t : threads)
        t.join();
    for (unsigned i = 0; i < workers; ++i) {
        const auto& slot = slots[i];
        CHECK(reinterpret_cast<std::uintptr_t>(&slot) % 128 == 0);
        CHECK(slot.expansions == 10001);
        CHECK(slot.pops == slot.expansions);
        CHECK(slot.pushes == 10001 * (i + 1));
        CHECK(std::accumulate(slot.frontier.begin(), slot.frontier.end(), 0u) == slot.pushes);
#if defined(__APPLE__) && !defined(KR_CQ_PORTABLE)
        CHECK(interactive[i]);
#else
        CHECK_FALSE(interactive[i]);
#endif
    }
}

TEST_CASE("CQ four-wide clearance handles layer, edge, overflow and tail cases", "[cq]") {
    auto boxes = board();
    boxes.insert(boxes.end(), {{INT32_MIN, -1, INT32_MIN, 1, 0},
                               {INT32_MAX, 0, INT32_MAX, 0, 0}, {2, 2, 2, 2, 1}});
    for (unsigned gap : {0u, 1u, 11u, UINT32_MAX}) {
        for (unsigned i = 0; i < boxes.size(); i += 37) {
            auto q = boxes[i];
            auto expected = clearance_mask(q, boxes, gap, Kernel::scalar);
            REQUIRE(clearance_mask(q, boxes, gap) == expected);
        }
    }
    const Scene ties{{2, 2, 3, 3, 0}, {-3, -3, -2, -2, 0}, {3, 0, 4, 0, 0}, {0, 0, 1, 1, 1}};
    CHECK(clearance_mask({-1, -1, 1, 1, 0}, ties, 1) == std::vector<std::uint8_t>{1, 1, 0, 0});
    const Scene limits{{INT32_MIN, 0, INT32_MIN, 0, 0}, {INT32_MAX, 0, INT32_MAX, 0, 0},
                       {0, 0, 0, 0, 0}, {1, 1, 1, 1, 1}};
    CHECK(clearance_mask(limits[1], limits, UINT32_MAX - 1) == std::vector<std::uint8_t>{0, 1, 1, 0});
    CHECK(clearance_mask(limits[0], limits, UINT32_MAX) == std::vector<std::uint8_t>{1, 1, 1, 0});
    auto extremes = clearance_mask({INT32_MAX, 0, INT32_MAX, 0, 0}, boxes, UINT32_MAX);
    CHECK(extremes[5120] == 1);
    CHECK(extremes[5121] == 1);
    CHECK(extremes[5122] == 0);
}

TEST_CASE("CQ packed raster preserves unaligned boundaries and partial vectors", "[cq]") {
    std::mt19937 rng(831);
    for (unsigned n = 0; n < 258; ++n) {
        std::vector<std::uint8_t> row(n + 2), mask(n);
        for (auto& x : row)
            x = static_cast<std::uint8_t>(rng());
        for (auto& x : mask)
            x = static_cast<std::uint8_t>(rng());
        auto expected = row;
        stamp_zone(std::span(expected).subspan(1, n), mask, Kernel::scalar);
        stamp_zone(std::span(row).subspan(1, n), mask);
        REQUIRE(row == expected);
        CHECK_THROWS_AS(stamp_zone(row, mask), std::invalid_argument);
    }
}

TEST_CASE("CQ dense Schur and multigrid agree with strict scalar FP64", "[cq]") {
    std::mt19937 rng(830);
    auto field = [&](unsigned size) {
        Field values(size);
        for (auto& v : values)
            v = (int(rng() % 101) - 50) / 113.0;
        return values;
    };
    constexpr unsigned n = 129, k = 97, w = 131, h = 65;
    auto d = field(n * n), c = field(n * k), x = field(k * n);
    auto error = max_error(schur(n, k, d, c, x), schur(n, k, d, c, x, Kernel::scalar));
    CHECK(error <= 1e-13);
    CHECK(schur(1, 1, Field{5}, Field{2}, Field{3}) == Field{-1});
    CHECK_THROWS_AS(schur(n, k, d, c, {}), std::invalid_argument);
    CHECK_THROWS_AS(schur(0, k, {}, {}, {}), std::invalid_argument);

    auto rhs = field(w * h), input = field(w * h);
    auto reference = input;
    for (int i = 0; i < 7; ++i) {
        input = smooth(w, h, input, rhs);
        reference = smooth(w, h, reference, rhs, Kernel::scalar);
    }
    const double stencil = max_error(input, reference);
    CHECK(stencil <= 1e-13);
    CHECK_THROWS_AS(smooth(2, 2, {}, {}), std::invalid_argument);
    CHECK_THROWS_AS(smooth(w, h, input, {}), std::invalid_argument);
    Field tiny{0, 1, 0, 2, 100, 3, 0, 4, 0};
    auto forcing = Field(9);
    forcing[4] = 2;
    auto expected = tiny;
    expected[4] = 3;
    CHECK(smooth(3, 3, tiny, forcing) == expected);
    std::cout << "Schur max error " << error << " smoother max error " << stencil << '\n';
}
} // namespace
