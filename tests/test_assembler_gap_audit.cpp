// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>

#include "kr/assembler_gap_audit.hpp"
#include "kr/assembly_placement_audit.hpp"
#include "kr/placement_io.hpp"
#include "kr/placer.hpp"

using namespace kr;

namespace {

AssemblerProfile example_profile() {
    AssemblerProfile profile;
    profile.assembler = "Example Assembly";
    profile.source = {"package_gap", "https://example.org/assembly", "2026-12-27", "Body edges", false};
    profile.pairs = {{"chip_0402", "chip_0402", 150000, 250000},
                     {"qfn", "chip_0402", 1000000, 1100000},
                     {"chip_0402", "bga", 800000, 900000}};
    return profile;
}

PlacementPart package(std::string ref, std::string name = "Capacitor_SMD:C_0402_1005Metric") {
    PlacementPart p;
    p.reference = ref;
    p.footprint = name;
    const bool bga = name.starts_with("BGA");
    const bool ic = bga || name.starts_with("QFN") || name.starts_with("SOIC");
    p.local_body_um = ic ? Box{-1500, -1500, 1500, 1500} : Box{-500, -250, 500, 250};
    for (int i = 0; i < (ic ? 4 : 2); ++i) {
        PlacementPad pad;
        pad.pad_number = std::to_string(i + 1);
        pad.pad_type = "smd";
        pad.pad_shape = bga ? "circle" : "rect";
        pad.size_um = {300, 400};
        pad.local_position_um = {i % 2 ? 400.0 : -400.0, ic ? (i < 2 ? -400.0 : 400.0) : 0.0};
        p.pads.push_back(pad);
    }
    return p;
}

}  // namespace

TEST_CASE("Assembler package limits distinguish sides from ends at one nanometre", "[assembler_gap]") {
    const auto profile = example_profile();
    for (std::size_t i = 0; i < profile.pairs.size(); ++i) {
        const auto& rule = profile.pairs[i];
        const auto other = package("U2", i == 0 ? "R_0402" : i == 1 ? "QFN-16" : "BGA-16");
        for (bool end : {false, true}) {
            const auto limit = end ? rule.end_gap_nm : rule.side_gap_nm;
            for (int offset : {-1, 0, 1}) {
                CAPTURE(i, end, offset);
                PlacementBoard board;
                auto chip = package("C1");
                const double gap = (limit + offset) / 1000.0;
                if (end) chip.x_um = other.local_body_um.x1 + 500 + gap;
                else chip.y_um = other.local_body_um.y1 + 250 + gap;
                board.parts = {other, chip};
                const auto report = audit_assembler_gaps({}, board, &profile);
                REQUIRE(report.not_assessed.empty());
                REQUIRE(report.counts.size() == 3);
                CHECK(report.counts[i].assessed == 1);
                CHECK(report.counts[(i + 1) % 3].assessed == 0);
                CHECK(report.counts[i].violations == (offset < 0 ? 1u : 0u));
                if (offset >= 0) {
                    CHECK(report.findings.empty());
                    continue;
                }
                REQUIRE(report.findings.size() == 1);
                const auto& f = report.findings.front();
                CHECK(f.first_ref == "C1");
                CHECK(f.second_ref == "U2");
                CHECK(f.first_type == "chip_0402");
                CHECK(f.second_type == assembler_package_type(other));
                CHECK(f.measured_nm == Catch::Approx(limit - 1));
                CHECK(f.contact == (end ? "end" : "side"));
                CHECK(f.limit_nm == limit);
                CHECK(f.assembler == profile.assembler);
                CHECK(f.source.page == profile.source.page);
                CHECK(f.source.read_on == profile.source.read_on);
                CHECK_FALSE(f.source.confirmed);
                CHECK_FALSE(f.decoupling_conflict);
            }
        }
    }
}

