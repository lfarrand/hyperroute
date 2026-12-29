// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
//
// Plan item 326: the cutouts of a KiCad zone. The expected values are those of KiCad 10.0.9 (DRC and
// zone fill). tests/python/test_zone_cutouts.py compares the same geometry with KiCad itself.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

#include "kr/audit_report.hpp"
#include "kr/dru_rules.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/placement_io.hpp"
#include "kr/placer.hpp"
#include "kr/board_workflow_checks.hpp"
#include "kr/zone_signature.hpp"

using namespace kr;
using Catch::Approx;

namespace {

const std::string kOuter = "(polygon (pts (xy 10 10) (xy 40 10) (xy 40 40) (xy 10 40)))";
const std::string kCutout = "(polygon (pts (xy 18 18) (xy 32 18) (xy 32 32) (xy 18 32)))";
const std::string kRing = kOuter + kCutout;

std::string keepout(const std::string& polygons, const std::string& name = "KO") {
    return "(zone (net 0) (net_name \"\") (layer \"F.Cu\") (uuid \"ko\") (name \"" + name +
           "\") (hatch edge 0.5) (keepout (tracks not_allowed) (vias not_allowed) (pads not_allowed)"
           " (copperpour not_allowed) (footprints not_allowed)) " + polygons + ")";
}

std::string pour(const std::string& polygons) {
    return "(zone (net 1) (net_name \"GND\") (layer \"F.Cu\") (uuid \"pour\") (hatch edge 0.5) "
           "(connect_pads (clearance 0.2)) (min_thickness 0.25) (fill yes) " + polygons + ")";
}

std::string board(const std::string& body) {
    return "(kicad_pcb (version 20260206) (generator \"pcbnew\") (generator_version \"10.0\")\n"
           "(general (thickness 1.6)) (paper \"A4\")\n"
           "(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (25 \"Edge.Cuts\" user)"
           " (31 \"F.CrtYd\" user) (29 \"B.CrtYd\" user))\n"
           "(net 0 \"\") (net 1 \"GND\") (net 2 \"SIG\")\n"
           "(gr_rect (start 0 0) (end 50 50) (layer \"Edge.Cuts\") (uuid \"edge\"))\n" + body + ")\n";
}

// A part with a courtyard of 2 x 2 mm and one pad.
std::string part(const std::string& ref, double x, double y, const std::string& extra = "") {
    return "(footprint \"T:P\" (layer \"F.Cu\") (uuid \"" + ref + "\") (at " + std::to_string(x) + " " +
           std::to_string(y) + ") (property \"Reference\" \"" + ref + "\")"
           "(fp_rect (start -1 -1) (end 1 1) (layer \"F.CrtYd\"))"
           "(pad \"1\" smd rect (at 0 0) (size 0.8 0.8) (layers \"F.Cu\") (net 2 \"SIG\"))" + extra + ")";
}

DruRuleEngine engine(const std::string& body) {
    return DruRuleEngine::compile(read_kicad_pcb(board(body)), KiCadDesignRules{}, DruEngineConfig{});
}

bool track_blocked(const DruRuleEngine& e, Vec2 mm, KeepoutQueryKind kind = KeepoutQueryKind::Track) {
    const Vec2 p = mm * 1000.0;
    return e.is_segment_blocked_by_keepout(p - Vec2{100, 0}, p + Vec2{100, 0}, 100, 0, e.layer_index("F.Cu"), kind);
}

std::vector<std::string> keepout_collisions(const PlacementBoard& b) {
    std::vector<std::string> refs;
    for (const auto& v : check_placement_legality(b).violations)
        if (v.kind == PlacementViolationKind::FootprintKeepoutCollision) refs.push_back(v.part_ref);
    std::sort(refs.begin(), refs.end());
    return refs;
}

}  // namespace

