// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Standalone C++20 harness. Run from the checkout root. Optional first
// argument records binary result payloads for independent sha256sum runs.
// Define KR_HAS_HIP and/or KR_HAS_VULKAN to require live execution.
#include "kr/gpu_bvh_solver_amd.hpp"
#include "kr/gpu_wave_tables_hip.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <queue>
#include <stdexcept>

namespace {
using namespace kr::gpu;
std::ofstream payload;
bool expect_refusal = false;
template <class T> void record(const T& value) {
    if (payload.is_open()) payload.write(reinterpret_cast<const char*>(&value), sizeof(value));
}
template <class T> void record(const std::vector<T>& v) {
    record(uint64_t(v.size()));
    for (const auto& x : v) record(x);
}
void expect(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}
template <class F> void rejects(F f) {
    try {
        f();
    } catch (const std::logic_error&) {
        return;
    }
    throw std::runtime_error("expected rejection");
}
void check_device(const std::string& backend, const std::string& reason, const std::string& requested) {
    bool live = false;
#ifdef KR_HAS_HIP
    if (requested.starts_with("hip")) live = true;
#endif
#ifdef KR_HAS_VULKAN
    if (requested.starts_with("vulkan")) live = true;
#endif
    if (expect_refusal) live = false;
    expect(live ? backend == requested && reason.empty() : backend == "cpu" && !reason.empty(),
           "unexpected " + requested + " dispatch: " + backend + " " + reason);
}

// Independent expanded-state oracle. Each incoming direction is a
// separate state, including a fresh start or a via (8). Reverse shortest
// paths include bend, congestion and via penalties omitted by the bound.
std::vector<uint64_t> routed_cost(const FrozenWave& b, const WaveRequest& q) {
    struct Edge {
        unsigned from, dir, price;
    };
    const unsigned n = static_cast<unsigned>(b.cells.size()), area = b.width * b.height;
    std::vector<std::vector<Edge>> incoming(n);
    for (unsigned u = 0; u < n; ++u) {
        int dx = 1, dy = 0;
        for (unsigned d = 0; d < 8; ++d) {
            int x = int(u % b.width) + dx, y = int(u / b.width % b.height) + dy;
            if ((q.directions[u] & (1u << d)) && unsigned(x) < b.width && unsigned(y) < b.height)
                incoming[u / area * area + y * b.width + x].push_back({u, d, q.costs[u / area][d]});
            const auto old = dx;
            dx = std::clamp(dx - dy, -1, 1);
            dy = std::clamp(old + dy, -1, 1);
        }
    }
    for (auto via : q.vias) incoming[via.to].push_back({via.from, 8, via.cost});
    std::vector<uint64_t> dist(9 * n, wave_infinity);
    using Label = std::pair<uint64_t, unsigned>;
    std::priority_queue<Label, std::vector<Label>, std::greater<>> heap;
    auto relax = [&](unsigned i, uint64_t c) {
        if (c < dist[i]) {
            dist[i] = c;
            heap.emplace(c, i);
        }
    };
    for (auto g : q.goals)
        for (unsigned i = 0; i < 9; ++i) relax(9 * g + i, 0);
    while (!heap.empty()) {
        auto [cost, state] = heap.top();
        heap.pop();
        if (dist[state] != cost) continue;
        for (auto e : incoming[state / 9])
            if (e.dir == state % 9)
                for (unsigned prev = 0; prev < 9; ++prev)
                    relax(9 * e.from + prev, cost + e.price + b.counts[state / 9] +
                                                 (e.dir == 8                   ? 13
                                                  : prev != 8 && prev != e.dir ? 5
                                                                               : 0));
    }
    std::vector<uint64_t> true_cost;
    for (unsigned i = 0; i < n; ++i) true_cost.push_back(dist[9 * i + 8]);
    return true_cost;
}
void compare(const WaveResult& r, const WaveResult& ref) {
    check_device(r.backend, r.reason, "hip");
    for (size_t j = 0; j < r.indices.size(); ++j) {
        auto i = r.indices[j];
        expect(r.blocker[j] == ref.blocker.at(i) && r.occupancy[j] == ref.occupancy.at(i), "Class A mismatch");
        expect(r.distance[j] == ref.distance.at(i), "Class C mismatch");
    }
    record(r.indices);
    record(r.blocker);
    record(r.occupancy);
    record(r.distance);
}

void waves() {
    constexpr unsigned w = 79, h = 53, area = w * h, n = area * 4;
    FrozenWave b{w, h, 4, {}, {}};
    WaveRequest q;
    q.disk = {{-2, -1, 1}, {-1, -2, 2}, {0, -2, 2}, {1, -2, 2}, {2, -1, 1}};
    q.goals = {w * 2 + 2, area * 3 + area / 2, area * 2 - 84};
    for (unsigned l = 0; l < 4; ++l) q.costs.push_back({7 + l, 13, 9 + l, 17, 11 + l, 14, 10 + l, 16});
    for (unsigned i = 0; i < n; ++i) {
        b.cells.push_back(i % 127 == 0   ? 0x1fffffffu
                          : i % 103 == 0 ? 0x0ffffffeu
                          : i % 23 == 0  ? i % 7
                                         : 0xafffffffu);
        b.counts.push_back(i % 5 == 0 ? uint16_t(i * 139) : 0);
        q.rim_conflict.push_back(i % 3 != 0);
        q.directions.push_back(i % 61 == 0 ? 0 : 255 ^ (1u << (i % 8)));
        if (i % 17 == 0 && i + area < n) q.vias.push_back({i, i + area, 32 + i % 9});
        if (i % 31 == 0 && i >= area) q.vias.push_back({i, i - area, 48});
    }
    HipWaveTables cpu(b, false), gpu(b);
    auto partial = q;
    partial.tiles = {{0, 0, 0, 13, 11}, {2, 6, 15, 15, 22}, {3, 62, 49, 17, 4}};
    gpu.submit(0, q);
    gpu.submit(1, partial);
    rejects([&] { gpu.submit(0, q); });
    cpu.submit(0, q);
    auto ref = cpu.finish(0);
    auto part = gpu.finish(1), all = gpu.finish(0);
    rejects([&] { gpu.finish(0); });
    expect(all.indices.size() == n && part.indices.size() == 541 && part.indices.front() == 0 &&
               part.indices.back() == n - 1,
           "tile coverage");
    compare(all, ref);
    compare(part, ref);
    auto exact = routed_cost(b, q);
    size_t reachable = 0, strict = 0;
    for (unsigned i = 0; i < n; ++i) {
        expect(all.indices[i] == i && all.distance[i] <= exact[i], "inadmissible distance");
        reachable += all.distance[i] != wave_infinity;
        strict += all.distance[i] < exact[i];
    }
    expect(reachable > n * 9 / 10 && reachable < n && strict > 0, "trivial wave fixture");
    if (all.backend == "hip")
        expect(part.table_bytes_read == part.indices.size() * 14 && all.table_bytes_read == n * 14 &&
                   part.table_bytes_read + part.control_bytes_read < all.table_bytes_read,
               "selective readback");
    std::cout << "A/C " << all.backend << " " << all.device_name << " cells=" << n << " reachable=" << reachable
              << " mismatches=0 inadmissible=0 partial=" << part.table_bytes_read
              << " control=" << part.control_bytes_read << " full=" << all.table_bytes_read << "\n";

    q.disk = {{0, -1, 1}};
    q.goals = {0};
    cpu.submit(1, q);
    gpu.submit(1, q);
    compare(gpu.finish(1), cpu.finish(1));
    auto bad = q;
    bad.vias.push_back({0, 1, 1});
    rejects([&] { gpu.submit(0, bad); });
    bad = q;
    bad.tiles = {{0, 0, 0, 2, 1}, {0, 1, 0, 1, 1}};
    rejects([&] { gpu.submit(0, bad); });
    rejects([] { HipWaveTables invalid({UINT32_MAX, 2, 1, {}, {}}); });

    FrozenWave tiny{6, 1, 1, {2, 2, 0x0fffffff, 3, 4, 0x0fffffff}, {0, 0, 9, 0, 0, 7}};
    WaveRequest one{{{0, -1, 1}}, {0, 0, 0, 1, 0, 0}, {1, 1, 1, 1, 1, 0}, {{UINT32_MAX}}, {}, {5}, {}};
    HipWaveTables small(tiny);
    small.submit(0, one);
    auto r = small.finish(0);
    check_device(r.backend, r.reason, "hip");
    expect(r.blocker == std::vector<uint32_t>(
                            {wave_blocked, 2, wave_blocked, wave_blocked, wave_blocked, wave_blocked}) &&
               r.occupancy == std::vector<uint16_t>({0, 0, 9, 9, 0, 7}) &&
               r.distance[0] == uint64_t(UINT32_MAX) * 5,
           "owner, rim or wide distance");
    record(r.distance);
    record(r.occupancy);
    record(r.blocker);
}

ClearanceResult batch(std::span<const CopperNm> board, std::span<const CopperNm> queries, unsigned gap) {
    auto result = amd_clearance(board, queries, gap);
    check_device(result.backend, result.reason, "vulkan_ray_query");
    auto oracle = amd_clearance(board, queries, gap, false);
    expect(result.violations == oracle.violations && !oracle.violations.empty(), "clearance oracle mismatch");
    expect(std::includes(result.candidates.begin(), result.candidates.end(), oracle.violations.begin(),
                         oracle.violations.end()),
           "missed pair");
    for (auto* set : {&result.candidates, &result.violations}) {
        record(set->size());
        for (auto [i, j] : *set) {
            record(i);
            record(j);
        }
    }
    std::cout << "B " << result.backend << " " << result.device_name
              << " pairs=" << board.size() * queries.size() << " candidates=" << result.candidates.size()
              << " violations=" << result.violations.size() << " missed=0\n";
    return result;
}

// These two pinned fixtures use single-line segment records. Exercise
// geometry only, independent of net exemptions and connectivity.
void copper_fixture(const char* path, size_t expected) {
#ifdef KR_SOURCE_DIR
    const auto full = std::filesystem::path(KR_SOURCE_DIR) / path;
#else
    const auto full = std::filesystem::path(path);
#endif
    std::ifstream input(full);
    expect(input.good(), std::string("missing fixture: ") + full.string());
    std::vector<CopperNm> board;
    std::string line;
    bool first = true;
    while (std::getline(input, line)) {
        if (first) {
            first = false;
            if (line.starts_with("version https://git-lfs.github.com/spec/v1")) return;
        }
        if (line.find("(segment ") == std::string::npos || line.find("\"F.Cu\"") == std::string::npos) continue;
        double x{}, y{}, u{}, v{}, width{};
        const auto start = line.find("(start ");
        expect(start != std::string::npos &&
#ifdef _MSC_VER
                   sscanf_s(line.c_str() + start, "(start %lf %lf) (end %lf %lf) (width %lf)", &x, &y, &u, &v,
                            &width) == 5,
#else
                   std::sscanf(line.c_str() + start, "(start %lf %lf) (end %lf %lf) (width %lf)", &x, &y, &u,
                               &v, &width) == 5,
#endif
               "unexpected fixture record");
        auto nm = [](double mm) { return int32_t(std::llround(mm * 1e6)); };
        board.push_back({nm(x), nm(y), nm(u), nm(v), uint32_t(nm(width / 2))});
    }
    expect(board.size() == expected, path);
    auto queries = board;
    for (auto& s : queries) {
        s.ay += 50001;
        s.by += 50001;
    }
    batch(board, queries, 100000);
}

void clearance() {
    constexpr int y = 1900000000;
    std::vector<CopperNm> track{{-100, y, 100, y, 11}};
    std::vector<CopperNm> tests{{0, y + 118, 0, y + 118, 7},
                                {0, y + 117, 0, y + 117, 7},
                                {0, y + 119, 0, y + 119, 7},
                                {-10, y - 500, 10, y + 500, 1}};
    const auto r = batch(track, tests, 100);
    expect(r.violations == std::vector<CopperPair>({{1, 0}, {3, 0}}), "strict clearance at large coordinates");
    expect(!violates_clearance({0, 0, 3, 4, 0}, {7, 1, 7, 1, 0}, 5), "endpoint equality");
    expect(violates_clearance({INT32_MIN, INT32_MIN, INT32_MAX, INT32_MAX, 0}, {0, 1, 0, 1, 0}, 1), "diagonal");
    expect(!violates_clearance({0, 0, 0, 0, 0}, {0, 0, 0, 0, 0}, 0), "zero threshold");
    rejects([&] { amd_clearance(track, tests, UINT32_MAX); });
    expect(amd_clearance({}, tests, 100).violations.empty(), "empty batch");

    std::vector<CopperNm> dense, queries;
    for (int i = 0; i < 2560; ++i) {
        int x = -1480000000 + i % 64 * 30000, z = i / 64 * 21000 - 600000;
        dense.push_back({x, z, x + (i % 5) * 9000, z - (i % 3) * 10200, unsigned(i % 5000) + 50});
        queries.push_back({x + 3001, z - 501, x - 16557, z + 21987, 1800});
    }
    auto hits = batch(dense, queries, 4000);
    expect(hits.candidates.size() < dense.size() * queries.size() / 8, "ineffective culling");
    copper_fixture("bench/corpus/large/rdimm-ddr4-tester/data-center-rdimm-ddr4-tester.kicad_pcb", 3592);
    copper_fixture("bench/corpus/krt/fb_t2q_human.kicad_pcb", 763);
}

void solve(unsigned width, unsigned height, bool spd) {
    AmdCsr a{{0}, {}, {}};
    const auto n = width * height;
    std::vector<double> rhs(n), exact(n);
    for (unsigned i = 0; i < n; ++i)
        exact[i] = height == 1 ? double(i + 1) / (n + 1) : double((i * 31 + 3) % 47) / 47;
    for (unsigned i = 0; i < n; ++i) {
        auto entry = [&](unsigned j, double g) {
            a.columns.push_back(j);
            a.values.push_back(g);
            rhs[i] += g * exact[j];
        };
        if (i >= width) entry(i - width, -1);
        if (i % width) entry(i - 1, -1);
        entry(i, height == 1 ? 2 : 5);
        if (i % width + 1 < width) entry(i + 1, spd ? -1 : -0.5);
        if (i + width < n) entry(i + width, -1);
        a.offsets.push_back(static_cast<std::uint32_t>(a.values.size()));
    }
    if (height == 1) {
        std::fill(rhs.begin(), rhs.end(), 0);
        rhs.back() = 1;
    }
    auto cpu = amd_solve(a, rhs, spd, 1e-13, 4096, false);
    auto r = amd_solve(a, rhs, spd, 1e-13);
    check_device(r.backend, r.reason, spd ? "hip_pcg" : "hip_bicgstab");
    std::cout << "D " << r.backend << " " << r.device_name << " " << r.precision << " n=" << n
              << " iterations=" << r.iterations << " residual=" << r.relative_residual
              << " tolerance=" << r.tolerance << "\n";
    expect(r.precision == "binary64" && r.iterations > 0 && r.tolerance <= 1e-12 && cpu.converged &&
               r.converged && r.relative_residual <= r.tolerance,
           "solver residual");
    for (unsigned i = 0; i < n; ++i)
        expect(std::abs(r.x[i] - cpu.x[i]) < 1e-12 && std::abs(r.x[i] - exact[i]) < 1e-12, "solution mismatch");
    record(r.iterations);
    record(r.relative_residual);
    record(r.x);
    expect(!amd_solve(a, rhs, spd, 1e-12, 1, false).converged, "iteration cap");
    std::fill(rhs.begin(), rhs.end(), 0);
    expect(amd_solve(a, rhs, spd, 1e-12, 1, false).converged, "zero rhs");
}
void solvers() {
    solve(63, 1, true);
    solve(29, 23, true);
    solve(19, 13, false);
    const std::vector<double> rhs{1, 2};
    rejects([&] { amd_solve({}, rhs); });
    rejects([&] { amd_solve({{0, 3, 2}, {0, 1}, {1, 2}}, rhs); });
    rejects([&] { amd_solve({{0, 1, 2}, {0, 2}, {1, 2}}, rhs); });
    rejects([&] { amd_solve({{0, 1, 2}, {0, 1}, {0, 2}}, rhs); });
}
} // namespace

int main(int argc, char** argv) try {
    if (argc > 1 && std::string(argv[1]) == "--expect-refusal")
        expect_refusal = true;
    else if (argc > 1) {
        payload.exceptions(std::ios::badbit | std::ios::failbit);
        payload.open(argv[1], std::ios::binary);
    }
    waves();
    clearance();
    solvers();
    if (payload.is_open()) payload.close();
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << "\n";
    return 1;
}
