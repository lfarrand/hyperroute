// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 39 (Step C3): partial clean-part retention in penalised second chance and bounded
// strict 0-conflict clear-path recovery when cleanup's second chance is starved of shared budget.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"
#include "router_internal.hpp"

using namespace kr;
using krtest::BoardSpec;
using krtest::make_dsn;

namespace kr::grid_router {

// Exercise real phase boundaries without preparing or routing a board.
struct PhaseProfileTest {
    static RouteResult spatial_passes(const Board& board, int threads, bool retry) {
        RouterOptions o;
        o.wide_batch = true;
        o.threads = threads;
        o.grid_um = 100;
        o.edge_clearance_um = 300;
        detail::ScopedTopologyOverride topology(detail::make_mock_topology(2, 8));
        GridRouter r(board, detail::with_margin(o), o);
        RouteResult result;
        REQUIRE(r.prepare_for_test(result));
        auto& cx = r.ctx_.front();
        std::vector<int> order;
        r.hard_ = true;
        for (std::size_t n = 0; n < board.nets.size(); ++n) {
            const int net = static_cast<int>(n);
            if (retry && board.nets[n].name.front() == 'N') {
                r.states_[n].connections = 1;
                order.push_back(net);
                continue;
            }
            r.route_net(cx, net);
            r.stamp_net(net, 1);
            if (!retry) order.push_back(net);
        }
        REQUIRE(order.size() == detail::kSpatialMinJobs);
        if (retry) {
            r.extra_budget_ = 10000000;
            GridRouter::EndgameTally tally;
            int waves = 0;
            r.set_test_wave_hook([&](const char*, const auto& nets) {
                REQUIRE(nets.size() == order.size());
                ++waves;
            });
            r.second_chance(cx, order, 3, tally);
            REQUIRE(waves == 1);
            REQUIRE(tally.forbid_retries >= static_cast<int>(order.size()));
            // The main wave and each reverse-clearance retry use the pool.
            CHECK(r.pool_->spatial_runs() == (threads == 1 ? 0u : 1 + tally.forbid_retries / order.size()));
        } else {
            r.cleanup(result, order);
            const auto cleanup_runs = r.pool_->spatial_runs();
            CHECK(cleanup_runs == (threads == 1 ? 0u : 1u));
            bool capped = false;
            r.reroute_layer_changes(result, order, r.total_expansions() + 10000000, capped);
            CHECK_FALSE(capped);
            CHECK((r.pool_->spatial_runs() > cleanup_runs) == (threads > 1));
        }
        r.export_result(result);
        return result;
    }

    static void interrupt_seeding() {
        BoardSpec s;
        s.comps = {{"TP1", "A", 2500, 5000}, {"TP1", "B", 17500, 5000}};
        s.nets = {{"N", {"A-1", "B-1"}}};
        const Board board = read_dsn(make_dsn(s));
        RouterOptions o;
        o.grid_um = 50;
        o.threads = 1;
        GridRouter r(board, detail::with_margin(o), o);
        RouteResult result;
        REQUIRE(r.prepare_for_test(result));
        auto& cx = r.ctx_.front();
        r.states_[0].unreachable = {0, 1};
        r.opt_.cancel_poll_ms = 0;
        bool stopped_in_seed = false;
        r.opt_.cancel = [&] {
            stopped_in_seed = !cx.marked_terms.empty();
            return stopped_in_seed;
        };
        int reachable = -1;
        long long used = -1;
        CHECK_FALSE(r.probe_solo_unroutable(cx, 0, reachable, GridRouter::kSoloProbePerNetBudget, &used));
        REQUIRE(stopped_in_seed);
        CHECK(cx.marked_terms.empty());
        CHECK(used == 0);
        CHECK(reachable == -1);
        CHECK(r.states_[0].unreachable == std::vector<uint8_t>{0, 0});
    }

