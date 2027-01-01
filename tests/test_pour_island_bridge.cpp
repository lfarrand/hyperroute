// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdlib>
#include <stdexcept>

#include "kr/pour_island_bridge.hpp"
#include "kr/zone_refiller.hpp"
#include "native_plan.hpp"
#include "route_checks.hpp"

using namespace kr;

namespace {

KiCadFilledPolygon fill(double x0, double x1, double y0 = 1000, double y1 = 9000) {
    KiCadFilledPolygon f;
    f.layer = "F.Cu";
    f.net_name = "GND";
    f.pts_um = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
    return f;
}

struct SplitPour {
    Board b;
    RouterOptions opt;
    RouteResult r;
    KiCadPcb pcb;
    int calls = 0;

    SplitPour() {
        b.layers = {{"F.Cu"}, {"B.Cu"}};
        b.boundaries = {{{0, 0}, {20000, 0}, {20000, -10000}, {0, -10000}}};
        b.vias.push_back({"Via", 600, 300, 0, 1});
        b.forbid_via_in_pad = true;
        b.nets = {{"GND", {0, 1}, 200, 200, 0, "Default"}, {"SIG", {}, 400, 200, -1, "Default"}};
        for (double x : {2000, 18000})
            b.pads.push_back({x == 2000 ? "J1" : "J2", "1", 0, {x, -5000},
                              {{0, Shape::rect(x - 500, -5500, x + 500, -4500)}}});
        b.fixed_wires.push_back({1, 0, 400, {{10000, -1000}, {10000, -9000}}});
        b.planes.push_back({0, 0, {{1000, -1000}, {19000, -1000}, {19000, -9000}, {1000, -9000}}, {}});
        r.nets.resize(2);
        pcb.zones.resize(1);
        auto& z = pcb.zones.front();
        z.net_name = "GND";
        z.layers = {"F.Cu"};
        z.filled_polygons = {fill(1000, 9600), fill(10400, 19000)};
    }

    PourBridgePlan plan() {
        return plan_pour_island_bridges(b, opt, r, {0}, [&](const RouteResult&) {
            ++calls;
            return pcb;
        });
    }

    void check_bridge(const PourBridgePlan& p) const {
        REQUIRE(p.before.at(0).size() == 2);
        CHECK(p.before.at(0)[0].pads == std::vector<int>{0});
        CHECK(p.before.at(0)[1].pads == std::vector<int>{1});
        REQUIRE(p.after.at(0).size() == 1);
        CHECK(p.after.at(0).front().pads == std::vector<int>{0, 1});
        REQUIRE(p.bridges.size() == 1);
        const auto& bridge = p.bridges.front();
        CHECK(bridge.wire.layer == 1);
        RouteResult trial = r;
        trial.nets[0].wires.push_back(bridge.wire);
        trial.nets[0].vias = bridge.vias;
        CHECK(verify_routes(b, trial, opt).empty());
        // The independent test helper has no zones. Extend each pad with the
        // rectangle that touches it on this fixture, without the separator.
        Board copper = b;
        copper.pads[0].copper.push_back({0, Shape::rect(1000, -9000, 9600, -1000)});
        copper.pads[1].copper.push_back({0, Shape::rect(10400, -9000, 19000, -1000)});
        CHECK_FALSE(krtest::copper_connected(copper, r, 0));
        CHECK(krtest::copper_connected(copper, trial, 0));
    }
};

}  // namespace

TEST_CASE("Pour bridge crosses a signal on the other layer in fixed order", "[pour_bridge]") {
    SplitPour f;
    const auto first = f.plan();
    f.check_bridge(first);
    CHECK(f.calls == 2);
    REQUIRE(first.bridges.front().vias.size() == 2);
    CHECK(f.r.nets[0].wires.empty());
    CHECK(f.r.nets[0].vias.empty());
    std::reverse(f.b.nets[0].pads.begin(), f.b.nets[0].pads.end());
    auto& fills = f.pcb.zones.front().filled_polygons;
    std::reverse(fills.begin(), fills.end());
    const auto again = f.plan();
    f.check_bridge(again);
    REQUIRE(again.bridges.front().vias.size() == 2);
    for (int i : {0, 1})
        CHECK(norm(first.bridges.front().vias[i].pos - again.bridges.front().vias[i].pos) == 0);
}

