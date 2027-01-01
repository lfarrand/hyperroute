// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 49 (PR 1 of 2): closed-loop place-route-solve-verify over real copper,
// and trace width from design current and stackup copper weight.

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <locale>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "kr/cli.hpp"
#include "kr/decoupling_placement.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/placement_compare.hpp"
#include "fixtures.hpp"
#include "kicad_drc.hpp"
#include "route_checks.hpp"

using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
using namespace kr;

namespace {

std::uint64_t fnv1a_64(std::string_view data) {
    std::uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : data) {
        h ^= static_cast<std::uint64_t>(c);
        h *= 1099511628211ULL;
    }
    return h;
}

std::string fmt_mm(double mm) {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::fixed << std::setprecision(4) << mm;
    std::string s = os.str();
    if (s.find('.') != std::string::npos) {
        while (!s.empty() && s.back() == '0') s.pop_back();
        if (!s.empty() && s.back() == '.') s.pop_back();
    }
    if (s == "-0" || s.empty()) s = "0";
    return s;
}

std::string make_uuid(int id) {
    char buf[40];
    std::snprintf(buf, sizeof(buf), "10000000-0000-4000-8000-%012d", id);
    return buf;
}

struct TestNetDecl {
    int id = 0;
    std::string name;
};

struct TestPartDecl {
    std::string ref;
    std::string value;
    std::string footprint = "Resistor_SMD:R_1206_3216Metric";
    int uuid_num = 1;
    double x_mm = 10.0;
    double y_mm = 10.0;
    double angle_deg = 0.0;
    std::string layer = "F.Cu";
    bool locked = false;
    double pad_dx_mm = 1.6;
    double pad_w_mm = 1.2;
    double pad_h_mm = 1.6;
    double crtyd_hx_mm = 2.6;
    double crtyd_hy_mm = 1.4;
    int net1_id = 1;
    std::string net1_name = "+5V_PWR";
    int net2_id = 2;
    std::string net2_name = "GND";
    bool thru_hole = false;
    std::string mpn;
};

std::string make_test_footprint(const TestPartDecl& p) {
    const bool back = (p.layer == "B.Cu");
    const std::string cy = back ? "B.CrtYd" : "F.CrtYd";
    const std::string fab = back ? "B.Fab" : "F.Fab";
    const std::string mask = back ? "B.Mask" : "F.Mask";
    const std::string paste = back ? "B.Paste" : "F.Paste";

    std::string s;
    s += "\t(footprint \"" + p.footprint + "\"\n";
    if (p.locked) s += "\t\t(locked yes)\n";
    s += "\t\t(layer \"" + p.layer + "\")\n";
    s += "\t\t(uuid \"" + make_uuid(p.uuid_num) + "\")\n";
    s += "\t\t(at " + fmt_mm(p.x_mm) + " " + fmt_mm(p.y_mm) + " " + fmt_mm(p.angle_deg) + ")\n";
    s += "\t\t(property \"Reference\" \"" + p.ref + "\"\n"
         "\t\t\t(at 0 -2.2 " + fmt_mm(p.angle_deg) + ")\n"
         "\t\t\t(layer \"" + fab + "\")\n"
         "\t\t\t(uuid \"" + make_uuid(p.uuid_num * 10 + 1) + "\")\n"
         "\t\t\t(effects (font (size 1 1) (thickness 0.15)))\n"
         "\t\t)\n";
    s += "\t\t(property \"Value\" \"" + p.value + "\"\n"
         "\t\t\t(at 0 2.2 " + fmt_mm(p.angle_deg) + ")\n"
         "\t\t\t(layer \"" + fab + "\")\n"
         "\t\t\t(uuid \"" + make_uuid(p.uuid_num * 10 + 2) + "\")\n"
         "\t\t\t(effects (font (size 1 1) (thickness 0.15)))\n"
         "\t\t)\n";
    if (!p.mpn.empty()) {
        s += "\t\t(property \"MPN\" \"" + p.mpn + "\"\n"
             "\t\t\t(at 0 0 " + fmt_mm(p.angle_deg) + ")\n"
             "\t\t\t(layer \"" + fab + "\")\n"
             "\t\t\t(hide yes)\n"
             "\t\t\t(uuid \"" + make_uuid(p.uuid_num * 10 + 3) + "\")\n"
             "\t\t\t(effects (font (size 1 1) (thickness 0.15)))\n"
             "\t\t)\n";
    }
    s += "\t\t(fp_rect (start " + fmt_mm(-p.crtyd_hx_mm) + " " + fmt_mm(-p.crtyd_hy_mm) +
         ") (end " + fmt_mm(p.crtyd_hx_mm) + " " + fmt_mm(p.crtyd_hy_mm) +
         ") (stroke (width 0.05) (type solid)) (fill none) (layer \"" + cy +
         "\") (uuid \"" + make_uuid(p.uuid_num * 10 + 4) + "\"))\n";

    auto emit_pad = [&](const std::string& num, double lx, int nid, const std::string& nname, int uid) {
        if (p.thru_hole) {
            s += "\t\t(pad \"" + num + "\" thru_hole circle (at " + fmt_mm(lx) + " 0 " +
                 fmt_mm(p.angle_deg) + ") (size " + fmt_mm(p.pad_w_mm) + " " + fmt_mm(p.pad_w_mm) +
                 ") (drill 0.6) (layers \"*.Cu\" \"*.Mask\") (net " + std::to_string(nid) +
                 " \"" + nname + "\") (uuid \"" + make_uuid(uid) + "\"))\n";
        } else {
            s += "\t\t(pad \"" + num + "\" smd rect (at " + fmt_mm(lx) + " 0 " +
                 fmt_mm(p.angle_deg) + ") (size " + fmt_mm(p.pad_w_mm) + " " + fmt_mm(p.pad_h_mm) +
                 ") (layers \"" + p.layer + "\" \"" + paste + "\" \"" + mask + "\") (net " +
                 std::to_string(nid) + " \"" + nname + "\") (uuid \"" + make_uuid(uid) + "\"))\n";
        }
    };
    emit_pad("1", -p.pad_dx_mm, p.net1_id, p.net1_name, p.uuid_num * 10 + 5);
    emit_pad("2", p.pad_dx_mm, p.net2_id, p.net2_name, p.uuid_num * 10 + 6);
    s += "\t)\n";
    return s;
}

std::string make_kicad_board(
    double width_mm,
    double height_mm,
    const std::vector<TestNetDecl>& nets,
    const std::vector<TestPartDecl>& parts,
    std::optional<double> copper_thickness_mm = 0.035,
    bool with_outline = true,
    const std::string& extra_body = "") {
    std::string s;
    s += "(kicad_pcb\n";
    s += "\t(version 20241229)\n";
    s += "\t(generator \"pcbnew\")\n";
    s += "\t(generator_version \"10.0\")\n";
    s += "\t(general\n"
         "\t\t(thickness 1.6)\n"
         "\t\t(legacy_teardrops no)\n"
         "\t)\n";
    s += "\t(paper \"A4\")\n";
    s += "\t(layers\n"
         "\t\t(0 \"F.Cu\" signal)\n"
         "\t\t(31 \"B.Cu\" signal)\n"
         "\t\t(32 \"B.Adhes\" user \"B.Adhesive\")\n"
         "\t\t(33 \"F.Adhes\" user \"F.Adhesive\")\n"
         "\t\t(34 \"B.Paste\" user)\n"
         "\t\t(35 \"F.Paste\" user)\n"
         "\t\t(36 \"B.SilkS\" user \"B.Silkscreen\")\n"
         "\t\t(37 \"F.SilkS\" user \"F.Silkscreen\")\n"
         "\t\t(38 \"B.Mask\" user)\n"
         "\t\t(39 \"F.Mask\" user)\n"
         "\t\t(44 \"Edge.Cuts\" user)\n"
         "\t\t(46 \"B.CrtYd\" user \"B.Courtyard\")\n"
         "\t\t(47 \"F.CrtYd\" user \"F.Courtyard\")\n"
         "\t\t(48 \"B.Fab\" user)\n"
         "\t\t(49 \"F.Fab\" user)\n"
         "\t)\n";
    s += "\t(setup\n";
    if (copper_thickness_mm.has_value()) {
        const std::string t = fmt_mm(*copper_thickness_mm);
        s += "\t\t(stackup\n"
             "\t\t\t(layer \"F.Cu\" (type \"copper\") (thickness " + t + "))\n"
             "\t\t\t(layer \"dielectric 1\" (type \"core\") (thickness 1.53) (material \"FR4\") (epsilon_r 4.5))\n"
             "\t\t\t(layer \"B.Cu\" (type \"copper\") (thickness " + t + "))\n"
             "\t\t\t(copper_finish \"None\")\n"
             "\t\t\t(dielectric_constraints no)\n"
             "\t\t)\n";
    }
    s += "\t\t(pad_to_mask_clearance 0)\n"
         "\t\t(allow_soldermask_bridges_in_footprints no)\n"
         "\t)\n";

    s += "\t(net 0 \"\")\n";
    for (const auto& n : nets) {
        s += "\t(net " + std::to_string(n.id) + " \"" + n.name + "\")\n";
    }

    if (with_outline) {
        s += "\t(gr_rect (start 0 0) (end " + fmt_mm(width_mm) + " " + fmt_mm(height_mm) +
             ") (stroke (width 0.1) (type solid)) (fill none) (layer \"Edge.Cuts\") (uuid \"" +
             make_uuid(9001) + "\"))\n";
    }

    for (const auto& p : parts) {
        s += make_test_footprint(p);
    }
    s += extra_body;
    s += ")\n";
    return s;
}

void verify_all_nets_clean_and_connected(const PlaceRouteLoopResult& res, const PlaceRouteLoopOptions& opt) {
    RouterOptions ro = opt.router_options;
    ro.verify = true;
    const auto viols = verify_routes(res.final_router_board, res.final_route_result, ro);
    CHECK(viols.empty());
    CHECK(res.final_route_result.connections_routed == res.final_route_result.connections);
    for (std::size_t ni = 0; ni < res.final_router_board.nets.size(); ++ni) {
        if (res.final_router_board.nets[ni].pads.size() < 2) continue;
        if (res.final_route_result.nets[ni].fanout) continue;  // connected via planned power plane zone
        CHECK(krtest::copper_connected(res.final_router_board, res.final_route_result,
                                       static_cast<int>(ni)));
    }
}

}  // namespace

TEST_CASE("Grid placement keeps the winning copper and repeats across router thread counts", "[gpu_placer]") {
    const auto pcb = read_kicad_pcb_file(KR_SOURCE_DIR "/tests/fixtures/reuse-target.kicad_pcb");
    PlaceRouteLoopOptions options;
    options.placement_mode = PlacementMode::All;
    options.max_rounds = 1;
    options.gpu_placer = true;
    std::string output, report;
    for (int threads : {1, 4, 1}) {
        options.threads = threads;
        const auto result = run_place_route_verify_loop(pcb, options);
        INFO(result.error);
        REQUIRE(result.gpu_placement);
        const auto& grid = *result.gpu_placement;
        INFO(grid.to_json());
        REQUIRE(grid.board);
        CHECK(grid.starts == 8);
        CHECK(grid.scored == grid.starts);
        REQUIRE(result.rounds.size() == 1);
        const auto& round = result.rounds.front();
        CHECK(round.placement_legal);
        CHECK(round.placement_violations == 0);
        CHECK(grid.score.routed_connections == round.connections_routed);
        CHECK(grid.score.total_connections == round.connections);
        CHECK(grid.score.vias == round.vias);
        CHECK(grid.score.wirelength_um == round.total_length_mm * 1000.0);
        verify_all_nets_clean_and_connected(result, options);
        REQUIRE_FALSE(result.final_pcb_text.empty());
        const auto json = format_place_route_loop_json(result);
        CHECK_THAT(json, ContainsSubstring(grid.to_json()));
        if (output.empty()) {
            output = result.final_pcb_text;
            report = json;
        }
        CHECK(result.final_pcb_text == output);
        CHECK(json == report);
    }
}

TEST_CASE("Grid placement refuses unverified pours and invalid trials", "[gpu_placer]") {
    auto pcb = read_kicad_pcb_file(KR_SOURCE_DIR "/tests/fixtures/reuse-target.kicad_pcb");
    PlaceRouteLoopOptions options;
    options.gpu_placer = true;
    options.max_rounds = 1;
    SECTION("Multiple rounds") { options.max_rounds = 2; }
    SECTION("Automatic copper") { options.enable_auto_planes = true; }
    SECTION("Explicit plane") { options.router_options.plane_specs.push_back("GND:B.Cu"); }
    SECTION("Existing copper pour") { pcb.zones.emplace_back().layers = {"B.Cu"}; }
    SECTION("No legal grid position") { options.placer_options.outline_margin_um = 50000; }
    const auto result = run_place_route_verify_loop(pcb, options);
    CHECK(result.verdict == LoopVerdict::InvalidInput);
    CHECK_FALSE(result.error.empty());
    CHECK(result.final_pcb_text.empty());
}

TEST_CASE("The grid command needs a routed placement", "[gpu_placer]") {
    std::ostringstream out, err;
    CHECK(run_cli({"--placer-gpu"}, out, err) == kExitUsage);
    CHECK(run_cli({"--placer-gpu", "--place", "all", "--place-only"}, out, err) == kExitUsage);
    CHECK(run_cli({"--placer-gpu", "--place", "all", "--place-rounds", "2"}, out, err) == kExitUsage);
    CHECK(run_cli({"--placer-gpu", "--place", "missing", "--pcb-in",
                   KR_SOURCE_DIR "/tests/fixtures/reuse-target.kicad_pcb"}, out, err) == kExitOk);
    CHECK_THAT(out.str(), ContainsSubstring("routed=3/3"));
}

TEST_CASE("A trial rejects output files and invalid expansion limits", "[placement-trial]") {
    std::ostringstream out, err;
    CHECK(run_cli({"--placement-trial", "0"}, out, err) == kExitUsage);
    CHECK(run_cli({"--placement-trial", "200", "--input", "missing-552.dsn", "--grid-um", "100",
                   "--max-iterations", "2", "--output", "trial.ses"}, out, err) == kExitUsage);
    CHECK(run_cli({"--placement-trial", "200", "--input", "missing-552.dsn", "--grid-um", "100",
                   "--max-iterations", "2"}, out, err) == kExitError);
    CHECK(out.str().empty());
}

TEST_CASE("A short path is blocked and a narrow slot closes on the coarse grid", "[placement-trial]") {
    krtest::BoardSpec spec;
    spec.layers = 1;
    spec.with_via = false;
    spec.comps = {{"SMD1", "A", 8000, 5000}, {"SMD1", "B", 12000, 5000}};
    spec.nets = {{"N", {"A-1", "B-1"}}};
    spec.extra_structure = "(keepout \"\" (polygon F.Cu 0  9000 -10 11000 -10 11000 10010 9000 10010))\n";
    RouterOptions options;
    options.max_iterations = 2;
    options.grid_um = 50;
    const auto blocked = read_dsn(krtest::make_dsn(spec));
    const auto closed = run_placement_trial(blocked, options, 500000);
    CHECK(closed.failed_connections == 1);
    CHECK(closed.contested_cells == 0);
    CHECK_THROWS_AS(run_placement_trial(blocked, options, 0), std::invalid_argument);

    // Only the fine grid has a row at 4500 um. Both pads set the grid offset to zero.
    spec.extra_structure =
        "(keepout \"\" (polygon F.Cu 0  9000 -10 11000 -10 11000 4075 9000 4075))\n"
        "(keepout \"\" (polygon F.Cu 0  9000 4925 11000 4925 11000 10010 9000 10010))\n";
    const auto slot = read_dsn(krtest::make_dsn(spec));
    const auto normal = run_placement_trial(slot, options, 500000);
    CHECK(normal.passes == 1);
    CHECK(normal.failed_connections == 0);
    CHECK(normal.expansions > 0);
    CHECK_FALSE(normal.budget_reached);
    CHECK(run_placement_trial(slot, options, 1).budget_reached);
    options.threads = 4;
    CHECK(run_placement_trial(slot, options, 500000) == normal);
    const auto full = route_board(slot, options);
    CHECK(verify_routes(slot, full, options).empty());
    CHECK(krtest::copper_connected(slot, full, 0));
    options.grid_um = 1000;
    CHECK(run_placement_trial(slot, options, 500000).failed_connections == 1);
}

TEST_CASE("Two crossing nets contest cells before repair", "[placement-trial]") {
    krtest::BoardSpec spec;
    spec.layers = 1;
    spec.with_via = false;
    spec.comps = {{"SMD1", "A", 1000, 5000}, {"SMD1", "B", 19000, 5000},
                  {"SMD1", "C", 10000, 1100}, {"SMD1", "D", 10000, 8900}};
    spec.nets = {{"X", {"A-1", "B-1"}}, {"Y", {"C-1", "D-1"}}};
    RouterOptions options;
    options.grid_um = 100;
    options.max_iterations = 2;
    const auto trial = run_placement_trial(read_dsn(krtest::make_dsn(spec)), options, 500000);
    CHECK(trial.passes == 2);
    CHECK(trial.contested_cells > 0);
    CHECK(trial.failed_connections == 0);
}

// ---------------------------------------------------------------------------
// 1. Self-correcting copper ampacity & IR-drop loop (surgical WidenAndReroute)
// ---------------------------------------------------------------------------

TEST_CASE("PlaceRouteLoop: surgical widen-and-reroute corrects real-copper ampacity failure",
          "[place_route_loop]") {
    const std::vector<TestNetDecl> nets = {{1, "+5V_PWR"}, {2, "GND"}};
    std::vector<TestPartDecl> parts;
    {
        TestPartDecl p;
        p.ref = "J1"; p.value = "PWR_IN"; p.uuid_num = 10;
        p.x_mm = 8.0; p.y_mm = 12.0; p.locked = true;
        p.pad_dx_mm = 2.0; p.pad_w_mm = 2.0; p.pad_h_mm = 2.4;
        p.crtyd_hx_mm = 3.5; p.crtyd_hy_mm = 2.0;
        p.net1_id = 1; p.net1_name = "+5V_PWR";
        p.net2_id = 2; p.net2_name = "GND";
        parts.push_back(p);
    }
    {
        TestPartDecl p;
        p.ref = "R1"; p.value = "LOAD"; p.uuid_num = 20;
        p.x_mm = 30.0; p.y_mm = 12.0; p.locked = true;
        p.pad_dx_mm = 2.0; p.pad_w_mm = 2.0; p.pad_h_mm = 2.4;
        p.crtyd_hx_mm = 3.5; p.crtyd_hy_mm = 2.0;
        p.net1_id = 1; p.net1_name = "+5V_PWR";
        p.net2_id = 2; p.net2_name = "GND";
        parts.push_back(p);
    }

    const std::string pcb_text = make_kicad_board(40.0, 24.0, nets, parts, 0.035);

    PlaceRouteLoopOptions opt;
    opt.placement_mode = PlacementMode::Off;
    opt.max_rounds = 4;
    opt.initial_current_sizing = false;  // Round 1 starts at default 250 um -> fails 2.5 A real-copper check
    opt.net_currents.push_back({"+5V_PWR", 2.5, 10.0, 25.0, "", ""});
    opt.thermal_dc_options.cell_size_um = 500.0;

    const PlaceRouteLoopResult res = run_place_route_verify_loop_from_text(pcb_text, opt);
    INFO("bridge_test=" << format_place_route_loop_json(res));
    REQUIRE(res.verdict == LoopVerdict::Converged);
    CHECK(res.recommended_exit_code == 0);
    CHECK(res.rounds_run >= 2);
    CHECK(res.rounds_run <= opt.max_rounds);
    REQUIRE(res.rounds.size() >= 2);

    // Round 1 failed copper ampacity and chose surgical WidenAndReroute.
    CHECK_FALSE(res.rounds[0].copper_checks.all_passed);
    CHECK(res.rounds[0].correction_action == CorrectionAction::WidenAndReroute);
    CHECK_FALSE(res.rounds[0].widened_nets.empty());
    CHECK(res.rounds[0].widened_nets[0] == "+5V_PWR");

    // Final round passed all real-copper checks and widened the trace cleanly.
    const auto& last = res.rounds.back();
    CHECK(last.placement_legal);
    CHECK(last.verifier_violations == 0);
    CHECK(last.copper_checks.all_passed);
    REQUIRE(last.copper_checks.entries.size() == 1);
    CHECK(last.copper_checks.entries[0].min_routed_width_um >
          res.rounds[0].copper_checks.entries[0].min_routed_width_um);
    CHECK(res.unmet_requirements.empty());

    verify_all_nets_clean_and_connected(res, opt);
}

// ---------------------------------------------------------------------------
// 2. Self-correcting thermal placement loop (RePlaceThermal + WidenAndRePlace)
// ---------------------------------------------------------------------------

TEST_CASE("PlaceRouteLoop: self-correcting thermal re-placement cools overheating neighbor",
          "[place_route_loop]") {
    const std::vector<TestNetDecl> nets = {{1, "SW"}, {2, "GND"}};
    std::vector<TestPartDecl> parts;
    // Locked hot inductor L1 on left side of a 50 mm x 28 mm board.
    {
        TestPartDecl p;
        p.ref = "L1"; p.value = "4.7uH"; p.uuid_num = 10;
        p.x_mm = 10.0; p.y_mm = 14.0; p.locked = true;
        p.pad_dx_mm = 1.6; p.pad_w_mm = 1.4; p.pad_h_mm = 1.6;
        p.crtyd_hx_mm = 2.8; p.crtyd_hy_mm = 1.8;
        p.net1_id = 1; p.net1_name = "SW";
        p.net2_id = 2; p.net2_name = "GND";
        parts.push_back(p);
    }
    // Movable temperature-sensitive capacitor C1 initially placed off-board; wirelength alone
    // pulls it tightly beside L1, exceeding its real-copper derating limit in Round 1.
    {
        TestPartDecl p;
        p.ref = "C1"; p.value = "10uF"; p.uuid_num = 20;
        p.x_mm = 60.0; p.y_mm = 14.0; p.locked = false;
        p.pad_dx_mm = 1.2; p.pad_w_mm = 1.0; p.pad_h_mm = 1.2;
        p.crtyd_hx_mm = 2.2; p.crtyd_hy_mm = 1.4;
        p.net1_id = 1; p.net1_name = "SW";
        p.net2_id = 2; p.net2_name = "GND";
        parts.push_back(p);
    }

    const std::string pcb_text = make_kicad_board(50.0, 28.0, nets, parts, 0.035);

    // First measure Round-1 (wirelength-only) solved C1 temperature to pick an exact realistic
    // derating threshold that fails when C1 hugs L1 and passes once pushed away.
    PlaceRouteLoopOptions probe_opt;
    probe_opt.placement_mode = PlacementMode::Missing;
    probe_opt.max_rounds = 1;
    probe_opt.thermal_placement_options.thermal_weight = 0.0;
    probe_opt.thermal_dc_options.cell_size_um = 1000.0;
    probe_opt.part_thermal_specs = {
        {"L1", 2.0, 25.0, std::nullopt, 5.0, std::nullopt, std::nullopt},
        {"C1", 0.0, 25.0, 200.0, 5.0, std::nullopt, std::nullopt},
    };
    const PlaceRouteLoopResult probe = run_place_route_verify_loop_from_text(pcb_text, probe_opt);
    INFO(format_place_route_loop_json(probe));
    REQUIRE(probe.rounds.size() == 1);
    double r1_c1_temp = 25.0;
    for (const auto& pt : probe.rounds[0].part_thermals) {
        if (pt.ref == "C1") r1_c1_temp = pt.solved_temp_c;
    }
    REQUIRE(r1_c1_temp > 40.0);

    // Set C1 derating limit strictly below its Round-1 hugging temperature, well above ambient.
    const double c1_limit_c = 25.0 + (r1_c1_temp - 25.0) * 0.72;

    PlaceRouteLoopOptions opt = probe_opt;
    opt.max_rounds = 4;
    opt.part_thermal_specs = {
        {"L1", 2.0, 25.0, std::nullopt, 5.0, std::nullopt, std::nullopt},
        {"C1", 0.0, 25.0, c1_limit_c, 5.0, std::nullopt, std::nullopt},
    };

    const PlaceRouteLoopResult res = run_place_route_verify_loop_from_text(pcb_text, opt);
    INFO("bridge_test=" << format_place_route_loop_json(res));
    REQUIRE(res.verdict == LoopVerdict::Converged);
    CHECK(res.recommended_exit_code == 0);
    CHECK(res.rounds_run >= 2);
    CHECK(res.rounds[0].correction_action == CorrectionAction::RePlaceThermal);
    REQUIRE(res.rounds[0].thermally_penalized_parts.size() == 1);
    CHECK(res.rounds[0].thermally_penalized_parts[0] == "C1");

    // Verify C1 cooled below limit in the converged round and all constraints/routes hold.
    double final_c1_temp = 999.0;
    for (const auto& pt : res.rounds.back().part_thermals) {
        if (pt.ref == "C1") {
            final_c1_temp = pt.solved_temp_c;
            CHECK(pt.passed);
            CHECK(pt.simulated);
        }
    }
    CHECK(final_c1_temp <= c1_limit_c + 1e-3);
    CHECK(final_c1_temp < r1_c1_temp);
    CHECK(res.rounds.back().placement_legal);
    CHECK(res.rounds.back().verifier_violations == 0);
    verify_all_nets_clean_and_connected(res, opt);

    // Also exercise combined WidenAndRePlace when BOTH copper ampacity AND part thermal fail.
    PlaceRouteLoopOptions both_opt = opt;
    both_opt.initial_current_sizing = false;
    both_opt.net_currents.push_back({"SW", 2.0, 10.0, 25.0, "", ""});
    const PlaceRouteLoopResult both_res = run_place_route_verify_loop_from_text(pcb_text, both_opt);
    CHECK(both_res.rounds.size() >= 2);
    CHECK(both_res.rounds[0].correction_action == CorrectionAction::WidenAndRePlace);
    CHECK(both_res.verdict == LoopVerdict::Converged);
    verify_all_nets_clean_and_connected(both_res, both_opt);
}