TEST_CASE("zone cutouts: tracks, vias, pads and pours are legal in the cutout and not in the ring",
          "[zone_cutouts][dru_rules]") {
    const auto e = engine(keepout(kRing));
    REQUIRE(e.ok());
    for (const auto kind : {KeepoutQueryKind::Track, KeepoutQueryKind::Pad, KeepoutQueryKind::CopperPour}) {
        CHECK_FALSE(track_blocked(e, {25, 25}, kind));
        CHECK(track_blocked(e, {14, 25}, kind));
        CHECK_FALSE(track_blocked(e, {5, 25}, kind));
    }
    const auto via = [&](Vec2 mm) { return e.is_via_blocked_by_keepout(mm * 1000.0, 300, 0, 1); };
    CHECK_FALSE(via({25, 25}));
    CHECK_FALSE(via({18.31, 25}));  // the copper stops 10 um before the ring
    CHECK(via({18.29, 25}));
    CHECK(via({14, 25}));

    const int f = e.layer_index("F.Cu");
    CHECK_FALSE(e.point_in_rule_area({25000, 25000}, "KO", f));
    CHECK(e.point_in_rule_area({14000, 25000}, "KO", f));
    CHECK(e.rule_areas_containing_point({25000, 25000}, f).empty());
    CHECK(e.rule_areas_containing_point({14000, 25000}, f).size() == 1);
    // A segment in the cutout, a segment across it and a segment in the ring.
    CHECK_FALSE(e.segment_intersects_rule_area({20000, 25000}, {30000, 25000}, "KO", f));
    CHECK(e.rule_areas_intersecting_segment({20000, 25000}, {30000, 25000}, f).empty());
    CHECK(e.segment_intersects_rule_area({12000, 25000}, {38000, 25000}, "KO", f));
    CHECK_FALSE(e.segment_inside_rule_area({12000, 25000}, {38000, 25000}, "KO", f));
    CHECK_FALSE(e.segment_inside_rule_area({20000, 25000}, {30000, 25000}, "KO", f));
    CHECK(e.segment_inside_rule_area({12000, 14000}, {38000, 14000}, "KO", f));
    CHECK(e.state_fingerprint() != engine(keepout(kOuter)).state_fingerprint());
}

TEST_CASE("zone cutouts: a rule condition uses the cutouts of its area", "[zone_cutouts][dru_rules]") {
    DruEngineConfig cfg;
    cfg.raw_dru_text = "(version 1)\n"
                       "(rule in (condition \"A.insideArea('KO')\") (constraint track_width (min 0.5mm)))\n";
    const auto e = DruRuleEngine::compile(read_kicad_pcb(board(keepout(kRing))), KiCadDesignRules{}, cfg);
    REQUIRE(e.ok());
    const auto source = [&](Vec2 mm) {
        return e.query_track_width({e.net_index("SIG"), e.layer_index("F.Cu"), DruItemType::Track, mm * 1000.0, {}})
            .source_name;
    };
    CHECK(source({14, 25}) == "in");
    CHECK(source({25, 25}) != "in");
}

TEST_CASE("zone cutouts: a rule area in a footprint has cutouts", "[zone_cutouts][dru_rules]") {
    const auto e = engine(part("U1", 25, 25, keepout(kRing)));
    REQUIRE(e.ok());
    CHECK_FALSE(track_blocked(e, {28, 25}));
    CHECK(track_blocked(e, {14, 25}));
}

