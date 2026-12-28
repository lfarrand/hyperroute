// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <set>
#include <sstream>
#include <stdexcept>
#include <type_traits>

#include "fixtures.hpp"
#include "kr/conflict_replay.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"
#include "router_internal.hpp"

namespace kr::grid_router {
namespace {

const std::string board_id(64, 'a'), rules_id(64, 'b');

Board crossing(int layers = 2) {
    krtest::BoardSpec s;
    s.layers = layers;
    s.w = layers == 12 ? 120000 : 20000;
    s.h = layers == 12 ? 60000 : 10000;
    for (int i = 0; i < 3; ++i) {
        const auto id = std::to_string(i);
        s.comps.push_back({"SMD1", "L" + id, 2000, 2000.0 + 3000 * i});
        s.comps.push_back({"SMD1", "R" + id, s.w - 2000, 8000.0 - 3000 * i});
        s.nets.push_back({"N" + id, {"L" + id + "-1", "R" + id + "-1"}});
    }
    return read_dsn(krtest::make_dsn(s));
}

std::string json(const ConflictReplay& replay) {
    std::ostringstream out;
    replay.write_json(out);
    return out.str();
}

std::string session(const Board& board, const RouteResult& result) {
    std::ostringstream out;
    write_ses(out, board, result, "test", "board.dsn");
    return out.str();
}

}  // namespace

struct ConflictReplayTest {
    // Stamp two tracks and one through via at the same position. The second branch
    // of net 1 visits the same node. It must not increase the count for net 0.
    static void stamp(GridRouter& r) {
        RouteResult res;
        REQUIRE(r.prepare(res));
        REQUIRE(r.states_.size() == 3);
        const int start = static_cast<int>(r.idx(0, 20, 20));
        const int other = static_cast<int>(r.idx(r.nl_ - 1, 20, 20));
        r.states_[0].conns.push_back({{start, other}, {0, 0}});
        r.states_[1].conns.push_back({{start, start + 1}, {0, 0}});
        r.states_[1].conns.push_back({{start, start - 1}, {0, 0}});
        r.states_[2].conns.push_back({{start, start + r.nx_}, {0, 0}});
        for (int i = 0; i < 3; ++i) r.stamp_net(i, 1);
    }

