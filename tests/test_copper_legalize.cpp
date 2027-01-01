// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "strict_json.hpp"
#include "fixtures.hpp"
#include "kr/cli.hpp"
#include "kr/copper_legalize.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <utility>

namespace {
using namespace kr;

Board blank(int count) {
    Board b;
    b.layers = {{"F.Cu"}, {"B.Cu"}};
    b.boundaries = {{{0, 0}, {6000, 0}, {6000, 6000}, {0, 6000}}};
    b.default_width = 100;
    b.default_clearance = 100;
    b.vias.push_back({"V", 300, 120});
    for (int i = 0; i < count; ++i) {
        Net n;
        n.name = "N" + std::to_string(i);
        n.width = n.clearance = 100;
        n.via = 0;
        b.nets.push_back(n);
    }
    return b;
}

void pad(Board& b, int net, Vec2 p, double radius = 90) {
    int id = static_cast<int>(b.pads.size());
    if (net >= 0) b.nets[net].pads.push_back(id);
    b.pads.push_back({"U1", std::to_string(id), net, p, {{0, Shape::circle(p, radius)}}});
}

std::string session(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "test", "test.dsn");
    return os.str();
}

TEST_CASE("Only a completed layout audit reports a cut count", "[copper_legalize]") {
    cuts::Layout layout;
    layout.outline = {{-1000000, -1000000}, {1000000, -1000000}, {1000000, 1000000}, {-1000000, 1000000}};
    layout.clearance = 100000;
    layout.features = {{{0, 0}, 100000, 1, 1}, {{450000, 0}, 100000, 2, 1}};
    auto result = legalize_copper(layout);
    REQUIRE(result.audit.status == cuts::Status::Ok);
    CHECK(result.telemetry.cut_overfull_count == 0);
    CHECK(result.telemetry.json().find("\"cut_overfull_count\":0,") != std::string::npos);

    // The gap is 250 um. The wire and both clearances need 300 um.
    layout.wires.push_back({{{225000, -400000}, {225000, 400000}}, 100000, 3, 1});
    result = legalize_copper(layout);
    REQUIRE(result.audit.overfull.size() == 1);
    CHECK_FALSE(result.audit.overfull.front().immutable);
    layout.wires.front().fixed = true;
    const auto fixed = legalize_copper(layout);
    REQUIRE(fixed.audit.overfull.size() == 1);
    CHECK(fixed.audit.overfull.front().immutable);
    CHECK_FALSE(fixed.certified);
    CHECK(fixed.layout == layout);
    CHECK(result.telemetry.cut_overfull_count == 1);
    CHECK(result.telemetry.json().find("\"cut_overfull_count\":1,") != std::string::npos);

    layout.features.front().kind = cuts::Kind::UnsupportedShape;
    result = legalize_copper(layout);
    REQUIRE(result.audit.status == cuts::Status::UnsupportedShape);
    CHECK_FALSE(result.telemetry.cut_overfull_count.has_value());
    CHECK(result.telemetry.json().find("\"cut_overfull_count\":null,") != std::string::npos);
}

