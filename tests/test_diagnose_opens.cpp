// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/diagnose_opens.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"

#include <sstream>
#include <stdexcept>

namespace {
using namespace kr;

struct Fixture {
    Board b;
    RouteResult r;
    RouterOptions opt;

    explicit Fixture(int lifts = 0) {
        opt.edge_clearance_um = 0;
        b.layers = {{"F.Cu"}};
        b.boundaries = {{{0,0},{5000,0},{5000,6000},{0,6000}}};
        b.default_width = b.default_clearance = 200;
        r.grid_um = 500;
        // The first vertical track must move left of A. The second owns that lane.
        add("OPEN", {1500,3000}, {4500,3000}, false);
        if (lifts >= 1) add("FIRST", {2000,500}, {2000,5500}, true);
        if (lifts >= 2) add("SECOND", {1000,500}, {1000,5500}, true);
    }

    void add(const std::string& name, Vec2 a, Vec2 z, bool routed) {
        const int id = int(b.nets.size());
        auto& net = b.nets.emplace_back();
        net.name = name;
        for (Vec2 pos : {a, z}) {
            net.pads.push_back(int(b.pads.size()));
            b.pads.push_back({name, std::to_string(net.pads.size()), id, pos, {{0, Shape::circle(pos, 125)}}});
        }
        r.nets.emplace_back();
        r.set_net_counts(id, 1, routed ? 1 : 0, 0);
        if (routed) r.nets[id].wires.push_back({0, 200, {a, z}});
    }

    std::string session(const RouteResult& result) const {
        std::ostringstream out;
        write_ses(out, b, result, "test", "test.dsn");
        return out.str();
    }

