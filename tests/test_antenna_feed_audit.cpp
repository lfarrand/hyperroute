// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>

#include "kr/antenna_feed_audit.hpp"

namespace {
using namespace kr;

struct Fixture {
    KiCadPcb pcb;
    AntennaFeedRequest req;
    std::string signal, plane;
    double angle;
    bool back;

    Vec2 world(double x, double y) const {
        // Independent of the Transform used by the audit.
        const double r = angle * 3.141592653589793 / 180;
        if (back) x = -x;
        return {12000 + std::cos(r) * x + std::sin(r) * y, 8500 + std::cos(r) * y - std::sin(r) * x};
    }

    void part(std::string ref, Vec2 at, std::string net) {
        KiCadFootprint fp;
        fp.reference = ref;
        fp.layer = signal;
        fp.rotation_deg = angle;
        fp.position_um = at;
        KiCadPad p;
        p.footprint_ref = ref;
        p.pad_number = "1";
        p.position_um = at;
        p.pad_shape = "circle";
        p.size_um = {500, 500};
        p.copper_layers = {signal};
        p.net_name = net;
        fp.pads.push_back(p);
        pcb.footprints.push_back(fp);
    }

    void fill(std::string layer, std::string net, Box b) {
        KiCadZone z;
        z.layers = {layer};
        z.net_name = net;
        KiCadFilledPolygon f;
        f.net_name = net;
        f.layer = layer;
        f.pts_um = {world(b.x0, b.y0), world(b.x1, b.y0), world(b.x1, b.y1), world(b.x0, b.y1)};
        z.filled_polygons.push_back(f);
        pcb.zones.push_back(z);
    }

    void track(Vec2 a, Vec2 b, std::string net = "RF", double width = 400) {
        KiCadSegment s;
        s.net_name = net;
        s.layer = signal;
        s.start_um = a;
        s.end_um = b;
        s.width_um = width;
        pcb.segments.push_back(s);
    }

    explicit Fixture(double rotation = 0, bool mirror = false)
        : signal(mirror ? "B.Cu" : "F.Cu"), plane(mirror ? "In2.Cu" : "In1.Cu"), angle(rotation), back(mirror) {
        pcb.stackup.has_stackup = true;
        int i = 0;
        for (auto name : {"F.Cu", "In1.Cu", "In2.Cu", "B.Cu"}) {
            KiCadLayer l;
            l.canonical_name = name;
            l.is_copper = true;
            l.copper_order = i;
            pcb.layers.push_back(l);
            StackupCopperLayer cu;
            cu.canonical_name = name;
            cu.stackup_index = 2 * i;
            cu.thickness_um = 8;
            pcb.stackup.copper_layers.push_back(cu);
            if (i) {
                StackupDielectricLayer d;
                d.stackup_index = 2 * i - 1;
                d.thickness_um = 200;
                d.epsilon_r = 4;
                pcb.stackup.dielectrics.push_back(d);
            }
            ++i;
        }
        part("A1", world(0, 0), "RF");
        part("U1", world(6000, 0), "RF");
        track(world(6000, 0), world(0, 0));
        fill(plane, "GND", {-500, -3000, 7000, 3000});
        req.antenna = {"A1", "1"};
        req.radio = {"U1", "1"};
        req.ground_nets = {"GND"};
        req.board_edge = {{world(-4000, -3500), world(8000, -3500)}};
        req.rule = AntennaLayoutRule{"A1 application note", "B", "mm", -3.5, 0.02, 0.4, {}};
        for (auto name : {"F.Cu", "In1.Cu", "In2.Cu", "B.Cu"})
            req.rule->layers.push_back({name, {}, {{-3, -2, -1, 1}}});
        req.rule->layers[1].required_ground.push_back({0, 1, 5, 2});
    }

