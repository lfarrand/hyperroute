// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "fixtures.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"
#include "router_internal.hpp"

#include <sstream>

namespace kr::grid_router {

struct SearchEfficiencyTest {
    enum Layout { Boxed, Wall, Winding, Open, Diagonal, Bridge, Repeated, Edge, SoftWall };
    struct Result {
        bool found;
        long long expansions;
        SearchEfficiency profile;
    };

    static void check_refusal() {
        krtest::BoardSpec spec;
        spec.w = spec.h = 30000;
        spec.comps = {{"SMD1", "A", 2000, 2000}, {"SMD1", "B", 28000, 28000}};
        spec.nets = {{"N", {"A-1", "B-1"}}};
        const auto board = read_dsn(krtest::make_dsn(spec));
        RouterOptions o;
        o.threads = 1;
        o.grid_um = 100;
        o.search_mem_mb = 1;
        GridRouter r(board, detail::with_margin(o), o);
        RouteResult result;
        REQUIRE(r.prepare_for_test(result));
        auto& cx = r.ctx_.front();
        r.hard_ = false;
        r.route_net(cx, 0);
        REQUIRE(cx.search_mem_refusals > 0);
        CHECK(r.states_[0].routed == 0);
        CHECK(r.states_[0].unreachable == std::vector<uint8_t>{0, 0});
    }

