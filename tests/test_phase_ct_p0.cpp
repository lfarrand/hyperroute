// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_constraint_matrix.hpp"
#include "kr/z_axis_clearance.hpp"
#include <catch2/catch_test_macros.hpp>
#include "kr/input_sha256.hpp"
#include <catch2/catch_approx.hpp>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>

namespace {
using namespace kr;
using Catch::Approx;

BoardRoom room(std::string path = "Block", Vec2 center = {0, 0}) {
    BoardRoom r{"Cell" + path, path, {}};
    for (Vec2 d : std::vector<Vec2>{{-9000, -9000}, {9000, -9000}, {9000, 9000}, {-9000, 9000}})
        r.boundary_um.push_back(center + d);
    return r;
}

KiCadPcb cell() {
    KiCadPcb b;
    for (int i : {1, 2}) {
        KiCadFootprint fp;
        fp.reference = "R" + std::to_string(i) + "_CH1";
        fp.layer = i == 1 ? "F.Cu" : "B.Cu";
        fp.position_um = i == 1 ? Vec2{-5000, 0} : Vec2{5000, 2000};
        KiCadPad pad;
        pad.footprint_ref = fp.reference;
        pad.pad_number = "1";
        pad.net_name = "BUS1";
        pad.copper_layers = {fp.layer};
        pad.position_um = fp.position_um;
        pad.pad_shape = "circle";
        pad.pad_type = "smd";
        pad.size_um = {1400, 1400};
        fp.pads.push_back(pad);
        b.footprints.push_back(fp);
    }
    KiCadSegment s;
    s.layer = "F.Cu";
    s.net_name = "BUS1";
    s.width_um = 400;
    s.start_um = {-5000, 0};
    s.end_um = {-2000, 0};
    b.segments.push_back(s);
    KiCadArc arc;
    static_cast<KiCadSegment &>(arc) = s;
    arc.start_um = s.end_um;
    arc.mid_um = {0, -2000};
    arc.end_um = {2000, 0};
    b.arcs.push_back(arc);
    s.start_um = arc.end_um;
    s.end_um = {2000, 2000};
    b.segments.push_back(s);
    KiCadVia via;
    via.position_um = s.end_um;
    via.net_name = s.net_name;
    via.start_layer = "F.Cu";
    via.end_layer = "B.Cu";
    via.span_layers = {"F.Cu", "B.Cu"};
    via.size_um = 1000;
    via.drill_um = 500;
    b.vias.push_back(via);
    s.layer = "B.Cu";
    s.start_um = via.position_um;
    s.end_um = {5000, 2000};
    b.segments.push_back(s);
    KiCadZone zone;
    zone.layers = {"B.Cu"};
    zone.net_name = "BUS1";
    zone.outline_um = {{500, 500}, {6500, 500}, {6500, 3500}, {500, 3500}};
    b.zones.push_back(zone);
    return b;
}

std::string emit_board(const std::vector<KiCadPcb> &copies) {
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << R"((kicad_pcb (version 20240108) (generator "pcbnew")
    (general (thickness 1.6))
    (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
    (setup (pad_to_mask_clearance 0))
    (net 0 "")
    (gr_rect (start 5 5) (end 95 95) (stroke (width 0.1) (type default)) (fill none) (layer "Edge.Cuts"))
)";
    int index = 0;
    for (auto &c : copies)
        s << "(net " << ++index << " \"" << c.nets.at(0).name << "\")\n";
    auto point = [&](Vec2 p) { s << p.x / 1000 << " " << p.y / 1000; };
    for (auto &c : copies) {
        auto net = [&](const std::string &name) {
            for (size_t j = 0; j < copies.size(); ++j)
                if (copies[j].nets.at(0).name == name) return j + 1;
            throw std::invalid_argument("foreign net");
        };
        for (auto &f : c.footprints) {
            auto &p = f.pads.at(0);
            s << "(footprint \"Contact\" (layer \"" << f.layer << "\") (at ";
            point(f.position_um);
            s << " " << f.rotation_deg << ") (property \"Reference\" \"" << f.reference
              << "\" (at 0 0) (layer \"F.SilkS\") (hide yes))"
              << " (attr smd) (pad \"1\" smd circle (at 0 0) (size 1.4 1.4) (layers \"" << p.copper_layers.at(0)
              << "\") (net " << net(p.net_name) << " \"" << p.net_name << "\")))\n";
        }
        auto end = [&](const KiCadSegment &t) {
            s << ") (end ";
            point(t.end_um);
            s << ") (width " << t.width_um / 1000 << ") (layer \"" << t.layer << "\") (net " << net(t.net_name)
              << "))\n";
        };
        for (auto &t : c.segments) {
            s << "(segment (start ";
            point(t.start_um);
            end(t);
        }
        for (auto &a : c.arcs) {
            s << "(arc (start ";
            point(a.start_um);
            s << ") (mid ";
            point(a.mid_um);
            end(a);
        }
        for (auto &v : c.vias) {
            s << "(via (at ";
            point(v.position_um);
            s << ") (size " << v.size_um / 1000 << ") (drill " << v.drill_um / 1000 << ") (layers \"" << v.start_layer
              << "\" \"" << v.end_layer << "\") (net " << net(v.net_name) << "))\n";
        }
        for (auto &z : c.zones) {
            s << "(zone (net " << net(z.net_name) << ") (net_name \"" << z.net_name << "\") (layer \"" << z.layers.at(0)
              << "\") (hatch edge 0.5) (connect_pads yes (clearance 0.2)) (min_thickness 0.2)"
                 " (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3)) (polygon (pts ";
            for (auto p : z.outline_um) {
                s << "(xy ";
                point(p);
                s << ")";
            }
            s << ")))\n";
        }
    }
    return s.str() + ")\n";
}

TEST_CASE("Nested channels and both indexed net syntaxes have a unique inverse", "[ct]") {
    RepeatSheet sheet{"Repeat(Repeat(Sensor, 1, 2), 1, 4)", {"U1"}, {"BUS[1..N]", "CH_IN_1..CH_IN_N", "GND"}};
    sheet.shared = {"GND"};
    auto v = compile_channels(sheet);
    REQUIRE(v.size() == 8);
    CHECK(v[7].path == "Sensor/CH4/CH2");
    auto map = channel_mapping(v.front(), v.back());
    CHECK(map.refs.at("U1_CH1") == "U1_CH8");
    CHECK(map.nets.at("BUS[1]") == "BUS[8]");
    CHECK(map.nets.at("CH_IN_1") == "CH_IN_8");
    CHECK(map.nets.at("GND") == "GND");
    sheet.expression = "Repeat(Sensor,1,N)";
    sheet.count = 8;
    sheet.ref_format = "{ref}-{index}";
    CHECK(compile_channels(sheet).back().refs.at("U1") == "U1-8");
    for (auto bad : {"Repeat(A,2,1)", "Repeat(,1,3)", "Repeat(A,x,2)", "Repeat(A,1,3) extra", "Repeat(A,1,3"}) {
        sheet.expression = bad;
        CHECK_THROWS_AS(compile_channels(sheet), std::invalid_argument);
    }
    sheet.expression = "Repeat(A,1,8)";
    sheet.ref_format = "{ref}";
    CHECK_THROWS(compile_channels(sheet));
    sheet.ref_format = "{bad}";
    CHECK_THROWS(compile_channels(sheet));
    sheet.refs.clear();
    sheet.nets = {"BUS[2..7]"};
    CHECK_THROWS(compile_channels(sheet));
    sheet.nets = {"A", "A"};
    CHECK_THROWS(compile_channels(sheet));
    v[1].nets.erase("GND");
    CHECK_THROWS(channel_mapping(v.front(), v[1]));
    v[2].nets["GND"] = "BUS[3]";
    CHECK_THROWS(channel_mapping(v.front(), v[2]));
}

TEST_CASE("Bounded rooms reject concave excursions and include their boundary", "[ct]") {
    BoardRoom r{"R", "Amp", {{0, 0}, {10, 0}, {10, 10}, {6, 10}, {6, 3}, {4, 3}, {4, 10}, {0, 10}}};
    CHECK(r.contains(Vec2{0, 0}));
    CHECK_FALSE(r.contains(Shape::capsule({1, 5}, {9, 5}, 0)));
    CHECK_FALSE(r.contains(Shape::circle({1, 1}, 2)));
    CHECK(r.contains(Shape::rect(1, 1, 9, 2)));
    KiCadArc a;
    a.start_um = {1, 5};
    a.end_um = {9, 5};
    a.mid_um = {5, 9};
    CHECK_FALSE(r.contains(a));
    a.mid_um = {5, 1};
    CHECK(r.contains(a));
    r.boundary_um = {{0, 0}, {5, 5}, {0, 5}, {5, 0}};
    CHECK_THROWS(r.rule_area());
}

TEST_CASE("Four copied rooms preserve connectivity, arcs, barrels and pours in one transaction", "[ct]") {
    auto channels = compile_channels({"Repeat(Driver,1,5)", {"R1", "R2"}, {"BUS1..BUS5"}});
    auto src = room(channels[0].path);
    auto board = cell();
    std::vector<RoomTarget> targets;
    for (int i = 0; i < 4; ++i) {
        Vec2 p{25000. + (i % 2) * 50000, 25000. + (i / 2) * 50000};
        const auto &c = channels.at(static_cast<size_t>(i + 1));
        targets.push_back({c, room(c.path, p), p, i, i >= 2});
    }
    auto copy = [&]() { return copy_room_formats(channels[0], src, {}, board, targets); };
    auto copies = copy();
    REQUIRE(copies.size() == 4);
    for (size_t i = 0; i < copies.size(); ++i) {
        const auto &c = copies[i];
        REQUIRE(c.segments.size() == 3);
        REQUIRE(c.footprints.size() == 2);
        REQUIRE(c.arcs.size() == 1);
        REQUIRE(c.vias.size() == 1);
        REQUIRE(c.zones.size() == 1);
        auto n = "BUS" + std::to_string(i + 2);
        CHECK(c.footprints[0].pads[0].net_name == n);
        CHECK(c.footprints[0].reference == "R1_CH" + std::to_string(i + 2));
        CHECK(c.footprints[0].layer == (i >= 2 ? "B.Cu" : "F.Cu"));
        CHECK(c.arcs[0].net_name == n);
        CHECK(c.zones[0].net_name == n);
        CHECK(c.vias[0].net_name == n);
        CHECK(c.zones[0].contains(c.vias[0].position_um));
        CHECK(norm(c.segments[0].end_um - c.arcs[0].start_um) == 0);
        CHECK(norm(c.segments[1].end_um - c.vias[0].position_um) == 0);
    }
    CHECK(copies[1].footprints[0].rotation_deg == 270);
    CHECK(copies[1].arcs[0].mid_um.x == 77000);
    auto text = emit_board(copies);
    auto parsed = read_kicad_pcb(text);
    CHECK(parsed.vias.size() == 4);
    CHECK(parsed.arcs.size() == 4);
    CHECK(parsed.zones.size() == 4);
    CHECK(parsed.footprints.size() == 8);
    std::cout << "room digest " << input_sha256(text) << "\n";
#ifdef _MSC_VER
    char file[1024] = {};
    size_t len = 0;
    REQUIRE(getenv_s(&len, file, sizeof file, "KR_CT_FIXTURE") == 0);
    const char *path = file;
#else
    const auto *path = std::getenv("KR_CT_FIXTURE");
#endif
    if (path && *path) {
        std::ofstream stream(path, std::ios::binary);
        stream << text;
        stream.close();
        REQUIRE(stream.good());
    }
    auto &z = board.zones[0];
    z.cutouts_um = {{{600, 600}, {800, 600}, {700, 700}}};
    KiCadFilledPolygon fill;
    fill.layer = "B.Cu";
    fill.net_name = "BUS1";
    fill.pts_um = z.outline_um;
    z.filled_polygons.push_back(fill);
    board.vias[0].backdrill_start_layer = "F.Cu";
    board.vias[0].protection.tent_front = ViaFeature::Yes;
    auto mechanical = board.footprints[0].pads[0];
    mechanical.net_name.clear();
    mechanical.pad_number = "2";
    board.footprints[0].pads.push_back(mechanical);
    auto filled = copy();
    CHECK(filled[2].zones[0].filled_polygons[0].net_name == "BUS4");
    CHECK(filled[2].zones[0].filled_polygons[0].layer == "F.Cu");
    CHECK(filled[2].vias[0].backdrill_start_layer == "B.Cu");
    CHECK(filled[2].vias[0].protection.tent_back == ViaFeature::Yes);
    z.net_name = "wrong";
    CHECK_THROWS(copy());
    z.net_name = "BUS1";
    z.filled_polygons[0].net_name = "bad";
    CHECK_THROWS(copy());
    board = cell();
    board.zones[0].outline_um.clear();
    CHECK_THROWS(copy());
    board = cell();
    board.nets.push_back({3, "orphan"});
    CHECK_THROWS(copy());
    board = cell();
    board.footprints.pop_back();
    CHECK_THROWS(copy());
    board = cell();
    board.segments[0].net_name = "bad";
    CHECK_THROWS(copy());
    board = cell();
    board.vias[0].end_layer = "missing";
    CHECK_THROWS(copy());
    board = cell();
    targets.push_back(targets.front());
    CHECK_THROWS(copy());
    targets.pop_back();
    targets.back().anchor_um = {0, 0};
    CHECK_THROWS(copy());
    CHECK(board.footprints[0].reference == "R1_CH1");
}

TEST_CASE("Offline snippet validates the expanded native pinout and protects all bytes", "[ct]") {
    DesignSnippet s;
    s.schematic = "(symbol (property \"Reference\" \"R1\"))";
    s.pcb = R"((kicad_pcb (version 20240108) (generator "pcbnew")
        (layers (0 "F.Cu" signal) (31 "B.Cu" signal)) (net 1 "${signal}")
        (footprint "C" (layer "F.Cu") (at 0 0) (property "Reference" "R1")
        (pad "1" smd circle (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "${signal}")))))";
    s.room = room();
    s.room.overrides["diff_pair_gap"] = "0.25 mm";
    s.pin_nets = {{"R1.1", "${signal}"}};
    RoomNames params{{"signal", "DATA"}}, expected{{"R1.1", "DATA"}};
    auto data = archive_snippet(s);
    CHECK(archive_snippet(s) == data);
    auto result = paste_snippet(data, params, expected);
    CHECK(result.pin_nets == expected);
    CHECK(result.schematic == s.schematic);
    CHECK(result.room.overrides == s.room.overrides);
    CHECK(result.pcb.find("DATA") != std::string::npos);
    CHECK_THROWS(paste_snippet(data, params, {}));
    CHECK_THROWS(paste_snippet(data, {}, expected));
    data.back() ^= 1;
    CHECK_THROWS(paste_snippet(data, params, expected));
    const auto saved = s.pcb;
    s.pcb.insert(s.pcb.rfind(')'),
                 R"((net 2 "other") (segment (start 0 0) (end 1 1) (layer "F.Cu") (width 0.2) (net 2)))");
    CHECK_THROWS(paste_snippet(archive_snippet(s), params, expected));
    s.pcb = saved;
    s.pin_nets = {{"R1.1", "WRONG"}};
    CHECK_THROWS(paste_snippet(archive_snippet(s), params, s.pin_nets));
}