TEST_CASE("Board pre-check distinguishes a fixed crossing from a movable one", "[copper_legalize]") {
    auto b = blank(1);
    pad(b, -1, {2775, 3000}, 100);
    pad(b, -1, {3225, 3000}, 100);
    RouteResult r;
    r.nets.resize(1);
    r.nets[0].wires.push_back({0, 100, {{3000, 2700}, {3000, 3300}}});
    const auto original = session(b, r);
    RouterOptions opt;
    opt.protected_nets = {"N0"};
    RelaxRescueTelemetry stats;
    RelaxRescueOptions solve;
    REQUIRE_FALSE(verify_routes(b, r, opt).empty());

    SECTION("Reject the immutable pinch before either solver runs") {
        CHECK_FALSE(legalize_copper(b, r, opt, stats, solve));
        CHECK(stats.cut_overfull_count == 1);
        CHECK(stats.pbd_residual_pairs == 0);
        CHECK(stats.sqp_residual_pairs == 0);
        CHECK(session(b, r) == original);
    }
    SECTION("The verifier accepts a shortfall within its tolerance") {
        b.pads.clear();
        pad(b, -1, {2750, 3000}, 100);
        pad(b, -1, {3250, 3000}, 100);
        opt.clearance_margin_um = opt.routed_margin_um = 0;
        r.nets[0].wires[0].width = 100.001;
        const auto before = session(b, r);
        REQUIRE(verify_routes(b, r, opt).empty());
        CHECK(legalize_copper(b, r, opt, stats, solve));
        CHECK(stats.cut_overfull_count == 1);
        CHECK(session(b, r) == before);
    }
    SECTION("A fixed pad pair cannot freeze a movable wire") {
        opt.protected_nets.clear();
        CHECK_FALSE(legalize_copper(b, r, opt, stats, solve));
        CHECK(stats.cut_overfull_count == 1);
        CHECK(stats.pbd_residual_pairs > 0);
        CHECK(session(b, r) == original);
    }
    SECTION("The CLI sample and partition settings do not control the solver") {
        solve.cuts.partitions.push_back({{1, 1}, {1, 1}, "invalid report partition"});
        CHECK_FALSE(legalize_copper(b, r, opt, stats, solve));
        CHECK(stats.cut_overfull_count == 1);
        CHECK(stats.pbd_residual_pairs == 0);
    }
    SECTION("Fixed copper that the trial removes cannot block a cut") {
        b.fixed_vias.push_back({0, 0, {3000, 3000}});
        r.fixed_via_removed = {1};
        CHECK_FALSE(legalize_copper(b, r, opt, stats, solve));
        CHECK(stats.cut_overfull_count == 1);
        CHECK(stats.pbd_residual_pairs == 0);
    }
    SECTION("A small gap limit produces a measured zero") {
        solve.cuts.max_gap_nm = 249999;
        CHECK_FALSE(legalize_copper(b, r, opt, stats, solve));
        CHECK(stats.cut_overfull_count == 0);
        CHECK(stats.sqp_residual_pairs > 0);
    }
    SECTION("Skipped shapes cannot supply a veto or a count") {
        auto shape = Shape::circle({4500, 4500}, 100);
        shape.holes.push_back(Shape::circle({4500, 4500}, 10));
        b.pads[0].copper.push_back({1, shape});
        stats.cut_overfull_count = 8;
        CHECK_FALSE(legalize_copper(b, r, opt, stats, solve));
        CHECK_FALSE(stats.cut_overfull_count.has_value());
        CHECK(stats.sqp_residual_pairs > 0);
        CHECK(session(b, r) == original);
    }
    SECTION("A bounded check never reports a partial count") {
        b.fixed_wires.push_back({0, 0, 100, {{3000, 1700}, {3000, 2700}}, true});
        r.fixed_wire_removed = {1};
        r.fixed_wire_kept_parts.push_back({0, {0, 0, 100, {{3000, 2200}, {3000, 2700}}, true}});
        const auto before = session(b, r);
        bool complete = false;
        for (std::size_t budget = 0; budget <= 128; ++budget) {
            CAPTURE(budget);
            solve.cut_work_limit = budget;
            stats = {};
            CHECK_FALSE(legalize_copper(b, r, opt, stats, solve));
            CHECK(session(b, r) == before);
            if (stats.cut_overfull_count) {
                CHECK(stats.cut_overfull_count == 1);
                CHECK(stats.sqp_residual_pairs == 0);
                complete = true;
            } else {
                CHECK_FALSE(complete);
                CHECK(stats.sqp_residual_pairs > 0);
            }
        }
        CHECK(complete);
    }
    SECTION("A one-shot cancellation during the audit leaves the trial untouched") {
        int calls = 0;
        opt.cancel = [&] { return ++calls == 2; };
        CHECK_FALSE(legalize_copper(b, r, opt, stats, solve));
        CHECK_FALSE(stats.cut_overfull_count.has_value());
        CHECK(stats.pbd_residual_pairs == 0);
        CHECK(session(b, r) == original);
    }
}