    static void compare(const GridRouter& r, std::span<const ConflictCell> cells) {
        for (int i = 0; i < 3; ++i) {
            std::vector<int> nodes;
            REQUIRE(r.conflicts(i, &nodes) > 0);
            std::set<int> shown;
            for (const auto& cell : cells)
                if (cell.net == i) shown.insert(static_cast<int>(r.idx(cell.layer, cell.x, cell.y)));
            CHECK(shown == std::set<int>(nodes.begin(), nodes.end()));
        }
    }
};

TEST_CASE("Conflict locations agree with the router for tracks and vias", "[conflict-replay]") {
    const auto b = crossing();
    RouterOptions o;
    o.threads = 1;
    o.grid_um = 200;
    GridRouter r(b, detail::with_margin(o), o);
    ConflictReplayTest::stamp(r);
    ConflictReplay rec(board_id, rules_id);
    rec.observe(r, {"negotiate", 1, 3});
    REQUIRE(rec.complete(1));
    const auto cells = rec.cells(1);
    ConflictReplayTest::compare(r, cells);
    CHECK(std::is_sorted(cells.begin(), cells.end()));
    for (int net = 0; net < 3; ++net) {
        const ConflictCell expected{0, 20, 20, net, net == 0, 2};
        CHECK(std::count(cells.begin(), cells.end(), expected) == 1);
    }
    rec.observe(r, {"negotiate", 3, 3});
    CHECK_FALSE(rec.complete(2));
    CHECK(rec.cells(2).empty());
    CHECK(std::ranges::equal(cells, rec.cells(3)));
    CHECK_THROWS_AS(rec.observe(r, {"negotiate", 3, 3}), std::invalid_argument);
    const auto saved = json(rec);
    CHECK(saved == json(rec));
    for (const auto& text : {board_id, rules_id, std::string("missing_data"), std::string("\"via\",2"),
                             std::string("\"track\",2")})
        CHECK(saved.find(text) != std::string::npos);
}

TEST_CASE("A 12-layer board cannot increase the record capacity", "[conflict-replay]") {
    const auto b = crossing(12);
    RouterOptions o;
    o.threads = 1;
    o.grid_um = 300;
    GridRouter r(b, detail::with_margin(o), o);
    ConflictReplayTest::stamp(r);
    ConflictReplay rec(board_id, rules_id, 2);
    const auto bytes = rec.storage_bytes();
    rec.observe(r, {"negotiate", 1, 3});
    CHECK(rec.cells(1).size() == 2);
    CHECK_FALSE(rec.complete(1));
    CHECK(json(rec).find("\"status\":\"truncated\"") != std::string::npos);
    for (int i = 2; i < ConflictReplay::max_passes + 20; ++i) rec.observe(r, {"negotiate", i, 3});
    CHECK_FALSE(rec.complete(ConflictReplay::max_passes + 1));
    CHECK(rec.cells(ConflictReplay::max_passes + 1).empty());
    CHECK(json(rec).find("\"truncated\":true") != std::string::npos);
    CHECK(rec.storage_bytes() == bytes);
    CHECK(bytes < 128 * 1024);
}

TEST_CASE("Conflict capture leaves session bytes and expansions unchanged", "[conflict-replay]") {
    static_assert(!std::is_convertible_v<ConflictReplay, RouteResult>);
    const auto b = crossing();
    RouterOptions o;
    o.threads = 1;
    o.grid_um = 200;
    o.profile_nets = true;
    const auto plain = route_board(b, o);
    ConflictReplay rec(board_id, rules_id);
    const GridRouter* active = nullptr;
    o.progress = [&](const Progress& p) { rec.observe(*active, p); };
    GridRouter router(b, detail::with_margin(o), o);
    active = &router;
    const auto observed = router.run();
    CHECK(session(b, plain) == session(b, observed));
    CHECK(plain.expansions == observed.expansions);
    CHECK(verify_routes(b, observed, o).empty());
    for (std::size_t n = 0; n < observed.nets.size(); ++n)
        if (observed.nets[n].complete()) CHECK(krtest::copper_connected(b, observed, static_cast<int>(n)));
    int pass = 0;
    for (const auto& phase : plain.phases) {
        if (!phase.name.starts_with("negotiate ")) continue;
        ++pass;
        REQUIRE(rec.complete(pass));
        std::set<int> nets;
        for (const auto& cell : rec.cells(pass)) nets.insert(cell.net);
        CHECK(nets.size() == phase.conflicts.size());
    }
    CHECK(pass > 0);
}

TEST_CASE("The conflict record distinguishes an empty pass from a missing pass", "[conflict-replay]") {
    Board board;
    RouterOptions o;
    GridRouter r(board, o, o);
    ConflictReplay rec(board_id, rules_id, 0);
    rec.observe(r, {"negotiate", 1, 0});
    CHECK(rec.complete(1));
    CHECK(rec.cells(1).empty());
    CHECK_FALSE(rec.complete(2));
    CHECK(json(rec).find("\"status\":\"complete\",\"cells\":[]") != std::string::npos);
    CHECK_THROWS_AS(ConflictReplay("abc", rules_id), std::invalid_argument);
    CHECK_THROWS_AS(ConflictReplay(board_id, rules_id, ConflictReplay::max_cells + 1), std::invalid_argument);
    std::ostringstream failed;
    failed.setstate(std::ios::badbit);
    CHECK_THROWS_AS(rec.write_json(failed), std::runtime_error);
}

}  // namespace kr::grid_router
