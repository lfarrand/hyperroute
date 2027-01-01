// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 77 (Step MC5): Single-CCD deterministic sharded-ownership Epoch-KBFS parallel A*.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>
#include <queue>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "parallel_astar.hpp"
#include "route_checks.hpp"
#include "router_internal.hpp"

using namespace kr;
using kr::detail::heap_key;
using kr::detail::ShardedRadixHeap;
using kr::detail::ShardedSearchState;
using kr::detail::SingleCcdPool;
using krtest::BoardSpec;
using krtest::make_dsn;

namespace {

std::string session_of(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "mc5", "mc5.dsn");
    return os.str();
}

double total_wire_length(const RouteResult& r) {
    double sum = 0.0;
    for (const auto& nr : r.nets) {
        for (const auto& w : nr.wires) {
            for (std::size_t i = 1; i < w.pts.size(); ++i) {
                const double dx = w.pts[i].x - w.pts[i - 1].x;
                const double dy = w.pts[i].y - w.pts[i - 1].y;
                sum += std::sqrt(dx * dx + dy * dy);
            }
        }
    }
    return sum;
}

int total_vias(const RouteResult& r) {
    int n = 0;
    for (const auto& nr : r.nets) n += static_cast<int>(nr.vias.size());
    return n;
}

void check_sound(const Board& b, const RouteResult& r) {
    RouterOptions v;
    v.edge_clearance_um = 250;
    CHECK(verify_routes(b, r, v).empty());
    CHECK(r.nets_dropped_by_verifier == 0);
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
        if (r.nets[ni].connections > 0 && r.nets[ni].complete()) {
            CHECK(krtest::copper_connected(b, r, static_cast<int>(ni)));
        }
    }
}

RouteResult run_with_threshold(const Board& b, const RouterOptions& o, long long par_threshold) {
    grid_router::GridRouter router(b, detail::with_margin(o), o);
    router.set_test_parallel_threshold(par_threshold);
    return router.run();
}

// Single-net 2-layer maze board with keepout baffles on both layers forcing multi-layer detours
// (used to verify exact single-search path cost optimality vs serial A* without multi-net cascades).
Board make_single_net_maze_board() {
    BoardSpec s;
    s.w = 24000;
    s.h = 16000;
    s.layers = 2;
    s.width = 200;
    s.clearance = 200;
    s.comps = {
        {"SMD1", "U1", 2500, 3000},
        {"SMD1", "U2", 21500, 13000},
    };
    s.nets = {
        {"N1", {"U1-1", "U2-1"}},
    };
    s.extra_structure =
        "    (keepout \"K1\" (polygon F.Cu 0  7000 0  8000 0  8000 13000  7000 13000  7000 0))\n"
        "    (keepout \"K2\" (polygon F.Cu 0  14000 3000  15000 3000  15000 16000  14000 16000  14000 3000))\n"
        "    (keepout \"K3\" (polygon B.Cu 0  10500 0  11500 0  11500 11000  10500 11000  10500 0))\n";
    return read_dsn(make_dsn(s));
}

// Two-layer maze board with keepout walls forcing detours and via transitions.
Board make_maze_board() {
    BoardSpec s;
    s.w = 24000;
    s.h = 16000;
    s.layers = 2;
    s.width = 200;
    s.clearance = 200;
    s.comps = {
        {"SMD1", "U1", 2500, 3000},   {"SMD1", "U2", 21500, 13000},
        {"SMD1", "U3", 2500, 13000},  {"SMD1", "U4", 21500, 3000},
        {"SMD1", "U5", 6000, 8000},   {"SMD1", "U6", 18000, 8000},
    };
    s.nets = {
        {"N1", {"U1-1", "U2-1"}},
        {"N2", {"U3-1", "U4-1"}},
        {"N3", {"U5-1", "U6-1"}},
    };
    // Keepout baffles on F.Cu forcing either a long detour or a via to B.Cu.
    s.extra_structure =
        "    (keepout \"K1\" (polygon F.Cu 0  9000 1500  10000 1500  10000 13500  9000 13500  9000 1500))\n"
        "    (keepout \"K2\" (polygon F.Cu 0  14000 2500  15000 2500  15000 14500  14000 14500  14000 2500))\n"
        "    (keepout \"K3\" (polygon B.Cu 0  11500 5000  12500 5000  12500 11000  11500 11000  11500 5000))\n";
    return read_dsn(make_dsn(s));
}