    AntennaFeedReport run() const { return audit_antenna_feed(pcb, req); }
};

int count(const AntennaFeedReport& r, AntennaIssue kind) {
    return static_cast<int>(std::count_if(r.findings.begin(), r.findings.end(),
                                         [&](const auto& f) { return f.kind == kind; }));
}

bool reason(const AntennaFeedReport& r, const std::string& text) {
    return std::any_of(r.incomplete.begin(), r.incomplete.end(),
                       [&](const auto& s) { return s.find(text) != std::string::npos; });
}

TEST_CASE("antenna feed: symmetric bare 50 ohm control uses two independent meshes", "[antenna]") {
    Fixture b;
    const auto r = b.run();
    CAPTURE(r.incomplete);
    REQUIRE(r.passed());
    CHECK(r.revision == "B");
    REQUIRE(r.sections.size() == 1);
    const auto& s = r.sections.front();
    CHECK(s.reference_layer == "In1.Cu");
    CHECK(s.width_um == 400);
    CHECK(s.capacitance_f_per_m > s.air_capacitance_f_per_m);
    CHECK(s.air_capacitance_f_per_m > 0);
    CHECK(s.refined_ohm == Catch::Approx(1 / (299792458.0 * std::sqrt(s.capacitance_f_per_m *
                                                                       s.air_capacitance_f_per_m))));
    CHECK(s.delta_ohm == s.refined_ohm - s.coarse_ohm);
    CHECK(std::abs(s.delta_ohm) > 0);
    CHECK(std::abs(s.delta_ohm) < 1.5);
    CHECK(std::abs(s.refined_ohm - 50) <= 1.5);
    CHECK(std::abs(s.model_ohm - 50) <= 1.5);
    CHECK(std::abs(s.refined_ohm / s.model_ohm - 1) <= 0.03);
    const auto repeat = b.run();
    REQUIRE(repeat.sections.size() == 1);
    CHECK(repeat.sections.front().refined_ohm == s.refined_ohm);
}

TEST_CASE("antenna feed: rotation and reflection preserve each copper intrusion", "[antenna]") {
    for (bool back : {false, true}) for (double angle : {0., 90., -29.3, 147.61, 271.}) {
        CAPTURE(angle, back);
        Fixture b(angle, back);
        b.fill(b.plane, "PWR", {-3500, -600, -800, -500});  // crosses, all vertices outside
        KiCadVia v;
        v.position_um = b.world(-850, 0);  // exactly tangent, even after rotation
        v.size_um = 300;
        v.span_layers = b.pcb.copper_layer_names();
        v.net_name = "GND";
        b.pcb.vias.push_back(v);
        b.track(b.world(-2000, -2500), b.world(-2000, 1500), "OTHER");
        b.part("P1", b.world(-1800, 200), "PAD");
        KiCadArc arc;
        arc.layer = b.signal;
        arc.start_um = b.world(-3500, 0);
        arc.mid_um = b.world(-2000, -1500);
        arc.end_um = b.world(-500, 0);
        arc.width_um = 100;
        b.pcb.arcs.push_back(arc);
        const auto r = b.run();
        CHECK_FALSE(r.passed());
        CAPTURE(r.incomplete);
        REQUIRE(r.incomplete.empty());
        REQUIRE(r.edge_y_um);
        CHECK(*r.edge_y_um == Catch::Approx(-3500));
        REQUIRE(r.findings.size() == 8);
        CHECK(count(r, AntennaIssue::ForbiddenCopper) == 8);
        int vias = 0, fills = 0;
        for (const auto& f : r.findings) {
            if (f.net == "PWR") {
                CHECK(f.layer == b.plane);
                ++fills;
            } else if (f.net == "GND") {
                CHECK(norm(f.position_um - v.position_um) <= 150.01);
                ++vias;
            } else CHECK(f.layer == b.signal);
        }
        CHECK(vias == 4);
        CHECK(fills == 1);
    }
}

TEST_CASE("antenna feed: locate ground and edge errors independently", "[antenna]") {
    Fixture b(37, true);
    b.req.rule->edge_y = -3.2;
    b.req.rule->layers[1].required_ground = {{0, 2.95, 4, 3.2}};
    const auto r = b.run();
    CHECK(count(r, AntennaIssue::GroundExtent) == 1);
    CHECK(count(r, AntennaIssue::MountingOffset) == 1);
    REQUIRE(r.sections.size() == 1);
    CHECK(r.sections[0].reference_layer == "In2.Cu");
    CHECK_FALSE(r.passed());
}

TEST_CASE("antenna feed: resolve sub-micron one-sided breaks and overlapping fills", "[antenna]") {
    Fixture b(53.7, true);
    b.pcb.zones.clear();
    b.fill(b.plane, "GND", {-500, -3000, 2077, 3000});
    b.fill(b.plane, "GND", {2077.5, -3000, 7000, 3000});
    b.fill(b.plane, "GND", {1800, -100, 2400, 3000});
    const auto r = b.run();
    CHECK(count(r, AntennaIssue::PlaneGap) == 1);
    CHECK(count(r, AntennaIssue::OneSidedGround) == 1);
    REQUIRE_FALSE(r.findings.empty());
    CHECK(norm(r.findings.front().position_um - b.world(2077.25, -350)) < 0.01);
    CHECK(r.sections.empty());
    b.fill(b.plane, "GND", {2000, -3000, 2200, 100});
    CHECK(b.run().passed());
}

TEST_CASE("antenna feed: follow named series parts and exclude bends and width steps", "[antenna]") {
    Fixture b;
    b.part("L1", b.world(2400, 0), "RF");
    auto& pads = b.pcb.footprints.back().pads;
    auto other = pads.front();
    other.pad_number = "2";
    other.net_name = "MATCH";
    other.position_um = b.world(3000, 0);
    pads.push_back(other);
    b.req.matching.push_back({"L1", "1", "2"});
    b.pcb.segments.front().start_um = pads.front().position_um;
    b.pcb.footprints[1].pads.front().net_name = "MATCH";
    b.track(b.world(6000, 0), b.world(4600, 0), "MATCH", 350);
    b.track(b.world(4600, 0), b.world(4000, -400), "MATCH", 350);
    b.track(b.world(3000, 0), b.world(4000, -400), "MATCH");
    const auto r = b.run();
    CHECK(r.incomplete.empty());
    REQUIRE(r.sections.size() == 1);
    CHECK(r.sections.front().net == "RF");
    CHECK(count(r, AntennaIssue::Bend) == 2);
    REQUIRE(count(r, AntennaIssue::WidthChange) == 1);
    for (const auto& f : r.findings) {
        CHECK(f.net == "MATCH");
        if (f.kind == AntennaIssue::WidthChange) CHECK(norm(f.position_um - b.world(4000, -400)) < 0.01);
    }
    b.pcb.footprints.back().dnp = true;
    CHECK(reason(b.run(), "two-pad"));
    b.req.matching[0].in = "3";
    CHECK(reason(b.run(), "L1.3"));
    b.req.matching.clear();
    CHECK(reason(b.run(), "mismatched"));
}

TEST_CASE("antenna feed: exclude arcs, branch points, vias and open links", "[antenna]") {
    Fixture b;
    SECTION("a curved trace has no uniform section") {
        KiCadArc a;
        static_cast<KiCadSegment&>(a) = b.pcb.segments.front();
        a.mid_um = b.world(3000, 500);
        b.pcb.arcs.push_back(a);
        b.pcb.segments.clear();
        CHECK(count(b.run(), AntennaIssue::Bend) == 1);
    }
    SECTION("a T ends on the middle of a track") {
        b.track(b.world(3000, 1200), b.world(3000, 0));
        CHECK(count(b.run(), AntennaIssue::Junction) == 1);
    }
    SECTION("ambiguous launch") {
        b.track(b.world(0, 0), b.world(1000, 1000));
        CHECK(count(b.run(), AntennaIssue::Junction) == 1);
    }
    SECTION("via in the feed") {
        KiCadVia v;
        v.net_name = "RF";
        v.size_um = 450;
        v.span_layers = b.pcb.copper_layer_names();
        v.position_um = b.world(3000, 0);
        b.pcb.vias.push_back(v);
        CHECK(count(b.run(), AntennaIssue::Junction) == 1);
    }
    SECTION("unlisted tap") {
        b.part("C1", b.world(4000, 0), "RF");
        CHECK(count(b.run(), AntennaIssue::Junction) == 1);
    }
    SECTION("a feed pour joins the trace") {
        b.fill(b.signal, "RF", {2400, -400, 3600, 400});
        CHECK(count(b.run(), AntennaIssue::Junction) == 1);
    }
    SECTION("a later track crosses the first") {
        b.pcb.segments.clear();
        b.track(b.world(0, 0), b.world(3000, 0));
        b.track(b.world(3000, 0), b.world(1200, 900));
        b.track(b.world(1200, 900), b.world(1200, -900));
        b.track(b.world(1200, -900), b.world(6000, 0));
        const auto r = b.run();
        REQUIRE(count(r, AntennaIssue::Junction) == 1);
        for (const auto& f : r.findings)
            if (f.kind == AntennaIssue::Junction) CHECK(norm(f.position_um - b.world(1200, 0)) < 0.001);
    }
    SECTION("floating trace") {
        b.track(b.world(400, 1700), b.world(1000, 1700));
        CHECK(reason(b.run(), "untraced"));
    }
    SECTION("net name does not bridge missing copper") {
        b.pcb.segments.front().start_um = b.world(5000, 0);
        CHECK(reason(b.run(), "continuous feed"));
    }
    const auto r = b.run();
    CHECK_FALSE(r.passed());
    CHECK(r.sections.empty());
}

TEST_CASE("antenna feed: never infer missing rules or a reference", "[antenna]") {
    Fixture b;
    SECTION("no data sheet") { b.req.rule.reset(); }
    SECTION("no revision") { b.req.rule->revision = " "; }
    SECTION("unknown units") { b.req.rule->units = "mil"; }
    SECTION("no edge") { b.req.board_edge.reset(); }
    SECTION("wrong edge") { b.req.board_edge->a_um.y += 10; }
    SECTION("no antenna pad") { b.req.antenna.number.clear(); }
    SECTION("no ground list even though GND is present") {
        b.req.ground_nets.clear();
        CHECK(reason(b.run(), "explicit ground nets"));
    }
    SECTION("wrong ground") {
        b.req.ground_nets = {"VSS"};
        CHECK(reason(b.run(), "no filled reference"));
    }
    SECTION("ground is not a signal") { b.req.ground_nets.push_back("RF"); }
    SECTION("no mounting rule") { b.req.rule->edge_y.reset(); }
    SECTION("no layer rules") { b.req.rule->layers.clear(); }
    SECTION("invalid rectangle") { b.req.rule->layers.front().forbidden_copper.front() = {}; }
    SECTION("unspecified layer") { b.req.rule->layers.pop_back(); }
    SECTION("ambiguous pin") { b.part("A1", b.world(800, 700), "RF"); }
    SECTION("unknown face") { b.pcb.footprints[0].layer.clear(); }
    SECTION("absent layer") { b.req.rule->layers.front().layer = "In9.Cu"; }
    SECTION("missing stackup") { b.pcb.stackup.has_stackup = false; }
    SECTION("model out of bounds") { b.pcb.stackup.copper_layers.front().thickness_um = 100; }
    SECTION("missing via span") { b.pcb.vias.emplace_back(); }
    SECTION("invalid polygon") { b.pcb.zones.front().filled_polygons.front().pts_um.clear(); }
    SECTION("short launch inside a pad") {
        b.pcb.footprints[1].pads.front().position_um = b.world(400, 0);
        b.pcb.segments.front().start_um = b.world(400, 0);
        CHECK(b.run().sections.empty());
    }
    SECTION("missing fill") { b.pcb.zones.front().filled_polygons.clear(); }
    SECTION("island") { b.pcb.zones.front().filled_polygons.front().is_island = true; }
    SECTION("a keepout is not ground") { b.pcb.zones.front().is_keepout = true; }
    SECTION("a plane on another layer cannot supply the reference") {
        b.pcb.zones.front().filled_polygons.front().layer = "In2.Cu";
        CHECK(reason(b.run(), "In1.Cu"));
    }
    const auto r = b.run();
    CHECK_FALSE(r.passed());
    REQUIRE_FALSE(r.incomplete.empty());
    CHECK_FALSE(r.incomplete.front().empty());
}

TEST_CASE("antenna feed: report both breaks at the same distance along a feed", "[antenna]") {
    Fixture b;
    b.pcb.zones.clear();
    b.fill(b.plane, "GND", {-500, -3000, 7000, -400});
    b.fill(b.plane, "GND", {-500, -300, 7000, 300});
    b.fill(b.plane, "GND", {-500, 400, 7000, 3000});
    const auto r = b.run();
    CHECK(count(r, AntennaIssue::PlaneGap) == 2);
    CHECK(count(r, AntennaIssue::OneSidedGround) == 0);
    REQUIRE(r.findings.size() == 2);
    CHECK(norm(r.findings[0].position_um - r.findings[1].position_um) == Catch::Approx(700));
    CHECK(r.sections.empty());
}

TEST_CASE("antenna feed: detect one-sided coplanar ground above an intact plane", "[antenna]") {
    Fixture b(18.71);
    b.fill(b.signal, "GND", {750, 350, 2400, 900});
    auto r = b.run();
    CHECK(count(r, AntennaIssue::PlaneGap) == 0);
    CHECK(count(r, AntennaIssue::OneSidedGround) == 1);
    CHECK(reason(r, "coplanar"));
    CHECK(r.sections.empty());
    b.fill(b.signal, "GND", {750, -900, 2400, -350});
    r = b.run();
    CHECK(count(r, AntennaIssue::OneSidedGround) == 0);
    CHECK(r.sections.empty());
}

TEST_CASE("antenna feed: native KiCad pads, fill and stackup with micrometre rules", "[antenna]") {
    auto pcb = read_kicad_pcb(R"(
(kicad_pcb (version 20240108) (generator "antenna")
 (layers (0 "F.Cu" signal) (31 "B.Cu" power))
 (setup (stackup
   (layer "F.Cu" (type "copper") (thickness 0.008))
   (layer "dielectric 1" (type "core") (thickness 0.2) (epsilon_r 4))
   (layer "B.Cu" (type "copper") (thickness 0.008))))
 (net 0 "") (net 1 "RF") (net 2 "CHASSIS")
 (footprint "Test:Pad" (layer "F.Cu") (at 12 8.5) (property "Reference" "A1")
   (pad "1" smd rect (at 0 0) (size 0.4 0.4) (layers "F.Cu") (net 1 "RF")))
 (footprint "Test:Pad" (layer "F.Cu") (at 18 8.5) (property "Reference" "U1")
   (pad "1" smd rect (at 0 0) (size 0.4 0.4) (layers "F.Cu") (net 1 "RF")))
 (segment (start 12 8.5) (end 18 8.5) (width 0.4) (layer "F.Cu") (net 1))
 (zone (net 2) (net_name "CHASSIS") (layer "B.Cu")
   (polygon (pts (xy 11.5 5) (xy 20 5) (xy 20 12) (xy 11.5 12)))
   (filled_polygon (layer "B.Cu") (pts (xy 11.5 5) (xy 20 5) (xy 20 12) (xy 11.5 12)))))
)");
    auto req = Fixture{}.req;
    req.ground_nets = {"CHASSIS"};
    req.rule = AntennaLayoutRule{"A1", "3", "um", -3500, 1, 400,
                                 {{"F.Cu", {}, {{-3000, -2000, -1000, 1000}}},
                                  {"B.Cu", {{0, 1000, 5000, 2000}}, {}}}};
    const auto r = audit_antenna_feed(pcb, req);
    CAPTURE(r.incomplete);
    REQUIRE(r.passed());
    CHECK(r.sections.front().reference_layer == "B.Cu");
}

}  // namespace
