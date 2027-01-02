// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#ifndef _WIN32
#include <sys/stat.h>
#endif

#include "kr/pour_island_bridge.hpp"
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

TEST_CASE("Pour bridge matches KiCad 10.0.9 on the split ground pour", "[pour_bridge][pour_bridge_live]") {
    SplitPour f;
    const auto base = read_kicad_pcb(R"pcb((kicad_pcb (version 20260206) (generator "pcbnew")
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

TEST_CASE("Pour bridge DRC completeness validator enforces KiCad 10.0.9 limits fail-closed", "[pour_bridge]") {
    auto make_entry = [](const std::string& type, const std::string& sev, int idx) {
        return std::string("{\"type\":\"") + type + "\",\"severity\":\"" + sev +
               "\",\"items\":[{\"description\":\"Pad " + std::to_string(idx) +
               " [GND]\",\"pos\":{\"x\":" + std::to_string(idx) + ",\"y\":1.0}}]}";
    };
    auto make_doc = [](const std::string& viols, const std::string& opens,
                       const std::string& version = "10.0.9",
                       const std::string& extra = "") {
        return std::string("{\"kicad_version\":\"") + version +
               "\",\"coordinate_units\":\"mm\",\"included_severities\":[\"error\",\"warning\",\"exclusion\"],"
               "\"ignored_checks\":[],\"violations\":[" + viols + "],\"unconnected_items\":[" + opens + "]" + extra + "}";
    };

    // One below every KiCad 10.0.9 reporting limit: 498 opens, 498 clearance, 198 combined non-clearance.
    std::string clr_498, tw_198, opens_498;
    for (int i = 0; i < 498; ++i) {
        if (i) {
            clr_498 += ",";
            opens_498 += ",";
        }
        clr_498 += make_entry("clearance", "error", i);
        opens_498 += make_entry("unconnected_items", "error", i);
    }
    for (int i = 0; i < 198; ++i) {
        if (i) tw_198 += ",";
        tw_198 += make_entry("track_width", i < 100 ? "error" : "warning", i);
    }
    CHECK_NOTHROW(validate_pour_bridge_drc_json(make_doc(clr_498 + "," + tw_198, opens_498), "ok"));

    // At limit: 499 unconnected -> rejected fail-closed.
    CHECK_THROWS_AS(validate_pour_bridge_drc_json(
                        make_doc(clr_498, opens_498 + "," + make_entry("unconnected_items", "error", 498)), "opens"),
                    std::runtime_error);
    // At limit: 499 clearance -> rejected fail-closed.
    CHECK_THROWS_AS(validate_pour_bridge_drc_json(
                        make_doc(clr_498 + "," + make_entry("clearance", "error", 498), ""), "clearance"),
                    std::runtime_error);
    // At limit: 199 non-clearance combined error + warning -> rejected fail-closed.
    CHECK_THROWS_AS(validate_pour_bridge_drc_json(
                        make_doc(tw_198 + "," + make_entry("track_width", "warning", 198), ""), "tw"),
                    std::runtime_error);

    // Unsupported version, missing severity, incomplete flags, ignored unconnected_items, bad JSON.
    CHECK_THROWS_AS(validate_pour_bridge_drc_json(make_doc("", "", "9.0.1"), "ver"), std::runtime_error);
    CHECK_THROWS_AS(validate_pour_bridge_drc_json(make_doc("", "", "10.0.9", ",\"truncated\":true"), "trunc"),
                    std::runtime_error);
    CHECK_THROWS_AS(validate_pour_bridge_drc_json(make_doc("", "", "10.0.9", ",\"complete\":false"), "comp"),
                    std::runtime_error);
    CHECK_THROWS_AS(validate_pour_bridge_drc_json(make_doc("", "", "10.0.9", ",\"status\":\"failed\""), "st"),
                    std::runtime_error);
    CHECK_THROWS_AS(
        validate_pour_bridge_drc_json(
            "{\"kicad_version\":\"10.0.9\",\"coordinate_units\":\"mm\",\"included_severities\":[\"error\"],"
            "\"ignored_checks\":[],\"violations\":[],\"unconnected_items\":[]}",
            "sev"),
        std::runtime_error);
    CHECK_THROWS_AS(
        validate_pour_bridge_drc_json(
            "{\"kicad_version\":\"10.0.9\",\"coordinate_units\":\"mm\","
            "\"ignored_checks\":[{\"key\":\"unconnected_items\"}],\"violations\":[],\"unconnected_items\":[]}",
            "ign"),
        std::runtime_error);
    CHECK_THROWS_AS(validate_pour_bridge_drc_json("{invalid", "json"), std::runtime_error);
}

TEST_CASE("Checked pour bridge runner handles empty nets, missing KiCad, and fake DRC rejection", "[pour_bridge]") {
    SplitPour f;
    const auto base = read_kicad_pcb(R"pcb((kicad_pcb (version 20260206) (generator "pcbnew")
      (general (thickness 1.6))
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
      (gr_rect (start 0 0) (end 20 10) (stroke (width 0.05) (type solid)) (fill no) (layer "Edge.Cuts"))
      (zone (net "GND") (layer "F.Cu") (hatch edge 0.5) (connect_pads yes (clearance 0.2))
        (min_thickness 0.2) (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3))
        (polygon (pts (xy 1 1) (xy 19 1) (xy 19 9) (xy 1 9))))))pcb");
    const NativePlanInputs inputs{base, {}, {}, {}};
    auto render = [&](const RouteResult&) { return base.raw_text; };

    const auto empty_res = run_pour_island_bridges_checked(f.b, f.opt, f.r, {}, inputs, render, "/nonexistent/kicad-cli");
    CHECK(empty_res.enabled);
    CHECK(empty_res.drc_complete);
    CHECK(empty_res.plan.bridges.empty());

    CHECK_THROWS_AS(
        run_pour_island_bridges_checked(f.b, f.opt, f.r, {0}, inputs, render, "/nonexistent/kicad-cli"),
        std::runtime_error);

#ifndef _WIN32
    namespace fs = std::filesystem;
    const fs::path tmp = fs::temp_directory_path() / "kr_test_pour_bridge_fake_cli";
    fs::remove_all(tmp);
    fs::create_directories(tmp);
    const fs::path fake_cli = tmp / "fake_kicad.sh";
    const fs::path counter_file = tmp / "calls.txt";
    // Call 1 (baseline): returns two filled polygons and 1 open.
    // Call 2 (first candidate bridge): returns a new DRC warning -> must be rejected cleanly!
    // Call 3+ (next candidate + final check): returns clean 0-new-DRC refilled polygons -> accepted!
    {
        std::ofstream sh(fake_cli);
        sh << "#!/bin/sh\n"
              "out=''\n"
              "pcb=''\n"
              "while [ $# -gt 0 ]; do\n"
              "  if [ \"$1\" = '--output' ]; then out=\"$2\"; shift 2; continue; fi\n"
              "  pcb=\"$1\"; shift\n"
              "done\n"
              "n=0\n"
              "if [ -f '" << counter_file.string() << "' ]; then n=$(cat '" << counter_file.string() << "'); fi\n"
              "n=$((n + 1))\n"
              "echo $n > '" << counter_file.string() << "'\n"
              "cat > \"$pcb\" <<'EOFPCB'\n"
              "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
              "  (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n"
              "  (zone (net \"GND\") (layer \"F.Cu\") (polygon (pts (xy 1 1) (xy 19 1) (xy 19 9) (xy 1 9)))\n"
              "    (filled_polygon (layer \"F.Cu\") (pts (xy 1 1) (xy 9.6 1) (xy 9.6 9) (xy 1 9)))\n"
              "    (filled_polygon (layer \"F.Cu\") (pts (xy 10.4 1) (xy 19 1) (xy 19 9) (xy 10.4 9)))))\n"
              "EOFPCB\n"
              "if [ $n -eq 1 ]; then\n"
              "  printf '%s\\n' '{\"kicad_version\":\"10.0.9\",\"coordinate_units\":\"mm\","
              "\"included_severities\":[\"error\",\"warning\"],\"ignored_checks\":[],"
              "\"violations\":[],\"unconnected_items\":[{\"type\":\"unconnected_items\",\"severity\":\"error\","
              "\"items\":[{\"description\":\"Pad 1 [GND] of J1\",\"pos\":{\"x\":2,\"y\":5}}]}]}' > \"$out\"\n"
              "elif [ $n -eq 2 ]; then\n"
              "  printf '%s\\n' '{\"kicad_version\":\"10.0.9\",\"coordinate_units\":\"mm\","
              "\"included_severities\":[\"error\",\"warning\"],\"ignored_checks\":[],"
              "\"violations\":[{\"type\":\"track_dangling\",\"severity\":\"warning\","
              "\"items\":[{\"description\":\"Track [GND]\",\"pos\":{\"x\":5,\"y\":5}}]}],"
              "\"unconnected_items\":[]}' > \"$out\"\n"
              "else\n"
              "  printf '%s\\n' '{\"kicad_version\":\"10.0.9\",\"coordinate_units\":\"mm\","
              "\"included_severities\":[\"error\",\"warning\"],\"ignored_checks\":[],"
              "\"violations\":[],\"unconnected_items\":[]}' > \"$out\"\n"
              "fi\n";
    }
    ::chmod(fake_cli.c_str(), 0755);
    const auto res = run_pour_island_bridges_checked(f.b, f.opt, f.r, {0}, inputs, render, fake_cli.string());
    CHECK(res.drc_complete);
    CHECK(res.kicad_version == "10.0.9");
    CHECK(res.drc_rejected_trials == 1);
    CHECK(res.plan.bridges.size() == 1);
    CHECK(res.drc_before.unconnected == 1);
    CHECK(res.drc_after.unconnected == 0);
    CHECK(res.drc_after.new_errors == 0);
    CHECK(res.drc_after.new_warnings == 0);
    fs::remove_all(tmp);
#endif
}