// ---------------------------------------------------------------------------
// 3. Uncorrectable board: bounded termination + exact unmet_requirements
// ---------------------------------------------------------------------------

TEST_CASE("PlaceRouteLoop: uncorrectable board terminates at max_rounds with non-zero exit",
          "[place_route_loop]") {
    const std::vector<TestNetDecl> nets = {{1, "+12V"}, {2, "GND"}};
    std::vector<TestPartDecl> parts;
    {
        TestPartDecl p;
        p.ref = "U1"; p.value = "REG"; p.uuid_num = 10;
        p.x_mm = 10.0; p.y_mm = 10.0; p.locked = false;
        p.net1_id = 1; p.net1_name = "+12V";
        p.net2_id = 2; p.net2_name = "GND";
        parts.push_back(p);
    }
    {
        TestPartDecl p;
        p.ref = "R1"; p.value = "10k"; p.uuid_num = 20;
        p.x_mm = 22.0; p.y_mm = 10.0; p.locked = false;
        p.net1_id = 1; p.net1_name = "+12V";
        p.net2_id = 2; p.net2_name = "GND";
        parts.push_back(p);
    }

    const std::string pcb_text = make_kicad_board(32.0, 20.0, nets, parts, 0.035);

    // Impossible self-heating budget: 1.5 W on a small 32x20 mm board cannot stay under 35 C at 25 C ambient.
    PlaceRouteLoopOptions opt;
    opt.placement_mode = PlacementMode::All;
    opt.max_rounds = 3;
    opt.thermal_dc_options.cell_size_um = 1000.0;
    opt.part_thermal_specs = {
        {"U1", 1.5, 25.0, 35.0, 2.0, std::nullopt, std::nullopt},
    };
    opt.net_currents.push_back({"+12V", 1.5, 10.0, 25.0, "", ""});
    opt.net_constraints.push_back({"+12V", 0.0001, std::nullopt});  // impossible 0.1 mV IR drop

    const PlaceRouteLoopResult res = run_place_route_verify_loop_from_text(pcb_text, opt);
    INFO("tdc_ok=" << res.final_thermal_dc.ok << " tdc_err=" << res.final_thermal_dc.error
         << " json=" << format_place_route_loop_json(res));
    REQUIRE(res.verdict == LoopVerdict::Uncorrectable);
    CHECK(res.recommended_exit_code == 1);
    CHECK(res.rounds_run == opt.max_rounds);
    CHECK(static_cast<int>(res.rounds.size()) == opt.max_rounds);
    CHECK_FALSE(res.unmet_requirements.empty());

    bool found_u1 = false;
    bool found_net = false;
    for (const auto& u : res.unmet_requirements) {
        if (u.kind == "part_thermal" && u.target == "U1") {
            found_u1 = true;
            CHECK(u.delta_value > 0.0);
        }
        if (u.kind == "copper_current" && u.target == "+12V") {
            found_net = true;
        }
    }
    CHECK(found_u1);
    CHECK(found_net);

    // Under PlacementMode::Off with only a part thermal failure, no placement move is possible,
    // so the loop terminates cleanly on Round 1 as Uncorrectable without wasted rounds.
    PlaceRouteLoopOptions off_opt;
    off_opt.placement_mode = PlacementMode::Off;
    off_opt.max_rounds = 4;
    off_opt.thermal_dc_options.cell_size_um = 1000.0;
    off_opt.part_thermal_specs = {
        {"U1", 6.0, 25.0, 30.0, 2.0, std::nullopt, std::nullopt},
    };
    const PlaceRouteLoopResult off_res = run_place_route_verify_loop_from_text(pcb_text, off_opt);
    CHECK(off_res.verdict == LoopVerdict::Uncorrectable);
    CHECK(off_res.rounds_run == 1);
}

// ---------------------------------------------------------------------------
// 4. Two-copper-weight test (0.5 oz = 17.5 um vs 2.0 oz = 70.0 um)
// ---------------------------------------------------------------------------

TEST_CASE("PlaceRouteLoop: two copper weights (0.5 oz vs 2.0 oz) yield wider vs narrower traces",
          "[place_route_loop]") {
    const std::vector<TestNetDecl> nets = {{1, "+5V_BUS"}, {2, "GND"}};
    std::vector<TestPartDecl> parts;
    {
        TestPartDecl p;
        p.ref = "J1"; p.value = "IN"; p.uuid_num = 10;
        p.x_mm = 10.0; p.y_mm = 15.0; p.locked = true;
        p.pad_dx_mm = 2.5; p.pad_w_mm = 3.0; p.pad_h_mm = 3.2;
        p.crtyd_hx_mm = 4.5; p.crtyd_hy_mm = 2.5;
        p.net1_id = 1; p.net1_name = "+5V_BUS";
        p.net2_id = 2; p.net2_name = "GND";
        parts.push_back(p);
    }
    {
        TestPartDecl p;
        p.ref = "J2"; p.value = "OUT"; p.uuid_num = 20;
        p.x_mm = 34.0; p.y_mm = 15.0; p.locked = true;
        p.pad_dx_mm = 2.5; p.pad_w_mm = 3.0; p.pad_h_mm = 3.2;
        p.crtyd_hx_mm = 4.5; p.crtyd_hy_mm = 2.5;
        p.net1_id = 1; p.net1_name = "+5V_BUS";
        p.net2_id = 2; p.net2_name = "GND";
        parts.push_back(p);
    }

    const std::string pcb_half_oz = make_kicad_board(44.0, 30.0, nets, parts, 0.0175);
    const std::string pcb_two_oz = make_kicad_board(44.0, 30.0, nets, parts, 0.070);
    const std::string pcb_no_stackup = make_kicad_board(44.0, 30.0, nets, parts, std::nullopt);

    PlaceRouteLoopOptions opt;
    opt.placement_mode = PlacementMode::Off;
    opt.max_rounds = 4;
    opt.net_currents.push_back({"+5V_BUS", 2.5, 10.0, 25.0, "", ""});
    opt.thermal_dc_options.cell_size_um = 500.0;

    const PlaceRouteLoopResult res_thin = run_place_route_verify_loop_from_text(pcb_half_oz, opt);
    const PlaceRouteLoopResult res_thick = run_place_route_verify_loop_from_text(pcb_two_oz, opt);
    const PlaceRouteLoopResult res_fallback = run_place_route_verify_loop_from_text(pcb_no_stackup, opt);

    REQUIRE(res_thin.verdict == LoopVerdict::Converged);
    REQUIRE(res_thick.verdict == LoopVerdict::Converged);
    REQUIRE(res_fallback.verdict == LoopVerdict::Converged);

    CHECK(res_thin.assumptions.copper_thickness_source == "stackup");
    CHECK(res_thick.assumptions.copper_thickness_source == "stackup");
    CHECK(res_fallback.assumptions.copper_thickness_source == "default_fallback_1oz_outer_0.5oz_inner");

    REQUIRE(res_thin.rounds.back().copper_checks.entries.size() == 1);
    REQUIRE(res_thick.rounds.back().copper_checks.entries.size() == 1);
    const auto& thin_e = res_thin.rounds.back().copper_checks.entries[0];
    const auto& thick_e = res_thick.rounds.back().copper_checks.entries[0];

    CHECK(thin_e.passed);
    CHECK(thick_e.passed);
    CHECK(thin_e.narrowest_layer_thickness_um == Approx(17.5));
    CHECK(thick_e.narrowest_layer_thickness_um == Approx(70.0));
    // Thinner 0.5 oz copper MUST yield strictly wider routed traces than thicker 2.0 oz copper.
    CHECK(thin_e.min_routed_width_um > thick_e.max_routed_width_um);
    CHECK(thin_e.target_width_um > thick_e.target_width_um * 2.5);

    verify_all_nets_clean_and_connected(res_thin, opt);
    verify_all_nets_clean_and_connected(res_thick, opt);
}

// ---------------------------------------------------------------------------
// 5. Thread determinism (1t == 4t bit-identical JSON, poses, wires, PCB text)
// ---------------------------------------------------------------------------

TEST_CASE("PlaceRouteLoop: 1t == 4t bit-identical output across placement, routing, and JSON",
          "[place_route_loop]") {
    const std::vector<TestNetDecl> nets = {{1, "+5V"}, {2, "SIG1"}, {3, "GND"}};
    std::vector<TestPartDecl> parts;
    {
        TestPartDecl p;
        p.ref = "U1"; p.value = "REG"; p.uuid_num = 10;
        p.x_mm = 10.0; p.y_mm = 12.0; p.locked = true;
        p.net1_id = 1; p.net1_name = "+5V";
        p.net2_id = 3; p.net2_name = "GND";
        parts.push_back(p);
    }
    {
        TestPartDecl p;
        p.ref = "R1"; p.value = "1k"; p.uuid_num = 20;
        p.x_mm = 50.0; p.y_mm = 10.0; p.locked = false;
        p.net1_id = 1; p.net1_name = "+5V";
        p.net2_id = 2; p.net2_name = "SIG1";
        parts.push_back(p);
    }
    {
        TestPartDecl p;
        p.ref = "C1"; p.value = "100nF"; p.uuid_num = 30;
        p.x_mm = 55.0; p.y_mm = 20.0; p.locked = false;
        p.net1_id = 2; p.net1_name = "SIG1";
        p.net2_id = 3; p.net2_name = "GND";
        parts.push_back(p);
    }

    const std::string pcb_text = make_kicad_board(42.0, 26.0, nets, parts, 0.035);

    PlaceRouteLoopOptions opt1;
    opt1.placement_mode = PlacementMode::Missing;
    opt1.max_rounds = 3;
    opt1.threads = 1;
    opt1.net_currents.push_back({"+5V", 1.5, 10.0, 25.0, "", ""});
    opt1.part_thermal_specs = {{"U1", 0.2, 25.0, 110.0, 5.0, std::nullopt, std::nullopt}};
    opt1.thermal_dc_options.cell_size_um = 1000.0;

    PlaceRouteLoopOptions opt4 = opt1;
    opt4.threads = 4;
    opt4.capture_floorplan_svg = true;

    const PlaceRouteLoopResult res1 = run_place_route_verify_loop_from_text(pcb_text, opt1);
    const PlaceRouteLoopResult res4 = run_place_route_verify_loop_from_text(pcb_text, opt4);

    INFO("res1=" << format_place_route_loop_json(res1));
    REQUIRE(res1.verdict == LoopVerdict::Converged);
    REQUIRE(res4.verdict == LoopVerdict::Converged);
    CHECK(format_place_route_loop_json(res1) == format_place_route_loop_json(res4));
    CHECK(res1.floorplan_svg.empty());
    CHECK_FALSE(res4.floorplan_svg.empty());
    CHECK(res4.floorplan_svg == preview_floorplan(read_kicad_pcb(pcb_text), opt4).svg);
    CHECK(res1.final_pcb_text == res4.final_pcb_text);
    REQUIRE(res1.final_placement.parts.size() == res4.final_placement.parts.size());
    for (std::size_t i = 0; i < res1.final_placement.parts.size(); ++i) {
        CHECK(res1.final_placement.parts[i].x_um == res4.final_placement.parts[i].x_um);
        CHECK(res1.final_placement.parts[i].y_um == res4.final_placement.parts[i].y_um);
        CHECK(res1.final_placement.parts[i].angle_deg == res4.final_placement.parts[i].angle_deg);
    }
}

// ---------------------------------------------------------------------------
// 6. Placement modes (Off/Missing/All), FloorplanSpec, PartDataCache,
//    baseline comparisons, invalid inputs, and mandatory JSON disclosure
// ---------------------------------------------------------------------------

TEST_CASE("PlaceRouteLoop: modes, FloorplanSpec, PartDataCache, baselines & JSON disclosure",
          "[place_route_loop]") {
    const std::vector<TestNetDecl> nets = {{1, "+3V3"}, {2, "SIG"}, {3, "GND"}};
    std::vector<TestPartDecl> parts;
    {
        TestPartDecl p;
        p.ref = "U1"; p.value = "MCU"; p.uuid_num = 10;
        p.x_mm = 10.0; p.y_mm = 12.0; p.locked = false;
        p.mpn = "TEST-MCU-001";
        p.net1_id = 1; p.net1_name = "+3V3";
        p.net2_id = 2; p.net2_name = "SIG";
        parts.push_back(p);
    }
    {
        TestPartDecl p;
        p.ref = "R1"; p.value = "10k"; p.uuid_num = 20;
        p.x_mm = 26.0; p.y_mm = 12.0; p.locked = false;
        p.net1_id = 2; p.net1_name = "SIG";
        p.net2_id = 3; p.net2_name = "GND";
        parts.push_back(p);
    }
    {
        TestPartDecl p;
        p.ref = "C1"; p.value = "100nF"; p.uuid_num = 30;
        p.x_mm = 65.0; p.y_mm = 12.0; p.locked = false;  // off-board
        p.net1_id = 1; p.net1_name = "+3V3";
        p.net2_id = 3; p.net2_name = "GND";
        parts.push_back(p);
    }

    const std::string pcb_text = make_kicad_board(44.0, 26.0, nets, parts, 0.035);
    const KiCadPcb pcb = read_kicad_pcb(pcb_text);

    // Populate an offline PartDataCache (Item 43) for U1.
    PartDataCache cache;
    const auto queries = extract_board_part_queries(pcb);
    for (const auto& q : queries) {
        if (q.mpn == "TEST-MCU-001") {
            PartThermalElectricalRecord rec;
            rec.key = q;
            rec.role = PartRole::Microcontroller;
            rec.provenance.provider = "offline_test_fixture";
            rec.provenance.read_method = "structured_field";
            rec.provenance.fetched_utc = "2026-12-16T00:00:00Z";
            rec.max_power_w = {0.15, PartValueQualification::ExactMax, "datasheet", "W"};
            rec.t_case_max_c = {105.0, PartValueQualification::ExactMax, "datasheet", "C"};
            REQUIRE(cache.put(rec));
        }
    }

    // Mode::Missing keeps on-board U1 & R1 fixed and places off-board C1 inside outline.
    {
        PlaceRouteLoopOptions opt;
        opt.placement_mode = PlacementMode::Missing;
        opt.part_data_cache = &cache;
        opt.thermal_dc_options.cell_size_um = 1000.0;
        PlaceRouteLoopResult res = run_place_route_verify_loop(pcb, opt);
        INFO("modes_missing=" << format_place_route_loop_json(res));
        REQUIRE(res.verdict == LoopVerdict::Converged);
        CHECK(res.assumptions.part_data_provenance.find("cache:offline_test_fixture") != std::string::npos);

        const auto* u1 = res.final_placement.find_part("U1");
        const auto* r1 = res.final_placement.find_part("R1");
        const auto* c1 = res.final_placement.find_part("C1");
        REQUIRE(u1 != nullptr);
        REQUIRE(r1 != nullptr);
        REQUIRE(c1 != nullptr);
        CHECK(u1->x_um == Approx(10000.0));
        CHECK(r1->x_um == Approx(26000.0));
        CHECK(c1->x_um >= 0.0);
        CHECK(c1->x_um <= 44000.0);

        // Attach baseline comparison and verify mandatory JSON disclosure fields.
        res.comparison = compare_place_route_loop_baselines(pcb, opt, res);
        const std::string json = format_place_route_loop_json(res);
        CHECK(json.find("\"schema_version\":1") != std::string::npos);
        CHECK(json.find("\"temperatures_are_simulated\":true") != std::string::npos);
        CHECK(json.find(kThermalDcDisclaimer) != std::string::npos);
        CHECK(json.find("Every temperature reported here is simulated") != std::string::npos);
        CHECK(json.find("widen_and_reroute_first_then_replace_thermal") != std::string::npos);
        CHECK(json.find("\"designer_baseline\"") != std::string::npos);
        CHECK(json.find("\"non_thermal_baseline\"") != std::string::npos);
        verify_all_nets_clean_and_connected(res, opt);
    }

    // Mode::All with FloorplanSpec hard fence.
    {
        FloorplanSpec fp;
        FloorplanBlock b_left;
        b_left.name = "left_zone";
        b_left.domain = "digital";
        b_left.refs = {"U1"};
        b_left.hard_fence_um = FloorplanBox{2000.0, -24000.0, 20000.0, -2000.0};
        fp.blocks.push_back(b_left);

        FloorplanBlock b_right;
        b_right.name = "right_zone";
        b_right.domain = "power";
        b_right.refs = {"R1", "C1"};
        b_right.hard_fence_um = FloorplanBox{22000.0, -24000.0, 42000.0, -2000.0};
        fp.blocks.push_back(b_right);

        PlaceRouteLoopOptions opt;
        opt.placement_mode = PlacementMode::All;
        opt.floorplan = fp;
        opt.thermal_dc_options.cell_size_um = 1000.0;
        const PlaceRouteLoopResult res = run_place_route_verify_loop(pcb, opt);
        REQUIRE(res.verdict == LoopVerdict::Converged);
        const auto* u1 = res.final_placement.find_part("U1");
        const auto* r1 = res.final_placement.find_part("R1");
        REQUIRE(u1 != nullptr);
        REQUIRE(r1 != nullptr);
        CHECK(u1->x_um <= 20000.0 + 1.0);
        CHECK(r1->x_um >= 22000.0 - 1.0);
        verify_all_nets_clean_and_connected(res, opt);
    }

    // Invalid input handling.
    {
        PlaceRouteLoopOptions bad;
        bad.max_rounds = 0;
        const auto r0 = run_place_route_verify_loop(pcb, bad);
        CHECK(r0.verdict == LoopVerdict::InvalidInput);
        CHECK(r0.recommended_exit_code == 2);

        bad.max_rounds = 2;
        bad.threads = -1;
        CHECK(run_place_route_verify_loop(pcb, bad).verdict == LoopVerdict::InvalidInput);

        bad.threads = 1;
        bad.width_escalation_factor = 1.0;
        CHECK(run_place_route_verify_loop(pcb, bad).verdict == LoopVerdict::InvalidInput);

        // Missing outline under PlacementMode::Missing must be refused.
        const std::string no_outline_pcb = make_kicad_board(40.0, 24.0, nets, parts, 0.035, false);
        PlaceRouteLoopOptions mopt;
        mopt.placement_mode = PlacementMode::Missing;
        CHECK(run_place_route_verify_loop_from_text(no_outline_pcb, mopt).verdict ==
              LoopVerdict::InvalidInput);

        // Malformed .kicad_pcb text.
        CHECK(run_place_route_verify_loop_from_text("(kicad_pcb (unclosed", mopt).verdict ==
              LoopVerdict::InvalidInput);

        // Infeasible floorplan.
        FloorplanSpec bad_fp;
        FloorplanBlock blk;
        blk.name = "missing_part";
        blk.refs = {"DOES_NOT_EXIST"};
        bad_fp.blocks.push_back(blk);
        PlaceRouteLoopOptions fopt;
        fopt.placement_mode = PlacementMode::All;
        fopt.floorplan = bad_fp;
        const auto fr = run_place_route_verify_loop(pcb, fopt);
        CHECK(fr.verdict == LoopVerdict::InvalidInput);
        REQUIRE_FALSE(fr.unmet_requirements.empty());
        CHECK(fr.unmet_requirements[0].kind == "floorplan");
    }
}

// ---------------------------------------------------------------------------
// 7. Bridge coverage: back-side parts, thru-hole pads, design rules, vias,
//    and lossless write-back round-trip
// ---------------------------------------------------------------------------

TEST_CASE("PlaceRouteLoop: bridge handles back-side, thru-hole, keepouts, rules & lossless write-back",
          "[place_route_loop]") {
    const std::vector<TestNetDecl> nets = {{1, "PWR"}, {2, "GND"}};
    std::vector<TestPartDecl> parts;
    {
        TestPartDecl p;
        p.ref = "J1"; p.value = "HDR"; p.uuid_num = 10;
        p.x_mm = 10.0; p.y_mm = 12.0; p.locked = true; p.thru_hole = true;
        p.pad_dx_mm = 2.0; p.pad_w_mm = 1.6; p.pad_h_mm = 1.6;
        p.net1_id = 1; p.net1_name = "PWR";
        p.net2_id = 2; p.net2_name = "GND";
        parts.push_back(p);
    }
    {
        TestPartDecl p;
        p.ref = "R1"; p.value = "100R"; p.uuid_num = 20;
        p.x_mm = 28.0; p.y_mm = 12.0; p.layer = "B.Cu"; p.locked = true;
        p.net1_id = 1; p.net1_name = "PWR";
        p.net2_id = 2; p.net2_name = "GND";
        parts.push_back(p);
    }

    // Add a wire keepout zone on F.Cu in the middle and an old dummy segment to verify replacement.
    const std::string extra =
        "\t(segment (start 1 1) (end 2 1) (width 0.25) (layer \"F.Cu\") (net 1) (uuid \"" +
        make_uuid(8001) + "\"))\n"
        "\t(zone (net 0) (net_name \"\") (layer \"F.Cu\") (uuid \"" + make_uuid(8002) + "\")\n"
        "\t\t(name \"KO_TRACK\")\n"
        "\t\t(keepout (tracks not_allowed) (vias allowed) (pads allowed) (copperpour allowed) (footprints allowed))\n"
        "\t\t(polygon (pts (xy 18 8) (xy 21 8) (xy 21 16) (xy 18 16)))\n"
        "\t)\n";

    const std::string pcb_text = make_kicad_board(40.0, 24.0, nets, parts, 0.035, true, extra);

    KiCadDesignRules rules;
    rules.board_rules.min_track_width_um = 250.0;
    rules.board_rules.min_clearance_um = 200.0;
    rules.board_rules.min_copper_edge_clearance_um = 500.0;
    KiCadNetClass nc;
    nc.name = "Default";
    nc.track_width_um = 300.0;
    nc.clearance_um = 200.0;
    nc.via_diameter_um = 650.0;
    nc.via_drill_um = 300.0;
    rules.net_classes.push_back(nc);

    PlaceRouteLoopOptions opt;
    opt.placement_mode = PlacementMode::Off;
    opt.design_rules = rules;
    opt.net_currents.push_back({"PWR", 1.2, 10.0, 25.0, "J1-1", "R1-1"});
    opt.thermal_dc_options.cell_size_um = 500.0;

    const PlaceRouteLoopResult res = run_place_route_verify_loop_from_text(pcb_text, opt);
    INFO("bridge_test=" << format_place_route_loop_json(res));
    REQUIRE(res.verdict == LoopVerdict::Converged);
    REQUIRE_FALSE(res.final_pcb_text.empty());

    // Re-parse the written-back .kicad_pcb and verify old segment replaced, new segments &
    // keepout preserved, and all copper connected.
    const KiCadPcb roundtripped = read_kicad_pcb(res.final_pcb_text);
    CHECK(roundtripped.segments.size() >= 2);
    CHECK(roundtripped.zones.size() == 1);
    CHECK(roundtripped.zones[0].is_keepout);
    verify_all_nets_clean_and_connected(res, opt);

    // Enum string helper sanity checks.
    CHECK(std::string(loop_verdict_name(LoopVerdict::Converged)) == "converged");
    CHECK(std::string(loop_verdict_name(LoopVerdict::Uncorrectable)) == "uncorrectable");
    CHECK(std::string(loop_verdict_name(LoopVerdict::InvalidInput)) == "invalid_input");
    CHECK(std::string(correction_action_name(CorrectionAction::None)) == "none");
    CHECK(std::string(correction_action_name(CorrectionAction::WidenAndReroute)) == "widen_and_reroute");
    CHECK(std::string(correction_action_name(CorrectionAction::RePlaceThermal)) == "replace_thermal");
    CHECK(std::string(correction_action_name(CorrectionAction::WidenAndRePlace)) == "widen_and_replace");
}