    static void heuristic_cache() {
        BoardSpec s;
        s.w = 8000;
        s.h = 6000;
        s.comps = {{"SMD1", "A", 1500, 3000}, {"SMD1", "B", 6500, 3000}};
        s.nets = {{"N", {"A-1", "B-1"}}};
        const Board board = read_dsn(make_dsn(s));
        RouterOptions o;
        o.parallel_astar = true;
        o.grid_um = 100;
        o.threads = 2;
        GridRouter r(board, detail::with_margin(o), o);
        RouteResult result;
        REQUIRE(r.prepare_for_test(result));
        auto& cx = r.ctx_.front();
        r.mark_net_terms(cx, 0);
        const int x = r.nx_ / 2, y = r.ny_ / 2;
        const int goal = static_cast<int>(r.idx(0, x, y));
        const int via = static_cast<int>(r.idx(1, x, y));
        const int other = goal + 1;
        GridRouter::set_flag(cx, cx.marked_goals, goal, GridRouter::kFlagGoal);
        auto activate = [&](int source, bool fine) {
            ++cx.search_gen;
            return r.activate_coarse_heuristic(cx, 0, {source}, x - 2, y - 2, x + 2, y + 2, fine);
        };
        r.hard_ = false;
        r.pres_ = 1.0f;
        REQUIRE(activate(via, true));
        REQUIRE(cx.fheur.exhausted());
        const auto first = cx.heur_expansions;
        REQUIRE(first > 0);
        r.add_history(goal, 1.0f);
        r.grid_stamp_.flush();
        REQUIRE(activate(via, true));
        CHECK(r.monotonic_heur_hits() == 1);
        CHECK(cx.heur_expansions == first);
        r.add_history(goal, -1.0f);
        r.grid_stamp_.flush();
        REQUIRE(activate(via, true));
        CHECK(cx.heur_expansions > first);
        CHECK(r.monotonic_heur_hits() == 1);

        // A barred cell is reachable only when the fine field marks it as a source.
        r.mark_net_terms(cx, 0);
        r.begin_forbid(cx);
        cx.forbid.mut_idx(other) = cx.forbid_gen;
        cx.forbid_any = true;
        REQUIRE(activate(via, true));
        REQUIRE(cx.fheur.exhausted());
        CHECK_FALSE(std::isfinite(cx.fheur.lookup(0, x + 1, y)));
        const auto before_change = cx.heur_expansions;
        REQUIRE(activate(other, true));
        CHECK(cx.heur_expansions > before_change);
        CHECK(std::isfinite(cx.fheur.lookup(0, x + 1, y)));
        cx.forbid_on = false;

        // A neighboring margin cell adds a soft via penalty. The hard exact
        // check sees no copper there and permits the same via at normal cost.
        r.add_count_m(other, other, x + 1, y, 1);
        r.grid_stamp_.flush();
        r.soft_margin_on_ = true;
        REQUIRE(activate(via, true));
        const float soft = cx.fheur.settled_distance(1, x, y);
        REQUIRE(r.via_check(cx, 0, x, y) > 0);
        r.soft_margin_on_ = false;
        r.hard_ = true;
        REQUIRE(activate(via, true));
        CHECK(r.via_check(cx, 0, x, y) == 0);
        CHECK(cx.fheur.settled_distance(1, x, y) < soft);

        REQUIRE(activate(via, false));
        REQUIRE(cx.heur_mono_valid);
        REQUIRE(cx.fheur_mono_valid);
        r.mark_net_terms(cx, 0);
        CHECK_FALSE(cx.heur_mono_valid);
        CHECK_FALSE(cx.fheur_mono_valid);
    }

    static void check() {
        Board board;
        RouterOptions options;
        GridRouter router(board, options, options);
        router.phase("setup");
        router.ctx_.resize(2);
        router.static_cell_.resize(128);
        auto& a = router.ctx_[0];
        auto& b = router.ctx_[1];
        a.nodes.init_flat(2, 16, 16);
        b.sites.init(64, 64);
        b.sites.mut(0, 0) = {};
        a.heur.init(2, 16, 16, 2);
        b.fheur.init(2, 16, 16);
        b.repair_ov = std::make_unique<GridRouter::RepairOverlay>();
        b.repair_ov->slot.resize(5);
        a.note_attempt(1, 0);  // Not a retry phase.
        router.phase("endgame");
        a.note_attempt(1, 0);
        a.note_attempt(1, 1);
        b.note_attempt(1, 0);
        b.note_attempt(2, 0);
        b.spec_record = true;
        b.note_attempt(1, 1);  // Discard this result.
        b.spec_attempts.counts.clear();
        b.note_attempt(1, 0);
        a.attempts.merge(b.spec_attempts);
        b.spec_record = false;
        router.phase("second chance");
        b.note_attempt(1, 0);
        router.phase("repair");
        // Phases that came later than the first five. Only the repair steps count attempts.
        for (const char* name : {"conflict repair", "cleanup second chance", "post-via recovery", "route tidy",
                                 "widen kept"}) {
            router.phase(name);
            a.note_attempt(3, 2);
        }
        {
            const detail::ScopedPeakQueryFailure fail;
            router.phase("");
        }
        REQUIRE(router.phases_.size() == 9);
        const auto& m = router.phases_[0].memory;
        CHECK(m.grid_bytes == router.static_cell_.capacity() * sizeof(uint32_t));
        CHECK(m.scratch_bytes == a.nodes.storage_bytes() + b.sites.dir_bytes() + b.sites.slab_bytes());
        CHECK(m.scratch_bytes >= 512 * sizeof(a.nodes.mut(0, 0, 0)));
        CHECK(b.sites.slab_bytes() > 0);
        CHECK(m.heuristic_bytes == a.heur.table_bytes() + b.fheur.table_bytes());
        CHECK(a.heur.table_bytes() > 0);
        CHECK(b.fheur.table_bytes() > 0);
        CHECK(m.overlay_bytes == b.repair_ov->slot.capacity() * sizeof(int32_t));
#if defined(_WIN32) || defined(__linux__) || defined(__APPLE__)
        REQUIRE(m.peak_working_set_bytes.has_value());
        CHECK(*m.peak_working_set_bytes >= m.grid_bytes);
        // Do not compare the two peaks. `VmHWM` can decrease a little, because the kernel counts are approximate.
        REQUIRE(router.phases_[7].memory.peak_working_set_bytes.has_value());
        CHECK(*router.phases_[7].memory.peak_working_set_bytes >= m.grid_bytes);
#endif
        // A failed query has no value. The capacities do not depend on it.
        CHECK_FALSE(router.phases_.back().memory.peak_working_set_bytes.has_value());
        CHECK(router.phases_.back().memory.grid_bytes == m.grid_bytes);
        // "Not counted" and "counted, but none" are different.
        for (std::size_t i : {0u, 7u, 8u}) CHECK_FALSE(router.phases_[i].connection_attempts.has_value());
        for (std::size_t i : {1u, 2u, 3u, 4u, 5u, 6u}) REQUIRE(router.phases_[i].connection_attempts.has_value());
        for (std::size_t i : {4u, 5u, 6u}) {
            REQUIRE(router.phases_[i].connection_attempts->size() == 1);
            CHECK(router.phases_[i].connection_attempts->at(1) == 1);
        }
        const auto& hist = *router.phases_[1].connection_attempts;
        REQUIRE(hist.size() == 2);
        CHECK(hist.at(1) == 2);
        CHECK(hist.at(3) == 1);
        REQUIRE(router.phases_[2].connection_attempts->size() == 1);
        CHECK(router.phases_[2].connection_attempts->at(1) == 1);
        CHECK(router.phases_[3].connection_attempts->empty());
    }

