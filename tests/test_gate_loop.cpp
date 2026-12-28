// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <sstream>
#include <string>
#include <vector>

#include "kr/audit_report.hpp"
#include "kr/board_audit.hpp"
#include "kr/gate_loop.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/region_infer.hpp"
#include "kr/router.hpp"
#include "kr/routing_plan.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

// Build a 4-layer half-bridge KiCad 10 PCB with:
//   - U1 (gate driver): HO -> HG_DRV, SW -> SW, LO -> LG_DRV, GND -> GND
//   - R1 (series gate resistor 10R): HG_DRV -> HG_GATE
//   - Q1 (high-side MOSFET): G -> HG_GATE, S -> SW, D -> VIN
//   - R2 (series gate resistor 10R): LG_DRV -> LG_GATE
//   - Q2 (low-side MOSFET): G -> LG_GATE, S -> GND, D -> SW
//   - Refilled In1.Cu GND plane spanning the board.
std::string make_half_bridge_pcb_text(const std::string& extra_copper) {
    return std::string(R"((kicad_pcb
  (version 20260206)
  (generator "pcbnew")
  (generator_version "10.0")
  (general (thickness 1.6))
  (paper "A4")
  (layers
    (0 "F.Cu" signal)
    (4 "In1.Cu" power)
    (6 "In2.Cu" signal)
    (2 "B.Cu" signal)
    (44 "Edge.Cuts" user)
    (36 "B.SilkS" user)
    (37 "F.SilkS" user)
    (38 "B.Mask" user)
    (39 "F.Mask" user)
    (34 "B.Paste" user)
    (35 "F.Paste" user)
  )
  (setup
    (stackup
      (layer "F.Cu" (type "copper") (thickness 0.035))
      (layer "dielectric 1" (type "prepreg") (thickness 0.21) (epsilon_r 4.5))
      (layer "In1.Cu" (type "copper") (thickness 0.035))
      (layer "dielectric 2" (type "core") (thickness 1.065) (epsilon_r 4.5))
      (layer "In2.Cu" (type "copper") (thickness 0.035))
      (layer "dielectric 3" (type "prepreg") (thickness 0.21) (epsilon_r 4.5))
      (layer "B.Cu" (type "copper") (thickness 0.035))
    )
    (pad_to_mask_clearance 0.05)
  )
  (net 0 "")
  (net 1 "HG_DRV")
  (net 2 "HG_GATE")
  (net 3 "SW")
  (net 4 "LG_DRV")
  (net 5 "LG_GATE")
  (net 6 "GND")
  (net 7 "VIN")
  (gr_rect (start 0 0) (end 40 30) (stroke (width 0.15) (type solid)) (fill none) (layer "Edge.Cuts"))
  (footprint "Package_SO:SOIC-8"
    (layer "F.Cu")
    (at 8 15)
    (property "Reference" "U1" (at 0 -4 0) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))
    (property "Value" "GateDriver" (at 0 4 0) (layer "F.Fab") (effects (font (size 1 1) (thickness 0.15))))
    (pad "1" smd rect (at 0 -5) (size 1.0 0.6) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "HG_DRV") (pinfunction "HO") (pintype "output"))
    (pad "2" smd rect (at 0 -3) (size 1.0 0.6) (layers "F.Cu" "F.Paste" "F.Mask") (net 3 "SW") (pinfunction "SW") (pintype "passive"))
    (pad "3" smd rect (at 0 3) (size 1.0 0.6) (layers "F.Cu" "F.Paste" "F.Mask") (net 4 "LG_DRV") (pinfunction "LO") (pintype "output"))
    (pad "4" smd rect (at 0 5) (size 1.0 0.6) (layers "F.Cu" "F.Paste" "F.Mask") (net 6 "GND") (pinfunction "PGND") (pintype "power_in"))
  )
  (footprint "Resistor_SMD:R_0603"
    (layer "F.Cu")
    (at 15 10)
    (property "Reference" "R1" (at 0 -2 0) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))
    (property "Value" "10R" (at 0 2 0) (layer "F.Fab") (effects (font (size 1 1) (thickness 0.15))))
    (pad "1" smd rect (at -1 0) (size 0.8 0.8) (layers "F.Cu" "F.Paste" "F.Mask") (net 1 "HG_DRV"))
    (pad "2" smd rect (at 1 0) (size 0.8 0.8) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "HG_GATE"))
  )
  (footprint "Resistor_SMD:R_0603"
    (layer "F.Cu")
    (at 15 18)
    (property "Reference" "R2" (at 0 -2 0) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))
    (property "Value" "10R" (at 0 2 0) (layer "F.Fab") (effects (font (size 1 1) (thickness 0.15))))
    (pad "1" smd rect (at -1 0) (size 0.8 0.8) (layers "F.Cu" "F.Paste" "F.Mask") (net 4 "LG_DRV"))
    (pad "2" smd rect (at 1 0) (size 0.8 0.8) (layers "F.Cu" "F.Paste" "F.Mask") (net 5 "LG_GATE"))
  )
  (footprint "Package_TO_SOT_SMD:PowerPAK_SO-8"
    (layer "F.Cu")
    (at 24 11)
    (property "Reference" "Q1" (at 0 -4 0) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))
    (property "Value" "NMOS_HS" (at 0 4 0) (layer "F.Fab") (effects (font (size 1 1) (thickness 0.15))))
    (pad "1" smd rect (at 0 -1) (size 1.0 0.6) (layers "F.Cu" "F.Paste" "F.Mask") (net 2 "HG_GATE") (pinfunction "G") (pintype "input"))
    (pad "2" smd rect (at 0 1) (size 1.0 0.6) (layers "F.Cu" "F.Paste" "F.Mask") (net 3 "SW") (pinfunction "S") (pintype "passive"))
    (pad "3" smd rect (at 3 0) (size 1.0 1.0) (layers "F.Cu" "F.Paste" "F.Mask") (net 7 "VIN") (pinfunction "D") (pintype "passive"))
  )
  (footprint "Package_TO_SOT_SMD:PowerPAK_SO-8"
    (layer "F.Cu")
    (at 24 19)
    (property "Reference" "Q2" (at 0 -4 0) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))
    (property "Value" "NMOS_LS" (at 0 4 0) (layer "F.Fab") (effects (font (size 1 1) (thickness 0.15))))
    (pad "1" smd rect (at 0 -1) (size 1.0 0.6) (layers "F.Cu" "F.Paste" "F.Mask") (net 5 "LG_GATE") (pinfunction "G") (pintype "input"))
    (pad "2" smd rect (at 0 1) (size 1.0 0.6) (layers "F.Cu" "F.Paste" "F.Mask") (net 6 "GND") (pinfunction "S") (pintype "passive"))
    (pad "3" smd rect (at 3 0) (size 1.0 1.0) (layers "F.Cu" "F.Paste" "F.Mask") (net 3 "SW") (pinfunction "D") (pintype "passive"))
  )
  (zone (net 6) (net_name "GND") (layer "In1.Cu")
    (connect_pads (clearance 0.2))
    (min_thickness 0.2)
    (polygon (pts (xy 1 1) (xy 39 1) (xy 39 29) (xy 1 29)))
    (filled_polygon (layer "In1.Cu") (pts (xy 1 1) (xy 39 1) (xy 39 29) (xy 1 29)))
  )
)") + extra_copper + "\n)\n";
}