// ---------------------------------------------------------------------------
// 8. Complex geometry: cutouts, footprint-forbid keepouts, NPTH, routed vias,
//    auto-planes, floorplan keep-away/adjacency, PartDataCache variants
// ---------------------------------------------------------------------------

TEST_CASE("PlaceRouteLoop: cutouts, keepouts, NPTH, vias, planes & floorplan constraints",
          "[place_route_loop]") {
    const std::vector<TestNetDecl> nets = {{1, "+5V"}, {2, "SIG"}, {3, "GND"}};
    std::vector<TestPartDecl> parts;
    {
        TestPartDecl p;
        p.ref = "J1"; p.value = "IN"; p.uuid_num = 10;
        p.x_mm = 10.0; p.y_mm = 14.0; p.locked = true;
        p.net1_id = 1; p.net1_name = "+5V";
        p.net2_id = 3; p.net2_name = "GND";
        parts.push_back(p);
    }
    {
        // On B.Cu so routing +5V from F.Cu J1 to B.Cu R1 requires a through-via!
        TestPartDecl p;
        p.ref = "R1"; p.value = "1k"; p.uuid_num = 20;
        p.x_mm = 36.0; p.y_mm = 14.0; p.layer = "B.Cu"; p.locked = true;
        p.mpn = "TEST-RES-001";
        p.net1_id = 1; p.net1_name = "+5V";
        p.net2_id = 2; p.net2_name = "SIG";
        parts.push_back(p);
    }
    {
        TestPartDecl p;
        p.ref = "C1"; p.value = "100nF"; p.uuid_num = 30;
        p.x_mm = 64.0; p.y_mm = 14.0; p.locked = false;  // off-board
        p.mpn = "TEST-CAP-001";
        p.net1_id = 2; p.net1_name = "SIG";
        p.net2_id = 3; p.net2_name = "GND";
        parts.push_back(p);
    }

    // Add interior cutout, footprint-forbid keepout, all-layer via keepout, NPTH mounting hole,
    // old via, and a footprint with no courtyard to cover every bridge fallback cleanly.
    const std::string extra =
        "\t(gr_rect (start 22 4) (end 26 8) (stroke (width 0.1) (type solid)) (fill none) "
        "(layer \"Edge.Cuts\") (uuid \"" + make_uuid(9101) + "\"))\n"
        "\t(zone (net 0) (net_name \"\") (layer \"F.Cu\") (uuid \"" + make_uuid(9102) + "\")\n"
        "\t\t(name \"NO_PARTS\")\n"
        "\t\t(keepout (tracks allowed) (vias allowed) (pads allowed) (copperpour allowed) (footprints not_allowed))\n"
        "\t\t(polygon (pts (xy 20 20) (xy 28 20) (xy 28 26) (xy 20 26)))\n"
        "\t)\n"
        "\t(zone (net 0) (net_name \"\") (layers \"*.Cu\") (uuid \"" + make_uuid(9103) + "\")\n"
        "\t\t(name \"NO_VIAS\")\n"
        "\t\t(keepout (tracks allowed) (vias not_allowed) (pads allowed) (copperpour allowed) (footprints allowed))\n"
        "\t\t(polygon (pts (xy 2 2) (xy 5 2) (xy 5 5) (xy 2 5)))\n"
        "\t)\n"
        "\t(via (at 2 2) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 1) (uuid \"" +
        make_uuid(9104) + "\"))\n"
        "\t(footprint \"MountingHole:MH_3mm\"\n"
        "\t\t(locked yes)\n"
        "\t\t(layer \"F.Cu\")\n"
        "\t\t(uuid \"" + make_uuid(9105) + "\")\n"
        "\t\t(at 44 24 0)\n"
        "\t\t(property \"Reference\" \"H1\" (at 0 -2 0) (layer \"F.Fab\") (uuid \"" + make_uuid(9106) +
        "\") (effects (font (size 1 1) (thickness 0.15))))\n"
        "\t\t(property \"Value\" \"MH\" (at 0 2 0) (layer \"F.Fab\") (uuid \"" + make_uuid(9107) +
        "\") (effects (font (size 1 1) (thickness 0.15))))\n"
        "\t\t(pad \"\" np_thru_hole circle (at 0 0) (size 1.5 1.5) (drill 1.5) (layers \"*.Cu\" \"*.Mask\") (uuid \"" +
        make_uuid(9108) + "\"))\n"
        "\t)\n";

    const std::string pcb_text = make_kicad_board(50.0, 30.0, nets, parts, 0.035, true, extra);
    const KiCadPcb pcb = read_kicad_pcb(pcb_text);

    // Populate PartDataCache with t_ambient_max_c, t_j_max_c, and theta_ja_c_per_w.
    PartDataCache cache;
    for (const auto& q : extract_board_part_queries(pcb)) {
        if (q.mpn == "TEST-RES-001") {
            PartThermalElectricalRecord rec;
            rec.key = q;
            rec.role = PartRole::Resistor;
            rec.provenance.provider = "test_amb";
            rec.provenance.read_method = "structured_field";
            rec.provenance.fetched_utc = "2026-12-16T00:00:00Z";
            rec.t_ambient_max_c = {125.0, PartValueQualification::ExactMax, "datasheet", "C"};
            rec.theta_ja_c_per_w = {60.0, PartValueQualification::Nominal, "datasheet", "C/W"};
            REQUIRE(cache.put(rec));
        } else if (q.mpn == "TEST-CAP-001") {
            PartThermalElectricalRecord rec;
            rec.key = q;
            rec.role = PartRole::Capacitor;
            rec.provenance.provider = "test_tj";
            rec.provenance.read_method = "structured_field";
            rec.provenance.fetched_utc = "2026-12-16T00:00:00Z";
            rec.t_j_max_c = {105.0, PartValueQualification::ExactMax, "datasheet", "C"};
            REQUIRE(cache.put(rec));
        }
    }

    KiCadDesignRules rules;
    rules.board_rules.min_track_width_um = 250.0;
    rules.board_rules.min_clearance_um = 200.0;
    rules.board_rules.min_via_diameter_um = 600.0;
    rules.board_rules.min_via_drill_um = 300.0;
    rules.board_rules.min_hole_clearance_um = 250.0;
    rules.board_rules.min_hole_to_hole_um = 250.0;
    rules.board_rules.min_copper_edge_clearance_um = 500.0;

    FloorplanSpec fp;
    FloorplanBlock b_in;
    b_in.name = "input";
    b_in.domain = "power";
    b_in.refs = {"J1"};
    fp.blocks.push_back(b_in);
    FloorplanBlock b_sig;
    b_sig.name = "signal";
    b_sig.domain = "digital";
    b_sig.refs = {"R1", "C1"};
    fp.blocks.push_back(b_sig);
    fp.keep_away.push_back({"input", "signal", 3000.0, 1.0, false, {}});
    fp.adjacency.push_back({"input", "signal", 1.0, 0.0, {}});

    PlaceRouteLoopOptions opt;
    opt.placement_mode = PlacementMode::Missing;
    opt.floorplan = fp;
    opt.design_rules = rules;
    opt.part_data_cache = &cache;
    opt.enable_auto_planes = true;
    opt.net_currents.push_back({"+5V", 0.6, 10.0, 25.0, "", ""});
    opt.net_constraints.push_back({"+5V", std::nullopt, 15.0});
    opt.part_thermal_specs = {
        {"J1", 0.15, 25.0, 105.0, 5.0, 16.0, std::nullopt},
    };
    opt.thermal_dc_options.cell_size_um = 1000.0;

    const PlaceRouteLoopResult res = run_place_route_verify_loop(pcb, opt);
    INFO("test8=" << format_place_route_loop_json(res));
    REQUIRE(res.verdict == LoopVerdict::Converged);
    CHECK(res.rounds.back().vias >= 1);
    REQUIRE_FALSE(res.final_pcb_text.empty());

    const KiCadPcb written = read_kicad_pcb(res.final_pcb_text);
    CHECK(written.vias.size() >= 1);
    verify_all_nets_clean_and_connected(res, opt);
}

// ---------------------------------------------------------------------------
// 9. Error / edge-case coverage: thermal runaway, missing/unrouted net checks,
//    write-back error path, and JSON error formatting
// ---------------------------------------------------------------------------

TEST_CASE("PlaceRouteLoop: thermal runaway, copper-check errors, and write-back error handling",
          "[place_route_loop]") {
    const std::vector<TestNetDecl> nets = {{1, "+12V"}, {2, "GND"}};
    std::vector<TestPartDecl> parts;
    {
        TestPartDecl p;
        p.ref = "U1"; p.value = "REG"; p.uuid_num = 10;
        p.x_mm = 10.0; p.y_mm = 10.0; p.locked = true;
        p.net1_id = 1; p.net1_name = "+12V";
        p.net2_id = 2; p.net2_name = "GND";
        parts.push_back(p);
    }
    {
        // 10 ohm directly across +12V and GND => Item 44 infers 14.4 W => thermal runaway > 1500 C.
        TestPartDecl p;
        p.ref = "R1"; p.value = "10R"; p.uuid_num = 20;
        p.x_mm = 22.0; p.y_mm = 10.0; p.locked = true;
        p.net1_id = 1; p.net1_name = "+12V";
        p.net2_id = 2; p.net2_name = "GND";
        parts.push_back(p);
    }

    const std::string pcb_text = make_kicad_board(32.0, 20.0, nets, parts, 0.035);
    const KiCadPcb pcb = read_kicad_pcb(pcb_text);

    PlaceRouteLoopOptions runaway_opt;
    runaway_opt.placement_mode = PlacementMode::Off;
    runaway_opt.max_rounds = 2;
    runaway_opt.part_thermal_specs = {{"U1", 1.0, 25.0, 85.0, 5.0, std::nullopt, std::nullopt}};
    runaway_opt.thermal_dc_options.cell_size_um = 1000.0;

    const PlaceRouteLoopResult runaway = run_place_route_verify_loop(pcb, runaway_opt);
    CHECK(runaway.verdict == LoopVerdict::Uncorrectable);
    bool saw_solver_unmet = false;
    for (const auto& u : runaway.unmet_requirements) {
        if (u.kind == "thermal_dc_solver") saw_solver_unmet = true;
    }
    CHECK(saw_solver_unmet);

    // Format InvalidInput error JSON (covers result.error & json_escape).
    PlaceRouteLoopResult err_res;
    err_res.verdict = LoopVerdict::InvalidInput;
    err_res.recommended_exit_code = 2;
    err_res.error = "bad \"input\"\n\t\\path\r\b\f\x01";
    const std::string err_json = format_place_route_loop_json(err_res);
    CHECK(err_json.find("\\\"input\\\"") != std::string::npos);
    CHECK(err_json.find("\\u0001") != std::string::npos);

    // Direct check_routed_copper_currents on missing net and unrouted net.
    Board empty_board = build_router_board_from_kicad_pcb(pcb, extract_placement_board(pcb));
    RouteResult empty_route;
    empty_route.nets.resize(empty_board.nets.size());
    for (std::size_t ni = 0; ni < empty_board.nets.size(); ++ni) {
        empty_route.nets[ni].connections = 1;
        empty_route.nets[ni].connections_routed = 0;
    }
    ThermalDcBoard empty_tdc;
    ThermalDcReport empty_rep;
    const CopperCurrentCheckResult ccr = check_routed_copper_currents(
        empty_board, empty_route, pcb.stackup, empty_tdc, empty_rep,
        {{"NO_SUCH_NET", 2.0, 10.0, 25.0, "", ""}, {"+12V", 2.0, 10.0, 25.0, "", ""}});
    CHECK_FALSE(ccr.all_passed);
    CHECK(ccr.checked_count == 2);
    CHECK(ccr.failed_count == 2);
    REQUIRE(ccr.unmet.size() == 2);
    CHECK(ccr.unmet[0].target == "NO_SUCH_NET");
    CHECK(ccr.unmet[1].unit == "count");
    CHECK(ccr.unmet[1].delta_value == 1);

    // A complete router count alone does not establish a conducting path.
    for (auto& net : empty_route.nets) net.connections_routed = net.connections;
    const auto disconnected = check_routed_copper_currents(
        empty_board, empty_route, pcb.stackup, empty_tdc, empty_rep,
        {{"+12V", 2.0, 10.0, 25.0, "", ""}});
    REQUIRE(disconnected.unmet.size() == 1);
    CHECK(disconnected.unmet[0].unit == "A");
    CHECK(disconnected.unmet[0].delta_value == 2);

    // Also verify a single 300 um via carrying 1.8 A is caught by both min-cut & via-barrel checks.
    {
        TestPartDecl a;
        a.ref = "J1"; a.value = "IN"; a.uuid_num = 10; a.x_mm = 10.0; a.y_mm = 10.0; a.locked = true;
        a.net1_id = 1; a.net1_name = "+12V"; a.net2_id = 2; a.net2_name = "GND";
        TestPartDecl b = a;
        b.ref = "R1"; b.value = "10k"; b.uuid_num = 20; b.x_mm = 26.0; b.layer = "B.Cu";
        const std::string via_pcb = make_kicad_board(36.0, 20.0, nets, {a, b}, 0.035);
        PlaceRouteLoopOptions vopt;
        vopt.placement_mode = PlacementMode::Off;
        vopt.max_rounds = 1;
        vopt.net_currents.push_back({"+12V", 1.8, 10.0, 25.0, "", ""});
        vopt.thermal_dc_options.cell_size_um = 500.0;
        const PlaceRouteLoopResult vres = run_place_route_verify_loop_from_text(via_pcb, vopt);
        CHECK(vres.verdict == LoopVerdict::Uncorrectable);
        REQUIRE(vres.rounds.size() == 1);
        CHECK_FALSE(vres.rounds[0].copper_checks.all_passed);
    }

    // write_placed_routed_kicad_pcb error path on unknown footprint uuid.
    std::vector<std::string> write_errs;
    PlacementMove bad_move;
    bad_move.ref = "U1";
    bad_move.uuid = "99999999-9999-4999-8999-999999999999";
    bad_move.new_x_um = 12000.0;
    bad_move.new_y_um = 12000.0;
    const std::string bad_out =
        write_placed_routed_kicad_pcb(pcb, {bad_move}, empty_board, empty_route, true, &write_errs);
    CHECK(bad_out.empty());
    CHECK_FALSE(write_errs.empty());
}

// ---------------------------------------------------------------------------
// 10. Live KiCad 10 DRC export board (placed + routed + through-via)
// ---------------------------------------------------------------------------

TEST_CASE("PlaceRouteLoop: placed and routed board exports clean KiCad PCB for live DRC",
          "[place_route_loop]") {
    const std::vector<TestNetDecl> nets = {{1, "+5V_PWR"}, {2, "SIG_OUT"}, {3, "GND"}};
    std::vector<TestPartDecl> parts;
    {
        TestPartDecl p;
        p.ref = "J1"; p.value = "PWR_IN"; p.uuid_num = 10;
        p.x_mm = 10.0; p.y_mm = 14.0; p.locked = true;
        p.pad_dx_mm = 2.0; p.pad_w_mm = 2.0; p.pad_h_mm = 2.2;
        p.crtyd_hx_mm = 3.5; p.crtyd_hy_mm = 2.0;
        p.net1_id = 1; p.net1_name = "+5V_PWR";
        p.net2_id = 3; p.net2_name = "GND";
        parts.push_back(p);
    }
    {
        TestPartDecl p;
        p.ref = "R1"; p.value = "10k"; p.uuid_num = 20;
        p.x_mm = 36.0; p.y_mm = 14.0; p.layer = "F.Cu"; p.locked = true;
        p.pad_dx_mm = 2.0; p.pad_w_mm = 2.0; p.pad_h_mm = 2.2;
        p.crtyd_hx_mm = 3.5; p.crtyd_hy_mm = 2.0;
        p.net1_id = 1; p.net1_name = "+5V_PWR";
        p.net2_id = 2; p.net2_name = "SIG_OUT";
        parts.push_back(p);
    }
    {
        // Initially off-board on B.Cu: placed legally by the loop and routed to F.Cu R1/J1 via through-vias!
        TestPartDecl p;
        p.ref = "C1"; p.value = "100nF"; p.uuid_num = 30;
        p.x_mm = 60.0; p.y_mm = 14.0; p.layer = "B.Cu"; p.locked = false;
        p.pad_dx_mm = 1.6; p.pad_w_mm = 1.2; p.pad_h_mm = 1.6;
        p.crtyd_hx_mm = 2.8; p.crtyd_hy_mm = 1.6;
        p.net1_id = 2; p.net1_name = "SIG_OUT";
        p.net2_id = 3; p.net2_name = "GND";
        parts.push_back(p);
    }

    const std::string pcb_text = make_kicad_board(46.0, 28.0, nets, parts, 0.035);
    PlaceRouteLoopOptions opt;
    opt.placement_mode = PlacementMode::Missing;
    opt.max_rounds = 4;
    opt.net_currents.push_back({"+5V_PWR", 1.8, 10.0, 25.0, "", ""});
    opt.part_thermal_specs = {{"J1", 0.1, 25.0, 100.0, 5.0, std::nullopt, std::nullopt}};
    opt.thermal_dc_options.cell_size_um = 500.0;

    const PlaceRouteLoopResult res = run_place_route_verify_loop_from_text(pcb_text, opt);
    INFO("test10=" << format_place_route_loop_json(res));
    REQUIRE(res.verdict == LoopVerdict::Converged);
    REQUIRE_FALSE(res.final_pcb_text.empty());
    verify_all_nets_clean_and_connected(res, opt);

    // Optional live KiCad DRC export hook (enabled when KR_EXPORT_LOOP_PCB_PATH is set).
    std::string export_path;
#ifdef _WIN32
    char* env_buf = nullptr;
    std::size_t env_len = 0;
    if (_dupenv_s(&env_buf, &env_len, "KR_EXPORT_LOOP_PCB_PATH") == 0 && env_buf != nullptr) {
        export_path.assign(env_buf);
        std::free(env_buf);
    }
#else
    if (const char* p = std::getenv("KR_EXPORT_LOOP_PCB_PATH")) {
        export_path.assign(p);
    }
#endif
    if (!export_path.empty()) {
        std::filesystem::create_directories(std::filesystem::path(export_path).parent_path());
        std::ofstream ofs(export_path, std::ios::binary);
        REQUIRE(ofs.good());
        ofs << res.final_pcb_text;
        ofs.close();
        REQUIRE(ofs.good());
    }
}

TEST_CASE("Standalone and threaded placement use the same connector gap",
          "[connector][place_route_loop]") {
    TestPartDecl socket;
    socket.ref = "J1";
    socket.value = "USB";
    socket.x_mm = 48;
    socket.crtyd_hx_mm = 4;
    TestPartDecl load;
    load.ref = "R1";
    load.uuid_num = 2;
    load.locked = true;
    load.x_mm = 15;
    const auto pcb = read_kicad_pcb(make_kicad_board(
        40, 24, {{1, "+5V_PWR"}, {2, "GND"}}, {socket, load}));
    PlaceRouteLoopOptions opt;
    opt.floorplan.connectors.push_back({"J1", "right", 0, {}});
    opt.router_options.edge_clearance_um = 800;
    opt.threads = 1;
    const auto only = run_place_only(pcb, opt);
    INFO(only.error);
    REQUIRE(only.ok);
    REQUIRE(only.placer.report.connectors.size() == 1);
    CHECK(only.placer.report.connectors.front().gap_um == 1050);
    CHECK(only.placer.board.parts.front().pos_um.x == Approx(36750));
    const auto repeated = run_place_only(read_kicad_pcb(only.placed_pcb_text), opt);
    CHECK(repeated.ok);
    CHECK(repeated.placed_pcb_text == only.placed_pcb_text);
    const auto serial = run_place_route_verify_loop(pcb, opt);
    INFO(format_place_route_loop_json(serial));
    REQUIRE_FALSE(serial.rounds.empty());
    REQUIRE(serial.rounds.front().placement_legal);
    REQUIRE(serial.rounds.front().connectors.size() == 1);
    CHECK(serial.rounds.front().connectors.front().gap_um == 1050);
    opt.threads = 4;
    const auto parallel = run_place_route_verify_loop(pcb, opt);
    CHECK(format_place_route_loop_json(serial) == format_place_route_loop_json(parallel));
    CHECK(serial.final_pcb_text == parallel.final_pcb_text);
}

TEST_CASE("KiCad fabrication outlines select the socket face on either side", "[connector]") {
    TestPartDecl socket;
    socket.ref = "J4";
    socket.value = "USB_C";
    socket.footprint = "Connector_USB:USB_C_Receptacle";
    socket.angle_deg = 90;
    socket.x_mm = 52;
    socket.pad_w_mm = 1.0;
    socket.pad_h_mm = 1.4;
    for (const bool back : {false, true}) {
        socket.layer = back ? "B.Cu" : "F.Cu";
        auto text = make_kicad_board(40, 24, {{1, "+5V_PWR"}, {2, "GND"}}, {socket});
        const auto pos = text.find("(fp_rect");
        REQUIRE(pos != std::string::npos);
        text.insert(pos, std::string("(fp_rect (start -2 -1) (end 5 1) (layer \"") +
                             (back ? "B.Fab" : "F.Fab") + "\"))\n");
        const auto pcb = read_kicad_pcb(text);
        const auto input = extract_placement_board(pcb);
        const auto board = build_placer_board_from_placement(input, pcb);
        REQUIRE(board.parts.size() == 1);
        auto dimensions_only = input;
        for (auto& pad : dimensions_only.parts.front().pads) pad.copper_shapes_world.clear();
        const auto fallback = build_placer_board_from_placement(dimensions_only, pcb);
        CHECK(fallback.parts.front().local_copper_um.x0 == Approx(board.parts.front().local_copper_um.x0));
        CHECK(fallback.parts.front().local_copper_um.y1 == Approx(board.parts.front().local_copper_um.y1));
        FloorplanSpec fp;
        fp.connectors.push_back({"J4", "left", std::nullopt, {}});
        PlacerOptions options;
        options.mode = PlacerMode::Missing;
        const auto placed = place_board(board, fp, options);
        INFO(placed.report.to_json());
        REQUIRE(placed.ok);
        CHECK(placed.board.parts.front().angle_deg == 180);
        CHECK(placed.board.parts.front().pos_um.x == Approx(2850));
        const auto moves = extract_placement_moves(input, placed.board);
        REQUIRE(moves.size() == 1);
        const auto written = apply_placement_moves_to_pcb_text(text, moves);
        REQUIRE(written.ok);
        const auto output = extract_placement_board_from_text(written.pcb_text);
        REQUIRE(check_placement_legality(output).legal);
        REQUIRE(output.parts.front().pads.size() == 2);
        CHECK(output.parts.front().pads.back().position_um.x == Approx(1250));

        // Force a side change. The file must keep the same world-space pad positions.
        auto flip_board = board;
        flip_board.parts.front().allowed_rotations_deg = {0};
        options.allow_side_flip = true;
        const auto flipped = place_board(flip_board, fp, options);
        REQUIRE(flipped.ok);
        CHECK(flipped.board.parts.front().side != board.parts.front().side);
        const auto flip_moves = extract_placement_moves(input, flipped.board);
        const auto flip_text = apply_placement_moves_to_pcb_text(text, flip_moves);
        REQUIRE(flip_text.ok);
        const auto flip_output = extract_placement_board_from_text(flip_text.pcb_text);
        const auto& after = flip_output.parts.at(0);
        CHECK(after.side != input.parts.front().side);
        CHECK(after.pads.at(1).position_um.x == Approx(1250));
        CHECK(after.body_world.bbox_um.x0 < 0);

        PlaceRouteLoopResult report;
        report.rounds.emplace_back().connectors = placed.report.connectors;
        const auto json = format_place_route_loop_json(report);
        CHECK(json.find(R"("connectors":[{"ref":"J4","edge":"left","reason":"explicit")") !=
              std::string::npos);
    }
}