TEST_CASE("A fixed via has no room between four pads", "[copper_legalize]") {
    auto b = blank(2);
    for (int d : {-230, 230}) {
        pad(b, -1, {3000. + d, 3000}, 100);
        pad(b, -1, {3000, 3000. + d}, 100);
    }
    RouteResult r;
    r.nets.resize(2);
    r.nets[0].vias.push_back({0, {3000, 3000}});
    r.nets[1].wires.push_back({0, 100, {{3120, 2950}, {3120, 3050}}});
    RouterOptions opt;
    opt.protected_nets = {"N0"};
    const auto original = session(b, r);
    REQUIRE(cuts::audit_json(b, r, opt).find("\"no_room\"") != std::string::npos);
    RelaxRescueTelemetry stats;
    RelaxRescueOptions solve;
    SECTION("A movable wire does not supply the proof") {
        CHECK_FALSE(legalize_copper(b, r, opt, stats, solve));
        CHECK(stats.pbd_residual_pairs == 0);
    }
    SECTION("An unknown cell does not block the solver") {
        solve.cuts.probe_boxes = 0;
        CHECK_FALSE(legalize_copper(b, r, opt, stats, solve));
        CHECK(stats.pbd_residual_pairs > 0);
    }
    CHECK(stats.cut_overfull_count > 0);
    CHECK(session(b, r) == original);
}

TEST_CASE("A movable via can widen a Board cut", "[copper_legalize]") {
    auto b = blank(2);
    pad(b, -1, {2700, 3000}, 100);
    RouteResult r;
    r.nets.resize(2);
    r.nets[0].wires.push_back({0, 100, {{2970, 2000}, {2970, 4000}}});
    r.nets[1].vias.push_back({0, {3220, 3000}});
    RouterOptions opt;
    opt.protected_nets = {"N0"};
    RelaxRescueTelemetry stats;
    REQUIRE_FALSE(verify_routes(b, r, opt).empty());
    RelaxRescueOptions solve;
    solve.trust_radius_nm = 150000;
    REQUIRE(legalize_copper(b, r, opt, stats, solve));
    CHECK(stats.cut_overfull_count == 1);
    CHECK(r.nets[1].vias.front().pos.x > 3220);
    CHECK(verify_routes(b, r, opt).empty());
}

TEST_CASE("SQP moves all twelve tracks inside the original trust box", "[copper_legalize]") {
    Board b = blank(12);
    RouteResult r;
    r.nets.resize(12);
    for (int i = 0; i < 12; ++i) {
        const double x = 1800 + 190 * i;
        const double end = x + (i - 5.5) * 30;
        pad(b, i, {end, 1000}, 30);
        pad(b, i, {end, 5000}, 30);
        auto& n = r.nets[i];
        n.connections = n.connections_routed = 1;
        n.wires.push_back({0, 100, {{end, 1000}, {x, 2000}, {x, 4000}, {end, 5000}}});
    }
    RouterOptions opt;
    const auto original = session(b, r);
    auto shove = r;
    for (auto& p : shove.nets[5].wires[0].pts) p.x += 12;
    REQUIRE_FALSE(verify_routes(b, shove, opt).empty());
    RelaxRescueOptions solve;
    solve.sqp_steps = 0;
    RelaxRescueTelemetry stats;
    CHECK_FALSE(legalize_copper(b, r, opt, stats, solve));
    CHECK(stats.pbd_residual_pairs > 0);
    CHECK(session(b, r) == original);
    solve.sqp_steps = 12;
    solve.trust_radius_nm = 90000;
    stats = {};
    stats.cut_overfull_count = 1;
    REQUIRE(legalize_copper(b, r, opt, stats, solve));
    CHECK(stats.cut_overfull_count == 0);
    CHECK(stats.pbd_residual_pairs > 0);
    CHECK(stats.sqp_residual_pairs == 0);
    CHECK(verify_routes(b, r, opt).empty());
    for (int i = 0; i < 12; ++i) CHECK(krtest::copper_connected(b, r, i));
}

