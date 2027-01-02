// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/apple_silicon_cpu_squeeze.hpp"
#include "kr/gpu_vendor_scoped_kernels.hpp"
#include "kr/input_sha256.hpp"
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
    CHECK(d.simdgroup_matrix == (d.apple_family >= 7));
    CHECK(d.hardware_refit == (d.raytracing && d.apple_family >= 9));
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
    Traversal used{};
    auto results = refit_series(scenes, &used);
    CHECK(used == (probe().hardware_refit ? Traversal::hardware : Traversal::software));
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
        Projection used{};
        auto out = project(a, b, Projection::automatic, &used);
        const auto d = probe();
        CHECK(used == (d.cooperative_tensor ? Projection::cooperative :
                       d.simdgroup_matrix ? Projection::simdgroup : Projection::cpu));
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
    Projection cpu_used{};
    CHECK(max_error(project(a, b, Projection::cpu, &cpu_used), expected) <= 1e-6);
    CHECK(cpu_used == Projection::cpu);
    std::cout << "Projection max error " << max_error(first, expected);
#if defined(__APPLE__) && !defined(KR_CQ_PORTABLE)
    std::cout << " 5/5 SHA-256 ";
    for (auto byte : hash)
        std::cout << "0123456789abcdef"[byte >> 4] << "0123456789abcdef"[byte & 15];
    Projection simd_used{};
    CHECK(max_error(project(a, b, Projection::simdgroup, &simd_used), expected) <= 1e-2);
    CHECK(simd_used == (probe().simdgroup_matrix ? Projection::simdgroup : Projection::cpu));
    {
        Projection coop_used{};
        auto coop = project(a, b, Projection::cooperative, &coop_used);
        double error = max_error(coop, expected);
        if (probe().cooperative_tensor) {
            CHECK(coop_used == Projection::cooperative);
            std::cout << " cooperative max error " << error;
        } else {
            CHECK(coop_used == (probe().simdgroup_matrix ? Projection::simdgroup : Projection::cpu));
            CHECK(coop == project(a, b, Projection::simdgroup));
        }
        CHECK(error <= 1e-2);
    }
#endif
    std::cout << '\n';
}

TEST_CASE("CQ timeline selection requires both the OS and a usable residency set", "[cq][830]") {
    Device d;
    CHECK(select_timeline(d) == Timeline::cpu);
    for (unsigned family : {7u, 8u, 9u, 10u}) {
        d = capabilities(family, false, true, false);
        CHECK_FALSE(d.hardware_refit);
        CHECK_FALSE(d.cooperative_tensor);
        CHECK(d.simdgroup_matrix);
        CHECK(select_timeline(d) == Timeline::fenced);
        d = capabilities(family, true, false, true);
        CHECK(d.hardware_refit == (family >= 9));
        CHECK(d.cooperative_tensor == (family >= 10));
        CHECK(select_timeline(d) == Timeline::fenced);
        d.residency = true;
        CHECK(select_timeline(d) == Timeline::metal4);
        CHECK(select_timeline(d, Timeline::fenced) == Timeline::fenced);
        CHECK(select_timeline(d, Timeline::cpu) == Timeline::cpu);
    }
}

std::string wave_hash(const BatchResult& batch) {
    std::string bytes;
    for (const auto& w : batch.waves) {
        for (const auto& edge : w.edges)
            bytes.append(reinterpret_cast<const char*>(edge.data()), 2 * sizeof(std::uint32_t));
        for (const auto cell : w.cells)
            bytes.append(reinterpret_cast<const char*>(&cell), sizeof(cell));
        bytes.append(reinterpret_cast<const char*>(w.scores.data()), sizeof(Tile));
    }
    return kr::input_sha256(bytes);
}