TEST_CASE("Pour bridge sizes the trace and both via rows for the full demand", "[pour_bridge]") {
    SplitPour f;
    f.opt.net_currents.push_back({"GND", 4.0, 10, 25, {}, {}});
    f.pcb.stackup.has_stackup = true;
    f.pcb.stackup.copper_layers.push_back({2, 1, 2, "B.Cu", "copper", 17.5});
    const auto plan = f.plan();
    f.check_bridge(plan);
    const auto& bridge = plan.bridges.front();
    const auto width = required_width_um(4, 17.5, true);
    REQUIRE(width.resolved);
    CHECK(bridge.wire.width >= width.width_um);
    CHECK(bridge.wire.width > f.b.nets[0].width);
    const auto count = required_via_count(4, make_via_barrel_spec({}, "F.Cu", "B.Cu", 300), {}, 0.85);
    REQUIRE(count.required_vias > 1);
    CHECK(bridge.vias.size() == 2u * count.required_vias);
    CHECK(std::count_if(bridge.vias.begin(), bridge.vias.end(),
                        [](const auto& v) { return v.pos.x < 10000; }) == count.required_vias);
}

TEST_CASE("Pour bridge rejects partial contact of a parallel via row", "[pour_bridge]") {
    SplitPour f;
    f.opt.net_currents.push_back({"GND", 4.0, 10, 25, {}, {}});
    const auto plan = plan_pour_island_bridges(f.b, f.opt, f.r, {0}, [&](const RouteResult& r) {
        auto pcb = f.pcb;
        const auto& row = r.nets[0].vias;
        if (!row.empty()) {
            // The first via still connects to J1. The rest of the row loses the fill.
            pcb.zones[0].filled_polygons[0] = fill(1000, row.front().pos.x + 50);
        }
        return pcb;
    });
    CHECK(plan.bridges.empty());
    CHECK(plan.after.at(0).at(1).cause.find("required via contact") != std::string::npos);
}

TEST_CASE("Pour bridge reaches a pad on the other layer with one transfer", "[pour_bridge]") {
    SplitPour f;
    f.b.pads[1].copper.front().layer = 1;
    f.pcb.zones[0].filled_polygons.pop_back();
    const auto plan = f.plan();
    REQUIRE(plan.bridges.size() == 1);
    CHECK(plan.bridges[0].vias.size() == 1);
    CHECK(plan.bridges[0].to_layer == 1);
    CHECK(plan.after.at(0).size() == 1);
}

TEST_CASE("Pour bridge refuses an unsafe or unresolved transfer", "[pour_bridge]") {
    SplitPour f;
    std::string reason;
    SECTION("wall on both layers") {
        f.b.keepouts.push_back({Keepout::Kind::All, -1, Shape::rect(9800, -10000, 10200, 0)});
        reason = "clearance";
    }
    SECTION("routed signal on the other layer") {
        f.r.nets[1].wires.push_back({1, 400, {{10000, -1000}, {10000, -9000}}});
        reason = "SIG";
    }
    SECTION("no through via") {
        f.b.nets[0].via = -1;
        reason = "no via padstack";
    }
    SECTION("unknown drill") {
        f.b.vias[0].drill = 0;
        reason = "no usable through via";
    }
    SECTION("unresolved current") {
        f.opt.net_currents.push_back({"GND", 100, 10, 25, {}, {}});
        reason = "range";
    }
    SECTION("invalid terminal") {
        f.opt.net_currents.push_back({"GND", 2, 10, 25, "J1-1", "X-1"});
        reason = "X-1";
    }
    const auto plan = f.plan();
    REQUIRE(plan.after.at(0).size() == 2);
    INFO(plan.after.at(0)[1].cause);
    CHECK(plan.after.at(0)[1].cause.find(reason) != std::string::npos);
    CHECK(plan.bridges.empty());
    CHECK(f.calls == 1);
    CHECK(verify_routes(f.b, f.r, f.opt).empty());
}