TEST_CASE("A BGA escape bends between fixed pads and a drill", "[copper_legalize]") {
    auto b = blank(1);
    pad(b, 0, {1200, 3000});
    pad(b, 0, {4800, 3000});
    pad(b, -1, {3000, 3230}, 100);
    PadClearance hole;
    hole.holes.push_back(Shape::circle({3000, 2500}, 80));
    b.pad_clearances.push_back(hole);
    b.fixed_wires.push_back({-1, 0, 100, {{1400, 3600}, {4500, 3600}}, true});
    RouteResult r;
    r.nets.resize(1);
    r.connections = r.nets[0].connections = 1;
    RouterOptions opt;
    RelaxRescueOptions solve;
    solve.subdivide_um = 300;
    SECTION("The two fixed endpoints need an interior point") {
        r.nets[0].wires.push_back({0, 100, {{1200, 3000}, {4800, 3000}}});
        r.connections_routed = r.nets[0].connections_routed = 1;
        RelaxRescueTelemetry stats;
        REQUIRE_FALSE(verify_routes(b, r, opt).empty());
        CHECK_FALSE(legalize_copper(b, r, opt, stats));
        REQUIRE(legalize_copper(b, r, opt, stats, solve));
        CHECK(r.nets[0].wires[0].pts.size() == 13);
        CHECK(r.nets[0].wires[0].pts[6].y < 3000);
        CHECK(b.pad_clearances[0].holes[0].a.y == 2500);
        CHECK(b.pads[2].pos.y == 3230);
        CHECK(b.boundaries[0][0].y == 0);
        CHECK(b.fixed_wires[0].pts[0].y == 3600);
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(krtest::copper_connected(b, r, 0));
    }
    SECTION("A complete planar audit supplies a measured count in the rescue phase") {
        b.fixed_wires.clear();
        relax_rescue(b, r, opt, solve);
        REQUIRE(r.connections_routed == 1);
        CHECK(r.phases.back().relax_rescue->cut_overfull_count == 0);
        CHECK(verify_routes(b, r, opt).empty());
        CHECK(krtest::copper_connected(b, r, 0));
    }
    SECTION("Use the same rescue at one and four threads") {
        std::string text, report;
        for (int threads : {1, 4}) {
            auto trial = r;
            opt.threads = threads;
            relax_rescue(b, trial, opt, solve);
            REQUIRE(trial.connections_routed == 1);
            CHECK(verify_routes(b, trial, opt).empty());
            CHECK(krtest::copper_connected(b, trial, 0));
            auto& stats = trial.phases.back().relax_rescue.value();
            CHECK_FALSE(stats.cut_overfull_count.has_value());
            CHECK(stats.relaxed_routed == 1);
            CHECK(stats.legal_kept == 1);
            CHECK(stats.final_routed == 1);
            if (threads == 1) {
                text = session(b, trial);
                report = stats.json();
            } else {
                CHECK(session(b, trial) == text);
                CHECK(stats.json() == report);
            }
        }
    }
    SECTION("A strict retry keeps the original trees") {
        for (int y : {2770, 3230}) {
            Keepout wall;
            wall.shape = Shape::rect(2850, y < 3000 ? 0 : 3130, 3150, y < 3000 ? 2870 : 6000);
            b.keepouts.push_back(wall);
        }
        b.layers.resize(1);
        b.nets[0].via = -1;
        const auto original = session(b, r);
        relax_rescue(b, r, opt, solve);
        auto& stats = r.phases.back().relax_rescue.value();
        CHECK(stats.relaxed_routed > 0);
        CHECK(stats.final_routed == 0);
        CHECK(session(b, r) == original);
        CHECK(verify_routes(b, r, opt).empty());
        CHECK_FALSE(krtest::copper_connected(b, r, 0));
    }
}

TEST_CASE("A via cannot leave its trust box to resolve a drill conflict", "[copper_legalize]") {
    auto b = blank(2);
    RouteResult r;
    r.nets.resize(2);
    r.nets[0].vias.push_back({0, {3000, 3000}});
    r.nets[1].vias.push_back({0, {3210, 3000}});
    r.nets[0].wires.push_back({1, 100, {{3000, 3000}, {2000, 3000}}});
    b.fixed_vias.push_back({0, 0, {2250, 3000}});
    const auto original = session(b, r);
    RelaxRescueTelemetry stats;
    RelaxRescueOptions solve;
    solve.trust_radius_nm = 50000;
    RouterOptions opt;
    REQUIRE_FALSE(verify_routes(b, r, opt).empty());
    CHECK_FALSE(legalize_copper(b, r, opt, stats, solve));
    CHECK(stats.sqp_residual_pairs > 0);
    CHECK(session(b, r) == original);
    solve.trust_radius_nm = 150000;
    REQUIRE(legalize_copper(b, r, opt, stats, solve));
    CHECK(r.nets[0].vias[0].pos.x == r.nets[0].wires[0].pts[0].x);
    CHECK(verify_routes(b, r, opt).empty());
    CHECK(krtest::copper_connected(b, r, 0, true));
    CHECK(krtest::copper_connected(b, r, 1, true));
    solve.trust_radius_nm = 0;
    CHECK_FALSE(legalize_copper(b, r, opt, stats, solve));
    r.nets[0].vias[0].padstack = -1;
    CHECK_FALSE(legalize_copper(b, r, opt, stats));
}

