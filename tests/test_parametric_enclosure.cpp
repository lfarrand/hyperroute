// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/parametric_enclosure.hpp"
#include "strict_json.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <catch2/catch_test_macros.hpp>

#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace {
using namespace kr;
using Catch::Approx;
using Author = ParametricEnclosureAuthor;
constexpr auto rectangle = "(gr_rect (start 0 0) (end 80 50) (layer Edge.Cuts))";
constexpr auto asymmetric =
    R"((gr_poly (pts (xy 0 0)(xy 0 50)(xy 30 50)(xy 30 25)(xy 80 25)(xy 80 0)) (layer Edge.Cuts)))";

KiCadPcb board(const std::string& shape = rectangle, const std::string& parts = "") {
    return read_kicad_pcb("(kicad_pcb (version 20240108) (general (thickness 1.6)) " + shape + parts + ")");
}

KiCadFootprint& part(KiCadPcb& pcb, std::string ref, double x, double y, bool back = false) {
    auto& fp = pcb.footprints.emplace_back();
    fp.position_um = {x * 1000, y * 1000};
    fp.reference = ref;
    fp.layer = back ? "B.Cu" : "F.Cu";
    return fp;
}

void hole(KiCadPcb& pcb, std::string ref, double x, double y, double drill = 3.2) {
    auto& fp = part(pcb, ref, x, y);
    fp.library_id = "MountingHole";
    auto& p = fp.pads.emplace_back();
    p.position_um = fp.position_um;
    p.pad_number = "1";
    p.drill_um = drill * 1000;
}

void closed(const ParametricEnclosure& r) {
    for (auto half : {&r.base, &r.lid}) {
        const auto& v = half->verification;
        CHECK(v.boundary_edges == 0);
        CHECK(v.non_manifold_edges == 0);
        CHECK(v.non_manifold_vertices == 0);
        CHECK(v.degenerate_triangles == 0);
        CHECK(v.volume_mm3 > 0);
        CHECK(v.valid());
        CHECK(v.bounds_match);
    }
}

TEST_CASE("Offset, split and closed wall volume retain the board frame", "[enclosure]") {
    EnclosureOptions o;
    o.lip_height_mm = 0;
    auto r = Author::build(board(), o);
    closed(r);
    CHECK(r.base.verification.euler == 2);
    CHECK(r.base.verification.bounds == EnclosureBounds{{{-3, -3, 0}, {83, 53, 14}}});
    CHECK(r.lid.verification.bounds[1][2] == Approx(26.4));
    double ring = 86 * 56 - 81.2 * 51.2;
    CHECK(r.base.verification.volume_mm3 == Approx(86 * 56 * 2.4 + ring * 11.6));
    CHECK(r.lid.verification.volume_mm3 == Approx(86 * 56 * 2.4 + ring * 10));
    auto lip = Author::build(board());
    CHECK(lip.base.verification.bounds[1][2] == 15);
    CHECK(lip.base.verification.volume_mm3 > r.base.verification.volume_mm3);
    CHECK(lip.lid.verification.volume_mm3 < r.lid.verification.volume_mm3);
    int i = 0;
    for (double d : {1.04, 1.20, 1.27, 1.01, 2.70}) {
        o.material = static_cast<EnclosureMaterial>(i++);
        auto a = Author::build(board(), o);
        CHECK(a.lid.mass_g == Approx(r.lid.verification.volume_mm3 * d / 1000));
    }
}

TEST_CASE("Asymmetric, oblique and rounded contours remain closed", "[enclosure]") {
    auto a = Author::build(board(asymmetric));
    closed(a);
    for (auto& f : a.lid.mesh)
        for (auto p : f) CHECK_FALSE((p[0] > 33 && p[1] > 28));
    EnclosureOptions o;
    o.fillet = true;
    auto b = Author::build(board(asymmetric), o);
    closed(b);
    CHECK(b.base.verification.volume_mm3 < a.base.verification.volume_mm3);
    closed(Author::build(board("(gr_rect (start 0 0)(end 80 50)(radius 5)(layer Edge.Cuts))")));
    closed(
        Author::build(board("(gr_poly (pts (xy 0 0)(xy 30 0)(xy 60 0)(xy 44 45)(xy 20 36))(layer Edge.Cuts))")));
    closed(
        Author::build(board(std::string(rectangle) + "(gr_circle (center 10 10)(end 12 10)(layer Edge.Cuts))")));
}

