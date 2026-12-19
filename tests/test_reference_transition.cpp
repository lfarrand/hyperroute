// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <sstream>
#include <string>

#include "kr/audit_report.hpp"
#include "kr/cli.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

// Synthetic copper. The signal changes layers at (10, 10) mm.
KiCadPcb transition_board(const std::string& extra = "", const std::string& bottom_net = "GND") {
    return read_kicad_pcb(R"((kicad_pcb (version 20260206) (generator "pcbnew")
      (layers (0 "F.Cu" signal) (4 "In1.Cu" power) (6 "In2.Cu" power) (2 "B.Cu" signal))
      (setup (stackup (layer "F.Cu" (type "copper")) (layer "In1.Cu" (type "copper"))
                      (layer "In2.Cu" (type "copper")) (layer "B.Cu" (type "copper"))))
      (net 0 "") (net 1 "S<1") (net 2 "GND") (net 3 "VCC")
      (segment (start 5 10) (end 10 10) (width 0.2) (layer "F.Cu") (net "S<1"))
      (segment (start 10 10) (end 15 10) (width 0.2) (layer "B.Cu") (net "S<1"))
      (via (at 10 10) (size 0.4) (drill 0.2) (layers "F.Cu" "B.Cu") (net "S<1"))
      (zone (net "GND") (layer "In1.Cu") (filled_polygon (layer "In1.Cu")
        (pts (xy 0 0) (xy 20 0) (xy 20 20) (xy 0 20))))
      (zone (net ")" + bottom_net + R"(") (layer "In2.Cu") (filled_polygon (layer "In2.Cu")
        (pts (xy 0 0) (xy 20 0) (xy 20 20) (xy 0 20))))
    )" + extra + ")");
}

const std::string stitch =
    R"((via (at 10 10.5) (size 0.4) (drill 0.2) (layers "F.Cu" "B.Cu") (net "GND")))";

SiAuditReport inspect(const KiCadPcb& pcb, double limit = 1000.0) {
    SiAuditOptions opts;
    opts.audit_all_signal_nets_for_ref_and_return = true;
    opts.reference_transition_max_distance_um = limit;
    return audit_board_signal_integrity(pcb, nullptr, opts);
}

}  // namespace

TEST_CASE("Reference transitions use the local islands and an independent limit", "[reference_transition]") {
    auto pcb = transition_board(stitch);
    const auto report = inspect(pcb);
    REQUIRE(report.reference_transitions.size() == 1);
    const auto& row = report.reference_transitions.front();
    CHECK(row.status == CheckStatus::Pass);
    CHECK(row.from_ref_layer == "In1.Cu");
    CHECK(row.to_ref_layer == "In2.Cu");
    CHECK(row.from_ref_net == "GND");
    CHECK(row.to_ref_net == "GND");
    REQUIRE(row.nearest_return_um);
    CHECK(*row.nearest_return_um == Approx(500));
    CHECK(row.max_allowed_um == Approx(1000));
    CHECK(inspect(pcb, 500).reference_transitions.at(0).status == CheckStatus::Pass);
    const auto far = inspect(pcb, 499);
    CHECK(far.reference_transitions.at(0).status == CheckStatus::Fail);
    CHECK(far.reference_transitions.at(0).nearest_return_um == row.nearest_return_um);
    CHECK(far.return_via_findings.empty());
    CHECK(far.check_return_vias == CheckStatus::Pass);
    CHECK(audit_board_signal_integrity(pcb, nullptr).reference_transitions.empty());

    SECTION("A via can join two pads without a track") {
        auto pads = transition_board(stitch + R"(
          (footprint "Test:P" (layer "F.Cu") (at 10 10)
            (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net "S<1")))
          (footprint "Test:P" (layer "B.Cu") (at 10 10)
            (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "B.Cu") (net "S<1"))))");
        pads.segments.clear();
        const auto result = inspect(pads);
        REQUIRE(result.reference_transitions.size() == 1);
        CHECK(result.reference_transitions.front().status == CheckStatus::Pass);
        CHECK(result.return_via_findings.empty());
    }
    SECTION("With an explicit target the existing via limit is the default") {
        SiAuditOptions opts;
        SiNetTarget target;
        target.pattern = "S<1";
        opts.targets.push_back(target);
        opts.return_via_max_distance_um = 400;
        const auto result = audit_board_signal_integrity(pcb, nullptr, opts);
        CHECK(result.reference_transitions.at(0).status == CheckStatus::Fail);
        CHECK(result.reference_transitions.at(0).max_allowed_um == Approx(400));
        CHECK(inspect(pcb, 0).reference_transitions.at(0).status == CheckStatus::Unavailable);
    }
    SECTION("No connected via has no distance") {
        const auto missing = inspect(transition_board());
        CHECK(missing.reference_transitions.at(0).status == CheckStatus::Fail);
        CHECK_FALSE(missing.reference_transitions.at(0).nearest_return_um);
        CHECK_THAT(format_reference_transitions_json(missing), ContainsSubstring("\"nearest_return_mm\":null"));
    }
    SECTION("The same reference island serves both tracks") {
        pcb.segments.back().layer = "In2.Cu";
        CHECK(inspect(pcb).reference_transitions.empty());
    }
    SECTION("No stackup, a partial stackup or a missing fill cannot give a pass") {
        SECTION("No stackup") { pcb.stackup = {}; }
        SECTION("Incomplete stackup") { pcb.stackup.copper_layers.pop_back(); }
        SECTION("No fill") { pcb.zones.back().filled_polygons.clear(); }
        SECTION("A nearby plane does not cover the via or the departing track") {
            for (auto& p : pcb.zones.back().filled_polygons.at(0).pts_um) p.y += 10500;
        }
        const auto unknown = inspect(pcb);
        REQUIRE(unknown.reference_transitions.size() == 1);
        CHECK(unknown.reference_transitions[0].status == CheckStatus::Unavailable);
        CHECK_FALSE(unknown.reference_transitions[0].nearest_return_um);
        CHECK(unknown.check_return_vias != CheckStatus::Pass);
        const auto json = format_reference_transitions_json(unknown);
        CHECK_THAT(json, ContainsSubstring("\"status\":\"unknown\""));
        CHECK_THAT(json, ContainsSubstring("\"to_ref_net\":null"));
    }
}

