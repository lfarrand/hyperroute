// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "net_preview_fixture.hpp"
#include "assisted_fixture.hpp"
#include "kr/audit_report.hpp"
#include "kr/current_sizing.hpp"
#include "kr/fab_weight_mask_rules.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <future>
#include <iomanip>
#include <iostream>
#include <locale>
#include <sstream>

namespace {
using namespace kr;
using namespace kr::net_fixture;
using Status = NetPreviewStatus;
using Catch::Approx;

TEST_CASE("The selected net uses each actual track and barrel", "[item984]") {
    const auto live = source();
    const auto original = input_sha256(live.design->board);
    NetStackupPreview session(live, "VDD");
    auto p = sweep();
    CHECK(session.settings().neck_um == Approx(180));
    SECTION("Via limit") { p.plating_um = 6; }
    SECTION("Heavy foil") { p.copper_oz = 2; }
    SECTION("Larger gap") { p.gap_um = 300; }
    const auto estimate = session.update(live, p, true);
    INFO(estimate.reason);
    REQUIRE(estimate.status == Status::Estimate);
    REQUIRE_FALSE(session.candidate(live));
    const auto result = session.update(live, p, false);
    INFO(result.reason);
    REQUIRE(result.status == Status::Settled);
    REQUIRE(result.reading);
    const auto& r = *result.reading;
    const auto bytes = session.candidate(live);
    REQUIRE(bytes);
    CHECK(session.verifies(board, *bytes, project, ""));
    CHECK_FALSE(session.verifies(board, *bytes + " ", project, ""));
    CHECK_FALSE(session.verifies(board, *bytes, project, " "));
    CHECK(input_sha256(live.design->board) == original);

    const auto pcb = read_kicad_pcb(*bytes);
    const auto rules = parse_kicad_project_rules(project);
    const auto grade = grade_kicad_pcb(pcb, &rules);
    CHECK(grade.drc_violations == 0);
    CHECK(grade.unrouted_connections == 0);
    auto rows = select_fab_weight_mask_rules(pcb, p.fab);
    REQUIRE(audit_weighted_fab_profile(pcb, *lookup_fab_capability_profile(p.fab), rows).hard_limits_passed());
    const auto& stack = pcb.stackup;
    CHECK(stack.board_thickness_um.value() == Approx(620 + 70 * p.copper_oz));
    CHECK(stack.dielectrics.at(0).epsilon_r == p.epsilon_r);
    CHECK(pcb.segments.at(0).width_um == Approx(320));
    CHECK(pcb.segments.at(1).width_um == Approx(200));
    CHECK(pcb.segments.at(2).width_um == Approx(320));

    ImpedanceLayerGeometry geom;
    std::vector<std::string> missing;
    std::string reason;
    REQUIRE(extract_layer_impedance_geometry(stack, "F.Cu", geom, missing, reason));
    const auto z = solve_impedance(geom, 200, p.gap_um);
    REQUIRE(z.ok);
    CHECK(r.z0_ohm == Approx(z.z0_ohm));
    CHECK(r.zdiff_ohm == Approx(*z.z_diff_ohm));
    CHECK(r.neck.find(pcb.segments[1].uuid) != std::string::npos);
    const auto via = via_barrel_ampacity_a(make_via_barrel_spec(stack, "F.Cu", "B.Cu", 300, p.plating_um));
    const auto neck = ampacity_for_layer_a(200, stack, "F.Cu", true);
    const auto wide = ampacity_for_layer_a(320, stack, "F.Cu", true);
    REQUIRE(via.resolved);
    CHECK(r.ampacity_a == Approx(std::min(via.ampacity_a, neck.current_a)));
    CHECK(r.current_limit.starts_with(p.plating_um == 6 ? "Via " : "Neck "));
    CHECK(r.drop_mv == Approx(1000 * p.current_a * (via.barrel_resistance_ohm +
        .004 * neck.resistance_ohm_per_m + .012 * wide.resistance_ohm_per_m)));
    CHECK(r.largest_drop_mv == Approx(8 * p.current_a * wide.resistance_ohm_per_m));
    NetClearance minimum{"VDD", p.gap_um, {}};
    CHECK(complete_clearance(source(*bytes), minimum, false).findings.empty());
    CHECK(r.clearance == minimum.minimum);
    CHECK(r.margin_um() == Approx(400 - p.gap_um));
    CHECK(estimate.reading->clearance == r.clearance);
    CHECK(estimate.reading->drop_mv == r.drop_mv);
}

TEST_CASE("A refused sweep erases the previous candidate", "[item984]") {
    const auto live = source();
    NetStackupPreview session(live, "VDD");
    auto p = sweep();
    REQUIRE(session.update(live, p, false).status == Status::Settled);
    auto expected = Status::Violation;
    SECTION("Cross the foil width boundary") { p.copper_oz = 2; p.neck_um = 150; }
    SECTION("Cross the foil spacing boundary") { p.copper_oz = 2; p.gap_um = 150; }
    SECTION("Negative signed clearance") { p.gap_um = 450; }
    SECTION("Physical short") { p.neck_um = 1050; }
    SECTION("Current exceeds the barrel limit") { p.current_a = 2; }
    SECTION("Unknown weight") { p.copper_oz = 1.4; expected = Status::Unassessed; }
    SECTION("Missing plating") { p.plating_um = 0; expected = Status::MissingMaterial; }
    SECTION("Invalid load") { p.current_a = 0; expected = Status::Unassessed; }
    SECTION("Missing process") { p.fab.clear(); expected = Status::Unassessed; }
    SECTION("Changed revision with identical bytes") {
        const GuiSnapshot changed{43, live.design};
        CHECK_FALSE(session.candidate(changed));
        CHECK_FALSE(session.result(changed).reading);
        CHECK(session.update(changed, p, true).status == Status::StaleRevision);
        CHECK_FALSE(session.candidate(live));
        return;
    }
    SECTION("Changed bytes or rules with the same number") {
        auto copy = std::make_shared<GuiDesign>(*live.design);
        const GuiSnapshot changed{42, copy};
        copy->board += " ";
        CHECK(session.result(changed).status == Status::StaleRevision);
        copy->board = board;
        copy->project = "{}";
        CHECK_FALSE(session.candidate(changed));
        return;
    }
    const auto result = session.update(live, p, false);
    INFO(result.reason);
    CHECK(result.status == expected);
    if (p.gap_um == 450) CHECK(result.reading->margin_um() == Approx(-50));
    CHECK_FALSE(session.candidate(live));
    CHECK(live.design->board == board);
}

TEST_CASE("A sweep cannot repair missing data by assumption", "[item984]") {
    using assisted_fixture::replace;
    std::string bytes = board;
    auto expected = Status::MissingMaterial;
    SECTION("Missing permittivity") { bytes = replace(bytes, "(epsilon_r 4.2)", ""); }
    SECTION("Missing foil") { bytes = replace(bytes, "(thickness 0.035)", ""); }
    SECTION("Missing dielectric") { bytes = replace(bytes, "(material \"FR4\")", ""); }
    SECTION("Unconnected track") {
        bytes = replace(bytes, "(start 8 8)", "(start 9 8)");
        expected = Status::Unassessed;
    }
    SECTION("Locked neck") {
        bytes = replace(bytes, "(width 0.18)", "(locked yes) (width 0.18)");
        expected = Status::Unassessed;
    }
    SECTION("Extra branch") {
        bytes = replace(bytes, "(start 12 8)", "(start 12 8)(end 12 10)(width 0.2)(layer \"B.Cu\")(net \"VDD\"))"
                                             "(segment (start 12 8)");
        expected = Status::Unassessed;
    }
    const auto live = source(bytes);
    NetStackupPreview session(live, "VDD");
    for (bool dragging : {true, false}) {
        CHECK(session.update(live, sweep(), dragging).status == expected);
        CHECK_FALSE(session.result(live).reading);
        CHECK_FALSE(session.candidate(live));
    }
}

TEST_CASE("Custom limits and the rest of the board can block a net edit", "[item984]") {
    auto design = std::make_shared<GuiDesign>(*source().design);
    SECTION("A custom rule protects the net") {
        design->rules = R"((version 1)(rule "rail" (condition "A.NetName == 'VDD'")
                            (constraint track_width (min 0.25mm))))";
    }
    SECTION("A defect on another net") {
        design->board.insert(design->board.rfind(')'),
            R"((segment (start 3 3) (end 5 3) (width 0.05) (layer "F.Cu") (net "SENSE")))");
    }
    const GuiSnapshot live{42, design};
    NetStackupPreview session(live, "VDD");
    const auto result = session.update(live, sweep(), false);
    INFO(result.reason);
    CHECK(result.status == Status::Violation);
    CHECK_FALSE(session.candidate(live));
}