TEST_CASE("Actual drills anchor the insert pilot and moving one preserves the others", "[enclosure]") {
    auto pcb = board(asymmetric);
    hole(pcb, "H1", 10, 10, 2.2);
    hole(pcb, "H2", 20, 10, 2.7);
    hole(pcb, "H3", 45, 10);
    hole(pcb, "H4", 70, 10, 4.3);
    auto a = Author::build(pcb);
    closed(a);
    REQUIRE(a.bosses.size() == 4);
    const std::array names{"M2", "M2.5", "M3", "M4"};
    for (size_t i = 0; i < 4; ++i) {
        auto b = a.bosses[i];
        CHECK(b.screw == names[i]);
        CHECK(norm(b.centre_mm - pcb.footprints[i].pads[0].position_um * .001) <= .001);
        CHECK(b.od_mm - b.pilot_mm >= 3);
        Box bounds;
        for (auto& f : a.base.mesh)
            for (auto p : f) {
                Vec2 v{p[0], p[1]};
                if (p[2] == a.pcb_bottom_mm && std::abs(norm(v - b.centre_mm) - b.pilot_mm / 2) < 1e-6)
                    bounds.add(v);
            }
        REQUIRE_FALSE(bounds.empty());
        CHECK(norm(Vec2{(bounds.x0 + bounds.x1) / 2, (bounds.y0 + bounds.y1) / 2} - b.centre_mm) <= .001);
    }
    pcb.footprints[0].pads[0].position_um.y += 24567;
    auto moved = Author::build(pcb);
    closed(moved);
    CHECK(moved.bosses[0].centre_mm.y == Approx(34.567));
    CHECK(moved.bosses[1].centre_mm.y == 10);
    CHECK(moved.lid.mesh == a.lid.mesh);
}

TEST_CASE("Recessed USB-C and side SMA align with the edge and the swept plug clears the boss", "[enclosure]") {
    auto pcb = board(asymmetric, R"(
      (footprint "Port" (layer "F.Cu") (at 20 0.5)
        (property "Reference" "J1") (property "EnclosureBody" "8 4 3")
        (property "EnclosurePort" "USB-C 9 4 1.5 6 1.8"))
      (footprint "Port" (layer "F.Cu") (at 79 12)
        (property "Reference" "J2") (property "EnclosureBody" "4 5 5")
        (property "EnclosurePort" "SMA 7 8 4 5 4")))");
    hole(pcb, "H1", 10, 10);
    auto r = Author::build(pcb);
    closed(r);
    REQUIRE(r.cutouts.size() == 2);
    CHECK(r.cutouts[0].centre_mm.x == 20);
    CHECK(r.cutouts[0].centre_mm.y == 0);
    CHECK(r.cutouts[0].width_mm == Approx(9.6));
    CHECK(r.cutouts[0].recess_mm == Approx(1.2));
    CHECK(r.cutouts[1].centre_mm.x == 80);
    CHECK(r.cutouts[1].centre_mm.y == 12);
    CHECK(r.cutouts[1].recess_mm == 0);
    CHECK(r.collisions.empty());
    CHECK(r.base.verification.euler == 0);
    bool pocket = false;
    for (auto& f : r.base.mesh)
        for (auto p : f)
            if (std::abs(p[1] + 1.8) < 1e-7 && std::abs(p[0] - 14.7) < 1e-7) pocket = true;
    CHECK(pocket);
    pcb.footprints.back().pads[0].position_um = {20000, 8000};
    EnclosureOptions o;
    o.ports["J1"] = {EnclosurePort::USB_C, 9, 4, 0, 6, 1.8};
    REQUIRE_THROWS_WITH(Author::build(pcb, o), "Plug J1 intersects boss H1");
    o.ports["J1"].plug_depth_mm = 1;
    closed(Author::build(pcb, o));
}

TEST_CASE("Clearance uses front, back, rotated walls and adjustable standoff", "[enclosure]") {
    auto pcb = board();
    part(pcb, "C1", 30, 30);
    part(pcb, "C2", 20, 20, true);
    part(pcb, "U1", .4, 36).rotation_deg = 90;
    hole(pcb, "H", 10, 10);
    EnclosureOptions o;
    o.bodies = {{"C1", {3, 4, 18.75}}, {"C2", {5, 3, 5}}, {"U1", {5, 4, 2}}};
    auto a = Author::build(pcb, o);
    REQUIRE(a.collisions.size() == 2);
    CHECK(a.collisions[0].reference == "C1");
    CHECK(a.collisions[0].interference_mm == Approx(2.75));
    CHECK(a.collisions[1].reference == "U1");
    CHECK(a.collisions[1].interference_mm == Approx(1));
    CHECK(a.bosses.front().height_mm == 5.5);
    o.auto_standoff = false;
    auto b = Author::build(pcb, o);
    REQUIRE(b.collisions.size() == 3);
    CHECK(b.collisions[1].surface == "floor");
    CHECK(b.collisions[1].interference_mm == Approx(1));
}

