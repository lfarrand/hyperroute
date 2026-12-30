// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/copper_legalize.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <future>
#include <sstream>

namespace {
using namespace kr;
using namespace kr::cuts;

Layout board() {
    Layout l;
    l.outline = {{-2000000, -2000000}, {2000000, -2000000}, {2000000, 2000000}, {-2000000, 2000000}};
    l.min_width = 100000;
    l.clearance = 20000;
    return l;
}
Layout channel(int count) {
    Layout l;
    l.clearance = 100000;
    l.features = {{{0, 0}, 100000, 1, 1}, {{1100000, 0}, 100000, 2, 1}};
    for (int i = 0; i < count; ++i) {
        Nm x = 250000 + i * 200000;
        l.wires.push_back({{{x, -400000}, {x, 0}, {x, 400000}}, 100000, 3 + i, 1});
    }
    return l;
}

TEST_CASE("Direct cut orders rational crossings and counts clearance once per run") {
    auto l = channel(4);
    REQUIRE(audit_cuts(l).overfull.empty());
    l.wires.push_back({{{950000, 1}, {950001, -3}}, 100000, 7, 1});
    std::reverse(l.wires.begin(), l.wires.end());
    auto result = audit_cuts(l);
    REQUIRE(result.overfull.size() == 1);
    auto& c = result.overfull[0];
    CHECK(c.shortfall_nm == 200000);
    CHECK(c.nets == std::vector<int>{3, 4, 5, 6, 7});
    CHECK(c.a == 0);
    CHECK(c.b == 1);
    l.wires[0].net = 6;
    CHECK(audit_cuts(l).overfull.empty());
    l.overrides[{4, 5}] = 100001;
    CHECK(audit_cuts(l).overfull.at(0).shortfall_nm == 1);
    l.features.push_back({{600000, 0}, 10000, 0, 1, Kind::Hole});
    CHECK(audit_cuts(l).overfull.empty());
    l.features.pop_back();
    l.features.back().p.y = 1;
    CHECK(audit_cuts(l).overfull.at(0).shortfall_nm == 1);
    CHECK(audit_cuts(l, Options{900000}).overfull.empty());
    l.features.back().kind = Kind::UnsupportedShape;
    CHECK(audit_cuts(l).status == Status::UnsupportedShape);
}

TEST_CASE("An empty U cancels but a hole inside it prevents cancellation") {
    auto l = channel(4);
    l.wires.push_back(
        {{{510000, -100000}, {510000, 100000}, {580000, 100000}, {580000, -100000}}, 100000, 8, 1});
    CHECK(audit_cuts(l).overfull.empty());
    std::reverse(l.wires.back().path.begin(), l.wires.back().path.end());
    CHECK(audit_cuts(l).overfull.empty());
    l.features.push_back({{540000, 50000}, 1000, 0, 1, Kind::Hole});
    CHECK(audit_cuts(l).overfull.at(0).shortfall_nm == 200000);
    l.wires.back().path = {{550000, -1}, {560000, 0}, {570000, -1}};
    CHECK(audit_cuts(l).overfull.empty());
}

TEST_CASE("Via probe distinguishes a covered diamond from an exhausted search") {
    Layout l;
    l.features = {{{-100000, 0}, 50000, 1, 1},
                  {{0, -100000}, 50000, 2, 1},
                  {{100000, 0}, 50000, 3, 1},
                  {{0, 100000}, 50000, 4, 1},
                  {{0, 0}, 60000, 5, 1, Kind::Via, false, {0, 1, 2, 3}}};
    l.wires = {{{{30000, -10000}, {30000, 10000}}, 20000, 6, 1}};
    auto audit = audit_cuts(l);
    REQUIRE(audit.probes.size() == 1);
    CHECK(audit.probes.front().room == Room::NoRoomVia);
    CHECK(via_room(l, 4, 0).room == Room::Unknown);
    l.features.back().cell.clear();
    CHECK(via_room(l, 4).room == Room::NoRoomVia);
    l.features.back().cell = {3, 2, 1, 0};
    CHECK(via_room(l, 4).room == Room::NoRoomVia);
    l.features.back().radius = 10000;
    auto p = via_room(l, 4);
    CHECK(p.room == Room::Feasible);
    CHECK(p.witness == Point{});
    l.wires.front().path = {{0, 0}, {0, 100000}};
    l.outline = board().outline;
    CHECK(via_room(l, 4).room == Room::Feasible);
    l.features.back().cell = {0, 2, 1, 3};
    CHECK(via_room(l, 4).room == Room::Unknown);
    l.features.back().cell = {0, 1, 3, 7};
    CHECK(via_room(l, 4).room == Room::Unknown);
    CHECK(via_room(l, 77).room == Room::Unknown);
}

TEST_CASE("An isthmus bounds only unbridged obligations on its cut") {
    auto l = board();
    l.outline = {{-2000000, -1000000}, {-300000, -1000000}, {-300000, -100000}, {300000, -100000},
                 {300000, -1000000},   {2000000, -1000000}, {2000000, 1000000}, {300000, 1000000},
                 {300000, 100000},     {-300000, 100000},   {-300000, 1000000}, {-2000000, 1000000}};
    for (int i = 1; i <= 2; ++i)
        for (int s : {-1, 1}) l.features.push_back({{s * 1000000, (i - 1) * 500000}, 80000, i, 1});
    Options opt;
    opt.partitions = {{{0, 0}, {0, 1}, "neck"}};
    auto c = audit_cuts(l, opt).tightest.value();
    CHECK(c.bound == Bound::ExactIntervals);
    CHECK(c.slack == -1);
    auto sampled = audit_cuts(l).tightest.value();
    CHECK(sampled.bound == Bound::Advisory);
    CHECK(sampled.slack == -1);
    CHECK(c.obligated == std::vector<int>{1, 2});
    l.layers = 3;
    for (auto& f : l.features) f.layers = 3;
    c = audit_cuts(l, opt).tightest.value();
    CHECK(c.capacity.at(2) == 1);
    CHECK(c.slack == 0);
    l.wires.push_back({{{-1000000, 0}, {1000000, 0}}, 100000, 1, 2});
    CHECK(audit_cuts(l, opt).tightest.value().obligated == std::vector<int>{2});
    l.features.push_back({{0, 0}, 10000, 2, 1});
    opt.sample_board = false;
    CHECK_FALSE(audit_cuts(l, opt).tightest);
    l.features.pop_back();
    l.features.push_back({{0, 0}, 60000, 0, 1, Kind::Hole});
    CHECK(audit_cuts(l, opt).tightest.value().capacity.at(1) == 0);
    l.outline = board().outline;
    opt.partitions = {{{0, 0}, {1, 1}, "diagonal"}};
    CHECK(audit_cuts(l, opt).tightest.value().bound == Bound::Advisory);
    opt.partitions[0].b = {1, 2};
    CHECK(audit_cuts(l, opt).status == Status::InvalidInput);
}

Layout ladder() {
    auto l = board();
    l.features = {{{-1200000, 0}, 120000, 40, 1}, {{1200000, 0}, 120000, 0, 1, Kind::Hole}};
    for (int i = 0; i < 12; ++i) {
        Nm x = i * 100000 - 550000;
        l.wires.push_back({{{x, -800000}, {x, 800000}}, 100000, i + 1, 1});
    }
    return l;
}
TEST_CASE("A coupled 12-track ladder needs more than a single local projection") {
    auto l = ladder();
    REQUIRE(copper_violations(l) == 11);
    auto shove = l;
    for (auto& p : shove.wires[5].path) p.x += 20000;
    CHECK(copper_violations(shove) > 0);
    RelaxRescueOptions opt;
    opt.pbd_sweeps = 1;
    opt.trust_radius_nm = 150000;
    auto r = legalize_copper(l, opt);
    REQUIRE(r.telemetry.pbd_residual_pairs > 0);
    REQUIRE(r.telemetry.sqp_residual_pairs == 0);
    REQUIRE(r.certified);
    CHECK(copper_violations(r.layout) == 0);
    CHECK(r.layout.features == l.features);
    CHECK(r.layout.outline == l.outline);
    for (Index i = 0; i < 12; ++i) CHECK(r.layout.wires[i].path != l.wires[i].path);
    std::vector<std::future<CopperLegalization>> jobs;
    for (int i = 0; i < 4; ++i)
        jobs.push_back(std::async(std::launch::async, [&] { return legalize_copper(l, opt); }));
    for (auto& job : jobs) {
        auto parallel = job.get();
        CHECK(parallel.layout == r.layout);
        CHECK(parallel.telemetry.json() == r.telemetry.json());
    }
    CHECK(l == ladder());
    // Common integer golden for every compiler. Equal pitches with two
    // nanometres of snap reserve, no drift of the ladder centre or ends.
    for (Index i = 0; i < 12; ++i) {
        Nm x = (2 * static_cast<Nm>(i) - 11) * 60001;
        CHECK(r.layout.wires[i].path == std::vector<Point>{{x, -800000}, {x, 800000}});
    }
}

TEST_CASE("Subdivision bends a BGA escape between anchored pad centres") {
    auto l = board();
    l.features = {{{-600000, 0}, 90000, 1, 1},
                  {{600000, 0}, 90000, 1, 1},
                  {{0, 150000}, 100000, 2, 1},
                  {{0, -300000}, 100000, 0, 1, Kind::Hole}};
    l.wires = {{{{-600000, 0}, {600000, 0}}, 100000, 1, 1}};
    CHECK_FALSE(legalize_copper(l).certified);
    RelaxRescueOptions opt;
    opt.subdivide_um = 150;
    auto r = legalize_copper(l, opt);
    REQUIRE(r.certified);
    CHECK(r.layout.features == l.features);
    CHECK(r.layout.outline == l.outline);
    CHECK(r.layout.wires.front().path.size() == 9);
    CHECK(r.layout.wires.front().path.at(4).y <= -20000);
    CHECK(copper_connections(r.layout) == 1);
    CHECK(copper_violations(r.layout) == 0);
}

TEST_CASE("Via, track, fixed copper, edge and drill contacts are physical") {
    auto l = board();
    l.features = {{{0, 0}, 50000, 1, 1, Kind::Via, false},
                  {{0, 90000}, 50000, 2, 1, Kind::Via, false},
                  {{1935000, 0}, 70000, 3, 1, Kind::Via, false},
                  {{-500000, 0}, 50000, 0, 1, Kind::Hole}};
    l.wires = {{{{-600000, -90000}, {-400000, -90000}}, 100000, 8, 1},
               {{{0, 0}, {300000, 0}}, 100000, 1, 1},
               {{{1800000, 500000}, {1800000, -500000}}, 100000, 4, 1, true}};
    CHECK_FALSE(legalize_copper(l).certified);
    for (auto& p : l.wires.back().path) p.x = 1750000;
    auto r = legalize_copper(l);
    REQUIRE(r.certified);
    CHECK(r.layout.features[0].p == r.layout.wires[1].path[0]);
    CHECK(r.layout.wires.back() == l.wires.back());
    CHECK(r.layout.features[3] == l.features[3]);
    CHECK(copper_violations(r.layout) == 0);
    l.features[0].p = {2200000, 0};
    CHECK(copper_violations(l) > 0);
    l.outline[0] = l.outline[1];
    CHECK_FALSE(legalize_copper(l).certified);
    l = board();
    std::swap(l.outline[0], l.outline[1]);
    CHECK_FALSE(legalize_copper(l).certified);
    l.layers = 0;
    CHECK(audit_cuts(l).status == Status::InvalidInput);
}

TEST_CASE("Strict pass keeps a clean improvement and rolls back an impossible via") {
    auto l = board();
    l.features = {{{-500000, 0}, 100000, 1, 1}, {{500000, 0}, 100000, 1, 1}};
    RelaxRescueTelemetry stats;
    std::vector<unsigned> ramp;
    auto add = [&](Layout& copy, unsigned pct) {
        ramp.push_back(pct);
        if (pct == 60) copy.wires.push_back({{{-500000, 0}, {500000, 0}}, 100000, 1, 1});
    };
    REQUIRE(run_relax_rescue_pipeline(l, add, stats));
    CHECK(ramp == std::vector<unsigned>{60, 80, 100});
    CHECK(
        stats.json() ==
        R"({"relaxed_routed":1,"pbd_residual_pairs":0,"sqp_residual_pairs":0,"cut_overfull_count":0,"legal_kept":1,"final_routed":1})");
    const Layout before = l;
    auto via = [](Layout& copy, unsigned pct) {
        if (pct == 80) copy.features.push_back({{-500000, 0}, 100000, 2, 1, Kind::Via, true});
    };
    CHECK_FALSE(run_relax_rescue_pipeline(l, via, stats));
    CHECK(l == before);
    auto conflict = [](Layout& copy, unsigned pct) {
        if (pct != 60) copy.features.push_back({{-500000, 0}, 100000, 2, 1, Kind::Via, false});
    };
    RelaxRescueOptions opt;
    opt.pbd_sweeps = opt.sqp_steps = 0;
    CHECK_FALSE(run_relax_rescue_pipeline(l, conflict, stats, opt));
    CHECK(stats.sqp_residual_pairs > 0);
    CHECK(l == before);
    CHECK_FALSE(run_relax_rescue_pipeline(l, [](Layout&, unsigned) {}, stats));
    CHECK_FALSE(run_relax_rescue_pipeline(l, [](Layout& x, unsigned) { x.clearance = 0; }, stats));
    CHECK_FALSE(run_relax_rescue_pipeline(l, [](Layout& x, unsigned) { x.wires.clear(); }, stats));
    CHECK_FALSE(run_relax_rescue_pipeline(l, {}, stats));
}

TEST_CASE("A cut veto removes relaxed branches and gives strict routing a clean copy") {
    auto l = channel(5);
    l.outline = board().outline;
    auto r = legalize_copper(l);
    CHECK_FALSE(r.certified);
    CHECK(r.telemetry.cut_overfull_count == 1);
    l.features.push_back({{-500000, 0}, 100000, 1, 1});
    auto wires = l.wires;
    l.wires.clear();
    RelaxRescueTelemetry stats;
    auto retry = [&](Layout& copy, unsigned pct) {
        if (pct == 60) copy.wires = wires;
        if (pct == 100) {
            REQUIRE(copy.wires.empty());
            copy.wires.push_back({{{-500000, 0}, {0, 0}}, 100000, 1, 1});
        }
    };
    REQUIRE(run_relax_rescue_pipeline(l, retry, stats));
    CHECK(stats.final_routed == 1);
    CHECK(stats.cut_overfull_count == 1);
    l.wires[0].path.insert(l.wires[0].path.begin() + 1, {-250000, 300000});
    CHECK(run_relax_rescue_pipeline(
        l,
        [](Layout& x, unsigned pct) {
            if (pct == 100) x.wires[0].path.erase(x.wires[0].path.begin() + 1);
        },
        stats));
}
} // namespace