TEST_CASE("zone cutouts: unusual polygons have the result of KiCad", "[zone_cutouts][dru_rules]") {
    const auto blocked = [](const std::string& polygons, Vec2 mm) {
        const auto e = engine(keepout(polygons));
        REQUIRE(e.ok());
        return track_blocked(e, mm);
    };
    const std::string inner = "(polygon (pts (xy 22 22) (xy 28 22) (xy 28 28) (xy 22 28)))";

    // A third polygon in the cutout is a cutout too. KiCad has no second outline in a file.
    CHECK_FALSE(blocked(kRing + inner, {25, 25}));
    CHECK(blocked(kRing + inner, {14, 25}));
    // Two cutouts that overlap, and two equal cutouts.
    const std::string shifted = "(polygon (pts (xy 28 28) (xy 38 28) (xy 38 38) (xy 28 38)))";
    CHECK_FALSE(blocked(kRing + shifted, {30, 30}));
    CHECK_FALSE(blocked(kRing + shifted, {35, 35}));
    CHECK(blocked(kRing + shifted, {35, 14}));
    CHECK_FALSE(blocked(kRing + kCutout, {25, 25}));
    // A polygon outside the outline is not a second area.
    const std::string outside = "(polygon (pts (xy 42 10) (xy 48 10) (xy 48 40) (xy 42 40)))";
    CHECK_FALSE(blocked(kOuter + outside, {45, 25}));
    CHECK(blocked(kOuter + outside, {25, 25}));
    // A cutout that is equal to the outline, or contains it, leaves no area.
    CHECK_FALSE(blocked(kOuter + kOuter, {25, 25}));
    // Cutouts without an area have no effect.
    for (const char* flat : {"(polygon (pts))", "(polygon (pts (xy 18 18)))", "(polygon (pts (xy 18 18) (xy 32 32)))",
                             "(polygon (pts (xy 18 18) (xy 25 25) (xy 32 32)))"}) {
        INFO(flat);
        CHECK(blocked(kOuter + flat, {24, 27}));
        CHECK_FALSE(blocked(kOuter + flat + kCutout, {25, 25}));
    }
    // The first polygon that has points is the outline.
    CHECK(blocked("(polygon (pts))" + kCutout, {25, 25}));
    CHECK_FALSE(blocked("(polygon (pts))" + kRing, {25, 25}));
    CHECK_FALSE(blocked("(polygon (pts (xy 10 10) (xy 40 40)))" + kCutout, {25, 25}));
    // A round cutout of four arcs, as KiCad writes it.
    const std::string round =
        "(polygon (pts (arc (start 32 25) (mid 29.949747 29.949747) (end 25 32))"
        " (arc (start 25 32) (mid 20.050253 29.949747) (end 18 25))"
        " (arc (start 18 25) (mid 20.050253 20.050253) (end 25 18))"
        " (arc (start 25 18) (mid 29.949747 20.050253) (end 32 25))))";
    CHECK_FALSE(blocked(kOuter + round, {25, 25}));
    CHECK_FALSE(blocked(kOuter + round, {29, 29}));
    CHECK(blocked(kOuter + round, {30.5, 30.5}));
}

TEST_CASE("zone cutouts: a file with malformed cutouts has a defined result", "[zone_cutouts][kicad_pcb]") {
    const auto pcb = read_kicad_pcb_file(std::string(KR_SOURCE_DIR) + "/fuzz/regressions/zone-polygons.kicad_pcb");
    REQUIRE(pcb.zones.size() == 2);
    const auto e = DruRuleEngine::compile(pcb, KiCadDesignRules{}, DruEngineConfig{});
    REQUIRE(e.ok());
    CHECK(track_blocked(e, {3, 20}));
    CHECK_FALSE(track_blocked(e, {7, 7}));
    CHECK_FALSE(track_blocked(e, {18, 24}));
    CHECK_FALSE(track_blocked(e, {35, 5}));  // in the last polygon, but not in the outline
    CHECK_FALSE(grade_kicad_pcb(pcb).violation_ids.empty());
    CHECK(extract_placement_board(pcb).keepouts.size() == 1);
    const auto again = read_kicad_pcb(board(format_kicad_zone(pcb.zones[1])));
    REQUIRE(again.zones.size() == 1);
    const auto polygons = [](const KiCadZone& z) {
        const std::string text = format_kicad_zone(z);
        return text.substr(text.find("(polygon"));
    };
    CHECK(polygons(again.zones[0]) == polygons(pcb.zones[1]));
}