TEST_CASE("KiCad connector poses respect pad geometry and fixed parts", "[connector]") {
    TestPartDecl socket;
    socket.ref = "J1";
    socket.footprint = "Connector_USB:USB_C_Receptacle";
    socket.x_mm = 50;
    socket.angle_deg = 90;
    socket.pad_w_mm = 1;
    const std::vector<TestNetDecl> nets{{1, "+5V_PWR"}, {2, "GND"}};
    FloorplanSpec fp;
    fp.connectors.push_back({"J1", "left", 0, {}});

    SECTION("The gap starts at the end of a custom pad, including the line width") {
        for (const auto* side : {"F.Cu", "B.Cu"}) {
            socket.layer = side;
            auto text = make_kicad_board(40, 24, nets, {socket});
            const auto pos = text.find("smd rect");
            REQUIRE(pos != std::string::npos);
            text.replace(pos, 8, "smd custom (primitives (gr_line (start 0 0) (end -1 0) (width 0.2)))");
            const auto pcb = read_kicad_pcb(text);
            const auto input = extract_placement_board(pcb);
            const auto result = place_board(build_placer_board_from_placement(input, pcb), fp);
            REQUIRE(result.ok);
            const auto moves = extract_placement_moves(input, result.board);
            const auto written = apply_placement_moves_to_pcb_text(text, moves);
            REQUIRE(written.ok);
            const auto output = extract_placement_board_from_text(written.pcb_text);
            const auto& shapes = output.parts.at(0).pads.at(0).copper_shapes_world;
            REQUIRE(shapes.size() == 2);
            CHECK(shapes.front().bbox().x0 == Approx(750));
        }
    }
    SECTION("The anchor cannot stand in for unsupported copper") {
        for (const auto* pad : {
                 "smd custom (primitives (gr_arc (start 0 0) (mid -1 1) (end -2 0) (width 0.2)))",
                 "smd custom (primitives (gr_rect (start -1 -1) (end 0 0) (width 0.2)))",
                 "smd trapezoid (rect_delta 0 0.4)"}) {
            CAPTURE(pad);
            auto text = make_kicad_board(40, 24, nets, {socket});
            const auto pos = text.find("smd rect");
            REQUIRE(pos != std::string::npos);
            text.replace(pos, 8, pad);
            const auto pcb = read_kicad_pcb(text);
            const auto board = build_placer_board_from_placement(extract_placement_board(pcb), pcb);
            const auto result = place_board(board, fp);
            CHECK_FALSE(result.ok);
            CHECK_FALSE(result.report.legality.ok);
            CHECK(result.report.to_json().find("unsupported pad geometry") != std::string::npos);
            CHECK(result.report.unplaced_parts == std::vector<std::string>{"J1"});
        }
    }
    SECTION("A long pad fits parallel to the edge even if its bounding disk does not") {
        socket.pad_w_mm = 0.5;
        socket.pad_h_mm = 3;
        socket.crtyd_hy_mm = 1.75;
        const auto pcb = read_kicad_pcb(make_kicad_board(40, 24, nets, {socket}));
        const auto board = build_placer_board_from_placement(extract_placement_board(pcb), pcb);
        const auto result = place_board(board, fp);
        REQUIRE(result.ok);
        CHECK(result.board.parts.at(0).pos_um.x == Approx(2600));
        CHECK(classify_movable_parts(result.board, PlacerMode::Missing).empty());
        PlacerOptions options;
        options.mode = PlacerMode::Missing;
        const auto repeated = place_board(result.board, fp, options);
        CHECK(repeated.ok);
        CHECK(repeated.report.connectors.empty());
    }
    SECTION("The copper offset changes the gap of a through-hole pad") {
        socket.thru_hole = true;
        auto text = make_kicad_board(40, 24, nets, {socket});
        const auto pos = text.find("(drill 0.6)");
        REQUIRE(pos != std::string::npos);
        text.insert(pos + 10, " (offset -0.1 0)");
        const auto pcb = read_kicad_pcb(text);
        const auto input = extract_placement_board(pcb);
        const auto result = place_board(build_placer_board_from_placement(input, pcb), fp);
        REQUIRE(result.ok);
        CHECK(result.board.parts.at(0).pos_um.x == Approx(2950));
    }
    SECTION("A nested group lock takes priority over the explicit rule") {
        socket.x_mm = 16;
        const auto pcb = read_kicad_pcb(make_kicad_board(40, 24, nets, {socket}, 0.035, true,
            "(group \"outer\" (locked yes) (uuid \"outer\") (members \"inner\"))"
            "(group \"inner\" (uuid \"inner\") (members \"" + make_uuid(socket.uuid_num) + "\"))"));
        const auto input = extract_placement_board(pcb);
        CHECK(classify_placement_parts(input, PlacementMode::All).movable_count == 0);
        const auto board = build_placer_board_from_placement(input, pcb);
        const auto result = place_board(board, fp);
        REQUIRE(result.ok);
        CHECK(result.report.connectors.empty());
        CHECK(extract_placement_moves(input, result.board).empty());
    }
    SECTION("An already placed connector can overhang the edge with all pads on board") {
        socket.angle_deg = 0;
        socket.x_mm = 2.4;
        const auto pcb = read_kicad_pcb(make_kicad_board(40, 24, nets, {socket}));
        const auto input = extract_placement_board(pcb);
        const auto board = build_placer_board_from_placement(input, pcb);
        PlacerOptions options;
        options.mode = PlacerMode::Missing;
        const auto result = place_board(board, fp, options);
        REQUIRE(result.ok);
        CHECK(result.report.connectors.empty());
        CHECK(extract_placement_moves(input, result.board).empty());
    }
    SECTION("A connector on a circular outline keeps the copper gap from the curve") {
        const auto pcb = read_kicad_pcb(make_kicad_board(40, 24, nets, {socket}, 0.035, false,
            R"((gr_circle (center 12 12) (end 24 12) (layer "Edge.Cuts")))"));
        const auto board = build_placer_board_from_placement(extract_placement_board(pcb), pcb);
        REQUIRE(board.has_valid_outline());
        const auto result = place_board(board, fp);
        INFO(result.report.to_json());
        REQUIRE(result.ok);
        CHECK(result.report.legalizer_pass == "exact");
        // Item 299: measure from the circle itself. The outline is a polygon in the circle,
        // so the gap can be a little more than 750 um.
        const auto& part = result.board.parts.at(0);
        const Box& copper = part.local_copper_um;
        REQUIRE_FALSE(copper.empty());
        REQUIRE(part.angle_deg == 0);
        const Box bounds = board.outline_bbox();
        const Vec2 center{(bounds.x0 + bounds.x1) / 2, (bounds.y0 + bounds.y1) / 2};
        double farthest = 0;
        for (double x : {copper.x0, copper.x1}) {
            for (double y : {copper.y0, copper.y1}) {
                farthest = std::max(farthest, norm(part.pos_um + Vec2{x, y} - center));
            }
        }
        CHECK(part.pos_um.x < center.x);
        CHECK(12000 - farthest >= 749);
        CHECK(12000 - farthest <= 800);
    }
}

// ---------------------------------------------------------------------------
// 11. Item 175: multi-round PlaceRouteLoop preview OFF vs ON comparison
// ---------------------------------------------------------------------------

TEST_CASE("PlaceRouteLoop: floorplan SVG preview ON matches OFF across multi-round placement",
          "[place_route_loop][floorplan_svg]") {
    const std::vector<TestNetDecl> nets = {{1, "SW"}, {2, "GND"}, {3, "SIG"}};
    std::vector<TestPartDecl> parts;
    // Locked hot inductor L1 on the left side of a 50 mm x 28 mm board.
    {
        TestPartDecl p;
        p.ref = "L1"; p.value = "4.7uH"; p.uuid_num = 10;
        p.x_mm = 10.0; p.y_mm = 14.0; p.locked = true;
        p.pad_dx_mm = 1.6; p.pad_w_mm = 1.4; p.pad_h_mm = 1.6;
        p.crtyd_hx_mm = 2.8; p.crtyd_hy_mm = 1.8;
        p.net1_id = 1; p.net1_name = "SW";
        p.net2_id = 2; p.net2_name = "GND";
        parts.push_back(p);
    }
    // Movable temperature-sensitive capacitor C1 initially off-board so Round 1 hugs L1
    // and triggers multi-round thermal re-placement.
    {
        TestPartDecl p;
        p.ref = "C1"; p.value = "10uF"; p.uuid_num = 20;
        p.x_mm = 60.0; p.y_mm = 14.0; p.locked = false;
        p.pad_dx_mm = 1.2; p.pad_w_mm = 1.0; p.pad_h_mm = 1.2;
        p.crtyd_hx_mm = 2.2; p.crtyd_hy_mm = 1.4;
        p.net1_id = 1; p.net1_name = "SW";
        p.net2_id = 2; p.net2_name = "GND";
        parts.push_back(p);
    }
    // Movable back-side resistor R1 with a hard floorplan fence so fences, back-side
    // geometry, and region discovery are active during preview and placement.
    {
        TestPartDecl p;
        p.ref = "R1"; p.value = "10k"; p.uuid_num = 30;
        p.x_mm = 60.0; p.y_mm = 22.0; p.layer = "B.Cu"; p.locked = false;
        p.pad_dx_mm = 1.2; p.pad_w_mm = 1.0; p.pad_h_mm = 1.2;
        p.crtyd_hx_mm = 2.2; p.crtyd_hy_mm = 1.4;
        p.net1_id = 2; p.net1_name = "GND";
        p.net2_id = 3; p.net2_name = "SIG";
        parts.push_back(p);
    }
    // Locked back-side partner R2 inside the sense fence so SIG routes on B.Cu while SW stays on F.Cu.
    {
        TestPartDecl p;
        p.ref = "R2"; p.value = "10k"; p.uuid_num = 40;
        p.x_mm = 38.0; p.y_mm = 20.0; p.layer = "B.Cu"; p.locked = true;
        p.pad_dx_mm = 1.2; p.pad_w_mm = 1.0; p.pad_h_mm = 1.2;
        p.crtyd_hx_mm = 2.2; p.crtyd_hy_mm = 1.4;
        p.net1_id = 2; p.net1_name = "GND";
        p.net2_id = 3; p.net2_name = "SIG";
        parts.push_back(p);
    }

    const std::string pcb_text = make_kicad_board(50.0, 28.0, nets, parts, 0.035);
    const KiCadPcb parsed_pcb = read_kicad_pcb(pcb_text);

    FloorplanSpec floorplan;
    {
        FloorplanBlock blk;
        blk.name = "sense";
        blk.domain = "analog";
        blk.refs = {"R1", "R2"};
        blk.hard_fence_um = FloorplanBox{24000.0, -25000.0, 46000.0, -3000.0};
        floorplan.blocks.push_back(blk);
    }

    // Probe Round 1 temperature of C1 to choose a derating limit that requires multi-round correction.
    PlaceRouteLoopOptions probe_opt;
    probe_opt.placement_mode = PlacementMode::Missing;
    probe_opt.max_rounds = 1;
    probe_opt.threads = 1;
    probe_opt.floorplan = floorplan;
    probe_opt.thermal_placement_options.thermal_weight = 0.0;
    probe_opt.thermal_dc_options.cell_size_um = 1000.0;
    probe_opt.part_thermal_specs = {
        {"L1", 2.0, 25.0, std::nullopt, 5.0, std::nullopt, std::nullopt},
        {"C1", 0.0, 25.0, 200.0, 5.0, std::nullopt, std::nullopt},
    };
    const PlaceRouteLoopResult probe = run_place_route_verify_loop_from_text(pcb_text, probe_opt);
    REQUIRE(probe.rounds.size() == 1);
    double r1_c1_temp = 25.0;
    for (const auto& pt : probe.rounds[0].part_thermals) {
        if (pt.ref == "C1") r1_c1_temp = pt.solved_temp_c;
    }
    REQUIRE(r1_c1_temp > 40.0);
    const double c1_limit_c = 25.0 + (r1_c1_temp - 25.0) * 0.72;

    auto check_off_vs_on = [&](const PlaceRouteLoopOptions& base_opt,
                               int min_rounds,
                               std::optional<CorrectionAction> expected_r1_action) {
        PlaceRouteLoopOptions opt_off = base_opt;
        opt_off.capture_floorplan_svg = false;
        PlaceRouteLoopOptions opt_on = base_opt;
        opt_on.capture_floorplan_svg = true;

        const PlaceRouteLoopResult off = run_place_route_verify_loop_from_text(pcb_text, opt_off);
        const PlaceRouteLoopResult on = run_place_route_verify_loop_from_text(pcb_text, opt_on);
        const PlaceRouteLoopResult on_repeat = run_place_route_verify_loop_from_text(pcb_text, opt_on);

        const std::string json_off = format_place_route_loop_json(off);
        const std::string json_on = format_place_route_loop_json(on);
        const std::string json_repeat = format_place_route_loop_json(on_repeat);

        INFO("json_off=" << json_off);
        REQUIRE(off.verdict == LoopVerdict::Converged);
        REQUIRE(on.verdict == LoopVerdict::Converged);
        REQUIRE(on_repeat.verdict == LoopVerdict::Converged);
        REQUIRE(off.rounds_run >= min_rounds);
        CHECK(on.rounds_run == off.rounds_run);
        CHECK(on_repeat.rounds_run == off.rounds_run);
        if (expected_r1_action) {
            REQUIRE_FALSE(off.rounds.empty());
            CHECK(off.rounds[0].correction_action == *expected_r1_action);
        }

        // Preview OFF produces no SVG; preview ON matches standalone preview and repeats identically.
        CHECK(off.floorplan_svg.empty());
        REQUIRE_FALSE(on.floorplan_svg.empty());
        const FloorplanPreview standalone = preview_floorplan(parsed_pcb, opt_on);
        CHECK(on.floorplan_svg == standalone.svg);
        CHECK(on.floorplan_svg == on_repeat.floorplan_svg);
        CHECK(fnv1a_64(on.floorplan_svg) == fnv1a_64(on_repeat.floorplan_svg));
        CHECK(fnv1a_64(on.floorplan_svg) == fnv1a_64(standalone.svg));
        CHECK(on.floorplan_svg.find("class=\"fence\"") != std::string::npos);
        CHECK(on.floorplan_svg.find("class=\"back\"") != std::string::npos);

        // Byte-identical loop JSON report, repeatable JSON hash, and written KiCad PCB text.
        CHECK(json_off == json_on);
        CHECK(json_on == json_repeat);
        CHECK(fnv1a_64(json_off) == fnv1a_64(json_on));
        CHECK(fnv1a_64(json_on) == fnv1a_64(json_repeat));
        REQUIRE_FALSE(off.final_pcb_text.empty());
        CHECK(off.final_pcb_text == on.final_pcb_text);
        CHECK(on.final_pcb_text == on_repeat.final_pcb_text);
        CHECK(fnv1a_64(off.final_pcb_text) == fnv1a_64(on.final_pcb_text));

        REQUIRE(on.placement_spacing);
        CHECK(on.placement_spacing->region_settings.size() == 4);
        CHECK(json_on.find("\"region_pairs\"") != std::string::npos);

        // Exact region counts, per-round actions/metrics, and final placement poses.
        CHECK(off.region_count == on.region_count);
        CHECK(off.region_other_parts == on.region_other_parts);
        REQUIRE(off.rounds.size() == on.rounds.size());
        for (std::size_t r = 0; r < off.rounds.size(); ++r) {
            CHECK(off.rounds[r].correction_action == on.rounds[r].correction_action);
            CHECK(off.rounds[r].expansions == on.rounds[r].expansions);
            CHECK(off.rounds[r].vias == on.rounds[r].vias);
            CHECK(off.rounds[r].total_length_mm == on.rounds[r].total_length_mm);
            CHECK(off.rounds[r].widened_nets == on.rounds[r].widened_nets);
            CHECK(off.rounds[r].thermally_penalized_parts == on.rounds[r].thermally_penalized_parts);
        }
        REQUIRE(off.final_placement.parts.size() == on.final_placement.parts.size());
        for (std::size_t i = 0; i < off.final_placement.parts.size(); ++i) {
            const auto& a = off.final_placement.parts[i];
            const auto& b = on.final_placement.parts[i];
            CHECK(a.reference == b.reference);
            CHECK(a.uuid == b.uuid);
            CHECK(a.x_um == b.x_um);
            CHECK(a.y_um == b.y_um);
            CHECK(a.angle_deg == b.angle_deg);
            CHECK(a.side == b.side);
            CHECK(a.locked == b.locked);
        }
        verify_all_nets_clean_and_connected(on, opt_on);
    };

    // 1. Multi-round thermal re-placement (Missing).
    PlaceRouteLoopOptions thermal_opt = probe_opt;
    thermal_opt.max_rounds = 4;
    thermal_opt.part_thermal_specs = {
        {"L1", 2.0, 25.0, std::nullopt, 5.0, std::nullopt, std::nullopt},
        {"C1", 0.0, 25.0, c1_limit_c, 5.0, std::nullopt, std::nullopt},
    };
    check_off_vs_on(thermal_opt, 2, CorrectionAction::RePlaceThermal);

    // 2. Multi-round combined widen-and-re-place (Missing).
    PlaceRouteLoopOptions both_opt = thermal_opt;
    both_opt.initial_current_sizing = false;
    both_opt.net_currents.push_back({"SW", 2.0, 10.0, 25.0, "", ""});
    check_off_vs_on(both_opt, 2, CorrectionAction::WidenAndRePlace);

    // 3. Full placement mode (All).
    PlaceRouteLoopOptions all_opt = thermal_opt;
    all_opt.placement_mode = PlacementMode::All;
    check_off_vs_on(all_opt, 1, std::nullopt);
}

TEST_CASE("Operating power drives placement and the copper solve per instance", "[operating_power]") {
    TestPartDecl r1;
    r1.ref = "R1";
    r1.value = "100";
    r1.mpn = "TEST-R-100";
    auto r2 = r1;
    r2.ref = "R2";
    r2.uuid_num = 2;
    r2.x_mm = 20.0;
    // Existing tracks. This test does not run the router.
    const auto original = make_kicad_board(30, 20, {{1, "+5V_PWR"}, {2, "GND"}}, {r1, r2},
        0.035, true, R"(
        (segment (start 8.4 10) (end 8.4 7) (width 0.6) (layer "F.Cu") (net 1))
        (segment (start 8.4 7) (end 18.4 7) (width 0.6) (layer "F.Cu") (net 1))
        (segment (start 18.4 7) (end 18.4 10) (width 0.6) (layer "F.Cu") (net 1)))");
    auto text = original;
    text.insert(text.find("(property \"Reference\" \"R1\""), R"((property "PowerDissipation" "500 mW"))");
    text.insert(text.find("(property \"Reference\" \"R2\""), R"((property "PowerDissipation" "0 W"))");
    const auto pcb = read_kicad_pcb(text);
    const auto placement = extract_placement_board(pcb);
    const auto regions = build_infer_board_from_kicad_pcb(pcb);
    REQUIRE(regions.parts.size() == 2);
    CHECK(regions.parts[0].power_diss_w == 0.5);
    CHECK(regions.parts[1].power_diss_w == 0.0);

    PartDataCache cache;
    const auto queries = extract_board_part_queries(pcb);
    REQUIRE(queries.size() == 1);
    PartThermalElectricalRecord rec;
    rec.key = queries.front();
    rec.provenance.provider = "offline_test_fixture";
    rec.provenance.read_method = "structured_field";
    rec.provenance.fetched_utc = "2026-12-19T00:00:00Z";
    rec.max_power_w = {1.0, PartValueQualification::ExactMax, "datasheet", "W"};
    REQUIRE(cache.put(rec));
    PlaceRouteLoopResult loop;
    auto& assumptions = loop.assumptions;
    const auto bare = read_kicad_pcb(original);
    const auto fallback = merge_part_thermal_specs(bare, extract_placement_board(bare), &cache, nullptr,
                                                  {}, 25, assumptions);
    REQUIRE(fallback.size() == 2);
    CHECK(fallback[0].power_w == 1);
    CHECK(fallback[1].power_w == 1);
    CHECK(assumptions.operating_power.at(0).source == "legacy_rating");

    const auto circuit = build_infer_circuit_from_kicad_pcb(pcb);
    CurrentInferOptions opt;
    opt.power_overrides.push_back({"R1", 0.0, std::nullopt, "disabled"});
    const auto off = infer_circuit_currents(circuit, opt);
    const auto overrides = merge_part_thermal_specs(pcb, placement, &cache, &off, {}, 25, assumptions);
    REQUIRE(overrides.size() == 2);
    CHECK(overrides[0].power_w == 0.0);
    CHECK(assumptions.operating_power.at(0).source == "caller");

    const auto report = infer_circuit_currents(circuit);
    const auto specs = merge_part_thermal_specs(pcb, placement, &cache, &report, {}, 25, assumptions);
    REQUIRE(specs.size() == 2);
    CHECK(specs[0].power_w == 0.5);
    CHECK(specs[1].power_w == 0.0);
    CHECK(specs[1].power_specified);
    CHECK(assumptions.operating_power.at(0).inputs.rating_w == 1.0);
    CHECK(format_place_route_loop_json(loop).find("\"source\":\"footprint\"") != std::string::npos);
    const auto placed = build_placer_board_from_placement(placement, pcb);
    const auto kernel = build_thermal_placement_kernel(placed);
    const auto eval = evaluate_thermal_superposition(placed, specs, kernel);
    INFO(eval.error);
    REQUIRE(eval.ok);
    REQUIRE(eval.parts.size() == 2);
    CHECK(eval.parts[0].power_w == 0.5);
    CHECK(eval.parts[0].self_rise_c > 0);
    CHECK(eval.parts[1].power_w == 0);
    CHECK(eval.parts[1].self_rise_c == 0);
    CHECK(eval.thermal_penalty > 0);
    ThermalPlacementOptions parallel;
    parallel.threads = 4;
    const auto other = evaluate_thermal_superposition(placed, specs, kernel, parallel);
    REQUIRE(other.ok);
    CHECK(other.deterministic_hash == eval.deterministic_hash);
    const auto full = solve_placement_thermal_full(placed, specs);
    REQUIRE(full.ok);
    CHECK(full.q_in_w == Approx(0.5));

    // Check the final bridge independently of route search and the native copper reader.
    const auto model = build_router_board_from_kicad_pcb(pcb, placement);
    const auto bridge = build_thermal_dc_board_from_routed(model, {}, pcb.stackup, placement, specs, {});
    REQUIRE(bridge.heat_sources.size() == 2);
    CHECK(bridge.heat_sources.at(0).power_w == 0.5);
    CHECK(bridge.heat_sources.at(1).power_w == 0.0);
    const auto check = solve_coupled_thermal_dc(bridge);
    REQUIRE(check.ok);
    CHECK(check.q_parts_w == Approx(0.5));
    CHECK(check.q_joule_w == 0);
    CHECK(check.q_in_w == Approx(0.5));

    for (const std::string dnp : {"", "R1", "R2"}) {
        CAPTURE(dnp);
        auto population = text;
        if (!dnp.empty()) {
            population.insert(population.find("(property \"Reference\" \"" + dnp + "\""),
                              dnp == "R1" ? "(attr smd dnp)" : "(property \"DNP\" \"yes\")");
        }
        const auto assembly = read_kicad_pcb(population);
        auto board = ThermalDcBoard::from_kicad_pcb(assembly);
        REQUIRE(board.pads.size() == 4);
        REQUIRE(board.heat_sources.size() == (dnp.empty() ? 2 : 1));
        const auto loads = merge_part_thermal_specs(assembly, extract_placement_board(assembly),
                                                    nullptr, nullptr, {}, 25, assumptions);
        REQUIRE(loads.size() == board.heat_sources.size());
        CHECK(loads.front().ref == board.heat_sources.front().ref);
        board.pad_currents = {{"+5V_PWR", "R1", "1", 1.0, std::nullopt},
                              {"+5V_PWR", "R2", "1", -1.0, std::nullopt}};
        ThermalDcOptions dc;
        dc.cell_size_um = 250;
        const auto solved = solve_coupled_thermal_dc(board, dc);
        INFO(solved.error);
        REQUIRE(solved.ok);
        CHECK(solved.q_parts_w == Approx(dnp == "R1" ? 0.0 : 0.5));
        CHECK(solved.q_joule_w > 0);
        CHECK(solved.q_in_w == Approx(solved.q_parts_w + solved.q_joule_w));
        auto& round = loop.rounds.emplace_back();
        round.total_part_power_w = solved.q_parts_w;
        round.total_joule_w = solved.q_joule_w;
        const auto json = format_place_route_loop_json(loop);
        CHECK(json.find("\"total_heat_w\":") != std::string::npos);
        CHECK(json.find(kThermalDcDisclaimer) != std::string::npos);
    }
}


// ---------------------------------------------------------------------------
// 11. Plan Item 93: Automatic parallel via-stitching escalation for single-via
//     ampacity bottlenecks (with exact DRC verification & 1t == 4t)
// ---------------------------------------------------------------------------