TEST_CASE("Native foil and ply geometry requires independent verification and real barrel depth", "[ct]") {
    auto b = read_kicad_pcb(R"((kicad_pcb (version 20240108) (generator "pcbnew")
        (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
        (setup (stackup (layer "F.Cu" (type "copper") (thickness 0.035))
            (layer "dielectric 1" (type "prepreg") (thickness 0.12) (material "FR4"))
            (layer "B.Cu" (type "copper") (thickness 0.035))))))");
    auto v = cell().vias.front();
    v.uuid = "v";
    auto barrel = z_barrel(v, 600, 350);
    ZCopper pad{"pad", "P", "F.Cu", Shape::circle(v.position_um, 100)};
    auto run = [&](std::set<std::string> verified) {
        return assess_z_clearance(stackup_z_profile(b, verified), {barrel, pad}, {.1, 3});
    };
    std::set<std::string> layers{"F.Cu", "B.Cu"};
    CHECK(run({}).status == AssessmentStatus::Unknown);
    auto good = run(layers);
    REQUIRE(good.status == AssessmentStatus::Pass);
    CHECK(good.findings.at(0).dist_3d_um == Approx(150));
    barrel = z_barrel(v, 400, 350);
    CHECK(run(layers).status == AssessmentStatus::Unknown);
    v.backdrill_start_layer = "F.Cu";
    barrel = z_barrel(v, 600, 350);
    CHECK(run(layers).status == AssessmentStatus::Unknown);
    barrel = z_barrel(v, 600, 350, VerifiedBackdrill{85000, 0});
    CHECK(run(layers).findings.at(0).dz_um == 50);
    b.stackup.dielectrics.front().thickness_um.reset();
    CHECK(run(layers).status == AssessmentStatus::Unknown);
    b.stackup.has_stackup = false;
    CHECK(run(layers).status == AssessmentStatus::Unknown);
}