    OpenReport check(OpenLimits limits = {}) {
        REQUIRE(verify_routes(b, r, opt).empty());
        const auto before = session(r);
        opt.threads = 1;
        const auto one = diagnose_opens(b, r, opt, limits);
        opt.threads = 4;
        const auto four = diagnose_opens(b, r, opt, limits);
        auto quote = [](const std::string& s) { return "\"" + s + "\""; };
        const auto json = open_reports_json(b, one, quote);
        CAPTURE(json);
        CHECK(json == open_reports_json(b, four, quote));
        CHECK(json.find("impossible") == std::string::npos);
        CHECK(session(r) == before);
        REQUIRE(one.size() == 1);
        const auto& d = one.front();
        int expansions = 0;
        for (const auto& p : d.probes) expansions += p.expansions;
        CHECK(expansions == d.expansions);
        CHECK(d.expansions <= limits.expansions);
        CHECK(d.searches <= limits.searches);
        if (d.witness) {
            REQUIRE(json.find("first_successful_depth_upper_bound") != std::string::npos);
            auto copy = replay_open(b, r, opt, *d.witness);
            REQUIRE(copy);
            CHECK(copy->connections_routed == r.connections_routed + 1);
            CHECK(verify_routes(b, *copy, opt).empty());
            for (int n = 0; n < int(b.nets.size()); ++n) {
                CHECK(copy->nets[n].complete());
                CHECK(copper_connected(b, *copy, n, true));
            }
            CHECK(session(r) == before);
        }
        return d;
    }
};

TEST_CASE("Board probes give clean first-successful upper bounds", "[diagnose_opens][852]") {
    for (int depth : {0, 1, 2}) {
        CAPTURE(depth);
        Fixture f(depth);
        const auto d = f.check();
        REQUIRE(d.probes.size() >= 6);
        CHECK(d.probes[0].kind == "budget_only");
        CHECK(d.probes[1].kind == "locked_incumbents");
        CHECK(d.probes[2].kind == "endpoint_pass_through");
        CHECK(d.probes[3].kind == "all_near");
        CHECK(d.probes[4].kind == "distant");
        CHECK(d.probes[5].kind == "bare_fixed");
        if (depth) {
            CHECK(d.probes[0].outcome == "blocked");
            CHECK(d.probes[2].outcome == "path");
        }
        CAPTURE(d.classification);
        REQUIRE(d.witness);
        CHECK(d.classification == (depth ? "chain" : "budget_only"));
        REQUIRE(d.witness->paths.size() == std::size_t(depth + 1));
        for (int i = 0; i <= depth; ++i) CHECK(d.witness->paths[i].net == i);
    }
}

TEST_CASE("Board diagnostics do not promote an unverified removal", "[diagnose_opens][852]") {
    Fixture f(2);
    SECTION("A dependent lift cannot displace an installed path again") {
        f.b.boundaries[0][0].x = f.b.boundaries[0][3].x = 750;
        auto d = f.check();
        CHECK_FALSE(d.witness);
        CHECK(d.cycles_prevented > 0);
        CHECK(d.classification == "endpoint_pass_through");
    }
    SECTION("A locked pair can only move in the counterfactual control") {
        f.opt.protected_nets = {"FIRST", "SECOND"};
        auto d = f.check();
        CHECK_FALSE(d.witness);
        CHECK(d.classification == "locked_incumbents");
        CHECK(d.probes[1].removed == std::vector<int>{1, 2});
        CHECK(d.probes[1].outcome == "path");
    }
    SECTION("Fixed enclosure blocks even the bare grid") {
        f.b.keepouts.push_back({Keepout::Kind::All, -1, Shape::rect(2900, 0, 3100, 6000)});
        auto d = f.check();
        CHECK_FALSE(d.witness);
        CHECK(d.classification == "fixed_enclosure_on_grid");
        CHECK(d.probes.back().outcome == "blocked");
    }
    SECTION("Expansion and search budgets stop without a proof") {
        for (auto limits : {OpenLimits{1, 32}, OpenLimits{20000, 6}, OpenLimits{20000, 7}}) {
            auto d = f.check(limits);
            CHECK_FALSE(d.witness);
            CHECK(d.classification == "inconclusive");
            CHECK(d.probes.back().outcome == "inconclusive");
        }
    }
}

TEST_CASE("A replay rejects a dropped connection or a changed lock", "[diagnose_opens][852]") {
    Fixture f(1);
    auto d = f.check();
    REQUIRE(d.witness);
    auto proof = *d.witness;
    proof.paths.back().wires.clear();
    CHECK_FALSE(replay_open(f.b, f.r, f.opt, proof));
    proof = *d.witness;
    proof.paths.pop_back();
    CHECK_FALSE(replay_open(f.b, f.r, f.opt, proof));
    proof = *d.witness;
    proof.paths.front().wires.clear();
    CHECK_FALSE(replay_open(f.b, f.r, f.opt, proof));
    f.opt.protected_nets = {"FIRST"};
    CHECK_FALSE(replay_open(f.b, f.r, f.opt, *d.witness));
}


TEST_CASE("Joint repair can install an incumbent before the open", "[diagnose_opens][852]") {
    Fixture f;
    f.b.boundaries = {{{1250,0},{4750,0},{4750,6000},{1250,6000}}};
    f.add("BENT", {2000,1500}, {2500,5500}, true);
    f.r.nets[1].wires.front().pts = {{2000,1500},{2000,500},{2500,500},{2500,5500}};
    auto d = f.check();
    REQUIRE(d.witness);
    CHECK(d.classification == "joint");
    CHECK(d.probes.back().order == std::vector<int>{1, 0});
}

TEST_CASE("Each witness closes exactly one specified gap", "[diagnose_opens][852]") {
    Fixture f;
    f.b.pads.push_back({"C", "1", 0, {1500,5000}, {{0, Shape::circle({1500,5000}, 125)}}});
    f.b.nets[0].pads.push_back(2);
    f.r.set_net_counts(0, 2, 0, 0);
    auto reports = diagnose_opens(f.b, f.r, f.opt);
    REQUIRE(reports.size() == 2);
    CHECK(reports[0].from != reports[1].from);
    for (const auto& d : reports) {
        REQUIRE(d.witness);
        auto copy = replay_open(f.b, f.r, f.opt, *d.witness);
        REQUIRE(copy);
        CHECK(copy->connections_routed == 1);
        CHECK_FALSE(copper_connected(f.b, *copy, 0));
        CHECK(verify_routes(f.b, *copy, f.opt).empty());
        auto wrong = *d.witness;
        wrong.from = wrong.to;
        CHECK_FALSE(replay_open(f.b, f.r, f.opt, wrong));
    }
    f.b.pads[2].pos = {3000,3000};
    f.b.pads[2].copper[0].shape = Shape::circle(f.b.pads[2].pos, 125);
    auto extra = diagnose_opens(f.b, f.r, f.opt);
    CHECK_FALSE(extra.front().witness);
    CHECK(extra.front().reason == "path_failed_replay");
}

TEST_CASE("Through vias and kept copper participate in board probes", "[diagnose_opens][852]") {
    Fixture f;
    f.b.layers.push_back({"B.Cu"});
    f.b.vias.push_back({"via", 300, 100});
    f.b.nets[0].via = 0;
    f.b.pads[1].copper[0].layer = 1;
    f.b.nets.emplace_back().name = "FIXED";
    f.r.nets.emplace_back();
    f.b.fixed_vias.push_back({1, 0, {500,500}});
    f.b.fixed_wires.push_back({1, 0, 200, {{500,500}}, true});
    auto d = f.check();
    REQUIRE(d.witness);
    CHECK(d.witness->paths.front().vias.size() == 1);
    CHECK(d.probes[1].removed == std::vector<int>{1});
    auto bad = *d.witness;
    bad.paths.front().vias.front().padstack = -1;
    CHECK_FALSE(replay_open(f.b, f.r, f.opt, bad));
}

TEST_CASE("Unknown endpoints and unsupported geometry keep a report", "[diagnose_opens][852]") {
    Fixture f;
    f.opt.protected_nets = {"OPEN"};
    CHECK(f.check().reason == "locked_target");
    f.opt.protected_nets.clear();
    f.b.pads[1].pos = f.b.pads[0].pos;
    f.b.pads[1].copper = f.b.pads[0].copper;
    CHECK(f.check().reason == "no_distinct_pad_groups");
}

TEST_CASE("An exhausted control keeps a verified zero-lift witness", "[diagnose_opens][852]") {
    Fixture f;
    const auto d = f.check({20000, 1});
    REQUIRE(d.witness);
    CHECK(d.classification == "budget_only");
    CHECK(d.reason.empty());
    CHECK(d.searches == 1);
    REQUIRE(d.probes.size() == 2);
    CHECK(d.probes.back().outcome == "inconclusive");
    const auto none = f.check({0, 32});
    CHECK(none.classification == "inconclusive");
    CHECK(none.reason == "budget_exhausted");
    CHECK(none.probes.size() == 1);
    CHECK(none.searches == 0);
}

TEST_CASE("An inaccessible terminal does not prove an enclosure", "[diagnose_opens][852]") {
    Fixture f;
    f.b.layers.push_back({"PWR", true});
    for (int index : {0, 1}) {
        f.b.pads[index].copper.front().layer = 1;
        const auto d = f.check();
        CHECK_FALSE(d.witness);
        CHECK(d.reason == "no_terminal_layer");
        CHECK(d.classification == "inconclusive");
        CHECK(d.probes.front().outcome == "inconclusive");
        f.b.pads[index].copper.front().layer = 0;
    }
    f.r.nets.clear();
    CHECK_THROWS_AS(diagnose_opens(f.b, f.r, f.opt), std::invalid_argument);
}

TEST_CASE("Equal pad groups use the lowest board pad index", "[diagnose_opens][852]") {
    Fixture f;
    std::reverse(f.b.nets[0].pads.begin(), f.b.nets[0].pads.end());
    const auto d = f.check();
    CHECK(d.to == 0);
    CHECK(d.from == 1);
}

TEST_CASE("A stopped router can leave a budget-only open", "[diagnose_opens][852]") {
    Fixture f;
    // The router checks the budget between nets. Let one net finish.
    f.add("OTHER", {1500,1000}, {4500,1000}, false);
    f.opt.wide_batch = false;
    f.opt.batch_size = 1;
    f.opt.grid_um = 100;
    f.opt.max_expansions = 1;
    f.opt.threads = 1;
    f.r = route_board(f.b, f.opt);
    REQUIRE(f.r.stopped_early);
    REQUIRE(f.r.connections_routed == 1);
    const auto d = f.check();
    REQUIRE(d.witness);
    CHECK(d.classification == "budget_only");
    CHECK(d.witness->paths.size() == 1);
    CHECK(f.r.stopped_early);
    CHECK(f.r.connections_routed == 1);
}

}  // namespace