// Build a tight co-routed half-bridge copper layout (HG-SW on F.Cu, LG-GND on In2.Cu
// with paired GND return vias at both driver and FET ends).
std::string tight_half_bridge_copper(bool include_fet_gnd_via = true,
                                     bool wide_hg = false,
                                     bool drop_hg_layer = false) {
    std::ostringstream o;
    // High-side return SW on F.Cu from U1:2 (8, 12) to Q1:2 (24, 12) and Q2:3 (27, 19).
    o << "  (segment (start 8 12) (end 24 12) (width 0.4) (layer \"F.Cu\") (net 3))\n";
    o << "  (segment (start 24 12) (end 27 12) (width 0.4) (layer \"F.Cu\") (net 3))\n";
    o << "  (segment (start 27 12) (end 27 19) (width 0.4) (layer \"F.Cu\") (net 3))\n";

    // High-side gate drive HG_DRV -> R1 -> HG_GATE.
    if (wide_hg) {
        // DRC-clean HG routed far away from SW (y = 3 mm instead of y = 10 mm).
        o << "  (segment (start 8 10) (end 8 3) (width 0.25) (layer \"F.Cu\") (net 1))\n";
        o << "  (segment (start 8 3) (end 14 3) (width 0.25) (layer \"F.Cu\") (net 1))\n";
        o << "  (segment (start 14 3) (end 14 10) (width 0.25) (layer \"F.Cu\") (net 1))\n";
        o << "  (segment (start 16 10) (end 16 3) (width 0.25) (layer \"F.Cu\") (net 2))\n";
        o << "  (segment (start 16 3) (end 24 3) (width 0.25) (layer \"F.Cu\") (net 2))\n";
        o << "  (segment (start 24 3) (end 24 10) (width 0.25) (layer \"F.Cu\") (net 2))\n";
    } else if (drop_hg_layer) {
        // Drops HG_GATE to In2.Cu while SW stays on F.Cu.
        o << "  (segment (start 8 10) (end 14 10) (width 0.25) (layer \"F.Cu\") (net 1))\n";
        o << "  (segment (start 16 10) (end 18 10) (width 0.25) (layer \"F.Cu\") (net 2))\n";
        o << "  (via (at 18 10) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 2))\n";
        o << "  (segment (start 18 10) (end 22 10) (width 0.25) (layer \"In2.Cu\") (net 2))\n";
        o << "  (via (at 22 10) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 2))\n";
        o << "  (segment (start 22 10) (end 24 10) (width 0.25) (layer \"F.Cu\") (net 2))\n";
    } else {
        // Tight co-routed on F.Cu directly beside SW (y = 10..11.2 mm vs SW at y = 12 mm).
        o << "  (segment (start 8 10) (end 8 11.2) (width 0.25) (layer \"F.Cu\") (net 1))\n";
        o << "  (segment (start 8 11.2) (end 14 11.2) (width 0.25) (layer \"F.Cu\") (net 1))\n";
        o << "  (segment (start 14 11.2) (end 14 10) (width 0.25) (layer \"F.Cu\") (net 1))\n";
        o << "  (segment (start 16 10) (end 16 11.2) (width 0.25) (layer \"F.Cu\") (net 2))\n";
        o << "  (segment (start 16 11.2) (end 24 11.2) (width 0.25) (layer \"F.Cu\") (net 2))\n";
        o << "  (segment (start 24 11.2) (end 24 10) (width 0.25) (layer \"F.Cu\") (net 2))\n";
    }

    // Low-side gate drive LG_DRV -> R2 -> LG_GATE crossing on In2.Cu over the In1.Cu GND plane.
    o << "  (segment (start 8 18) (end 10 18) (width 0.25) (layer \"F.Cu\") (net 4))\n";
    o << "  (via (at 10 18) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 4))\n";
    o << "  (segment (start 10 18) (end 12.5 18) (width 0.25) (layer \"In2.Cu\") (net 4))\n";
    o << "  (via (at 12.5 18) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 4))\n";
    o << "  (segment (start 12.5 18) (end 14 18) (width 0.25) (layer \"F.Cu\") (net 4))\n";
    o << "  (segment (start 16 18) (end 18 18) (width 0.25) (layer \"F.Cu\") (net 5))\n";
    o << "  (via (at 18 18) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 5))\n";
    o << "  (segment (start 18 18) (end 22 18) (width 0.25) (layer \"In2.Cu\") (net 5))\n";
    o << "  (via (at 22 18) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 5))\n";
    o << "  (segment (start 22 18) (end 24 18) (width 0.25) (layer \"F.Cu\") (net 5))\n";

    // Driver-end GND return via at (10, 20): 2.0 mm from LG driver transition (10, 18).
    o << "  (segment (start 8 20) (end 10 20) (width 0.4) (layer \"F.Cu\") (net 6))\n";
    o << "  (via (at 10 20) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 6))\n";

    if (include_fet_gnd_via) {
        // FET-end GND return via at (22, 20): 2.0 mm from LG FET transition (22, 18).
        o << "  (segment (start 22 20) (end 24 20) (width 0.4) (layer \"F.Cu\") (net 6))\n";
        o << "  (via (at 22 20) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 6))\n";
    } else {
        // Keep Q2:S electrically connected to U1:GND on F.Cu without a local FET-end GND via.
        o << "  (segment (start 10 20) (end 24 20) (width 0.4) (layer \"F.Cu\") (net 6))\n";
    }
    return o.str();
}