TEST_CASE("Checked pour bridge runner verifies legal and blocked bridges with live KiCad 10.0.9",
          "[pour_bridge][pour_bridge_live]") {
    if (!std::getenv("KR_POUR_BRIDGE_KICAD")) SKIP("Set KR_POUR_BRIDGE_KICAD for a live refill.");
    SplitPour f;
    const auto make_pcb = [](bool block_back) {
        std::string s = R"pcb((kicad_pcb (version 20260206) (generator "pcbnew")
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
)pcb";
        if (block_back) s += "      (segment (start 10 1) (end 10 9) (width 0.4) (layer \"B.Cu\") (net \"SIG2\"))\n";
        s += R"pcb(      (zone (net "GND") (layer "F.Cu") (hatch edge 0.5) (connect_pads yes (clearance 0.2))
        (min_thickness 0.2) (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3))
        (polygon (pts (xy 1 1) (xy 19 1) (xy 19 9) (xy 1 9))))))pcb";
        return read_kicad_pcb(s);
    };

    SECTION("legal pour bridge connects islands cleanly with zero new KiCad DRC findings") {
        const auto base = make_pcb(false);
        const NativePlanInputs inputs{base, {}, {}, {}};
        auto render = [&](const RouteResult& r) {
            KiCadEditSet edits;
            for (const auto& v : r.nets[0].vias)
                edits.add_vias.push_back(make_kicad_via(f.b, 0, v.padstack, v.pos, true, &base));
            for (const auto& w : r.nets[0].wires) {
                KiCadSegment seg;
                seg.start_um = {w.pts.front().x, -w.pts.front().y};
                seg.end_um = {w.pts.back().x, -w.pts.back().y};
                seg.width_um = w.width;
                seg.layer = f.b.layers[w.layer].name;
                seg.net_name = "GND";
                edits.add_segments.push_back(seg);
            }
            return base.write_with_edits(edits);
        };
        const auto run = run_pour_island_bridges_checked(f.b, f.opt, f.r, {0}, inputs, render, "kicad-cli");
        CHECK(run.drc_complete);
        CHECK(run.kicad_version.starts_with("10.0.9"));
        CHECK(run.drc_before.unconnected == 1);
        CHECK(run.drc_after.unconnected == 0);
        CHECK(run.drc_after.new_errors == 0);
        CHECK(run.drc_after.new_warnings == 0);
        f.check_bridge(run.plan);
    }

    SECTION("blocked pour bridge refuses cleanly with explicit cause and zero new KiCad DRC findings") {
        f.b.fixed_wires.push_back({1, 1, 400, {{10000, -1000}, {10000, -9000}}});
        const auto base = make_pcb(true);
        const NativePlanInputs inputs{base, {}, {}, {}};
        auto render = [&](const RouteResult&) { return base.raw_text; };
        const auto run = run_pour_island_bridges_checked(f.b, f.opt, f.r, {0}, inputs, render, "kicad-cli");
        CHECK(run.drc_complete);
        CHECK(run.plan.bridges.empty());
        CHECK(run.drc_before.unconnected == 1);
        CHECK(run.drc_after.unconnected == 1);
        CHECK(run.drc_after.new_errors == 0);
        CHECK(run.drc_after.new_warnings == 0);
        REQUIRE(run.plan.after.at(0).size() == 2);
        CHECK(run.plan.after.at(0)[1].cause.find("SIG") != std::string::npos);
    }
}