TEST_CASE("CQ GPU-sized ICB ranges, exact occupancy and fused dense scores", "[cq][830]") {
    auto boxes = board();
    std::vector<Candidate> candidates;
    for (unsigned i = 0; i < 12583; ++i) {
        const auto j = i % 5119;
        candidates.push_back({j, j + 1, i % 5});
    }
    std::vector<Candidate> full(4097, {0, 1, 1});
    std::vector<Candidate> inactive(33, {1, 2, 0});
    // Fewer than 256 boxes exercises zero-padded GPU feature tile extraction.
    const std::span small_boxes = std::span(boxes).first(10);
    const std::array<Candidate, 4> small_cands{{{0, 1, 1}, {1, 2, 1}, {0, 2, 1}, {2, 3, 0}}};
    const std::array waves{Wave{boxes, candidates}, Wave{boxes, {}}, Wave{boxes, inactive},
                           Wave{boxes, std::span(full).first(4096)}, Wave{boxes, full},
                           Wave{small_boxes, small_cands}};
    Tile weights;
    for (int i = 0; i < 256; ++i)
        weights[i] = (i % 23 - 11) / 31.0f;
    const auto cpu = score_waves(waves, weights, Timeline::cpu);
    REQUIRE(cpu.waves.size() == waves.size());
    REQUIRE(cpu.waves[4].cells.front() == 4097);
    REQUIRE(cpu.waves[3].cells.front() == 4096);
    REQUIRE(cpu.waves.back().cells.size() == small_boxes.size());
    REQUIRE(score_waves({}, weights).waves.empty());
    const auto info = probe();
    for (const auto limit : {Timeline::fenced, Timeline::metal4}) {
        const auto run = [&] { return score_waves(waves, weights, limit); };
        std::string hash;
        for (int pass = 0; pass < 5; ++pass) {
            const auto batch = run();
            REQUIRE(batch.used == select_timeline(info, limit));
            CHECK(batch.tensor == info.cooperative_tensor);
            REQUIRE(batch.waves.size() == waves.size());
            for (std::size_t i = 0; i < waves.size(); ++i) {
                REQUIRE(batch.waves[i].edges == cpu.waves[i].edges);
                REQUIRE(batch.waves[i].cells == cpu.waves[i].cells);
                CHECK(max_error(batch.waves[i].scores, cpu.waves[i].scores) <= 1e-2);
            }
            if (!pass)
                hash = wave_hash(batch);
            REQUIRE(wave_hash(batch) == hash);
        }
        std::array<BatchResult, 4> results;
        std::vector<std::thread> threads;
        for (auto& r : results)
            threads.emplace_back([&run, &r] { r = run(); });
        for (auto& t : threads)
            t.join();
        for (const auto& result : results) {
            CHECK(result.used == select_timeline(info, limit));
            CHECK(wave_hash(result) == hash);
        }
        std::cout << "Timeline " << static_cast<int>(select_timeline(info, limit))
                  << " 5/5, 1t == 4t, SHA-256 " << hash << '\n';
    }
}

TEST_CASE("CQ copper moves retain every exact capsule clearance pair", "[cq][830]") {
    namespace scoped = kr::gpu::scoped;
    std::vector<Scene> scenes;
    std::vector<Edges> conflicts;
    for (int step = 0; step < 5; ++step) {
        std::vector<scoped::Shape> copper;
        auto& boxes = scenes.emplace_back();
        for (int i = 0; i < 137; ++i) {
            const int x = (i % 13) * 31 + (i % 5 ? 0 : step * 19);
            const int y = (i / 13) * 25 - (i % 3 ? 0 : step * 7);
            const int layer = (i % 7 == 0) ? step % 2 : 0;
            const int dx = i % 4 ? 41 : 0, dy = i % 2 ? -17 : 0;
            const int r = 3 + i % 3;
            copper.push_back({{x, y}, {x + dx, y + dy}, static_cast<unsigned>(i), 1u << layer,
                              static_cast<unsigned>(r), 2});
            boxes.push_back({x - r - 2, y + dy - r - 2, x + dx + r + 2, y + r + 2, layer});
        }
        auto& pairs = conflicts.emplace_back();
        for (auto [u, v] : scoped::exact_pairs(copper))
            pairs.push_back({u, v});
        REQUIRE_FALSE(pairs.empty());
    }
    for (auto mode : {Refit::automatic, Refit::allow_emulation}) {
        Traversal used{};
        const auto batch = refit_series(scenes, &used, mode);
        const auto device = probe();
        if (device.hardware_refit)
            REQUIRE(used == Traversal::hardware);
        else if (device.raytracing && mode == Refit::allow_emulation)
            REQUIRE(used == Traversal::metal_query);
        else
            REQUIRE(used == Traversal::software);
        REQUIRE(batch.size() == scenes.size());
        Traversal incremental_used{};
        auto edits = refit_series(scenes, &incremental_used, mode, Rebuild::refit_only);
        REQUIRE(incremental_used == used);
        REQUIRE(edits.size() == scenes.size());
        auto series_hash = [](const std::vector<Snapshot>& series) {
            std::string bytes;
            for (const auto& s : series) {
                const std::uint64_t count = s.refitted.size();
                bytes.append(reinterpret_cast<const char*>(&count), sizeof(count));
                for (const auto& e : s.refitted)
                    bytes.append(reinterpret_cast<const char*>(e.data()), 2 * sizeof(std::uint32_t));
            }
            return kr::input_sha256(bytes);
        };
        const std::string ref_hash = series_hash(edits);
        for (int repeat = 0; repeat < 4; ++repeat) {
            Traversal repeat_used{};
            auto again = refit_series(scenes, &repeat_used, mode, Rebuild::refit_only);
            REQUIRE(repeat_used == used);
            REQUIRE(series_hash(again) == ref_hash);
        }
        std::size_t contacts = 0;
        for (std::size_t i = 0; i < scenes.size(); ++i) {
            REQUIRE(edits[i].rebuilt.empty());
            REQUIRE(edits[i].refitted == batch[i].rebuilt);
            REQUIRE(batch[i].refitted == batch[i].rebuilt);
            REQUIRE(batch[i].rebuilt == exhaustive_pairs(scenes[i]));
            REQUIRE(compare_pairs(conflicts[i], batch[i].refitted).missed_pairs == 0);
            contacts += conflicts[i].size();
        }
        std::cout << "Traversal " << static_cast<int>(used) << " exact contacts " << contacts
                  << ", zero missed, 5/5 SHA-256 " << ref_hash << '\n';
    }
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