StackupZProfile stack() {
    StackupZProfile p;
    for (auto name : {"F.Cu", "In1.Cu", "In2.Cu", "B.Cu"}) {
        StackupFoil f;
        f.layer = name;
        f.thickness_um = 35;
        if (f.layer != "B.Cu") f.below = {{"glass", PlyKind::Prepreg, 20, 0, 2}, {"core", PlyKind::Core, 60, 0, 1}};
        p.region.foils.push_back(f);
        p.verified_layers.insert(name);
    }
    return p;
}

TEST_CASE("Z witnesses and withstand use verified dielectric only, including via stubs", "[ct]") {
    auto p = stack();
    ZCopper a{"1", "A", "F.Cu", Shape::rect(0, 0, 2000, 2000)}, b{"2", "B", "In1.Cu", Shape::rect(1000, 0, 3000, 2000)};
    a.potential_v = 600;
    auto run = [&] { return assess_z_clearance(p, {a, b}, {.15, 5}); };
    auto thin = run();
    REQUIRE(thin.status == AssessmentStatus::Fail);
    REQUIRE(thin.findings.size() == 1);
    auto &f = thin.findings.front();
    CHECK(f.clearance_failed);
    CHECK(f.dielectric_failed);
    CHECK(f.dist_3d_um == 100);
    CHECK(f.witness_a_xyz_nm.z == 35000);
    CHECK(f.witness_b_xyz_nm.z == 135000);
    CHECK(f.applied_field_kv_per_mm == 6);
    CHECK(f.overlap_area_mm2 == Approx(2));
    p.region.foils[0].below[0].pressed_um = 100;
    CHECK(run().status == AssessmentStatus::Pass);
    p = stack();
    b.layer = "B.Cu";
    CHECK(run().findings.at(0).dz_um == 370);
    CHECK(run().findings.at(0).applied_field_kv_per_mm == Approx(2));
    a.shape = Shape::circle({1500, 1000}, 250);
    a.end_layer = "In2.Cu";
    auto via = run();
    CHECK(via.findings.at(0).layer_a == "In2.Cu");
    CHECK(via.findings.at(0).dist_3d_um == 100);
    CHECK(via.findings.at(0).overlap_area_mm2 == Approx(.19634954084936));
    a.bottom_cut_nm = 85000;
    CHECK(run().status == AssessmentStatus::Unknown);
    a.cuts_verified = true;
    CHECK(run().findings.at(0).dist_3d_um == 185);
    CHECK(run().findings.at(0).applied_field_kv_per_mm == Approx(4));
    a.bottom_cut_nm = 0;
    a.layer = "In1.Cu";
    CHECK(run().findings.at(0).dz_um == 100);
    b.layer = "F.Cu";
    a.top_cut_nm = 50000;
    CHECK(run().findings.at(0).dz_um == 150);
    a.top_cut_nm = 999999;
    CHECK(run().status == AssessmentStatus::Unknown);
    a.top_cut_nm = 0;
    for (double d : {0., -1., std::numeric_limits<double>::quiet_NaN()}) {
        p.region.foils[0].below[0].pressed_um = d;
        auto r = run();
        REQUIRE(r.status == AssessmentStatus::Unknown);
        CHECK(r.diagnostics.at(0).find("F.Cu -> In1.Cu") != std::string::npos);
        CHECK_FALSE(r.canonical().empty());
    }
    p = stack();
    p.region.foils[0].below.clear();
    CHECK(run().status == AssessmentStatus::Unknown);
    p = stack();
    p.verified_layers.erase("F.Cu");
    CHECK(run().status == AssessmentStatus::Unknown);
    p = stack();
    p.region.foils[0].thickness_um = 0;
    CHECK(run().status == AssessmentStatus::Unknown);
    p = stack();
    b.layer = "absent";
    CHECK(run().status == AssessmentStatus::Unknown);
    p = {};
    CHECK(run().status == AssessmentStatus::Unknown);
    CHECK(assess_z_clearance(stack(), {a}, {-1, 0}).status == AssessmentStatus::Unknown);
}