// Build a synthetic Board (Y-up um) matching the half-bridge for router corridor tests.
Board make_half_bridge_router_board(bool add_detour_obstacle = true) {
    Board b;
    b.name = "half_bridge_gate_loop";
    b.boundaries = {{{0, 0}, {40000, 0}, {40000, 30000}, {0, 30000}}};
    b.layers = {{"F.Cu"}, {"In1.Cu"}, {"In2.Cu"}, {"B.Cu"}};
    b.default_width = 250.0;
    b.default_clearance = 200.0;
    b.vias.push_back({"Via[0-3]_600:300_um", 600.0, 300.0, 0, 3});

    auto add_net = [&](const std::string& name, double width) {
        Net n;
        n.name = name;
        n.width = width;
        n.clearance = 200.0;
        n.via = 0;
        const int idx = static_cast<int>(b.nets.size());
        b.nets.push_back(std::move(n));
        return idx;
    };
    const int n_hg_drv = add_net("HG_DRV", 250.0);
    const int n_hg_gate = add_net("HG_GATE", 250.0);
    const int n_sw = add_net("SW", 400.0);
    const int n_lg = add_net("LG", 250.0);
    const int n_gnd = add_net("GND", 400.0);

    auto add_smd_pad = [&](const std::string& ref, const std::string& pin, int net, Vec2 pos) {
        Pad p;
        p.ref = ref;
        p.pin = pin;
        p.net = net;
        p.pos = pos;
        p.copper.push_back({0, Shape::rect(pos.x - 400.0, pos.y - 300.0, pos.x + 400.0, pos.y + 300.0)});
        const int pi = static_cast<int>(b.pads.size());
        b.pads.push_back(std::move(p));
        b.nets[static_cast<std::size_t>(net)].pads.push_back(pi);
    };

    // High-side pads (Y-up: y = 20 mm for HG, y = 18.8 mm for SW).
    add_smd_pad("U1", "1", n_hg_drv, {8000, 20000});
    add_smd_pad("R1", "1", n_hg_drv, {14000, 20000});
    add_smd_pad("R1", "2", n_hg_gate, {16000, 20000});
    add_smd_pad("Q1", "1", n_hg_gate, {26000, 20000});
    add_smd_pad("U1", "2", n_sw, {8000, 18800});
    add_smd_pad("Q1", "2", n_sw, {26000, 18800});

    // Low-side pads (Y-up: y = 10 mm for LG, y = 8.5 mm for GND).
    add_smd_pad("U1", "3", n_lg, {8000, 10000});
    add_smd_pad("Q2", "1", n_lg, {26000, 10000});
    add_smd_pad("U1", "4", n_gnd, {8000, 8500});
    add_smd_pad("Q2", "2", n_gnd, {26000, 8500});

    // Optional GND plane on In1.Cu (layer 1).
    Plane gnd_plane;
    gnd_plane.net = n_gnd;
    gnd_plane.layer = 1;
    gnd_plane.outline = {{2000, 2000}, {38000, 2000}, {38000, 28000}, {2000, 28000}};
    b.planes.push_back(std::move(gnd_plane));

    if (add_detour_obstacle) {
        // Place a small F.Cu keepout between U1:2 and Q1:2 on SW's direct line so SW
        // bends upward/downward; gate-loop guidance must keep HG_GATE inside SW's corridor.
        Keepout k;
        k.kind = Keepout::Kind::Wire;
        k.layer = 0;
        k.shape = Shape::rect(20000, 18100, 22000, 19400);
        k.allowed_net = -1;
        k.name = "sw_detour_post";
        b.keepouts.push_back(std::move(k));
    }

    return b;
}

std::string ses_text(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "half_bridge", "half_bridge.dsn");
    return os.str();
}

}  // namespace

TEST_CASE("Topological half-bridge gate-loop inference across R_g", "[gate_loop]") {
    const KiCadPcb pcb = read_kicad_pcb(make_half_bridge_pcb_text(tight_half_bridge_copper()));
    const InferBoard ib = build_infer_board_from_kicad_pcb(pcb);

    // Opt-in behavior: off by default in discover_functional_regions.
    const RegionInferReport default_reg = discover_functional_regions(ib);
    CHECK(default_reg.gate_loops.empty());

    RegionInferOptions opt;
    opt.infer_gate_loops = true;
    const RegionInferReport with_loops = discover_functional_regions(ib, opt);
    REQUIRE(with_loops.gate_loops.size() == 2);

    const GateLoopSpec* hs = nullptr;
    const GateLoopSpec* ls = nullptr;
    for (const GateLoopSpec& gl : with_loops.gate_loops) {
        if (gl.return_net == "SW") hs = &gl;
        if (gl.return_net == "GND") ls = &gl;
    }
    REQUIRE(hs != nullptr);
    REQUIRE(ls != nullptr);

    CHECK(hs->drive_net == "HG_DRV");
    CHECK(hs->gate_net == "HG_GATE");
    CHECK(hs->series_resistor_ref == "R1");
    CHECK(hs->driver_pad == GateLoopPinRef{"U1", "1"});
    CHECK(hs->gate_pad == GateLoopPinRef{"Q1", "1"});
    CHECK(hs->source_pad == GateLoopPinRef{"Q1", "2"});
    CHECK(hs->driver_return_pad == GateLoopPinRef{"U1", "2"});
    CHECK(hs->same_layer_only);

    CHECK(ls->drive_net == "LG_DRV");
    CHECK(ls->gate_net == "LG_GATE");
    CHECK(ls->series_resistor_ref == "R2");
    CHECK(ls->driver_pad == GateLoopPinRef{"U1", "3"});
    CHECK(ls->gate_pad == GateLoopPinRef{"Q2", "1"});
    CHECK(ls->source_pad == GateLoopPinRef{"Q2", "2"});
    CHECK(ls->driver_return_pad == GateLoopPinRef{"U1", "4"});
    CHECK_FALSE(ls->same_layer_only);

    // JSON includes gate_loops when populated and is deterministic across part permutations.
    CHECK_THAT(with_loops.to_json(), ContainsSubstring("\"gate_loops\""));
    CHECK_THAT(with_loops.to_json(), ContainsSubstring("\"series_resistor_ref\": \"R1\""));

    InferBoard reversed = ib;
    std::reverse(reversed.parts.begin(), reversed.parts.end());
    std::reverse(reversed.nets.begin(), reversed.nets.end());
    CHECK(infer_gate_loops(reversed) == with_loops.gate_loops);
    CHECK(infer_gate_loops(pcb) == with_loops.gate_loops);
}

TEST_CASE("RoutingPlan parses, validates, and serializes gate_loops", "[gate_loop][routing_plan]") {
    const std::string plan_json = R"({
  "schema_version": 1,
  "kind": "hyperroute_pipeline_plan",
  "name": "half-bridge",
  "description": "Half-bridge gate loops",
  "fail_fast": true,
  "gate_loops": [
    {
      "name": "hs_gate",
      "drive_net": "HG_DRV",
      "gate_net": "HG_GATE",
      "series_resistor_ref": "R1",
      "return_net": "SW",
      "driver_pad": {"ref": "U1", "pin": "1"},
      "gate_pad": {"ref": "Q1", "pin": "1"},
      "source_pad": {"ref": "Q1", "pin": "2"},
      "driver_return_pad": {"ref": "U1", "pin": "2"},
      "max_separation_um": 1800,
      "same_layer_only": true,
      "endpoint_return_via_radius_um": 2000,
      "max_loop_area_mm2": 25.0
    }
  ],
  "stages": [
    {"id": "route_main", "stage": "route"},
    {"id": "verify_main", "stage": "verify"}
  ]
})";

    const PlanParseResult parsed = parse_routing_plan_json(plan_json);
    REQUIRE(parsed.ok);
    REQUIRE(parsed.plan.gate_loops.size() == 1);
    const GateLoopSpec& gl = parsed.plan.gate_loops.front();
    CHECK(gl.name == "hs_gate");
    CHECK(gl.drive_net == "HG_DRV");
    CHECK(gl.gate_net == "HG_GATE");
    CHECK(gl.series_resistor_ref == "R1");
    CHECK(gl.return_net == "SW");
    CHECK(gl.max_separation_um == Approx(1800.0));
    CHECK(gl.same_layer_only);
    CHECK(gl.endpoint_return_via_radius_um == Approx(2000.0));
    CHECK(gl.max_loop_area_mm2 == Approx(25.0));

    const std::string serialized = serialize_routing_plan_json(parsed.plan);
    const PlanParseResult reparsed = parse_routing_plan_json(serialized);
    REQUIRE(reparsed.ok);
    CHECK(reparsed.plan == parsed.plan);
    CHECK(serialize_routing_plan_json(reparsed.plan) == serialized);

    // Invalid gate_loops are rejected with structured paths.
    const PlanParseResult bad_unknown = parse_routing_plan_json(R"({
      "schema_version": 1,
      "gate_loops": [{"drive_net": "HG", "return_net": "SW", "bogus": 1}],
      "stages": [{"stage": "route"}]
    })");
    CHECK_FALSE(bad_unknown.ok);

    const PlanParseResult bad_values = parse_routing_plan_json(R"({
      "schema_version": 1,
      "gate_loops": [{
        "drive_net": "SW",
        "gate_net": "SW",
        "return_net": "SW",
        "max_separation_um": -10,
        "endpoint_return_via_radius_um": 0,
        "max_loop_area_mm2": -1
      }],
      "stages": [{"stage": "route"}]
    })");
    CHECK_FALSE(bad_values.ok);
    CHECK(bad_values.errors.size() >= 5);

    const PlanParseResult bad_empty = parse_routing_plan_json(R"({
      "schema_version": 1,
      "gate_loops": [{"drive_net": "", "return_net": "", "driver_pad": "bad"}],
      "stages": [{"stage": "route"}]
    })");
    CHECK_FALSE(bad_empty.ok);
}

