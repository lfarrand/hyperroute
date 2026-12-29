// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"
#include "router_internal.hpp"

#include <sstream>

using namespace kr;

namespace {
Board crossing() {
    krtest::BoardSpec s;
    s.layers = 4;
    s.w = 33000;
    s.h = 12000;
    for (int i = 0; i < 18; ++i) {
        const auto n = std::to_string(i);
        s.comps.push_back({"SMD1", "U" + n, 2000.0 + i * 1700, 2000});
        s.comps.push_back({"SMD1", "V" + n, 30900.0 - i * 1700, 10000, "back"});
        s.nets.push_back({"N" + n, {"U" + n + "-1", "V" + n + "-1"}});
    }
    s.classes = "(class A N0 N1 N2 N3 N4 N5 (rule (width 450) (clearance 250)))\n"
                "(class B N6 N7 N8 N9 N10 N11 (rule (width 450) (clearance 350)))\n";
    return read_dsn(krtest::make_dsn(s));
}

Board wall() {
    krtest::BoardSpec s;
    s.w = 8000;
    s.h = 6000;
    s.comps = {{"SMD1", "A", 1500, 2000}, {"SMD1", "B", 6500, 2000, "back"}};
    s.nets = {{"AB", {"A-1", "B-1"}}};
    s.extra_structure = "(keepout wall (polygon signal 0 3750 0 4250 0 4250 3750 3750 3750))\n";
    return read_dsn(krtest::make_dsn(s));
}

std::string checked_session(const Board& b, const RouterOptions& o, const RouteResult& r) {
    REQUIRE(verify_routes(b, r, o).empty());
    int vias = 0;
    for (std::size_t i = 0; i < r.nets.size(); ++i) {
        if (r.nets[i].complete()) CHECK(krtest::copper_connected(b, r, static_cast<int>(i)));
        vias += static_cast<int>(r.nets[i].vias.size());
    }
    CHECK(vias > 0);
    std::ostringstream os;
    write_ses(os, b, r, "test", "test.dsn");
    return os.str();
}

long long negotiation(const RouteResult& r) {
    long long n = 0;
    for (const auto& p : r.phases)
        if (p.name.starts_with("negotiate ")) n += p.expansions - p.coarse_expansions;
    return n;
}
}  // namespace

TEST_CASE("Frozen occupancy preserves all session bytes and expansions across workers", "[router][table_bounds]") {
    const auto b = crossing();
    RouterOptions o;
    o.grid_um = 250;
    o.max_iterations = 3;
    o.threads = 1;
    const auto base = route_board(b, o);
    const auto ses = checked_session(b, o, base);
    const auto cells = static_cast<std::uint64_t>(base.grid_nx) * base.grid_ny * b.layers.size();
    REQUIRE(negotiation(base) > 0);
    for (int t : {1, 4, 8}) {
        CAPTURE(t);
        o.threads = t;
        o.wave_occupancy_bound = o.self_check = false;
        const auto plain = route_board(b, o);
        CHECK(checked_session(b, o, plain) == ses);
        CHECK(plain.expansions == base.expansions);
        o.wave_occupancy_bound = true;
        o.self_check = t == 1;
        const auto r = route_board(b, o);
        CHECK(checked_session(b, o, r) == ses);
        CHECK(r.expansions == base.expansions);
        CHECK(r.work.self_check.class_tests == 0);
        if (o.self_check) CHECK(r.work.self_check.class_compared > 0);
        REQUIRE(r.phases.size() == base.phases.size());
        long long corrections = 0;
        for (std::size_t i = 0; i < r.phases.size(); ++i) {
            const auto& p = r.phases[i];
            CHECK(p.expansions == base.phases[i].expansions);
            CHECK(base.phases[i].bounds.wave_tables == 0);
            if (p.name == "negotiate 1") {
                CHECK(p.bounds.wave_tables == 2);
                CHECK(p.bounds.wave_peak_bytes == 2 * cells * 6);
                CHECK(p.bounds.wave_lookups > 0);
            }
            corrections += p.bounds.own_corrections;
        }
        CHECK(corrections > 0);
    }
}

