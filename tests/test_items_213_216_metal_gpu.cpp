// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Standalone: compile this file and src/gpu_{wave_tables_metal.cpp,
// wave_tables_metal_impl.mm,bvh_solver_metal.mm} with C++20, -Iinclude,
// -ffp-contract=off -fobjc-arc -DKR_METAL_TABLES -framework Metal -framework Foundation.
// CPU-only: omit the impl, macro and frameworks, compile the remaining .mm as C++.
#include "kr/gpu_bvh_solver_metal.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <limits>
#include <queue>
#include <sstream>
#include <stdexcept>
#ifdef KR_METAL_TABLES
#include <CommonCrypto/CommonDigest.h>
#endif

namespace {
using namespace kr::gpu::metal;
constexpr double tolerance = 1e-12;
#ifdef KR_METAL_TABLES
constexpr Mode mode = Mode::required;
#else
constexpr Mode mode = Mode::automatic;
#endif

void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
template <class Error = std::invalid_argument, class F> void rejects(F f) {
    try {
        f();
    } catch (const Error&) {
        return;
    }
    throw std::runtime_error("expected refusal");
}

struct Evidence {
    std::vector<unsigned char> bytes;
    template <class T> void add(T value) {
        const auto p = reinterpret_cast<const unsigned char*>(&value);
        bytes.insert(bytes.end(), p, p + sizeof(T));
    }
    template <class V> void table(const V& v) {
        add(v.size());
        for (auto x : v) add(x);
    }
    void pairs(const std::vector<Pair>& v) {
        add(v.size());
        for (auto [i, j] : v) {
            add(i);
            add(j);
        }
    }
#ifdef KR_METAL_TABLES
    std::string digest() const {
        unsigned char hash[CC_SHA256_DIGEST_LENGTH];
        check(bytes.size() <= UINT32_MAX && CC_SHA256(bytes.data(), CC_LONG(bytes.size()), hash), "SHA-256");
        std::ostringstream out;
        for (auto b : hash) out << std::hex << std::setfill('0') << std::setw(2) << unsigned(b);
        return out.str();
    }
#endif
};

void backend(const Dispatch& run, unsigned shared = 0, bool metal_required = true) {
#ifdef KR_METAL_TABLES
    if (metal_required) {
        check(run.backend == "metal" && !run.device_name.empty() && run.reason.empty(), "live Metal required");
        check(run.identical_buffers == shared, "bytesNoCopy identity");
        return;
    }
#endif
    (void)shared;
    (void)metal_required;
    check(run.backend == "cpu" && !run.reason.empty(), "automatic CPU fallback");
}

Wave make_wave() {
    Wave w{97, 71, 4, {}, {}, {}, {}};
    for (int16_t y = -3; y <= 3; ++y)
        for (int16_t x = -3; x <= 3; ++x)
            if (x * x + y * y <= 10) w.disk.push_back({x, y});
    uint32_t random = 541;
    for (unsigned i = 0; i < w.width * w.height * w.layers; ++i) {
        random = 1664525 * random + 1013904223;
        auto v = random >> 24;
        w.cells.push_back((v < 10    ? v % 4
                           : v == 10 ? 0x0ffffffe
                           : v == 11 ? 0x1fffffff
                                     : 0x0fffffff) |
                          (random & 0xe0000000));
        w.count.push_back(v % 4 == 0 ? uint16_t(random) : 0);
        w.rim_conflict.push_back(v % 3 == 1);
    }
    return w;
}

void test_wave(Evidence& evidence, bool report) {
    auto w = make_wave();
    auto ref = occupancy(w, Mode::cpu), result = occupancy(w, mode);
    backend(result.run, 6);
    check(ref.maximum == result.maximum && ref.blocker == result.blocker, "dense disk mismatch");
    evidence.table(result.maximum);
    evidence.table(result.blocker);
    if (report)
        std::cout << "A " << result.run.device_name << " cells=" << w.cells.size()
                  << " mismatches=0 shared=" << result.run.identical_buffers << "\n";

    Wave line{5,
              1,
              1,
              {{-1, 0}, {0, 0}, {1, 0}},
              {0x0fffffff, 0, 0, 1, 0x0fffffff},
              {0, 65535, 0, 5, 0},
              {0, 0, 1, 0, 1}};
    auto x = occupancy(line, mode);
    check(x.maximum == Pages<uint16_t>{0, 65535, 65535, 5, 5}, "rim confirmation");
    check(x.blocker == Pages<uint32_t>{~1u, 0, ~1u, ~1u, ~1u}, "owner merge and board edge");
    evidence.table(x.maximum);
    evidence.table(x.blocker);
}

// Build a second graph with arrival direction as part of its state. The exact
// cost pays bends and congestion, with no heuristic. Every start faces 'none'.
void test_graph(Evidence& evidence, bool report) {
    constexpr int w = 31, h = 23, layers = 4, plane = w * h, n = plane * layers, states = 10;
    constexpr int dx[] = {1, 1, 0, -1, -1, -1, 0, 1}, dy[] = {0, 1, 1, 1, 0, -1, -1, -1};
    StaticGraph g{{0}, {}, {0, plane - 1, 3 * plane + 17}};
    std::vector<std::vector<Edge>> incoming(n * states);
    for (int u = 0; u < n; ++u) {
        int x = u % w, y = u % plane / w, layer = u / plane;
        auto step = [&](int v, int d, int c) {
            if (u == 42 || v == 42 || (v % 37 == 3 && d != 8)) return;
            g.edges.push_back({uint32_t(v), uint32_t(c)});
            for (int from = 0; from < states; ++from) {
                int bend = from < 8 && d < 8 && from != d ? 21 : 0;
                incoming[v * states + d].push_back({uint32_t(u * states + from), uint32_t(c + bend + v % 7)});
            }
        };
        for (int d = 0; d < 8; ++d) {
            int xx = x + dx[d], yy = y + dy[d];
            if (xx >= 0 && xx < w && yy >= 0 && yy < h && (u + d) % 13)
                step(layer * plane + yy * w + xx, d, 10 + layer * 3 + d + (d % 2) * 4);
        }
        for (int l = 0; l < layers; ++l)
            if (l != layer && (x + 3 * y + layer + 2 * l) % 7 == 0)
                step(l * plane + u % plane, 8, 43 + layer + 3 * l);
        g.row.push_back(uint32_t(g.edges.size()));
    }
    using Label = std::pair<uint64_t, uint32_t>;
    std::priority_queue<Label, std::vector<Label>, std::greater<>> q;
    std::vector<uint64_t> exact(n * states, UINT64_MAX);
    for (auto goal : g.goals)
        for (int d = 0; d < states; ++d) {
            auto id = goal * states + d;
            exact[id] = 0;
            q.emplace(0, id);
        }
    while (!q.empty()) {
        auto [cost, i] = q.top();
        q.pop();
        if (cost != exact[i]) continue;
        for (auto [v, price] : incoming[i])
            if (cost + price < exact[v]) {
                exact[v] = cost + price;
                q.emplace(exact[v], v);
            }
    }
    auto ref = distances(g, Mode::cpu), result = distances(g, mode);
    backend(result.run, 4);
    check(ref.cost == result.cost, "reverse Dijkstra mismatch");
    unsigned reachable = 0, strict = 0;
    for (int i = 0; i < n; ++i) {
        auto truth = exact[i * states + 9];
        check(result.cost[i] <= truth, "inadmissible static distance");
        reachable += truth != UINT64_MAX;
        strict += result.cost[i] < truth;
    }
    check(reachable > n / 2 && strict > n / 2 && result.cost[42] == UINT64_MAX, "reachability coverage");
    evidence.table(result.cost);
    if (report)
        std::cout << "C cells=" << n << " reachable=" << reachable
                  << " inadmissible=0 mismatches=0 shared=" << result.run.identical_buffers << "\n";

    auto wide = distances({{0, 1, 3, 3}, {{1, UINT32_MAX}, {0, 0}, {2, UINT32_MAX}}, {2, 2}}, mode);
    check(wide.cost[0] == 2ull * UINT32_MAX, "wide distance");
    auto empty = distances({{0, 0}, {}, {}}, mode);
    check(empty.cost[0] == UINT64_MAX, "no goals");
    // Stop after one successful relaxation, before the source can see the goal.
    StaticGraph limited{{0, 1, 2, 2}, {{1, 7}, {2, 11}}, {2}, 1};
    auto restart = distances(limited);
    check(restart.run.backend == "cpu" && !restart.run.reason.empty() && restart.cost == Pages<uint64_t>{18, 11, 0},
          "partial relaxation restart");
    rejects<std::runtime_error>([&] { (void)distances(limited, Mode::required); });
    evidence.table(wide.cost);
    evidence.table(empty.cost);
}

void test_filter(Evidence& evidence, bool report) {
    Mode filter_mode = mode;
#ifdef KR_METAL_TABLES
    bool filter_metal = true;
    {
        const std::array<Copper, 1> probe_c = {Copper{{0, 0}, {10, 0}, 1}};
        auto probe_r = clearance(probe_c, probe_c, 10, Mode::automatic);
        if (probe_r.run.backend == "cpu" && probe_r.run.reason == "Metal ray queries unavailable") {
            rejects<std::runtime_error>([&] { (void)clearance(probe_c, probe_c, 10, Mode::required); });
            filter_mode = Mode::automatic;
            filter_metal = false;
        }
    }
#else
    const bool filter_metal = false;
#endif
    for (int origin : {0, 900000000, -900000000}) {
        std::vector<Copper> copper = {{{origin - 500, origin}, {origin + 500, origin}, 10}};
        std::vector<Copper> queries;
        for (int y : {119, 120, 121}) queries.push_back({{origin - 80, origin + y}, {origin + 91, origin + y}, 10});
        queries.push_back({{origin, origin - 200}, {origin, origin + 200}, 0});
        queries.push_back({{origin + 609, origin}, {origin + 609, origin}, 0});
        auto batch = clearance(copper, queries, 100, filter_mode);
        backend(batch.run, 0, filter_metal);
        check(batch.violations == std::vector<Pair>{{0, 0}, {3, 0}, {4, 0}}, "nm boundary, crossing or pad");
        check(std::binary_search(batch.candidates.begin(), batch.candidates.end(), Pair{1, 0}) &&
                  std::binary_search(batch.candidates.begin(), batch.candidates.end(), Pair{2, 0}),
              "guard lost boundary");
        evidence.pairs(batch.candidates);
        evidence.pairs(batch.violations);
    }
    // Exercise both words of the integer products. The centre projection
    // is interior, and changing its distance by a nm flips the CPU decision.
    std::array<Copper, 1> long_trace = {Copper{{-1000000000, -500000000}, {1000000000, -500000000}, 0}};
    std::array<Copper, 3> pads{};
    for (int i = 0; i < 3; ++i) pads[i] = {{0, 499999999 + i}, {0, 499999999 + i}, 0};
    auto large = clearance(long_trace, pads, 1000000000, filter_mode);
    check(large.violations == std::vector<Pair>{{0, 0}}, "wide integer projection");
    evidence.pairs(large.candidates);
    evidence.pairs(large.violations);
    std::vector<Copper> board, queries;
    for (int y = 0; y < 47; ++y)
        for (int x = 0; x < 53; ++x) {
            int u = 800000000 + x * 10017, v = -800000000 + y * 9991;
            board.push_back({{u, v}, {u + (x % 3) * 6511, v + (y % 3) * 9017}, uint32_t(500 + x * 7)});
            queries.push_back({{u - 7100, v + 13571}, {u + 11901, v - 3179}, uint32_t(405 + y * 3)});
        }
    auto exact = clearance(board, queries, 1500, Mode::cpu);
    auto filtered = clearance(board, queries, 1500, filter_mode);
    backend(filtered.run, 0, filter_metal);
    check(exact.violations.size() > board.size() && filtered.violations == exact.violations, "missed BVH pair");
#ifdef KR_METAL_TABLES
    if (filter_metal) check(filtered.candidates.size() < exact.candidates.size() / 10, "BVH did not prune");
#endif
    if (report)
        std::cout << "B segments=" << board.size() << " pairs=" << exact.candidates.size()
                  << " candidates=" << filtered.candidates.size() << " violations=" << exact.violations.size()
                  << " missed=0\n";
    evidence.pairs(filtered.candidates);
    evidence.pairs(filtered.violations);
}

System conductance(int w, int h) {
    System a{{0}, {}, {}, {}};
    for (int i = 0; i < w * h; ++i) {
        auto item = [&](int j, double value) {
            a.column.push_back(j);
            a.value.push_back(value);
        };
        double g = h == 1 ? 1.0 : 1.0 + (i / w % 5) * 0.25;
        if (i >= w) item(i - w, -1);
        if (i % w) item(i - 1, -g);
        item(i, 2 * g + (i >= w) + (i + w < w * h));
        if (i % w < w - 1) item(i + 1, -g);
        if (i + w < w * h) item(i + w, -1);
        a.row.push_back(uint32_t(a.value.size()));
        a.rhs.push_back(i % w == 0 ? g : 0);
    }
    return a;
}

void test_solver(Evidence& evidence, bool report) {
    for (auto [w, h] : {std::pair{7, 1}, {49, 1}, {19, 13}}) {
        auto a = conductance(w, h);
        auto cpu = solve(a, tolerance, Mode::cpu), s = solve(a, tolerance, mode);
        backend(s);
#ifdef KR_METAL_TABLES
        check(s.precision == "fp32-metal+fp64-cpu-residual" && s.outer_refinements > 1, "mixed precision");
#endif
        check(s.inner_iterations && s.tolerance == tolerance && s.relative_residual <= tolerance,
              "solver residual");
        double r2 = 0, b2 = 0;
        for (std::size_t i = 0; i < s.x.size(); ++i) {
            double exact = double(w - int(i % w)) / (w + 1);
            check(std::abs(s.x[i] - cpu.x[i]) < 1e-10 && std::abs(s.x[i] - exact) < 1e-10, "conductance solution");
            double r = a.rhs[i];
            for (auto j = a.row[i]; j < a.row[i + 1]; ++j) r -= s.x[a.column[j]] * a.value[j];
            r2 += r * r;
            b2 += a.rhs[i] * a.rhs[i];
        }
        check(std::sqrt(r2 / b2) <= tolerance, "independent residual");
        evidence.table(s.x);
        evidence.add(s.relative_residual);
        evidence.add(s.outer_refinements);
        evidence.add(s.inner_iterations);
        if (report)
            std::cout << "D " << w << "x" << h << " backend=" << s.backend << " device_name=" << s.device_name
                      << " precision=" << s.precision << " outer_refinements=" << s.outer_refinements
                      << " inner_iterations=" << s.inner_iterations << " relative_residual=" << s.relative_residual
                      << " tolerance=" << s.tolerance << "\n";
    }
    auto ill = solve({{0, 1, 2}, {0, 1}, {1e-16, 1}, {1e-16, 1}}, tolerance);
    check(ill.backend == "cpu" && ill.reason == "unsafe FP32 diagonal range" && ill.x == std::vector<double>{1, 1},
          "ill-conditioned fallback");
    // SPD in binary64, singular after narrowing. The GPU encounters zero
    // curvature on its first step and cannot certify a solution.
    constexpr double off = -1.0 + 0x1p-30;
    auto stalled = solve({{0, 2, 4}, {0, 1, 0, 1}, {1, off, off, 1}, {1, 1}}, tolerance, mode);
    check(stalled.backend == "cpu" && stalled.x == std::vector<double>{0x1p30, 0x1p30} &&
              stalled.relative_residual == 0,
          "singular FP32 restart");
#ifdef KR_METAL_TABLES
    check(stalled.outer_refinements == 1 && stalled.reason == "FP32 refinement stalled", "GPU breakdown");
    evidence.add(stalled.outer_refinements);
    evidence.table(stalled.x);
#endif
    if (report) std::cout << "D fallback=" << ill.reason << " residual=" << ill.relative_residual << "\n";
}

void test_refusal() {
    rejects<std::bad_array_new_length>([] { (void)detail::page_bytes(SIZE_MAX); });
    rejects([] { (void)occupancy({}); });
    auto w = make_wave();
    w.count.clear();
    rejects([&] { (void)occupancy(w); });
    rejects([] { (void)distances({{0, 2, 1}, {{0, 1}}, {0}}); });
    rejects([] { (void)distances({{0, 1}, {{1, 0}}, {}}); });
    rejects([] { (void)distances({{0, 0}, {}, {1}}); });
    check(clearance({}, {}, 0).violations.empty(), "empty batch");
    const std::array<Copper, 1> bad = {Copper{{INT32_MIN, 0}, {0, 0}, 0}};
    rejects([&] { (void)clearance(bad, {}, 1); });
    rejects([] { (void)clearance({}, {}, UINT32_MAX); });
    rejects([] { (void)solve({}, 0); });
    rejects([] { (void)solve({}, tolerance); });
    rejects([] { (void)solve({{0, 1}, {2}, {1}, {1}}, tolerance); });
    rejects([] { (void)solve({{0, 1}, {0}, {0}, {1}}, tolerance); });
    check(solve({{0, 1}, {0}, {1}, {0}}, tolerance).x[0] == 0, "zero RHS");
    rejects<std::runtime_error>(
        [] { (void)solve({{0, 2, 4}, {0, 1, 0, 1}, {1, 2, 2, 1}, {1, -1}}, tolerance, Mode::cpu); });
#ifndef KR_METAL_TABLES
    rejects<std::runtime_error>([] { (void)occupancy(make_wave(), Mode::required); });
    rejects<std::runtime_error>([] { (void)distances({{0, 0}, {}, {}}, Mode::required); });
    rejects<std::runtime_error>([] { (void)solve(conductance(3, 1), tolerance, Mode::required); });
    rejects<std::runtime_error>([] {
        const std::array<Copper, 1> pad{};
        (void)clearance(pad, pad, 1, Mode::required);
    });
#endif
}
} // namespace

int main() try {
    test_refusal();
#ifdef KR_METAL_TABLES
    std::string first;
    constexpr int repeats = 5;
#else
    constexpr int repeats = 1;
#endif
    for (int i = 0; i < repeats; ++i) {
        Evidence e;
        test_wave(e, !i);
        test_graph(e, !i);
        test_filter(e, !i);
        test_solver(e, !i);
#ifdef KR_METAL_TABLES
        auto hash = e.digest();
        if (!i) first = hash;
        std::cout << "GPU " << i + 1 << "/5 SHA-256 " << hash << std::endl;
        check(hash == first, "GPU repeatability");
#endif
    }
    std::cout << "PASS\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "FAIL " << e.what() << "\n";
    return 1;
}