    // The time of the added work, with 32 workers: one memory query, one phase close, one attempt.
    // A close costs more after other work, because the caches hold different data. The first close of
    // the process costs most. Thus the program measures these two cases also.
    static void cost() {
        Board board;
        RouterOptions options;
        GridRouter router(board, options, options);
        router.ctx_.resize(32);
        for (auto& cx : router.ctx_) {
            cx.nodes.init(2, 256, 256);
            cx.repair_ov = std::make_unique<GridRouter::RepairOverlay>();
        }
        const auto close_after = [&](std::size_t bytes) {
            // A phase writes new memory. The volatile writes keep this work in the program.
            const auto work = std::make_unique_for_overwrite<char[]>(bytes);
            volatile char* data = work.get();
            for (std::size_t i = 0; i < bytes; i += 64) data[i] = static_cast<char>(i >> 6);
            const auto t0 = std::chrono::steady_clock::now();
            router.close_phase_profile();
            return std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count();
        };
        const double first_close = close_after(1);
        std::vector<double> after_work;
        for (int i = 0; i < 15; ++i) after_work.push_back(close_after(std::size_t{32} << 20));
        std::nth_element(after_work.begin(), after_work.begin() + 7, after_work.end());
        auto median_ns = [](int runs, int per_run, auto&& work) {
            std::vector<double> ns;
            for (int i = 0; i < runs; ++i) {
                const auto t0 = std::chrono::steady_clock::now();
                for (int k = 0; k < per_run; ++k) work(k);
                ns.push_back(std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() /
                             per_run);
            }
            std::nth_element(ns.begin(), ns.begin() + runs / 2, ns.end());
            return ns[static_cast<std::size_t>(runs / 2)];
        };
        std::uint64_t sum = 0;
        const double query = median_ns(2001, 1, [&](int) {
            sum += detail::process_peak_working_set_bytes().value_or(0);
        });
        const double close = median_ns(2001, 1, [&](int) { router.close_phase_profile(); });
        auto& cx = router.ctx_.front();
        cx.count_attempts = true;
        const double attempt = median_ns(101, 10000, [&](int k) { cx.note_attempt(k % 5000, k % 7); });
        CHECK(sum > 0);
        std::printf("{\"query_ns\": %.1f, \"close_ns\": %.1f, \"close_after_work_ns\": %.1f, \"first_close_ns\": %.1f, "
                    "\"attempt_ns\": %.1f}\n",
                    query, close, after_work[7], first_close, attempt);
    }
};

}  // namespace kr::grid_router