namespace {
TEST_CASE("PIC programmer routed demo has no false via-pair pinch") {
    // Read the repository's own rules board locally. Use both copper layers,
    // every routed segment and every through via. No copied fixture.
    auto root = std::filesystem::path(__FILE__).parent_path().parent_path();
    std::ifstream pcb(root / "rules" / "pic_programmer-rules.kicad_pcb");
    REQUIRE(pcb.good());
    std::map<std::string, int> nets;
    Layout l;
    l.layers = 3;
    l.clearance = 250000;
    auto nm = [](double mm) { return std::llround(mm * 1000000.); };
    std::string line;
    while (std::getline(pcb, line)) {
        bool via = line.starts_with("\t(via");
        if (!via && !line.starts_with("\t(segment")) continue;
        Point start{}, end{};
        Nm width = 0;
        Mask layer = 0;
        int net = 0;
        while (std::getline(pcb, line) && !line.starts_with("\t)")) {
            std::istringstream values(line);
            std::string key;
            values >> key;
            if (key == "(at" || key == "(start" || key == "(end") {
                double x = 0, y = 0;
                values >> x >> y;
                (key == "(end" ? end : start) = Point{nm(x), nm(y)};
            } else if (key == "(size" || key == "(width") {
                double w = 0;
                values >> w;
                width = nm(w);
            } else if (key == "(layer")
                layer = line.find("F.Cu") != std::string::npos ? 1 : 2;
            else if (key == "(net")
                net = nets.emplace(line, static_cast<int>(nets.size() + 1)).first->second;
        }
        REQUIRE(net > 0);
        if (via)
            l.features.push_back({start, width / 2, net, 3, Kind::Via});
        else
            l.wires.push_back({{start, end}, width, net, layer});
    }
    CHECK(l.wires.size() == 370);
    CHECK(l.features.size() == 6);
    auto result = audit_cuts(l, Options{100000000});
    REQUIRE(result.status == Status::Ok);
    CHECK(result.overfull.empty());
}

TEST_CASE("Reject malformed models and guard one-nanometre boundaries") {
    auto l = board();
    l.features = {{{0, 0}, 1, 0, 1, Kind::Hole}};
    l.wires = {{{{-300000, 70001}, {300000, 70001}}, 100001, 1, 1}};
    CHECK(copper_violations(l) == 1);
    for (auto& p : l.wires[0].path) ++p.y;
    CHECK(copper_violations(l) == 0);
    l.wires.front().layer = 3;
    CHECK(audit_cuts(l).status == Status::InvalidInput);
    l.wires.clear();
    l.features.front().p.x = 1000000001;
    CHECK(audit_cuts(l).status == Status::InvalidInput);
    l.overrides[{2, 1}] = 1;
    CHECK(audit_cuts(l).status == Status::InvalidInput);
}
} // namespace