// tests/python/test_zone_cutouts.py has the same inputs for the reader of tools/kicad_noswig.py.
TEST_CASE("zone cutouts: the points in the file select the outline", "[zone_cutouts][kicad_pcb]") {
    const auto rings = [](const std::string& polygons) {
        const auto r = read_zone_rings(parse_kicad_sexpr("(zone " + polygons + ")"));
        std::vector<std::vector<std::pair<double, double>>> out(1 + r.cutouts_um.size());
        for (const auto& p : r.outline_um) out[0].emplace_back(p.x, p.y);
        for (std::size_t i = 0; i < r.cutouts_um.size(); ++i)
            for (const auto& p : r.cutouts_um[i]) out[i + 1].emplace_back(p.x, p.y);
        return out;
    };
    const auto ring = rings(kRing);
    REQUIRE(ring.size() == 2);
    REQUIRE(ring[0].size() == 4);
    REQUIRE(ring[1].size() == 4);
    for (const char* none : {"(polygon)", "(polygon (pts))", "(polygon (pts ()))", "(polygon (pts (other 1 2)))"}) {
        INFO(none);
        CHECK(rings(none + kRing) == ring);
        CHECK(rings(kOuter + none + kCutout) == ring);
    }
    // Two arcs form a circle. The next polygon stays a cutout.
    const std::string circle = "(polygon (pts (arc (start 40 25) (mid 25 40) (end 10 25))"
                               " (arc (start 10 25) (mid 25 10) (end 40 25))))";
    const auto r = rings(circle + kCutout);
    REQUIRE(r.size() == 2);
    REQUIRE(r[0].size() > 4);
    CHECK(r[1] == ring[1]);
    const auto pcb = read_kicad_pcb(board(pour(circle + kCutout)));
    const auto& zone = pcb.zones.at(0);
    CHECK(zone.contains({25000, 11500}));
    CHECK_FALSE(zone.contains({25000, 25000}));
    CHECK_FALSE(zone.contains({11000, 11000}));
    for (std::size_t i = 1; i < zone.outline_um.size(); ++i) {
        const Vec2 a = zone.outline_um[i - 1], b = zone.outline_um[i];
        CHECK(norm(a - b) > 0);
        CHECK(std::abs(norm((a + b) * 0.5 - Vec2{25000, 25000}) - 15000) <= kArcChordErrorUm);
    }
    const auto incomplete = rings("(polygon (pts (arc)))" + kCutout);
    REQUIRE(incomplete.size() == 2);
    CHECK(incomplete[0].empty());
    CHECK(incomplete[1] == ring[1]);
}

TEST_CASE("zone cutouts: an incomplete point in a cutout is a parse error", "[zone_cutouts][kicad_pcb]") {
    const auto read = [](const std::string& points) {
        return read_kicad_pcb(board(keepout(kOuter + "(polygon (pts " + points + "))")));
    };
    const std::vector<std::string> arc = {"(start 32 25)", "(mid 25 32)", "(end 18 25)"};
    const std::string rest = " (xy 18 18) (xy 32 18)";
    CHECK(read("(arc " + arc[0] + arc[1] + arc[2] + ")" + rest).zones.at(0).cutouts_um.size() == 1);
    for (std::size_t i = 0; i < 3; ++i) {
        const std::string name = arc[i].substr(0, arc[i].find(' '));
        for (const std::string& bad : {std::string(), name + ")", name + " 2)", name + " 2 x)"}) {
            auto points = arc;
            points[i] = bad;
            INFO(points[0] << points[1] << points[2]);
            CHECK_THROWS_AS(read("(arc " + points[0] + points[1] + points[2] + ")" + rest), ParseError);
        }
    }
    CHECK_THROWS_AS(read("(xy 32)" + rest), ParseError);
    CHECK_THROWS_AS(read("(xy 32 x)" + rest), ParseError);
    // The fuzz target found the first file. Its incomplete arc is in the outline.
    const std::string dir = std::string(KR_SOURCE_DIR) + "/fuzz/regressions/";
    const auto pcb = read_kicad_pcb_file(dir + "zone-cutout-arc.kicad_pcb");
    REQUIRE(pcb.zones.size() == 1);
    CHECK(pcb.zones[0].outline_um.empty());
    CHECK(pcb.zones[0].cutouts_um.empty());
    CHECK_THROWS_AS(read_kicad_pcb_file(dir + "zone-cutout-arc-point.kicad_pcb"), ParseError);
}