TEST_CASE("PlaceRouteLoop: parallel via-stitching escalation fixes single-via ampacity bottleneck with DRC clean and 1t==4t",
          "[place_route_loop][item93]") {
    // 2-layer 2-oz board: J1 on F.Cu -> R1 on B.Cu carrying 2.5 A.
    // A wide 2-oz trace easily passes 2.5 A, but a single 0.3 mm drill via (~1.1 A)
    // fails via_count (1) < required_via_count (3) until the loop escalates parallel transition vias.
    const std::vector<TestNetDecl> nets = {{1, "+5V_PWR"}, {2, "GND"}};
    std::vector<TestPartDecl> parts;
    {
        TestPartDecl p;
        p.ref = "J1"; p.value = "PWR_IN"; p.uuid_num = 10;
        p.x_mm = 10.0; p.y_mm = 14.0; p.layer = "F.Cu"; p.locked = true;
        p.pad_dx_mm = 2.5; p.pad_w_mm = 2.5; p.pad_h_mm = 2.5;
        p.crtyd_hx_mm = 4.0; p.crtyd_hy_mm = 2.5;
        p.net1_id = 1; p.net1_name = "+5V_PWR";
        p.net2_id = 2; p.net2_name = "GND";
        parts.push_back(p);
    }
    {
        TestPartDecl p;
        p.ref = "R1"; p.value = "LOAD"; p.uuid_num = 20;
        p.x_mm = 34.0; p.y_mm = 14.0; p.layer = "B.Cu"; p.locked = true;
        p.pad_dx_mm = 2.5; p.pad_w_mm = 2.5; p.pad_h_mm = 2.5;
        p.crtyd_hx_mm = 4.0; p.crtyd_hy_mm = 2.5;
        p.net1_id = 1; p.net1_name = "+5V_PWR";
        p.net2_id = 2; p.net2_name = "GND";
        parts.push_back(p);
    }

    const std::string pcb_text = make_kicad_board(46.0, 28.0, nets, parts, 0.070);

    PlaceRouteLoopOptions opt1;
    opt1.placement_mode = PlacementMode::Off;
    opt1.max_rounds = 4;
    opt1.threads = 1;
    opt1.initial_current_sizing = true;
    opt1.enable_parallel_via_escalation = true;
    opt1.net_currents.push_back({"+5V_PWR", 2.5, 10.0, 25.0, "", ""});
    opt1.thermal_dc_options.cell_size_um = 500.0;

    const PlaceRouteLoopResult res1 = run_place_route_verify_loop_from_text(pcb_text, opt1);
    const std::string json1 = format_place_route_loop_json(res1);
    INFO("item93_via_loop=" << json1);

    REQUIRE(res1.verdict == LoopVerdict::Converged);
    CHECK(res1.recommended_exit_code == 0);
    REQUIRE(res1.rounds.size() >= 2);

    // Round 1 detected single-via bottleneck and chose StitchViasAndReroute.
    CHECK_FALSE(res1.rounds[0].copper_checks.all_passed);
    REQUIRE(res1.rounds[0].copper_checks.entries.size() == 1);
    CHECK(res1.rounds[0].copper_checks.entries[0].via_count <
          res1.rounds[0].copper_checks.entries[0].required_via_count);
    CHECK((res1.rounds[0].correction_action == CorrectionAction::StitchViasAndReroute ||
           res1.rounds[0].correction_action == CorrectionAction::WidenAndReroute));
    CHECK(std::string(correction_action_name(CorrectionAction::StitchViasAndReroute)) == "stitch_vias_and_reroute");
    CHECK_FALSE(res1.rounds[0].via_stitched_nets.empty());

    // Final round added parallel transition vias, passed real-copper checks, and has 0 clearance violations.
    const auto& last = res1.rounds.back();
    CHECK(last.parallel_vias_added >= 1);
    CHECK(last.verifier_violations == 0);
    CHECK(last.copper_checks.all_passed);
    REQUIRE(last.copper_checks.entries.size() == 1);
    CHECK(last.copper_checks.entries[0].via_count >= last.copper_checks.entries[0].required_via_count);
    CHECK(last.copper_checks.entries[0].bottleneck_ampacity_a >
          res1.rounds[0].copper_checks.entries[0].bottleneck_ampacity_a);
    verify_all_nets_clean_and_connected(res1, opt1);

    // Determinism: 1t == 4t bit-identical JSON and .kicad_pcb text.
    PlaceRouteLoopOptions opt4 = opt1;
    opt4.threads = 4;
    const PlaceRouteLoopResult res4 = run_place_route_verify_loop_from_text(pcb_text, opt4);
    CHECK(format_place_route_loop_json(res4) == json1);
    CHECK(res4.final_pcb_text == res1.final_pcb_text);

    // Verify exact clearance rollback when a foreign obstacle blocks one side of the anchor via.
    Board b_obs = res1.final_router_board;
    RouteResult rr_obs = res1.rounds[0].copper_checks.entries[0].via_count > 0 ? res1.final_route_result : RouteResult{};
    // Build fresh single-via route from Round 1 geometry by rerouting once without escalation.
    PlaceRouteLoopOptions no_esc = opt1;
    no_esc.max_rounds = 1;
    no_esc.enable_parallel_via_escalation = false;
    const PlaceRouteLoopResult r_single = run_place_route_verify_loop_from_text(pcb_text, no_esc);
    REQUIRE(r_single.verdict == LoopVerdict::Uncorrectable);
    Board b_test = r_single.final_router_board;
    RouteResult rr_test = r_single.final_route_result;
    const int pwr_ni = b_test.net_index("+5V_PWR");
    REQUIRE(pwr_ni >= 0);
    REQUIRE_FALSE(rr_test.nets[static_cast<std::size_t>(pwr_ni)].vias.empty());
    const Vec2 anchor_pos = rr_test.nets[static_cast<std::size_t>(pwr_ni)].vias.front().pos;
    // Place a hard keepout right to the right of anchor_pos so escalation must reject that site and pick open sites.
    Keepout ko;
    ko.kind = Keepout::Kind::All;
    ko.layer = -1;
    ko.shape = Shape::circle({anchor_pos.x, anchor_pos.y + 1300.0}, 200.0);
    b_test.keepouts.push_back(ko);
    RouterOptions ropt = opt1.router_options;
    ropt.verify = true;
    const ParallelViaEscalationResult pvr = escalate_parallel_transition_vias(
        b_test, ropt, {{"+5V_PWR", 3}}, rr_test, 8);
    CHECK(pvr.vias_added >= 2);
    CHECK(pvr.nets_stitched == 1);
    CHECK(verify_routes(b_test, rr_test, ropt).empty());
}

TEST_CASE("PlaceRouteLoop item93: thermal_pad_overrides write-back and via escalation edge/fallback paths",
          "[place_route_loop][item93]") {
    const std::string pcb_txt =
        "(kicad_pcb (version 20240108) (generator pcbnew)\n"
        "  (general (thickness 1.6))\n"
        "  (layers (0 \"F.Cu\" signal) (31 \"B.Cu\" signal) (44 \"Edge.Cuts\" user))\n"
        "  (net 0 \"\") (net 1 \"GND\")\n"
        "  (gr_rect (start 0 0) (end 20 12) (layer \"Edge.Cuts\"))\n"
        "  (footprint \"Test:Pad\" (layer \"F.Cu\") (at 5 6)\n"
        "    (property \"Reference\" \"G1\" (at 0 0) (layer \"F.SilkS\"))\n"
        "    (pad \"1\" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net 1 \"GND\"))\n"
        "  )\n"
        ")\n";
    KiCadPcb doc = read_kicad_pcb(pcb_txt);
    RouteResult rr;
    rr.power_planes.thermal_pad_overrides.push_back(
        {"G1", "1", "GND", "B.Cu", 180.0, 210.0, 0, 2, Vec2{5000.0, -6000.0}});
    Board empty_b;
    empty_b.layers = {{"F.Cu", false}, {"B.Cu", false}};
    const std::string out_pcb = write_placed_routed_kicad_pcb(doc, {}, empty_b, rr);
    CHECK(out_pcb.find("(thermal_gap 0.18)") != std::string::npos);
    CHECK(out_pcb.find("(thermal_bridge_width 0.21)") != std::string::npos);

    // Edge-margin skip + fallback jumper width + unconnected/orphan via group in escalate_parallel_transition_vias.
    Board b;
    b.name = "via_edge_test";
    b.resolution_unit = "um";
    b.resolution_value = 10.0;
    b.default_width = 200.0;
    b.default_clearance = 200.0;
    b.layers = {{"F.Cu", false}, {"B.Cu", false}};
    b.vias = {{"Via[0-1]_600:300_um", 600.0, 300.0, 0, 1}};
    b.boundaries = {{{0, 0}, {10000, 0}, {10000, 10000}, {0, 10000}}};
    Net n;
    n.name = "PWR";
    n.width = 200.0;
    n.clearance = 200.0;
    n.via = 0;
    b.nets.push_back(n);
    RouteResult r;
    r.nets.resize(1);
    // Single via placed close to left board edge (x=800) with wide 1200 um wire on F.Cu & B.Cu,
    // plus a tight keepout near it so full 1200 um jumper fails while 600 um via-diameter fallback or open site succeeds.
    r.nets[0].vias.push_back({0, {1100.0, 5000.0}});
    r.nets[0].wires.push_back({0, 1200.0, {{1100.0, 5000.0}, {4000.0, 5000.0}}});
    r.nets[0].wires.push_back({1, 1200.0, {{1100.0, 5000.0}, {4000.0, 5000.0}}});
    // Also add an isolated via (no touching wires/pads -> exercises fallback touch_layers branch).
    r.nets[0].vias.push_back({0, {7000.0, 5000.0}});
    Keepout ko;
    ko.kind = Keepout::Kind::Wire;
    ko.layer = 0;
    ko.shape = Shape::circle({1100.0, 6200.0}, 150.0);
    b.keepouts.push_back(ko);
    RouterOptions ropt;
    ropt.edge_clearance_um = 400.0;
    ropt.verify = true;
    const ParallelViaEscalationResult pvr = escalate_parallel_transition_vias(
        b, ropt, {{"PWR", 2}}, r, 4);
    CHECK(pvr.vias_added >= 2);
    CHECK(verify_routes(b, r, ropt).empty());
}


// ---------------------------------------------------------------------------
// 11. Plan item 152: junction and case heat paths on Item 49 gate boards
// ---------------------------------------------------------------------------

TEST_CASE("PlaceRouteLoop: Item 152 package cache, exposed pad priority, multi-pad sharing, fallback, and 1t == 4t",
          "[place_route_loop][item152]") {
    std::string pcb_text;
    pcb_text +=
        "(kicad_pcb\n"
        "\t(version 20241229)\n"
        "\t(generator \"pcbnew\")\n"
        "\t(generator_version \"10.0\")\n"
        "\t(general (thickness 1.6) (legacy_teardrops no))\n"
        "\t(paper \"A4\")\n"
        "\t(layers\n"
        "\t\t(0 \"F.Cu\" signal)\n"
        "\t\t(31 \"B.Cu\" signal)\n"
        "\t\t(36 \"B.Paste\" user)\n"
        "\t\t(37 \"F.Paste\" user)\n"
        "\t\t(38 \"B.Mask\" user)\n"
        "\t\t(39 \"F.Mask\" user)\n"
        "\t\t(44 \"Edge.Cuts\" user)\n"
        "\t\t(46 \"B.CrtYd\" user)\n"
        "\t\t(47 \"F.CrtYd\" user)\n"
        "\t\t(48 \"B.Fab\" user)\n"
        "\t\t(49 \"F.Fab\" user)\n"
        "\t)\n"
        "\t(setup\n"
        "\t\t(stackup\n"
        "\t\t\t(layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n"
        "\t\t\t(layer \"dielectric 1\" (type \"core\") (thickness 1.53) (material \"FR4\") (epsilon_r 4.5))\n"
        "\t\t\t(layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n"
        "\t\t)\n"
        "\t\t(pad_to_mask_clearance 0)\n"
        "\t)\n"
        "\t(net 0 \"\")\n"
        "\t(net 1 \"+12V\")\n"
        "\t(net 2 \"+5V_PWR\")\n"
        "\t(net 3 \"DRV\")\n"
        "\t(net 4 \"GND\")\n"
        "\t(gr_rect (start 0 0) (end 56 32) (stroke (width 0.1) (type solid)) (fill none) (layer \"Edge.Cuts\") (uuid \"" +
        make_uuid(9100) + "\"))\n"
        "\t(footprint \"Connector:HDR_2P\"\n"
        "\t\t(locked yes)\n"
        "\t\t(layer \"F.Cu\")\n"
        "\t\t(uuid \"" + make_uuid(9110) + "\")\n"
        "\t\t(at 8 16 0)\n"
        "\t\t(property \"Reference\" \"J1\" (at 0 -2.2 0) (layer \"F.Fab\") (uuid \"" + make_uuid(9111) + "\") (effects (font (size 1 1) (thickness 0.15))))\n"
        "\t\t(property \"Value\" \"IN\" (at 0 2.2 0) (layer \"F.Fab\") (uuid \"" + make_uuid(9112) + "\") (effects (font (size 1 1) (thickness 0.15))))\n"
        "\t\t(fp_rect (start -3.2 -1.8) (end 3.2 1.8) (stroke (width 0.05) (type solid)) (fill none) (layer \"F.CrtYd\") (uuid \"" + make_uuid(9113) + "\"))\n"
        "\t\t(pad \"1\" smd rect (at -2 0 0) (size 1.8 2) (layers \"F.Cu\" \"F.Paste\" \"F.Mask\") (net 1 \"+12V\") (uuid \"" + make_uuid(9114) + "\"))\n"
        "\t\t(pad \"2\" smd rect (at 2 0 0) (size 1.8 2) (layers \"F.Cu\" \"F.Paste\" \"F.Mask\") (net 4 \"GND\") (uuid \"" + make_uuid(9115) + "\"))\n"
        "\t)\n"
        "\t(footprint \"Package_DFN_QFN:QFN-4-1EP_5x5mm\"\n"
        "\t\t(layer \"F.Cu\")\n"
        "\t\t(uuid \"" + make_uuid(9120) + "\")\n"
        "\t\t(at 22 16 0)\n"
        "\t\t(property \"Reference\" \"U1\" (at 0 -2.2 0) (layer \"F.Fab\") (uuid \"" + make_uuid(9121) + "\") (effects (font (size 1 1) (thickness 0.15))))\n"
        "\t\t(property \"Value\" \"BUCK_QFN\" (at 0 2.2 0) (layer \"F.Fab\") (uuid \"" + make_uuid(9122) + "\") (effects (font (size 1 1) (thickness 0.15))))\n"
        "\t\t(property \"MPN\" \"GATE-BUCK-QFN\" (at 0 0 0) (layer \"F.Fab\") (hide yes) (uuid \"" + make_uuid(9123) + "\") (effects (font (size 1 1) (thickness 0.15))))\n"
        "\t\t(fp_rect (start -3.2 -3.2) (end 3.2 3.2) (stroke (width 0.05) (type solid)) (fill none) (layer \"F.CrtYd\") (uuid \"" + make_uuid(9124) + "\"))\n"
        "\t\t(pad \"1\" smd rect (at -2.2 -1.2 0) (size 0.8 0.5) (layers \"F.Cu\" \"F.Paste\" \"F.Mask\") (net 1 \"+12V\") (pinfunction \"VIN\") (uuid \"" + make_uuid(9125) + "\"))\n"
        "\t\t(pad \"2\" smd rect (at 2.2 -1.2 0) (size 0.8 0.5) (layers \"F.Cu\" \"F.Paste\" \"F.Mask\") (net 2 \"+5V_PWR\") (pinfunction \"SW\") (uuid \"" + make_uuid(9126) + "\"))\n"
        "\t\t(pad \"3\" smd rect (at 2.2 1.2 0) (size 0.8 0.5) (layers \"F.Cu\" \"F.Paste\" \"F.Mask\") (net 3 \"DRV\") (pinfunction \"FB\") (uuid \"" + make_uuid(9127) + "\"))\n"
        "\t\t(pad \"4\" smd rect (at -2.2 1.2 0) (size 0.8 0.5) (layers \"F.Cu\" \"F.Paste\" \"F.Mask\") (net 4 \"GND\") (pinfunction \"GND\") (uuid \"" + make_uuid(9128) + "\"))\n"
        "\t\t(pad \"5\" smd rect (at 0 0 0) (size 2.6 2.6) (layers \"F.Cu\" \"F.Paste\" \"F.Mask\") (net 4 \"GND\") (pinfunction \"Exposed_Pad\") (uuid \"" + make_uuid(9129) + "\"))\n"
        "\t)\n"
        "\t(footprint \"Package_SO:SOIC-4_4x4mm\"\n"
        "\t\t(layer \"F.Cu\")\n"
        "\t\t(uuid \"" + make_uuid(9130) + "\")\n"
        "\t\t(at 38 16 0)\n"
        "\t\t(property \"Reference\" \"U2\" (at 0 -2.2 0) (layer \"F.Fab\") (uuid \"" + make_uuid(9131) + "\") (effects (font (size 1 1) (thickness 0.15))))\n"
        "\t\t(property \"Value\" \"DRV_SOIC\" (at 0 2.2 0) (layer \"F.Fab\") (uuid \"" + make_uuid(9132) + "\") (effects (font (size 1 1) (thickness 0.15))))\n"
        "\t\t(property \"MPN\" \"GATE-DRV-SOIC\" (at 0 0 0) (layer \"F.Fab\") (hide yes) (uuid \"" + make_uuid(9133) + "\") (effects (font (size 1 1) (thickness 0.15))))\n"
        "\t\t(fp_rect (start -2.8 -2.4) (end 2.8 2.4) (stroke (width 0.05) (type solid)) (fill none) (layer \"F.CrtYd\") (uuid \"" + make_uuid(9134) + "\"))\n"
        "\t\t(pad \"1\" smd rect (at -1.8 -1 0) (size 1 0.6) (layers \"F.Cu\" \"F.Paste\" \"F.Mask\") (net 2 \"+5V_PWR\") (pinfunction \"VDD\") (uuid \"" + make_uuid(9135) + "\"))\n"
        "\t\t(pad \"2\" smd rect (at 1.8 -1 0) (size 1 0.6) (layers \"F.Cu\" \"F.Paste\" \"F.Mask\") (net 3 \"DRV\") (pinfunction \"IN\") (uuid \"" + make_uuid(9136) + "\"))\n"
        "\t\t(pad \"3\" smd rect (at -1.8 1 0) (size 1.4 0.8) (layers \"F.Cu\" \"F.Paste\" \"F.Mask\") (net 4 \"GND\") (pinfunction \"GND\") (uuid \"" + make_uuid(9137) + "\"))\n"
        "\t\t(pad \"4\" smd rect (at 1.8 1 0) (size 1.4 0.8) (layers \"F.Cu\" \"F.Paste\" \"F.Mask\") (net 4 \"GND\") (pinfunction \"GND\") (uuid \"" + make_uuid(9138) + "\"))\n"
        "\t)\n"
        "\t(footprint \"Capacitor_SMD:C_1206\"\n"
        "\t\t(layer \"F.Cu\")\n"
        "\t\t(uuid \"" + make_uuid(9140) + "\")\n"
        "\t\t(at 48 16 0)\n"
        "\t\t(property \"Reference\" \"C1\" (at 0 -2.2 0) (layer \"F.Fab\") (uuid \"" + make_uuid(9141) + "\") (effects (font (size 1 1) (thickness 0.15))))\n"
        "\t\t(property \"Value\" \"47uF\" (at 0 2.2 0) (layer \"F.Fab\") (uuid \"" + make_uuid(9142) + "\") (effects (font (size 1 1) (thickness 0.15))))\n"
        "\t\t(fp_rect (start -2.4 -1.6) (end 2.4 1.6) (stroke (width 0.05) (type solid)) (fill none) (layer \"F.CrtYd\") (uuid \"" + make_uuid(9143) + "\"))\n"
        "\t\t(pad \"1\" smd rect (at -1.4 0 0) (size 1.2 1.4) (layers \"F.Cu\" \"F.Paste\" \"F.Mask\") (net 2 \"+5V_PWR\") (uuid \"" + make_uuid(9144) + "\"))\n"
        "\t\t(pad \"2\" smd rect (at 1.4 0 0) (size 1.2 1.4) (layers \"F.Cu\" \"F.Paste\" \"F.Mask\") (net 4 \"GND\") (uuid \"" + make_uuid(9145) + "\"))\n"
        "\t)\n"
        ")\n";

    const KiCadPcb pcb = read_kicad_pcb(pcb_text);

    auto make_cache = [&](bool with_package) {
        PartDataCache cache;
        for (const auto& q : extract_board_part_queries(pcb)) {
            if (q.mpn == "GATE-BUCK-QFN") {
                PartThermalElectricalRecord rec;
                rec.key = q;
                rec.role = PartRole::SwitchingRegulator;
                rec.provenance.provider = "item152_gate_fixture";
                rec.provenance.read_method = "structured_field";
                rec.provenance.fetched_utc = "2026-12-20T00:00:00Z";
                rec.max_power_w = {0.60, PartValueQualification::ExactMax, "fixture", "W"};
                rec.theta_ja_c_per_w = {42.0, PartValueQualification::TypicalOnly, "fixture", "C/W"};
                if (with_package) {
                    rec.theta_jb_c_per_w = {8.0, PartValueQualification::TypicalOnly, "fixture", "C/W"};
                    rec.theta_jc_c_per_w = {4.0, PartValueQualification::TypicalOnly, "fixture", "C/W"};
                }
                rec.t_j_max_c = {125.0, PartValueQualification::ExactMax, "fixture", "C"};
                REQUIRE(cache.put(rec));
            } else if (q.mpn == "GATE-DRV-SOIC") {
                PartThermalElectricalRecord rec;
                rec.key = q;
                rec.role = PartRole::Unknown;
                rec.provenance.provider = "item152_gate_fixture";
                rec.provenance.read_method = "structured_field";
                rec.provenance.fetched_utc = "2026-12-20T00:00:00Z";
                rec.max_power_w = {0.35, PartValueQualification::ExactMax, "fixture", "W"};
                rec.theta_ja_c_per_w = {75.0, PartValueQualification::TypicalOnly, "fixture", "C/W"};
                if (with_package) {
                    rec.theta_jb_c_per_w = {28.0, PartValueQualification::TypicalOnly, "fixture", "C/W"};
                    rec.theta_jc_c_per_w = {20.0, PartValueQualification::TypicalOnly, "fixture", "C/W"};
                }
                rec.t_j_max_c = {125.0, PartValueQualification::ExactMax, "fixture", "C"};
                REQUIRE(cache.put(rec));
            }
        }
        return cache;
    };

    const PartDataCache pkg_cache = make_cache(true);
    const PartDataCache fallback_cache = make_cache(false);

    PlaceRouteLoopOptions opt;
    opt.placement_mode = PlacementMode::All;
    opt.max_rounds = 4;
    opt.part_data_cache = &pkg_cache;
    opt.net_currents.push_back({"+5V_PWR", 1.0, 10.0, 25.0, "", ""});
    ThermalPartSpec c1_spec;
    c1_spec.ref = "C1";
    c1_spec.power_w = 0.0;
    c1_spec.ambient_temp_c = 25.0;
    c1_spec.temp_limit_c = 85.0;
    c1_spec.margin_c = 5.0;
    opt.part_thermal_specs = {c1_spec};
    opt.thermal_placement_options.thermal_weight = 3.0;
    opt.thermal_dc_options.cell_size_um = 1000.0;
    opt.threads = 1;

    const PlaceRouteLoopResult res1 = run_place_route_verify_loop(pcb, opt);
    INFO("item152_qfn=" << format_place_route_loop_json(res1));
    REQUIRE(res1.verdict == LoopVerdict::Converged);
    CHECK(res1.recommended_exit_code == 0);
    verify_all_nets_clean_and_connected(res1, opt);

    const auto find_pt = [](const LoopRoundRecord& r, const std::string& ref)
        -> const PlaceRouteLoopPartThermalCheck* {
        for (const auto& pt : r.part_thermals) {
            if (pt.ref == ref) return &pt;
        }
        return nullptr;
    };

    const auto& last = res1.rounds.back();
    const auto* pt_u1 = find_pt(last, "U1");
    const auto* pt_u2 = find_pt(last, "U2");
    const auto* pt_c1 = find_pt(last, "C1");
    REQUIRE(pt_u1 != nullptr);
    REQUIRE(pt_u2 != nullptr);
    REQUIRE(pt_c1 != nullptr);
    REQUIRE(pt_u1->package.has_value());
    REQUIRE(pt_u2->package.has_value());
    REQUIRE(pt_c1->package.has_value());

    // U1 uses the exposed thermal pad. U2 shares theta_jb across its four pads.
    CHECK(pt_u1->package->exposed);
    REQUIRE(pt_u1->package->junction_rise_c.has_value());
    REQUIRE(pt_u1->package->case_rise_c.has_value());
    REQUIRE(pt_u1->package->margin_used.has_value());
    CHECK(pt_u1->package->to_air_w > 0.0);
    CHECK(pt_u1->package->to_board_w + pt_u1->package->to_air_w == Approx(0.60).margin(1e-6));

    CHECK_FALSE(pt_u2->package->exposed);
    REQUIRE(pt_u2->package->junction_rise_c.has_value());
    REQUIRE(pt_u2->package->case_rise_c.has_value());
    REQUIRE(pt_u2->package->margin_used.has_value());
    CHECK(pt_u2->package->to_air_w > 0.0);
    CHECK(pt_u2->package->to_board_w + pt_u2->package->to_air_w == Approx(0.35).margin(1e-6));

    // C1 lacks theta_jb and reports the footprint_flux fallback.
    CHECK_FALSE(pt_c1->package->junction_rise_c.has_value());
    CHECK_FALSE(pt_c1->package->case_rise_c.has_value());
    CHECK_FALSE(pt_c1->package->margin_used.has_value());
    CHECK(pt_c1->package->to_air_w == 0.0);

    const std::string json1 = format_place_route_loop_json(res1);
    CHECK(json1.find("\"model\": \"junction_pads\"") != std::string::npos);
    CHECK(json1.find("\"model\": \"footprint_flux\"") != std::string::npos);
    CHECK(json1.find("\"exposed\": true") != std::string::npos);
    CHECK(json1.find("\"exposed\": false") != std::string::npos);

    // Worker count must not change placement, routes, or JSON output.
    PlaceRouteLoopOptions opt4 = opt;
    opt4.threads = 4;
    const PlaceRouteLoopResult res4 = run_place_route_verify_loop(pcb, opt4);
    REQUIRE(res4.verdict == LoopVerdict::Converged);
    CHECK(format_place_route_loop_json(res4) == json1);
    CHECK(res4.final_pcb_text == res1.final_pcb_text);

    // Control without theta_jb falls back to footprint_flux for every part.
    PlaceRouteLoopOptions opt_fb = opt;
    opt_fb.part_data_cache = &fallback_cache;
    const PlaceRouteLoopResult res_fb = run_place_route_verify_loop(pcb, opt_fb);
    REQUIRE(res_fb.verdict == LoopVerdict::Converged);
    verify_all_nets_clean_and_connected(res_fb, opt_fb);
    for (const auto& pt : res_fb.rounds.back().part_thermals) {
        REQUIRE(pt.package.has_value());
        CHECK_FALSE(pt.package->junction_rise_c.has_value());
        CHECK(pt.package->to_air_w == 0.0);
    }
}

