// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <sstream>
#include <stdexcept>
#include <string_view>

#include "kr/audit_report.hpp"
#include "kr/cli.hpp"
#include "kr/copper_density.hpp"
#include "strict_json.hpp"

using namespace kr;

namespace {

KiCadPcb board(const std::string& extra) {
    return read_kicad_pcb(R"((kicad_pcb (version 20241229)
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
      (gr_rect (start -2 1) (end 5 6) (layer "Edge.Cuts"))
      )" + extra + ")");
}

std::string zone(std::string layer) {
    // The zone outline covers the board. Only the left half of the first cell has fill.
    return "(zone (net \"G\") (layer \"" + layer + R"(") (fill yes)
      (polygon (pts (xy -2 1) (xy 5 1) (xy 5 6) (xy -2 6)))
      (filled_polygon (pts (xy -2 1) (xy 0.5 1) (xy 0.5 6) (xy -2 6)))))";
}

const auto limits = R"({"schema_version":1,"min_fraction":0.1,"max_fraction":0.5,
                         "max_pair_delta":0.2,"max_dielectric_delta_um":50})";

}  // namespace

TEST_CASE("Density counts the union and weights partial cells by board area", "[density]") {
    const auto pcb = board(zone("F.Cu") + zone("B.Cu") + zone("F.Cu") + R"(
      (segment (net "G") (start -1 2) (end -1 4) (width 1) (layer "F.Cu"))
      (footprint "P" (layer "F.Cu") (at -1 2)
        (pad "1" smd rect (net "G") (at 0 0) (size 1 1) (layers "F.Cu"))))");
    const auto d = audit_copper_density(pcb, parse_density_profile(limits));
    REQUIRE(d.issue.empty());
    REQUIRE(d.layers.size() == 2);
    CHECK(d.board_mm2 == std::vector<double>{25, 10});
    for (const auto& layer : d.layers) {
        CHECK(layer.fraction == Catch::Approx(12.5 / 35));
        REQUIRE(layer.cells.size() == 2);
        CHECK(layer.cells[0].fraction == 0.5);
        CHECK_FALSE(layer.cells[0].outside);
        CHECK(layer.cells[1].fraction == 0);
        CHECK(layer.cells[1].outside);
    }
    REQUIRE(d.pairs.size() == 1);
    CHECK(d.pairs[0].delta == 0);
    CHECK_FALSE(d.pairs[0].outside);
    CHECK_FALSE(d.stackup_issue.empty());
}

TEST_CASE("Density excludes cutouts and clips fill at the board edge", "[density]") {
    const auto d = audit_copper_density(board(R"(
      (gr_rect (start -1 2) (end 1 4) (layer "Edge.Cuts"))
      (zone (layer "F.Cu") (filled_polygon (pts (xy -5 -1) (xy 8 -1) (xy 8 8) (xy -5 8)))))"),
      parse_density_profile(limits));
    REQUIRE(d.board_mm2 == std::vector<double>{21, 10});
    REQUIRE(d.layers.size() == 2);
    CHECK(d.layers[0].fraction == 1);
    CHECK(d.layers[1].fraction == 0);
    CHECK(d.layers[0].cells.at(0).outside);
    REQUIRE(d.pairs.size() == 1);
    CHECK(d.pairs[0].delta == 1);
    CHECK(d.pairs[0].outside);
    CHECK(d.layers[1].cells.at(1).pair_outside);
}

TEST_CASE("Density needs saved fill on each copper layer and closed edges", "[density]") {
    auto pcb = board(zone("F.Cu"));
    pcb.zones[0].layers.push_back("B.Cu");
    CHECK_FALSE(audit_copper_density(pcb).issue.empty());
    pcb.zones[0].is_keepout = true;
    CHECK(audit_copper_density(pcb).layers.at(0).fraction == 0);
    pcb.zones[0].is_keepout = false;
    pcb.zones[0].layers.pop_back();
    CHECK_FALSE(audit_copper_density(pcb, {}, true).issue.empty());
    pcb.zones[0].filled_polygons.clear();
    const auto res = run_unified_board_audit(pcb);
    CHECK(res.board_audit.copper_density.layers.empty());
    CHECK(render_unified_audit_html(res).find("Refill") != std::string::npos);
    CHECK_FALSE(audit_copper_density(board(R"((gr_line (start 0 0) (end 0 2) (layer "Edge.Cuts")))")).issue.empty());
}