// Single-layer congested crossing board with a walled-off unreachable pad and a reachable maze.
Board make_congested_and_unreachable_board() {
    BoardSpec s;
    s.w = 20000;
    s.h = 14000;
    s.layers = 2;
    s.width = 200;
    s.clearance = 200;
    s.comps = {
        {"SMD1", "A1", 2500, 3000},   {"SMD1", "A2", 17500, 11000},
        {"SMD1", "B1", 2500, 11000},  {"SMD1", "B2", 17500, 3000},
        {"SMD1", "C1", 2500, 7000},   {"SMD1", "C2", 17500, 7000},
        {"SMD1", "D1", 10000, 11500}, {"SMD1", "D2", 10000, 2500},
    };
    s.nets = {
        {"A", {"A1-1", "A2-1"}},
        {"B", {"B1-1", "B2-1"}},
        {"C", {"C1-1", "C2-1"}},
        {"D_BOXED", {"D1-1", "D2-1"}},
    };
    // Close a keepout ring around D1 on both F.Cu and B.Cu so D_BOXED is provably unreachable.
    s.extra_structure =
        "    (keepout \"R_F1\" (polygon F.Cu 0  8500 10000  11500 10000  11500 10600  8500 10600  8500 10000))\n"
        "    (keepout \"R_F2\" (polygon F.Cu 0  8500 12400  11500 12400  11500 13000  8500 13000  8500 12400))\n"
        "    (keepout \"R_F3\" (polygon F.Cu 0  8500 10000  9100 10000  9100 13000  8500 13000  8500 10000))\n"
        "    (keepout \"R_F4\" (polygon F.Cu 0  10900 10000  11500 10000  11500 13000  10900 13000  10900 10000))\n"
        "    (keepout \"R_B1\" (polygon B.Cu 0  8500 10000  11500 10000  11500 10600  8500 10600  8500 10000))\n"
        "    (keepout \"R_B2\" (polygon B.Cu 0  8500 12400  11500 12400  11500 13000  8500 13000  8500 12400))\n"
        "    (keepout \"R_B3\" (polygon B.Cu 0  8500 10000  9100 10000  9100 13000  8500 13000  8500 10000))\n"
        "    (keepout \"R_B4\" (polygon B.Cu 0  10900 10000  11500 10000  11500 13000  10900 13000  10900 10000))\n";
    return read_dsn(make_dsn(s));
}

}  // namespace

