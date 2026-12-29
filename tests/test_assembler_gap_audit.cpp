// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <sstream>
#include <stdexcept>
#include <string>

#include "kr/assembler_gap_audit.hpp"
#include "kr/assembly_placement_audit.hpp"
#include "kr/cli.hpp"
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
    rule.pin = "7";
    const auto report = audit_assembler_gaps({}, board, &profile, &plan);
    REQUIRE(report.findings.size() == 3);
    CHECK(report.counts[1].violations == 2);
    CHECK(report.counts[0].violations == 1);
    CHECK_FALSE(report.findings[0].decoupling_conflict);
    CHECK_FALSE(report.findings[1].decoupling_conflict);
    CHECK(report.findings[2].first_ref == "C2");
    CHECK(report.findings[2].second_ref == "U1");
    CHECK(report.findings[2].decoupling_conflict);
    CHECK(report.findings[2].proximity_limit_nm == 500000);
    CHECK(report.findings[2].supply_pin == "7");
    CHECK(report.findings[2].capacitor == "C2");
    AssemblyPlacementAuditReport assembly;
    assembly.options.assembler_profile = profile;
    assembly.assembler_gaps = report;
    const auto json = format_assembly_placement_audit_json(assembly);
    CHECK(json.find(R"("decoupling_conflict":{"priority":"decoupling","capacitor":"C2","supply_pin":"7")")
          != std::string::npos);
    CHECK(json.find(R"("proximity_limit_nm":500000,"source":"inferred")") != std::string::npos);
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
    CHECK(before.find("assembler_gaps") == std::string::npos);
    AssemblyPlacementAuditOptions options;
    options.assembler_profile = lookup_assembler_profile("jlcpcb-smd");
    const auto enabled = audit_assembly_placement(pcb, board, options);
    const auto json = format_assembly_placement_audit_json(enabled);
    CHECK(json.find(R"("assembler_gaps": {"assembler":"JLCPCB")") != std::string::npos);
    CHECK(json.find("minimum-spacing-for-smd-components") != std::string::npos);
    CHECK(json.find(R"("confirmed":false)") != std::string::npos);
    CHECK(json.find(R"("not_assessed":[{)") != std::string::npos);
    CHECK(json.find(R"("near_pairs":[{)") != std::string::npos);
    CHECK(enabled.counts.total() == audit_assembly_placement(pcb, board).counts.total());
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

TEST_CASE("Named SMD profile covers every cell of the spacing table at nanometre precision", "[assembler_gap]") {
    const auto profile = lookup_assembler_profile("jlcpcb-smd");
    REQUIRE(profile);
    CHECK(profile->source.read_on == "2026-12-29");
    CHECK(profile->effective_date == "2026-09-09");
    CHECK(profile->measurement_basis == "body_and_land_envelope");
    REQUIRE(profile->pairs.size() == 55);
    auto sample = [](const std::string& ref, const std::string& type) {
        if (type.starts_with("chip_")) {
            auto chip = package(ref, "R_" + type.substr(5));
            const double half_pitch = type == "chip_1206" ? 1400 : type == "chip_0805" ? 900 : 400;
            chip.pads[0].local_position_um.x = -half_pitch;
            chip.pads[1].local_position_um.x = half_pitch;
            return chip;
        }
        auto part = package(ref, type == "bga" ? "BGA-4" : "QFN-4");
        part.footprint = type + "-4";
        if (type == "sot") part.pads.pop_back();
        return part;
    };
    for (std::size_t i = 0; i < profile->pairs.size(); ++i) {
        const auto& rule = profile->pairs[i];
        CHECK(rule.side_gap_nm == rule.end_gap_nm);
        for (bool end : {false, true}) {
            for (int offset : {-1, 0, 1}) {
                CAPTURE(rule.first_type, rule.second_type, end, offset);
                PlacementBoard board;
                board.parts = {sample("A", rule.first_type), sample("B", rule.second_type)};
                const auto extent = [end](const PlacementPart& p) {
                    // Chip land extends 50 um past the body on each end.
                    return end ? std::max(p.pads[1].local_position_um.x + 150, p.local_body_um.x1)
                               : p.local_body_um.y1;
                };
                const auto distance = rule.side_gap_nm + offset;
                auto& b = board.parts.back();
                (end ? b.x_um : b.y_um) = extent(board.parts.front()) + extent(b) + distance / 1000.0;
                const auto report = audit_assembler_gaps({}, board, &*profile);
                REQUIRE(report.not_assessed.empty());
                CHECK(report.counts[i].assessed == 1);
                CHECK(report.counts[i].violations == (offset < 0 ? 1u : 0u));
                CHECK(report.findings.size() == report.counts[i].violations);
                REQUIRE(report.near_pairs.size() == (distance <= 2000000 ? 1u : 0u));
                if (report.near_pairs.empty()) continue;
                const auto& pair = report.near_pairs.front();
                CHECK(pair.measured_nm == distance);
                CHECK(pair.limit_nm == rule.side_gap_nm);
                CHECK(pair.contact == (end ? "end" : "side"));
                CHECK(pair.source.page == profile->source.page);
            }
        }
    }
}