TEST_CASE("Exact swept copper distances and deterministic canonical findings", "[ct]") {
    ZCopper a{"t1", "A", "In1.Cu", Shape::capsule({0, 0}, {1000, 0}, 50)};
    ZCopper b{"t2", "B", "In2.Cu", Shape::capsule({0, 175}, {1000, 175}, 50)};
    auto measure = [&]() { return assess_z_clearance(stack(), {a, b}, {.13, 3}).findings.at(0); };
    auto diagonal = measure();
    CHECK(diagonal.dist_3d_um == 125);
    CHECK(diagonal.witness_b_xyz_nm.y - diagonal.witness_a_xyz_nm.y == 75000);
    CHECK(diagonal.clearance_failed);
    auto arc = cell().arcs[0];
    a.arc = arc;
    b.shape = Shape::circle({0, -2400}, 125);
    CHECK(measure().dist_3d_um == Approx(125));
    b.shape = Shape::capsule({-100, -2325}, {100, -2325}, 50);
    CHECK(measure().dist_3d_um == Approx(125));
    b.arc = arc;
    CHECK(measure().overlap_area_mm2 == Approx(2.638937829).margin(.000001));
    for (auto *q : {&b.arc->start_um, &b.arc->end_um, &b.arc->mid_um})
        q->x += 2000;
    CHECK(measure().dist_3d_um == 100);
    CHECK(measure().overlap_area_mm2 > 0);
    auto items = std::vector<ZCopper>{a,
                                      b,
                                      {"p", "C", "B.Cu", Shape::rect(-2000, -500, 3000, 500)},
                                      {"v", "D", "F.Cu", Shape::circle({0, 0}, 500), {}, "B.Cu", 300},
                                      {"pad", "E", "In2.Cu", Shape::circle({0, 0}, 300)}};
    auto one = assess_z_clearance(stack(), items, {.1, 3});
    REQUIRE(one.findings.size() == 9);
    std::reverse(items.begin(), items.end());
    auto four = assess_z_clearance(stack(), items, {.1, 3}, 4);
    CHECK(one.findings == four.findings);
    CHECK(one.sha256() == four.sha256());
    std::cout << "Z digest " << one.sha256() << "\n";
    a.arc.reset();
    b.arc.reset();
    a.shape = Shape::polygon({{0, 0}, {2000, 0}, {2000, 2000}, {0, 2000}},
                             {{{500, 500}, {1500, 500}, {1500, 1500}, {500, 1500}}});
    b.shape = Shape::rect(0, 0, 2000, 2000);
    CHECK(measure().overlap_area_mm2 == Approx(3));
    b.shape = Shape::rect(700, 700, 1300, 1300);
    CHECK(measure().dist_3d_um == Approx(std::sqrt(50000.)));
    a.shape = Shape::polygon({});
    CHECK(assess_z_clearance(stack(), {a, b}, {.1, 3}).status == AssessmentStatus::Unknown);
    a.arc = KiCadArc{};
    CHECK(assess_z_clearance(stack(), {a, b}, {.1, 3}).status == AssessmentStatus::Unknown);
}