TEST_CASE("PlaceRouteLoop: Item 152 back-side off-board placement and mounting-face exposed pad isolation",
          "[place_route_loop][item152]") {
    // Part A: back-side off-board C1 moves onto the board and uses junction_pads on B.Cu.
    const std::vector<TestNetDecl> nets = {{1, "+5V_PWR"}, {2, "SIG_OUT"}, {3, "GND"}};
    std::vector<TestPartDecl> parts;
    {
        TestPartDecl p;
        p.ref = "J1"; p.value = "PWR_IN"; p.uuid_num = 10;
        p.x_mm = 10.0; p.y_mm = 14.0; p.locked = true;
        p.pad_dx_mm = 2.0; p.pad_w_mm = 2.0; p.pad_h_mm = 2.2;
        p.crtyd_hx_mm = 3.5; p.crtyd_hy_mm = 2.0;
        p.net1_id = 1; p.net1_name = "+5V_PWR";
        p.net2_id = 3; p.net2_name = "GND";
        parts.push_back(p);
    }
    {
        TestPartDecl p;
        p.ref = "R1"; p.value = "10k"; p.uuid_num = 20;
        p.x_mm = 36.0; p.y_mm = 14.0; p.layer = "F.Cu"; p.locked = true;
        p.pad_dx_mm = 2.0; p.pad_w_mm = 2.0; p.pad_h_mm = 2.2;
        p.crtyd_hx_mm = 3.5; p.crtyd_hy_mm = 2.0;
        p.net1_id = 1; p.net1_name = "+5V_PWR";
        p.net2_id = 2; p.net2_name = "SIG_OUT";
        parts.push_back(p);
    }
    {
        TestPartDecl p;
        p.ref = "C1"; p.value = "100nF"; p.uuid_num = 30;
        p.x_mm = 60.0; p.y_mm = 14.0; p.layer = "B.Cu"; p.locked = false;
        p.pad_dx_mm = 1.6; p.pad_w_mm = 1.2; p.pad_h_mm = 1.6;
        p.crtyd_hx_mm = 2.8; p.crtyd_hy_mm = 1.6;
        p.net1_id = 2; p.net1_name = "SIG_OUT";
        p.net2_id = 3; p.net2_name = "GND";
        parts.push_back(p);
    }
    const std::string pcb_text = make_kicad_board(46.0, 28.0, nets, parts, 0.035);

    PlaceRouteLoopOptions opt;
    opt.placement_mode = PlacementMode::Missing;
    opt.max_rounds = 4;
    opt.net_currents.push_back({"+5V_PWR", 1.8, 10.0, 25.0, "", ""});
    ThermalPartSpec j1_sp;
    j1_sp.ref = "J1"; j1_sp.power_w = 0.4; j1_sp.ambient_temp_c = 25.0;
    j1_sp.package.theta_jb_c_per_w = 15.0;
    j1_sp.package.theta_jc_c_per_w = 12.0;
    j1_sp.package.t_j_max_c = 125.0;
    ThermalPartSpec c1_sp;
    c1_sp.ref = "C1"; c1_sp.power_w = 0.3; c1_sp.ambient_temp_c = 25.0;
    c1_sp.package.theta_jb_c_per_w = 22.0;
    c1_sp.package.theta_jc_c_per_w = 14.0;
    c1_sp.package.t_j_max_c = 105.0;
    ThermalPartSpec r1_sp;
    r1_sp.ref = "R1"; r1_sp.power_w = 0.05; r1_sp.ambient_temp_c = 25.0; r1_sp.temp_limit_c = 105.0;
    opt.part_thermal_specs = {j1_sp, c1_sp, r1_sp};
    opt.thermal_dc_options.cell_size_um = 500.0;
    opt.threads = 1;

    const PlaceRouteLoopResult res1 = run_place_route_verify_loop_from_text(pcb_text, opt);
    REQUIRE(res1.verdict == LoopVerdict::Converged);
    verify_all_nets_clean_and_connected(res1, opt);

    bool saw_j1 = false, saw_c1 = false, saw_r1 = false;
    for (const auto& pt : res1.rounds.back().part_thermals) {
        REQUIRE(pt.package.has_value());
        if (pt.ref == "J1" || pt.ref == "C1") {
            REQUIRE(pt.package->junction_rise_c.has_value());
            REQUIRE(pt.package->case_rise_c.has_value());
            REQUIRE(pt.package->margin_used.has_value());
            CHECK(pt.package->to_air_w > 0.0);
            CHECK(pt.package->to_board_w + pt.package->to_air_w == Approx(pt.power_w).margin(1e-6));
            if (pt.ref == "J1") saw_j1 = true;
            if (pt.ref == "C1") saw_c1 = true;
        } else if (pt.ref == "R1") {
            CHECK_FALSE(pt.package->junction_rise_c.has_value());
            CHECK(pt.package->to_air_w == 0.0);
            saw_r1 = true;
        }
    }
    CHECK(saw_j1);
    CHECK(saw_c1);
    CHECK(saw_r1);

    PlaceRouteLoopOptions opt4 = opt;
    opt4.threads = 4;
    const PlaceRouteLoopResult res4 = run_place_route_verify_loop_from_text(pcb_text, opt4);
    REQUIRE(res4.verdict == LoopVerdict::Converged);
    CHECK(format_place_route_loop_json(res4) == format_place_route_loop_json(res1));
    CHECK(res4.final_pcb_text == res1.final_pcb_text);

    // Part B: QFN footprint with F.Cu exposed pad, thermal via, opposite B.Cu pad, and signal pin.
    const std::string qfn_pcb_text =
        "(kicad_pcb\n"
        "\t(version 20241229)\n"
        "\t(generator \"pcbnew\")\n"
        "\t(layers (0 \"F.Cu\" signal) (31 \"B.Cu\" signal) (44 \"Edge.Cuts\" user))\n"
        "\t(setup (stackup\n"
        "\t\t(layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n"
        "\t\t(layer \"dielectric 1\" (type \"core\") (thickness 1.53) (material \"FR4\"))\n"
        "\t\t(layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n"
        "\t))\n"
        "\t(net 0 \"\") (net 1 \"GND\") (net 2 \"SIG\")\n"
        "\t(gr_rect (start 0 0) (end 20 20) (layer \"Edge.Cuts\"))\n"
        "\t(footprint \"Package_DFN_QFN:QFN_ThermalVias\"\n"
        "\t\t(layer \"F.Cu\") (at 10 10)\n"
        "\t\t(property \"Reference\" \"U1\")\n"
        "\t\t(pad \"1\" smd rect (at -4 0) (size 1.0 0.5) (layers \"F.Cu\") (net 2 \"SIG\") (pinfunction \"IO\"))\n"
        "\t\t(pad \"57\" smd rect (at 0 0) (size 4.0 4.0) (layers \"F.Cu\") (net 1 \"GND\") (pinfunction \"EP\"))\n"
        "\t\t(pad \"57\" thru_hole circle (at 0 0) (size 0.6 0.6) (drill 0.3) (layers \"*.Cu\") (net 1 \"GND\") (pinfunction \"EP\"))\n"
        "\t\t(pad \"57\" smd rect (at 0 0) (size 4.0 4.0) (layers \"B.Cu\") (net 1 \"GND\") (pinfunction \"EP\"))\n"
        "\t)\n"
        ")\n";
    const KiCadPcb qfn_pcb = read_kicad_pcb(qfn_pcb_text);
    ThermalDcBoard tdc = ThermalDcBoard::from_kicad_pcb(qfn_pcb);
    REQUIRE(tdc.pads.size() == 4);
    CHECK_FALSE(tdc.pads[0].exposed);
    CHECK(tdc.pads[1].exposed);
    CHECK(tdc.pads[2].exposed);
    CHECK(tdc.pads[3].exposed);
    tdc.domain_um = {0, 0, 20000, 20000};
    PartHeatSource hs;
    hs.ref = "U1";
    hs.layer = 0;
    hs.footprint_um = {6000, 6000, 14000, 14000};
    hs.power_w = 1.0;
    hs.package.theta_jb_c_per_w = 10.0;
    hs.package.theta_jc_c_per_w = 5.0;
    hs.package.t_j_max_c = 125.0;
    tdc.heat_sources.push_back(hs);
    ThermalDcOptions dc_opt;
    dc_opt.cell_size_um = 1000.0;
    const ThermalSolveResult sol = solve_thermal_steady(tdc, dc_opt);
    REQUIRE(sol.ok);
    REQUIRE(sol.packages.size() == 1);
    CHECK(sol.packages[0].exposed);
    REQUIRE(sol.packages[0].junction_rise_c.has_value());
    REQUIRE(sol.packages[0].case_rise_c.has_value());
    CHECK(sol.packages[0].to_board_w + sol.packages[0].to_air_w == Approx(1.0).margin(1e-6));
    CHECK(sol.q_in_w == Approx(sol.q_out_w).margin(1e-6));
}