TEST_CASE("parallel_astar: ShardedRadixHeap matches std::priority_queue with O(1) peek_min", "[parallel_astar]") {
    ShardedRadixHeap h;
    REQUIRE(h.empty());
    REQUIRE(h.size() == 0);
    REQUIRE(h.peek_min() == UINT64_MAX);

    std::priority_queue<uint64_t, std::vector<uint64_t>, std::greater<uint64_t>> ref;
    std::mt19937 rng(20261215u);

    // Mix monotone keys, duplicates, and below-last out-of-order keys (exercising low_ quad-heap).
    for (int step = 0; step < 20000; ++step) {
        const bool do_push = ref.empty() || (rng() % 100) < 58;
        if (do_push) {
            const float f = static_cast<float>(rng() % 500) * 0.25f;
            const int node = static_cast<int>(rng() % 4096);
            const uint64_t k = heap_key(f, node);
            h.push(k);
            ref.push(k);
        } else {
            REQUIRE(h.peek_min() == ref.top());
            REQUIRE(h.pop() == ref.top());
            ref.pop();
        }
        REQUIRE(h.size() == ref.size());
        REQUIRE(h.empty() == ref.empty());
        if (!ref.empty()) REQUIRE(h.peek_min() == ref.top());
        else REQUIRE(h.peek_min() == UINT64_MAX);
    }
    while (!ref.empty()) {
        REQUIRE(h.peek_min() == ref.top());
        REQUIRE(h.pop() == ref.top());
        ref.pop();
    }
    REQUIRE(h.empty());
    REQUIRE(h.peek_min() == UINT64_MAX);

    // Clear and reuse.
    h.push(heap_key(12.5f, 7));
    h.push(heap_key(12.5f, 7));
    h.push(heap_key(3.0f, 1));
    h.clear();
    REQUIRE(h.empty());
    REQUIRE(h.peek_min() == UINT64_MAX);
    h.push(heap_key(5.0f, 2));
    REQUIRE(h.peek_min() == heap_key(5.0f, 2));
    REQUIRE(h.pop() == heap_key(5.0f, 2));
    REQUIRE(h.empty());
}

TEST_CASE("parallel_astar: SingleCcdPool dispatches shards cleanly across thread counts and cycles", "[parallel_astar]") {
    const auto cpus = kr::detail::detect_local_ccd_cpus(8);
    CHECK(cpus.size() <= 8);

    SingleCcdPool pool(8);
    REQUIRE(pool.max_threads() == 8);

    struct Payload {
        std::array<std::atomic<int>, ShardedSearchState::kShards> hits{};
    } payload;

    auto fn = [](void* raw, int tid, int nt) {
        auto& p = *static_cast<Payload*>(raw);
        for (int s = tid; s < ShardedSearchState::kShards; s += nt) {
            p.hits[static_cast<std::size_t>(s)].fetch_add(1, std::memory_order_relaxed);
        }
    };

    for (int nt : {1, 2, 4, 8, 4, 1, 8}) {
        for (auto& a : payload.hits) a.store(0, std::memory_order_relaxed);
        {
            SingleCcdPool::ActiveGuard guard(&pool, nt);
            for (int r = 0; r < 5; ++r) pool.dispatch(fn, &payload);
        }
        for (int s = 0; s < ShardedSearchState::kShards; ++s) {
            REQUIRE(payload.hits[static_cast<std::size_t>(s)].load() == 5);
        }
    }
}

TEST_CASE("parallel_astar: par_spin_wait backoff and 8-thread SingleCcdPool rapid epochs", "[parallel_astar]") {
    // Immediate completion (0 spins, 0 yields).
    int polls = 0;
    kr::detail::par_spin_wait([&]() noexcept {
        ++polls;
        return true;
    });
    REQUIRE(polls == 1);

    // spin_limit = 0 hits std::this_thread::yield() deterministically on every poll.
    polls = 0;
    kr::detail::par_spin_wait(
        [&]() noexcept {
            ++polls;
            return polls >= 3;
        },
        /*spin_limit=*/0);
    REQUIRE(polls == 3);

    // Bounded spin-then-yield: spins for 2 pauses, then yields until done.
    polls = 0;
    kr::detail::par_spin_wait(
        [&]() noexcept {
            ++polls;
            return polls >= 6;
        },
        /*spin_limit=*/2);
    REQUIRE(polls == 6);

    // Default spin_limit path.
    polls = 0;
    kr::detail::par_spin_wait([&]() noexcept {
        ++polls;
        return polls >= 3;
    });
    REQUIRE(polls == 3);

    // Rapid 8-thread SingleCcdPool epoch barrier stress (exercises spin-yield under oversubscription).
    SingleCcdPool pool(SingleCcdPool::kMaxThreads);
    constexpr int kCycles = 4;
    constexpr int kEpochsPerCycle = 200;
    struct EpochPayload {
        std::array<std::atomic<int>, SingleCcdPool::kMaxThreads> tid_hits{};
    } ep;
    auto fn = [](void* raw, int tid, int nt) {
        auto& p = *static_cast<EpochPayload*>(raw);
        if (tid >= 0 && tid < nt) p.tid_hits[static_cast<std::size_t>(tid)].fetch_add(1, std::memory_order_relaxed);
    };
    for (int c = 0; c < kCycles; ++c) {
        SingleCcdPool::ActiveGuard guard(&pool, SingleCcdPool::kMaxThreads);
        for (int e = 0; e < kEpochsPerCycle; ++e) pool.dispatch(fn, &ep);
    }
    for (int t = 0; t < SingleCcdPool::kMaxThreads; ++t) {
        REQUIRE(ep.tid_hits[static_cast<std::size_t>(t)].load() == kCycles * kEpochsPerCycle);
    }
}