TEST_CASE("ccd_domains: cleanup, layer changes and second chance retries reach spatial dispatch", "[ccd_domains][router]") {
    for (bool retry : {false, true}) {
        BoardSpec s;
        s.w = 21000;
        s.h = 56000;
        s.layers = retry ? 1 : 2;
        s.width = 200;
        s.with_via = !retry;
        std::ostringstream walls;
        if (retry) {
            // The diagonal beside the wide track clears its vertices but fails
            // reverse clearance, as in the diagonal reverse-conflict fixture.
            s.extra_library =
                " (image P (pin Small 1 0 0)) (padstack Small (shape (circle F.Cu 250)) (attach off))"
                " (image W (pin Tiny 1 0 0)) (padstack Tiny (shape (circle F.Cu 60)) (attach off))";
            s.classes = " (class hv W0 W1 W2 W3 (rule (width 200) (clearance 438)))";
        } else {
            // Every front-layer route must use two vias.
            walls << " (keepout \"\" (polygon F.Cu 0 9500 -10 11500 -10 11500 56010 9500 56010))";
        }
        for (int i = 0; i < 4; ++i) {
            const auto id = std::to_string(i);
            const double y = i * 14000.0;
            if (retry) {
                auto wall = [&](int x0, int y0, int x1, int y1) {
                    walls << " (keepout \"\" (polygon F.Cu 0 " << x0 << " " << y + y0 << " " << x1 << " " << y + y0
                          << " " << x1 << " " << y + y1 << " " << x0 << " " << y + y1 << "))";
                };
                wall(-10, 6400, 17200, 7600);
                wall(18750, 8850, 21010, 12600);
                s.comps.push_back({"P", "A" + id, 2000, y + 5000});
                s.comps.push_back({"P", "B" + id, 2000, y + 9000});
                s.comps.push_back({"W", "C" + id, 18000, y + 5800});
                s.comps.push_back({"W", "D" + id, 18000, y + 7000});
                s.comps.push_back({"W", "E" + id, 18000, y + 8200});
                s.nets.push_back({"W" + id, {"C" + id + "-1", "D" + id + "-1", "E" + id + "-1"}});
            } else {
                s.comps.push_back({"SMD1", "A" + id, 2000, y + 7000});
                s.comps.push_back({"SMD1", "B" + id, 19000, y + 7000});
            }
            s.nets.push_back({"N" + id, {"A" + id + "-1", "B" + id + "-1"}});
        }
        s.extra_structure = walls.str();
        const Board b = read_dsn(make_dsn(s));
        const auto one = kr::grid_router::PhaseProfileTest::spatial_passes(b, 1, retry);
        const auto many = kr::grid_router::PhaseProfileTest::spatial_passes(b, 4, retry);
        RouterOptions verify;
        verify.edge_clearance_um = 300;
        REQUIRE(verify_routes(b, many, verify).empty());
        for (std::size_t n = 0; n < b.nets.size(); ++n)
            if (many.nets[n].complete()) CHECK(krtest::copper_connected(b, many, static_cast<int>(n)));
        std::ostringstream a, c;
        write_ses(a, b, one, "spatial", "spatial.dsn");
        write_ses(c, b, many, "spatial", "spatial.dsn");
        CHECK(a.str() == c.str());
    }
}

TEST_CASE("prune unroutable: terminal seeding observes cancellation", "[router][prune_unroutable]") {
    kr::grid_router::PhaseProfileTest::interrupt_seeding();
}

TEST_CASE("heuristic: a real history change reuses the fine field only on a cost increase", "[heuristic]") {
    kr::grid_router::PhaseProfileTest::heuristic_cache();
}

TEST_CASE("phase memory and attempts combine worker data and reset at close", "[phase-telemetry]") {
    kr::grid_router::PhaseProfileTest::check();
}

// Not run by default: `kr_tests "[.phase-cost]"`. The overhead script of plan item 148 reads the line.
TEST_CASE("phase telemetry: the time of one query, one close and one attempt", "[.phase-cost]") {
    kr::grid_router::PhaseProfileTest::cost();
}

namespace {

RouterOptions base_opts() {
    RouterOptions o;
    o.edge_clearance_um = 300;
    o.self_check = true;
    o.threads = 1;
    o.profile_budget = true;
    o.explain_unrouted = true;
    return o;
}

std::string session_of(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "c3", "c3.dsn");
    return os.str();
}

const PhaseProfile& find_phase(const RouteResult& r, std::string_view name) {
    const auto it = std::find_if(r.phases.begin(), r.phases.end(), [&](const PhaseProfile& p) { return p.name == name; });
    REQUIRE(it != r.phases.end());
    return *it;
}

int count_no_blocker(const RouteResult& r) {
    int n = 0;
    for (const auto& nr : r.nets)
        for (const auto& e : nr.explain)
            if (e.kind == "blocked by other nets" && e.conflict_cells == 0 && e.reverse_cells == 0 && e.blockers.empty()) ++n;
    return n;
}

void check_sound(const Board& b, const RouteResult& r, bool existing = false) {
    RouterOptions v;
    v.edge_clearance_um = 300;
    CHECK(verify_routes(b, r, v).empty());
    CHECK(r.nets_dropped_by_verifier == 0);
    CHECK(r.work.self_check.failures() == 0);
    for (std::size_t ni = 0; ni < b.nets.size(); ++ni) {
        if (r.nets[ni].connections > 0 && r.nets[ni].complete())
            CHECK(krtest::copper_connected(b, r, static_cast<int>(ni), existing));
    }
}

RouteResult run_with_budgets(const Board& b, const RouterOptions& o, long long shared_limit, long long starved_reserve) {
    grid_router::GridRouter router(b, detail::with_margin(o), o);
    router.set_test_starved_reserve(starved_reserve);
    return router.run(shared_limit);
}