TEST_CASE("A thermal-via QFN keeps its two copper faces across placement rounds",
          "[place_route_loop][item152]") {
    const auto pcb = read_kicad_pcb(make_kicad_board(22, 20, {}, {}, 0.035, true, R"pcb(
    (footprint "QFN_ThermalVias" (locked yes) (layer "F.Cu") (at 10 10)
      (property "Reference" "U1" (at 0 -4) (layer "F.Fab"))
      (property "Value" "QFN" (at 0 4) (layer "F.Fab"))
      (fp_rect (start -4 -3) (end 4 3) (stroke (width 0.05) (type solid)) (fill none) (layer "F.CrtYd"))
      (pad "56" smd rect (at -1 0) (size 3 2) (layers "F.Cu") (pinfunction "EP"))
      (pad "57" smd rect (at 1 0) (size 4 3) (layers "B.Cu") (pinfunction "EP"))
      (pad "8" thru_hole circle (at 3 2) (size 0.8 0.8) (drill 0.4) (layers "*.Cu")))
    )pcb"));
    const auto placement = extract_placement_board(pcb);
    const auto placer = build_placer_board_from_placement(placement, pcb);
    const auto& pins = placer.parts.at(0).pins;
    REQUIRE(pins.size() == 3);
    CHECK(pins[0].layer == 0);
    CHECK(pins[1].layer == 1);
    CHECK(pins[0].exposed);
    CHECK(pins[1].exposed);
    CHECK(pins[2].top_layer == 0);
    CHECK(pins[2].bot_layer == 1);
    CHECK(pins[2].drill_um == 400);
    CHECK_FALSE(pins[2].exposed);

    ThermalPartSpec hot;
    hot.ref = "U1";
    hot.power_w = 0.1;
    hot.package.theta_jb_c_per_w = 8;
    hot.temp_limit_c = 26;  // Force a second placement with the routed copper.
    PlaceRouteLoopOptions opt;
    opt.max_rounds = 2;
    opt.part_thermal_specs = {hot};
    opt.thermal_placement_options.thermal_cell_size_um = opt.thermal_dc_options.cell_size_um = 500;
    opt.thermal_placement_options.film_coeff_w_m2k = opt.thermal_materials.film_coeff_w_m2k;
    opt.thermal_placement_options.pcg_rtol = opt.thermal_dc_options.pcg_rtol;
    std::string source;
    const auto specs = placement_part_thermal_specs(pcb, opt, nullptr, source);
    CHECK(specs.at(0).package.exposed_pins == std::vector<std::string>{"56", "57"});
    const auto result = run_place_route_verify_loop(pcb, opt);
    INFO(format_place_route_loop_json(result));
    REQUIRE(result.rounds.size() == 2);
    CHECK(result.rounds.front().correction_action == CorrectionAction::RePlaceThermal);
    const auto direct = build_thermal_dc_board_from_routed(
        result.final_router_board, result.final_route_result, pcb.stackup,
        result.final_placement, specs, {}, opt.thermal_materials);
    REQUIRE(direct.pads.size() == 3);
    CHECK(direct.pads[1].pin == "57");
    CHECK(direct.pads[1].layer == 1);
    const auto reference = solve_thermal_steady(direct, opt.thermal_dc_options);
    REQUIRE(reference.ok);
    REQUIRE(reference.packages.at(0).junction_rise_c);
    const double rise = *reference.packages[0].junction_rise_c;
    for (const auto& round : result.rounds) {
        CHECK(round.placement_ran);
        CHECK(round.placement_legal);
        const auto& check = round.part_thermals.at(0);
        REQUIRE(check.package);
        CHECK(check.package->junction_rise_c == reference.packages[0].junction_rise_c);
        CHECK(check.predicted_rise_c == Approx(rise).margin(1e-7));
    }
}

TEST_CASE("An explicit exposed pin overrides the footprint and duplicate pins retain individual flags",
          "[place_route_loop][item152]") {
    const auto pcb = read_kicad_pcb(make_kicad_board(20, 20, {}, {}, 0.035, true, R"pcb(
    (footprint "QFN" (layer "F.Cu") (at 10 10)
      (property "Reference" "U1" (at 0 -4) (layer "F.Fab"))
      (pad "1" smd rect (at -3 0) (size 1 1) (layers "F.Cu") (pinfunction "EP"))
      (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (pinfunction "GND"))
      (pad "2" smd rect (at 3 0) (size 1 1) (layers "F.Cu")))
    )pcb"));
    const auto placement = extract_placement_board(pcb);
    const auto board = build_router_board_from_kicad_pcb(pcb, placement);
    PlaceRouteLoopOptions opt;
    ThermalPartSpec hot;
    hot.ref = "U1";
    hot.package.theta_jb_c_per_w = 10;
    hot.power_w = 0.1;
    for (bool override_pins : {false, true}) {
        CAPTURE(override_pins);
        if (override_pins) hot.package.exposed_pins = {"2"};
        opt.part_thermal_specs = {hot};
        std::string source;
        const auto specs = placement_part_thermal_specs(pcb, opt, nullptr, source);
        REQUIRE(specs.at(0).package.exposed_pins == hot.package.exposed_pins);
        auto direct = build_thermal_dc_board_from_routed(board, {}, pcb.stackup, placement, specs, {});
        REQUIRE(direct.pads.size() == 3);
        CHECK(direct.pads[0].exposed);
        CHECK_FALSE(direct.pads[1].exposed);
        CHECK_FALSE(direct.pads[2].exposed);
        direct.fixed_temps = {{0, {0, -20000, 8500, 0}, 25}, {0, {8500, -20000, 11500, 0}, 35},
                              {0, {11500, -20000, 20000, 0}, 45}};
        const auto result = solve_thermal_steady(direct, {});
        REQUIRE(result.ok);
        REQUIRE(result.packages.at(0).junction_rise_c);
        CHECK(*result.packages[0].junction_rise_c == Approx(override_pins ? 21 : 1));
    }
}

TEST_CASE("PlaceRouteLoop: natural surface loss runs cleanly and keeps model on early rejection",
          "[place_route_loop][item153]") {
    const std::vector<TestNetDecl> nets = {{1, "+5V_PWR"}, {2, "SIG_OUT"}, {3, "GND"}};
    std::vector<TestPartDecl> parts;
    {
        TestPartDecl p;
        p.ref = "J1"; p.value = "PWR_IN"; p.uuid_num = 10;
        p.x_mm = 10.0; p.y_mm = 14.0; p.locked = true;
        p.pad_dx_mm = 2.0; p.pad_w_mm = 2.0; p.pad_h_mm = 2.2;
        p.crtyd_hx_mm = 3.5; p.crtyd_hy_mm = 2.0;
        p.net1_id = 1; p.net1_name = "+5V_PWR";
        p.net2_id = 3; p.net2_name = "GND";
        parts.push_back(p);
    }
    {
        TestPartDecl p;
        p.ref = "R1"; p.value = "10k"; p.uuid_num = 20;
        p.x_mm = 36.0; p.y_mm = 14.0; p.layer = "F.Cu"; p.locked = true;
        p.pad_dx_mm = 2.0; p.pad_w_mm = 2.0; p.pad_h_mm = 2.2;
        p.crtyd_hx_mm = 3.5; p.crtyd_hy_mm = 2.0;
        p.net1_id = 1; p.net1_name = "+5V_PWR";
        p.net2_id = 2; p.net2_name = "SIG_OUT";
        parts.push_back(p);
    }
    {
        TestPartDecl p;
        p.ref = "C1"; p.value = "100nF"; p.uuid_num = 30;
        p.x_mm = 60.0; p.y_mm = 14.0; p.layer = "B.Cu"; p.locked = false;
        p.pad_dx_mm = 1.6; p.pad_w_mm = 1.2; p.pad_h_mm = 1.6;
        p.crtyd_hx_mm = 2.8; p.crtyd_hy_mm = 1.6;
        p.net1_id = 2; p.net1_name = "SIG_OUT";
        p.net2_id = 3; p.net2_name = "GND";
        parts.push_back(p);
    }

    const std::string pcb_text = make_kicad_board(46.0, 28.0, nets, parts, 0.035);
    PlaceRouteLoopOptions opt;
    opt.placement_mode = PlacementMode::Missing;
    opt.max_rounds = 4;
    opt.net_currents.push_back({"+5V_PWR", 1.8, 10.0, 25.0, "", ""});
    opt.part_thermal_specs = {{"J1", 0.1, 25.0, 100.0, 5.0, std::nullopt, std::nullopt}};
    opt.thermal_dc_options.cell_size_um = 500.0;
    opt.thermal_dc_options.surface_loss = NaturalSurfaceLoss{BoardOrientation::TopUp, 0.9, 0.0};

    const PlaceRouteLoopResult res = run_place_route_verify_loop_from_text(pcb_text, opt);
    REQUIRE(res.verdict == LoopVerdict::Converged);
    REQUIRE(res.final_thermal_dc.assumptions.surface_loss);
    CHECK(res.final_thermal_dc.assumptions.surface_loss->rounds > 0);
    const std::string json = format_place_route_loop_json(res);
    CHECK(json.find("\"surface_loss\":") != std::string::npos);
    CHECK(json.find("\"film_coeff_w_m2k\":") == std::string::npos);

    // An early invalid-input rejection keeps the requested surface model without fixed films.
    PlaceRouteLoopOptions bad = opt;
    bad.max_rounds = 0;
    const PlaceRouteLoopResult rejected = run_place_route_verify_loop_from_text(pcb_text, bad);
    REQUIRE(rejected.verdict == LoopVerdict::InvalidInput);
    REQUIRE(rejected.final_thermal_dc.assumptions.surface_loss);
    CHECK(rejected.final_thermal_dc.assumptions.surface_loss->rounds == 0);
    const std::string bad_json = format_place_route_loop_json(rejected);
    CHECK(bad_json.find("\"surface_loss\":") != std::string::npos);
    CHECK(bad_json.find("\"top\":null,\"bottom\":null") != std::string::npos);
    CHECK(bad_json.find("\"film_coeff_w_m2k\":") == std::string::npos);
}

// ---------------------------------------------------------------------------
// 11. Item 156: heat paths and thermal edits on +5V_PWR known-current fixture
// ---------------------------------------------------------------------------

TEST_CASE("PlaceRouteLoop: item 156 heat paths and thermal edits on +5V_PWR fixture",
          "[place_route_loop][thermal_dc][item156]") {
    const std::vector<TestNetDecl> nets = {{1, "+5V_PWR"}, {2, "GND"}};
    std::vector<TestPartDecl> parts;
    {
        TestPartDecl p;
        p.ref = "J1"; p.value = "PWR_IN"; p.uuid_num = 10;
        p.x_mm = 8.0; p.y_mm = 12.0; p.locked = true;
        p.pad_dx_mm = 2.0; p.pad_w_mm = 2.0; p.pad_h_mm = 2.4;
        p.crtyd_hx_mm = 3.5; p.crtyd_hy_mm = 2.0;
        p.net1_id = 1; p.net1_name = "+5V_PWR";
        p.net2_id = 2; p.net2_name = "GND";
        parts.push_back(p);
    }
    {
        TestPartDecl p;
        p.ref = "R1"; p.value = "LOAD"; p.uuid_num = 20;
        p.x_mm = 30.0; p.y_mm = 12.0; p.locked = true;
        p.pad_dx_mm = 2.0; p.pad_w_mm = 2.0; p.pad_h_mm = 2.4;
        p.crtyd_hx_mm = 3.5; p.crtyd_hy_mm = 2.0;
        p.net1_id = 1; p.net1_name = "+5V_PWR";
        p.net2_id = 2; p.net2_name = "GND";
        parts.push_back(p);
    }

    const std::string pcb_text = make_kicad_board(40.0, 24.0, nets, parts, 0.035);

    PlaceRouteLoopOptions base_opt;
    base_opt.placement_mode = PlacementMode::Off;
    base_opt.max_rounds = 4;
    base_opt.threads = 1;
    base_opt.initial_current_sizing = false;
    base_opt.net_currents.push_back({"+5V_PWR", 2.5, 10.0, 25.0, "", ""});
    base_opt.part_thermal_specs = {
        {"J1", 0.10, 25.0, 105.0, 5.0, std::nullopt, std::nullopt},
        {"R1", 0.50, 25.0, 125.0, 5.0, std::nullopt, std::nullopt},
    };
    base_opt.thermal_dc_options.cell_size_um = 1000.0;

    // The previous model spread each load uniformly over eight columns.
    // Align both courtyards with the grid to reproduce that distribution.
    auto aligned_parts = parts;
    for (auto& part : aligned_parts) part.crtyd_hx_mm = 4.0;
    const auto aligned = make_kicad_board(40.0, 24.0, nets, aligned_parts, 0.035);
    const auto limited = run_place_route_verify_loop_from_text(aligned, base_opt);
    REQUIRE(limited.verdict == LoopVerdict::Uncorrectable);
    REQUIRE(limited.unmet_requirements.size() == 1);
    const auto& unmet = limited.unmet_requirements.front();
    CHECK(unmet.kind == "part_thermal");
    CHECK(unmet.target == "R1");
    CHECK(unmet.actual_value > 125.0);
    CHECK(unmet.actual_value < 126.0);

    // Each 7 mm footprint covers half of each outer column. The peak increases.
    const auto partial = run_place_route_verify_loop_from_text(pcb_text, base_opt);
    REQUIRE(partial.verdict == LoopVerdict::Uncorrectable);
    REQUIRE(partial.unmet_requirements.size() == 1);
    const auto& hot = partial.unmet_requirements.front();
    CHECK(hot.kind == "part_thermal");
    CHECK(hot.target == "R1");
    CHECK(hot.actual_value == Approx(129.64).margin(0.01));

    // Use a 130 C limit for the edit comparison. Keep the same loads and copper limits.
    base_opt.part_thermal_specs.back().temp_limit_c = 130.0;
    const PlaceRouteLoopResult base = run_place_route_verify_loop_from_text(pcb_text, base_opt);
    REQUIRE(base.verdict == LoopVerdict::Converged);
    CHECK_FALSE(base.final_thermal_dc.analysis.has_value());
    const std::string base_json = format_place_route_loop_json(base);
    CHECK(base_json.find("thermal_analysis") == std::string::npos);
    CHECK(base_json.find("\"temperatures_are_simulated\":true") != std::string::npos);
    CHECK(base.final_thermal_dc.disclaimer == kThermalDcDisclaimer);

    PlaceRouteLoopOptions opt1 = base_opt;
    opt1.thermal_dc_options.thermal_edits = {
        {"four_vias_R1", ThermalViaArray{"R1", 2, 2, 300.0, 600.0}},
        {"front_fill", ThermalCopperFill{"F.Cu", base.final_thermal_dc.assumptions.domain_um}},
        {"copper_2oz", ThermalCopperWeight{"F.Cu", 2.0}},
        {"half_load_R1", ThermalPartLoad{"R1", 0.25}},
    };
    PlaceRouteLoopOptions opt4 = opt1;
    opt4.threads = 4;

    const PlaceRouteLoopResult res1 = run_place_route_verify_loop_from_text(pcb_text, opt1);
    const PlaceRouteLoopResult res4 = run_place_route_verify_loop_from_text(pcb_text, opt4);
    REQUIRE(res1.verdict == LoopVerdict::Converged);
    REQUIRE(res4.verdict == LoopVerdict::Converged);
    CHECK(res1.rounds.back().verifier_violations == 0);
    CHECK(res1.rounds.back().copper_checks.all_passed);
    CHECK(res1.final_thermal_dc.q_joule_w > 0.0);

    const std::string json1 = format_place_route_loop_json(res1);
    const std::string json4 = format_place_route_loop_json(res4);
    CHECK(json1 == json4);
    CHECK(res1.final_pcb_text == res4.final_pcb_text);

    REQUIRE(res1.final_thermal_dc.analysis.has_value());
    const ThermalAnalysis& ta = *res1.final_thermal_dc.analysis;
    REQUIRE(ta.error.empty());
    REQUIRE(ta.paths.size() == 2);
    REQUIRE(ta.scenarios.size() == 4);

    CHECK(std::abs(res1.final_thermal_dc.q_in_w - res1.final_thermal_dc.q_out_w) <=
          1e-12 + 1e-6 * std::abs(res1.final_thermal_dc.q_in_w));
    for (const auto& p : ta.paths) {
        const double sum = p.lateral_w + p.laminate_w + p.barrel_w + p.face_w + p.fixed_w;
        CHECK(sum == Approx(p.power_w).epsilon(1e-9));
    }
    for (const auto& sc : ta.scenarios) {
        REQUIRE(sc.parts.size() == 2);
        const auto it = std::find_if(sc.parts.begin(), sc.parts.end(),
                                     [](const PartRiseChange& r) { return r.ref == "R1"; });
        REQUIRE(it != sc.parts.end());
        CHECK(it->avg_delta_c < 0.0);
        CHECK(it->max_delta_c < 0.0);
    }

    PlaceRouteLoopResult stripped = res1;
    stripped.final_thermal_dc.analysis.reset();
    CHECK(format_place_route_loop_json(stripped) == base_json);
    verify_all_nets_clean_and_connected(res1, opt1);
}

TEST_CASE("PlaceRouteLoop: a bad placement, an open net and a rule fault each give their own requirement",
          "[place_route_loop][item142]") {
    TestPartDecl u1, r1;
    u1.ref = "U1"; u1.uuid_num = 10; u1.x_mm = 8.0; u1.locked = true;
    r1.ref = "R1"; r1.uuid_num = 20; r1.x_mm = 22.0; r1.locked = true;
    PlaceRouteLoopOptions opt;
    opt.placement_mode = PlacementMode::Off;
    opt.max_rounds = 1;
    opt.thermal_dc_options.cell_size_um = 1000.0;
    std::string extra;
    std::set<std::string> expected;
    SECTION("clean control") {}
    SECTION("two courtyards overlap") {
        r1.x_mm = 12.8;
        expected = {"placement_legality"};
    }
    SECTION("a keepout on each layer divides the board") {
        extra = "\t(zone (net 0) (net_name \"\") (layers \"*.Cu\") (uuid \"" + make_uuid(9201) + "\")\n"
                "\t\t(keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour allowed) "
                "(footprints allowed))\n"
                "\t\t(polygon (pts (xy 14 0) (xy 16 0) (xy 16 20) (xy 14 20)))\n\t)\n";
        expected = {"unrouted_connection"};
    }
    SECTION("the routed copper cannot obey a sense tap contract") {
        SenseTapContract tap;
        tap.net = "+5V_PWR";
        tap.sense_pin = "R1:1";
        tap.allowed_tap_pads = {"U9:1"};  // The board does not have this part.
        opt.router_options.sense_taps = {tap};
        // The router leaves the tap open, and the verifier reports the contract.
        expected = {"drc_violation", "unrouted_connection"};
    }
    const auto text = make_kicad_board(30.0, 20.0, {{1, "+5V_PWR"}, {2, "GND"}}, {u1, r1}, 0.035, true, extra);
    const auto res = run_place_route_verify_loop_from_text(text, opt);
    const auto json = format_place_route_loop_json(res);
    INFO(json);
    std::set<std::string> kinds;
    for (const auto& u : res.unmet_requirements) kinds.insert(u.kind);
    CHECK(kinds == expected);
    CHECK(res.verdict == (expected.empty() ? LoopVerdict::Converged : LoopVerdict::Uncorrectable));
    for (const auto& kind : expected) CHECK_THAT(json, ContainsSubstring("{\"kind\":\"" + kind + "\""));
}

TEST_CASE("PlaceRouteLoop: the names of the unmet requirements are stable", "[item221]") {
    CHECK(std::string(unmet_requirement_kind_name(UnmetRequirementKind::CopperCurrent)) == "copper_current");
    CHECK(std::string(unmet_requirement_kind_name(UnmetRequirementKind::DrcViolation)) == "drc_violation");
    CHECK(std::string(unmet_requirement_kind_name(UnmetRequirementKind::Floorplan)) == "floorplan");
    CHECK(std::string(unmet_requirement_kind_name(UnmetRequirementKind::PartThermal)) == "part_thermal");
    CHECK(std::string(unmet_requirement_kind_name(UnmetRequirementKind::PlacementLegality)) == "placement_legality");
    CHECK(std::string(unmet_requirement_kind_name(UnmetRequirementKind::ThermalDcSolver)) == "thermal_dc_solver");
    CHECK(std::string(unmet_requirement_kind_name(UnmetRequirementKind::UnroutedConnection)) == "unrouted_connection");
}

TEST_CASE("PlaceRouteLoop: Item 352 shared/empty refs, graphics, locked dup, missing/equal UUIDs, ambiguous rules, and 1t==4t order invariance",
          "[place_route_loop][item352]") {
    auto build_fp = [](const std::string& ref, const std::string& uuid, double x, double y,
                       const std::string& net1, const std::string& net2, bool locked,
                       bool with_pads, bool omit_uuid = false) {
        std::ostringstream os;
        os.imbue(std::locale::classic());
        os << "\t(footprint \"Test:FP\"\n"
           << "\t\t(layer \"F.Cu\")\n";
        if (locked) os << "\t\t(locked yes)\n";
        if (!omit_uuid) os << "\t\t(uuid \"" << uuid << "\")\n";
        os << "\t\t(at " << x << " " << y << ")\n"
           << "\t\t(property \"Reference\" \"" << ref << "\" (at 0 -1.5 0) (layer \"F.SilkS\"))\n"
           << "\t\t(property \"Value\" \"V\" (at 0 1.5 0) (layer \"F.Fab\"))\n"
           << "\t\t(fp_rect (start -1.0 -1.0) (end 1.0 1.0) (stroke (width 0.05) (type solid)) (layer \"F.CrtYd\"))\n";
        if (with_pads) {
            auto pad_net = [&](const std::string& n) -> std::string {
                if (n == "NET_A") return "(net 1 \"NET_A\")";
                if (n == "NET_B") return "(net 2 \"NET_B\")";
                if (n == "GND") return "(net 3 \"GND\")";
                return "(net 0 \"\")";
            };
            os << "\t\t(pad \"1\" smd rect (at -0.5 0) (size 0.6 0.6) (layers \"F.Cu\" \"F.Mask\") "
               << pad_net(net1) << ")\n"
               << "\t\t(pad \"2\" smd rect (at 0.5 0) (size 0.6 0.6) (layers \"F.Cu\" \"F.Mask\") "
               << pad_net(net2) << ")\n";
        }
        os << "\t)\n";
        return os.str();
    };

    auto wrap_pcb = [](const std::vector<std::string>& fps) {
        std::string s =
            "(kicad_pcb (version 20241229) (generator \"pcbnew\")\n"
            "\t(layers\n"
            "\t\t(0 \"F.Cu\" signal)\n"
            "\t\t(2 \"B.Cu\" signal)\n"
            "\t\t(37 \"F.SilkS\" user)\n"
            "\t\t(39 \"F.CrtYd\" user)\n"
            "\t\t(44 \"Edge.Cuts\" user)\n"
            "\t\t(49 \"F.Fab\" user)\n"
            "\t)\n"
            "\t(net 0 \"\")\n"
            "\t(net 1 \"NET_A\")\n"
            "\t(net 2 \"NET_B\")\n"
            "\t(net 3 \"GND\")\n"
            "\t(gr_rect (start 0 0) (end 40 30) (stroke (width 0.1) (type solid)) (fill none) (layer \"Edge.Cuts\"))\n";
        for (const auto& f : fps) s += f;
        s += ")\n";
        return s;
    };

    const std::string u1 = build_fp("U1", "10000000-0000-0000-0000-000000000001", 6.0, 15.0, "NET_A", "GND", true, true);
    const std::string u2 = build_fp("U2", "10000000-0000-0000-0000-000000000002", 34.0, 15.0, "NET_B", "GND", true, true);
    const std::string tp4_a = build_fp("TP4", "10000000-0000-0000-0000-000000000003", 50.0, 5.0, "NET_A", "GND", false, true);
    const std::string tp4_b = build_fp("TP4", "10000000-0000-0000-0000-000000000004", 50.0, 10.0, "NET_B", "GND", false, true);
    const std::string tp5_lock = build_fp("TP5", "10000000-0000-0000-0000-000000000005", 20.0, 6.0, "NET_A", "GND", true, true);
    const std::string tp5_free = build_fp("TP5", "10000000-0000-0000-0000-000000000006", 50.0, 15.0, "NET_B", "GND", false, true);
    const std::string empty_conn = build_fp("", "10000000-0000-0000-0000-000000000007", 50.0, 20.0, "NET_A", "NET_B", false, true);
    const std::string logo1 = build_fp("G***", "10000000-0000-0000-0000-000000000008", 20.0, 15.0, "", "", false, false);
    const std::string logo2 = build_fp("G***", "10000000-0000-0000-0000-000000000009", 20.0, 22.0, "", "", false, false);

    SECTION("Input-order invariance at 1 thread and 4 threads, plus lossless write-back of nets/pads/UUIDs") {
        const std::vector<std::string> order_a = {u1, u2, tp4_a, tp4_b, tp5_lock, tp5_free, empty_conn, logo1, logo2};
        std::vector<std::string> order_b = order_a;
        std::reverse(order_b.begin(), order_b.end());

        const std::string pcb_a = wrap_pcb(order_a);
        const std::string pcb_b = wrap_pcb(order_b);

        for (PlacementMode mode : {PlacementMode::Missing, PlacementMode::All}) {
            PlaceRouteLoopOptions opt1;
            opt1.placement_mode = mode;
            opt1.max_rounds = 1;
            opt1.threads = 1;
            opt1.enable_region_inference = false;
            opt1.thermal_dc_options.cell_size_um = 1000.0;

            PlaceRouteLoopOptions opt4 = opt1;
            opt4.threads = 4;

            const auto res_a1 = run_place_route_verify_loop_from_text(pcb_a, opt1);
            const auto res_a4 = run_place_route_verify_loop_from_text(pcb_a, opt4);
            const auto res_b1 = run_place_route_verify_loop_from_text(pcb_b, opt1);
            const auto res_b4 = run_place_route_verify_loop_from_text(pcb_b, opt4);

            INFO(format_place_route_loop_json(res_a1));
            REQUIRE(res_a1.verdict == LoopVerdict::Converged);
            REQUIRE(res_a4.verdict == LoopVerdict::Converged);
            REQUIRE(res_b1.verdict == LoopVerdict::Converged);
            REQUIRE(res_b4.verdict == LoopVerdict::Converged);

            auto strip_input_pin_groups = [](std::string s) {
                const std::string key = "\"input_pin_groups\":[";
                const std::size_t pos = s.find(key);
                if (pos == std::string::npos) return s;
                int depth = 0;
                std::size_t i = pos + key.size() - 1;
                for (; i < s.size(); ++i) {
                    if (s[i] == '[') ++depth;
                    else if (s[i] == ']' && --depth == 0) { ++i; break; }
                }
                if (i < s.size() && s[i] == ',') ++i;
                s.erase(pos, i - pos);
                return s;
            };
            CHECK(format_place_route_loop_json(res_a1) == format_place_route_loop_json(res_a4));
            CHECK(format_place_route_loop_json(res_b1) == format_place_route_loop_json(res_b4));
            CHECK(strip_input_pin_groups(format_place_route_loop_json(res_a1)) ==
                  strip_input_pin_groups(format_place_route_loop_json(res_b1)));
            CHECK(strip_input_pin_groups(format_place_route_loop_json(res_a1)) ==
                  strip_input_pin_groups(format_place_route_loop_json(res_b4)));

            auto pose_by_uuid = [](const std::string& text) {
                const PlacementBoard pb = extract_placement_board_from_text(text);
                std::map<std::string, std::tuple<double, double, double, std::string, std::string>> m;
                for (const auto& p : pb.parts) {
                    std::string nets;
                    for (const auto& pad : p.pads) nets += pad.pad_number + ":" + pad.net_name + ";";
                    m[p.uuid] = {p.x_um, p.y_um, p.angle_deg, p.reference, nets};
                }
                return m;
            };
            const auto map_a1 = pose_by_uuid(res_a1.final_pcb_text);
            const auto map_a4 = pose_by_uuid(res_a4.final_pcb_text);
            const auto map_b1 = pose_by_uuid(res_b1.final_pcb_text);
            const auto map_b4 = pose_by_uuid(res_b4.final_pcb_text);
            CHECK(map_a1 == map_a4);
            CHECK(map_a1 == map_b1);
            CHECK(map_a1 == map_b4);

            // Padless graphics and locked duplicate never moved; TP4 duplicates kept their distinct nets.
            CHECK(std::get<0>(map_a1.at("10000000-0000-0000-0000-000000000008")) == Approx(20000.0));
            CHECK(std::get<1>(map_a1.at("10000000-0000-0000-0000-000000000008")) == Approx(15000.0));
            CHECK(std::get<0>(map_a1.at("10000000-0000-0000-0000-000000000009")) == Approx(20000.0));
            CHECK(std::get<1>(map_a1.at("10000000-0000-0000-0000-000000000009")) == Approx(22000.0));
            CHECK(std::get<0>(map_a1.at("10000000-0000-0000-0000-000000000005")) == Approx(20000.0));
            CHECK(std::get<1>(map_a1.at("10000000-0000-0000-0000-000000000005")) == Approx(6000.0));
            CHECK(std::get<4>(map_a1.at("10000000-0000-0000-0000-000000000003")) == "1:NET_A;2:GND;");
            CHECK(std::get<4>(map_a1.at("10000000-0000-0000-0000-000000000004")) == "1:NET_B;2:GND;");
        }
    }

    SECTION("Ambiguous heat value, current rule, and floorplan rule apply to no part and list conflicting UUIDs") {
        const std::string pcb_txt = wrap_pcb({u1, u2, tp4_a, tp4_b});
        PlaceRouteLoopOptions opt;
        opt.placement_mode = PlacementMode::All;
        opt.max_rounds = 1;
        opt.enable_region_inference = false;
        opt.thermal_dc_options.cell_size_um = 1000.0;

        ThermalPartSpec amb_heat;
        amb_heat.ref = "TP4";
        amb_heat.power_w = 2.0;
        opt.part_thermal_specs.push_back(amb_heat);

        NetCurrentSpec amb_cur;
        amb_cur.net = "NET_A";
        amb_cur.from_pin = "TP4.1";
        amb_cur.to_pin = "U1.1";
        amb_cur.current_a = 1.5;
        opt.net_currents.push_back(amb_cur);

        FloorplanBlock amb_blk;
        amb_blk.name = "shared_blk";
        amb_blk.refs = {"TP4"};
        opt.floorplan.blocks.push_back(amb_blk);

        const auto res = run_place_route_verify_loop_from_text(pcb_txt, opt);
        const std::string json = format_place_route_loop_json(res);
        INFO(json);
        REQUIRE(res.verdict == LoopVerdict::Converged);
        // Ambiguous thermal spec was applied to neither TP4 (total part power == 0).
        REQUIRE_FALSE(res.rounds.empty());
        CHECK(res.rounds.back().total_part_power_w == Approx(0.0));
        // Ambiguous current spec was applied to neither TP4.
        CHECK(res.rounds.back().copper_checks.checked_count == 0);
        // All three ambiguities reported with conflicting UUIDs.
        CHECK_THAT(json, ContainsSubstring("\"ambiguous_rules\""));
        CHECK_THAT(json, ContainsSubstring("10000000-0000-0000-0000-000000000003"));
        CHECK_THAT(json, ContainsSubstring("10000000-0000-0000-0000-000000000004"));
    }

    SECTION("Missing UUID and two equal UUIDs write back cleanly and report fallback identity") {
        const std::string no_uuid = build_fp("R1", "", 50.0, 5.0, "NET_A", "GND", false, true, /*omit_uuid=*/true);
        const std::string eq_a = build_fp("R2", "22222222-2222-2222-2222-222222222222", 50.0, 10.0, "NET_A", "GND", false, true);
        const std::string eq_b = build_fp("R2", "22222222-2222-2222-2222-222222222222", 50.0, 15.0, "NET_B", "GND", false, true);
        const std::string pcb_txt = wrap_pcb({u1, u2, no_uuid, eq_a, eq_b});

        PlaceRouteLoopOptions opt;
        opt.placement_mode = PlacementMode::Missing;
        opt.enable_region_inference = false;
        const auto pres = run_place_only(read_kicad_pcb(pcb_txt), opt);
        INFO(pres.placer.report.to_json());
        REQUIRE(pres.ok);
        CHECK(pres.placer.report.placed_parts == 3);
        REQUIRE(pres.placer.report.identity_notes.size() == 3);
        CHECK_THAT(pres.placer.report.to_json(), ContainsSubstring("has no UUID"));
        CHECK_THAT(pres.placer.report.to_json(), ContainsSubstring("shares duplicate UUID"));
        const PlacementBoard out_pb = extract_placement_board_from_text(pres.placed_pcb_text);
        REQUIRE(out_pb.parts.size() == 5);
        for (const auto& p : out_pb.parts) {
            CHECK(out_pb.inside_outline({p.x_um, p.y_um}));
        }
    }
}

namespace {
std::string power_fixture() {
    std::ifstream in(std::filesystem::path(KR_SOURCE_DIR) / "tests/fixtures/item179-power.kicad_pcb");
    REQUIRE(in.good());
    return {std::istreambuf_iterator<char>(in), {}};
}

PlaceRouteLoopOptions power_options() {
    PlaceRouteLoopOptions opt;
    opt.placement_mode = PlacementMode::All;
    opt.initial_current_sizing = false;
    opt.enable_current_inference = false;
    opt.thermal_placement_options.thermal_weight = 50;
    opt.part_thermal_specs = {{"R1", 0.2, 25, 100, 5, {}, {}}, {"R2", 0.1, 25, 100, 5, {}, {}}};
    opt.net_currents = {{"A", 2, 10, 25, "", ""}, {"A_RET", 2, 10, 25, "", ""},
                        {"B", 0.75, 10, 25, "", ""}, {"B_RET", 0.75, 10, 25, "", ""}};
    return opt;
}
}  // namespace

TEST_CASE("Zero dissipation preserves the non-thermal board through copper correction",
          "[place_route_loop][item179]") {
    auto opt = power_options();
    for (auto& p : opt.part_thermal_specs) p.power_w = 0;
    const auto thermal = run_place_route_verify_loop_from_text(power_fixture(), opt);
    REQUIRE(thermal.verdict == LoopVerdict::Converged);
    REQUIRE(thermal.rounds_run > 1);
    CHECK(thermal.rounds.front().correction_action == CorrectionAction::WidenAndReroute);
    CHECK(thermal.rounds.back().placement_legal);
    verify_all_nets_clean_and_connected(thermal, opt);
    opt.thermal_placement_options.thermal_weight = 0;
    const auto plain = run_place_route_verify_loop_from_text(power_fixture(), opt);
    CHECK(plain.verdict == LoopVerdict::Converged);
    REQUIRE_FALSE(thermal.final_pcb_text.empty());
    CHECK(thermal.final_pcb_text == plain.final_pcb_text);
}

TEST_CASE("Doubling copper increases capacity and reduces Joule rise on identical tracks",
          "[place_route_loop][item179]") {
    auto opt = power_options();
    opt.placement_mode = PlacementMode::Off;
    opt.part_thermal_specs.clear();
    for (auto& e : opt.net_currents) e.current_a = 0.25;
    auto text = power_fixture();
    const auto thin = run_place_route_verify_loop_from_text(text, opt);
    for (int i = 0; i < 2; ++i) {
        const auto pos = text.find("0.035");
        REQUIRE(pos != std::string::npos);
        text.replace(pos, 5, "0.070");
    }
    const auto thick = run_place_route_verify_loop_from_text(text, opt);
    for (const auto* result : {&thin, &thick}) {
        REQUIRE(result->verdict == LoopVerdict::Converged);
        REQUIRE(result->rounds_run == 1);
        REQUIRE(result->rounds[0].copper_checks.entries.size() == 4);
        verify_all_nets_clean_and_connected(*result, opt);
    }
    CHECK(thick.rounds[0].total_length_mm == thin.rounds[0].total_length_mm);
    for (size_t i = 0; i < 4; ++i) {
        const auto& a = thin.rounds[0].copper_checks.entries[i];
        const auto& b = thick.rounds[0].copper_checks.entries[i];
        REQUIRE(a.net == b.net);
        CHECK(a.min_routed_width_um == b.min_routed_width_um);
        CHECK(b.min_segment_ampacity_a > a.min_segment_ampacity_a);
        CHECK(b.copper_temp_rise_c < a.copper_temp_rise_c);
    }
}

TEST_CASE("An impossible voltage budget retains its millivolt deficit at the round limit",
          "[place_route_loop][item179]") {
    auto opt = power_options();
    opt.placement_mode = PlacementMode::Off;
    opt.max_rounds = 2;
    opt.net_constraints.push_back({"A", 0.00001, {}});
    opt.max_trace_width_um = 1800;
    const auto res = run_place_route_verify_loop_from_text(power_fixture(), opt);
    REQUIRE(res.verdict == LoopVerdict::Uncorrectable);
    CHECK(res.recommended_exit_code != 0);
    REQUIRE(res.rounds.size() == 2);
    CHECK(res.rounds.front().correction_action == CorrectionAction::WidenAndReroute);
    CHECK(res.rounds.back().correction_action == CorrectionAction::None);
    CHECK(res.rounds.back().correction_reason == "max_rounds exhausted with unmet requirements");
    REQUIRE_FALSE(res.unmet_requirements.empty());
    const auto& miss = res.unmet_requirements.front();
    CHECK(miss.target == "A");
    CHECK(miss.unit == "mV");
    CHECK(miss.limit_value == Approx(0.01));
    CHECK(miss.actual_value == Approx(1000 * res.rounds.back().copper_checks.entries.at(0).voltage_drop_v));
    CHECK(miss.delta_value == Approx(miss.actual_value - miss.limit_value));
    CHECK(miss.delta_value > 0);
    const auto repeat = run_place_route_verify_loop_from_text(power_fixture(), opt);
    CHECK(format_place_route_loop_json(res) == format_place_route_loop_json(repeat));
    verify_all_nets_clean_and_connected(res, opt);
}

TEST_CASE("Closed-loop routing lands on a fully rounded pad inside its rectangular envelope",
          "[place_route_loop][item179]") {
    auto text = power_fixture();
    const auto pos = text.find("smd rect");
    REQUIRE(pos != std::string::npos);
    text.replace(pos, 8, "smd roundrect (roundrect_rratio 0.5)");
    text.replace(text.find("(size 2 2)"), 10, "(size 3 2)");
    PlaceRouteLoopOptions opt;
    opt.placement_mode = PlacementMode::Off;
    const auto res = run_place_route_verify_loop_from_text(text, opt);
    REQUIRE(res.verdict == LoopVerdict::Converged);
    const auto pcb = read_kicad_pcb(res.final_pcb_text);
    const auto checked = build_verifier_board_from_kicad_pcb(pcb, res.final_placement, nullptr);
    CHECK(checked.pads.at(0).copper.at(0).shape.kind == Shape::Kind::Capsule);
    CHECK(res.final_router_board.pads.at(0).copper.at(0).shape.kind == Shape::Kind::Capsule);
    CHECK(krtest::copper_connected(checked, res.final_route_result, checked.net_index("A")));
    verify_all_nets_clean_and_connected(res, opt);
}

TEST_CASE("Corrected branches retain capacity in KiCad's refilled board", "[place_route_loop][item179]") {
    const auto opt = power_options();
    const auto res = run_place_route_verify_loop_from_text(power_fixture(), opt);
    REQUIRE(res.verdict == LoopVerdict::Converged);
    CHECK(res.rounds.back().placement_legal);
    CHECK(res.rounds.back().placement_violations == 0);
    CHECK(res.rounds.back().copper_checks.passed_count == 4);
    CHECK(res.unmet_requirements.empty());
    verify_all_nets_clean_and_connected(res, opt);
    if (!krtest::require_live_kicad()) return;
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / ("kr-refill-" +
        std::to_string(reinterpret_cast<std::uintptr_t>(&res)));
    REQUIRE(fs::create_directory(dir));
    const auto board = dir / "power.kicad_pcb";
    REQUIRE((std::ofstream(board) << res.final_pcb_text).good());
    const auto report = dir / "report.json";
    REQUIRE(krtest::run_cmd_quiet("kicad-cli pcb drc --refill-zones --save-board --severity-error "
        "--exit-code-violations --format json -o \"" + report.string() + "\" \"" + board.string() + "\"") == 0);
    std::ifstream in(board);
    const auto pcb = read_kicad_pcb(std::string{std::istreambuf_iterator<char>(in), {}});
    REQUIRE(pcb.zones.size() == 1);
    CHECK_FALSE(pcb.zones[0].filled_polygons.empty());
    for (const auto& spec : opt.net_currents) {
        const auto segments = pcb.segments_on_net(spec.net);
        REQUIRE_FALSE(segments.empty());
        for (const auto* seg : segments) {
            const auto cap = ampacity_for_layer_a(seg->width_um, pcb.stackup, seg->layer, true);
            REQUIRE(cap.resolved);
            CHECK(cap.current_a >= spec.current_a);
        }
    }
    fs::remove_all(dir);
}

namespace {
std::string role_board(double cap_x, double angle = 0, bool reverse = false, double left = 10) {
    TestPartDecl ic;
    ic.ref = "U1";
    ic.value = "IC";
    ic.footprint = "IC";
    ic.x_mm = left;
    ic.locked = true;
    ic.crtyd_hy_mm = 3;
    auto second = ic;
    second.ref = "U2";
    second.x_mm = 40;
    second.uuid_num = 2;
    TestPartDecl cap;
    cap.ref = "C1";
    cap.value = "100nF";
    cap.footprint = "Cap";
    cap.uuid_num = 3;
    cap.x_mm = cap_x;
    cap.angle_deg = angle;
    std::vector<TestPartDecl> parts{ic, second, cap};
    if (reverse) std::reverse(parts.begin(), parts.end());
    auto board = make_kicad_board(52, 25, {{1, "+5V_PWR"}, {2, "GND"}, {3, "unused"}}, parts);
    // The IC classifier needs four copper pins.
    for (int i : {1, 2}) {
        const auto end = board.find("\n\t)\n", board.find(make_uuid(i * 10 + 6)));
        board.insert(end, "\n\t\t(pad \"3\" smd rect (at -1.6 2) (size 1 1) (layers \"F.Cu\") (uuid \"" +
                         make_uuid(i * 10 + 7) + "\"))\n\t\t(pad \"4\" smd rect (at 1.6 2) (size 1 1) "
                         "(layers \"F.Cu\") (uuid \"" + make_uuid(i * 10 + 8) + "\"))");
    }
    return board;
}
}  // namespace

TEST_CASE("Reference placement fixes the denominator across revisions and weight trials", "[855]") {
    const auto a = read_kicad_pcb(role_board(18));
    const auto b = read_kicad_pcb(role_board(32, 0, true));
    const auto scores = compare_placements(a, b, {}, false);
    CHECK(scores.roles.denominator == 1);
    CHECK(scores.roles.fixed_role_delta == 14000000);
    CHECK(scores.roles.free_role_delta == 0);
    CHECK(scores.candidate.fixed.lower_bound == 60000000 * PlacementAB::weight_scale);
    CHECK(scores.candidate.fixed.achieved_hpwl == scores.candidate.fixed.lower_bound);
    const auto rotated = read_kicad_pcb(role_board(32, 90));
    for (const auto mode : {NetWeightTrial::Mode::Equal, NetWeightTrial::Mode::Half, NetWeightTrial::Mode::Double}) {
        const auto result = compare_placements(a, rotated, {}, true, NetWeightTrial{mode, RegionNetRole::GroundRail}, 4);
        CHECK(result.roles.denominator == 1);
        CHECK(result.candidate.fixed.weights_used == result.reference.fixed.weights_used);
        CHECK(result.candidate.any.lower_bound <= result.candidate.fixed.lower_bound);
        CHECK(result.candidate.fixed.lower_bound <= result.candidate.fixed.achieved_hpwl);
    }
    const auto reject = [&](const std::string& text) {
        CHECK_THROWS_AS(compare_placements(a, read_kicad_pcb(text), {}), std::invalid_argument);
    };
    reject(role_board(32, 0, false, 11));
    reject(role_board(32, 45));
    reject(role_board(10));
    for (auto token : {"(end 52 25)", "(end 2.6 3)", "(pad \"1\"", "(net 1 \"+5V_PWR\")"}) {
        auto changed = role_board(32);
        const auto at = changed.rfind(token);
        REQUIRE(at != std::string::npos);
        changed.replace(at, std::string(token).size(),
                        token[1] == 'p' ? "(pad \"9\"" : token[1] == 'n' ? "(net 2 \"GND\")" : "(end 3 3)");
        reject(changed);
    }
}

TEST_CASE("Reference placement rejects invalid command combinations", "[855]") {
    std::ostringstream out, err;
    CHECK(run_cli({"--roles-from"}, out, err) == kExitUsage);
    CHECK(run_cli({"--roles-from", "a.kicad_pcb"}, out, err) == kExitUsage);
    CHECK(run_cli({"--roles-from", "a.kicad_pcb", "--pcb-in", "b.kicad_pcb", "--place-only"}, out, err) == kExitUsage);
    CHECK(run_cli({"--roles-from", "a.kicad_pcb", "--pcb-in", "missing.kicad_pcb"}, out, err) == kExitError);
    CHECK(out.str().empty());
}

TEST_CASE("KiCad checks both placements and the comparison repeats byte for byte", "[855][live]") {
    if (!krtest::require_live_kicad() && krtest::find_kicad_cli().empty()) SKIP("KiCad is unavailable");
    namespace fs = std::filesystem;
    const auto text = role_board(18);
    const auto dir = fs::temp_directory_path() / ("kr-roles-" + std::to_string(reinterpret_cast<std::uintptr_t>(&text)));
    REQUIRE(fs::create_directory(dir));
    struct Cleanup {
        fs::path path;
        ~Cleanup() { std::error_code ec; fs::remove_all(path, ec); }
    } cleanup{dir};
    const auto a = dir / "a.kicad_pcb", b = dir / "b.kicad_pcb";
    REQUIRE((std::ofstream(a) << text).good());
    for (const auto& revision : {role_board(32), role_board(30, 90, true)}) {
        REQUIRE((std::ofstream(b) << revision).good());
        std::string expected;
        for (int threads : {1, 1, 1, 4}) {
            std::ostringstream out, err;
            const int status = run_cli({"--roles-from", a.string(), "--pcb-in", b.string(),
                                        "--threads", std::to_string(threads)}, out, err);
            INFO(err.str());
            INFO(out.str());
            REQUIRE(status == kExitOk);
            CHECK_THAT(out.str(), ContainsSubstring("\"new_violations\":0"));
            CHECK_THAT(out.str(), ContainsSubstring("\"denominator\":1"));
            CHECK_THAT(out.str(), ContainsSubstring("\"gap\":{\"numerator\":"));
            if (expected.empty()) expected = out.str();
            CHECK(out.str() == expected);
        }
    }
    // Put the same ground track on both boards. It touches the supply pad
    // only after the capacitor moves. No courtyard changes.
    auto track = [](std::string board) {
        board.insert(board.rfind(')'), "(segment (start 30.4 9) (end 30.4 11) (width 0.3) "
                                       "(layer \"F.Cu\") (net 2) (uuid \"" + make_uuid(999) + "\"))\n");
        return board;
    };
    REQUIRE((std::ofstream(a) << track(text)).good());
    REQUIRE((std::ofstream(b) << track(role_board(32))).good());
    std::ostringstream out, err;
    const std::vector<std::string> args{"--pcb-in", b.string(), "--roles-from", a.string(), "--place-weights", "equal"};
    const auto status = run_cli(args, out, err);
    INFO(err.str());
    INFO(out.str());
    CHECK(status == kExitDrcFailed);
    CHECK(out.str().find("\"new_violations\":0") == std::string::npos);
    REQUIRE((std::ofstream(dir / "b.kicad_pro") << "{}").good());
    CHECK(run_cli(args, out, err) == kExitError);
    CHECK_THAT(err.str(), ContainsSubstring("rule revision changed"));
}

TEST_CASE("Role comparison leaves default placement and report bytes unchanged", "[855]") {
    const auto board = read_kicad_pcb(role_board(18));
    PlaceRouteLoopOptions options;
    options.placement_mode = PlacementMode::All;
    options.threads = 1;
    const auto first = run_place_only(board, options);
    INFO(first.error);
    REQUIRE(first.ok);
    const auto candidate = read_kicad_pcb(first.placed_pcb_text);
    const auto comparison = compare_placements(board, candidate, {});
    CHECK(comparison.roles.denominator == 1);
    options.threads = 4;
    const auto again = run_place_only(board, options);
    REQUIRE(again.ok);
    CHECK(again.placed_pcb_text == first.placed_pcb_text);
    CHECK(again.placer.report.to_json() == first.placer.report.to_json());
}

TEST_CASE("Integer HPWL bounds hold on the KRT boards and installed demos", "[855][placement]") {
    namespace fs = std::filesystem;
    std::set<fs::path> paths;
    for (const auto& file : fs::directory_iterator(fs::path(KR_SOURCE_DIR) / "bench/corpus/krt"))
        if (file.path().extension() == ".kicad_pcb") paths.insert(file.path());
    REQUIRE(paths.size() == 21);
    for (const char* root : {"/usr/share/kicad/demos", "/usr/local/share/kicad/demos",
                             "C:/Program Files/KiCad/10.0/share/kicad/demos",
                             "/Applications/KiCad/KiCad.app/Contents/SharedSupport/demos"}) {
        if (!fs::is_directory(root)) continue;
        for (const char* file : {"ecc83/ecc83-pp", "stickhub/StickHub", "interf_u/interf_u",
                                "pic_programmer/pic_programmer", "multichannel/multichannel_mixer",
                                "complex_hierarchy/complex_hierarchy", "video/video",
                                "kit-dev-coldfire-xilinx_5213/kit-dev-coldfire-xilinx_5213"}) {
            const auto path = fs::path(root) / (std::string(file) + ".kicad_pcb");
            if (fs::exists(path)) paths.insert(path);
        }
        break;
    }
    for (const auto& path : paths) {
        CAPTURE(path);
        const auto pcb = read_kicad_pcb_file(path.string());
        PlacementSnapshot snapshot;
        // Start each local frame at its actual angle. Fix extra terminals
        // to exercise nonzero bounds even on boards without locked parts.
        std::size_t index = 0;
        for (const auto& fp : pcb.footprints) {
            auto& part = snapshot.parts[std::to_string(++index)];
            part.pose.origin = {std::llround(fp.position_um.x * 1000), std::llround(fp.position_um.y * 1000)};
            part.locked = fp.locked || index % 5 == 1;
            for (const auto& pad : fp.pads) {
                if (pad.net_name.empty() || pad.copper_layers.empty()) continue;
                const auto x = std::llround(pad.position_um.x * 1000) - part.pose.origin.x;
                const auto y = std::llround(pad.position_um.y * 1000) - part.pose.origin.y;
                part.pins[std::to_string(part.pins.size())] = {pad.net_name, {x, y}};
                snapshot.weights[pad.net_name] = 1 + static_cast<PlacementNm>(pad.net_name.size() % 5);
            }
        }
        const auto fixed = placement_lower_bound(snapshot, RotationModel::Fixed);
        const auto any = placement_lower_bound(snapshot, RotationModel::Any);
        if (path.filename() == "qfn_underpad_coupling.kicad_pcb") {
            // Each signal ends at one pad. The foreign track has no terminal.
            CHECK(fixed.unconstrained);
            CHECK(fixed.achieved_hpwl == 0);
            CHECK_FALSE(any.gap);
        } else {
            CHECK_FALSE(fixed.unconstrained);
        }
        CHECK(any.lower_bound <= fixed.lower_bound);
        CHECK(fixed.lower_bound <= placement_hpwl(snapshot));
    }
}

namespace {
constexpr auto closure_box = KR_SOURCE_DIR "/tests/fixtures/closure-box.kicad_pcb";
constexpr auto room_first = R"({"Shift":[1,0],"Rotate":[1,0],"Swap":[1,0],"Flip":[1,0]})";
}

TEST_CASE("Footprint keepouts follow translations, rotations and side changes", "[856]") {
    const auto pcb = read_kicad_pcb_file(closure_box);
    auto move = [&](double angle, PlacementSide side) {
        PlacementMove m{"R1", {}, 12000, 8000, angle, side};
        const auto result = apply_placement_moves_to_pcb_text(pcb.raw_text, {m});
        REQUIRE(result.ok);
        auto layout = extract_placement_board(read_kicad_pcb(result.pcb_text));
        REQUIRE(layout.keepouts.size() == 2);
        CHECK(layout.keepouts[1].bbox_um.x0 == Approx(8650));
        CHECK(layout.keepouts[0].owner_index == 2);
        CHECK(layout.keepouts[0].applies_to_side(side));
        return layout.keepouts[0].outline_um.at(0);
    };
    auto point = move(0, PlacementSide::Front);
    CHECK(point.x == Approx(13650));
    CHECK(point.y == Approx(8150));
    point = move(90, PlacementSide::Front);
    CHECK(point.x == Approx(12150));
    CHECK(point.y == Approx(6350));
    point = move(90, PlacementSide::Back);
    CHECK(point.x == Approx(11850));
    CHECK(point.y == Approx(6350));
    auto owned = pcb.raw_text;
    owned.replace(owned.find("footprints allowed"), 18, "footprints not_allowed");
    const auto input = read_kicad_pcb(owned);
    auto model = build_placer_board_from_placement(extract_placement_board(input), input, nullptr);
    CHECK(check_placement_legality(extract_placement_board(input)).legal);
    CHECK(model.keepouts.empty());
    CHECK(model.parts.at(0).local_keepouts_um.size() == 1);
}

TEST_CASE("Placement search checks CLI dependencies and distances", "[856]") {
    std::ostringstream out, err;
    auto cli = [&](std::vector<std::string> args) {
        return run_cli(args, out, err);
    };
    CHECK(cli({"--place-closure"}) == kExitUsage);
    CHECK(cli({"--place", "all", "--place-closure", "--place-only"}) == kExitUsage);
    CHECK(cli({"--place", "all", "--decap-standoff-mm", "2", "--decap-hold-mm", "1"}) == kExitUsage);
    CHECK(cli({"--decap-hold-mm", "-1"}) == kExitUsage);
    CHECK(cli({"--closure-prior"}) == kExitUsage);
    CHECK(cli({"--closure-prior", "prior.json"}) == kExitUsage);
    CHECK(cli({"--place", "all", "--place-closure", "--pcb-in", closure_box,
               "--closure-prior", closure_box}) == kExitUsage);
    CHECK(cli({"--place", "all", "--place-only", "--pcb-in", closure_box,
               "--decap-hold-mm", "2.5", "--decap-standoff-mm", "0.5"}) == kExitOk);
}

TEST_CASE("The hinge follows a live IC during legal refinement", "[856]") {
    auto pcb = read_kicad_pcb(role_board(18));
    PlaceRouteLoopOptions options;
    options.placement_mode = PlacementMode::All;
    options.decap_limits = DecapLimits{4000000, 1000000};
    auto result = run_place_only(pcb, options);
    INFO(result.error);
    REQUIRE(result.ok);
    auto& board = result.placer.board;
    board.parts.front().allowed_rotations_deg = {0, 90, 180, 270};
    auto model = closure_snapshot(board);
    auto facts = discover_functional_regions(build_infer_board_from_kicad_pcb(pcb, nullptr)).decoupling_facts;
    auto plan = assign_decoupling_capacitors(board, facts, {}, {}, 0);
    auto rules = dynamic_hinges(model, facts, plan, *options.decap_limits);
    REQUIRE(rules.size() == 1);
    CHECK_THROWS_AS(refine_decaps(board, model, rules, 0, [] { return true; }), std::invalid_argument);
    const auto& rule = rules.front();
    auto old = evaluate_decap_hinge(model, rule);
    CHECK(old.standoff_met);
    auto& ic = model.parts.at(old.parent.supply.ref);
    ic.pose.origin.x += 60000000;
    auto next = evaluate_decap_hinge(model, rule);
    CHECK(next.parent != old.parent);
    plan.rules.at(0).source = "part_rule";
    const auto bound = dynamic_hinges(model, facts, plan, *options.decap_limits);
    REQUIRE(bound.at(0).binding);
    for (auto& [ref, part] : model.parts) part.locked = true;
    rules.front().hold_nm = rules.front().standoff_nm = 100000000;
    CHECK_THROWS_AS(refine_decaps(board, model, rules, 250000, [] { return true; }), std::invalid_argument);
}

TEST_CASE("Room releases a blocked pin with the same route budget at one and four threads", "[856][live]") {
    if (!krtest::require_live_kicad() && krtest::find_kicad_cli().empty()) SKIP("KiCad is unavailable");
    auto pcb = read_kicad_pcb_file(closure_box);
    PlaceRouteLoopOptions opt;
    opt.placement_mode = PlacementMode::All;
    opt.place_designators = false;
    opt.max_rounds = 1;
    opt.threads = 1;
    opt.router_options.max_iterations = 1;
    // Use the same iteration limit at both thread counts. An expansion
    // limit is valid only for the single-thread comparisons below.
    // Two ordinary attempts and two closure attempts (incumbent and Room).
    const auto control = run_place_route_verify_loop(pcb, opt);
    REQUIRE(control.final_route_result.connections == 1);
    REQUIRE(control.final_route_result.connections_routed == 0);
    opt.threads = 4;
    CHECK(run_place_route_verify_loop(pcb, opt).final_pcb_text == control.final_pcb_text);
    auto& search = opt.closure.emplace();
    search.max_trials = 1;
    search.prior = parse_closure_prior(room_first);
    const auto closed = run_place_route_verify_loop(pcb, opt);
    REQUIRE_FALSE(closed.notes.empty());
    CHECK_THAT(closed.notes.back(), ContainsSubstring("Room, trials 1, KiCad opens 0"));
    CHECK(closed.rounds.back().placement_violations == 0);
    verify_all_nets_clean_and_connected(closed, opt);
    opt.threads = 1;
    const auto again = run_place_route_verify_loop(pcb, opt);
    CHECK(again.final_pcb_text == closed.final_pcb_text);
    CHECK(format_place_route_loop_json(again) == format_place_route_loop_json(closed));
    search.prior = {};
    const auto rejected = run_place_route_verify_loop(pcb, opt);
    CHECK(rejected.final_pcb_text == control.final_pcb_text);
    opt.max_rounds = 2;
    CHECK_THROWS_AS(run_place_route_verify_loop(pcb, opt), std::invalid_argument);
}

TEST_CASE("Closure keeps the routed net and closes two incomplete placements", "[856][live]") {
    if (!krtest::require_live_kicad() && krtest::find_kicad_cli().empty()) SKIP("KiCad is unavailable");
    for (const auto* file : {"closure-link.kicad_pcb", "closure-dual.kicad_pcb"}) {
        CAPTURE(file);
        const auto path = std::filesystem::path(KR_SOURCE_DIR) / "tests/fixtures" / file;
        const auto pcb = read_kicad_pcb_file(path.string());
        PlaceRouteLoopOptions opt;
        opt.placement_mode = PlacementMode::All;
        opt.place_designators = false;
        opt.max_rounds = 1;
        opt.router_options.max_iterations = 1;
        opt.router_options.max_expansions = 100000;
        opt.threads = 1;
        const auto first = run_place_route_verify_loop(pcb, opt);
        const auto& before = first.final_route_result;
        REQUIRE(before.connections - before.connections_routed == 1);
        CHECK(before.expansions <= 100000);
        const auto second = run_place_route_verify_loop(pcb, opt);
        CHECK(second.final_pcb_text == first.final_pcb_text);
        opt.closure.emplace().max_trials = 1;
        const auto after = run_place_route_verify_loop(pcb, opt);
        REQUIRE_FALSE(after.notes.empty());
        CHECK_THAT(after.notes.back(), ContainsSubstring("Shift, trials 1, KiCad opens 0"));
        CHECK(after.rounds.back().placement_violations == 0);
        CHECK(after.final_route_result.connections == before.connections);
        CHECK(after.final_route_result.expansions <= 100000);
        verify_all_nets_clean_and_connected(after, opt);
    }
}

TEST_CASE("KiCad vetoes a connected trial with a pad in an exclusion zone", "[856][live]") {
    if (!krtest::require_live_kicad() && krtest::find_kicad_cli().empty()) SKIP("KiCad is unavailable");
    auto text = read_kicad_pcb_file(KR_SOURCE_DIR "/tests/fixtures/closure-link.kicad_pcb").raw_text;
    // The first Shift closes DATA but puts the edge of R1 in this pad-only
    // exclusion. The CPU route check alone cannot see that violation.
    text.insert(text.rfind(')'), R"(
        (zone (layer "F.Cu") (hatch edge 0.5) (connect_pads (clearance 0)) (min_thickness 0.25)
          (keepout (tracks allowed) (vias allowed) (pads not_allowed) (copperpour allowed) (footprints allowed))
          (polygon (pts (xy 16.55 8.4) (xy 16.75 8.4) (xy 16.75 8.6) (xy 16.55 8.6))))
    )");
    const auto pcb = read_kicad_pcb(text);
    PlaceRouteLoopOptions opt;
    opt.placement_mode = PlacementMode::All;
    opt.place_designators = false;
    opt.threads = 1;
    opt.max_rounds = 1;
    opt.router_options.max_iterations = 1;
    const auto control = run_place_route_verify_loop(pcb, opt);
    opt.closure.emplace().max_trials = 1;
    opt.decap_limits = DecapLimits{4000000, 0};
    const auto checked = run_place_route_verify_loop(pcb, opt);
    REQUIRE_FALSE(checked.notes.empty());
    CHECK_THAT(checked.notes.back(), ContainsSubstring("trials 1, KiCad opens 1"));
    CHECK(checked.final_pcb_text == control.final_pcb_text);
    CHECK(checked.final_route_result.connections_routed == 0);
    CHECK(checked.rounds.back().expansions == control.rounds.back().expansions);
}

TEST_CASE("The native route verifier retains the dynamic decoupling pin functions", "[856][live]") {
    if (!krtest::require_live_kicad() && krtest::find_kicad_cli().empty()) SKIP("KiCad is unavailable");
    auto pcb = read_kicad_pcb(role_board(18));
    PlaceRouteLoopOptions opt;
    opt.placement_mode = PlacementMode::All;
    opt.threads = opt.max_rounds = 1;
    opt.place_designators = false;
    opt.decap_limits = DecapLimits{4000000, 0};
    opt.closure.emplace().max_trials = 0;
    const auto checked = run_place_route_verify_loop(pcb, opt);
    REQUIRE_FALSE(checked.notes.empty());
    CHECK_THAT(checked.notes.back(), ContainsSubstring("trials 0"));
}

TEST_CASE("KiCad reads the flipped footprint zone and the transformed inner ring", "[856][live]") {
    if (!krtest::require_live_kicad() && krtest::find_kicad_cli().empty()) SKIP("KiCad is unavailable");
    auto text = read_kicad_pcb_file(closure_box).raw_text;
    for (const auto* name : {"U1", "U2"}) {
        auto pos = text.find("(net \"SIG\")", text.find(name));
        REQUIRE(pos != std::string::npos);
        text.replace(pos, 11, "(net \"\")");
    }
    auto end = text.find("(xy 8.65 6.85)))");
    REQUIRE(end != std::string::npos);
    text.insert(end + std::string("(xy 8.65 6.85)))").size(),
                " (polygon (pts (xy 8.9 6.4) (xy 8.9 6.6) (xy 9.1 6.6) (xy 9.1 6.4)))");
    PlacementMove move{"R1", {}, 12000, 8000, 90, PlacementSide::Back};
    const auto moved = apply_placement_moves_to_pcb_text(text, {move});
    REQUIRE(moved.ok);
    const auto placement = extract_placement_board(read_kicad_pcb(moved.pcb_text));
    REQUIRE(placement.keepouts.front().cutouts_um.size() == 1);
    CHECK(placement.keepouts.front().cutouts_um.front().front().x == Approx(11600));
    CHECK(placement.keepouts.front().cutouts_um.front().front().y == Approx(6100));
    krtest::check_kicad_drc("kr-856-flip", moved.pcb_text);
}