TEST_CASE("SMD profile includes copper in the rotated fabrication frame", "[assembler_gap]") {
    const auto profile = lookup_assembler_profile("jlcpcb-smd");
    REQUIRE(profile);
    PlacementBoard board;
    board.parts = {package("A"), package("B")};
    auto& b = board.parts.back();
    b.angle_deg = 90;
    b.y_um = 900;
    for (auto& pad : b.pads) {
        pad.rotation_deg = 90;
        pad.copper_shapes_world = {Shape::rect(-200, b.y_um - pad.local_position_um.x - 150,
                                              200, b.y_um - pad.local_position_um.x + 150)};
    }
    const auto report = audit_assembler_gaps({}, board, &*profile);
    REQUIRE(report.findings.size() == 1);
    CHECK(report.findings.front().measured_nm == 100000);
    b.pads[0].copper_bounds_complete = false;
    const auto incomplete = audit_assembler_gaps({}, board, &*profile);
    REQUIRE(incomplete.not_assessed.size() == 1);
    CHECK(incomplete.not_assessed[0].reason == "incomplete_pad_bounds");
    CHECK(incomplete.near_pairs.empty());
}

TEST_CASE("Package family tokens still require compatible pads", "[assembler_gap]") {
    auto chip = package("R1", "R_0402");
    chip.pads.back().local_position_um.x = 9000;
    CHECK(assembler_package_type(chip) == "not_assessed");
    auto part = package("U1", "QFN-4");
    part.footprint = "SOIC127P600X175-8N";
    CHECK(assembler_package_type(part) == "soic");
    part.footprint = "Package_QFP:LQFP-48";
    CHECK(assembler_package_type(part) == "qfp");
    part.pads.pop_back();
    CHECK(assembler_package_type(part) == "not_assessed");
    part.footprint = "SOT-23";
    CHECK(assembler_package_type(part) == "sot");
    part.footprint = "Connector:Socket_QFP-48";
    CHECK(assembler_package_type(part) == "not_assessed");
    part = package("U1", "QFN-4");
    part.footprint = "HVQFN-4-1EP";
    part.pads.emplace_back().has_layer_list = true;
    auto& via = part.pads.emplace_back();
    via.pad_type = "thru_hole";
    via.drill_um = 200;
    CHECK(assembler_package_type(part) == "qfn");
    part.pads[0].size_um.y = 0;
    CHECK(assembler_package_type(part) == "not_assessed");
}

TEST_CASE("CLI requires a recognized assembler profile and a board", "[assembler_gap]") {
    std::ostringstream out, err;
    CHECK(run_cli({"--assembler-profile", "other"}, out, err) == kExitUsage);
    CHECK(err.str().find("jlcpcb-smd") != std::string::npos);
    err.str("");
    CHECK(run_cli({"--assembler-profile", "jlcpcb-smd"}, out, err) == kExitUsage);
    CHECK(err.str().find("--pcb-in") != std::string::npos);
    err.str("");
    const int status = run_cli({"--assembler-profile", "jlcpcb-smd", "--pcb-in",
                                KR_SOURCE_DIR "/tests/fixtures/protection_switch/usb_c.kicad_pcb"}, out, err);
    INFO(err.str());
    CHECK((status == kExitOk || status == kExitPartial || status == kExitDrcFailed));
}

TEST_CASE("Separate paste apertures do not determine the chip size or axis", "[assembler_gap]") {
    PlacementBoard board;
    board.parts = {package("C1", "Vendor-C_0201_0603Metric"), package("C2", "C_0201")};
    auto& a = board.parts.front();
    PlacementPad paste;
    paste.has_layer_list = true;
    a.pads.insert(a.pads.begin(), 2, paste);
    board.parts.back().x_um = 1200;
    const auto profile = lookup_assembler_profile("jlcpcb-smd");
    REQUIRE(profile);
    const auto report = audit_assembler_gaps({}, board, &*profile);
    REQUIRE(report.findings.size() == 1);
    CHECK(report.findings[0].first_type == "chip_0201");
    CHECK(report.findings[0].contact == "end");
    CHECK(report.findings[0].measured_nm == 100000);
    auto ic = package("U1", "QFN-4");
    ic.footprint = "Vendor-VQFN-HR-10";
    CHECK(assembler_package_type(ic) == "qfn");
    ic.footprint = "Vendor-PVQFN-N24";
    CHECK(assembler_package_type(ic) == "qfn");
}