TEST_CASE("Density compares opposite layers and sums dielectric plies", "[density]") {
    auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20241229)
      (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal))
      (setup (stackup
        (layer "F.Cu" (type "copper"))
        (layer "dielectric 1" (type "prepreg") (thickness 0.1) addsublayer (type "prepreg") (thickness 0.1))
        (layer "In1.Cu" (type "copper"))
        (layer "dielectric 2" (type "core") (thickness 1))
        (layer "In2.Cu" (type "copper"))
        (layer "dielectric 3" (type "prepreg") (thickness 0.3))
        (layer "B.Cu" (type "copper"))))
      (gr_rect (start 0 0) (end 5 5) (layer "Edge.Cuts"))
      (via (at 2.5 2.5) (size 2) (drill 1) (layers "F.Cu" "B.Cu"))))");
    const auto d = audit_copper_density(pcb, parse_density_profile(limits));
    CHECK(d.stackup_issue.empty());
    REQUIRE(d.dielectrics.size() == 1);
    CHECK(d.dielectrics[0].delta == Catch::Approx(100));
    CHECK(d.dielectrics[0].outside);
    REQUIRE(d.pairs.size() == 2);
    CHECK(d.pairs[1].first == "In1.Cu");
    CHECK(d.pairs[1].second == "In2.Cu");
    for (const auto& l : d.layers)
        CHECK(l.fraction == Catch::Approx(std::numbers::pi * 0.75 / 25).margin(0.0001));
    pcb.stackup.dielectrics.back().thickness_um = 200;
    CHECK(audit_copper_density(pcb).dielectrics.at(0).delta == 0);
    pcb.stackup.dielectrics.back().thickness_um.reset();
    CHECK_FALSE(audit_copper_density(pcb).stackup_issue.empty());
}

TEST_CASE("Density flags unequal cells even if opposite layer totals match", "[density]") {
    const auto pcb = board(R"(
      (footprint "X" (layer "F.Cu") (at 0 0)
        (pad "1" smd rect (at -1 3.5) (size 2 5) (layers "F.Cu"))
        (pad "2" smd rect (at 4 3.5) (size 2 5) (layers "B.Cu"))))");
    const auto d = audit_copper_density(pcb, parse_density_profile(limits));
    REQUIRE(d.pairs.size() == 1);
    CHECK(d.pairs[0].delta == 0);
    CHECK_FALSE(d.pairs[0].outside);
    CHECK(d.layers[0].cells[0].fraction == 0.4);
    CHECK(d.layers[1].cells[1].fraction == 1);
    for (const auto& layer : d.layers)
        for (const auto& cell : layer.cells) CHECK(cell.pair_outside);
}

TEST_CASE("Density keeps blank cells separate from bare board and honours drill cutouts", "[density]") {
    const auto pcb = read_kicad_pcb(R"((kicad_pcb
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
      (gr_poly (pts (xy 0 0) (xy 10 0) (xy 10 5) (xy 5 5) (xy 5 10) (xy 0 10)) (layer "Edge.Cuts"))
      (footprint "A" (layer "F.Cu") (at 2 2)
        (pad "1" thru_hole circle (at 0 0) (size 3 3) (layers "*.Cu") (drill oval 1 2) (net "G")))
      (zone (net "G") (layer "F.Cu") (filled_polygon (pts (xy 0 0) (xy 5 0) (xy 5 5) (xy 0 5))))))");
    BoardAuditOptions opt;
    opt.density_profile = parse_density_profile(limits);
    const auto a = audit_board(pcb, nullptr, opt);
    const auto& d = a.copper_density;
    REQUIRE(d.board_mm2 == std::vector<double>{25, 25, 25, 0});
    const auto& cells = d.layers.at(0).cells;
    CHECK(cells[0].fraction == Catch::Approx(1 - (1 + std::numbers::pi / 4) / 25).margin(0.0001));
    CHECK(cells[2].outside);
    CHECK_FALSE(cells[3].outside);
    CHECK(format_board_audit_json(a).find(",null]}") != std::string::npos);
}