TEST_CASE("Assembler body gaps use KiCad rotation and the local body origin", "[assembler_gap]") {
    auto profile = example_profile();
    PlacementBoard board;
    board.parts = {package("A"), package("B")};
    auto& a = board.parts[0];
    auto& b = board.parts[1];
    SECTION("Parallel 45 degree parts have overlapping world bounds and a positive end gap") {
        a.angle_deg = b.angle_deg = 45;
        b.local_body_um = {-400, -250, 600, 250};
        b.x_um = 1100 / std::sqrt(2.0);
        b.y_um = -b.x_um;
        const auto report = audit_assembler_gaps({}, board, &profile);
        REQUIRE(report.findings.size() == 1);
        CHECK(report.findings[0].measured_nm == Catch::Approx(200000));
        CHECK(report.findings[0].contact == "end");
    }
    SECTION("One rotated corner faces a straight edge") {
        b.angle_deg = 45;
        b.x_um = 500 + 750 / std::sqrt(2.0) + 100;
        const auto report = audit_assembler_gaps({}, board, &profile);
        REQUIRE(report.findings.size() == 1);
        CHECK(report.findings[0].measured_nm == Catch::Approx(100000));
    }
    SECTION("Both corners contribute to the Euclidean gap") {
        b.x_um = 1060;
        b.y_um = 580;
        const auto report = audit_assembler_gaps({}, board, &profile);
        REQUIRE(report.findings.size() == 1);
        CHECK(report.findings[0].measured_nm == Catch::Approx(100000));
        CHECK(report.findings[0].contact == "side");
    }
    SECTION("An exact diagonal tie takes the larger side limit") {
        profile.pairs[0].side_gap_nm = 300000;
        b.x_um = 1200;
        b.y_um = 700;
        const auto report = audit_assembler_gaps({}, board, &profile);
        REQUIRE(report.findings.size() == 1);
        CHECK(report.findings[0].contact == "side");
    }
    SECTION("Crossed bodies with no contained vertex have zero clearance") {
        b.angle_deg = 90;
        const auto report = audit_assembler_gaps({}, board, &profile);
        REQUIRE(report.findings.size() == 1);
        CHECK(report.findings[0].measured_nm == 0);
        CHECK(report.findings[0].contact == "end");
    }
    SECTION("Mixed side and end use the larger limit") {
        b.angle_deg = 90;
        b.y_um = 950;
        const auto report = audit_assembler_gaps({}, board, &profile);
        REQUIRE(report.findings.size() == 1);
        CHECK(report.findings[0].contact == "end");
        CHECK(report.findings[0].measured_nm == Catch::Approx(200000));
    }
    SECTION("Opposite sides do not count, even for coincident parts") {
        b.side = PlacementSide::Back;
        const auto report = audit_assembler_gaps({}, board, &profile);
        CHECK(report.counts[0].assessed == 0);
        CHECK(report.findings.empty());
        a.side = PlacementSide::Back;
        CHECK(audit_assembler_gaps({}, board, &profile).findings.size() == 1);
    }
}

TEST_CASE("Assembler audit does not infer an unnamed or incompatible package", "[assembler_gap]") {
    CHECK(assembler_package_type(package("R1", "Resistor_SMD:R_0603_1608Metric")) == "chip_0603");
    CHECK(assembler_package_type(package("U1", "SOIC-8")) == "soic");
    auto p = package("D1", "DIP-2");
    for (auto& pad : p.pads) {
        pad.pad_type = "thru_hole";
        pad.drill_um = 600;
    }
    CHECK(assembler_package_type(p) == "tht");
    p.footprint = "R_0402";
    CHECK(assembler_package_type(p) == "not_assessed");
    p = package("R1", "R_0402Metric");
    CHECK(assembler_package_type(p) == "not_assessed");
    p = package("R1");
    p.pads[1].local_position_um = p.pads[0].local_position_um;
    CHECK(assembler_package_type(p) == "not_assessed");
    p.pads.clear();
    CHECK(assembler_package_type(p) == "not_assessed");
    p = package("U1", "BGA-4");
    p.pads.front().pad_shape = "rect";
    CHECK(assembler_package_type(p) == "not_assessed");
}

