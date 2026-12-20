// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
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
        const bool complete = pcb.stackup.has_stackup && pcb.stackup.copper_layers.size() == 4;
        CHECK_THAT(unknown.reference_transitions[0].reason, ContainsSubstring(complete ? "probe" : "stackup"));
        CHECK(unknown.check_return_vias != CheckStatus::Pass);
        const auto json = format_reference_transitions_json(unknown);
        CHECK_THAT(json, ContainsSubstring("\"status\":\"unknown\""));
        CHECK_THAT(json, ContainsSubstring("\"to_ref_net\":null"));
    }
}

TEST_CASE("Advisory probes stay on the signal and require one reference island", "[reference_transition]") {
    auto pcb = transition_board(stitch);
    auto& fill = pcb.zones.back().filled_polygons.front();
    // A short diagonal reaches a horizontal track inside the via contact radius.
    // The old horizontal probe started at the via centre, 0.2 mm off the track.
    pcb.segments.back().end_um = {10200, 10200};
    auto departure = pcb.segments.back();
    departure.start_um = {10200, 10200};
    departure.end_um = {12000, 10200};
    pcb.segments.push_back(departure);

    SECTION("Copper beside the track cannot establish the reference") {
        fill.pts_um = {{10500, 9950}, {12000, 9950}, {12000, 10050}, {10500, 10050}};
        const auto row = inspect(pcb).reference_transitions.at(0);
        CHECK(row.status == CheckStatus::Unavailable);
        CHECK_FALSE(row.nearest_return_um);
        CHECK(row.to_ref_net.empty());
        CHECK_THAT(row.reason, ContainsSubstring("missing"));
    }
    SECTION("Copper under an offset track counts in either direction") {
        fill.pts_um = {{10500, 10150}, {12000, 10150}, {12000, 10250}, {10500, 10250}};
        for (int i = 0; i < 2; ++i) {
            const auto row = inspect(pcb).reference_transitions.at(0);
            CHECK(row.to_ref_net == "GND");
            CHECK(row.status == CheckStatus::Fail);
            std::swap(pcb.segments.back().start_um, pcb.segments.back().end_um);
        }
    }
    SECTION("A through track crosses two isolated fills on one layer") {
        pcb.segments.pop_back();
        pcb.segments.back().start_um = {8000, 10000};
        pcb.segments.back().end_um = {12000, 10000};
        fill.pts_um = {{8000, 9900}, {9700, 9900}, {9700, 10100}, {8000, 10100}};
        auto other = fill;
        for (auto& p : other.pts_um) p.x += 2300;
        pcb.zones.back().filled_polygons.push_back(other);
        const auto row = inspect(pcb).reference_transitions.at(0);
        CHECK(row.status == CheckStatus::Unavailable);
        CHECK_THAT(row.reason, ContainsSubstring("ambiguous"));
        CHECK(row.to_ref_net.empty());
        CHECK_FALSE(row.nearest_return_um);
    }
    SECTION("Two tracks reach different nets on the same layer") {
        fill.pts_um = {{10500, 10150}, {12000, 10150}, {12000, 10250}, {10500, 10250}};
        auto other = fill;
        other.net_name = "VCC";
        for (auto& p : other.pts_um) p.x -= 2500;
        pcb.zones.back().filled_polygons.push_back(other);
        auto branch = departure;
        branch.start_um = {10000, 10000};
        branch.end_um = {9000, 10300};
        pcb.segments.push_back(branch);
        for (int i = 0; i < 2; ++i) {
            const auto row = inspect(pcb).reference_transitions.at(0);
            CHECK(row.status == CheckStatus::Unavailable);
            CHECK_THAT(row.reason, ContainsSubstring("ambiguous"));
            CHECK_FALSE(row.nearest_return_um);
            std::reverse(pcb.segments.begin(), pcb.segments.end());
        }
    }
    SECTION("A shared plane cannot hide a second possible reference layer") {
        for (auto& seg : pcb.segments)
            if (seg.layer == "B.Cu") seg.layer = "In2.Cu";
        auto extra = pcb.zones.front();
        extra.filled_polygons.front().layer = "B.Cu";
        pcb.zones.push_back(extra);
        const auto row = inspect(pcb).reference_transitions.at(0);
        CHECK(row.status == CheckStatus::Unavailable);
        CHECK_THAT(row.reason, ContainsSubstring("ambiguous"));
        CHECK(row.from_ref_net == "GND");
        CHECK(row.to_ref_layer.empty());
    }
}