TEST_CASE("Density reads holes in the saved fill and ignores the zone outline", "[density]") {
    // The two coincident bridge edges join a 1 mm square hole to the outside.
    const auto pcb = board(R"(
      (zone (layer "F.Cu")
        (filled_polygon (pts (xy -2 1) (xy 3 1) (xy 3 6) (xy -2 6)
          (xy -2 2) (xy 0 2) (xy 0 3) (xy 1 3) (xy 1 2) (xy 0 2) (xy -2 2)))))");
    const auto d = audit_copper_density(pcb, parse_density_profile(
        R"({"schema_version":1,"max_pair_delta":0.96})"));
    CHECK(d.layers.at(0).cells.at(0).fraction == Catch::Approx(24.0 / 25));
    CHECK_FALSE(d.layers.at(0).cells.at(0).pair_outside);
    CHECK(d.layers.at(0).fraction == Catch::Approx(24.0 / 35));
}

TEST_CASE("Density measures a track arc with two round ends", "[density]") {
    const auto d = audit_copper_density(board(R"(
      (arc (start -1 3) (mid 0 2) (end 1 3) (width 0.5) (layer "F.Cu")))"));
    const double area = std::numbers::pi * (0.5 + 0.25 * 0.25);
    CHECK(d.layers.at(0).cells.at(0).fraction == Catch::Approx(area / 25).margin(0.0001));
}

TEST_CASE("Density refuses an unsupported or stale copper model", "[density]") {
    const auto graphic = board(R"((gr_text "A" (at 0 2) (layer "F.Cu")))");
    CHECK_FALSE(audit_copper_density(graphic).issue.empty());
    auto raw = zone("F.Cu");
    raw.replace(raw.find("fill yes"), 8, "fill no");
    CHECK_FALSE(audit_copper_density(board(raw)).issue.empty());
    auto pcb = board(R"((via (at 1 2) (size 1) (drill 0.4) (layers "F.Cu" "B.Cu")))");
    pcb.vias.at(0).remove_unused_layers = true;
    CHECK_FALSE(audit_copper_density(pcb).issue.empty());
}

TEST_CASE("Density is advisory and has no implicit profile", "[density]") {
    const auto pcb = board(zone("F.Cu"));
    const auto plain = run_unified_board_audit(pcb);
    CHECK_FALSE(plain.board_audit.copper_density.pairs.at(0).outside);
    UnifiedAuditOptions opt;
    opt.board_audit.density_profile = parse_density_profile(limits);
    const auto res = run_unified_board_audit(pcb, nullptr, opt);
    CHECK(res.verdict.exit_code == plain.verdict.exit_code);
    CHECK(res.board_audit.copper_density.pairs.at(0).outside);
    const auto html = render_unified_audit_html(res);
    CHECK(html.find("review aid") != std::string::npos);
    CHECK(html.find("Density map: F.Cu") != std::string::npos);
    CHECK(html.find("Density map: B.Cu") != std::string::npos);
    for (const auto& json : {format_unified_audit_json(res), format_board_audit_json(res.board_audit)}) {
        detail::JsonValue root;
        std::string error;
        REQUIRE(detail::StrictJsonParser(json).parse(root, error));
        CHECK(root.obj_val.at("copper_density").obj_val.at("layers").arr_val.size() == 2);
    }
    for (const char* bad : {"{}", "garbage", R"({"schema_version":1,"max_pair_delta":1.1})",
                            R"({"schema_version":1,"min_fraction":0.6,"max_fraction":0.4})",
                            R"({"schema_version":1,"max_pair_delta":-1})",
                            R"({"schema_version":1,"unknown":1})"})
        CHECK_THROWS_AS(parse_density_profile(bad), std::invalid_argument);
}

TEST_CASE("Density CLI reads the profile and protects both inputs", "[density][cli]") {
    namespace fs = std::filesystem;
    std::ostringstream out, err;
    const auto dir = fs::temp_directory_path() /
                     ("kr_density_" + std::to_string(reinterpret_cast<std::uintptr_t>(&out)));
    REQUIRE(fs::create_directory(dir));
    struct Cleanup {
        fs::path path;
        ~Cleanup() {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    } cleanup{dir};
    const auto pcb = (dir / "board.kicad_pcb").string();
    const auto profile = (dir / "limits.json").string();
    const auto report = (dir / "audit.json").string();
    const auto raw = board(zone("F.Cu")).raw_text;
    REQUIRE((std::ofstream(pcb) << raw).good());
    REQUIRE((std::ofstream(profile) << limits).good());
    CHECK(run_cli({"--density-profile"}, out, err) == 64);
    CHECK(run_cli({"--density-profile", profile}, out, err) == 64);
    CHECK(run_cli({"--pcb-in", pcb, "--density-profile", profile, "--audit-json", profile}, out, err) == 64);
    CHECK(run_cli({"--pcb-in", pcb, "--density-profile", pcb}, out, err) == 64);
    CHECK(run_cli({"--pcb-in", pcb, "--density-profile", report}, out, err) == 1);
    const int plain = run_cli({"--pcb-in", pcb, "--audit-board"}, out, err);
    const int checked = run_cli({"--pcb-in", pcb, "--density-profile", profile, "--audit-json", report}, out, err);
    INFO(err.str());
    REQUIRE(checked == plain);
    CHECK(out.str().find("copper density review aid") != std::string::npos);
    std::ostringstream json;
    json << std::ifstream(report).rdbuf();
    CHECK(json.str().find(R"("max_pair_delta":0.2)") != std::string::npos);
    CHECK(json.str().find(R"("pair_outside":true)") != std::string::npos);
    std::ostringstream saved;
    saved << std::ifstream(pcb).rdbuf();
    CHECK(saved.str() == raw);
}

namespace {

KiCadPcb four_layer(const std::string& items) {
    return read_kicad_pcb(R"((kicad_pcb (version 20260206)
      (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal))
      (net "A") (net "B")
      (gr_rect (start 0 0) (end 10 10) (layer "Edge.Cuts"))
    )" + items + ")");
}

std::string ring_via(std::string flags = {}, std::string span = R"("F.Cu" "B.Cu")",
                     std::string type = {}) {
    return "(via " + type + " (at 5 5) (size 1) (drill 0.4) (layers " + span +
           R"() (net "A") )" + flags + ")";
}

const DensityRing& ring_on(const CopperDensity& d, std::string_view name) {
    const auto it = std::find_if(d.rings.begin(), d.rings.end(), [&](const auto& r) { return r.layer == name; });
    REQUIRE(it != d.rings.end());
    return *it;
}

const std::string remove_unused = "(remove_unused_layers yes)";
const std::string keep_ends = remove_unused + "(keep_end_layers yes)";
const std::string inner_track = R"((segment (start 5 5) (end 7 5) (width 0.2) (layer "In1.Cu") (net "A")))";
const std::string inner_fill = R"((zone (layer "In1.Cu") (net "A") (fill yes)
    (polygon (pts (xy 3 3) (xy 7 3) (xy 7 7) (xy 3 7)))
    (filled_polygon (layer "In1.Cu") (pts (xy 3 3) (xy 7 3) (xy 7 7) (xy 3 7)))))";

}  // namespace