TEST_CASE("Assembler checks are opt-in and distinguish unknown from unfitted packages", "[assembler_gap]") {
    PlacementBoard board;
    board.parts = {package("C3"), package("X1", "Unknown:Custom_0402"), package("C1"),
                   package("C2"), package("U1", "SOIC-8")};
    board.parts[0].local_body_um = {};
    board.parts[0].front_courtyard.bbox_um = {-600, -350, 600, 350};
    const auto disabled = audit_assembler_gaps({}, board);
    CHECK(disabled.findings.empty());
    CHECK(disabled.not_assessed.empty());
    CHECK(disabled.counts.empty());

    KiCadPcb pcb;
    auto& fp = pcb.footprints.emplace_back();
    fp.reference = "C1";
    fp.dnp = true;
    const auto profile = example_profile();
    const auto report = audit_assembler_gaps(pcb, board, &profile);
    REQUIRE(report.not_assessed.size() == 2);
    CHECK(report.not_assessed[0].reference == "C3");
    CHECK(report.not_assessed[0].reason == "missing_or_invalid_body");
    CHECK(report.not_assessed[1].reference == "X1");
    CHECK(report.not_assessed[1].reason == "unknown_package");
    CHECK(report.findings.empty());
    CHECK(report.counts[0].assessed == 0);
}

TEST_CASE("Assembler audit reports every pair and preserves item 328 priority", "[assembler_gap]") {
    const auto profile = example_profile();
    PlacementBoard board;
    board.parts = {package("U1", "QFN-16"), package("C2"), package("C1")};
    board.parts[1].y_um = 1800;
    board.parts[2].y_um = 1800;
    board.parts[2].x_um = 1050;
    DecouplingPlan plan;
    plan.enabled = true;
    auto& rule = plan.rules.emplace_back();
    rule.cap_ref = "C2";
    rule.ic_ref = "U1";
    rule.source = "inferred";
    rule.limit_um = 500;
    const auto report = audit_assembler_gaps({}, board, &profile, &plan);
    REQUIRE(report.findings.size() == 3);
    CHECK(report.counts[1].violations == 2);
    CHECK(report.counts[0].violations == 1);
    CHECK_FALSE(report.findings[0].decoupling_conflict);
    CHECK_FALSE(report.findings[1].decoupling_conflict);
    CHECK(report.findings[2].first_ref == "C2");
    CHECK(report.findings[2].second_ref == "U1");
    CHECK(report.findings[2].decoupling_conflict);
    CHECK(rule.limit_um == 500);
    CHECK(board.parts[1].y_um == 1800);
    std::reverse(board.parts.begin(), board.parts.end());
    CHECK(audit_assembler_gaps({}, board, &profile, &plan).findings.at(2).decoupling_conflict);
    rule.pin_class = "sense";
    CHECK_FALSE(audit_assembler_gaps({}, board, &profile, &plan).findings.at(2).decoupling_conflict);
}

TEST_CASE("Assembler audit rejects ambiguous or incomplete tables", "[assembler_gap]") {
    auto profile = example_profile();
    SECTION("No source date") { profile.source.read_on.clear(); }
    SECTION("Wrong measurement point") { profile.measurement_basis = "courtyard"; }
    SECTION("Duplicate in reverse order") { profile.pairs.push_back({"chip_0402", "qfn", 1, 2}); }
    SECTION("Unknown class") { profile.pairs.front().first_type = "chip"; }
    SECTION("Negative limit") { profile.pairs.front().end_gap_nm = -1; }
    CHECK_THROWS_AS(audit_assembler_gaps({}, {}, &profile), std::invalid_argument);
}

TEST_CASE("Assembler audit leaves the default USB-C assembly report unchanged", "[assembler_gap]") {
    const auto pcb = read_kicad_pcb_file(KR_SOURCE_DIR "/tests/fixtures/protection_switch/usb_c.kicad_pcb");
    const auto board = extract_placement_board(pcb);
    const auto before = format_assembly_placement_audit_json(audit_assembly_placement(pcb, board));
    REQUIRE_FALSE(before.empty());
    const auto disabled = audit_assembler_gaps(pcb, board);
    CHECK(disabled.findings.empty());
    CHECK(disabled.not_assessed.empty());
    CHECK(disabled.counts.empty());
    CHECK(format_assembly_placement_audit_json(audit_assembly_placement(pcb, board)) == before);

    const auto profile = example_profile();
    const auto report = audit_assembler_gaps(pcb, board, &profile);
    REQUIRE(report.counts.size() == 3);
    CHECK(report.counts[0].assessed > 0);
}