KiCadDesignRules rules() {
    KiCadDesignRules r;
    r.board_rules.min_track_width_um = 80;
    r.board_rules.min_clearance_um = 80;
    r.board_rules.min_via_annular_width_um = 75;
    r.board_rules.min_via_drill_um = 120;
    for (auto name : {"Bus", "Power"}) {
        KiCadNetClass nc;
        nc.name = name;
        nc.track_width_um = 150;
        nc.clearance_um = 100;
        r.net_classes.push_back(nc);
    }
    r.netclass_assignments = {{"BUS1", {"Bus"}}, {"SUPPLY", {"Power"}}};
    return r;
}
KiCadPcb tracks() {
    KiCadPcb b;
    b.nets = {{1, "BUS1"}, {2, "SUPPLY"}};
    KiCadSegment t;
    t.start_um = {0, 0};
    t.end_um = {1000, 0};
    t.width_um = 200;
    t.net_name = "BUS1";
    t.layer = "F.Cu";
    t.uuid = "a";
    b.segments.push_back(t);
    t.net_name = "SUPPLY";
    t.uuid = "b";
    t.start_um.y = t.end_um.y = 400;
    b.segments.push_back(t);
    return b;
}
TEST_CASE("Shared matrix previews both directions, enforces floors and rejects stale commits", "[ct]") {
    GuiConstraintMatrix m(tracks(), rules(), {}, {}, {}, {{"clearance", 120}});
    constexpr auto sch = MatrixView::Schematic, pcb = MatrixView::PCB;
    const auto initial = m.canonical(pcb);
    CHECK_FALSE(m.undo());
    CHECK_FALSE(m.redo());
    CHECK_FALSE(m.paste("clearance,Bus\nPower,110um").ok());
    auto high = m.paste("clearance,Bus,Power\r\nBus,,0.25mm\r\nPower,250um,\r\n");
    if (high.error) FAIL(high.error->message);
    REQUIRE(high.ok());
    CHECK(high.affected_nets == std::set<std::string>{"BUS1", "SUPPLY"});
    CHECK(high.introduced == std::set<MatrixViolation>{{"clearance", "a", "b", "F.Cu"}});
    CHECK(m.canonical(sch) == initial);
    CHECK(m.revision(sch) == 0);
    CHECK(m.commit(sch, high));
    CHECK_FALSE(m.commit(sch, high));
    CHECK(m.last_editor() == sch);
    CHECK(m.revision(pcb) == 1);
    CHECK(m.canonical(sch) == m.canonical(pcb));
    CHECK(m.explain("clearance", "b", "a").value == 250);
    CHECK(m.explain("clearance", "a", "b").native->effective.effective_um == 250);
    const auto after = m.canonical(pcb);
    std::cout << "matrix digest " << input_sha256(after) << "\n";
    auto low = m.paste("clearance\tPower\nBus\t150um", '\t');
    CHECK(low.resolved == high.introduced);
    CHECK(m.undo());
    CHECK(m.canonical(sch) == initial);
    CHECK_FALSE(m.commit(sch, high));
    CHECK(m.redo());
    CHECK(m.canonical(pcb) == after);
    CHECK_FALSE(m.commit(pcb, low));
    REQUIRE(m.commit(pcb, m.paste("clearance,Bus\nPower,-")));
    CHECK(m.explain("clearance", "a", "b").value == 120);
    CHECK(m.revision(pcb) == m.revision(sch));
    for (auto delim : {',', '\t'})
        for (bool pair : {true, false}) {
            auto text = m.table(pair, delim);
            CHECK(m.paste(text, delim).ok());
            CHECK(m.table(pair, delim) == text);
        }
    for (auto bad : {"", "unknown,x\nz,x", "class,width,width\nBus,1mm,1mm", "class,width\nBus,1mm,x",
                     "clearance,Bus,Power\nBus,,2mm\nPower,1mm,", "class,width\nUnknown,1mm", "class,width\nBus,10um",
                     "class,width\nBus,-1mm", "class,width\nBus,25V", "class,width\nBus,\"abc"})
        CHECK_FALSE(m.paste(bad).ok());
    CHECK_FALSE(m.paste("x", '|').ok());
    CHECK_FALSE(m.paste("class,bogus\nBus,").ok());
    GuiConstraintMatrix floors(tracks(), rules(), {}, {}, {}, {{"min_width", 180}});
    CHECK_FALSE(floors.paste("class,width\nBus,0.1mm").ok());
    CHECK_FALSE(floors.preview_rule({"weak", "Net='BUS1'", "width", "0.1mm"}).ok());
    CHECK_THROWS(m.table(false, ';'));
    auto extended = m.paste(
        "class,min_width,width,max_width,via_drill,annular_ring,diff_pair_width,diff_pair_gap,max_skew,target_zdiff\n"
        "Bus,180um,10mil,300um,150um,80um,210um,130um,25ps,95ohm",
        ',', "F.Cu");
    if (extended.error) FAIL(extended.error->message);
    CHECK(extended.introduced.contains({"width", "a", "", "F.Cu"}));
    REQUIRE(m.commit(pcb, extended));
    CHECK(m.explain("min_width", "a").value == 180);
    CHECK(m.explain("max_width", "a").value == 300);
    CHECK(m.explain("width", "a").value == 254);
    CHECK(m.explain("via_drill", "a").value == 150);
    CHECK(m.explain("annular_ring", "a").value == 80);
    CHECK(m.explain("diff_pair_width", "a").value == 210);
    CHECK(m.explain("diff_pair_gap", "a").value == 130);
    CHECK(m.explain("max_skew", "a").value == 25);
    CHECK(m.explain("target_zdiff", "a").value == 95);
    CHECK(m.paste(m.table(false, '\t', "F.Cu"), '\t', "F.Cu").ok());
    CHECK_FALSE(m.preview({{{"Bus", "min_width", {}, "F.Cu"}, "350um"}}).ok());
    CHECK_FALSE(m.preview({{{"Bus", "via_drill"}, "50um"}}).ok());
    CHECK(m.preview({{{"Bus", "via_drill"}, "50um"}}, true).ok());
    CHECK_FALSE(m.preview({{{"Bus", "width"}, "50um"}}, true).ok());
    CHECK_FALSE(m.paste("class,via_drill\nBus,0.05mm").ok());
    REQUIRE(m.commit(pcb, m.paste("class,via_drill\nBus,0.05mm", ',', {}, true)));
    CHECK(m.explain("via_drill", "b").value == 120);
    REQUIRE(m.commit(sch, m.paste("clearance,Bus\nPower,100um", ',', {}, true)));
    CHECK(m.explain("clearance", "b", "a").value == 100);
    CHECK(m.explain("clearance", "a").value == 120);
    CHECK_FALSE(m.preview_rule({"unsafe", "IsVia", "clearance", "80um"}).ok());
}