TEST_CASE("Reference probes follow the original arc past its short chords", "[reference_transition]") {
    auto pcb = transition_board(stitch + R"(
      (arc (start 10 10) (mid 11 11) (end 10 12) (width 0.2) (layer "B.Cu") (net "S<1")))");
    pcb.segments.pop_back();
    auto& fill = pcb.zones.back().filled_polygons.front();
    auto& arc = pcb.arcs.at(0);
    SECTION("The probe follows 0.65 mm of the arc in either orientation") {
        // At angle 0.65 rad the probe is at (10.605, 10.204) mm.
        fill.pts_um = {{10590, 10190}, {10620, 10190}, {10620, 10220}, {10590, 10220}};
        for (int i = 0; i < 2; ++i) {
            const auto row = inspect(pcb).reference_transitions.at(0);
            CHECK(row.to_ref_net == "GND");
            CHECK(row.status == CheckStatus::Fail);
            std::swap(arc.start_um, arc.end_um);
        }
    }
    SECTION("The end of an intermediate chord is not a probe") {
        fill.pts_um = {{10100, 9950}, {10200, 9950}, {10200, 10050}, {10100, 10050}};
        const auto row = inspect(pcb).reference_transitions.at(0);
        CHECK(row.status == CheckStatus::Unavailable);
        CHECK(row.to_ref_net.empty());
    }
    SECTION("A contact in the middle probes both sides up to the ends") {
        arc.start_um = {9800, 10200};
        arc.mid_um = {10000, 10000};
        arc.end_um = {10200, 10200};
        fill.pts_um = {{9770, 10170}, {9830, 10170}, {9830, 10230}, {9770, 10230}};
        auto other = fill;
        for (auto& point : other.pts_um) point.x += 400;
        pcb.zones.back().filled_polygons.push_back(other);
        const auto row = inspect(pcb).reference_transitions.at(0);
        CHECK(row.status == CheckStatus::Unavailable);
        CHECK_THAT(row.reason, ContainsSubstring("ambiguous"));
    }
}

TEST_CASE("Overlapping plated pads give one transition at the group centre", "[reference_transition]") {
    auto pcb = transition_board(R"(
      (footprint "Test:Pin" (layer "F.Cu") (at 10 10)
        (pad "13" thru_hole rect (at -0.635 0) (size 2.07 1.6) (drill 0.6)
          (layers "*.Cu") (net "S<1"))
        (pad "13" thru_hole circle (at 0.635 0) (size 1.6 1.6) (drill 0.6)
          (layers "*.Cu") (net "S<1"))))");
    pcb.vias.clear();
    pcb.zones.clear();
    pcb.segments.front().layer = "In1.Cu";
    pcb.segments.front().end_um = {9365, 10000};
    pcb.segments.back().layer = "In2.Cu";
    pcb.segments.back().start_um = {10635, 10000};
    const auto report = inspect(pcb);
    REQUIRE(report.reference_transitions.size() == 1);
    const auto& row = report.reference_transitions.front();
    CHECK(row.from_layer == "In1.Cu");
    CHECK(row.to_layer == "In2.Cu");
    CHECK(row.via_pos_um.x == Approx(10000));
    CHECK(row.via_pos_um.y == Approx(10000));
    CHECK(row.status == CheckStatus::Unavailable);
    CHECK_THAT(row.reason, ContainsSubstring("missing"));
    CHECK_FALSE(row.nearest_return_um);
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
    SECTION("Keep the nearer capacitor and break equal-distance ties by reference") {
        const std::string cap_tie = R"(
            (footprint "Test:C" (layer "F.Cu") (at 10 9.5)
              (property "Reference" "C8")
              (pad "1" smd rect (at 0.5 0) (size 0.3 0.3) (layers "F.Cu") (net "VCC"))
              (pad "2" smd rect (at -0.5 0) (size 0.3 0.3) (layers "F.Cu") (net "GND")))
            (via (at 9.5 9.5) (size 0.4) (drill 0.2) (layers "F.Cu" "B.Cu") (net "GND"))
            (via (at 10.5 9.5) (size 0.4) (drill 0.2) (layers "F.Cu" "B.Cu") (net "VCC")))";
        const std::string cap_far = R"(
            (footprint "Test:C" (layer "F.Cu") (at 10 11.5)
              (property "Reference" "C1")
              (pad "1" smd rect (at 0.5 0) (size 0.3 0.3) (layers "F.Cu") (net "VCC"))
              (pad "2" smd rect (at -0.5 0) (size 0.3 0.3) (layers "F.Cu") (net "GND")))
            (via (at 9.5 11.5) (size 0.4) (drill 0.2) (layers "F.Cu" "B.Cu") (net "GND"))
            (via (at 10.5 11.5) (size 0.4) (drill 0.2) (layers "F.Cu" "B.Cu") (net "VCC")))";
        const auto multi = transition_board(cap + ")" + vias + cap_tie + cap_far, "VCC");
        const auto report = inspect(multi);
        REQUIRE(report.reference_transitions.size() == 1);
        CHECK(report.reference_transitions.front().capacitor_ref == "C7");
        REQUIRE(report.reference_transitions.front().nearest_return_um);
        CHECK(*report.reference_transitions.front().nearest_return_um == Approx(500));
    }
}