TEST_CASE("Pour bridge rechecks old groups after every refill", "[pour_bridge]") {
    SplitPour f;
    f.b.fixed_wires.clear();
    f.b.pads.push_back({"J3", "1", 0, {5000, -7500}, {{0, Shape::circle({5000, -7500}, 400)}}});
    f.b.nets[0].pads.push_back(2);
    f.b.nets[0].min_width = 301.05;
    f.pcb.zones.front().filled_polygons = {fill(1000, 3000), fill(17000, 19000), fill(4000, 6000, 6500, 8500)};
    const auto plan = f.plan();
    REQUIRE(plan.bridges.size() == 2);
    CHECK(plan.bridges.front().from_pad == 0);
    CHECK(plan.bridges.front().to_pad == 1);
    CHECK(plan.bridges.front().wire.width == 301.1);
    CHECK(plan.bridges.front().vias.empty());
    CHECK(f.calls == 3);
    REQUIRE(plan.after.at(0).size() == 1);
    for (const auto& bridge : plan.bridges) f.r.nets[0].wires.push_back(bridge.wire);
    CHECK(krtest::copper_connected(f.b, f.r, 0));
    CHECK(verify_routes(f.b, f.r, f.opt).empty());
}

TEST_CASE("Pour bridge discards a trial if the refill removes contact or violates clearance", "[pour_bridge]") {
    SplitPour f;
    auto trial = f.pcb;
    std::string reason;
    SECTION("lost contact") {
        trial.zones.clear();
        reason = "refill";
    }
    SECTION("foreign copper at a via") {
        KiCadZone other;
        other.net_name = "SIG";
        other.filled_polygons.push_back(fill(1000, 9600));
        trial.zones.push_back(other);
        reason = "clearance";
    }
    SECTION("foreign copper on the transfer layer") {
        KiCadZone other;
        other.net_name = "SIG";
        auto strip = fill(9800, 10200);
        strip.layer = "B.Cu";
        other.filled_polygons.push_back(strip);
        trial.zones.push_back(other);
        reason = "clearance";
    }
    const auto plan = plan_pour_island_bridges(f.b, f.opt, f.r, {0}, [&](const RouteResult& r) {
        ++f.calls;
        if (r.nets[0].vias.empty()) return f.pcb;
        REQUIRE(r.nets[0].vias.size() == 2);
        return trial;
    });
    CHECK(f.calls > 1);
    CHECK(plan.bridges.empty());
    REQUIRE(plan.after.at(0).size() == 2);
    CHECK(plan.after.at(0)[1].cause.find(reason) != std::string::npos);
}

TEST_CASE("Pour bridge preserves unrelated connections even when the selected net improves", "[pour_bridge]") {
    SplitPour f;
    f.b.nets.push_back({"VCC", {2, 3}, 200, 200, 0, "Default"});
    for (double x : {1500, 18500})
        f.b.pads.push_back({"U1", "1", 2, {x, -8000}, {{1, Shape::circle({x, -8000}, 200)}}});
    auto zone = f.pcb.zones.front();
    zone.net_name = "VCC";
    zone.filled_polygons = {fill(1000, 19000, 7500, 8500)};
    zone.filled_polygons.front().layer = "B.Cu";
    auto initial = f.pcb;
    initial.zones.push_back(zone);
    const auto result = plan_pour_island_bridges(f.b, f.opt, f.r, {0}, [&](const RouteResult& r) {
        return r.nets[0].vias.empty() ? initial : f.pcb;
    });
    CHECK(result.bridges.empty());
    CHECK(result.after.at(0).at(1).cause.find("split") != std::string::npos);
}

TEST_CASE("Pour bridge maps tracks, arcs and retained vias without zone outlines", "[pour_bridge]") {
    SplitPour f;
    f.pcb.zones.front().filled_polygons.push_back(fill(12000, 12500, 9200, 9500));
    f.b.fixed_vias.push_back({0, 0, {4000, -5000}});
    f.r.nets[0].vias.push_back({0, {16000, -5000}});
    f.r.nets[0].arcs = {{1, 200, {4000, -5000}, {7000, -4000}, {10000, -5000}},
                        {1, 200, {10000, -5000}, {13000, -6000}, {16000, -5000}}};
    const auto plan = f.plan();
    REQUIRE(plan.after.at(0).size() == 2);
    CHECK(plan.after.at(0)[0].pads == std::vector<int>{0, 1});
    CHECK(plan.after.at(0)[0].fills.size() == 2);
    CHECK(plan.after.at(0)[1].pads.empty());
    CHECK(plan.bridges.empty());
    CHECK(f.calls == 1);
    f.r.fixed_via_removed = {1};
    CHECK(f.plan().before.at(0).size() == 3);
}