// One-layer board with a multi-pad net M (M1, M2, M3, M4):
//   - M1 and M2 are close and join in negotiation.
//   - M3 sits across a long horizontal keepout wall whose far tip is outside the bounded
//     no-sharing window, so passes 0-1 miss M3 while pass 2's whole-board search finds a
//     clean path to M3.
//   - M4 sits inside a closed copper ring formed by net B's routed tracks on this single
//     layer, so pass 2 can only reach M4 by crossing B.
// Without keep_clean_part(), pass 2's conflict at M4 discards M3 too, leaving M3 as a
// no-blocker pad. With keep_clean_part(), M3 is retained cleanly and 0 no-blocker pads remain.
Board multi_pad_mixed_board() {
    BoardSpec s;
    s.w = 34000;
    s.h = 14000;
    s.layers = 1;
    s.with_via = false;
    s.extra_library =
        "    (image TPs (pin Small 1 0 0))\n"
        "    (padstack Small (shape (circle F.Cu 250)) (attach off))\n";
    // Long keepout wall separating M1/M2 (y=5000) from M3 (y=9000); legal detour goes round x > 31500.
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  -10 6500  31500 6500  31500 7500  -10 7500))\n";
    // Net M: M1 & M2 close at (4000,5000)-(5500,5000), M3 across wall at (4000,9000),
    // M4 inside B's box around (15000,3000).
    s.comps = {
        {"TPs", "M1", 4000, 5000},
        {"TPs", "M2", 5500, 5000},
        {"TPs", "M3", 4000, 9000},
        {"TPs", "M4", 15000, 3000},
        // Net B: 8 pads surrounding M4 tightly on all four sides (more connections than M so B wins endgame).
        {"TPs", "B1", 13500, 1500},
        {"TPs", "B2", 15000, 1500},
        {"TPs", "B3", 16500, 1500},
        {"TPs", "B4", 16500, 3000},
        {"TPs", "B5", 16500, 4500},
        {"TPs", "B6", 15000, 4500},
        {"TPs", "B7", 13500, 4500},
        {"TPs", "B8", 13500, 3000},
    };
    // Pre-wired closed ring for B so M4 is strictly trapped behind B's fixed copper on layer 0.
    s.wiring =
        "    (wire (path F.Cu 250  13500 1500  16500 1500  16500 4500  13500 4500  13500 1500) (net \"B\") (type fix))\n";
    s.nets = {
        {"M", {"M1-1", "M2-1", "M3-1", "M4-1"}},
        {"B", {"B1-1", "B2-1", "B3-1", "B4-1", "B5-1", "B6-1", "B7-1", "B8-1"}},
    };
    return read_dsn(make_dsn(s));
}

// Two-layer board where a starved net S (pad on F.Cu, pad on B.Cu) must switch layers via a via
// and detour around a long keepout wall past a wide-class 3-pad net W. During short negotiation,
// S crosses W (short path through the gap); in endgame W wins (more connections), passes 0-1's
// bounded window misses the far detour, and starved_clear_pass recovers S with a via and exact_hard_.
Board two_layer_starved_board() {
    BoardSpec s;
    s.w = 40000;
    s.h = 14000;
    s.layers = 2;
    s.with_via = true;
    s.extra_library =
        "    (image TPs (pin SmallF 1 0 0))\n"
        "    (image TPb (pin SmallB 1 0 0))\n"
        "    (image TPwf (pin TinyF 1 0 0))\n"
        "    (image TPwb (pin TinyB 1 0 0))\n"
        "    (padstack SmallF (shape (circle F.Cu 250)) (attach off))\n"
        "    (padstack SmallB (shape (circle B.Cu 250)) (attach off))\n"
        "    (padstack TinyF (shape (circle F.Cu 60)) (attach off))\n"
        "    (padstack TinyB (shape (circle B.Cu 60)) (attach off))\n";
    // Keepout wall on both layers stopping one clearance short of W / WB at x = 36000.
    const double wx = 36000;
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  -10 6500  35095 6500  35095 7500  -10 7500))\n"
        "    (keepout \"\" (polygon B.Cu 0  -10 6500  35095 6500  35095 7500  -10 7500))\n";
    s.comps = {
        {"TPs", "S1", 5000, 5000},
        {"TPb", "S2", 5000, 9000},
        {"TPwf", "WF1", wx, 4000},
        {"TPwf", "WF2", wx, 7000},
        {"TPwf", "WF3", wx, 10000},
        {"TPwb", "WB1", wx, 4000},
        {"TPwb", "WB2", wx, 7000},
        {"TPwb", "WB3", wx, 10000},
    };
    s.nets = {
        {"S", {"S1-1", "S2-1"}},
        {"WF", {"WF1-1", "WF2-1", "WF3-1"}},
        {"WB", {"WB1-1", "WB2-1", "WB3-1"}},
    };
    s.classes = "    (class wide WF WB (rule (width 250) (clearance 720)))\n";
    return read_dsn(make_dsn(s));
}

}  // namespace

