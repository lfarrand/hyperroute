// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "region_oracle.hpp"
#include "route_checks.hpp"
#include "router_internal.hpp"

namespace kr::grid_router {

// Supply the paths directly. No negotiation, search or live router runs in these tests.
struct ShoveTest {
    enum Case { Free, Pair, PairWall, Existing, Locked, Outside, Floor, Rounded, Pinned, Wall, Budget };

    static std::string check(Case mode, int threads = 1) {
        krtest::BoardSpec s;
        s.width = 100;
        s.clearance = 110;
        s.with_via = false;
        s.extra_library = " (image P (pin Tiny 1 0 0)) (padstack Tiny (shape (circle F.Cu 100)))\n";
        s.comps = {{"P", "A", 4700, 3200}, {"P", "B", 5300, 3200},
                   {"P", "C", 2000, 5000}, {"P", "D", 8000, 5000},
                   {"P", "E", 2000, 6400}, {"P", "F", 8000, 6400}};
        s.nets = {{"open", {"A-1", "B-1"}}, {"blocker", {"C-1", "D-1"}}, {"near", {"E-1", "F-1"}}};
        const bool pair = mode == Pair || mode == PairWall;
        if (pair) {
            s.comps.push_back({"P", "G", 2000, 5300});
            s.comps.push_back({"P", "H", 8000, 5300});
            s.nets.push_back({"other", {"G-1", "H-1"}});
        }
        if (mode == Pinned) {
            s.comps.push_back({"P", "J", 5600, 5000});
            s.nets[1].pins.push_back("J-1");
        }
        Board board = read_dsn(krtest::make_dsn(s));
        const int target = board.net_index("open"), block = board.net_index("blocker"), near = board.net_index("near");
        REQUIRE(target >= 0);
        REQUIRE(block >= 0);
        REQUIRE(near >= 0);
        RouterOptions raw;
        CHECK_FALSE(raw.shove);
        raw.shove = true;
        raw.grid_um = 100;
        raw.threads = threads;
        raw.escape_planner = false;
        raw.self_check = true;
        const bool fixed = mode == Existing || mode == Locked || mode == Outside;
        if (fixed) board.fixed_wires.push_back({block, 0, 100, {{2000, 5000}, {8000, 5000}}});
        if (mode == Locked) raw.protected_nets = {"blocker"};
        if (mode == Outside) raw.only_nets = {"open", "near"};
        if (mode == Floor) board.nets[block].min_width = 101;
        if (mode == Rounded) board.nets[block].width = board.nets[block].min_width = 100.04;
        if (mode == Wall) board.fixed_wires.push_back({near, 0, 100, {{2000, 5500}, {8000, 5500}}});
        if (mode == PairWall) board.fixed_wires.push_back({near, 0, 100, {{2000, 5800}, {8000, 5800}}});
        const auto opt = detail::with_margin(raw);
        GridRouter r(board, opt, raw);
        RouteResult result;
        REQUIRE(r.prepare(result));
        REQUIRE(result.grid_um == 100);
        auto point = [&](Conn& c, int x, int y) {
            c.nodes.push_back(static_cast<int>(r.idx(0, r.to_cx(x), r.to_cy(y))));
            c.narrow.push_back(0);
        };
        auto line = [&](int n, int y) {
            REQUIRE(n >= 0);
            NetState& st = r.states_[n];
            st.conns.emplace_back();
            for (int x = 2000; x <= 8000; x += 100) point(st.conns.back(), x, y);
            st.routed = static_cast<int>(board.nets[n].pads.size()) - 1;
            r.stamp_net(n, +1);
        };
        if (!fixed) line(block, 5000);
        line(near, 6400);
        if (pair) line(board.net_index("other"), 5300);
        r.export_result(result);
        REQUIRE(krtest::copper_connected(board, result, near));
        REQUIRE(krtest::copper_connected(board, result, block, true));
        REQUIRE_FALSE(krtest::copper_connected(board, result, target));
        if (mode == Floor || mode == Rounded) {
            CHECK(r.state_width_floor_ok(block, r.states_[block]) == (mode == Rounded));
            REQUIRE(result.nets[block].wires.size() == 1);
            const double scale = board.units_per_um();
            CHECK(std::round(result.nets[block].wires.front().width * scale) / scale < board.nets[block].min_width);
        }
        const auto before = r.states_;
        const auto session = krtest::session_text(board, result);
        NetState witness;
        witness.routed = witness.connections = 1;
        auto& path = witness.conns.emplace_back();
        for (int y = 3200; y <= 5100; y += 100) point(path, 4700, y);
        for (int x = 4800; x <= 5300; x += 100) point(path, x, 5100);
        for (int y = 5000; y >= 3200; y -= 100) point(path, 5300, y);
        // A full offset over the middle eight cells still crosses the two vertical legs.
        // Extend both bends by four cells. This also tests a pad left behind on the slope.
        if (mode == Free || mode == Pinned) {
            const int box[] = {r.to_cx(4700), r.to_cy(5000), r.to_cx(5300), r.to_cy(5100)};
            auto choices = r.shove_choices(block, box);
            REQUIRE(choices.size() == 8);
            RouteResult trial = result;
            r.export_copper(target, witness, trial.nets[target]);
            trial.nets[block].wires.clear();
            r.export_copper(block, choices[2], trial.nets[block]);
            CHECK_FALSE(verify_routes(board, trial, raw).empty());
            trial.nets[block].wires.clear();
            r.export_copper(block, choices[6], trial.nets[block]);
            CHECK(verify_routes(board, trial, raw).empty());
            CHECK(krtest::copper_connected(board, trial, block) == (mode == Free));
        }
        const bool success = mode == Free || mode == Pair;
        if (mode == Budget) {
            r.extra_budget_ = r.extra_used_ = 1;
            r.shove_pass(result);
            CHECK(result.shove == ShoveStats{});
            CHECK(r.total_expansions() == 0);
        } else {
            CHECK(r.shove_eligible(block) == (mode != Locked && mode != Outside));
            CHECK(r.try_shove(result, target, witness) == success);
            CHECK(result.shove.attempts == result.shove.verified_recoveries + result.shove.rollbacks);
            CHECK(result.shove.verified_recoveries == (success ? 1 : 0));
            if (fixed) CHECK(result.shove.attempts == 0);
            else CHECK(result.shove.rollbacks > 0);
        }
        r.check_maps();
        CHECK(r.self_.runs > 0);
        CHECK(r.self_.failures() == 0);
        CHECK(r.states_[near] == before[near]);
        CHECK(krtest::copper_connected(board, result, near));
        CHECK(krtest::copper_connected(board, result, block, true));
        CHECK(krtest::copper_connected(board, result, target) == success);
        CHECK(verify_routes(board, result, raw).empty());
        if (success) {
            CHECK(r.states_[block] != before[block]);
            if (pair) CHECK(r.states_[board.net_index("other")] != before[board.net_index("other")]);
        } else {
            CHECK(r.states_ == before);
            CHECK(krtest::session_text(board, result) == session);
        }
        if (pair) CHECK(krtest::copper_connected(board, result, board.net_index("other")));
        return krtest::session_text(board, result);
    }
};

TEST_CASE("Shove extends a failed midpoint move towards the endpoints", "[shove]") {
    const auto one = ShoveTest::check(ShoveTest::Free);
    CHECK(ShoveTest::check(ShoveTest::Free, 4) == one);
}

TEST_CASE("Shove commits two blockers together", "[shove]") {
    ShoveTest::check(ShoveTest::Pair);
    ShoveTest::check(ShoveTest::PairWall);
}

TEST_CASE("Shove leaves locked and unselected copper in place", "[shove]") {
    ShoveTest::check(ShoveTest::Existing);
    ShoveTest::check(ShoveTest::Locked);
    ShoveTest::check(ShoveTest::Outside);
}

TEST_CASE("Shove rejects widths below the floor before and after SES rounding", "[shove]") {
    ShoveTest::check(ShoveTest::Floor);
    ShoveTest::check(ShoveTest::Rounded);
}

TEST_CASE("Shove restores every pad group after a clearance or connectivity failure", "[shove]") {
    ShoveTest::check(ShoveTest::Wall);
    ShoveTest::check(ShoveTest::Pinned);
}

TEST_CASE("Shove cannot spend an exhausted repair budget", "[shove]") {
    ShoveTest::check(ShoveTest::Budget);
}

}  // namespace kr::grid_router
