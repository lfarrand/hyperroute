// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/antenna_placement.hpp"
#include "strict_json.hpp"

#include <catch2/catch_test_macros.hpp>
#include <cstdlib>

namespace {
using namespace kr;
using Policy = AntennaPolicy;
constexpr std::int64_t mm = 1000000;
const AntennaSite top{{10 * mm, 0}, 0, false};
const AntennaScene scene{{0, 0, 40 * mm, 30 * mm}, 1600000, {}};
const std::string board = R"((kicad_pcb (version 20260206) (generator "pcbnew")
 (layers (0 "F.Cu" signal) (4 "In1.Cu" power) (6 "In2.Cu" power) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
 (gr_rect (start 0 0) (end 40 30) (stroke (width 0.1) (type default)) (fill no) (layer "Edge.Cuts"))
))";

AntennaConstraint rule(Policy policy = Policy::AllLayerCopperVoid) {
    AntennaConstraint c;
    c.reference = "ANT1";
    c.part = AntennaPart::Ceramic;
    c.policy = policy;
    c.mount = AntennaMount::Edge;
    c.element = {0, 0, 4 * mm, 2 * mm};
    c.allow_back = true;
    c.turns_mask = 15;
    c.max_overhang = 200000;
    c.max_setback = 100000;
    c.lateral_tolerance = 0;
    c.height = mm;
    c.side_gap = mm;
    c.vertical_gap = 2 * mm;
    c.reference_layer = "In1.Cu";
    c.ground_net = "GND";
    c.return_point = exact::Point{mm, 3 * mm};
    c.margin = 0;
    return c;
}

void fill(KiCadPcb& pcb, std::vector<Vec2> points, std::string face = "In1.Cu") {
    KiCadZone z;
    z.layers = {face};
    z.net_name = "GND";
    z.uuid = "plane";
    z.filled_polygons.push_back({face, "GND", z.uuid, std::move(points), false, {}});
    pcb.zones.push_back(z);
}

void expect(const AntennaPlacementReport& r, std::string kind, std::string id, std::string face,
            std::optional<std::int64_t> deficit) {
    INFO(r.json());
    const AntennaViolation v{kind, id, face, deficit};
    CHECK(std::find(r.violations.begin(), r.violations.end(), v) != r.violations.end());
}

TEST_CASE("Antenna site enumeration exhausts both faces, corners and rotations", "[antenna_placement]") {
    const auto pcb = read_kicad_pcb(board);
    auto c = rule();
    c.mount = AntennaMount::Corner;
    const AntennaPlacementChecker checker(c);
    std::vector<exact::Point> origins;
    std::vector<AntennaSite> expected;
    for (auto x : {0, 4, 20, 36, 40})
        for (auto y : {0, 4, 15, 26, 30}) {
            const exact::Point p{x * mm, y * mm};
            origins.push_back(p);
            for (int t = 0; t < 4; ++t)
                for (bool back : {false, true}) {
                    int start = back ? 4 : 0;
                    if ((t == 0 && y == 0 && (x == start || x == 36 + start)) ||
                        (t == 1 && x == 0 && (y == 4 - start || y == 30 - start)) ||
                        (t == 2 && y == 30 && (x == 4 - start || x == 40 - start)) ||
                        (t == 3 && x == 40 && (y == start || y == 26 + start)))
                        expected.push_back({p, t, back});
                }
        }
    origins.push_back({0, 0});
    std::reverse(origins.begin(), origins.end());
    CHECK(checker.legal_sites(pcb, scene, origins) == expected);
    CHECK(checker.legal_sites(pcb, scene, {{20 * mm, 15 * mm}}).empty());
    expect(checker.check(pcb, scene, top), "corner", "ANT1", "", 10 * mm);
    auto small = scene;
    small.board = {0, 0, mm, mm};
    CHECK(checker.legal_sites(pcb, small, origins).empty());

    c.mount = AntennaMount::CentreEdge;
    c.turns_mask = 1;
    c.allow_back = false;
    AntennaPlacementChecker centre(c);
    CHECK(centre.check(pcb, scene, {{18 * mm, -200000}}).passed());
    expect(centre.check(pcb, scene, {{18 * mm, -200001}}), "overhang", "ANT1", "", 1);
    expect(centre.check(pcb, scene, {{18 * mm + 2, 100001}}), "centre", "ANT1", "", 2);
    expect(centre.check(pcb, scene, {{18 * mm, 100001}}), "setback", "ANT1", "", 1);
    const auto wrong = centre.check(pcb, scene, {{0, 0}, 1, true});
    expect(wrong, "rotation", "ANT1", "", {});
    expect(wrong, "mirror", "ANT1", "", {});
}