TEST_CASE("Keep the clean branch when a second branch cannot fit", "[copper_legalize]") {
    Board b = blank(1);
    b.layers.resize(1);
    b.nets[0].via = -1;
    b.vias.clear();
    pad(b, 0, {1200, 3000});
    pad(b, 0, {2000, 3000});
    pad(b, 0, {4800, 3000});
    for (int y : {0, 3130}) {
        Keepout wall;
        wall.shape = Shape::rect(2850, y, 3150, y ? 6000 : 2870);
        b.keepouts.push_back(wall);
    }
    RouteResult r;
    r.nets.resize(1);
    r.nets[0].connections = r.connections = 2;
    RouterOptions opt;
    relax_rescue(b, r, opt);
    REQUIRE(r.phases.back().relax_rescue->relaxed_routed == 2);
    CHECK(r.phases.back().relax_rescue->legal_kept == 1);
    CHECK(r.connections_routed == 1);
    CHECK(r.nets[0].wires.size() == 1);
    CHECK(verify_routes(b, r, opt).empty());
    CHECK_FALSE(krtest::copper_connected(b, r, 0));
    std::string reference;
    for (int threads : {1, 4}) {
        opt.threads = threads;
        auto routed = route_board(b, opt);
        const auto before = session(b, routed);
        relax_rescue(b, routed, opt);
        CHECK(session(b, routed) == before);
        CHECK(verify_routes(b, routed, opt).empty());
        CHECK_FALSE(krtest::copper_connected(b, routed, 0));
        if (threads == 1) reference = session(b, routed);
        else CHECK(session(b, routed) == reference);
    }
}

TEST_CASE("A single cancel request stops rescue before it can publish a branch", "[copper_legalize][rescue_stop]") {
    auto b = blank(1);
    pad(b, 0, {1200, 3000});
    pad(b, 0, {4800, 3000});
    RouteResult open;
    open.nets.resize(1);
    open.connections = open.nets[0].connections = 1;
    const auto before = session(b, open);
    RouterOptions opt;
    opt.cancel_poll_ms = 0;
    // Find all checks up to the first commit. Include the checks in the slot search.
    auto control = open;
    int checks = 0;
    opt.cancel = [&] {
        if (!control.connections_routed) ++checks;
        return false;
    };
    relax_rescue(b, control, opt);
    REQUIRE(control.connections_routed == 1);
    CHECK_FALSE(control.stopped_early);
    REQUIRE(checks > 1);
    for (int at = 1; at <= checks; ++at) {
        CAPTURE(at);
        auto r = open;
        int calls = 0;
        opt.cancel = [&] { return ++calls == at; };
        relax_rescue(b, r, opt);
        CHECK(r.stopped_early);
        CHECK(r.time_limit_phase.empty());
        CHECK(calls == at);
        CHECK(r.phases.back().relax_rescue->final_routed == 0);
        CHECK(session(b, r) == before);
        CHECK(verify_routes(b, r, opt).empty());
        CHECK_FALSE(krtest::copper_connected(b, r, 0));
    }
}

TEST_CASE("A rescue deadline keeps only the verified branch", "[copper_legalize][rescue_stop]") {
    auto b = blank(2);
    RouteResult r;
    r.nets.resize(2);
    r.connections = 2;
    for (int i = 0; i < 2; ++i) {
        const double y = 2000 + 2000 * i;
        pad(b, i, {1200, y});
        pad(b, i, {4800, y});
        r.nets[i].connections = 1;
    }
    RouterOptions opt;
    const auto start = std::chrono::steady_clock::time_point{};
    opt.profile_clock = [&] { return start + std::chrono::seconds(r.connections_routed ? 2 : 0); };
    SECTION("Use the time left from the main route") {
        opt.time_limit_start = start - std::chrono::seconds(2);
        opt.time_limit_s = 3;
    }
    SECTION("Start the budget at rescue entry") { opt.time_limit_s = 1; }
    relax_rescue(b, r, opt);
    CHECK(r.stopped_early);
    CHECK(r.time_limit_phase == "relax rescue");
    CHECK(r.phases.back().relax_rescue->final_routed == 1);
    CHECK(r.connections_routed == 1);
    CHECK(verify_routes(b, r, opt).empty());
    CHECK(krtest::copper_connected(b, r, 0));
    CHECK_FALSE(krtest::copper_connected(b, r, 1));
}