TEST_CASE("GateLoopHazard audits exact loop area, separation, and endpoint return vias", "[gate_loop][board_audit]") {
    SECTION("Tight co-routed HG-SW and paired-via LG-GND pass") {
        const KiCadPcb pcb = read_kicad_pcb(make_half_bridge_pcb_text(tight_half_bridge_copper(true, false, false)));
        GateLoopInferOptions iopt;
        iopt.default_max_separation_um = 2200.0;
        const std::vector<GateLoopSpec> specs = infer_gate_loops(pcb, nullptr, iopt);
        REQUIRE(specs.size() == 2);

        BoardAuditOptions bopt;
        bopt.si.gate_loops = specs;
        const BoardAuditReport audit = audit_board(pcb, nullptr, bopt);
        CHECK(audit.si.check_gate_loops == CheckStatus::Pass);
        CHECK(audit.si.gate_loop_hazards.empty());
        REQUIRE(audit.si.gate_loops.size() == 2);

        const GateLoopAuditSummary* hs = nullptr;
        const GateLoopAuditSummary* ls = nullptr;
        for (const auto& s : audit.si.gate_loops) {
            if (s.return_net == "SW") hs = &s;
            if (s.return_net == "GND") ls = &s;
        }
        REQUIRE(hs != nullptr);
        REQUIRE(ls != nullptr);
        CHECK(hs->status == CheckStatus::Pass);
        CHECK_FALSE(hs->drive_changes_layer);
        CHECK(hs->max_separation_mm <= 2.1);
        CHECK(hs->loop_area_mm2 > 0.0);
        CHECK(hs->loop_area_mm2 < 25.0);

        CHECK(ls->status == CheckStatus::Pass);
        CHECK(ls->drive_changes_layer);
        CHECK(ls->max_separation_mm == Approx(2.0));
        CHECK(ls->loop_area_mm2 == Approx(8.0));
        REQUIRE(ls->driver_return_via_mm.has_value());
        REQUIRE(ls->fet_return_via_mm.has_value());
        CHECK(*ls->driver_return_via_mm == Approx(2.0).margin(0.01));
        CHECK(*ls->fet_return_via_mm == Approx(2.0).margin(0.01));

        // JSON and unified HTML reports include exact gate-loop data.
        const std::string board_json = format_board_audit_json(audit);
        CHECK_THAT(board_json, ContainsSubstring("\"check_gate_loops\": \"pass\""));
        CHECK_THAT(board_json, ContainsSubstring("\"gate_loops\":"));
        CHECK_THAT(board_json, ContainsSubstring("\"gate_loop_hazards\": []"));

        UnifiedAuditOptions uopt;
        uopt.board_audit.si.gate_loops = specs;
        const UnifiedAuditResult unified = run_unified_board_audit(pcb, nullptr, uopt);
        CHECK(unified.board_audit.si.check_gate_loops == CheckStatus::Pass);
        int verified = 0;
        for (const auto& ob : unified.finding_witnesses.obligations) {
            if (ob.domain != ElectricalIntentDomain::GateReturnLoop) continue;
            CHECK(ob.status == ObligationStatus::Verified);
            REQUIRE(ob.measured_value);
            CHECK(ob.limit_value == 2.2);
            ++verified;
        }
        CHECK(verified == 2);
        CHECK_THAT(format_unified_audit_json(unified), ContainsSubstring("\"check_gate_loops\": \"pass\""));
        CHECK_THAT(render_unified_audit_html(unified), ContainsSubstring("Gate-Drive and Switching-Return Loops"));
    }

    SECTION("Exact geometric loop area on parallel 10 mm x 0.6 mm vs wide 10 mm x 6.0 mm HG-SW") {
        auto make_rect_loop_pcb = [](double hg_y_mm) {
            std::ostringstream o;
            o << R"((kicad_pcb (version 20260206) (generator "pcbnew")
              (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
              (net 0 "") (net 1 "HG") (net 2 "SW")
              (footprint "T:D" (layer "F.Cu") (at 10 10)
                (property "Reference" "U1" (at 0 0 0) (layer "F.SilkS"))
                (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "HG"))
                (pad "2" smd rect (at 0 0.6) (size 0.5 0.5) (layers "F.Cu") (net 2 "SW")))
              (footprint "T:Q" (layer "F.Cu") (at 20 10)
                (property "Reference" "Q1" (at 0 0 0) (layer "F.SilkS"))
                (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "HG"))
                (pad "2" smd rect (at 0 0.6) (size 0.5 0.5) (layers "F.Cu") (net 2 "SW")))
              (segment (start 10 10.6) (end 20 10.6) (width 0.3) (layer "F.Cu") (net 2))
            )";
            if (std::abs(hg_y_mm - 10.0) < 1e-6) {
                o << "  (segment (start 10 10) (end 20 10) (width 0.25) (layer \"F.Cu\") (net 1))\n";
            } else {
                o << "  (segment (start 10 10) (end 10 " << hg_y_mm << ") (width 0.25) (layer \"F.Cu\") (net 1))\n";
                o << "  (segment (start 10 " << hg_y_mm << ") (end 20 " << hg_y_mm << ") (width 0.25) (layer \"F.Cu\") (net 1))\n";
                o << "  (segment (start 20 " << hg_y_mm << ") (end 20 10) (width 0.25) (layer \"F.Cu\") (net 1))\n";
            }
            o << ")\n";
            return read_kicad_pcb(o.str());
        };

        GateLoopSpec spec;
        spec.name = "hs_rect";
        spec.drive_net = "HG";
        spec.return_net = "SW";
        spec.driver_pad = {"U1", "1"};
        spec.gate_pad = {"Q1", "1"};
        spec.source_pad = {"Q1", "2"};
        spec.driver_return_pad = {"U1", "2"};
        spec.max_separation_um = 1500.0;
        spec.same_layer_only = true;

        const GateLoopAuditResult tight = audit_gate_loops(make_rect_loop_pcb(10.0), {spec});
        REQUIRE(tight.status == CheckStatus::Pass);
        REQUIRE(tight.loops.size() == 1);
        CHECK(tight.loops[0].loop_area_mm2 == Approx(6.0).margin(1e-3));
        CHECK(tight.loops[0].max_separation_mm == Approx(0.6).margin(1e-3));
        CHECK(tight.hazards.empty());

        // Both pads touch the same track between its endpoints.
        auto through = make_rect_loop_pcb(10.0);
        through.segments.front().start_um.x -= 10000;
        through.segments.front().end_um.x += 10000;
        const auto interior = audit_gate_loops(through, {spec});
        REQUIRE(interior.status == CheckStatus::Pass);
        CHECK(interior.loops.front().loop_area_mm2 == Approx(6.0));

        // Two branches meet the interior of an unbroken SW trunk.
        auto trunk = make_rect_loop_pcb(10.0);
        auto& sw = trunk.segments.front();
        sw.start_um = {8000, 11000};
        sw.end_um = {22000, 11000};
        auto branch = sw;
        for (double x : {10000.0, 20000.0}) {
            branch.start_um = {x, 10600};
            branch.end_um = {x, 11000};
            trunk.segments.push_back(branch);
        }
        const auto joined = audit_gate_loops(trunk, {spec});
        REQUIRE(joined.status == CheckStatus::Pass);
        CHECK(joined.loops.front().loop_area_mm2 == Approx(10.0));

        // Wide detour at y = 4.6 mm (6.0 mm above SW at y = 10.6 mm): exact area = 10 * 6 = 60 mm^2.
        const GateLoopAuditResult wide = audit_gate_loops(make_rect_loop_pcb(4.6), {spec});
        REQUIRE(wide.status == CheckStatus::Fail);
        REQUIRE(wide.hazards.size() == 1);
        CHECK(wide.hazards[0].finding_code == "GateLoopHazard");
        CHECK(wide.hazards[0].loop_area_mm2 == Approx(60.0).margin(1e-3));
        CHECK(wide.hazards[0].max_separation_mm == Approx(6.0).margin(1e-3));
    }

    SECTION("DRC-clean wide HG fails GateLoopHazard with exact loop area and separation") {
        const KiCadPcb pcb = read_kicad_pcb(make_half_bridge_pcb_text(tight_half_bridge_copper(true, true, false)));
        // The low-side surface stubs are 2 mm from the return outside the via interval.
        const auto specs = infer_gate_loops(pcb, nullptr, {.default_max_separation_um = 2200.0});
        const GateLoopAuditResult res = audit_gate_loops(pcb, specs);
        CHECK(res.status == CheckStatus::Fail);
        REQUIRE(res.hazards.size() == 1);
        CHECK(res.hazards[0].finding_code == "GateLoopHazard");
        CHECK(res.hazards[0].return_net == "SW");
        CHECK(res.hazards[0].max_separation_mm == Approx(9.0).margin(0.05));
        CHECK(res.hazards[0].loop_area_mm2 > 100.0);
    }

    SECTION("LG inner-layer crossing missing FET-end GND return via fails GateLoopHazard") {
        const KiCadPcb pcb = read_kicad_pcb(make_half_bridge_pcb_text(tight_half_bridge_copper(false, false, false)));
        std::vector<GateLoopSpec> specs = infer_gate_loops(pcb);
        for (auto& sp : specs) sp.max_separation_um = 2500.0;

        UnifiedAuditOptions uopt;
        uopt.board_audit.si.gate_loops = specs;
        const UnifiedAuditResult unified = run_unified_board_audit(pcb, nullptr, uopt);
        CHECK(unified.board_audit.si.check_gate_loops == CheckStatus::Fail);
        REQUIRE(unified.board_audit.si.gate_loop_hazards.size() == 1);
        const GateLoopHazard& hz = unified.board_audit.si.gate_loop_hazards.front();
        const auto& rows = unified.finding_witnesses.obligations;
        const auto failed = std::find_if(rows.begin(), rows.end(), [&](const auto& ob) {
            return ob.domain == ElectricalIntentDomain::GateReturnLoop && ob.reference == hz.loop_name;
        });
        REQUIRE(failed != rows.end());
        CHECK(failed->status == ObligationStatus::Violated);
        CHECK(failed->message == hz.reason);
        CHECK(hz.finding_code == "GateLoopHazard");
        CHECK(hz.return_net == "GND");
        CHECK(hz.drive_changes_layer);
        CHECK(hz.loop_area_mm2 == Approx(32.0));
        CHECK(hz.loop_area_mm2 > 5.0);
        CHECK(hz.max_separation_mm == Approx(2.0));
        CHECK(hz.max_separation_mm > 1.0);
        UnifiedAuditResult isolated;
        isolated.board_audit.si.gate_loop_hazards = {hz};
        CHECK(render_unified_audit_html(isolated).find("No signal-integrity findings.") == std::string::npos);

        auto blind = pcb;
        auto via = blind.vias.back();
        via.position_um = {22000, 20000};
        via.start_layer = "In1.Cu";
        via.end_layer = "In2.Cu";
        via.span_layers = {via.start_layer, via.end_layer};
        blind.vias.push_back(via);
        const auto blind_result = audit_gate_loops(blind, specs);
        REQUIRE(blind_result.hazards.size() == 1);
        CHECK(blind_result.hazards.front().fet_return_via_mm == hz.fet_return_via_mm);
        CHECK(blind_result.hazards.front().loop_area_mm2 == Approx(32.0));
        REQUIRE(hz.driver_return_via_mm.has_value());
        REQUIRE(hz.fet_return_via_mm.has_value());
        CHECK(*hz.driver_return_via_mm == Approx(2.0).margin(0.01));
        // A floating inner track directly under LG has no path to either pad.
        auto floating = pcb;
        auto inner = floating.segments.back();
        inner.layer = "In2.Cu";
        inner.start_um = {8000, 18000};
        inner.end_um = {24000, 18000};
        floating.segments.push_back(inner);
        const auto disconnected = audit_gate_loops(floating, specs);
        REQUIRE(disconnected.hazards.size() == 1);
        CHECK(disconnected.hazards.front().loop_area_mm2 == Approx(32.0));
        CHECK(disconnected.hazards.front().max_separation_mm == Approx(2.0));
        // Nearest GND via from FET transition (22, 18) is driver via (10, 20): sqrt(12^2 + 2^2) = 12.1655 mm.
        CHECK(*hz.fet_return_via_mm == Approx(std::hypot(12.0, 2.0)).margin(0.02));
        CHECK_THAT(format_unified_audit_json(unified), ContainsSubstring("\"finding_code\":\"GateLoopHazard\""));
    }

    SECTION("HG layer drop violates same_layer_only and figure-8 loop area does not cancel") {
        const KiCadPcb pcb = read_kicad_pcb(make_half_bridge_pcb_text(tight_half_bridge_copper(true, false, true)));
        const std::vector<GateLoopSpec> specs = infer_gate_loops(pcb);
        const GateLoopAuditResult res = audit_gate_loops(pcb, specs);
        CHECK(res.status == CheckStatus::Fail);
        bool saw_same_layer = false;
        for (const auto& hz : res.hazards) {
            if (hz.return_net == "SW" && hz.same_layer_violation) saw_same_layer = true;
        }
        CHECK(saw_same_layer);

        // Figure-8 crossing loop: HG crosses SW at x = 15 mm; unsigned area sums both lobes (5 + 5 = 10 mm^2).
        const KiCadPcb fig8 = read_kicad_pcb(R"((kicad_pcb (version 20260206) (generator "pcbnew")
          (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
          (net 0 "") (net 1 "HG") (net 2 "SW")
          (footprint "T:D" (layer "F.Cu") (at 10 10)
            (property "Reference" "U1" (at 0 0 0) (layer "F.SilkS"))
            (pad "1" smd rect (at 0 0) (size 0.4 0.4) (layers "F.Cu") (net 1 "HG"))
            (pad "2" smd rect (at 0 2) (size 0.4 0.4) (layers "B.Cu") (net 2 "SW")))
          (footprint "T:Q" (layer "F.Cu") (at 20 10)
            (property "Reference" "Q1" (at 0 0 0) (layer "F.SilkS"))
            (pad "1" smd rect (at 0 2) (size 0.4 0.4) (layers "F.Cu") (net 1 "HG"))
            (pad "2" smd rect (at 0 0) (size 0.4 0.4) (layers "B.Cu") (net 2 "SW")))
          (segment (start 10 10) (end 20 12) (width 0.25) (layer "F.Cu") (net 1))
          (segment (start 10 12) (end 20 10) (width 0.25) (layer "B.Cu") (net 2))
        ))");
        GateLoopSpec sp;
        sp.name = "fig8";
        sp.drive_net = "HG";
        sp.return_net = "SW";
        sp.max_separation_um = 5000.0;
        sp.max_loop_area_mm2 = 5.0;
        const GateLoopAuditResult fig8_res = audit_gate_loops(fig8, {sp});
        REQUIRE(fig8_res.loops.size() == 1);
        CHECK(fig8_res.loops[0].loop_area_mm2 == Approx(10.0).margin(0.05));
        CHECK(fig8_res.status == CheckStatus::Fail);

        auto split = fig8;
        for (std::size_t i : {0u, 1u}) {
            auto tail = split.segments.at(i);
            tail.start_um = split.segments[i].end_um = {15000, 11000};
            split.segments.push_back(tail);
            const auto vertex = audit_gate_loops(split, {sp});
            REQUIRE(vertex.loops.size() == 1);
            CHECK(vertex.loops.front().loop_area_mm2 == Approx(10.0));
        }
    }

    SECTION("Missing pads and unrouted copper emit explicit GateLoopHazard reasons") {
        const KiCadPcb empty_pcb = read_kicad_pcb(make_half_bridge_pcb_text(""));
        GateLoopSpec missing_pad;
        missing_pad.name = "missing";
        missing_pad.drive_net = "NO_SUCH_NET";
        missing_pad.return_net = "SW";
        missing_pad.driver_pad = {"U99", "1"};
        const GateLoopAuditResult r1 = audit_gate_loops(empty_pcb, {missing_pad});
        CHECK(r1.status == CheckStatus::Fail);
        REQUIRE(r1.hazards.size() == 1);
        CHECK_THAT(r1.hazards[0].reason, ContainsSubstring("missing"));

        const std::vector<GateLoopSpec> unrouted_specs = infer_gate_loops(empty_pcb);
        const GateLoopAuditResult r2 = audit_gate_loops(empty_pcb, unrouted_specs);
        CHECK(r2.status == CheckStatus::Fail);
        CHECK(r2.hazards.size() == 2);
    }
}

