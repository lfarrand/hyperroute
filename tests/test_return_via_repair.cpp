// SPDX-License-Identifier: AGPL-3.0-or-later
#include <catch2/catch_test_macros.hpp>

#include "kr/return_via_repair.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"

#include <sstream>
#include <stdexcept>

namespace {
using namespace kr;

std::vector<Vec2> box(double x, double y, double right, double top) {
    return {{x, y}, {right, y}, {right, top}, {x, top}};
}

struct Example {
    Board b;
    RouteResult r;
    RouterOptions rules;
    ReturnViaOptions o;
    Vec2 a{2000, 5000}, centre{5000, 5000}, end{8000, 5000};

    explicit Example(bool change_layer = true) {
        b.name = "return";
        b.layers = {{"F.Cu"}, {"In1.Cu", true}, {"In2.Cu", true}, {"B.Cu"}};
        b.boundaries = {box(0, 0, 10000, 10000)};
        b.vias.push_back({"V600", 600, 300, 0, 3});
        b.nets.resize(3);
        b.nets[0].name = "CLK";
        b.nets[1].name = "GND";
        b.nets[2].name = "VCC";
        for (auto& n : b.nets) {
            n.width = 150;
            n.clearance = 150;
            n.via = 0;
        }
        b.planes = {{1, 1, b.boundaries[0], {}}, {1, 2, b.boundaries[0], {}}};
        b.pads = {{"A", "1", 0, a, {{0, Shape::circle(a, 250)}}},
                  {"B", "1", 0, end, {{change_layer ? 3 : 0, Shape::circle(end, 250)}}}};
        b.nets[0].pads = {0, 1};
        r.nets.resize(3);
        r.nets[0].connections = r.nets[0].connections_routed = 1;
        if (change_layer) {
            r.nets[0].wires = {{0, 150, {a, centre}}, {3, 150, {centre, end}}};
            r.nets[0].vias.push_back({0, centre});
        } else {
            r.nets[0].wires = {{0, 150, {a, end}}};
            b.planes[0].windows.push_back(box(4271, 4600, 4272, 5400));
        }
        o.enabled = true;
        o.references = {{0, {1, 1}}, {3, {2, 1}}};
        o.radius_um = 1000;
        o.pitch_um = 500;
        o.missing_via_cost = 12;
        o.plane_gap_cost = 7;
    }

    std::string session() const {
        std::ostringstream out;
        write_ses(out, b, r, "return.ses", "return.dsn");
        return out.str();
    }

    ReturnViaReport repair() { return repair_return_vias(b, r, 0, rules, o); }

    void clean() const {
        REQUIRE(verify_routes(b, r, rules).empty());
        REQUIRE(krtest::copper_connected(b, r, 0, true));
    }