TEST_CASE("Invalid outlines and incomplete annotations fail closed", "[enclosure]") {
    for (auto shape : {"", "(gr_line (start 0 0)(end 4 0)(layer Edge.Cuts))",
                       "(gr_poly (pts (xy 0 0)(xy 20 20)(xy 0 20)(xy 20 0))(layer Edge.Cuts))",
                       "(gr_poly (pts (xy 0 0)(xy 30 0)(xy 30 20)(xy 12 20)(xy 12 6)(xy 10 6)(xy 10 20)(xy 0 "
                       "20))(layer Edge.Cuts))"})
        CHECK_THROWS_AS(Author::build(board(shape)), std::invalid_argument);
    CHECK_THROWS_AS(
        Author::build(board(std::string(rectangle) + "(gr_rect (start 90 90)(end 100 100)(layer Edge.Cuts))")),
        std::invalid_argument);
    auto missing = board(rectangle, R"((footprint "socket" (layer "F.Cu")(at 20 1)
        (property "Reference" "J1")(property "EnclosurePort" "RJ45")))");
    CHECK_THROWS_WITH(Author::build(missing), "Missing or invalid enclosure dimensions for J1");
    auto pcb = board();
    part(pcb, "J1", 20, 1);
    EnclosureOptions o;
    CHECK_THROWS_AS(Author::build(pcb, o), std::invalid_argument);
    o.bodies["J1"] = {5, 4, 3};
    o.ports["J1"] = {};
    CHECK_THROWS_WITH(Author::build(pcb, o), "Missing connector envelope J1");
    o.ports["J1"] = {EnclosurePort::SMA, 7, 7, 3, 5, 4};
    CHECK_THROWS_WITH(Author::build(pcb, o), "Thin split ligament");
    o.ports["J1"].centre_above_face_mm = 18;
    CHECK_THROWS_WITH(Author::build(pcb, o), "Vertical ligament J1");
    o.ports["J1"].centre_above_face_mm = 2;
    pcb.footprints[0].position_um.x = 1000;
    CHECK_THROWS_WITH(Author::build(pcb, o), "Corner ligament J1");
    o.wall_thickness_mm = .7;
    CHECK_THROWS_WITH(Author::build(pcb, o), "Invalid wall or material");
    o.wall_thickness_mm = 2;
    CHECK_THROWS_WITH(Author::build(board(), o), "Unbound connector J1");
    o.ports.clear();
    o.bodies.clear();
    CHECK_THROWS_WITH(Author::build(board(), o), "Thin lip");
    o.fit_mm = std::numeric_limits<double>::quiet_NaN();
    CHECK_THROWS_AS(Author::build(board(), o), std::invalid_argument);
}

TEST_CASE("Boss and port manufacturability failures cannot produce meshes", "[enclosure]") {
    auto pcb = board();
    hole(pcb, "H1", 5, 6);
    EnclosureOptions o;
    o.boss_od_mm = 6;
    CHECK_THROWS_WITH(Author::build(pcb, o), "Boss wall below 1.5 mm on H1");
    o.boss_od_mm = 0;
    hole(pcb, "H2", 8, 8);
    CHECK_THROWS_WITH(Author::build(pcb, o), "Overlapping bosses on H2");
    pcb.footprints[1].pads[0].position_um = {1000, 1000};
    CHECK_THROWS_WITH(Author::build(pcb, o), "Boss intersects wall on H2");
    pcb.footprints[1].pads[0].drill_is_oval = true;
    CHECK_THROWS_AS(Author::build(pcb, o), std::invalid_argument);
    pcb = board();
    part(pcb, "VENT", 35, 1);
    o.bodies["VENT"] = {1, 1, 1};
    o.ports["VENT"] = {EnclosurePort::Vent, 2, 4, 11, 0, 0, 0, 5, 4};
    auto r = Author::build(pcb, o);
    closed(r);
    CHECK(r.lid.verification.euler == -8);
    REQUIRE(r.cutouts.size() == 5);
    CHECK(r.cutouts.front().centre_mm.x == 27);
    CHECK(r.cutouts.back().centre_mm.x == 43);
    o.ports["VENT"].pitch_mm = 3;
    CHECK_THROWS_WITH(Author::build(pcb, o), "Thin vent rib VENT");
    o.ports["VENT"].pitch_mm = 4;
    part(pcb, "LED", 46, 1);
    o.bodies["LED"] = {1, 1, 1};
    o.ports["LED"] = {EnclosurePort::LightPipe, 2, 2, 10, 1, 4};
    CHECK_THROWS_WITH(Author::build(pcb, o), "Cutout ligament LED");
    pcb.footprints.back().position_um.x = 60000;
    pcb.footprints.back().layer = "B.Cu";
    o.ports["LED"].centre_above_face_mm = 1;
    auto b = Author::build(pcb, o);
    CHECK(b.cutouts.back().z_mm == Approx(b.pcb_bottom_mm - 1));
}