namespace {
TEST_CASE("Long diagonal cuts use exact ordering even at the coordinate limits") {
    Layout l;
    l.features = {{{-1000000000, -1000000000}, 900000000, 1, 1}, {{1000000000, 1000000000}, 900000000, 2, 1}};
    l.wires = {{{{0, -999999999}, {0, 1000000000}}, 600000000, 4, 1},
               {{{-1, -1000000000}, {0, 1000000000}}, 600000000, 3, 1}};
    auto result = audit_cuts(l, Options{2000000000});
    REQUIRE(result.overfull.size() == 1);
    CHECK(result.overfull[0].shortfall_nm == 171572876);
    CHECK(result.overfull[0].nets == std::vector<int>{3, 4});
    l.wires[1].path = l.wires[0].path;
    CHECK(audit_cuts(l, Options{2000000000}).overfull.at(0).nets == std::vector<int>{4, 3});
    l.outline = {{-1000000000, -1000000000},
                 {1000000000, -1000000000},
                 {1000000000, 1000000000},
                 {-1000000000, 1000000000}};
    Options opt;
    opt.partitions = {{{-1000000000, 1000000000}, {1000000000, -1000000000}, "full diagonal"}};
    opt.sample_board = false;
    l.features[1].net = l.features[0].net;
    l.features.push_back({{0, 0}, 50000, 0, 1, Kind::Hole});
    CHECK(audit_cuts(l, opt).tightest.value().bound == Bound::Advisory);
    opt.partitions.front() = {{1000000000, 1000000000}, {999999999, 999999999}, "corner"};
    CHECK(audit_cuts(l, opt).status == Status::Ok);
}

TEST_CASE("A longer detour that bridges both terminals removes the obligation") {
    auto l = board();
    l.features = {
        {{-1000000, 0}, 100000, 1, 1}, {{1000000, 0}, 100000, 1, 1}, {{0, 0}, 400000, 0, 1, Kind::Hole}};
    Options opt;
    opt.partitions = {{{0, 0}, {0, 1}, "slot"}};
    opt.sample_board = false;
    REQUIRE(audit_cuts(l, opt).tightest.has_value());
    l.wires = {{{{-1000000, 0}, {-1000000, 800000}, {1000000, 800000}, {1000000, 0}}, 100000, 1, 1}};
    CHECK(copper_violations(l) == 0);
    CHECK_FALSE(audit_cuts(l, opt).tightest);
    CHECK(audit_cuts(l, opt).overfull.empty());
    l.wires[0].path.pop_back();
    CHECK(audit_cuts(l, opt).tightest.has_value());
}

TEST_CASE("Refuse a better score that disconnects an existing pad pair") {
    auto l = board();
    for (int i = 0; i < 3; ++i)
        for (int s : {-1, 1}) l.features.push_back({{s * 500000, i * 400000}, 80000, 1 + i, 1});
    l.wires.push_back({{{-500000, 0}, {500000, 0}}, 100000, 1, 1});
    auto original = l;
    RelaxRescueTelemetry stats;
    auto replace = [](Layout& x, unsigned pct) {
        if (pct != 100) return;
        x.wires.clear();
        for (int i = 1; i <= 2; ++i)
            x.wires.push_back({{{-500000, i * 400000}, {500000, i * 400000}}, 100000, 1 + i, 1});
        REQUIRE(copper_connections(x) == 2);
    };
    CHECK_FALSE(run_relax_rescue_pipeline(l, replace, stats));
    CHECK(l == original);
    RelaxRescueOptions bad;
    bad.trust_radius_nm = 0;
    CHECK_FALSE(run_relax_rescue_pipeline(l, replace, stats, bad));
    CHECK(l == original);
}

TEST_CASE("No legal via cell means no nonlinear sweeps and no live mutation") {
    auto l = board();
    l.min_width = 10000;
    l.clearance = 0;
    l.features = {{{-100000, 0}, 50000, 1, 1},
                  {{0, -100000}, 50000, 2, 1},
                  {{100000, 0}, 50000, 3, 1},
                  {{0, 100000}, 50000, 4, 1}};
    auto original = l;
    auto conflict = [](Layout& x, unsigned pct) {
        if (pct == 60) return;
        x.features.push_back({{0, 0}, 60000, 5, 1, Kind::Via, false, {0, 1, 2, 3}});
        x.wires.push_back({{{30000, -10000}, {30000, 10000}}, 20000, 6, 1});
    };
    RelaxRescueTelemetry stats;
    CHECK_FALSE(run_relax_rescue_pipeline(l, conflict, stats));
    CHECK(stats.cut_overfull_count > 0);
    CHECK(stats.sqp_residual_pairs == stats.pbd_residual_pairs);
    CHECK(l == original);
}

TEST_CASE("Same score may shed a redundant via, never move a fixed wire") {
    auto l = board();
    l.features.push_back({{0, 0}, 100000, 1, 1, Kind::Via, false});
    l.wires.push_back({{{-500000, 0}, {500000, 0}}, 100000, 1, 1, true});
    RelaxRescueTelemetry stats;
    CHECK(run_relax_rescue_pipeline(l, [](Layout& x, unsigned) { x.features.clear(); }, stats));
    CHECK(l.features.empty());
    CHECK_FALSE(
        run_relax_rescue_pipeline(l, [](Layout& x, unsigned) { x.wires.front().path[0].x++; }, stats));
    CHECK(l.wires.front().path[0].x == -500000);
}
} // namespace