    void unchanged(const std::string& cause) {
        const auto before = session();
        const auto report = repair();
        REQUIRE(report.vias_added == 0);
        REQUIRE(report.detours == 0);
        REQUIRE(report.remaining.size() == 1);
        CHECK(report.remaining.front().cause == cause);
        CHECK(session() == before);
        clean();
    }
};

TEST_CASE("Return repair is off by default", "[return_via_repair]") {
    Example e;
    const auto before = e.session();
    CHECK(return_via_cost(e.b, e.r, e.centre, 0, 3, {}) == 0);
    CHECK(plane_gap_cost(e.b, 0, e.a, e.end, {}) == 0);
    CHECK(repair_return_vias(e.b, e.r, 0, e.rules).remaining.empty());
    CHECK(e.session() == before);
    CHECK(e.r.nets[1].vias.empty());
    e.clean();
}

TEST_CASE("A return via joins both planes at the first legal site", "[return_via_repair]") {
    Example e;
    e.clean();
    const auto before = e.session();
    CHECK(return_via_cost(e.b, e.r, e.centre, 0, 3, e.o) == 12);
    const auto report = e.repair();
    CHECK(report.vias_added == 1);
    CHECK(report.remaining.empty());
    REQUIRE(e.r.nets[1].vias.size() == 1);
    const auto v = e.r.nets[1].vias.front();
    CHECK(v.pos.x == 5000);
    CHECK(v.pos.y == 6000);
    CHECK(return_via_cost(e.b, e.r, e.centre, 3, 0, e.o) == 0);
    CHECK(e.session() != before);
    e.clean();
    const auto after = e.session();
    CHECK(e.repair().vias_added == 0);
    Example repeat;
    repeat.repair();
    CHECK(repeat.session() == after);
    CHECK(e.session() == after);
    e.o.radius_um = 999;
    CHECK(return_via_cost(e.b, e.r, e.centre, 0, 3, e.o) == 12);
}

TEST_CASE("Reject a return via if the reference is not continuous", "[return_via_repair]") {
    Example e;
    SECTION("No site is on both islands") {
        e.r.nets[1].vias.push_back({0, {5000, 6000}});
        e.b.planes.push_back({1, 2, box(4500, 5900, 5500, 6800), {}});
        e.b.planes[1].outline = box(4900, 4900, 5100, 5100);
        CHECK(return_via_cost(e.b, e.r, e.centre, 0, 3, e.o) == 12);
        const auto report = e.repair();
        REQUIRE(report.remaining.size() == 2);
        CHECK(report.remaining[0].cause == "no_legal_site");
        CHECK(report.remaining[1].cause == "detour_blocked");
        CHECK(e.r.nets[1].vias.size() == 1);
    }
    SECTION("Different reference nets") {
        e.b.planes[1].net = 2;
        e.o.references[3].net = 2;
        e.unchanged("no_legal_site");
    }
    SECTION("The net has no via") {
        e.b.nets[1].via = -1;
        e.unchanged("no_legal_site");
    }
    SECTION("The via ends before the second plane") {
        auto v = e.b.vias.front();
        v.kind = ViaKind::Blind;
        v.layer_from = 0;
        v.layer_to = v.bot = 1;
        e.b.vias.push_back(v);
        e.b.nets[1].via = 1;
        e.unchanged("no_legal_site");
    }
    SECTION("A common plane needs no via") {
        e.o.references[2] = {1, 1};
        CHECK(return_via_cost(e.b, e.r, e.centre, 0, 2, e.o) == 0);
    }
    SECTION("A missing plane affects the transition and the track") {
        e.b.planes.pop_back();
        const auto report = e.repair();
        REQUIRE(report.remaining.size() == 2);
        CHECK(report.remaining[0].cause == "plane_missing");
        CHECK(report.remaining[1].cause == "plane_missing");
        CHECK(report.remaining[0].kind == ReturnFinding::Kind::Transition);
        CHECK(report.remaining[1].kind == ReturnFinding::Kind::PlaneGap);
    }
}

TEST_CASE("A blocked return via does not change the session", "[return_via_repair]") {
    Example e;
    Keepout k;
    k.kind = Keepout::Kind::Via;
    k.shape = Shape::rect(3700, 3700, 6300, 6300);
    SECTION("No free site between the signal hole and the keepout") {
        k.shape.holes.push_back(Shape::circle(e.centre, 900));
        e.b.keepouts.push_back(k);
        e.unchanged("no_legal_site");
    }
    SECTION("The pitch puts all sites in the keepout") {
        k.shape.holes.push_back(Shape::circle(e.centre, 650));
        e.b.keepouts.push_back(k);
        e.o.pitch_um = 1000;
        e.unchanged("keepout_blocked");
    }
    SECTION("The copper clearance blocks every site") {
        e.o.radius_um = 750;
        e.unchanged("clearance_blocked");
    }
    SECTION("A foreign plane blocks the via") {
        e.b.planes.push_back({2, 0, e.b.boundaries[0], {}});
        e.unchanged("clearance_blocked");
    }
    SECTION("An existing drill blocks the first choice") {
        e.b.fixed_vias.push_back({2, 0, {5000, 6800}});
        e.rules.hole_to_hole_um = 550;
        REQUIRE(e.repair().vias_added == 1);
        CHECK(e.r.nets[1].vias.front().pos.y == 4000);
        e.clean();
    }
    SECTION("The board edge blocks the first choice") {
        e.b.boundaries[0] = box(0, 0, 10000, 6650);
        REQUIRE(e.repair().vias_added == 1);
        CHECK(e.r.nets[1].vias.front().pos.y == 4000);
        e.clean();
    }
    SECTION("A pad blocks the first choice") {
        e.b.pads.push_back({"C", "1", 2, {5000, 6000}, {{0, Shape::circle({5000, 6000}, 200)}}});
        e.b.nets[2].pads.push_back(2);
        REQUIRE(e.repair().vias_added == 1);
        CHECK(e.r.nets[1].vias.front().pos.y == 4000);
        e.clean();
    }
}

TEST_CASE("Use the contact layers of a fixed signal via", "[return_via_repair]") {
    Example e;
    e.r.nets[0].vias.clear();
    e.b.fixed_vias.push_back({0, 0, e.centre});
    e.r.nets[0].wires.pop_back();
    e.b.fixed_wires.push_back({0, 3, 150, {e.centre, e.end}, true});
    CHECK(e.repair().vias_added == 1);
    e.clean();
}

TEST_CASE("Reject missing or nonadjacent references", "[return_via_repair]") {
    Example e;
    e.o.references.clear();
    CHECK(plane_gap_cost(e.b, 0, e.a, e.end, e.o) == 7);
    e.o.references[0] = {2, 1};
    CHECK(plane_gap_cost(e.b, 0, e.a, e.end, e.o) == 7);
    CHECK(e.repair().remaining.size() == 3);
}

TEST_CASE("A kept fixed via can supply the return", "[return_via_repair]") {
    Example e;
    e.b.fixed_vias.push_back({1, 0, {5000, 6000}});
    CHECK(e.repair().vias_added == 0);
    CHECK(return_via_cost(e.b, e.r, e.centre, 0, 3, e.o) == 0);
    e.r.fixed_via_removed = {1};
    CHECK(e.repair().vias_added == 1);
    e.clean();
}

TEST_CASE("A narrow plane slot has a cost and a verified detour", "[return_via_repair]") {
    Example e(false);
    CHECK(plane_gap_cost(e.b, 0, e.a, e.end, e.o) == 7);
    CHECK(plane_gap_cost(e.b, 0, e.centre, e.end, e.o) == 0);
    SECTION("Choose the first clear side") {
        const auto report = e.repair();
        CHECK(report.remaining.empty());
        CHECK(report.detours == 1);
        const auto& points = e.r.nets[0].wires.front().pts;
        REQUIRE(points.size() == 4);
        CHECK(points[1].y == 5500);
        for (std::size_t i = 1; i < points.size(); ++i)
            CHECK(plane_gap_cost(e.b, 0, points[i - 1], points[i], e.o) == 0);
        e.clean();
    }
    SECTION("Use the other side if a track blocks the first side") {
        e.r.nets[2].wires.push_back({0, 150, {{3000, 5500}, {7000, 5500}}});
        REQUIRE(e.repair().detours == 1);
        CHECK(e.r.nets[0].wires.front().pts[1].y == 4500);
        e.clean();
    }
    SECTION("Both sides have foreign copper") {
        for (double y : {4000., 4500., 5500., 6000.})
            e.r.nets[2].wires.push_back({0, 150, {{3000, y}, {7000, y}}});
        e.unchanged("detour_blocked");
    }
    SECTION("A detour would disconnect a pad") {
        e.b.pads.push_back({"C", "1", 0, e.centre, {{0, Shape::circle(e.centre, 125)}}});
        e.b.nets[0].pads.push_back(2);
        e.unchanged("detour_blocked");
    }
    SECTION("A fixed track stays in place") {
        e.b.fixed_wires.push_back({0, 0, 150, {e.a, e.end}, true});
        e.r.nets[0].wires.clear();
        e.unchanged("detour_blocked");
    }
}

TEST_CASE("Invalid return repair inputs cannot start a search", "[return_via_repair]") {
    Example e;
    e.o.pitch_um = 0;
    CHECK_THROWS_AS(e.repair(), std::invalid_argument);
    e.o.pitch_um = 1;
    CHECK_THROWS_AS(e.repair(), std::invalid_argument);
    e.o.pitch_um = 500;
    e.r.nets.pop_back();
    CHECK_THROWS_AS(e.repair(), std::invalid_argument);
}
}  // namespace