TEST_CASE("Antenna void names every layer intrusion and resolves one nm", "[antenna_placement]") {
    auto pcb = read_kicad_pcb(board);
    fill(pcb, {{11000, 1999.999}, {13000, 1999.999}, {13000, 4000}, {11000, 4000}});
    KiCadSegment t;
    t.layer = "B.Cu";
    t.start_um = {9000, 2099.999};
    t.end_um = {15000, 2099.999};
    t.width_um = 200;
    t.uuid = "trace\"1";
    t.net_name = "feed";
    pcb.segments.push_back(t);
    KiCadVia v;
    v.span_layers = {"F.Cu", "In1.Cu"};
    v.position_um = {14099.999, 1000};
    v.size_um = 200;
    v.uuid = "blind";
    pcb.vias.push_back(v);
    KiCadFootprint fp;
    fp.reference = "J1";
    KiCadPad pad;
    pad.copper_layers = {"F.Cu"};
    pad.position_um = {10000, 1000};
    pad.pad_number = "1";
    pad.pad_shape = "rect";
    pad.size_um = {100, 200};
    fp.pads.push_back(pad);
    pcb.footprints.push_back(fp);
    const AntennaPlacementChecker checker(rule());
    const auto r = checker.check(pcb, scene, top);
    REQUIRE(r.violations.size() == 5);
    expect(r, "track", t.uuid, t.layer, 1);
    expect(r, "via", "blind", "In1.Cu", 1);
    expect(r, "via", "blind", "F.Cu", 1);
    expect(r, "pad", "J1.1", "F.Cu", 50000);
    expect(r, "zone", "plane", "In1.Cu", 1);
    detail::JsonValue parsed;
    std::string error;
    REQUIRE(detail::StrictJsonParser(r.json()).parse(parsed, error));
    CHECK(parsed.obj_val.at("violations").arr_val.size() == 5);
    auto zones = parse_kicad_sexpr_list(r.rule_areas);
    REQUIRE(zones.size() == 4);
    for (const auto& z : zones) CHECK(z.find("keepout")->find("copperpour")->atom_at(1) == "not_allowed");

    pcb.footprints.front().pads.front().pad_shape = "circle";
    pcb.vias.front().position_um.x = 14100;
    pcb.segments.front().start_um.y = pcb.segments.front().end_um.y = 2100;
    const auto tangent = checker.check(pcb, scene, top);
    CHECK(tangent.violations.size() == 2);
    pcb.segments.front().width_um = 200.001;
    expect(checker.check(pcb, scene, top), "track", t.uuid, t.layer, 1);
    pcb.segments.front().start_um = {9000, -1000};
    pcb.segments.front().end_um = {15000, 3000};
    expect(checker.check(pcb, scene, top), "track", t.uuid, t.layer, mm);
    auto c = rule();
    c.contacts.push_back({t.uuid, "feed", "B.Cu"});
    const auto allowed = AntennaPlacementChecker(c).check(pcb, scene, top);
    CHECK(allowed.violations.size() == 2);
    auto unnamed = pcb;
    unnamed.segments[0].uuid.clear();
    unnamed.segments[0].top_level_index = 14;
    expect(checker.check(unnamed, scene, top), "track", "track#14", "B.Cu", mm);
    CHECK(allowed.rule_areas.find("(tracks allowed)") != std::string::npos);
    pcb.segments.front().net_name = "other";
    CHECK(AntennaPlacementChecker(c).check(pcb, scene, top).violations.size() == 3);
}