TEST_CASE("Pour bridge gap-proximate search bridges large offset polygons via existing vias and facing fill sites",
          "[pour_bridge]") {
    // Two large polygons whose 3x3 bbox centers are blocked by wide horizontal keepouts,
    // while their facing boundary gap (x = 9.6..10.4 mm, y = 2.0..3.0 mm) is clear on B.Cu.
    Board b;
    b.layers = {{"F.Cu"}, {"B.Cu"}};
    b.boundaries = {{{0, 0}, {30000, 0}, {30000, -20000}, {0, -20000}}};
    b.vias.push_back({"Via", 600, 300, 0, 1});
    b.forbid_via_in_pad = true;
    b.nets = {{"GND", {0, 1}, 200, 200, 0, "Default"}, {"SIG", {}, 400, 200, -1, "Default"}};
    b.pads.push_back({"J1", "1", 0, {2000, -18000}, {{0, Shape::rect(1500, -18500, 2500, -17500)}}});
    b.pads.push_back({"J2", "1", 0, {28000, -18000}, {{0, Shape::rect(27500, -18500, 28500, -17500)}}});
    // Full vertical separator on F.Cu splits the GND pour at x = 15 mm.
    b.fixed_wires.push_back({1, 0, 400, {{15000, -1000}, {15000, -19000}}});
    // On B.Cu, block y = -4500..-19500 (so every 3x3 bbox point at y = -5500, -10000, -14500 is blocked!),
    // leaving only the facing northern corridor y = -1500..-3500 open on B.Cu.
    b.keepouts.push_back({Keepout::Kind::All, 1, Shape::rect(14600, -19500, 15400, -4500)});

    RouteResult r;
    r.nets.resize(2);
    // Add an existing routed via on the left island inside the open northern corridor,
    // and a fixed via on the right island inside the open northern corridor.
    r.nets[0].vias.push_back({0, {13500, -2500}});
    b.fixed_vias.push_back({0, 0, {16500, -2500}});

    KiCadPcb pcb;
    pcb.zones.resize(1);
    pcb.zones[0].net_name = "GND";
    pcb.zones[0].layers = {"F.Cu"};
    pcb.zones[0].filled_polygons = {fill(1000, 14600, 1000, 19000), fill(15400, 29000, 1000, 19000)};

    RouterOptions opt;
    const auto plan = plan_pour_island_bridges(b, opt, r, {0}, [&](const RouteResult&) { return pcb; });
    REQUIRE(plan.bridges.size() == 1);
    CHECK(plan.bridges[0].wire.layer == 1);
    // Connected directly between the two existing through-vias on B.Cu -> 0 new vias needed!
    CHECK(plan.bridges[0].vias.empty());
    CHECK(plan.after.at(0).size() == 1);

    // Without existing vias, gap-proximate fill sites in the open northern corridor still bridge with 2 new vias!
    r.nets[0].vias.clear();
    b.fixed_vias.clear();
    const auto plan2 = plan_pour_island_bridges(b, opt, r, {0}, [&](const RouteResult&) { return pcb; });
    REQUIRE(plan2.bridges.size() == 1);
    CHECK(plan2.bridges[0].wire.layer == 1);
    CHECK(plan2.bridges[0].vias.size() == 2);
    CHECK(plan2.after.at(0).size() == 1);
    RouteResult trial = r;
    trial.nets[0].wires.push_back(plan2.bridges[0].wire);
    trial.nets[0].vias = plan2.bridges[0].vias;
    CHECK(verify_routes(b, trial, opt).empty());
}