TEST_CASE("Gate-loop corridor routing keeps drive beside return with 1t == 4t determinism", "[gate_loop][router]") {
    const Board b = make_half_bridge_router_board(true);

    GateLoopSpec hs;
    hs.name = "hs_gate";
    hs.drive_net = "HG_DRV";
    hs.gate_net = "HG_GATE";
    hs.series_resistor_ref = "R1";
    hs.return_net = "SW";
    hs.driver_pad = {"U1", "1"};
    hs.gate_pad = {"Q1", "1"};
    hs.source_pad = {"Q1", "2"};
    hs.driver_return_pad = {"U1", "2"};
    hs.max_separation_um = 1800.0;
    hs.same_layer_only = true;
    hs.endpoint_return_via_radius_um = 2500.0;

    GateLoopSpec ls;
    ls.name = "ls_gate";
    ls.drive_net = "LG";
    ls.return_net = "GND";
    ls.driver_pad = {"U1", "3"};
    ls.gate_pad = {"Q2", "1"};
    ls.source_pad = {"Q2", "2"};
    ls.driver_return_pad = {"U1", "4"};
    ls.max_separation_um = 2000.0;
    ls.same_layer_only = false;
    ls.endpoint_return_via_radius_um = 2500.0;

    RouterOptions opt1;
    opt1.threads = 1;
    opt1.gate_loops = {hs, ls};
    const RouteResult res1 = route_board(b, opt1);

    RouterOptions opt4 = opt1;
    opt4.threads = 4;
    const RouteResult res4 = route_board(b, opt4);

    // Every net completes cleanly with 0 verifier violations and real copper connectivity.
    CHECK(res1.gate_loops_guided == 3);
    CHECK(res1.nets_not_selected == 0);
    for (const auto& note : res1.notes) CHECK(note.find("nets not selected") == std::string::npos);
    CHECK(res1.connections_routed == res1.connections);
    CHECK(verify_routes(b, res1, opt1).empty());
    for (int ni = 0; ni < static_cast<int>(b.nets.size()); ++ni) {
        CHECK(krtest::copper_connected(b, res1, ni));
    }

    // High-side drive nets remain on F.Cu (0 vias) and keep their original track width (no diff-pair override).
    for (const int ni : {0, 1}) {
        CHECK(res1.nets[static_cast<std::size_t>(ni)].vias.empty());
        for (const RoutedWire& w : res1.nets[static_cast<std::size_t>(ni)].wires) {
            CHECK(w.layer == 0);
            CHECK(w.width == Approx(250.0));
        }
    }

    // 1t == 4t byte-identical session output.
    CHECK(ses_text(b, res1) == ses_text(b, res4));

    // RoutingPlanRunner wires top-level gate_loops into Route stages.
    RoutingPlan plan = make_default_autoroute_plan();
    plan.gate_loops = {hs, ls};
    RoutingPlanRunnerOptions ropt;
    ropt.base_options.threads = 1;
    const PlanExecutionReport prep = RoutingPlanRunner(ropt).run(b, plan);
    CHECK(prep.ok);
    CHECK_THROWS_AS(serialize_plugin_routing_plan_json(plan), std::invalid_argument);
    CHECK(prep.result.gate_loops_guided == 3);
    CHECK(verify_routes(b, prep.result, ropt.base_options).empty());
    for (int ni = 0; ni < static_cast<int>(b.nets.size()); ++ni) {
        CHECK(krtest::copper_connected(b, prep.result, ni));
    }

    // Active-check fallback: gate_loops naming absent nets leaves routing untouched.
    RouterOptions opt_unused;
    opt_unused.threads = 1;
    GateLoopSpec absent;
    absent.drive_net = "ABSENT_DRV";
    absent.return_net = "ABSENT_RET";
    opt_unused.gate_loops = {absent};
    const RouteResult res_plain = route_board(b, RouterOptions{.threads = 1});
    const RouteResult res_unused = route_board(b, opt_unused);
    CHECK(res_unused.gate_loops_guided == 0);
    CHECK(ses_text(b, res_plain) == ses_text(b, res_unused));

    // Selected drive-only routing with pre-existing return copper (empty Phase 1).
    Board b_existing = b;
    FixedWire sw_fw;
    sw_fw.net = 2;  // SW
    sw_fw.layer = 0;
    sw_fw.width = 400.0;
    sw_fw.pts = {{8000, 18800}, {18000, 18800}, {18000, 16500}, {26000, 16500}, {26000, 18800}};
    b_existing.fixed_wires.push_back(sw_fw);
    RouterOptions opt_only_drv;
    opt_only_drv.threads = 1;
    opt_only_drv.only_nets = {"HG_DRV", "HG_GATE"};
    opt_only_drv.gate_loops = {hs};
    const RouteResult res_drv_only = route_board(b_existing, opt_only_drv);
    CHECK(res_drv_only.gate_loops_guided == 2);
    CHECK(verify_routes(b_existing, res_drv_only, opt_only_drv).empty());
    CHECK(krtest::copper_connected(b_existing, res_drv_only, 0));
    CHECK(krtest::copper_connected(b_existing, res_drv_only, 1));
}