TEST_CASE("The advisory return limit must be positive and finite", "[reference_transition]") {
    for (const auto* value : {"0", "-1", "inf", "nan", "1001"}) {
        std::ostringstream out, err;
        CHECK(run_cli({"--return-via-mm", value}, out, err) == kExitUsage);
        CHECK_THAT(err.str(), ContainsSubstring("--return-via-mm"));
    }
    SECTION("A positive limit runs the advisory audit without changing the board") {
        namespace fs = std::filesystem;
        struct TempDir {
            fs::path path;
            TempDir() {
                path = fs::temp_directory_path() /
                       ("kr_ref_trans_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)));
                fs::create_directories(path);
            }
            ~TempDir() {
                std::error_code ec;
                fs::remove_all(path, ec);
            }
        } tmp;
        const std::string board_text = R"((kicad_pcb (version 20260206) (generator "pcbnew")
          (layers (0 "F.Cu" signal) (4 "In1.Cu" power) (6 "In2.Cu" power) (2 "B.Cu" signal))
          (setup (stackup (layer "F.Cu" (type "copper")) (layer "In1.Cu" (type "copper"))
                          (layer "In2.Cu" (type "copper")) (layer "B.Cu" (type "copper"))))
          (net 0 "") (net 1 "S1") (net 2 "GND")
          (segment (start 5 10) (end 10 10) (width 0.2) (layer "F.Cu") (net "S1"))
          (segment (start 10 10) (end 15 10) (width 0.2) (layer "B.Cu") (net "S1"))
          (via (at 10 10) (size 0.4) (drill 0.2) (layers "F.Cu" "B.Cu") (net "S1"))
          (via (at 10 10.5) (size 0.4) (drill 0.2) (layers "F.Cu" "B.Cu") (net "GND"))
          (zone (net "GND") (layer "In1.Cu") (filled_polygon (layer "In1.Cu")
            (pts (xy 0 0) (xy 20 0) (xy 20 20) (xy 0 20))))
          (zone (net "GND") (layer "In2.Cu") (filled_polygon (layer "In2.Cu")
            (pts (xy 0 0) (xy 20 0) (xy 20 20) (xy 0 20))))
        ))";
        const auto pcb_path = tmp.path / "board.kicad_pcb";
        const auto json_pass = tmp.path / "pass.json";
        const auto html_pass = tmp.path / "pass.html";
        const auto json_fail = tmp.path / "fail.json";
        {
            std::ofstream f(pcb_path, std::ios::binary);
            f << board_text;
        }
        auto read_all = [](const fs::path& fp) {
            std::ifstream f(fp, std::ios::binary);
            return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        };
        std::ostringstream out1, err1, out2, err2;
        CHECK(run_cli({"--pcb-in", pcb_path.string(), "--return-via-mm", "1", "--audit-json",
                       json_pass.string(), "--report-html", html_pass.string()},
                      out1, err1) == 0);
        CHECK(run_cli({"--pcb-in", pcb_path.string(), "--return-via-mm", "0.49", "--audit-json",
                       json_fail.string()},
                      out2, err2) == 0);
        CHECK(read_all(pcb_path) == board_text);
        CHECK_THAT(read_all(json_pass), ContainsSubstring("\"status\":\"pass\""));
        CHECK_THAT(read_all(json_fail), ContainsSubstring("\"status\":\"fail\""));
        CHECK_THAT(read_all(html_pass), ContainsSubstring("Reference transitions (advisory)"));
    }
}