TEST_CASE("via removal releases the last connection in a narrow channel", "[router][endgame_budget][post_via]") {
    // The front layer has a wall. Net A uses two vias and crosses the wall on the back layer.
    // The back layer has space for only one track at the intersection with net B.
    BoardSpec s;
    s.w = 50000;
    s.h = 40000;
    s.width = 200;
    s.extra_library =
        "    (image TPb (pin SmallB 1 0 0))\n"
        "    (padstack SmallB (shape (circle B.Cu 250)) (attach off))\n";
    s.comps = {{"SMD1", "A1", 5000, 20000}, {"SMD1", "A2", 8000, 20000}, {"SMD1", "A3", 45000, 20000},
               {"TPb", "B1", 25000, 18000}, {"TPb", "B2", 25000, 22000}};
    s.nets = {{"A", {"A1-1", "A2-1", "A3-1"}}, {"B", {"B1-1", "B2-1"}}};
    s.extra_structure =
        "    (keepout \"\" (rect F.Cu 23000 15000 27000 25000))\n"
        "    (keepout \"\" (rect B.Cu 23000 16000 27000 17000))\n"
        "    (keepout \"\" (rect B.Cu 23000 23000 27000 24000))\n"
        "    (keepout \"\" (rect B.Cu 23000 -100 24550 19550))\n"
        "    (keepout \"\" (rect B.Cu 25450 -100 27000 19550))\n"
        "    (keepout \"\" (rect B.Cu 23000 20450 24550 40100))\n"
        "    (keepout \"\" (rect B.Cu 25450 20450 27000 40100))\n";
    const Board b = read_dsn(make_dsn(s));
    RouterOptions o = base_opts();
    o.max_iterations = 1;
    o.grid_um = 100;
    o.via_cost = 3;
    o.explain_unrouted = false;
    // Without a reserve, via removal clears the channel but leaves net B open.
    const auto control = run_with_budgets(b, o, 0, 0);
    check_sound(b, control);
    REQUIRE(control.nets.size() == 2);
    REQUIRE(control.nets[0].complete());
    CHECK(control.nets[0].vias.empty());
    CHECK_FALSE(control.nets[1].complete());

    // The first search must use the same reserve as the search after via removal.
    const auto capped = run_with_budgets(b, o, 0, 1);
    check_sound(b, capped);
    CHECK(find_phase(capped, "cleanup second chance").searches > 0);
    CHECK(session_of(b, capped) == session_of(b, control));

    int before = -1, after = -1;
    o.on_checkpoint = [&](const RouteResult& snapshot, const std::string& stage, int) {
        if (stage == "cleanup second chance") CHECK(snapshot.nets.at(0).vias.size() == 2);
        if (stage == "layer-change reroute") before = snapshot.connections_routed;
        if (stage == "post-via recovery") after = snapshot.connections_routed;
    };
    const auto r = run_with_budgets(b, o, 0, 100'000);
    check_sound(b, r);
    CHECK(before == 2);
    CHECK(after == 3);
    CHECK(r.connections_routed == 3);
    CHECK(r.nets.at(0).vias.empty());
    CHECK(find_phase(r, "post-via recovery").searches > 0);

    o.on_checkpoint = {};
    o.threads = 4;
    o.explain_unrouted = true;
    const auto parallel = run_with_budgets(b, o, 0, 100'000);
    check_sound(b, parallel);
    CHECK(session_of(b, parallel) == session_of(b, r));
    CHECK(parallel.expansions == r.expansions);
}

TEST_CASE("starved cleanup second chance recovers clear-path and reverse-conflict nets", "[router][endgame_budget]") {
    const Board b = read_dsn(make_dsn(krtest::reverse_conflict_board(6000)));
    RouterOptions o = base_opts();
    o.wide_batch = false;
    o.grid_um = 50;
    o.max_iterations = 2;
    o.repair_rounds = 0;

    // With shared budget 0 and no starved reserve, cleanup second chance is completely starved.
    const RouteResult starved = run_with_budgets(b, o, /*shared_limit=*/0, /*starved_reserve=*/0);
    check_sound(b, starved);
    const auto& starved_clsc = find_phase(starved, "cleanup second chance");
    REQUIRE_FALSE(starved_clsc.budget_units.empty());
    CHECK(starved_clsc.searches == 0);
    REQUIRE(starved.connections_routed < starved.connections);

    // With a bounded starved reserve, exact_hard_ + reverse-conflict barring recovers T cleanly.
    const RouteResult recovered = run_with_budgets(b, o, /*shared_limit=*/0, /*starved_reserve=*/5'000'000);
    check_sound(b, recovered);
    CHECK(recovered.connections_routed == recovered.connections);
    CHECK(count_no_blocker(recovered) == 0);
    const auto& rec_clsc = find_phase(recovered, "cleanup second chance");
    CHECK(rec_clsc.budget_limit == 0);
    CHECK(rec_clsc.budget_used_after == 0);
    CHECK(rec_clsc.searches > 0);

    // Wide-batch path: also recovers when starved in cleanup second chance.
    RouterOptions ow = o;
    ow.wide_batch = true;
    const RouteResult wide_rec = run_with_budgets(b, ow, /*shared_limit=*/0, /*starved_reserve=*/5'000'000);
    check_sound(b, wide_rec);
    CHECK(wide_rec.connections_routed == wide_rec.connections);
    CHECK(count_no_blocker(wide_rec) == 0);
}

TEST_CASE("starved clear-path reserve honours its expansion cap", "[router][endgame_budget]") {
    const Board b = read_dsn(make_dsn(krtest::reverse_conflict_board(6000)));
    RouterOptions o = base_opts();
    o.grid_um = 50;
    o.max_iterations = 2;
    o.repair_rounds = 0;

    const RouteResult capped = run_with_budgets(b, o, /*shared_limit=*/0, /*starved_reserve=*/25);
    check_sound(b, capped);
    const auto& clsc = find_phase(capped, "cleanup second chance");
    CHECK(clsc.searches > 0);
    // Single-search A* cap stops the search cleanly before exploring the full board.
    CHECK(clsc.expansions < 5000);
    CHECK(capped.connections_routed < capped.connections);
}

TEST_CASE("penalised second chance keeps clean component of multi-pad net", "[router][endgame_budget]") {
    const Board b = multi_pad_mixed_board();
    RouterOptions o = base_opts();
    o.max_iterations = 4;
    o.incremental = true;

    const RouteResult r = route_board(b, o);
    check_sound(b, r, /*existing=*/true);
    // M has 3 connections total: M1-M2 (routed), M3 (clean detour kept by keep_clean_part),
    // M4 (trapped inside B's fixed copper ring). So M must route 2/3 and leave 0 no-blocker pads.
    REQUIRE(r.nets.size() == 2);
    CHECK(r.nets[0].connections_routed == 2);
    CHECK(r.nets[0].connections == 3);
    CHECK(count_no_blocker(r) == 0);

    // Same invariant under --wide-batch.
    RouterOptions ow = o;
    ow.wide_batch = true;
    const RouteResult rw = route_board(b, ow);
    check_sound(b, rw, /*existing=*/true);
    CHECK(rw.nets[0].connections_routed == 2);
    CHECK(count_no_blocker(rw) == 0);
}

TEST_CASE("starved clear-path pass does nothing when shared budget is not exhausted", "[router][endgame_budget]") {
    const Board b = two_layer_starved_board();
    RouterOptions o = base_opts();
    o.grid_um = 100;
    o.max_iterations = 2;
    o.repair_rounds = 0;

    const RouteResult r0 = run_with_budgets(b, o, /*shared_limit=*/10'000'000, /*starved_reserve=*/0);
    const RouteResult r1 = run_with_budgets(b, o, /*shared_limit=*/10'000'000, /*starved_reserve=*/5'000'000);
    check_sound(b, r0);
    CHECK(session_of(b, r0) == session_of(b, r1));
    CHECK(r0.expansions == r1.expansions);
    CHECK(r0.searches == r1.searches);
}

TEST_CASE("starved clear-path recovery with vias and multi-thread determinism", "[router][endgame_budget]") {
    const Board b = two_layer_starved_board();
    RouterOptions o1 = base_opts();
    o1.grid_um = 50;
    o1.max_iterations = 2;
    o1.repair_rounds = 0;
    o1.threads = 1;

    const RouteResult starved = run_with_budgets(b, o1, /*shared_limit=*/0, /*starved_reserve=*/0);
    check_sound(b, starved);
    REQUIRE(starved.connections_routed < starved.connections);

    const RouteResult t1 = run_with_budgets(b, o1, /*shared_limit=*/0, /*starved_reserve=*/5'000'000);
    check_sound(b, t1);
    CHECK(t1.connections_routed == t1.connections);
    CHECK(count_no_blocker(t1) == 0);

    RouterOptions o4 = o1;
    o4.threads = 4;
    o4.speculate = 3;
    o4.speculate_after = 0;
    const RouteResult t4 = run_with_budgets(b, o4, /*shared_limit=*/0, /*starved_reserve=*/5'000'000);
    check_sound(b, t4);
    CHECK(session_of(b, t1) == session_of(b, t4));
    CHECK(t1.expansions == t4.expansions);
    CHECK(t1.searches == t4.searches);
}

// Multi-pad starved net: T has two open connections after endgame (T1-T2 and T2-T3) while
// cleanup's second chance has zero shared budget. starved_clear_pass completes all connections
// cleanly and leaves zero no-blocker pads.
TEST_CASE("starved clear-path pass completes multi-pad starved net cleanly", "[router][endgame_budget]") {
    BoardSpec s = krtest::reverse_conflict_board(6000);
    // Add a third pad T3 to net T beyond T2 so T has 2 open connections when starved.
    s.comps.push_back({"TPs", "T3", 8000, 9000});
    s.nets[0].pins.push_back("T3-1");
    const Board b = read_dsn(make_dsn(s));
    RouterOptions o = base_opts();
    o.grid_um = 50;
    o.max_iterations = 2;
    o.repair_rounds = 0;

    const RouteResult starved = run_with_budgets(b, o, /*shared_limit=*/0, /*starved_reserve=*/0);
    check_sound(b, starved);
    REQUIRE(starved.connections_routed < starved.connections);

    const RouteResult rec = run_with_budgets(b, o, /*shared_limit=*/0, /*starved_reserve=*/5'000'000);
    check_sound(b, rec);
    CHECK(rec.connections_routed == rec.connections);
    CHECK(count_no_blocker(rec) == 0);
}

TEST_CASE("wide_batch second_chance chunks penalised waves, skips non-interfering retries, and stays deterministic",
          "[router][endgame_budget][wide_batch]") {
    // 20 nets (> kPenalisedWave = 16) on a 1-layer board with a long keepout barrier:
    // - 18 nets cross the barrier (blocked in negotiation & hard window, recoverable via penalised
    //   detour around the far end so chunk 0 and chunk 1 both run in pass 2/3, with sibling box
    //   interference retries inside a wave).
    // - 2 nets have one pad walled off inside a closed keepout box so they stay blocked without
    //   interfering with accepted siblings (no redundant 4x retry explosion).
    BoardSpec s;
    s.w = 42000;
    s.h = 18000;
    s.layers = 1;
    s.with_via = false;
    s.width = 200;
    s.clearance = 150;
    s.extra_library =
        "    (image TPs (pin Small 1 0 0))\n"
        "    (padstack Small (shape (circle F.Cu 200)) (attach off))\n";
    s.extra_structure =
        // Long horizontal barrier across y = 9000..9600 stopping at x = 35000 (far detour round right).
        "    (keepout \"\" (polygon F.Cu 0  -10 9000  35000 9000  35000 9600  -10 9600))\n"
        // Closed keepout box around (3000, 15500) trapping two unroutable pads.
        "    (keepout \"\" (polygon F.Cu 0  2000 14500  5000 14500  5000 14800  2000 14800))\n"
        "    (keepout \"\" (polygon F.Cu 0  2000 16200  5000 16200  5000 16500  2000 16500))\n"
        "    (keepout \"\" (polygon F.Cu 0  2000 14500  2300 14500  2300 16500  2000 16500))\n"
        "    (keepout \"\" (polygon F.Cu 0  4700 14500  5000 14500  5000 16500  4700 16500))\n";
    for (int i = 0; i < 18; ++i) {
        const double x = 4000.0 + i * 1300.0;
        const std::string a = "A" + std::to_string(i);
        const std::string b = "B" + std::to_string(i);
        s.comps.push_back({"TPs", a, x, 6500});
        s.comps.push_back({"TPs", b, x, 11500});
        s.nets.push_back({"N" + std::to_string(i), {a + "-1", b + "-1"}});
    }
    for (int i = 0; i < 2; ++i) {
        const std::string a = "T" + std::to_string(i);
        const std::string b = "U" + std::to_string(i);
        s.comps.push_back({"TPs", a, 3000.0 + i * 900.0, 15500});
        s.comps.push_back({"TPs", b, 3000.0 + i * 900.0, 4000});
        s.nets.push_back({"X" + std::to_string(i), {a + "-1", b + "-1"}});
    }
    const Board b = read_dsn(make_dsn(s));

    RouterOptions o = base_opts();
    o.wide_batch = true;
    o.max_iterations = 2;
    o.repair_rounds = 1;
    o.explain_unrouted = false;

    o.threads = 1;
    const RouteResult r1 = run_with_budgets(b, o, /*shared_limit=*/5'000'000, /*starved_reserve=*/500'000);
    check_sound(b, r1);
    const auto& sc = find_phase(r1, "second chance");
    CHECK(sc.batches >= 2);
    REQUIRE(sc.connection_attempts.has_value());
    CHECK_FALSE(sc.connection_attempts->empty());
    CHECK(r1.connections_routed >= 8);

    o.threads = 4;
    const RouteResult r4 = run_with_budgets(b, o, /*shared_limit=*/5'000'000, /*starved_reserve=*/500'000);
    check_sound(b, r4);
    CHECK(session_of(b, r1) == session_of(b, r4));
    CHECK(r1.expansions == r4.expansions);
    CHECK(r1.searches == r4.searches);
    CHECK(sc.connection_attempts == find_phase(r4, "second chance").connection_attempts);

    // Mid-budget starvation: cutting budget tightly exercises denied collection + starved_clear_pass
    // across chunks while staying byte-identical across 1t and 4t.
    o.threads = 1;
    const RouteResult s1 = run_with_budgets(b, o, /*shared_limit=*/50'000, /*starved_reserve=*/200'000);
    check_sound(b, s1);
    o.threads = 4;
    const RouteResult s4 = run_with_budgets(b, o, /*shared_limit=*/50'000, /*starved_reserve=*/200'000);
    check_sound(b, s4);
    CHECK(session_of(b, s1) == session_of(b, s4));
    CHECK(s1.expansions == s4.expansions);

    // Full negotiation with --wide-batch (20 iterations, stall=6) exercises best-pass restoration
    // when Jacobi negotiation oscillates during its stall tail while keeping self_check == 0.
    RouterOptions on = o;
    on.max_iterations = 20;
    on.stall_iterations = 6;
    on.threads = 1;
    const RouteResult n1 = route_board(b, on);
    check_sound(b, n1);
    on.threads = 4;
    const RouteResult n4 = route_board(b, on);
    check_sound(b, n4);
    CHECK(session_of(b, n1) == session_of(b, n4));
    CHECK(n1.expansions == n4.expansions);
}