TEST_CASE("Gate-loop edge cases: direct drive, arc, local pour, and missing return vias", "[gate_loop]") {
    // 1. Direct driver-to-FET recognition without pin_function metadata or series R_g.
    const KiCadPcb direct_pcb = read_kicad_pcb(R"((kicad_pcb (version 20260206) (generator "pcbnew")
      (layers (0 "F.Cu" signal) (4 "In1.Cu" power) (6 "In2.Cu" signal) (2 "B.Cu" signal))
      (net 0 "") (net 1 "HG") (net 2 "SW") (net 3 "LG") (net 4 "GND") (net 5 "VIN")
      (footprint "T:IC" (layer "F.Cu") (at 8 15)
        (property "Reference" "IC1" (at 0 0 0) (layer "F.SilkS"))
        (pad "1" smd rect (at 0 -2) (size 0.6 0.6) (layers "F.Cu") (net 1 "HG"))
        (pad "2" smd rect (at 0 0) (size 0.6 0.6) (layers "F.Cu") (net 2 "SW"))
        (pad "3" smd rect (at 0 2) (size 0.6 0.6) (layers "F.Cu") (net 3 "LG"))
        (pad "4" smd rect (at 0 4) (size 0.6 0.6) (layers "F.Cu") (net 4 "GND")))
      (footprint "T:FET" (layer "F.Cu") (at 20 13)
        (property "Reference" "Q1" (at 0 0 0) (layer "F.SilkS"))
        (property "Value" "NMOS" (at 0 0 0) (layer "F.Fab"))
        (pad "1" smd rect (at 0 0) (size 0.6 0.6) (layers "F.Cu") (net 1 "HG"))
        (pad "2" smd rect (at 0 2) (size 0.6 0.6) (layers "F.Cu") (net 2 "SW"))
        (pad "3" smd rect (at 2 0) (size 0.6 0.6) (layers "F.Cu") (net 5 "VIN")))
      (footprint "T:FET" (layer "F.Cu") (at 20 19)
        (property "Reference" "Q2" (at 0 0 0) (layer "F.SilkS"))
        (property "Value" "NMOS" (at 0 0 0) (layer "F.Fab"))
        (pad "1" smd rect (at 0 -2) (size 0.6 0.6) (layers "F.Cu") (net 3 "LG"))
        (pad "2" thru_hole circle (at 0 0) (size 1.2 1.2) (drill 0.6) (layers "*.Cu") (net 4 "GND"))
        (pad "3" smd rect (at 2 0) (size 0.6 0.6) (layers "F.Cu") (net 2 "SW")))
      (arc (start 8 13) (mid 14 12.6) (end 20 13) (width 0.25) (layer "F.Cu") (net 1))
      (zone (net 2) (net_name "SW") (layer "F.Cu")
        (filled_polygon (layer "F.Cu") (pts (xy 7 14) (xy 21 14) (xy 21 16) (xy 7 16))))
      (segment (start 8 17) (end 10 17) (width 0.25) (layer "F.Cu") (net 3))
      (via (at 10 17) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 3))
      (segment (start 10 17) (end 18 17) (width 0.25) (layer "In2.Cu") (net 3))
      (via (at 18 17) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 3))
      (segment (start 18 17) (end 20 17) (width 0.25) (layer "F.Cu") (net 3))
      (zone (net 4) (net_name "GND") (layer "In1.Cu")
        (filled_polygon (layer "In1.Cu") (pts (xy 1 1) (xy 30 1) (xy 30 25) (xy 1 25))))
      (segment (start 8 19) (end 20 19) (width 0.4) (layer "F.Cu") (net 4))
    ))");

    const std::vector<GateLoopSpec> direct_specs = infer_gate_loops(direct_pcb);
    REQUIRE(direct_specs.size() == 2);
    const GateLoopAuditResult direct_audit = audit_gate_loops(direct_pcb, direct_specs);
    // HG over arc + local SW pour passes; LG fails driver-end return via (only Q2:2 PTH at x=20).
    CHECK(direct_audit.status == CheckStatus::Fail);
    REQUIRE(direct_audit.hazards.size() == 1);
    CHECK(direct_audit.hazards[0].return_net == "GND");
    CHECK(direct_audit.hazards[0].loop_area_mm2 == Approx(24.0));
    CHECK(direct_audit.hazards[0].max_separation_mm == Approx(2.0));
    REQUIRE(direct_audit.hazards[0].fet_return_via_mm.has_value());
    CHECK(*direct_audit.hazards[0].fet_return_via_mm <= 3.0);

    // 2. Both return vias missing on a layer-changing SMD low-side loop.
    const KiCadPcb no_vias_pcb = read_kicad_pcb(R"((kicad_pcb (version 20260206) (generator "pcbnew")
      (layers (0 "F.Cu" signal) (4 "In1.Cu" power) (6 "In2.Cu" signal) (2 "B.Cu" signal))
      (net 0 "") (net 1 "LG") (net 2 "GND")
      (footprint "T:D" (layer "F.Cu") (at 8 10)
        (property "Reference" "U1" (at 0 0 0) (layer "F.SilkS"))
        (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "LG"))
        (pad "2" smd rect (at 0 1) (size 0.5 0.5) (layers "F.Cu") (net 2 "GND")))
      (footprint "T:Q" (layer "F.Cu") (at 20 10)
        (property "Reference" "Q2" (at 0 0 0) (layer "F.SilkS"))
        (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "LG"))
        (pad "2" smd rect (at 0 1) (size 0.5 0.5) (layers "F.Cu") (net 2 "GND")))
      (segment (start 8 10) (end 10 10) (width 0.25) (layer "F.Cu") (net 1))
      (via (at 10 10) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))
      (segment (start 10 10) (end 18 10) (width 0.25) (layer "In2.Cu") (net 1))
      (via (at 18 10) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))
      (segment (start 18 10) (end 20 10) (width 0.25) (layer "F.Cu") (net 1))
      (segment (start 8 11) (end 20 11) (width 0.4) (layer "F.Cu") (net 2))
    ))");
    GateLoopSpec ls_sp;
    ls_sp.name = "ls_novia";
    ls_sp.drive_net = "LG";
    ls_sp.return_net = "GND";
    ls_sp.max_separation_um = 2000.0;
    ls_sp.endpoint_return_via_radius_um = 2500.0;
    const GateLoopAuditResult no_via_res = audit_gate_loops(no_vias_pcb, {ls_sp});
    REQUIRE(no_via_res.status == CheckStatus::Fail);
    REQUIRE(no_via_res.hazards.size() == 1);
    CHECK_FALSE(no_via_res.hazards[0].driver_return_via_mm.has_value());
    CHECK_FALSE(no_via_res.hazards[0].fet_return_via_mm.has_value());
    CHECK_THAT(no_via_res.hazards[0].reason, ContainsSubstring("missing"));

    // Empty spec list returns Unavailable.
    CHECK(audit_gate_loops(no_vias_pcb, {}).status == CheckStatus::Unavailable);
}

