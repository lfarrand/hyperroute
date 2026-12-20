// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 149: unit and router tests for DirtyRegionQueue, unchanged-region
// repeat accounting, bounded attempt caps, and thread-count independence.
#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "kr/cli.hpp"
#include "kr/dirty_region_queue.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"

using namespace kr;
using krtest::BoardSpec;
using krtest::make_dsn;

namespace {

std::string render_ses(const Board& board, const RouteResult& res) {
    std::ostringstream os;
    write_ses(os, board, res, "dirty", "dirty.dsn");
    return os.str();
}

DirtyQueueStats sum_dirty_stats(const RouteResult& res) {
    DirtyQueueStats total;
    for (const auto& phase : res.phases) total += phase.dirty_queue;
    return total;
}

void check_legal_and_connected(const Board& board, const RouteResult& res, const RouterOptions& opt) {
    CHECK(verify_routes(board, res, opt).empty());
    CHECK(res.nets_dropped_by_verifier == 0);
    for (std::size_t ni = 0; ni < board.nets.size(); ++ni) {
        if (res.nets[ni].connections > 0 && res.nets[ni].complete()) {
            CHECK(krtest::copper_connected(board, res, static_cast<int>(ni), false));
        }
    }
}

Board make_blocked_and_crossing_board() {
    BoardSpec s;
    s.w = 24000;
    s.h = 16000;
    s.layers = 1;
    s.with_via = false;
    s.clearance = 250;
    s.width = 250;
    // Routable crossing nets in the left half to exercise endgame, second chance, and repair.
    s.comps = {
        {"SMD1", "A1", 2000, 2000}, {"SMD1", "A2", 10000, 12000},
        {"SMD1", "B1", 2000, 12000}, {"SMD1", "B2", 10000, 2000},
        {"SMD1", "C1", 2000, 7000}, {"SMD1", "C2", 10000, 7000},
        {"SMD1", "W1", 15000, 8000}, {"SMD1", "W2", 22000, 8000},
    };
    s.nets = {
        {"A", {"A1-1", "A2-1"}},
        {"B", {"B1-1", "B2-1"}},
        {"C", {"C1-1", "C2-1"}},
        {"BLOCKED", {"W1-1", "W2-1"}},
    };
    // Continuous wall separating W1 and W2 on F.Cu.
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  18000 -10 19000 -10 19000 16010 18000 16010))\n";
    return read_dsn(make_dsn(s));
}

Board make_two_layer_congested_board() {
    BoardSpec s;
    s.w = 26000;
    s.h = 18000;
    s.layers = 2;
    s.clearance = 250;
    s.width = 250;
    for (int i = 0; i < 6; ++i) {
        const double y = 2000.0 + 2500.0 * static_cast<double>(i);
        const std::string p1 = "L" + std::to_string(i);
        const std::string p2 = "R" + std::to_string(i);
        s.comps.push_back({"SMD1", p1, 2000.0, y});
        s.comps.push_back({"SMD1", p2, 14000.0, 16000.0 - y});
        s.nets.push_back({"H" + std::to_string(i), {p1 + "-1", p2 + "-1"}});
    }
    // Walled-in net blocked on both layers so it cannot connect in any pass.
    s.comps.push_back({"SMD1", "U1", 18000.0, 9000.0});
    s.comps.push_back({"SMD1", "U2", 24000.0, 9000.0});
    s.nets.push_back({"WALLED", {"U1-1", "U2-1"}});
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0  20500 -10 21500 -10 21500 18010 20500 18010))\n"
        "    (keepout \"\" (polygon B.Cu 0  20500 -10 21500 -10 21500 18010 20500 18010))\n";
    return read_dsn(make_dsn(s));
}

}  // namespace