TEST_CASE("Verifier distinguishes edge, vertex, orientation, bounds and volume failures", "[enclosure]") {
    EnclosureMesh m = Author::build(board()).base.mesh;
    CHECK_FALSE(Author::verify({}).valid());
    CHECK_FALSE(Author::verify(m, EnclosureBounds{}).bounds_match);
    for (auto& f : m) std::swap(f[0], f[1]);
    CHECK(Author::verify(m).volume_mm3 < 0);
    std::swap(m[0][0], m[0][1]);
    CHECK(Author::verify(m).non_manifold_edges == 3);
    m.push_back(m.front());
    CHECK_FALSE(Author::verify(m).valid());
    m.pop_back();
    m.pop_back();
    CHECK(Author::verify(m).boundary_edges == 3);
    m[0][0] = m[0][1];
    CHECK(Author::verify(m).degenerate_triangles > 0);
    m[0][0][2] = std::numeric_limits<double>::infinity();
    CHECK_FALSE(Author::verify(m).valid());
    EnclosurePoint a{}, b{1, 0, 0}, c{0, 1, 0}, d{0, 0, 1};
    EnclosureMesh pair{{a, c, b}, {a, b, d}, {a, d, c}, {b, c, d}};
    REQUIRE(Author::verify(pair).valid());
    for (int i = 0; i < 4; ++i) {
        auto f = pair[i];
        for (auto& p : f)
            for (auto& x : p) x = -x;
        std::swap(f[0], f[1]);
        pair.push_back(f);
    }
    auto v = Author::verify(pair);
    CHECK(v.components == 2);
    CHECK(v.non_manifold_vertices == 1);
    CHECK_FALSE(v.valid());
}

EnclosureMesh decode_text(const std::string& data, bool obj) {
    std::istringstream input(data);
    std::string line;
    std::vector<EnclosurePoint> points;
    EnclosureMesh mesh;
    while (std::getline(input, line)) {
        std::istringstream row(line);
        std::string tag;
        row >> tag;
        if (tag == (obj ? "v" : "vertex")) {
            auto& p = points.emplace_back();
            REQUIRE(bool(row >> p[0] >> p[1] >> p[2]));
        } else if (obj && tag == "f") {
            size_t i = 0, j = 0, k = 0;
            REQUIRE(bool(row >> i >> j >> k));
            mesh.push_back({points.at(i - 1), points.at(j - 1), points.at(k - 1)});
        } else if (!obj && tag == "endfacet") {
            REQUIRE(points.size() == 3);
            mesh.push_back({points[0], points[1], points[2]});
            points.clear();
        }
    }
    return mesh;
}

EnclosureMesh decode_binary(const std::string& data) {
    size_t pos = 80;
    auto word = [&] {
        uint32_t v = 0;
        for (int k = 0; k < 32; k += 8) v |= uint32_t(static_cast<unsigned char>(data.at(pos++))) << k;
        return v;
    };
    EnclosureMesh result(word());
    REQUIRE(data.size() == 84 + 50 * result.size());
    for (auto& f : result) {
        pos += 12;
        for (auto& p : f)
            for (auto& x : p) x = std::bit_cast<float>(word());
        pos += 2;
    }
    return result;
}