TEST_CASE("Only an optional ring can change the density", "[item445][copper_density]") {
    const auto pcb = four_layer(ring_via(keep_ends) + inner_track);
    const auto d = audit_copper_density(pcb);
    REQUIRE(d.issue.empty());
    REQUIRE(d.layers.size() == 4);
    REQUIRE(d.rings.size() == 4);
    CHECK(ring_on(d, "F.Cu").cause == "end_layer");
    CHECK(ring_on(d, "In1.Cu").cause == "track");
    const auto& removed = ring_on(d, "In2.Cu");
    CHECK(removed.status == "remove");
    CHECK(removed.cause == "no_contact");
    CHECK(removed.barrel == true);
    CHECK(removed.drill_width_um == 400);
    CHECK(removed.excluded_mm2.value() == Catch::Approx(0.21 * std::numbers::pi).margin(0.0002));
    CHECK(d.layers[2].fraction == 0);
    CHECK(d.layers[2].all_rings_fraction == d.layers[0].fraction);
    CHECK(d.layers[1].fraction > d.layers[0].fraction);
    CHECK(d.layers[1].all_rings_fraction == d.layers[1].fraction);
    CHECK(pcb.vias.front().span_layers.size() == 4);
    CHECK(pcb.vias.front().size_um == 1000);
    CHECK(pcb.write_with_edits({}) == pcb.raw_text);

    const auto bare = audit_copper_density(four_layer(ring_via(remove_unused)));
    for (const auto& r : bare.rings) CHECK(r.status == "remove");
    const auto fixed = audit_copper_density(four_layer(ring_via("(remove_unused_layers no)")));
    for (const auto& r : fixed.rings) CHECK(r.cause == "fixed");
}