TEST_CASE("A stitching capacitor needs a connection to each reference net", "[reference_transition]") {
    const std::string cap = R"((footprint "Test:C" (layer "F.Cu") (at 10 10.5)
        (property "Reference" "C7")
        (pad "1" smd rect (at 0.5 0) (size 0.3 0.3) (layers "F.Cu") (net "VCC"))
        (pad "2" smd rect (at -0.5 0) (size 0.3 0.3) (layers "F.Cu") (net "GND")))";
    const std::string vias = R"(
        (via (at 9.5 10.5) (size 0.4) (drill 0.2) (layers "F.Cu" "B.Cu") (net "GND"))
        (via (at 10.5 10.5) (size 0.4) (drill 0.2) (layers "F.Cu" "B.Cu") (net "VCC")))";
    auto pcb = transition_board(cap + ")" + vias, "VCC");
    SECTION("Connected, with reversed pad order") {
        UnifiedAuditResult result;
        result.board_audit.si = inspect(pcb);
        const auto& row = result.board_audit.si.reference_transitions.at(0);
        CHECK(row.status == CheckStatus::Pass);
        CHECK(row.capacitor_ref == "C7");
        CHECK(row.to_ref_net == "VCC");
        REQUIRE(row.nearest_return_um);
        CHECK(*row.nearest_return_um == Approx(500));
        CHECK(result.board_audit.si.return_via_findings.size() == 1);
        const auto json = format_reference_transitions_json(result.board_audit.si);
        CHECK_THAT(json, ContainsSubstring("\"capacitor_ref\":\"C7\""));
        CHECK_THAT(format_unified_audit_json(result), ContainsSubstring(json));
        CHECK_THAT(format_board_audit_json(result.board_audit), ContainsSubstring(json));
        const auto html = render_unified_audit_html(result);
        CHECK_THAT(html, ContainsSubstring("S&lt;1"));
        CHECK_THAT(html, ContainsSubstring("In2.Cu / VCC"));
        CHECK_THAT(html, ContainsSubstring("C7"));
        CHECK(inspect(pcb, 400).reference_transitions.at(0).status == CheckStatus::Fail);
    }
    SECTION("Exclude an isolated pad or a part marked do not populate") {
        SECTION("Isolated") { pcb.vias.pop_back(); }
        SECTION("DNP") { pcb = transition_board(cap + " (attr smd dnp))" + vias, "VCC"); }
        const auto report = inspect(pcb);
        CHECK(report.reference_transitions.at(0).status == CheckStatus::Fail);
        CHECK_FALSE(report.reference_transitions.at(0).nearest_return_um);
    }
}

TEST_CASE("The advisory return limit must be positive and finite", "[reference_transition]") {
    for (const auto* value : {"0", "-1", "inf", "nan", "1001"}) {
        std::ostringstream out, err;
        CHECK(run_cli({"--return-via-mm", value}, out, err) == kExitUsage);
        CHECK_THAT(err.str(), ContainsSubstring("--return-via-mm"));
    }
}