TEST_CASE("parallel_astar: exact path optimality vs serial A* when bend_cost == 0", "[parallel_astar]") {
    const Board b = make_single_net_maze_board();
    RouterOptions o;
    o.edge_clearance_um = 250;
    o.bend_cost = 0.0;
    o.layer_direction_cost = 0.0;
    o.via_cost = 10.0;
    o.cleanup = false;
    o.threads = 1;

    // Serial reference: threshold higher than any search on this board.
    const RouteResult serial = run_with_threshold(b, o, 10'000'000);
    REQUIRE(serial.connections_routed == serial.connections);
    check_sound(b, serial);
    const double serial_cost = total_wire_length(serial) / serial.grid_um + o.via_cost * total_vias(serial);

    // Parallel A* forced from expansion 0 across 1, 4, 8 threads (both flat and paged).
    for (bool paged : {false, true}) {
        std::string ref_ses;
        long long ref_exp = -1;
        for (int t : {1, 4, 8}) {
            RouterOptions po = o;
            po.parallel_astar = true;
            po.threads = t;
            po.force_paged_scratch = paged;
            const RouteResult r = run_with_threshold(b, po, 0);
            REQUIRE(r.connections_routed == serial.connections);
            check_sound(b, r);
            // Exact A* optimality preserved (total grid path cost matches serial A* to float precision).
            const double par_cost = total_wire_length(r) / r.grid_um + o.via_cost * total_vias(r);
            CHECK(par_cost == Catch::Approx(serial_cost).margin(1e-2));
            const std::string ses = session_of(b, r);
            if (ref_ses.empty()) {
                ref_ses = ses;
                ref_exp = r.expansions;
            } else {
                CHECK(ses == ref_ses);
                CHECK(r.expansions == ref_exp);
            }
        }
    }
}

TEST_CASE("parallel_astar: 1t == 2t == 4t == 8t == auto bit-identical in both flat and paged modes", "[parallel_astar]") {
    const Board b = make_maze_board();

    std::string flat_ses;
    long long flat_exp = -1;

    for (bool paged : {false, true}) {
        std::string mode_ses;
        long long mode_exp = -1;
        for (int t : {1, 2, 4, 8, 0}) {
            RouterOptions o;
            o.edge_clearance_um = 250;
            o.parallel_astar = true;
            o.threads = t;
            o.force_paged_scratch = paged;
            const RouteResult r = run_with_threshold(b, o, 0);
            REQUIRE(r.connections_routed == r.connections);
            check_sound(b, r);
            const std::string ses = session_of(b, r);
            if (mode_ses.empty()) {
                mode_ses = ses;
                mode_exp = r.expansions;
            } else {
                CHECK(ses == mode_ses);
                CHECK(r.expansions == mode_exp);
            }
        }
        if (!paged) {
            flat_ses = mode_ses;
            flat_exp = mode_exp;
        } else {
            CHECK(mode_ses == flat_ses);
            CHECK(mode_exp == flat_exp);
        }
    }
}