TEST_CASE("A buried via uses its own end layers and a blind via can have an inner ring",
          "[item445][copper_density]") {
    const auto buried = audit_copper_density(four_layer(ring_via(keep_ends, R"("In1.Cu" "In2.Cu")", "blind")));
    CHECK(ring_on(buried, "In1.Cu").status == "keep");
    CHECK(ring_on(buried, "In2.Cu").status == "keep");
    CHECK(ring_on(buried, "B.Cu").status == "outside_span");
    CHECK(ring_on(buried, "F.Cu").barrel == false);
    const auto blind = audit_copper_density(four_layer(ring_via(keep_ends, R"("F.Cu" "In2.Cu")", "blind")));
    CHECK(ring_on(blind, "In1.Cu").status == "remove");
    CHECK(ring_on(blind, "In1.Cu").barrel == true);
    CHECK(ring_on(blind, "In2.Cu").cause == "end_layer");
    CHECK(ring_on(blind, "B.Cu").barrel == false);
}

TEST_CASE("An inner arc or a verified zone can keep a ring", "[item445][copper_density]") {
    const auto items = ring_via(keep_ends + R"((zone_layer_connections "In1.Cu"))") + inner_fill +
        R"((arc (start 4 6) (mid 5 5) (end 6 6) (width 0.2) (layer "In2.Cu") (net "A")))";
    const auto d = audit_copper_density(four_layer(items));
    REQUIRE(d.issue.empty());
    CHECK(ring_on(d, "In2.Cu").cause == "arc");
    CHECK(ring_on(d, "In1.Cu").cause == "zone");
    CHECK(d.layers.at(1).fraction == Catch::Approx((16 - 0.04 * std::numbers::pi) / 100).margin(0.00001));
    const auto edge = audit_copper_density(four_layer(ring_via(keep_ends) +
        R"((segment (start 5.4 5) (end 7 5) (width 0.2) (layer "In1.Cu") (net "A")))"));
    CHECK(ring_on(edge, "In1.Cu").status == "remove");
}

TEST_CASE("The slot still cuts a track when a pad has no inner land", "[item445][copper_density]") {
    const auto pcb = four_layer(R"((footprint "P" (layer "F.Cu") (at 5 5)
      (pad "1" thru_hole oval (at 0 0 90) (size 1 2) (drill oval 0.4 1.4) (layers "*.Cu")
       (net "A") (start_end_only yes)
       (padstack (mode custom) (layer "B.Cu" (shape oval) (size 2 3)))))
      (segment (start 4 5) (end 6 5) (width 0.2) (layer "In1.Cu") (net "A")))");
    const auto d = audit_copper_density(pcb);
    REQUIRE(d.issue.empty());
    const auto& slot = ring_on(d, "In1.Cu");
    CHECK(slot.cause == "start_end_only");
    CHECK(slot.barrel == true);
    CHECK(slot.drill_height_um == 1400);
    const double full = 0.6 + 0.21 * std::numbers::pi;
    CHECK(ring_on(d, "In2.Cu").excluded_mm2.value() == Catch::Approx(full).margin(0.0002));
    CHECK(slot.excluded_mm2.value() < full);
    CHECK(slot.excluded_mm2.value() == Catch::Approx(
        (d.layers.at(1).all_rings_fraction - d.layers.at(1).fraction) * 100).margin(0.000001));
    CHECK(d.layers.at(1).fraction == Catch::Approx(0.00155).margin(0.00002));
    CHECK(d.layers.at(3).fraction > d.layers.at(0).fraction);
    const auto stacked = audit_copper_density(four_layer(ring_via(
        R"((padstack (mode front_inner_back) (layer "Inner" (size 2)) (layer "B.Cu" (size 3))))")));
    CHECK(stacked.layers.at(1).fraction > stacked.layers.at(0).fraction);
    CHECK(stacked.layers.at(3).fraction > stacked.layers.at(1).fraction);
}