    static Result run(Layout layout, RouterOptions o, int side = 200) {
        krtest::BoardSpec spec;
        spec.w = spec.h = side * 100;
        spec.comps = {{"SMD1", "A", 2000, 2000}, {"SMD1", "B", spec.w - 2000, 2000}};
        spec.nets = {{"N", {"A-1", "B-1"}}};
        const auto board = read_dsn(krtest::make_dsn(spec));
        o.grid_um = 100;
        if (layout == Edge) o.edge_clearance_um = 100;
        o.threads = 1;
        GridRouter r(board, detail::with_margin(o), o);
        RouteResult result;
        REQUIRE(r.prepare_for_test(result));
        auto& cx = r.ctx_.front();
        r.hard_ = layout != SoftWall;
        r.mark_net_terms(cx, 0);
        cx.no_heur = true;
        cx.forbid_vias = layout != Bridge;
        const int w = r.nx_, h = r.ny_, y = h / 2;
        const int sx = 12, tx = layout == Edge ? w - 8 : w - 13;
        auto node = [&](int i, int j) { return static_cast<int>(r.idx(0, i, j)); };
        const int start = node(sx, layout == Diagonal ? 12 : y);
        const int goal = node(tx, layout == Diagonal ? h - 13 : y);
        r.begin_forbid(cx);
        cx.forbid_any = true;
        if (layout == Boxed) {
            for (int j = y - 5; j <= y + 5; ++j) {
                for (int i = tx - 5; i <= tx + 5; ++i) {
                    if (std::abs(i - tx) >= 3 || std::abs(j - y) >= 3)
                        r.count_m_[node(i, j)] = 1;
                }
            }
        }
        if (layout == Wall || layout == SoftWall || layout == Winding || layout == Bridge) {
            for (int j = 0; j < h; ++j) {
                if (layout != Winding || j < h - 15) cx.forbid.mut_idx(node(w / 3, j)) = cx.forbid_gen;
                if (layout == Winding && j >= 15) cx.forbid.mut_idx(node(2 * w / 3, j)) = cx.forbid_gen;
            }
        }
        std::vector<int> path;
        bool found;
        if (layout == Edge) {
            GridRouter::TreeScanState tree;
            tree.box.add(Vec2{static_cast<double>(tx), static_cast<double>(y)});
            found = r.route_connection(cx, 0, {start}, {goal}, path, &tree);
            if (o.crowded_source) {
                REQUIRE(tree.density_synced == 1);
                REQUIRE(tree.blocked_samples > 0);
                const auto samples = tree.blocked_samples;
                std::vector<int> again;
                REQUIRE(r.route_connection(cx, 0, {start}, {goal}, again, &tree));
                CHECK(again == path);
                CHECK(tree.blocked_samples == samples);
            }
        } else if (layout == Boxed) {
            found = r.route_connection(cx, 0, {start}, {goal}, path, nullptr);
        } else {
            GridRouter::set_flag(cx, cx.marked_goals, goal, GridRouter::kFlagGoal);
            // Duplicate seeds fill the compact queue. The next offer must combine them.
            std::vector<int> seeds(layout == Repeated ? 2 * w * h + 1 : 1, start);
            found = r.search(cx, 0, seeds, {}, 0, 0, w - 1, h - 1, path);
        }
        if (found) {
            const bool reversed = layout == Edge && o.crowded_source;
            REQUIRE(path.front() == (reversed ? goal : start));
            REQUIRE(path.back() == (reversed ? start : goal));
            for (int n : path) REQUIRE(cx.forbid.get_idx(n) != cx.forbid_gen);
        }
        if (o.search_mem_mb && !cx.search_mem_windows && !cx.search_mem_refusals) {
            // The test board has two layers. Include the second queue for contract ties.
            const std::uint64_t cells = w * h;
            const auto fixed = cells * (8 + 2 * (16 + (o.reachability_abort ? 5 : 0)));
            const auto per_heading = cells * 2 * (o.search_contract == SearchContract::Off ? 8 : 16);
            const auto room = (static_cast<std::uint64_t>(o.search_mem_mb) << 20) - fixed;
            const auto count = room >= 8 * per_heading ? 8 : room >= 4 * per_heading ? 4 : 1;
            CHECK(cx.search_peak_bytes == fixed + count * per_heading);
        }
        return {found, cx.expansions, cx};
    }
};

using Probe = SearchEfficiencyTest;

TEST_CASE("Strict A* starts inside a closed target box", "[search_efficiency]") {
    RouterOptions o;
    const auto normal = Probe::run(Probe::Boxed, o);
    o.crowded_source = true;
    const auto reversed = Probe::run(Probe::Boxed, o);
    CHECK_FALSE(normal.found);
    CHECK_FALSE(reversed.found);
    CHECK(normal.profile.crowded_source_reversals == 0);
    CHECK(reversed.profile.crowded_source_reversals == 1);
    CHECK(normal.expansions > 10000);
    CHECK(reversed.expansions * 100 < normal.expansions);
    REQUIRE(Probe::run(Probe::Edge, RouterOptions{}).found);
    const auto edge = Probe::run(Probe::Edge, o);
    REQUIRE(edge.found);
    CHECK(edge.profile.crowded_source_reversals == 2);
}

TEST_CASE("Two fronts stop only at a closed wall", "[search_efficiency]") {
    RouterOptions o;
    CHECK(o.reachability_threshold == 100000);
    o.reachability_abort = true;
    const auto large = Probe::run(Probe::Wall, o, 600);
    CHECK_FALSE(large.found);
    CHECK(large.expansions == 100000);
    CHECK(large.profile.reachability_aborts == 1);
    o.reachability_threshold = 7;
    CHECK(Probe::run(Probe::SoftWall, o).profile.reachability_checks == 0);
    const auto below = Probe::run(Probe::Open, o);
    o.reachability_threshold = below.expansions + 1;
    CHECK(Probe::run(Probe::Open, o).profile.reachability_checks == 0);
    o.reachability_threshold = below.expansions;
    const auto at_goal = Probe::run(Probe::Open, o);
    REQUIRE(at_goal.found);
    CHECK(at_goal.profile.reachability_checks == 1);
    CHECK(at_goal.profile.reachability_aborts == 0);
    o.reachability_threshold = 7;
    for (bool paged : {false, true}) {
        o.force_paged_scratch = paged;
        for (auto layout : {Probe::Wall, Probe::Winding, Probe::Bridge}) {
            const auto result = Probe::run(layout, o);
            CHECK(result.profile.reachability_checks == 1);
            CHECK(result.found == (layout != Probe::Wall));
            CHECK(result.profile.reachability_aborts == (layout == Probe::Wall ? 1LL : 0LL));
            if (!result.found) CHECK(result.profile.failed_strict_expansions == 7);
        }
    }
}

TEST_CASE("The memory limit compresses headings before it clips the window", "[search_efficiency]") {
    RouterOptions o;
    o.search_mem_mb = 1;
    for (auto rule : {SearchContract::Off, SearchContract::Index}) {
        o.search_contract = rule;
        for (int side : {50, 95, 200}) {
            CAPTURE(side);
            const auto result = Probe::run(Probe::Open, o, side);
            REQUIRE(result.found);
            CHECK(result.profile.search_peak_bytes > 0);
            CHECK(result.profile.search_peak_bytes <= 1048576);
            CHECK(result.profile.search_mem_caps == (side > 50 ? 1LL : 0LL));
            CHECK(result.profile.search_mem_windows == (side > 95 ? 1LL : 0LL));
            CHECK(result.profile.search_mem_refusals == 0);
        }
    }
    o.search_contract = SearchContract::Off;
    o.reachability_abort = true;
    o.reachability_threshold = 2;
    const auto packed = Probe::run(Probe::Repeated, o, 95);
    REQUIRE(packed.found);
    CHECK(packed.profile.search_mem_caps == 1);
    CHECK(packed.profile.reachability_checks == 1);
    CHECK(packed.profile.search_peak_bytes <= 1048576);
    const auto refused = Probe::run(Probe::Diagonal, o);
    CHECK_FALSE(refused.found);
    CHECK(refused.expansions == 0);
    CHECK(refused.profile.search_mem_refusals == 1);
    CHECK(refused.profile.search_peak_bytes == 0);
    Probe::check_refusal();
}

TEST_CASE("Search controls keep identical sessions on one, four and sixteen threads", "[search_efficiency]") {
    krtest::BoardSpec spec;
    spec.h = 70000;
    for (int i = 0; i < 16; ++i) {
        const auto id = std::to_string(i);
        const double y = 3000 + 4000 * i;
        spec.comps.push_back({"SMD1", "A" + id, 2000, y});
        spec.comps.push_back({"SMD1", "B" + id, 18000, y});
        spec.nets.push_back({"N" + id, {"A" + id + "-1", "B" + id + "-1"}});
    }
    const auto board = read_dsn(krtest::make_dsn(spec));
    RouterOptions o;
    o.grid_um = 100;
    o.crowded_source = o.reachability_abort = true;
    o.reachability_threshold = 10;
    o.search_mem_mb = 4;
    std::string first;
    for (int threads : {1, 4, 16}) {
        o.threads = threads;
        const auto r = route_board(board, o);
        REQUIRE(verify_routes(board, r, o).empty());
        for (int i = 0; i < 16; ++i) REQUIRE(krtest::copper_connected(board, r, i));
        std::ostringstream session;
        write_ses(session, board, r, "search", "search.dsn");
        if (first.empty()) first = session.str();
        CHECK(session.str() == first);
    }
    o.portfolio = 2;
    const auto r = route_board(board, o);
    REQUIRE(r.portfolio.attempts.size() == 2);
    CHECK(r.portfolio.attempts[0].label == "crowded-source");
    CHECK(r.portfolio.attempts[1].label == "standard-source");
}

TEST_CASE("Search options require an integer memory limit", "[search_efficiency]") {
    std::ostringstream out, err;
    CHECK(run_cli({"--crowded-source", "--reachability-abort", "--search-mem-mb", "1.5"}, out, err) == kExitUsage);
    CHECK(err.str().find("integer") != std::string::npos);
    CHECK(run_cli({"--search-mem-mb", "-1"}, out, err) == kExitUsage);
    CHECK(run_cli({"--search-mem-mb", "2", "--help"}, out, err) == kExitOk);
}

}  // namespace kr::grid_router