TEST_CASE("dirty_region_queue: unchanged failure searched once, overlapping bump triggers re-search",
          "[dirty_queue][item149]") {
    DirtyRegionQueue q(128, 128, 32, 4);
    REQUIRE(q.nx() == 128);
    REQUIRE(q.ny() == 128);
    REQUIRE(q.tile_cells() == 32);
    REQUIRE(q.tiles_x() == 4);
    REQUIRE(q.tiles_y() == 4);
    REQUIRE(q.max_attempts() == 4);
    REQUIRE(q.region_count() == 16);
    CHECK(q.region_version(0, 0) == 1);
    CHECK(q.region_version(-1, 0) == 0);
    CHECK(q.region_version(4, 0) == 0);
    CHECK(q.region_version_for_cell(10, 10) == 1);

    q.set_net_order({3, 1, 2});

    const DirtyConnectionKey key{2, 1, DirtyRegime::Hard};
    int searches = 0;
    auto try_search = [&](bool can_succeed, const RegionBox& touched) -> bool {
        const DirtyCheck chk = q.check(key, /*context_sig=*/42ULL, /*enforce_cap=*/true);
        if (chk != DirtyCheck::Run) {
            DirtyAttemptEvent skip_ev;
            skip_ev.key = key;
            skip_ev.context_sig = 42ULL;
            skip_ev.skipped_unchanged = (chk == DirtyCheck::UnchangedRepeat);
            skip_ev.skipped_cap = (chk == DirtyCheck::AttemptCapHit);
            q.record_attempt(skip_ev);
            return false;
        }
        ++searches;
        if (can_succeed) {
            DirtyAttemptEvent ok_ev;
            ok_ev.key = key;
            ok_ev.context_sig = 42ULL;
            ok_ev.expansions = 15;
            ok_ev.succeeded = true;
            q.record_attempt(ok_ev);
            return true;
        }
        q.record_failure(key, touched, /*margin_cells=*/2, /*expansions=*/120, /*context_sig=*/42ULL);
        return false;
    };

    RegionBox box;
    box.expand(10, 10);
    box.expand(20, 20);
    // Attempt 1 fails in tile (0, 0).
    CHECK_FALSE(try_search(false, box));
    CHECK(searches == 1);
    CHECK_FALSE(q.net_has_dirty_work(2, DirtyRegime::Hard));

    // Attempt 2 with nothing changed in touched regions is skipped (searched only once).
    CHECK_FALSE(try_search(false, box));
    CHECK(searches == 1);
    CHECK(q.phase_stats().repeat_skipped == 1);
    CHECK(q.total_stats().repeat_skipped == 1);

    // Commit in a disjoint region (tile (2, 2)) does NOT dirty tile (0, 0).
    CHECK(q.bump_box(80, 80, 90, 90, 0) == 1);
    CHECK(q.region_version(2, 2) == 2);
    CHECK(q.region_version(0, 0) == 1);
    CHECK(q.empty());
    CHECK(q.check(key, 42ULL, true) == DirtyCheck::UnchangedRepeat);

    // Commit overlapping tile (0, 0) via clearance margin bumps version and re-queues key.
    CHECK(q.bump_box(33, 12, 36, 18, /*margin_cells=*/2) >= 2);
    CHECK(q.region_version(0, 0) == 2);
    CHECK(q.ready_count() == 1);
    CHECK(q.phase_stats().requeued == 1);
    CHECK(q.net_has_dirty_work(2, DirtyRegime::Hard));
    CHECK(q.ready_nets(DirtyRegime::Hard) == std::vector<int>{2});
    CHECK(q.ready_nets(DirtyRegime::Penalised).empty());

    DirtyConnectionKey popped;
    REQUIRE(q.pop_ready(popped));
    CHECK(popped == key);
    CHECK(q.empty());
    CHECK_FALSE(q.pop_ready(popped));

    // Re-search now runs and succeeds.
    CHECK(try_search(true, box));
    CHECK(searches == 2);
    CHECK(q.phase_stats().repeat_skipped == 1);
    CHECK(q.phase_stats().attempts == 2);
    CHECK(q.check(key, 42ULL, true) == DirtyCheck::Run);
}