TEST_CASE("Live query diagnostics, typed predicates, room scope and winner links", "[ct]") {
    auto b = cell();
    b.vias[0].uuid = "v";
    b.arcs[0].uuid = "arc";
    b.nets = {{1, "BUS1"}, {2, "SUPPLY"}};
    b.footprints[0].pads[0].uuid = "p";
    MatrixObject o{"pair", "SUPPLY", "F.Cu", "track", "", "", "sense"};
    o.geometry = Shape::circle({10000, 0}, 50);
    o.measured = {{"target_zdiff", 100}, {"voltage", 48}, {"width", 254}, {"max_skew", 40}};
    auto r = room();
    GuiConstraintMatrix m(b, rules(), {}, {r}, {o});
    auto ids = [&](std::string_view expr) {
        auto match = m.highlight(expr);
        if (match.error) FAIL(match.error->message + " " + match.error->expected);
        return match.ids;
    };
    CHECK(ids("InRoom('CellBlock') AND InNetClass(\"Bus\") AND OnLayer('F.Cu')").contains("arc"));
    CHECK(ids("NetClass='Bus' AND NOT (Room='CellBlock')").empty());
    CHECK(ids("IsVia() AND Drill>=0.5mm AND via='v'") == std::set<std::string>{"v"});
    CHECK(ids("IsPad AND Pad == '1' AND Footprint='R1_CH1'") == std::set<std::string>{"p"});
    CHECK(ids("IsFootprint").size() == 2);
    CHECK(ids("NetMatches('BUS*') AND IsVia OR IsPad AND Layer != 'B.Cu'") == std::set<std::string>{"p", "v"});
    CHECK(ids("ComponentClass('sense') AND Voltage>40 V AND Zdiff=100ohm AND Width<=10mil AND Width<255um") ==
          std::set<std::string>{"pair"});
    CHECK(ids("Net='SUPPLY' AND Width!=0.1mm").size() == 1);
    auto error = m.highlight("IsPad AND\n  Width > 3 V").error;
    REQUIRE(error);
    CHECK(error->offset == 22);
    CHECK(error->line == 2);
    CHECK(error->column == 13);
    CHECK(error->expected == "um");
    for (auto bad : {"(", "NOT", "IsVia AND", "Width='foo'", "Layer=2mm", "Layer<\"x\"", "NetClass", "InRoom('no)",
                     "IsVia IsPad", "IsPad OR garbage", "Width=1um OR )", "InNetClass('x'", "Missing('x')"})
        CHECK(m.highlight(bad).error);
    CHECK(m.highlight(std::string(70, '(')).error);
    CHECK(m.highlight(std::string(4100, 'a')).error);
    const auto before = m.canonical(MatrixView::PCB);
    MatrixRule rule{"room-limit", "InRoom('CellBlock') AND IsVia", "via_drill", "550um", 2};
    auto delta = m.preview_rule(rule);
    REQUIRE(delta.ok());
    CHECK(delta.affected_nets == std::set<std::string>{"BUS1"});
    CHECK(delta.introduced ==
          std::set<MatrixViolation>{{"via_drill", "v", "", "F.Cu"}, {"via_drill", "v", "", "B.Cu"}});
    CHECK(m.canonical(MatrixView::PCB) == before);
    CHECK(m.commit(MatrixView::Schematic, delta));
    auto commit = [&](MatrixRule edit) { REQUIRE(m.commit(MatrixView::PCB, m.preview_rule(edit))); };
    commit({"other", "IsPad", "via_drill", "600um", 3});
    commit({"low", "IsVia", "via_drill", "300um", 1});
    auto trace = m.explain("via_drill", "v");
    CHECK(trace.winner == rule.id);
    CHECK(trace.decisions.size() == 3);
    CHECK_FALSE(m.preview_rule({"wrong", "IsVia", "via_drill", "10um"}).ok());
    CHECK_FALSE(m.preview_rule({"wrong", "(", "via_drill", "200um"}).ok());
    CHECK_FALSE(m.preview_rule({"wrong", "IsVia", "unknown", "200um"}).ok());
    CHECK_FALSE(m.preview_rule({"", "IsVia", "width", "200um"}).ok());
    auto waived = m.preview_rule({"waived", "IsVia", "via_drill", "100um", 4, true});
    CHECK(waived.resolved == delta.introduced);
    REQUIRE(m.commit(MatrixView::PCB, waived));
    CHECK(m.explain("via_drill", "v").value == 100);
    auto bytes = m.canonical(MatrixView::PCB);
    commit({"waived", "", "", ""});
    CHECK(m.explain("via_drill", "v").winner == "room-limit");
    CHECK(m.undo());
    CHECK(m.canonical(MatrixView::Schematic) == bytes);
    commit({"z", "Zdiff>80ohm", "target_zdiff", "90ohm"});
    CHECK(m.preview_rule({"z", "Zdiff>80ohm", "target_zdiff", "100ohm"}).resolved.size() == 1);
    CHECK(m.preview_rule({"skew", "Net='SUPPLY'", "max_skew", "30ps"}).introduced.size() == 1);
    CHECK(m.preview_rule({"width", "Net='SUPPLY'", "max_width", "250um"}).introduced.size() == 1);
    commit({"gap", "Net='SUPPLY'", "clearance", "10mm"});
    CHECK(m.explain("clearance", "arc", "pair").winner == "gap");
    CHECK(m.explain("clearance", "pair", "arc").winner == "gap");
    CHECK_THROWS(GuiConstraintMatrix(b, rules(), {}, {r, r}));
    CHECK_FALSE(m.preview_rule({"absent", "", "", ""}).ok());
    CHECK(ids("InRoom('unknown')").empty());
    CHECK(ids("InRoom('unknown\\'s room')").empty());
    CHECK(ids("OnLayer('B.Cu') AND IsVia").contains("v"));
    auto back = m.preview_rule({"back", "IsVia AND OnLayer('B.Cu')", "via_drill", "600um", 12});
    REQUIRE(m.commit(MatrixView::PCB, back));
    CHECK(m.explain("via_drill", "v", {}, "F.Cu").value == 100);
    CHECK(m.explain("via_drill", "v", {}, "B.Cu").value == 600);
    r.name = "a'b";
    r.overrides = {{"annular_ring", "150um"}};
    b.vias[0].span_layers.clear();
    b.footprints[0].pads[0].copper_layers = {"*.Cu"};
    b.segments.back().uuid = "back-track";
    GuiConstraintMatrix scoped(b, rules(), {}, {r});
    CHECK(scoped.highlight("IsPad AND Layer='B.Cu'").ids.contains("p"));
    CHECK(scoped.explain("clearance", "v", "back-track").native.has_value());
    CHECK(scoped.explain("annular_ring", "v").value == 150);
    CHECK(scoped.revision(MatrixView::PCB) == 0);
    r.overrides["annular_ring"] = "5um";
    CHECK_THROWS(GuiConstraintMatrix(b, rules(), {}, {r}));
    CHECK_THROWS(GuiConstraintMatrix(b, rules(), {}, {}, {o, o}));
    CHECK_THROWS(GuiConstraintMatrix(b, rules(), {}, {}, {}, {{"width", -1}}));
}