TEST_CASE("Gate loop respects pad access and splits return guides at branches", "[gate_loop][router]") {
    auto b = make_half_bridge_router_board(false);
    GateLoopSpec hs;
    hs.drive_net = "HG_DRV";
    hs.return_net = "SW";
    hs.same_layer_only = true;
    FixedWire wire;
    wire.net = 2;
    wire.width = 400;
    wire.layer = 3;
    wire.pts = {{3000, 16000}, {32000, 16000}};
    b.fixed_wires.push_back(wire);
    for (double x : {8000.0, 14000.0}) {
        wire.pts = {{x, 18800}, {x, 16000}};
        b.fixed_wires.push_back(wire);
    }
    const auto corridor = build_gate_loop_drive_corridor(b, hs, 0, 2, 10.0);
    CHECK(corridor.target_layer == 0);
    CHECK(std::count_if(corridor.guide.pts_um.begin(), corridor.guide.pts_um.end(),
                        [](Vec2 p) { return p.y == 16000; }) == 2);
    RouterOptions opt;
    opt.threads = 1;
    opt.gate_loops = {hs};
    opt.only_nets = {"HG_DRV"};
    const auto r = route_board(b, opt);
    REQUIRE(r.connections == 1);
    CHECK(r.connections_routed == 1);
    CHECK(krtest::copper_connected(b, r, 0));
    CHECK(verify_routes(b, r, opt).empty());
    for (const auto& w : r.nets[0].wires) CHECK(w.layer == 0);

    b.fixed_wires.clear();
    opt.only_nets.push_back("SW");
    opt.layer_cost_multipliers = {{"F.Cu", 50.0}};
    const auto guided = route_board(b, opt);
    REQUIRE(guided.connections_routed == 2);
    CHECK(krtest::copper_connected(b, guided, 2));
    CHECK(verify_routes(b, guided, opt).empty());
    for (const auto& w : guided.nets[2].wires) CHECK(w.layer == 0);
}