TEST_CASE("A board edge moves only the track", "[copper_legalize]") {
    Board b = blank(1);
    RouteResult r;
    r.nets.resize(1);
    r.nets[0].wires.push_back({0, 100, {{1800, 530}, {3200, 530}}});
    const auto before = session(b, r);
    RouterOptions opt;
    RelaxRescueTelemetry stats;
    opt.protected_nets = {"N0"};
    CHECK_FALSE(legalize_copper(b, r, opt, stats));
    CHECK(session(b, r) == before);
    opt.protected_nets.clear();
    REQUIRE(legalize_copper(b, r, opt, stats));
    CHECK(r.nets[0].wires[0].pts[0].y >= 560);
    CHECK(verify_routes(b, r, opt).empty());
    CHECK(krtest::copper_connected(b, r, 0));
}

TEST_CASE("The CLI reports a cancel request at rescue entry", "[copper_legalize][rescue_stop]") {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / ("kr-rescue-stop-" + std::to_string(std::random_device{}()));
    REQUIRE(fs::create_directory(dir));
    krtest::BoardSpec spec;
    spec.layers = 1;
    spec.with_via = false;
    spec.extra_structure = "    (keepout \"\" (polygon F.Cu 0 9000 -10 11000 -10 11000 10010 9000 10010))\n";
    spec.comps = {{"TP1", "P1", 3000, 4000}, {"TP1", "P2", 16000, 4000}};
    spec.nets = {{"N", {"P1-1", "P2-1"}}};
    std::ofstream(dir / "test.dsn") << krtest::make_dsn(spec);
    // Write the file when the main router sends its last progress message.
    struct CancelOnDone : std::stringbuf {
        fs::path path;
        int sync() override {
            if (!path.empty() && str().find("\"progress\": \"done\"") != std::string::npos) {
                std::ofstream(path) << "stop\n";
                path.clear();
            }
            return 0;
        }
    };
    std::string previous;
    for (bool enabled : {false, true}) {
        CancelOnDone log;
        log.path = dir / (enabled ? "stop-on" : "stop-off");
        std::ostream err(&log);
        err << std::unitbuf;
        std::ostringstream out;
        std::vector<std::string> args{"--input", (dir / "test.dsn").string(), "--output", (dir / "test.ses").string(),
                                      "--report", (dir / "report.json").string(), "--progress",
                                      "--cancel-file", log.path.string()};
        if (enabled) args.push_back("--relax-rescue");
        REQUIRE(run_cli(args, out, err) == kExitPartial);
        REQUIRE(log.path.empty());
        std::ostringstream report, ses;
        report << std::ifstream(dir / "report.json").rdbuf();
        ses << std::ifstream(dir / "test.ses").rdbuf();
        CHECK(report.str().find(enabled ? "\"stopped_early\": true" : "\"stopped_early\": false") != std::string::npos);
        CHECK(report.str().find("\"time_limit_phase\": null") != std::string::npos);
        REQUIRE_FALSE(ses.str().empty());
        if (enabled) CHECK(ses.str() == previous);
        previous = ses.str();
    }
    fs::remove_all(dir);
}