TEST_CASE("Pour bridge requires explicit net selection and valid refill data", "[pour_bridge]") {
    SplitPour f;
    CHECK(plan_pour_island_bridges(f.b, f.opt, f.r, {}, {}).after.empty());
    CHECK_THROWS_AS(plan_pour_island_bridges(f.b, f.opt, f.r, {42}, {}), std::invalid_argument);
    f.pcb.zones.front().filled_polygons.front().layer = "Missing";
    CHECK_THROWS_AS(f.plan(), std::invalid_argument);
    CHECK_THROWS_AS(plan_pour_island_bridges(f.b, f.opt, f.r, {0}, [](const RouteResult&) -> KiCadPcb {
        throw std::runtime_error("KiCad refill failed");
    }), std::runtime_error);
}

static KiCadPcb split_ground_pour() {
    return read_kicad_pcb(R"pcb((kicad_pcb (version 20260206) (generator "pcbnew")
      (general (thickness 1.6))
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (1 "F.Mask" user)
              (3 "B.Mask" user) (25 "Edge.Cuts" user) (35 "F.Fab" user))
      (setup (pad_to_mask_clearance 0))
      (gr_rect (start 0 0) (end 20 10) (stroke (width 0.05) (type solid)) (fill no) (layer "Edge.Cuts"))
      (footprint "T:J1" (layer "F.Cu") (at 2 5)
        (property "Reference" "J1" (at 0 -2 0) (layer "F.Fab")) (attr smd)
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu" "F.Mask") (net "GND")))
      (footprint "T:J2" (layer "F.Cu") (at 18 5)
        (property "Reference" "J2" (at 0 -2 0) (layer "F.Fab")) (attr smd)
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu" "F.Mask") (net "GND")))
      (segment (start 10 1) (end 10 9) (width 0.4) (layer "F.Cu") (net "SIG"))
      (zone (net "GND") (layer "F.Cu") (hatch edge 0.5) (connect_pads yes (clearance 0.2))
        (min_thickness 0.2) (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3))
        (polygon (pts (xy 1 1) (xy 19 1) (xy 19 9) (xy 1 9))))))pcb");
}

TEST_CASE("The internal refill joins the split ground pour in one call", "[pour_bridge][zone_refiller]") {
    SplitPour f;
    f.check_bridge(zone::bridge_islands(f.b, f.opt, f.r, {0}, split_ground_pour(), {}));
}

TEST_CASE("Pour bridge matches KiCad 10.0.9 on the split ground pour", "[pour_bridge][pour_bridge_live]") {
    SplitPour f;
    const auto base = split_ground_pour();
    REQUIRE(base.zones.size() == 1);
    REQUIRE(base.segments.size() == 1);
    REQUIRE(base.footprints.size() == 2);
    if (!std::getenv("KR_POUR_BRIDGE_KICAD")) SKIP("Set KR_POUR_BRIDGE_KICAD for a live refill.");
    const NativePlanInputs inputs{base, {}, {}, {}};
    auto live = [&](const RouteResult& r) {
        ++f.calls;
        KiCadEditSet edits;
        for (const auto& v : r.nets[0].vias)
            edits.add_vias.push_back(make_kicad_via(f.b, 0, v.padstack, v.pos, true, &base));
        for (const auto& w : r.nets[0].wires) {
            KiCadSegment s;
            s.start_um = {w.pts.front().x, -w.pts.front().y};
            s.end_um = {w.pts.back().x, -w.pts.back().y};
            s.width_um = w.width;
            s.layer = f.b.layers[w.layer].name;
            s.net_name = "GND";
            edits.add_segments.push_back(s);
        }
        auto check = check_pour_connections(f.b, inputs, "kicad-cli", base.write_with_edits(edits), {});
        REQUIRE(check.version.starts_with("10.0.9"));
        REQUIRE(check.opens["GND"] == (edits.empty() ? 1 : 0));
        auto pcb = read_kicad_pcb(check.pcb_text);
        REQUIRE(pcb.zones.size() == 1);
        REQUIRE(pcb.zones.front().filled_polygons.size() == 2);
        return pcb;
    };
    const auto result = plan_pour_island_bridges(f.b, f.opt, f.r, {0}, live);
    f.check_bridge(result);
    CHECK(f.calls == 2);
}