TEST_CASE("Unknown contacts and spans stop the density comparison", "[item445][copper_density]") {
    auto unknown = [](const KiCadPcb& pcb, const char* cause, bool stale = false) {
        CAPTURE(cause);
        const auto d = audit_copper_density(pcb, {}, stale);
        CHECK_FALSE(d.issue.empty());
        CHECK(d.layers.empty());
        const auto& r = ring_on(d, "In1.Cu");
        CHECK(r.status == "unknown");
        CHECK(r.cause == cause);
        if (r.cause != "unknown_span") CHECK(r.barrel == true);
    };
    auto pcb = four_layer(ring_via(keep_ends) + inner_fill);
    unknown(pcb, "stale_fill", true);
    pcb.zones.front().filled_polygons.clear();
    unknown(pcb, "missing_fill");
    unknown(four_layer(ring_via(keep_ends) + inner_fill +
            R"((segment (start 3 4) (end 4 4) (width 0.2) (layer "In1.Cu") (net "B")))"), "stale_fill");
    unknown(four_layer(ring_via(keep_ends + "(zone_layer_connections)") + inner_fill), "zone_flag_conflict");
    unknown(four_layer(ring_via(keep_ends + R"((zone_layer_connections "In1.Cu"))")), "zone_flag_conflict");
    unknown(four_layer(ring_via(keep_ends) + inner_track +
            R"((segment (start 5 5) (end 5 6) (width 0.2) (layer "In1.Cu") (net "B")))"), "track_conflict");
    unknown(four_layer(ring_via(keep_ends) +
            R"((arc (start 4 6) (mid 5 5) (end 6 6) (width 0.2) (layer "In1.Cu") (net "B")))"), "arc_conflict");
    unknown(four_layer(ring_via(keep_ends) + ring_via(keep_ends)), "overlapping_lands");
    unknown(four_layer(ring_via(keep_ends) +
            R"((footprint "P" (layer "F.Cu") (at 5 5)
                (pad "1" smd rect (at 0 0) (size 2 2) (layers "In1.Cu") (net "A"))))"), "pad_contact");
    unknown(four_layer(ring_via(keep_ends) +
            R"((segment (end 5 5) (width 0.2) (layer "In1.Cu") (net "A")))"), "unsupported_copper");
    unknown(four_layer(ring_via(keep_ends) +
            R"((zone (layers "In1.Cu" "In2.Cu") (net "A")
                (filled_polygon (pts (xy 0 0) (xy 1 1) (xy 2 0)))))"), "unsupported_fill");
    unknown(four_layer(ring_via(keep_ends, R"("F.Cu" "Unknown.Cu")", "blind")), "unknown_span");
    unknown(four_layer(ring_via(keep_ends, R"("F.Cu" "In1.Cu")")), "unknown_span");
    for (const auto* flags : {"(keep_end_layers no)", "(start_end_only yes)", "(zone_layer_connections Bad)"})
        unknown(four_layer(ring_via(keep_ends + flags)), "invalid_layer_flags");
    for (const auto* stack : {"(mode bad)", "(mode custom) (layer In1.Cu (size bad))",
                             "(mode custom) (layer In1.Cu (offset 0 1))",
                             "(mode custom) (layer In1.Cu (size 1)) (layer In1.Cu (size 2))"})
        unknown(four_layer(ring_via(keep_ends + "(padstack " + stack + ")")), "unsupported_padstack");
}

TEST_CASE("The report identifies each exclusion and each unknown area", "[item445][copper_density]") {
    auto pcb = four_layer(ring_via(keep_ends) + R"(
        (footprint "P" (layer "F.Cu") (at 8 8)
          (pad "1" thru_hole roundrect (at 0 0) (size 1 2) (roundrect_rratio 0.25)
            (layers "F&B.Cu") (drill 0.4) (net "B"))))");
    const auto d = audit_copper_density(pcb);
    REQUIRE(d.issue.empty());
    REQUIRE(d.rings.size() == 8);
    const auto quote = [](std::string_view s) { return "\"" + std::string(s) + "\""; };
    const auto json = format_density_json(d, quote);
    CHECK(json.find(R"("status":"remove","cause":"pad_layer_mask")") != std::string::npos);
    CHECK(json.find(R"("barrel":true)") != std::string::npos);
    CHECK(json.find(R"("all_rings_fraction":)") != std::string::npos);
    CHECK(render_density_html(d, quote).find("no_contact") != std::string::npos);
    pcb.vias.front().span_layers.clear();
    const auto bad = audit_copper_density(pcb);
    const auto missing = format_density_json(bad, quote);
    CHECK(missing.find(R"("barrel":null,"excluded_mm2":null)") != std::string::npos);
    CHECK(render_density_html(bad, quote).find("unknown_span") != std::string::npos);
}