TEST_CASE("Gate loop keeps one incremental result and one expansion budget", "[gate_loop][router]") {
    auto b = make_half_bridge_router_board(false);
    b.planes.clear();
    GateLoopSpec hs;
    hs.drive_net = "HG_DRV";
    hs.return_net = "SW";
    hs.same_layer_only = true;
    RouterOptions opt;
    opt.threads = 1;
    opt.gate_loops = {hs};
    opt.only_nets = {"HG_DRV"};
    opt.reroute_nets = {"HG_DRV"};
    opt.drop_dangling = true;
    opt.checkpoint = true;
    opt.plane_specs = {"GND:In1.Cu"};
    FixedWire old;
    old.net = 0;
    old.width = 250;
    old.pts = {{8000, 20000}, {14000, 20000}};
    b.fixed_wires.push_back(old);
    b.fixed_vias.push_back({0, 0, {11000, 20000}});
    std::vector<RouteResult> snapshots;
    opt.on_checkpoint = [&](const RouteResult& snap, const std::string&, int) {
        snapshots.push_back(snap);
    };
    SECTION("A selected drive can be the only net") {
        const auto r = route_board(b, opt);
        REQUIRE(r.connections == 1);
        CHECK(r.connections_routed == 1);
        CHECK(r.connections_existing == 0);
        CHECK(r.fixed_wire_removed == std::vector<uint8_t>{1});
        CHECK(r.fixed_via_removed == std::vector<uint8_t>{1});
        REQUIRE(r.removed_copper.size() == 1);
        CHECK(r.removed_copper.front().why == "rerouted");
        REQUIRE(r.power_planes.zones.size() == 1);
        REQUIRE(snapshots.size() == 1);
        CHECK(ses_text(b, r) == ses_text(b, snapshots.back()));
        CHECK(verify_routes(b, r, opt).empty());
    }
    SECTION("Reroute adds the drive to the selected returns and prunes a dangling tail") {
        opt.only_nets = {"SW"};
        old.net = 2;
        old.pts = {{8000, 18800}, {26000, 18800}, {30000, 18800}};
        b.fixed_wires.push_back(old);
        const auto r = route_board(b, opt);
        REQUIRE(r.connections == 2);
        CHECK(r.connections_routed == 2);
        REQUIRE(r.fixed_wire_removed.size() == 2);
        CHECK(r.fixed_wire_removed[0]);
        CHECK(r.fixed_wire_removed[1]);
        REQUIRE(r.fixed_wire_kept_parts.size() == 1);
        CHECK(r.fixed_wire_kept_parts.front().first == 1);
        REQUIRE(snapshots.size() == 1);
        CHECK(snapshots.front().connections == 2);
        CHECK(snapshots.front().connections_routed == 2);
        CHECK(snapshots.front().fixed_wire_removed == r.fixed_wire_removed);
        CHECK(ses_text(b, r) == ses_text(b, snapshots.front()));
        CHECK(verify_routes(b, r, opt).empty());
    }
    SECTION("The second drive gets only the unused expansions") {
        opt.plane_specs.clear();
        const auto first = route_board(b, opt);
        REQUIRE(first.expansions > 0);
        snapshots.clear();
        opt.gate_loops.front().gate_net = "HG_GATE";
        opt.only_nets.push_back("HG_GATE");
        opt.max_expansions = first.expansions;
        const auto r = route_board(b, opt);
        CHECK(r.expansions == first.expansions);
        CHECK(r.stopped_early);
        CHECK(r.connections == 2);
        CHECK(r.gate_loops_guided == 1);
        CHECK(snapshots.empty());
    }
    SECTION("A stopped phase leaves the remaining connections open") {
        opt.only_nets = {"SW", "HG_DRV", "HG_GATE"};
        opt.gate_loops.front().gate_net = "HG_GATE";
        opt.max_expansions = 1;
        const auto r = route_board(b, opt);
        CHECK(r.stopped_early);
        CHECK(r.connections == 3);
        CHECK(r.gate_loops_guided == 0);
        CHECK(snapshots.empty());
    }
}