TEST_CASE("dirty_region_queue: bounded attempt cap and thread-independent canonical order",
          "[dirty_queue][item149]") {
    DirtyRegionQueue q(96, 96, 32, /*max_attempts=*/2);
    q.set_net_order({10, 4, 7});

    const DirtyConnectionKey k_cap{4, 0, DirtyRegime::Penalised};
    const RegionBox b0{5, 5, 10, 10};
    // Attempt 1 fails.
    q.record_failure(k_cap, b0, 0, 50, 99ULL);
    // Measurement check without cap detects unchanged repeat; recording it counts repeat expansions.
    CHECK(q.check(k_cap, 99ULL, /*enforce_cap=*/false) == DirtyCheck::UnchangedRepeat);
    // Different context signature forces Run.
    CHECK(q.check(k_cap, 100ULL, /*enforce_cap=*/true) == DirtyCheck::Run);
    // Unchanged repeat recorded in measurement mode adds to repeat_unchanged_expansions.
    q.record_failure(k_cap, b0, 0, 75, 99ULL);
    CHECK(q.phase_stats().repeat_unchanged_attempts == 1);
    CHECK(q.phase_stats().repeat_unchanged_expansions == 75);

    // Attempt count is now 2 == max_attempts: bumping its tile must NOT re-queue it.
    q.bump_box(b0, 0);
    CHECK(q.empty());
    CHECK(q.check(k_cap, 99ULL, /*enforce_cap=*/true) == DirtyCheck::AttemptCapHit);
    CHECK_FALSE(q.net_has_dirty_work(4, DirtyRegime::Penalised));
    DirtyAttemptEvent cap_ev;
    cap_ev.key = k_cap;
    cap_ev.skipped_cap = true;
    q.record_attempt(cap_ev);
    CHECK(q.phase_stats().attempt_cap_skipped == 1);

    // Invalid failure or empty box clears failure record cleanly.
    const DirtyConnectionKey k_inv{7, 2, DirtyRegime::Hard};
    q.record_failure(k_inv, RegionBox{40, 40, 45, 45}, 0, 10, 0ULL, /*valid_failure=*/false);
    CHECK(q.check(k_inv) == DirtyCheck::Run);
    q.record_failure(k_inv, RegionBox{}, 0, 10, 0ULL, /*valid_failure=*/true);
    CHECK(q.check(k_inv, 0ULL, /*enforce_cap=*/false) == DirtyCheck::Run);
    CHECK(q.check(k_inv) == DirtyCheck::AttemptCapHit);

    // Canonical ready queue order is identical regardless of bump order.
    auto run_order_test = [](bool reverse_bumps) {
        DirtyRegionQueue dq(96, 96, 32, 4);
        const DirtyConnectionKey a{7, 1, DirtyRegime::Hard};
        const DirtyConnectionKey b{10, 0, DirtyRegime::Hard};
        const DirtyConnectionKey c{4, 2, DirtyRegime::Hard};
        dq.record_failure(a, RegionBox{2, 2, 4, 4}, 0, 10);
        dq.record_failure(b, RegionBox{34, 2, 36, 4}, 0, 10);
        dq.record_failure(c, RegionBox{66, 2, 68, 4}, 0, 10);
        if (reverse_bumps) {
            dq.bump_box(66, 2, 68, 4, 0);
            dq.bump_box(34, 2, 36, 4, 0);
            dq.bump_box(2, 2, 4, 4, 0);
        } else {
            dq.bump_box(2, 2, 4, 4, 0);
            dq.bump_box(34, 2, 36, 4, 0);
            dq.bump_box(66, 2, 68, 4, 0);
        }
        // Re-setting net order rebuilds ready_ in canonical priority order {10, 4, 7}.
        dq.set_net_order({10, 4, 7});
        return dq.drain_ready();
    };

    const auto fwd = run_order_test(false);
    const auto rev = run_order_test(true);
    REQUIRE(fwd == rev);
    REQUIRE(fwd.size() == 3);
    CHECK(fwd[0].net == 10);
    CHECK(fwd[1].net == 4);
    CHECK(fwd[2].net == 7);

    RegionBox m1;
    m1.merge(RegionBox{});
    CHECK(m1.empty());
    m1.merge(RegionBox{5, 6, 8, 9});
    m1.merge(RegionBox{2, 7, 10, 8});
    CHECK(m1.x0 == 2);
    CHECK(m1.y0 == 6);
    CHECK(m1.x1 == 10);
    CHECK(m1.y1 == 9);
    q.clear_phase_stats();
    CHECK(q.phase_stats() == DirtyQueueStats{});
}