TEST_CASE("The matrix checks each hard limit before it changes a revision", "[ct][matrix]") {
    auto b = tracks();
    KiCadVia via;
    via.uuid = "via";
    via.net_name = "BUS1";
    via.start_layer = "F.Cu";
    via.end_layer = "B.Cu";
    via.drill_um = 300;
    via.size_um = 600;
    b.vias.push_back(via);
    auto native = rules();
    native.board_rules.min_via_diameter_um = 450;
    DruEngineConfig config;
    config.escalation.fab_tier = FabTier::Standard;
    GuiConstraintMatrix m(b, native, config);
    const auto digest = [&] { return input_sha256(m.canonical(MatrixView::PCB)); };
    const auto before = digest();
    for (const std::string field : {"width", "min_width", "max_width", "clearance", "via_size", "via_drill",
                                    "annular_ring", "diff_pair_width", "diff_pair_gap"}) {
        CAPTURE(field);
        for (const auto &p : {m.preview({{{"Bus", field}, "1um"}}), m.paste("class," + field + "\nBus,1um"),
                              m.preview_rule({"bad", "IsVia", field, "2um / 2"})}) {
            REQUIRE(p.error);
            CHECK(p.error->message.find("fabrication") != std::string::npos);
            CHECK(p.error->expected.starts_with(field));
            CHECK_FALSE(m.commit(MatrixView::PCB, p));
            CHECK(digest() == before);
        }
    }
    CHECK_FALSE(m.preview_rule({"bad", "IsPad", "width", "1mm + 2ps"}).ok());
    CHECK_FALSE(m.preview_rule({"bad", "IsPad", "width", "1mm\nclass.a um = 4mm"}).ok());
    CHECK_FALSE(m.preview_rule({"bad\nname", "IsPad", "width", "1mm"}).ok());
    const auto edit = m.paste("class\tvia_size\tmin_width\tdiff_pair_gap\tdiff_pair_width\tcoupled_length\tmax_skew\n"
                              "Bus\t0.7mm\t0.3mm\t0.2mm\t0.2mm\t10mm\t0.025ns", '\t', "F.Cu");
    if (edit.error) FAIL(edit.error->message);
    CHECK(edit.introduced.contains({"via_size", "via", "", "F.Cu"}));
    CHECK(edit.introduced.contains({"min_width", "a", "", "F.Cu"}));
    CHECK(m.violations().empty());
    REQUIRE(m.commit(MatrixView::Schematic, edit));
    CHECK(m.violations() == edit.introduced);
    CHECK(m.explain("via_size", "via").value == 700);
    CHECK(m.explain("via_size", "via", {}, "B.Cu").value != 700);
    CHECK(m.explain("coupled_length", "a").value == 10000);
    CHECK(m.explain("max_skew", "a").value == 25);
    CHECK(m.cell({"Bus", "via_size", "", "F.Cu"}) == "0.7mm");
    CHECK(m.cell({"Bus", "via_size"}).empty());
    const auto after = digest();
    REQUIRE(m.undo());
    CHECK(digest() == before);
    CHECK(m.violations().empty());
    REQUIRE(m.redo());
    CHECK(digest() == after);
    CHECK(m.violations() == edit.introduced);
    auto fix = m.preview_rule({"fix", "IsVia && Layer = 'F.Cu'", "via_size", "0.2mm + 0.4mm"});
    REQUIRE(fix.ok());
    CHECK(fix.resolved.size() == 1);
    REQUIRE(m.commit(MatrixView::PCB, fix));
    CHECK(m.violations().size() == 1);
    CHECK(m.explain("via_size", "via").winner == "fix");
    CHECK(m.canonical(MatrixView::PCB) == m.canonical(MatrixView::Schematic));
}

