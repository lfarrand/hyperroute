// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include "kr/audit_report.hpp"

#include <limits>
#include <stdexcept>

namespace {
using namespace kr;

KiCadPcb passive(std::string copper, std::string ref = "R1", bool body = true) {
    return read_kicad_pcb(R"((kicad_pcb (version 20240108) (generator "test")
      (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
      (net 1 "A") (net 2 "B")
      (footprint "chip" (layer "F.Cu") (at 10 10)
        (property "Reference" ")" + ref + "\")" +
        (body ? R"((fp_rect (start -0.8 -0.4) (end 0.8 0.4) (layer "F.Fab")))" : "") +
        R"((pad "1" smd rect (at -1 0) (size 1 1) (layers "F.Cu") (net 1 "A"))
        (pad "2" smd rect (at 1 0) (size 1 1) (layers "F.Cu") (net 2 "B"))))" + copper + ")");
}

const std::string left = R"((segment (start 9 10) (end 8 10) (width 0.2) (layer "F.Cu") (net 1)))";
const std::string right = R"((segment (start 12 10) (end 11 10) (width 0.2) (layer "F.Cu") (net 2)))";

TEST_CASE("Passive entry uses the body, layer, net and pad boundary", "[passive-entry]") {
    auto pcb = passive(left + right + R"(
      (segment (start 9 10) (end 9 11) (width 0.7) (layer "B.Cu") (net 1))
      (segment (start 9 10) (end 9 11) (width 0.7) (layer "F.Cu") (net 2))
      (segment (start 9 10) (end 9 10.1) (width 0.7) (layer "F.Cu") (net 1)))");
    auto equal = audit_passive_entries(pcb);
    CHECK(equal.checked == 1);
    CHECK(equal.findings.empty());
    CHECK(audit_passive_entries(pcb, {1.59, 1.5}).checked == 0);
    CHECK(audit_passive_entries(passive(left, "D1")).checked == 0);
    CHECK(audit_passive_entries(passive(left, "C1", false)).missing_body == 1);
    pcb.footprints.front().dnp = true;
    CHECK(audit_passive_entries(pcb).checked == 0);
    CHECK_THROWS_AS(audit_passive_entries(pcb, {0, 1}), std::invalid_argument);
    CHECK_THROWS_AS(audit_passive_entries(pcb, {1, std::numeric_limits<double>::infinity()}),
                    std::invalid_argument);
}

TEST_CASE("The process profile sets a strict width ratio. The wide track stays wide", "[passive-entry]") {
    auto pcb = passive(left + right, "C7");
    pcb.segments[1].width_um = 400;
    pcb.segments[1].locked = true;
    CHECK(audit_passive_entries(pcb, {1.6, 2}).findings.empty());
    BoardAuditOptions options;
    options.passive_entry = {1.6, 1.9};
    const auto report = audit_board(pcb, nullptr, options);
    REQUIRE(report.passive_entry.findings.size() == 1);
    const auto& f = report.passive_entry.findings.front();
    CHECK(f.reference == "C7");
    CHECK(f.width_ratio == 2);
    CHECK(f.pads[1].widths_um == std::vector<double>{400});
    CHECK(pcb.segments[1].width_um == 400);
    CHECK(format_board_audit_json(report).find("\"passive_entry\"") != std::string::npos);
    UnifiedAuditResult unified;
    unified.board_audit = report;
    CHECK(format_unified_audit_json(unified).find("\"widths_um\":[400]") != std::string::npos);
    CHECK(render_unified_audit_html(unified).find("C7 (width ratio 2") != std::string::npos);
}

TEST_CASE("A through track has two entries. An open pad has none", "[passive-entry]") {
    auto pcb = passive(left + right, "L2");
    pcb.segments.front().start_um.x = 10000;
    auto report = audit_passive_entries(pcb);
    REQUIRE(report.findings.size() == 1);
    CHECK(report.findings.front().pads[0].widths_um.size() == 2);
    CHECK(audit_passive_entries(pcb, {1.6, 2}).findings.empty());
    report = audit_passive_entries(passive(left));
    REQUIRE(report.findings.size() == 1);
    CHECK(report.findings.front().pads[1].widths_um.empty());
    CHECK(format_passive_entry_json(report).find("\"width_ratio\":null") != std::string::npos);
    CHECK(audit_passive_entries(passive("")).findings.empty());
    pcb = passive(left + right + R"(
      (segment (start 9 10) (end 9 11) (width 0.6) (layer "F.Cu") (net 1))
      (segment (start 11 11) (end 11 10) (width 0.6) (layer "F.Cu") (net 2)))");
    CHECK(audit_passive_entries(pcb).findings.empty());
}

TEST_CASE("Only filled same-net copper gives a pour contact. A pad can override the relief", "[passive-entry]") {
    auto pcb = passive(left + right + R"(
      (zone (net 1) (net_name "A") (layer "F.Cu") (connect_pads yes (clearance 0.2))
        (polygon (pts (xy 7 7) (xy 10 7) (xy 10 12) (xy 7 12)))
        (filled_polygon (layer "F.Cu") (pts (xy 7 7) (xy 10 7) (xy 10 12) (xy 7 12)))))");
    auto report = audit_passive_entries(pcb);
    REQUIRE(report.findings.size() == 1);
    CHECK(report.findings.front().pads[0].solid);
    pcb.footprints.front().pads.front().zone_connect = 1;
    report = audit_passive_entries(pcb);
    REQUIRE(report.findings.size() == 1);
    CHECK(report.findings.front().pads[0].thermal);
    CHECK_FALSE(report.findings.front().pads[0].solid);
    pcb.zones.front().filled_polygons.front().layer = "B.Cu";
    CHECK(audit_passive_entries(pcb).findings.empty());
    pcb.zones.front().filled_polygons.clear();
    CHECK(audit_passive_entries(pcb).findings.empty());
}

TEST_CASE("Follow equal-width segments for 0.25 mm from the pad edge", "[passive-entry]") {
    auto pcb = passive(right + R"(
      (segment (start 9 10) (end 8.4 10) (width 0.2) (layer "F.Cu") (net 1))
      (segment (start 8.4 10) (end 8.4 10.1) (width 0.2) (layer "F.Cu") (net 1))
      (segment (start 8.4 10.1) (end 8.4 11) (width 0.6) (layer "F.Cu") (net 1)))");
    auto report = audit_passive_entries(pcb);
    REQUIRE(report.findings.size() == 1);
    CHECK(report.findings.front().width_ratio == 3);
    pcb.segments[2].end_um.y = pcb.segments[3].start_um.y = 10150;
    CHECK(audit_passive_entries(pcb).findings.empty());
}

TEST_CASE("A rounded corner, an arc and a branch use actual pad entries", "[passive-entry]") {
    auto text = passive(right + R"(
      (segment (start 8.51 9.51) (end 8 9.51) (width 0.05) (layer "F.Cu") (net 1))
      (arc (start 9 10) (mid 8 9) (end 7 10) (width 0.2) (layer "F.Cu") (net 1)))").raw_text;
    text.replace(text.find("smd rect"), 8, "smd roundrect (roundrect_rratio 0.25)");
    auto pcb = read_kicad_pcb(text);
    auto result = audit_passive_entries(pcb);
    CHECK(result.checked == 1);
    CHECK(result.findings.empty());
    pcb.arcs.clear();
    CHECK(audit_passive_entries(pcb).findings.size() == 1);
    pcb = passive(right + R"(
      (segment (start 9 10) (end 8.4 10) (width 0.2) (layer "F.Cu") (net 1))
      (segment (start 8.4 10) (end 8.4 11) (width 0.6) (layer "F.Cu") (net 1))
      (segment (start 8.4 10) (end 8.4 9) (width 0.6) (layer "F.Cu") (net 1)))");
    CHECK(audit_passive_entries(pcb).findings.empty());
}

TEST_CASE("A chamfered pad cannot use the full rounded rectangle", "[passive-entry][entry197]") {
    for (const std::string corner : {"top_left", "top_right", "bottom_left", "bottom_right"}) {
        for (const int angle : {0, 90, 37}) {
            for (const bool back : {false, true}) {
                CAPTURE(corner, angle, back);
                auto text = passive(right + R"(
                  (segment (start 8.55 9.55) (end 8 9.55) (width 0.2) (layer "F.Cu") (net 1)))").raw_text;
                text.replace(text.find("smd rect"), 8, "smd roundrect (roundrect_rratio 0.05)"
                             " (chamfer_ratio 0.45) (chamfer " + corner + ")");
                text.replace(text.find("(at -1 0)"), 9, "(at -1 0 " + std::to_string(angle) + ")");
                if (back) {
                    // Leave the board layer list intact.
                    for (auto i = text.find("(footprint"); i < text.size(); ++i)
                        if (text.compare(i, 4, "F.Cu") == 0 || text.compare(i, 5, "F.Fab") == 0) text[i] = 'B';
                }
                auto pcb = read_kicad_pcb(text);
                const auto& pad = pcb.footprints.front().pads.front();
                const double x = corner.ends_with("left") ? -1 : 1;
                const double y = corner.starts_with("top") ? -1 : 1;
                auto& track = pcb.segments.back();
                track.start_um = pad.position_um + rotate({450 * x, 450 * y}, -angle);
                track.end_um = pad.position_um + rotate({1000 * x, 450 * y}, -angle);
                REQUIRE(pad.on_layer(back ? "B.Cu" : "F.Cu"));
                REQUIRE(pad.rotation_deg == angle);
                const auto report = audit_passive_entries(pcb);
                CHECK(report.unsupported_pads == 1);
                CHECK(report.checked == 0);
                CHECK(report.findings.empty());
            }
        }
    }
}

TEST_CASE("Stop at the first branch on either representation of the same copper", "[passive-entry][entry197]") {
    const auto source = passive(right + R"(
      (segment (start 9 10) (end 8.3 10) (width 0.2) (layer "F.Cu") (net 1))
      (segment (start 8.4 10) (end 8.4 9) (width 0.2) (layer "F.Cu") (net 1))
      (segment (start 8.3 10) (end 7 10) (width 0.6) (layer "F.Cu") (net 1)))");
    for (const bool split : {false, true}) {
        for (const bool reversed : {false, true}) {
            for (const int reach : {200, 249, 250, 251}) {
                CAPTURE(split, reversed, reach);
                auto pcb = source;
                auto& tracks = pcb.segments;
                tracks[1].end_um.x = tracks[3].start_um.x = 8500 - reach;
                if (split) {
                    auto tail = tracks[1];
                    tracks[1].end_um = tail.start_um = tracks[2].start_um;
                    tracks.push_back(tail);
                }
                if (reversed)
                    for (auto& s : tracks) std::swap(s.start_um, s.end_um);
                const auto result = audit_passive_entries(pcb);
                REQUIRE(result.checked == 1);
                CHECK(result.findings.empty());

                // Without the branch the wider track matters only before the limit.
                tracks.erase(tracks.begin() + 2);
                const auto plain = audit_passive_entries(pcb);
                REQUIRE(plain.findings.size() == (reach < 250 ? 1 : 0));
                if (reach < 250) CHECK(plain.findings.front().width_ratio == 3);
            }
        }
    }
}

TEST_CASE("A junction on a later span stops the search only outside the pad", "[passive-entry][entry197]") {
    auto pcb = passive(right + R"(
      (segment (start 9 10) (end 8.45 10) (width 0.2) (layer "F.Cu") (net 1))
      (segment (start 8.45 10) (end 8.3 10) (width 0.2) (layer "F.Cu") (net 1))
      (segment (start 8.3 10) (end 7 10) (width 0.6) (layer "F.Cu") (net 1))
      (segment (start 8.4 9) (end 8.4 11) (width 0.2) (layer "F.Cu") (net 1)))");
    CHECK(audit_passive_entries(pcb).findings.empty());
    auto& branch = pcb.segments.back();
    branch.layer = "B.Cu";
    CHECK(audit_passive_entries(pcb).findings.size() == 1);
    branch.layer = "F.Cu";
    branch.start_um = {8900, 10000};
    branch.end_um = {8900, 10100};
    CHECK(audit_passive_entries(pcb).findings.size() == 1);
}
}  // namespace