TEST_CASE("Antenna slot and single face transform the layer and exact contour", "[antenna_placement]") {
    auto pcb = read_kicad_pcb(board);
    const AntennaSite site{{1, 4 * mm}, 1, true};
    fill(pcb, {{0, 5000}, {2000, 5000}, {2000, 6000}, {0, 6000}}, "In2.Cu");
    auto c = rule(Policy::SingleLayerClearance);
    c.part = AntennaPart::Printed;
    auto r = AntennaPlacementChecker(c).check(pcb, scene, site);
    CHECK(r.passed());
    CHECK(r.rule_areas.find("(layer \"B.Cu\")") != std::string::npos);
    CHECK(r.rule_areas.find("(xy 0.000001 4.000000) (xy 2.000001 4.000000) (xy 2.000001 8.000000)") !=
          std::string::npos);
    c.policy = Policy::SlotGroundAperture;
    c.margin = 100000;
    r = AntennaPlacementChecker(c).check(pcb, scene, site);
    expect(r, "zone", "plane", "In2.Cu", mm);
    auto copy = board;
    copy.insert(copy.rfind(')'), r.rule_areas);
    auto z = read_kicad_pcb(copy).zones.at(0);
    REQUIRE(z.is_keepout);
    CHECK(z.layers == std::vector<std::string>{"In2.Cu"});
    CHECK(z.outline_um.at(0).x == 0.001);
    pcb.zones[0].filled_polygons.clear();
    expect(AntennaPlacementChecker(c).check(pcb, scene, site), "unfilled", "plane", "In2.Cu", {});
}

TEST_CASE("Antenna patch requires a continuous connected margin including on the back", "[antenna_placement]") {
    auto pcb = read_kicad_pcb(board);
    auto c = rule(Policy::PatchSolidGroundRequired);
    c.margin = 100000;
    c.mount = AntennaMount::Anywhere;
    const AntennaSite p{{10 * mm, mm}};
    const AntennaPlacementChecker checker(c);
    expect(checker.check(pcb, scene, p), "missing_return", "GND", "In1.Cu", {});
    fill(pcb, {{9900, 900}, {14100, 900}, {14100, 5000}, {9900, 5000}});
    auto r = checker.check(pcb, scene, p);
    CHECK(r.passed());
    CHECK(r.rule_areas.empty());
    auto& f = pcb.zones[0].filled_polygons[0];
    f.is_island = true;
    expect(checker.check(pcb, scene, p), "disconnected", "plane", "In1.Cu", {});
    f.is_island = false;
    f.pts_um[0].y = f.pts_um[1].y = 900.001;
    expect(checker.check(pcb, scene, p), "ground_gap", "plane", "In1.Cu", 1);
    f.pts_um = {{9000, 0},     {15000, 0},    {15000, 6000}, {9000, 6000},  {9000, 0}, {11000, 1500},
                {11000, 2500}, {13000, 2500}, {13000, 1500}, {11000, 1500}, {9000, 0}};
    expect(checker.check(pcb, scene, p), "ground_gap", "plane", "In1.Cu", 1100000);
    f.pts_um = {{9000, 0}, {15000, 0}, {15000, 6000}, {9000, 6000}};
    f.layer = "In2.Cu";
    CHECK(checker.check(pcb, scene, {{10 * mm, mm}, 1, true}).passed());
}