TEST_CASE("Reopened OBJ, both STL encodings and JSON reproduce both solids", "[enclosure]") {
    auto pcb = board(asymmetric);
    hole(pcb, "H1", 12, 12);
    part(pcb, "J1", 40, 1);
    part(pcb, "X1", 50, 15);
    EnclosureOptions o;
    o.bodies = {{"J1", {9, 4, 3}}, {"X1", {2, 2, 20}}};
    o.ports["J1"] = {EnclosurePort::HDMI, 10, 4, 2, 3, 2};
    auto r = Author::build(pcb, o);
    auto copy = Author::build(pcb, o);
    REQUIRE(r.json() == copy.json());
    detail::JsonValue root;
    std::string error;
    REQUIRE(detail::StrictJsonParser(r.json()).parse(root, error));
    CHECK(root.obj_val.at("collisions").arr_val.at(0).obj_val.at("ref").str_val == "X1");
    for (bool base : {true, false}) {
        auto& half = base ? r.base : r.lid;
        auto& other = base ? copy.base : copy.lid;
        CHECK(half.ascii_stl() == other.ascii_stl());
        CHECK(half.obj() == other.obj());
        CHECK(half.binary_stl() == other.binary_stl());
        auto stl = decode_text(half.ascii_stl(), false), obj = decode_text(half.obj(), true);
        CHECK(stl == half.mesh);
        CHECK(obj == half.mesh);
        auto binary = Author::verify(decode_binary(half.binary_stl()));
        REQUIRE(binary.valid());
        CHECK(binary.volume_mm3 == Approx(half.verification.volume_mm3).epsilon(1e-5));
        EnclosureMesh json;
        for (auto& triangle : root.obj_val.at(base ? "base" : "lid").obj_val.at("triangles").arr_val) {
            auto& f = json.emplace_back();
            for (size_t j = 0; j < 3; ++j)
                for (size_t k = 0; k < 3; ++k) f[j][k] = triangle.arr_val.at(j).arr_val.at(k).num_val;
        }
        CHECK(json == half.mesh);
        CHECK(Author::verify(json, half.verification.bounds).valid());
    }
}

TEST_CASE("Native fabrication drawing, height and plated mount ignore satellite drills", "[enclosure]") {
    auto pcb = board(rectangle, R"(
       (footprint "MountingHole:M3" (layer "F.Cu")(at 20 20)
        (property "Reference" "MH1")
        (pad "1" thru_hole circle (at 0 0) (size 7 7) (drill 3.2) (layers "*.Cu"))
        (pad "1" thru_hole circle (at 2.5 0) (size 0.7 0.7) (drill 0.3) (layers "*.Cu")))
       (footprint "Sensor" (layer "F.Cu") (at 40 20)
        (property "Reference" "U1") (property "Height" "18 mm")
        (fp_rect (start -2 -1) (end 2 1) (layer "F.Fab"))))");
    auto r = Author::build(pcb);
    REQUIRE(r.bosses.size() == 1);
    CHECK(r.bosses[0].screw == "M3");
    REQUIRE(r.collisions.size() == 1);
    CHECK(r.collisions[0].interference_mm == Approx(2));
    auto blank = board(rectangle, R"((footprint "Socket" (layer "F.Cu") (at 36 2)
        (property "Reference" "J1") (property "EnclosureBody" "6 6 6") (property "EnclosurePort" "")))");
    CHECK_THROWS_WITH(Author::build(blank), "Missing or invalid enclosure dimensions for J1");
}

TEST_CASE("Only the shoulders of a rotated body overlap the cutout jambs", "[enclosure]") {
    auto pcb = board();
    part(pcb, "U1", 20, 0).rotation_deg = 45;
    EnclosureOptions o;
    o.bodies["U1"] = {4, 4, 3};
    o.ports["U1"] = {EnclosurePort::TerminalBlock, 2, 4, 1.5, 2, 3};
    auto r = Author::build(pcb, o);
    REQUIRE(r.collisions.size() == 1);
    CHECK(r.collisions[0].interference_mm == Approx(std::sqrt(8.) - 1.3 - .6));
}

TEST_CASE("Crossing internal contours and a collapsed binary face are refused", "[enclosure]") {
    auto pcb = board(
        std::string(rectangle) +
        "(gr_rect (start 2 2)(end 10 10)(layer Edge.Cuts))(gr_rect (start 8 8)(end 12 14)(layer Edge.Cuts))");
    CHECK_THROWS_WITH(Author::build(pcb), "Crossing board outlines");
    EnclosureHalf shell;
    shell.mesh.push_back({{{1000, 0, 0}, {1000.000001, 0, 0}, {1000, 1, 0}}});
    CHECK_THROWS_WITH(shell.binary_stl(), "Degenerate export triangle");
}
} // namespace