TEST_CASE("Static distances guide negotiation and account for each full table", "[search][table_bounds]") {
    const auto b = wall();
    RouterOptions o;
    o.grid_um = 200;
    o.threads = 1;
    SECTION("through via") { o.allow_partial_vias = false; }
    SECTION("span-aware transition") { o.allow_partial_vias = true; }
    const auto base = route_board(b, o);
    o.static_distance_bound = true;
    const auto r = route_board(b, o);
    checked_session(b, o, r);
    REQUIRE(r.connections_routed == 1);
    REQUIRE(negotiation(r) > 0);
    CHECK(negotiation(r) < negotiation(base));
    const auto cells = static_cast<std::uint64_t>(r.grid_nx) * r.grid_ny * b.layers.size();
    long long tables = 0;
    for (const auto& p : r.phases) {
        if (!p.name.starts_with("negotiate ")) CHECK(p.bounds.distance_tables == 0);
        CHECK(p.bounds.distance_bytes == cells * 8 * p.bounds.distance_tables);
        tables += p.bounds.distance_tables;
    }
    CHECK(tables > 0);
}

namespace kr::grid_router {
struct TableBoundsTest {
    static void check_all(const Board& b, const DruRuleEngine* rules = nullptr) {
        RouterOptions o;
        o.dru_engine = rules;
        o.grid_um = 250;
        o.threads = 1;
        o.bend_cost = o.astar_weight = 0;
        o.layer_direction_cost = 0.25;
        GridRouter r(b, detail::with_margin(o), o);
        RouteResult result;
        REQUIRE(r.prepare_for_test(result));
        auto& cx = r.ctx_.front();
        cx.no_heur = true;
        r.mark_net_terms(cx, 0);
        for (int goal : r.plans_[0].terms.back()) r.set_flag(cx, cx.marked_goals, goal, GridRouter::kFlagGoal);
        REQUIRE_FALSE(cx.marked_goals.empty());
        const auto dist = r.static_distances(cx, 0);
        REQUIRE(dist.size() == r.count_.size());
        // Independent forward searches with h=0. Compare in double using
        // the moves of the actual path, without rounding each addition to float.
        int reached = 0;
        for (int u = 0; u < static_cast<int>(dist.size()); ++u) {
            std::vector<int> path;
            if (!r.search_window(cx, 0, {u}, {}, 0, 0, r.nx_ - 1, r.ny_ - 1, path)) {
                CHECK(std::isinf(dist[u]));
                continue;
            }
            ++reached;
            double cost = 0;
            for (std::size_t i = 1; i < path.size(); ++i) {
                const int v = path[i];
                const auto d = cx.nodes.get_idx(v).dir;
                cost += d == kDirVia ? static_cast<float>(r.cur_via_cost(cx)) : r.dir_step_[r.node_l(v)][d];
            }
            CAPTURE(u);
            REQUIRE(dist[u] <= cost);
            CHECK(cost - dist[u] < 1e-4);
        }
        CHECK(reached > 100);
    }
};
}  // namespace kr::grid_router

TEST_CASE("Static distance is admissible from every reachable cell", "[search][table_bounds]") {
    SECTION("static copper") { grid_router::TableBoundsTest::check_all(wall()); }
    SECTION("custom clearance") {
        const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20241229) (generator "test")
            (layers (0 "F.Cu" signal) (31 "B.Cu" signal)) (net 0 "") (net 1 "AB")))");
        DruEngineConfig config;
        config.raw_dru_text = R"((version 2) (rule "gap" (constraint clearance (min 0.30mm))))";
        const auto engine = DruRuleEngine::compile(pcb, {}, config);
        REQUIRE(engine.ok());
        grid_router::TableBoundsTest::check_all(wall(), &engine);
    }
}