TEST_CASE("Antenna counterpoise reports length and width along rotated axes", "[antenna_placement]") {
    auto pcb = read_kicad_pcb(board);
    auto c = rule(Policy::SingleLayerClearance);
    c.counterpoise = AntennaRect{0, 2 * mm, 4 * mm, 12 * mm};
    const AntennaPlacementChecker checker(c);
    const AntennaSite site{{0, 10 * mm}, 1, false};
    fill(pcb, {{2000, 6000}, {11999.999, 6000}, {11999.999, 9900}, {2000, 9900}});
    auto r = checker.check(pcb, scene, site);
    expect(r, "counterpoise_length", "plane", "In1.Cu", 1);
    expect(r, "counterpoise_width", "plane", "In1.Cu", 100000);
    pcb.zones[0].filled_polygons[0].pts_um = {{2000, 6000}, {12000, 6000}, {12000, 10000}, {2000, 10000}};
    CHECK(checker.check(pcb, scene, site).passed());
}

TEST_CASE("Antenna envelopes protect lid, wall, battery, connector and contact gaps", "[antenna_placement]") {
    const auto pcb = read_kicad_pcb(board);
    auto c = rule();
    c.part = AntennaPart::Lds;
    auto crowded = scene;
    const AntennaRect overlap{11 * mm, 0, 13 * mm, mm};
    crowded.obstacles = {{"lid", overlap, 2999999, 4 * mm},
                         {"battery", {0, 0, 9000002, mm}, 0, mm},
                         {"C1", overlap, 1000000, 5000000},
                         {"J2", {15 * mm, 0, 20 * mm, mm}, 0, mm},
                         {"spring", overlap, 3 * mm, 4 * mm}};
    const AntennaPlacementChecker checker(c);
    const auto r = checker.check(pcb, crowded, top);
    REQUIRE(r.violations.size() == 3);
    expect(r, "height", "lid", "", 1);
    expect(r, "side", "battery", "", 2);
    expect(r, "height", "C1", "", 2 * mm);
    std::reverse(crowded.obstacles.begin(), crowded.obstacles.end());
    CHECK(checker.check(pcb, crowded, top).json() == r.json());
    crowded.obstacles[1].xy.x0--;
    expect(checker.check(pcb, crowded, top), "side", "J2", "", 1);
    crowded.obstacles = {{"spring", overlap, -5 * mm, -4599999}};
    CHECK(checker.check(pcb, crowded, top).passed());
    expect(checker.check(pcb, crowded, {{14 * mm, 0}, 0, true}), "height", "spring", "", 1);
}

TEST_CASE("Antenna contract requires explicit dimensions, ground, travel and finish", "[antenna_placement]") {
    std::string spec = R"({
       "schema_version":1,"reference":"A2","part":"StampedPifa","policy":"SingleLayerClearance",
       "mount":"Corner","element":[0,0,4000000,2000000],"turns_mask":1,"allow_back":false,
       "max_overhang":0,"max_setback":0,"lateral_tolerance":0,
       "reference_layer":"In1.Cu","ground_net":"GND","margin":0,"return_point":[1000000,3000000],
       "counterpoise":[0,2000000,4000000,6000000],
       "areas":[{"layer":"In1.Cu","area":[0,2000000,2000000,3000000],"ground":true},
                {"layer":"B.Cu","area":[0,0,4000000,1000000],"ground":false}],
       "contacts":[{"uuid":"p1","net":"rf","layer":"F.Cu"}],
       "spring":{"contact":"spring","required_finish":"gold","actual_finish":"tin",
                 "free_height":1000000,"installed_height":710000,"tolerance":10001,
                 "min_compression":200000,"max_compression":300000},
       "height":1000000,"side_gap":200000,"vertical_gap":500000})";
    auto c = parse_antenna_constraint(spec);
    auto pcb = read_kicad_pcb(board);
    fill(pcb, {{0, 2000}, {5000, 2000}, {5000, 7000}, {0, 7000}});
    const AntennaSite corner{};
    auto r = AntennaPlacementChecker(c).check(pcb, scene, corner);
    expect(r, "over_compression", "spring", "", 1);
    expect(r, "finish", "spring", "", {});
    CHECK(parse_kicad_sexpr_list(r.rule_areas).size() == 2);
    c.spring->installed_height = 790000;
    expect(AntennaPlacementChecker(c).check(pcb, scene, corner), "under_compression", "spring", "", 1);
    c.spring->actual_finish = "gold";
    c.spring->tolerance = 10000;
    CHECK(AntennaPlacementChecker(c).check(pcb, scene, corner).passed());
    c.return_point.reset();
    CHECK_THROWS_AS(AntennaPlacementChecker{c}, std::invalid_argument);
    c = rule();
    c.policy = static_cast<Policy>(42);
    CHECK_THROWS_AS(AntennaPlacementChecker{c}, std::invalid_argument);
    c.policy.reset();
    CHECK_THROWS_AS(AntennaPlacementChecker{c}, std::invalid_argument);
    c = rule();
    c.side_gap = -1;
    CHECK_THROWS_AS(AntennaPlacementChecker{c}, std::invalid_argument);
    CHECK_THROWS_AS(parse_antenna_constraint(spec.substr(0, spec.find(",\"vertical_gap\"")) + "}"),
                    std::invalid_argument);
    spec.replace(spec.find("StampedPifa"), 11, "unknown");
    CHECK_THROWS_AS(parse_antenna_constraint(spec), std::invalid_argument);
}