TEST_CASE("zone cutouts: the board grade has no false keepout violation", "[zone_cutouts][audit_report]") {
    const auto hits = [](const std::string& body) {
        std::vector<std::string> out;
        for (const auto& id : grade_kicad_pcb(read_kicad_pcb(board(body))).violation_ids)
            if (id.rfind("dru:keepout:", 0) == 0) out.push_back(id);
        return out;
    };
    const std::string free =
        "(segment (start 20 25) (end 30 25) (width 0.2) (layer \"F.Cu\") (net 2) (uuid \"t-in\"))"
        "(via (at 25 28) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 2) (uuid \"v-in\"))";
    const std::string bad =
        "(segment (start 14 20) (end 14 30) (width 0.2) (layer \"F.Cu\") (net 2) (uuid \"t-ring\"))"
        "(via (at 35 35) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 2) (uuid \"v-ring\"))";
    CHECK(hits(keepout(kRing) + free).empty());
    CHECK(hits(keepout(kRing) + bad).size() == 2);
    // An unfilled pour in the cutout is legal, and so is a keepout in the cutout of an unfilled pour.
    const std::string small = "(polygon (pts (xy 20 20) (xy 30 20) (xy 30 30) (xy 20 30)))";
    CHECK(hits(keepout(kRing) + pour(small)).empty());
    CHECK(hits(keepout(kOuter) + pour(small)).size() == 1);
    CHECK(hits(keepout(small) + pour(kRing)).empty());
    CHECK(hits(keepout(small) + pour(kOuter)).size() == 1);
}

TEST_CASE("zone cutouts: only interior copper violates a pour keepout", "[zone_cutouts][audit_report]") {
    const auto hits = [](const std::string& area, const std::string& points) {
        const std::string fill = "(filled_polygon (layer \"F.Cu\") (pts " + points + "))";
        const auto grade = grade_kicad_pcb(read_kicad_pcb(board(area + pour(kOuter + fill))));
        return std::count_if(grade.violation_ids.begin(), grade.violation_ids.end(), [](const auto& id) {
            return id.starts_with("dru:keepout:zone:");
        });
    };
    const auto area = keepout(kRing);
    CHECK(hits(area, "(xy 18 18) (xy 32 18) (xy 32 32) (xy 18 32)") == 0);
    CHECK(hits(area, "(xy 18 18) (xy 32 18) (xy 32 32) (xy 18 32.001)") == 1);
    CHECK(hits(area, "(xy 5 10) (xy 10 10) (xy 10 22) (xy 5 22)") == 0);
    CHECK(hits(area, "(xy 5 10) (xy 10 10) (xy 5 15)") == 0);
    CHECK(hits(area, "(xy 5 25) (xy 45 25) (xy 45 26) (xy 5 26)") == 1);
    CHECK(hits(area, "(xy 40 40) (xy 40 10) (xy 10 10) (xy 10 40)") == 1);
    // The mean of the vertices is in the keepout, but the fill has a keyhole there.
    CHECK(hits(keepout(kCutout), "(xy 10 10) (xy 40 10) (xy 40 18) (xy 32 18) "
                               "(xy 18 18) (xy 18 32) (xy 32 32) (xy 32 18) "
                               "(xy 40 18) (xy 40 40) (xy 10 40)") == 0);
    const auto nested = part("U1", 2, 2, area);
    CHECK(hits(nested, "(xy 11 12) (xy 12 12) (xy 12 14) (xy 11 14)") == 1);
    CHECK(hits(nested, "(xy 18 19) (xy 19 19) (xy 19 23) (xy 18 23)") == 0);
    auto back = area;
    back.replace(back.find("F.Cu"), 4, "B.Cu");
    CHECK(hits(back, "(xy 11 12) (xy 12 12) (xy 12 14) (xy 11 14)") == 0);
}