TEST_CASE("dirty_region_queue: router tracks unchanged repeats, skips with --dirty-queue, and preserves 1t == 4t",
          "[dirty_queue][item149]") {
    const Board board = make_two_layer_congested_board();

    // Default (off): records unchanged-region repeat stats without skipping or altering routes.
    RouterOptions base_opt;
    base_opt.threads = 1;
    const RouteResult base_1t = route_board(board, base_opt);
    check_legal_and_connected(board, base_1t, base_opt);
    const DirtyQueueStats base_dq = sum_dirty_stats(base_1t);
    CHECK(base_dq.repeat_skipped == 0);
    CHECK(base_dq.attempt_cap_skipped == 0);

    // Default 4t stays byte-identical to default 1t.
    RouterOptions base_4t_opt = base_opt;
    base_4t_opt.threads = 4;
    const RouteResult base_4t = route_board(board, base_4t_opt);
    CHECK(render_ses(board, base_1t) == render_ses(board, base_4t));
    CHECK(sum_dirty_stats(base_1t) == sum_dirty_stats(base_4t));

    // Opt-in --dirty-queue: skips unchanged repeats, stays legal, and 1t == 4t byte-identical.
    RouterOptions dq_1t_opt = base_opt;
    dq_1t_opt.versioned_dirty_queue = true;
    dq_1t_opt.max_endgame_attempts = 4;
    const RouteResult dq_1t = route_board(board, dq_1t_opt);
    check_legal_and_connected(board, dq_1t, dq_1t_opt);
    CHECK(dq_1t.connections_routed >= base_1t.connections_routed);
    const DirtyQueueStats dq_stats_1t = sum_dirty_stats(dq_1t);
    CHECK(dq_stats_1t.repeat_skipped > 0);
    CHECK(dq_1t.expansions <= base_1t.expansions);

    RouterOptions dq_4t_opt = dq_1t_opt;
    dq_4t_opt.threads = 4;
    const RouteResult dq_4t = route_board(board, dq_4t_opt);
    CHECK(render_ses(board, dq_1t) == render_ses(board, dq_4t));
    CHECK(sum_dirty_stats(dq_1t) == sum_dirty_stats(dq_4t));
    CHECK(dq_1t.expansions == dq_4t.expansions);

    RouterOptions dq_16t_opt = dq_1t_opt;
    dq_16t_opt.threads = 16;
    const RouteResult dq_16t = route_board(board, dq_16t_opt);
    CHECK(render_ses(board, dq_1t) == render_ses(board, dq_16t));
    CHECK(sum_dirty_stats(dq_1t) == sum_dirty_stats(dq_16t));
    CHECK(dq_1t.expansions == dq_16t.expansions);

    // Exercise serial (--no-wide-batch), --parallel-endgame, and --speculate with --dirty-queue.
    const Board board1 = make_blocked_and_crossing_board();
    RouterOptions serial_opt;
    serial_opt.wide_batch = false;
    serial_opt.threads = 1;
    serial_opt.versioned_dirty_queue = true;
    serial_opt.max_endgame_attempts = 1;
    const RouteResult serial_res = route_board(board1, serial_opt);
    check_legal_and_connected(board1, serial_res, serial_opt);
    CHECK(sum_dirty_stats(serial_res).attempts > 0);

    RouterOptions par_end_opt;
    par_end_opt.parallel_endgame = true;
    par_end_opt.threads = 2;
    par_end_opt.versioned_dirty_queue = true;
    const RouteResult par_end_res = route_board(board1, par_end_opt);
    check_legal_and_connected(board1, par_end_res, par_end_opt);

    RouterOptions spec_opt;
    spec_opt.wide_batch = false;
    spec_opt.speculate = 2;
    spec_opt.speculate_after = 0;
    spec_opt.threads = 2;
    spec_opt.versioned_dirty_queue = true;
    const RouteResult spec_res = route_board(board1, spec_opt);
    check_legal_and_connected(board1, spec_res, spec_opt);
}

TEST_CASE("dirty_region_queue: CLI options parse and report dirty_queue JSON", "[dirty_queue][cli][item149]") {
    namespace fs = std::filesystem;
    const fs::path tmp = fs::temp_directory_path() / "kr_test_dirty_queue_cli";
    fs::create_directories(tmp);
    const fs::path dsn_path = tmp / "board.dsn";
    const fs::path ses_path = tmp / "board.ses";
    const fs::path rep_path = tmp / "report.json";

    {
        BoardSpec s;
        s.w = 18000;
        s.h = 12000;
        s.layers = 1;
        s.with_via = false;
        s.comps = {
            {"SMD1", "A1", 2000, 2000}, {"SMD1", "A2", 8000, 10000},
            {"SMD1", "B1", 2000, 10000}, {"SMD1", "B2", 8000, 2000},
            {"SMD1", "W1", 12000, 6000}, {"SMD1", "W2", 16000, 6000},
        };
        s.nets = {
            {"N1", {"A1-1", "A2-1"}},
            {"N2", {"B1-1", "B2-1"}},
            {"W1", {"W1-1", "W2-1"}},
        };
        s.extra_structure =
            "    (keepout \"\" (polygon F.Cu 0  13500 -10 14500 -10 14500 12010 13500 12010))\n";
        std::ofstream out(dsn_path);
        out << make_dsn(s);
    }

    auto call = [](const std::vector<std::string>& args) {
        std::ostringstream out, err;
        return run_cli(args, out, err);
    };

    // Negative --max-endgame-attempts is rejected with usage exit code.
    CHECK(call({"--input", dsn_path.string(), "--output", ses_path.string(),
                "--max-endgame-attempts", "-1"}) == kExitUsage);

    // Valid --dirty-queue + --max-endgame-attempts writes report with dirty_queue block.
    const int rc = call({"--input", dsn_path.string(), "--output", ses_path.string(),
                         "--dirty-queue", "--max-endgame-attempts", "3",
                         "--report", rep_path.string()});
    CHECK((rc == kExitOk || rc == kExitPartial));
    std::ifstream in(rep_path);
    const std::string json((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(json.find("\"dirty_queue\":") != std::string::npos);
    CHECK(json.find("\"repeat_unchanged_expansions\":") != std::string::npos);
    CHECK(json.find("\"repeat_skipped\":") != std::string::npos);
    CHECK(json.find("\"attempt_cap_skipped\":") != std::string::npos);

    fs::remove_all(tmp);
}