TEST_CASE("Antenna slot needs a return around the cut, including the corners", "[antenna_placement]") {
    auto c = rule(Policy::SlotGroundAperture);
    c.part = AntennaPart::Printed;
    c.mount = AntennaMount::Anywhere;
    CHECK_THROWS_AS(AntennaPlacementChecker{c}, std::invalid_argument);
    c.margin = 100000;
    const AntennaPlacementChecker checker(c);
    const AntennaSite site{{10 * mm, 5 * mm}};
    auto pcb = read_kicad_pcb(board);
    expect(checker.check(pcb, scene, site), "missing_return", "GND", "In1.Cu", {});
    fill(pcb, {{9000, 4000},
               {15000, 4000},
               {15000, 9000},
               {9000, 9000},
               {9000, 4000},
               {10000, 5000},
               {10000, 7000},
               {14000, 7000},
               {14000, 5000},
               {10000, 5000},
               {9000, 4000}});
    const auto report = checker.check(pcb, scene, site);
    INFO(report.json());
    CHECK(report.passed());
    auto& points = pcb.zones[0].filled_polygons[0].pts_um;
    points[7].x += 0.001;
    expect(checker.check(pcb, scene, site), "ground_gap", "plane", "In1.Cu", 1);
    points[7].x -= 0.002;
    expect(checker.check(pcb, scene, site), "zone", "plane", "In1.Cu", 1);
}

TEST_CASE("Antenna void distinguishes remote arcs and rounded pad corners", "[antenna_placement]") {
    auto pcb = read_kicad_pcb(board);
    auto c = rule(Policy::SingleLayerClearance);
    const AntennaPlacementChecker checker(c);
    KiCadArc arc;
    arc.layer = "F.Cu";
    arc.start_um = {5000, 1000};
    arc.mid_um = {6000, 2000};
    arc.end_um = {7000, 1000};
    arc.uuid = "arc";
    arc.width_um = 200;
    pcb.arcs.push_back(arc);
    KiCadFootprint fp;
    fp.reference = "J2";
    KiCadPad pad;
    pad.pad_number = "1";
    pad.copper_layers = {"F.Cu"};
    pad.pad_shape = "roundrect";
    pad.size_um = {400, 400};
    pad.roundrect_rratio = 0.25;
    pad.position_um = {9810, 2190};
    fp.pads.push_back(pad);
    pcb.footprints.push_back(fp);
    CHECK(checker.check(pcb, scene, top).passed());
    pcb.arcs[0].mid_um = {11000, 2000};
    pcb.footprints[0].pads[0].position_um = {9800.001, 1000};
    auto result = checker.check(pcb, scene, top);
    expect(result, "unassessed_arc", "arc", "F.Cu", {});
    expect(result, "pad", "J2.1", "F.Cu", 1);
    pcb.footprints[0].pads[0].pad_shape = "custom";
    expect(checker.check(pcb, scene, top), "unassessed_pad", "J2.1", "F.Cu", {});
}