TEST_CASE("Canvas membership uses the same instance keys as the rule engine", "[ct][matrix]") {
    auto b = cell();
    b.nets = {{1, "BUS1"}};
    b.vias[0].uuid = "v";
    b.footprints[0].pads[0].uuid = "p";
    const auto area = room();
    GuiConstraintMatrix m(b, rules(), {}, {area});
    const auto &engine = m.workbook().engine();
    for (const auto &expr : {"NetClass='Bus'", "Room='CellBlock'", "Layer='F.Cu'", "Pad='1'", "Via='v'",
                             "Footprint='R1_CH1'", "IsVia || (IsPad && !OnLayer('B.Cu'))", "Drill>=500000nm"}) {
        CAPTURE(expr);
        auto expected = engine.match_objects(expr, {area}, m.objects());
        auto actual = m.highlight(expr);
        REQUIRE_FALSE(actual.error);
        CHECK_FALSE(actual.ids.empty());
        CHECK(actual.ids == expected.ids);
        CHECK(actual.instances == expected.instances);
        auto changed = m.preview_rule({"sample", expr, "clearance", "600um"});
        REQUIRE(changed.ok());
        REQUIRE(m.commit(MatrixView::PCB, changed));
        for (const auto &[key, o] : m.objects())
            CHECK((m.explain("clearance", o.id, {}, o.layer).winner == "sample") == actual.instances.contains(key));
    }
    CHECK(m.highlight("IsFootprint").references.size() == 2);
    CHECK(m.highlight("IsPad").pins.size() == 2);
    CHECK(m.highlight("NetClass='Bus'").nets.contains("BUS1"));
    CHECK(m.highlight("Width > 1ns").error->expected == "um");
    CHECK(m.highlight("Net='*'").condition.empty());
    CHECK(m.highlight("Net='BUS1' AND NOT IsVia").condition == "A.NetName == 'BUS1' && !(A.Type == 'Via')");
}
} // namespace