TEST_CASE("zone cutouts: a shared edge leaves a passage", "[zone_cutouts][geometry][placement_io]") {
    const std::string left = "(polygon (pts (xy 18 18) (xy 25 18) (xy 25 32) (xy 18 32)))";
    const std::string right = "(polygon (pts (xy 25 30) (xy 32 30) (xy 32 20) (xy 25 20)))";
    const std::string notch = "(polygon (pts (xy 10 20) (xy 32 20) (xy 32 30) (xy 10 30)))";
    for (const auto& cuts : {left + right, notch}) {
        const double x = cuts == notch ? 10 : 25;
        const auto ko = keepout(kOuter + cuts);
        const auto e = engine(ko);
        REQUIRE(e.ok());
        CHECK_FALSE(track_blocked(e, {x, 25}));
        CHECK_FALSE(e.is_via_blocked_by_keepout({x * 1000, 25000}, 300, 0, 1));
        CHECK(track_blocked(e, {x, 19}));
        CHECK(e.is_via_blocked_by_keepout({x * 1000, 20100}, 300, 0, 1));
        const auto pcb = read_kicad_pcb(board(ko + part("OPEN", x, 25) + part("RIM", x, 20)));
        CHECK(keepout_collisions(extract_placement_board(pcb)) == std::vector<std::string>{"RIM"});
        const auto shape = pcb.zones.at(0).area();
        CHECK(dist_point_shape({x * 1000, 25000}, shape) == Approx(5000));
        CHECK(dist_segment_shape({x * 1000 - 1000, 25000}, {x * 1000 + 1000, 25000}, shape) == Approx(5000));
        CHECK(dist_shape_shape(Shape::rect(x * 1000 - 500, 24500, x * 1000 + 500, 25500), shape) == Approx(4500));
    }
}

TEST_CASE("zone cutouts: parts are legal in the cutout of a footprint keepout", "[zone_cutouts][placement_io]") {
    // KiCad 10.0.9 finds RING, RIM and AROUND. TOUCH has a common edge with the ring only.
    const std::string big = "(footprint \"T:B\" (layer \"F.Cu\") (uuid \"AROUND\") (at 25 25)"
                            " (property \"Reference\" \"AROUND\") (fp_rect (start -8 -8) (end 8 8) (layer \"F.CrtYd\")))";
    const auto pcb = read_kicad_pcb(board(keepout(kRing) + part("IN", 25, 25) + part("RING", 14, 25) +
                                          part("RIM", 18.5, 25) + part("TOUCH", 19, 29) + big));
    const auto placement = extract_placement_board(pcb);
    CHECK(keepout_collisions(placement) == std::vector<std::string>{"AROUND", "RIM", "RING"});

    // The placer and the router boards of the same input.
    std::vector<std::string> refs;
    for (const auto& v : verify_placement_legality(build_placer_board_from_placement(placement, pcb)).violations)
        if (v.kind == PlacerViolationKind::KeepoutCollision) refs.push_back(v.part_a);
    std::sort(refs.begin(), refs.end());
    CHECK(refs == std::vector<std::string>{"AROUND", "RIM", "RING"});

    const Board routed = build_router_board_from_kicad_pcb(pcb, placement);
    const auto ko = std::find_if(routed.keepouts.begin(), routed.keepouts.end(),
                                 [](const Keepout& k) { return k.name == "KO"; });
    REQUIRE(ko != routed.keepouts.end());
    CHECK(dist_point_shape({25000, -25000}, ko->shape) == Approx(7000));
    CHECK(dist_point_shape({14000, -25000}, ko->shape) == 0.0);
}