TEST_CASE("Ghost Diff repeats the selected net check at Apply", "[item984]") {
    const auto live = source();
    auto preview = std::make_shared<NetStackupPreview>(live, "VDD");
    REQUIRE(preview->update(live, sweep(), false).status == Status::Settled);
    GhostDesign design{board, assisted_fixture::sheet(false), {}};
    const auto before = design;
    GhostEdit edit{GhostDomain::Copper, design.sha256(), *preview->candidate(live)};
    auto limits = assisted_fixture::project();
    limits.project_json = project;
    limits.paths.clear();
    limits.net_preview = preview;
    ai_provenance::ReviewLedger ledger;
    GhostDiffPreview ghost(design, edit, limits, assisted_fixture::turn(design), ledger);
    REQUIRE(ghost.can_accept());
    SECTION("An estimate supersedes the settled result") { preview->update(live, sweep(), true); }
    SECTION("The project changed") { limits.project_json += " "; }
    SECTION("The plating changed") {
        auto next = sweep();
        next.plating_um = 6;
        REQUIRE(preview->update(live, next, false).status == Status::Settled);
    }
    CHECK_FALSE(ghost.accept(design, limits, "Editor"));
    CHECK(design == before);
}

std::string replay() {
    const auto live = source();
    NetStackupPreview session(live, "VDD");
    std::ostringstream record;
    record.imbue(std::locale::classic());
    record << std::setprecision(17);
    for (int frame = 0; frame < 8; ++frame) {
        auto p = sweep();
        p.neck_um += frame;
        p.plating_um = frame % 2 ? 6 : 20;
        const auto result = session.update(live, p, false);
        if (!result.reading || !session.candidate(live)) throw std::runtime_error(result.reason);
        const auto& r = *result.reading;
        record << *session.candidate(live) << r.z0_ohm << ' ' << r.zdiff_ohm << ' ' << r.drop_mv
               << ' ' << r.ampacity_a << ' ' << r.margin_um() << r.current_limit << r.drop_limit;
    }
    return record.str();
}