TEST_CASE("The CLI audit cannot change the Board check on rejected rescue trials", "[copper_legalize]") {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / ("kr-pinch-" + std::to_string(std::random_device{}()));
    REQUIRE(fs::create_directory(dir));
    krtest::BoardSpec spec;
    spec.layers = 1;
    spec.with_via = false;
    spec.h = 4200;
    spec.comps = {{"TP1", "P1", 3000, 2100}, {"TP1", "P2", 16000, 2100},
                  {"TP1", "P3", 10000, 1000}, {"TP1", "P4", 10000, 3200}};
    spec.nets = {{"N", {"P1-1", "P2-1"}}};
    std::ofstream(dir / "test.dsn") << krtest::make_dsn(spec);
    std::string baseline;
    for (bool audit : {false, true}) {
        std::vector<std::string> args{"--input", (dir / "test.dsn").string(), "--output", (dir / "test.ses").string(),
                                      "--report", (dir / "report.json").string(), "--relax-rescue",
                                      "--legalize-subdivide-um", "200"};
        if (audit) args.insert(args.end(), {"--audit-cuts", "--cut-max-gap-mm", "0.1"});
        std::ostringstream out, err;
        REQUIRE(run_cli(args, out, err) == kExitPartial);
        std::ifstream ses(dir / "test.ses", std::ios::binary);
        const std::string bytes(std::istreambuf_iterator<char>{ses}, {});
        REQUIRE_FALSE(bytes.empty());
        if (!audit) baseline = bytes;
        else CHECK(bytes == baseline);
        std::ifstream report(dir / "report.json");
        std::ostringstream text;
        text << report.rdbuf();
        detail::JsonValue root;
        std::string error;
        REQUIRE(detail::StrictJsonParser(text.str()).parse(root, error));
        CHECK(root.obj_val.contains("cut_audit") == audit);
        const auto& phases = root.obj_val.at("phases").arr_val;
        REQUIRE_FALSE(phases.empty());
        for (const auto* fields : {&std::as_const(root).obj_val, &phases.back().obj_val}) {
            const auto& stats = fields->at("relax_rescue").obj_val;
            CHECK(stats.at("cut_overfull_count").int_val == 2);
            CHECK(stats.at("final_routed").int_val == 0);
        }
    }
    fs::remove_all(dir);
}

TEST_CASE("The CLI writes rescue counts only on request", "[copper_legalize]") {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / ("kr-rescue-" + std::to_string(std::random_device{}()));
    REQUIRE(fs::create_directory(dir));
    krtest::BoardSpec spec;
    spec.comps = {{"TP1", "P1", 3000, 4000}, {"TP1", "P2", 16000, 4000}};
    spec.nets = {{"N", {"P1-1", "P2-1"}}};
    std::ofstream(dir / "test.dsn") << krtest::make_dsn(spec);
    std::ostringstream out, err;
    std::vector<std::string> args{"--input", (dir / "test.dsn").string(), "--output", (dir / "test.ses").string(),
                                  "--report", (dir / "report.json").string()};
    std::string baseline;
    for (int i = 0; i < 2; ++i) {
        REQUIRE(run_cli(args, out, err) == kExitOk);
        std::ifstream ses(dir / "test.ses", std::ios::binary);
        const std::string bytes(std::istreambuf_iterator<char>{ses}, {});
        REQUIRE_FALSE(bytes.empty());
        if (!i) baseline = bytes;
        else CHECK(bytes == baseline);
        std::ifstream report(dir / "report.json");
        std::ostringstream text;
        text << report.rdbuf();
        CHECK(text.str().find("\"stopped_early\": false") != std::string::npos);
        CHECK(text.str().find("\"time_limit_phase\": null") != std::string::npos);
        CHECK((text.str().find("\"relax_rescue\"") != std::string::npos) == (i == 1));
        if (!i) args.insert(args.end(), {"--relax-rescue", "--legalize-subdivide-um", "200"});
        detail::JsonValue root;
        std::string error;
        REQUIRE(detail::StrictJsonParser(text.str()).parse(root, error));
        const auto& phases = root.obj_val.at("phases").arr_val;
        REQUIRE_FALSE(phases.empty());
        if (i == 0) {
            CHECK_FALSE(root.obj_val.contains("relax_rescue"));
            for (const auto& phase : phases) CHECK_FALSE(phase.obj_val.contains("relax_rescue"));
        } else {
            // The main route completed this board. Rescue skipped the search.
            const auto& phase = phases.back().obj_val;
            REQUIRE(phase.at("phase").str_val == "relax rescue");
            const auto check_counts = [](const auto& fields) {
                const auto& stats = fields.at("relax_rescue").obj_val;
                CHECK(stats.at("cut_overfull_count").kind == detail::JsonValue::Kind::Null);
                CHECK(stats.at("final_routed").int_val == 1);
            };
            check_counts(root.obj_val);
            check_counts(phase);
        }
    }
    args.push_back("--autoroute");
    CHECK(run_cli(args, out, err) == kExitUsage);
    args.pop_back();
    args.back() = "0.5";
    CHECK(run_cli(args, out, err) == kExitUsage);
    args.pop_back();
    CHECK(run_cli(args, out, err) == kExitUsage);
    fs::remove_all(dir);
}
} // namespace