const std::string clean = R"({"kicad_version":"10.0.9","coordinate_units":"mm","ignored_checks":[],
                              "violations":[],"unconnected_items":[]})";

TEST_CASE("Antenna reservation refuses new DRC and duplicate reservations", "[antenna_placement]") {
    auto c = rule();
    c.part = AntennaPart::CoaxLaunch;
    AntennaPlacementChecker checker(c);
    auto saved = [](ZoneRefillInput in, ZoneCheck, std::stop_token) { return ZoneRefillOutput{in.board, clean}; };
    auto copy = checker.reserve({board, {}, {}}, scene, top, saved);
    CHECK(read_kicad_pcb(copy).zones.size() == 4);
    CHECK_THROWS_AS(checker.reserve({copy, {}, {}}, scene, top, saved), std::invalid_argument);
    CHECK_THROWS_AS(checker.reserve({board, {}, {}}, scene, {{10 * mm, mm}}, saved), std::invalid_argument);
    auto fault = [](ZoneRefillInput in, ZoneCheck, std::stop_token) {
        auto report = clean;
        if (in.board != board)
            report.insert(report.find("[]", report.find("violations")) + 1,
                          R"({"severity":"error","type":"clearance","items":[]})");
        return ZoneRefillOutput{in.board, report};
    };
    CHECK_THROWS_AS(checker.reserve({board, {}, {}}, scene, top, fault), std::invalid_argument);
}

TEST_CASE("Antenna rule area clears an inner pour on two KiCad refills", "[antenna_placement][antenna_live]") {
#ifdef _WIN32
    std::size_t n = 0;
    if (getenv_s(&n, nullptr, 0, "KR_TEST_ZONE_REFILL") || n <= 1) SKIP("Set KR_TEST_ZONE_REFILL for KiCad.");
#else
    if (!std::getenv("KR_TEST_ZONE_REFILL")) SKIP("Set KR_TEST_ZONE_REFILL for KiCad.");
#endif
    auto text = board;
    text.insert(text.rfind(')'), R"(
 (footprint "Ground" (layer "F.Cu") (at 4 4)
  (property "Reference" "P1" (at 0 0) (layer "F.SilkS") (hide yes))
  (attr through_hole board_only)
  (pad "1" thru_hole circle (at 0 0) (size 1.5 1.5) (drill 0.7) (layers "*.Cu" "*.Mask") (net "GND")))
 (zone (net "GND") (layer "In1.Cu") (uuid "00000000-0000-4000-8000-000000000001")
  (hatch edge 0.5) (connect_pads yes (clearance 0.2)) (min_thickness 0.2)
  (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3))
  (polygon (pts (xy 1 1) (xy 39 1) (xy 39 29) (xy 1 29)))
  (filled_polygon (layer "In1.Cu") (pts (xy 1 1) (xy 39 1) (xy 39 29) (xy 1 29))))
)");
    auto c = rule();
    c.part = AntennaPart::Fpc;
    const AntennaPlacementChecker checker(c);
    CHECK_FALSE(checker.check(read_kicad_pcb(text), scene, top).passed());
    const auto copy = checker.reserve({text, {}, {}}, scene, top);
    const auto pcb = read_kicad_pcb(copy);
    REQUIRE(pcb.zones.size() == 5);
    CHECK(checker.check(pcb, scene, top).passed());
    const auto drc = check_saved_board({copy, {}, {}}, kicad_zone_runner());
    CHECK(drc.violations.empty());
    CHECK(drc.opens.empty());
}
}  // namespace