TEST_CASE("zone cutouts: round, pad-only and empty parts in a cutout", "[zone_cutouts][placement_io]") {
    const auto body = [](const std::string& ref, double x, const std::string& items) {
        return "(footprint \"T:P\" (layer \"F.Cu\") (uuid \"" + ref + "\") (at " + std::to_string(x) +
               " 25) (property \"Reference\" \"" + ref + "\") " + items + ")";
    };
    const std::string circle = "(fp_circle (center 0 0) (end 1 0) (layer \"F.CrtYd\"))";
    const std::string pad = "(pad \"1\" smd oval (at 0 0) (size 2 1) (layers \"F.Cu\"))";
    const auto placement = extract_placement_board_from_text(board(
        keepout(kRing) + body("C_IN", 19, circle) + body("C_RIM", 18.5, circle) + body("P_IN", 25, pad) +
        body("P_RIM", 18.5, pad) + body("A_IN", 28, "") + body("A_RING", 14, "")));
    CHECK(keepout_collisions(placement) == std::vector<std::string>{"C_RIM"});
}

TEST_CASE("zone cutouts: the pour checks use the cutouts", "[zone_cutouts][board_workflow_checks]") {
    const std::string vias = "(via (at 25 25) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 2) (uuid \"a\"))"
                             "(via (at 14 25) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 2) (uuid \"b\"))";
    const auto pierced = audit_foreign_pour_via_piercing(read_kicad_pcb(board(pour(kRing) + vias)));
    REQUIRE(pierced.entries.size() == 1);
    CHECK(pierced.entries[0].via_index == 1);

    const auto signature = [](const std::string& polygons) {
        return compute_board_zone_signature(read_kicad_pcb(board(pour(polygons)))).zones.at(0);
    };
    const auto full = signature(kOuter);
    const auto ring = signature(kRing);
    CHECK(full.outline_area_um2 == Approx(9e8));
    CHECK(ring.outline_area_um2 == Approx(9e8 - 1.96e8));
    CHECK(ring.outline_vertex_count == 8);
    CHECK(ring.outline_digest != full.outline_digest);
    // The start point and the direction of a ring have no effect. Its position has.
    CHECK(signature(kOuter + "(polygon (pts (xy 18 32) (xy 32 32) (xy 32 18) (xy 18 18)))").outline_digest ==
          ring.outline_digest);
    CHECK(signature(kOuter + "(polygon (pts (xy 19 18) (xy 33 18) (xy 33 32) (xy 19 32)))").outline_digest !=
          ring.outline_digest);
}

TEST_CASE("zone cutouts: the zone writer keeps the cutouts", "[zone_cutouts][kicad_pcb]") {
    const std::string inner = "(polygon (pts (xy 34 12) (xy 38 12) (xy 38 16) (xy 34 16)))";
    const auto pcb = read_kicad_pcb(board(pour(kRing + inner)));
    const std::string text = format_kicad_zone(pcb.zones.at(0));
    std::size_t polygons = 0;
    for (auto at = text.find("(polygon"); at != std::string::npos; at = text.find("(polygon", at + 1)) ++polygons;
    CHECK(polygons == 3);
    CHECK(text.find("(xy 18 18)") != std::string::npos);
    CHECK(format_kicad_zone(read_kicad_pcb(board(text)).zones.at(0)) == text);
}

TEST_CASE("zone cutouts: stitching and IMU distances use the cutouts", "[zone_cutouts][board_workflow_checks]") {
    // The cutout of the own zone gets no via. The cutout of a foreign zone does.
    StitchingClearanceConfig cfg;
    cfg.pitch_um = 4000.0;
    const std::vector<Vec2> seed{{25000, 25000}};
    const std::string whole = "(polygon (pts (xy 1 1) (xy 49 1) (xy 49 49) (xy 1 49)))";
    const auto in_cutout = [](const PlannedStitchVia& v) {
        return v.pos_um.x > 18000 && v.pos_um.x < 32000 && v.pos_um.y > 18000 && v.pos_um.y < 32000;
    };
    const auto own = plan_stitching_vias(read_kicad_pcb(board(pour(whole + kCutout))), "GND", seed, cfg);
    CHECK_FALSE(own.vias.empty());
    CHECK(std::none_of(own.vias.begin(), own.vias.end(), in_cutout));
    const std::string foreign = "(zone (net 2) (net_name \"SIG\") (layer \"B.Cu\") (uuid \"f\") " + kRing + ")";
    const auto other = plan_stitching_vias(read_kicad_pcb(board(pour(whole) + foreign)), "GND", seed, cfg);
    REQUIRE_FALSE(other.vias.empty());
    CHECK(other.vias[0].from_island);
    CHECK(in_cutout(other.vias[0]));

    const std::string imu = "(footprint \"Sensor:ICM42688P\" (layer \"F.Cu\") (uuid \"imu\") (at 25 25)"
                            " (property \"Reference\" \"U1\") (property \"Value\" \"ICM42688P\")"
                            " (pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\") (net 2 \"SIG\")))";
    ImuSpacingOptions opt;
    opt.min_high_current_distance_um = 9000.0;
    const std::vector<NetCurrentSpec> currents = {{"GND", 5.0, 10.0, 25.0, "", ""}};
    const auto near = audit_imu_spacing(read_kicad_pcb(board(pour(kRing) + imu)), currents, opt);
    REQUIRE(near.findings.size() == 1);
    CHECK(near.findings[0].distance_um == Approx(7000));
    opt.min_high_current_distance_um = 6000.0;
    CHECK(audit_imu_spacing(read_kicad_pcb(board(pour(kRing) + imu)), currents, opt).findings.empty());
}