TEST_CASE("Pour bridge accepts exact KiCad rule-clearance antipad on a foreign plane layer", "[pour_bridge]") {
    // Regression: on a 4-layer board, KiCad refills a foreign GND plane on In1.Cu right up to
    // the exact rule clearance (via_radius + zone_clearance, without the router's extra margin).
    SplitPour f;
    f.b.layers = {{"F.Cu"}, {"In1.Cu"}, {"B.Cu"}};
    f.b.vias[0].bot = 2;
    f.b.nets.push_back({"PWR", {}, 200, 200, 0, "Default"});
    f.opt.clearance_margin_um = 10.0;
    const auto plan = plan_pour_island_bridges(f.b, f.opt, f.r, {0}, [&](const RouteResult& r) {
        auto pcb = f.pcb;
        // Foreign PWR plane on In1.Cu with exact rule-clearance antipads (no extra +10 um router margin)
        // around any placed GND via.
        KiCadZone pwr;
        pwr.net_name = "PWR";
        pwr.layers = {"In1.Cu"};
        pwr.clearance_um = 200.0;
        const double antipad = f.b.vias[0].diameter / 2.0 + 200.0;  // 500 um exact rule clearance
        if (r.nets[0].vias.empty()) {
            auto z = fill(1000, 19000);
            z.layer = "In1.Cu";
            z.net_name = "PWR";
            pwr.filled_polygons.push_back(z);
        } else {
            // Place a foreign plane polygon strictly between the two vias at exact antipad distance (500 um)
            // from BOTH via centers (zero extra router margin), matching KiCad's antipad cutout.
            double x_lo = 1e9, x_hi = -1e9;
            for (const auto& v : r.nets[0].vias) {
                x_lo = std::min(x_lo, v.pos.x);
                x_hi = std::max(x_hi, v.pos.x);
            }
            auto z = fill(x_lo + antipad, x_hi - antipad);
            z.layer = "In1.Cu";
            z.net_name = "PWR";
            pwr.filled_polygons.push_back(z);
        }
        pcb.zones.push_back(pwr);
        return pcb;
    });
    REQUIRE(plan.bridges.size() == 1);
    CHECK(plan.bridges[0].wire.layer == 2);  // Must NOT cut the foreign PWR plane on In1.Cu!
    CHECK(plan.after.at(0).size() == 1);
}