TEST_CASE("Three serial and four concurrent previews give the same bytes", "[item984][net-replay]") {
    const auto reference = replay();
    for (int run = 0; run < 3; ++run) {
        CHECK(replay() == reference);
        std::vector<std::future<std::string>> jobs;
        for (int worker = 0; worker < 4; ++worker) jobs.push_back(std::async(std::launch::async, replay));
        for (auto& job : jobs) CHECK(job.get() == reference);
    }
    std::cout << "Item 984 replay SHA-256 " << input_sha256(reference) << '\n';
}

TEST_CASE("Fixed rail drag trace reports frame times", "[item984][net-drag]") {
    using Clock = std::chrono::steady_clock;
    const auto live = source();
    const auto missing = source(assisted_fixture::replace(board, "(epsilon_r 4.2)", ""));
    NetStackupPreview rail(live, "VDD"), incomplete(missing, "VDD");
    std::vector<double> times;
    for (int i = 0; i < 480; ++i) {
        auto p = sweep();
        p.neck_um = 120 + i % 120;
        p.copper_oz = 1 + (i / 60) % 2;
        p.plating_um = i % 2 ? 6 : 20;
        p.dielectric_um += i % 30;
        p.epsilon_r += .01 * (i % 10);
        p.gap_um += i % 25;
        const bool absent = i % 12 == 0;
        const auto start = Clock::now();
        const auto r = absent ? incomplete.update(missing, p, true) : rail.update(live, p, true);
        times.push_back(std::chrono::duration<double, std::milli>(Clock::now() - start).count());
        REQUIRE(r.status == (absent ? Status::MissingMaterial : Status::Estimate));
    }
    std::ranges::sort(times);
    std::cout << "Item 984 rail drag (480 frames, ms) p50 " << times[239] << " p95 " << times[455]
              << " p99 " << times[475] << " max " << times.back() << '\n';
}
} // namespace