TEST_CASE("zone cutouts: the placer puts a part in the cutout", "[zone_cutouts][placer]") {
    // The keepout leaves only its cutout free.
    PlacerBoard b;
    b.outline_um = {{0, 0}, {50000, 0}, {50000, 50000}, {0, 50000}};
    PlacerKeepout ko;
    ko.name = "ring";
    ko.polygon_um = b.outline_um;
    ko.cutouts_um = {{{30000, 30000}, {36000, 30000}, {36000, 36000}, {30000, 36000}}};
    b.keepouts.push_back(ko);
    PlacerPart p;
    p.ref = "U1";
    p.local_courtyard_um = {-2000, -2000, 2000, 2000};
    PlacerPin pin;
    pin.name = "1";
    pin.pad_radius_um = 400;
    p.pins.push_back(pin);
    b.parts.push_back(p);
    PlacerOptions opts;
    opts.mode = PlacerMode::All;
    const auto placed = place_board(b, {}, opts);
    REQUIRE(placed.ok);
    const Vec2 at = placed.board.parts.at(0).pos_um;
    CHECK(std::abs(at.x - 33000) <= 1000 + 1e-6);
    CHECK(std::abs(at.y - 33000) <= 1000 + 1e-6);

    b.keepouts[0].cutouts_um = {{{30000, 30000}, {36000, 30000}}};
    CHECK_FALSE(validate_placer_board(b, opts));
    b.keepouts[0].cutouts_um.clear();
    CHECK_FALSE(place_board(b, {}, opts).ok);
}

TEST_CASE("zone cutouts: a load in the cutout of a pour has a sole thin path", "[zone_cutouts][board_workflow_checks]") {
    const auto pad = [](const std::string& ref, const std::string& at) {
        return "(footprint \"T:P\" (layer \"F.Cu\") (uuid \"" + ref + "\") (at " + at + ") (property \"Reference\" \"" +
               ref + "\") (pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"GND\")))";
    };
    const std::string parts = pad("J1", "14 14") + pad("U1", "25 25") +
        "(via (at 27 27) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 1) (uuid \"v\"))"
        "(segment (start 14 25) (end 25 25) (width 0.2) (layer \"F.Cu\") (net 1) (uuid \"t\"))"
        "(segment (start 25 25) (end 27 27) (width 1) (layer \"F.Cu\") (net 1) (uuid \"w\"))";
    PowerThinRunOptions opt;
    opt.power_nets = {"GND"};
    const auto runs = [&](const std::string& polygons) {
        return list_power_net_thin_runs(read_kicad_pcb(board(pour(polygons) + parts)), opt).runs;
    };
    REQUIRE(runs(kRing).size() == 1);
    CHECK(runs(kRing)[0].sole_path_to_load);
    REQUIRE(runs(kOuter).size() == 1);
    CHECK_FALSE(runs(kOuter)[0].sole_path_to_load);
}