TEST_CASE("parallel_astar: B=4 and Stage-2 fine backward heuristic activation inside parallel epochs", "[parallel_astar]") {
    const Board b = make_maze_board();

    for (bool paged : {false, true}) {
        std::string ref_ses;
        long long ref_exp = -1;
        for (int t : {1, 4, 8}) {
            RouterOptions o;
            o.edge_clearance_um = 250;
            o.parallel_astar = true;
            o.threads = t;
            o.force_paged_scratch = paged;
            o.heuristic_trigger = 16;
            o.heuristic_stage2_trigger = 48;
            const RouteResult r = run_with_threshold(b, o, 0);
            REQUIRE(r.connections_routed == r.connections);
            check_sound(b, r);
            const std::string ses = session_of(b, r);
            if (ref_ses.empty()) {
                ref_ses = ses;
                ref_exp = r.expansions;
            } else {
                CHECK(ses == ref_ses);
                CHECK(r.expansions == ref_exp);
            }
        }
    }
}

TEST_CASE("parallel_astar: unreachable pad, mid-search handoff, and wide_batch determinism", "[parallel_astar]") {
    const Board b = make_congested_and_unreachable_board();

    // Unreachable pad + reachable crossing nets with mid-search handoff at 32 expansions.
    std::string ref_ses;
    long long ref_exp = -1;
    for (int t : {1, 4, 8}) {
        RouterOptions o;
        o.edge_clearance_um = 250;
        o.parallel_astar = true;
        o.threads = t;
        o.heuristic_trigger = 16;
        o.heuristic_stage2_trigger = 64;
        const RouteResult r = run_with_threshold(b, o, 32);
        // 3 reachable nets (A, B, C) route cleanly; D_BOXED is provably unreachable.
        CHECK(r.connections_routed == 3);
        CHECK(r.connections == 4);
        check_sound(b, r);
        const std::string ses = session_of(b, r);
        if (ref_ses.empty()) {
            ref_ses = ses;
            ref_exp = r.expansions;
        } else {
            CHECK(ses == ref_ses);
            CHECK(r.expansions == ref_exp);
        }
    }

    // Opt-in gating: when parallel_astar == false (default AND wide_batch without parallel_astar),
    // the parallel A* path MUST NOT run even when the test handoff threshold is 0 — results stay
    // bit-identical to the serial baseline.
    for (bool wb : {false, true}) {
        RouterOptions base;
        base.edge_clearance_um = 250;
        base.wide_batch = wb;
        base.parallel_astar = false;
        base.threads = 1;
        const RouteResult serial_ref = route_board(b, base);
        check_sound(b, serial_ref);
        const std::string serial_ses = session_of(b, serial_ref);

        for (int t : {1, 4, 8}) {
            RouterOptions gated = base;
            gated.threads = t;
            const RouteResult r = run_with_threshold(b, gated, 0);
            check_sound(b, r);
            CHECK(session_of(b, r) == serial_ses);
            CHECK(r.expansions == serial_ref.expansions);
        }
    }

    // Opt-in enabled: both standalone parallel_astar = true (without wide_batch) AND
    // wide_batch = true + parallel_astar = true run deterministically across 1t == 4t == 8t
    // and pass copper_connected() + verify_routes().
    for (bool wb : {false, true}) {
        std::string mode_ses;
        long long mode_exp = -1;
        for (int t : {1, 4, 8}) {
            RouterOptions o;
            o.edge_clearance_um = 250;
            o.wide_batch = wb;
            o.parallel_astar = true;
            o.threads = t;
            const RouteResult r = run_with_threshold(b, o, 0);
            CHECK(r.connections_routed == 3);
            CHECK(r.connections == 4);
            check_sound(b, r);
            const std::string ses = session_of(b, r);
            if (mode_ses.empty()) {
                mode_ses = ses;
                mode_exp = r.expansions;
            } else {
                CHECK(ses == mode_ses);
                CHECK(r.expansions == mode_exp);
            }
        }
    }
}
