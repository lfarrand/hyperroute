// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "kr/audit_report.hpp"
#include "kr/cli.hpp"
#include "kr/kicad_pcb.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

struct CliRun {
    int code = -1;
    std::string out;
    std::string err;
};

CliRun run_cli_capture(std::vector<std::string> args) {
    std::ostringstream o, e;
    const int c = run_cli(args, o, e);
    return {c, o.str(), e.str()};
}

struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& tag) {
        path = fs::temp_directory_path() /
               ("kr_audit_" + tag + "_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string write(const std::string& name, const std::string& content) const {
        const fs::path p = path / name;
        std::ofstream f(p, std::ios::binary);
        f.write(content.data(), static_cast<std::streamsize>(content.size()));
        return p.string();
    }
    std::string at(const std::string& name) const { return (path / name).string(); }
};

std::string read_text(const std::string& p) {
    std::ifstream f(fs::path(p), std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), {});
}

// Synthetic 4-layer KiCad 8/9/10 board with complete stackup, IC decoupling rails,
// a mounting hole, routed tracks/vias, and optional orphan stub + dangling via.
// When `connect_power_rails` is true, +3V3 and GND are also routed so every multi-pad net is connected.
std::string make_synthetic_audit_pcb(bool include_stub_and_dangling_via = true,
                                     bool include_roundrect_pad = false,
                                     double npth_drill_mm = 3.2,
                                     bool include_far_cap = true,
                                     bool connect_power_rails = true) {
    std::ostringstream o;
    o << "(kicad_pcb\n"
      << "\t(version 20240108)\n"
      << "\t(generator \"pcbnew\")\n"
      << "\t(generator_version \"8.0\")\n"
      << "\t(general (thickness 1.6))\n"
      << "\t(layers\n"
      << "\t\t(0 \"F.Cu\" signal)\n"
      << "\t\t(1 \"In1.Cu\" power)\n"
      << "\t\t(2 \"In2.Cu\" power)\n"
      << "\t\t(31 \"B.Cu\" signal)\n"
      << "\t\t(44 \"Edge.Cuts\" user)\n"
      << "\t)\n"
      << "\t(setup\n"
      << "\t\t(stackup\n"
      << "\t\t\t(layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n"
      << "\t\t\t(layer \"dielectric 1\" (type \"prepreg\") (thickness 0.2) (material \"FR4\") (epsilon_r 4.4))\n"
      << "\t\t\t(layer \"In1.Cu\" (type \"copper\") (thickness 0.035))\n"
      << "\t\t\t(layer \"dielectric 2\" (type \"core\") (thickness 1.0) (material \"FR4\") (epsilon_r 4.4))\n"
      << "\t\t\t(layer \"In2.Cu\" (type \"copper\") (thickness 0.035))\n"
      << "\t\t\t(layer \"dielectric 3\" (type \"prepreg\") (thickness 0.2) (material \"FR4\") (epsilon_r 4.4))\n"
      << "\t\t\t(layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n"
      << "\t\t)\n"
      << "\t)\n"
      << "\t(net 0 \"\")\n"
      << "\t(net 1 \"GND\")\n"
      << "\t(net 2 \"+3V3\")\n"
      << "\t(net 3 \"+1V8\")\n"
      << "\t(net 4 \"SIG_A\")\n"
      << "\t(gr_rect (start 0 0) (end 50 40) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))\n"
      // Active IC U1 (4 pads: +3V3 at (10,10), +1V8 at (10,13), GND at (13,10), SIG_A at (13,13))
      << "\t(footprint \"Test:IC4\"\n"
      << "\t\t(layer \"F.Cu\")\n"
      << "\t\t(at 10 10)\n"
      << "\t\t(property \"Reference\" \"U1\")\n"
      << "\t\t(property \"Value\" \"MCU\")\n"
      << "\t\t(pad \"1\" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net 2 \"+3V3\") (uuid \"11111111-1111-4111-8111-111111111101\"))\n"
      << "\t\t(pad \"2\" thru_hole circle (at 0 3) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net 3 \"+1V8\") (uuid \"11111111-1111-4111-8111-111111111102\"))\n"
      << "\t\t(pad \"3\" thru_hole circle (at 3 0) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net 1 \"GND\") (uuid \"11111111-1111-4111-8111-111111111103\"))\n"
      << "\t\t(pad \"4\" " << (include_roundrect_pad ? "smd roundrect" : "thru_hole circle")
      << " (at 3 3) (size 1.6 1.6) " << (include_roundrect_pad ? "(layers \"F.Cu\")" : "(drill 0.8) (layers \"*.Cu\")")
      << " (net 4 \"SIG_A\") (uuid \"11111111-1111-4111-8111-111111111104\"))\n"
      << "\t)\n"
      // Resistor R1 on SIG_A (25,13) and GND (25,17)
      << "\t(footprint \"Test:R2\"\n"
      << "\t\t(layer \"F.Cu\")\n"
      << "\t\t(at 25 13)\n"
      << "\t\t(property \"Reference\" \"R1\")\n"
      << "\t\t(property \"Value\" \"10k\")\n"
      << "\t\t(pad \"1\" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net 4 \"SIG_A\") (uuid \"22222222-2222-4222-8222-222222222201\"))\n"
      << "\t\t(pad \"2\" thru_hole circle (at 0 4) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net 1 \"GND\") (uuid \"22222222-2222-4222-8222-222222222202\"))\n"
      << "\t)\n";

    if (include_far_cap) {
        // Distant decoupling cap C1 for +3V3 (>10mm away from U1 pin 1 at (10,10))
        o << "\t(footprint \"Test:C2\"\n"
          << "\t\t(layer \"F.Cu\")\n"
          << "\t\t(at 32 10)\n"
          << "\t\t(property \"Reference\" \"C1\")\n"
          << "\t\t(property \"Value\" \"100nF\")\n"
          << "\t\t(pad \"1\" thru_hole circle (at 0 0) (size 1.4 1.4) (drill 0.7) (layers \"*.Cu\") (net 2 \"+3V3\") (uuid \"33333333-3333-4333-8333-333333333301\"))\n"
          << "\t\t(pad \"2\" thru_hole circle (at 0 3) (size 1.4 1.4) (drill 0.7) (layers \"*.Cu\") (net 1 \"GND\") (uuid \"33333333-3333-4333-8333-333333333302\"))\n"
          << "\t)\n";
    }

    // Mounting hole H1 with configurable drill diameter
    o << "\t(footprint \"Test:MH\"\n"
      << "\t\t(layer \"F.Cu\")\n"
      << "\t\t(at 45 35)\n"
      << "\t\t(property \"Reference\" \"H1\")\n"
      << "\t\t(property \"Value\" \"M3\")\n"
      << "\t\t(pad \"\" np_thru_hole circle (at 0 0) (size " << npth_drill_mm << " " << npth_drill_mm
      << ") (drill " << npth_drill_mm << ") (layers \"*.Cu\" \"*.Mask\") (uuid \"44444444-4444-4444-8444-444444444401\"))\n"
      << "\t)\n"
      // Connected route on SIG_A from U1:4 (13, 13) -> via (19, 13) -> R1:1 (25, 13)
      << "\t(segment (start 13 13) (end 19 13) (width 0.25) (layer \"F.Cu\") (net 4) (uuid \"55555555-5555-4555-8555-555555555501\"))\n"
      << "\t(via (at 19 13) (size 0.8) (drill 0.4) (layers \"F.Cu\" \"B.Cu\") (net 4) (uuid \"55555555-5555-4555-8555-555555555502\"))\n"
      << "\t(segment (start 19 13) (end 25 13) (width 0.25) (layer \"B.Cu\") (net 4) (uuid \"55555555-5555-4555-8555-555555555503\"))\n";

    if (connect_power_rails) {
        // Connect GND pads across the split on In1.Cu via a B.Cu bridge, and connect +3V3 on F.Cu
        o << "\t(segment (start 13 10) (end 25 17) (width 0.3) (layer \"B.Cu\") (net 1) (uuid \"55555555-5555-4555-8555-555555555510\"))\n";
        if (include_far_cap) {
            o << "\t(segment (start 25 17) (end 32 13) (width 0.3) (layer \"B.Cu\") (net 1) (uuid \"55555555-5555-4555-8555-555555555511\"))\n"
              << "\t(segment (start 10 10) (end 10 6) (width 0.3) (layer \"F.Cu\") (net 2) (uuid \"55555555-5555-4555-8555-555555555512\"))\n"
              << "\t(segment (start 10 6) (end 32 6) (width 0.3) (layer \"F.Cu\") (net 2) (uuid \"55555555-5555-4555-8555-555555555513\"))\n"
              << "\t(segment (start 32 6) (end 32 10) (width 0.3) (layer \"F.Cu\") (net 2) (uuid \"55555555-5555-4555-8555-555555555514\"))\n";
        }
    }

    if (include_stub_and_dangling_via) {
        // Orphan stub branching off SIG_A at (16, 13) -> (16, 18) and a dangling via on SIG_A at (40, 20)
        o << "\t(segment (start 16 13) (end 16 18) (width 0.25) (layer \"F.Cu\") (net 4) (uuid \"55555555-5555-4555-8555-555555555504\"))\n"
          << "\t(via (at 40 20) (size 0.8) (drill 0.4) (layers \"F.Cu\" \"B.Cu\") (net 4) (uuid \"55555555-5555-4555-8555-555555555505\"))\n";
    }

    // Filled GND plane on In1.Cu with a split void under SIG_A (x in [15..17])
    o << "\t(zone (net 1) (net_name \"GND\") (layer \"In1.Cu\") (uuid \"66666666-6666-4666-8666-666666666601\")\n"
      << "\t\t(polygon (pts (xy 1 1) (xy 15 1) (xy 15 39) (xy 1 39)))\n"
      << "\t\t(filled_polygon (layer \"In1.Cu\") (pts (xy 1 1) (xy 15 1) (xy 15 39) (xy 1 39)))\n"
      << "\t)\n"
      << "\t(zone (net 1) (net_name \"GND\") (layer \"In1.Cu\") (uuid \"66666666-6666-4666-8666-666666666602\")\n"
      << "\t\t(polygon (pts (xy 17 1) (xy 49 1) (xy 49 39) (xy 17 39)))\n"
      << "\t\t(filled_polygon (layer \"In1.Cu\") (pts (xy 17 1) (xy 49 1) (xy 49 39) (xy 17 39)))\n"
      << "\t)\n"
      << ")\n";
    return o.str();
}

std::string make_matching_dsn_and_pcb(std::string& out_pcb,
                                      const std::string& extra_structure = {},
                                      const std::string& wiring = {}) {
    krtest::BoardSpec s;
    s.comps = {{"THT2", "R1", 5000, 5000}, {"THT2", "R2", 15000, 5000}};
    s.nets = {{"A", {"R1-2", "R2-1"}}};
    s.extra_structure = extra_structure;
    s.wiring = wiring;
    std::ostringstream o;
    o << "(kicad_pcb\n"
      << "\t(version 20240108)\n"
      << "\t(generator \"pcbnew\")\n"
      << "\t(layers\n"
      << "\t\t(0 \"F.Cu\" signal)\n"
      << "\t\t(31 \"B.Cu\" signal)\n"
      << "\t\t(44 \"Edge.Cuts\" user)\n"
      << "\t)\n"
      << "\t(net 0 \"\")\n"
      << "\t(net 1 \"A\")\n"
      << "\t(gr_rect (start 0 -10) (end 20 0) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))\n"
      << "\t(footprint \"Test:THT2\"\n"
      << "\t\t(layer \"F.Cu\")\n"
      << "\t\t(at 5 -5)\n"
      << "\t\t(property \"Reference\" \"R1\")\n"
      << "\t\t(pad \"1\" thru_hole circle (at -2.54 0) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net 0 \"\"))\n"
      << "\t\t(pad \"2\" thru_hole circle (at 2.54 0) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net 1 \"A\"))\n"
      << "\t)\n"
      << "\t(footprint \"Test:THT2\"\n"
      << "\t\t(layer \"F.Cu\")\n"
      << "\t\t(at 15 -5)\n"
      << "\t\t(property \"Reference\" \"R2\")\n"
      << "\t\t(pad \"1\" thru_hole circle (at -2.54 0) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net 1 \"A\"))\n"
      << "\t\t(pad \"2\" thru_hole circle (at 2.54 0) (size 1.6 1.6) (drill 0.8) (layers \"*.Cu\") (net 0 \"\"))\n"
      << "\t)\n"
      << ")\n";
    out_pcb = o.str();
    return krtest::make_dsn(s);
}

}  // namespace

TEST_CASE("audit_report: read-only unified audit, strict escalations, and real connectivity verdicts",
          "[audit_report]") {
    SECTION("fully-connected board reports complete-clean with real connection counts") {
        const KiCadPcb pcb = read_kicad_pcb(make_synthetic_audit_pcb(true, false, 4.0, true, true));

        UnifiedAuditOptions opt;
        opt.board_name = "synth_4layer";
        opt.board_audit.impedance_request.target_z0_ohm = 50.0;
        opt.board_audit.impedance_request.target_zdiff_ohm = 100.0;
        SiNetTarget tgt;
        tgt.pattern = "SIG_A";
        tgt.target_ohm = 50.0;
        tgt.tolerance_ohm = 2.0;
        opt.board_audit.si.targets.push_back(tgt);
        opt.fab_drills.max_drill_um = 3000.0;  // triggers on 4.0 mm H1

        const UnifiedAuditResult res = run_unified_board_audit(pcb, nullptr, opt);
        CHECK(res.schema_version == 1);
        CHECK(res.board_name == "synth_4layer");
        CHECK(res.read_only);
        CHECK_FALSE(res.pcb_modified);
        CHECK(res.updated_pcb_text.empty());
        CHECK_FALSE(res.teardrops.has_value());
        CHECK_FALSE(res.hygiene_repair.has_value());
        CHECK(res.gate_history.empty());

        CHECK(res.board_audit.stackup_impedances.size() == 4);
        CHECK(res.board_audit.hygiene.counts.orphan_stubs >= 1);
        CHECK(res.board_audit.hygiene.counts.dangling_vias >= 1);
        CHECK_FALSE(res.fab_drills.passed());
        CHECK(res.fab_drills.violations.size() == 1);
        CHECK_FALSE(res.decoupling.passed());
        CHECK(res.decoupling.uncoupled_rail_findings >= 1);
        CHECK(res.decoupling.distant_decoupling_findings >= 1);
        CHECK(res.board_audit.si.audited_net_count >= 1);

        CHECK(res.verdict.verdict == BoardVerdict::CompleteClean);
        CHECK(res.verdict.exit_code == 0);
        CHECK_THAT(res.verdict.summary, !ContainsSubstring("0/0 connections"));
        std::string reasons_joined;
        for (const auto& r : res.verdict.reasons) reasons_joined += r + ";";
        CHECK_THAT(reasons_joined, ContainsSubstring("fab_drill_violations=1"));
        CHECK_THAT(reasons_joined, ContainsSubstring("decoupling_findings="));
        CHECK_THAT(reasons_joined, ContainsSubstring("hygiene_findings="));

        // Strict fab drills and strict decoupling escalate to DrcFailed (exit 2)
        opt.strict_fab_drills = true;
        opt.strict_decoupling = true;
        const UnifiedAuditResult strict_res = run_unified_board_audit(pcb, nullptr, opt);
        CHECK(strict_res.verdict.verdict == BoardVerdict::DrcFailed);
        CHECK(strict_res.verdict.exit_code == 2);
    }

    // Regression for PR #247 finding #2: standalone disconnected PCB must report Incomplete (exit 1)
    SECTION("disconnected standalone PCB reports incomplete (exit 1) instead of 0/0 complete-clean") {
        const std::string disconnected_pcb =
            "(kicad_pcb\n"
            "\t(version 20240108)\n"
            "\t(layers (0 \"F.Cu\" signal) (31 \"B.Cu\" signal))\n"
            "\t(net 0 \"\")\n"
            "\t(net 1 \"OPEN_NET\")\n"
            "\t(footprint \"T:P\" (layer \"F.Cu\") (at 5 5) (property \"Reference\" \"R1\")\n"
            "\t\t(pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"OPEN_NET\")))\n"
            "\t(footprint \"T:P\" (layer \"F.Cu\") (at 15 5) (property \"Reference\" \"R2\")\n"
            "\t\t(pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"OPEN_NET\")))\n"
            ")\n";
        const KiCadPcb pcb = read_kicad_pcb(disconnected_pcb);
        UnifiedAuditOptions opt;
        opt.board_name = "disconnected";
        const UnifiedAuditResult res = run_unified_board_audit(pcb, nullptr, opt);
        CHECK(res.verdict.verdict == BoardVerdict::Incomplete);
        CHECK(res.verdict.exit_code == 1);
        CHECK_THAT(res.verdict.summary, ContainsSubstring("1 unrouted"));
    }
}

TEST_CASE("audit_report: exact zero-gap contact tolerance, routed arcs, and monotonic 16->17 pad pairs",
          "[audit_report]") {
    // Regression for PR #247 finding #5: 1 um air gap between two 200 um tracks must NOT unite them
    SECTION("1 um air gap between 200 um tracks is graded disconnected; 0 um touch is connected") {
        auto make_gap_pcb = [](double y2_mm) {
            std::ostringstream o;
            o << "(kicad_pcb\n"
              << "\t(version 20240108)\n"
              << "\t(layers (0 \"F.Cu\" signal))\n"
              << "\t(net 0 \"\") (net 1 \"N1\")\n"
              << "\t(footprint \"T:P\" (layer \"F.Cu\") (at 5 5) (property \"Reference\" \"R1\")\n"
              << "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"N1\")))\n"
              << "\t(footprint \"T:P\" (layer \"F.Cu\") (at 15 " << y2_mm << ") (property \"Reference\" \"R2\")\n"
              << "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"N1\")))\n"
              << "\t(segment (start 5 5) (end 12 5) (width 0.2) (layer \"F.Cu\") (net 1))\n"
              << "\t(segment (start 8 " << y2_mm << ") (end 15 " << y2_mm << ") (width 0.2) (layer \"F.Cu\") (net 1))\n"
              << ")\n";
            return o.str();
        };
        // Centerlines 201 um apart -> 1 um air gap between two 200 um tracks -> MUST be disconnected!
        const BoardGrade gap_grade = grade_kicad_pcb(read_kicad_pcb(make_gap_pcb(5.201)));
        CHECK(gap_grade.total_connections == 1);
        CHECK(gap_grade.routed_connections == 0);
        CHECK(gap_grade.unrouted_connections == 1);
        CHECK(gap_grade.connected_pair_ids.empty());

        // Centerlines exactly 200 um apart -> zero gap physical contact -> connected
        const BoardGrade touch_grade = grade_kicad_pcb(read_kicad_pcb(make_gap_pcb(5.200)));
        CHECK(touch_grade.routed_connections == 1);
        CHECK(touch_grade.unrouted_connections == 0);
        CHECK(touch_grade.connected_pair_ids.size() == 1);
    }

    // Regression for PR #247 finding #8: routed copper (arc ...) counts in connectivity and wirelength
    SECTION("routed copper arc connects pads and contributes to total_wirelength_um") {
        // Semicircle arc of radius 5 mm from (10, 10) through (15, 5) to (20, 10) -> length = pi * 5 mm ~= 15707.96 um
        const std::string arc_pcb =
            "(kicad_pcb\n"
            "\t(version 20240108)\n"
            "\t(layers (0 \"F.Cu\" signal))\n"
            "\t(net 0 \"\") (net 1 \"ARC_NET\")\n"
            "\t(footprint \"T:P\" (layer \"F.Cu\") (at 10 10) (property \"Reference\" \"R1\")\n"
            "\t\t(pad \"1\" smd circle (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"ARC_NET\")))\n"
            "\t(footprint \"T:P\" (layer \"F.Cu\") (at 20 10) (property \"Reference\" \"R2\")\n"
            "\t\t(pad \"1\" smd circle (at 0 0) (size 1 1) (layers \"F.Cu\") (net 1 \"ARC_NET\")))\n"
            "\t(arc (start 10 10) (mid 15 5) (end 20 10) (width 0.25) (layer \"F.Cu\") (net 1) (uuid \"arc-1\"))\n"
            ")\n";
        const KiCadPcb pcb = read_kicad_pcb(arc_pcb);
        const BoardGrade g = grade_kicad_pcb(pcb);
        CHECK(g.total_connections == 1);
        CHECK(g.routed_connections == 1);
        CHECK(g.unrouted_connections == 0);
        CHECK(g.total_wirelength_um > 15500.0);
        CHECK(g.total_wirelength_um < 15900.0);

        const UnifiedAuditResult res = run_unified_board_audit(pcb);
        CHECK(res.verdict.verdict == BoardVerdict::CompleteClean);
        CHECK(res.verdict.exit_code == 0);
    }

    // Regression for PR #247 finding #6: strictly monotonic connected_pair_ids across 16 -> 17 pad growth
    SECTION("growing a 16-pad component to 17 pads preserves all 120 baseline pairs and is accepted; splitting is rejected") {
        auto make_n_pad_pcb = [](int n_connected_prefix, bool also_join_last_two) {
            std::ostringstream o;
            o << "(kicad_pcb\n"
              << "\t(version 20240108)\n"
              << "\t(layers (0 \"F.Cu\" signal))\n"
              << "\t(net 0 \"\") (net 1 \"BUS\")\n"
              << "\t(footprint \"T:H18\" (layer \"F.Cu\") (at 0 0) (property \"Reference\" \"J1\")\n";
            for (int i = 0; i < 18; ++i) {
                o << "\t\t(pad \"" << (i + 1) << "\" smd circle (at " << (i * 2)
                  << " 0) (size 0.8 0.8) (layers \"F.Cu\") (net 1 \"BUS\"))\n";
            }
            o << "\t)\n";
            for (int i = 0; i + 1 < n_connected_prefix; ++i) {
                o << "\t(segment (start " << (i * 2) << " 0) (end " << ((i + 1) * 2)
                  << " 0) (width 0.25) (layer \"F.Cu\") (net 1))\n";
            }
            if (also_join_last_two) {
                o << "\t(segment (start 32 0) (end 34 0) (width 0.25) (layer \"F.Cu\") (net 1))\n";
            }
            o << ")\n";
            return o.str();
        };

        KiCadPcb state = read_kicad_pcb(make_n_pad_pcb(16, false));
        auto grade_fn = [](const KiCadPcb& p) { return grade_kicad_pcb(p); };
        const BoardGrade g16 = grade_fn(state);
        CHECK(g16.connected_pair_ids.size() == 120);  // C(16, 2)
        CHECK(g16.unrouted_connections == 2);

        // Grow 16-pad component -> 17-pad component: MUST BE ACCEPTED!
        ImprovementGate gate(GatePolicy{});
        const GateDecisionRecord rec_grow = gate.run_step(
            "grow_16_to_17",
            state,
            [&](KiCadPcb& p) { p = read_kicad_pcb(make_n_pad_pcb(17, false)); },
            grade_fn);
        CHECK(rec_grow.accepted);
        CHECK_FALSE(rec_grow.rolled_back);
        CHECK(rec_grow.after.connected_pair_ids.size() == 136);  // C(17, 2)
        CHECK(rec_grow.after.unrouted_connections == 1);

        // Now break pad 17 off while joining 17<->18? Instead break 16<->17 while joining 17<->18:
        // aggregate unrouted_connections stays 1, but previously connected pairs (1..16 <-> 17) break -> REJECTED!
        const GateDecisionRecord rec_split = gate.run_step(
            "split_17_component",
            state,
            [&](KiCadPcb& p) { p = read_kicad_pcb(make_n_pad_pcb(16, true)); },
            grade_fn);
        CHECK_FALSE(rec_split.accepted);
        CHECK(rec_split.rolled_back);
        CHECK_THAT(rec_split.reason, ContainsSubstring("broke previously connected pair"));
    }
}

TEST_CASE("audit_report: gated hygiene repair acceptance, no-op, refusal, and rollback", "[audit_report]") {
    SECTION("accepts safe orphan-stub and dangling-via cleanup and re-audits winning copper") {
        const KiCadPcb pcb = read_kicad_pcb(make_synthetic_audit_pcb(true, false, 3.0, true, true));
        UnifiedAuditOptions opt;
        opt.board_name = "hygiene_accept";
        opt.apply_hygiene_repairs = true;

        const UnifiedAuditResult res = run_unified_board_audit(pcb, nullptr, opt);
        REQUIRE(res.hygiene_repair.has_value());
        CHECK_FALSE(res.hygiene_repair->refused);
        CHECK(res.hygiene_repair->removed_stub_segments == 1);
        CHECK(res.hygiene_repair->removed_dangling_vias == 1);
        CHECK(res.pcb_modified);
        CHECK_FALSE(res.read_only);
        CHECK_FALSE(res.updated_pcb_text.empty());
        REQUIRE(res.gate_history.size() == 1);
        CHECK(res.gate_history[0].step_name == "hygiene_repair");
        CHECK(res.gate_history[0].accepted);
        CHECK_FALSE(res.gate_history[0].rolled_back);
        CHECK(res.gate_history[0].after.objective_score < res.gate_history[0].before.objective_score);
        CHECK(res.board_audit.hygiene.counts.orphan_stubs == 0);
        CHECK(res.board_audit.hygiene.counts.dangling_vias == 0);
    }

    SECTION("no-op when board has no orphan stubs or dangling vias") {
        const KiCadPcb pcb = read_kicad_pcb(make_synthetic_audit_pcb(false, false, 3.0, true, true));
        UnifiedAuditOptions opt;
        opt.board_name = "hygiene_noop";
        opt.apply_hygiene_repairs = true;

        const UnifiedAuditResult res = run_unified_board_audit(pcb, nullptr, opt);
        CHECK_FALSE(res.pcb_modified);
        CHECK(res.updated_pcb_text.empty());
        REQUIRE(res.gate_history.size() == 1);
        CHECK_THAT(res.gate_history[0].reason, ContainsSubstring("no-op"));
    }

    SECTION("refusal on unsupported pad shape keeps PCB unmodified") {
        const KiCadPcb pcb = read_kicad_pcb(make_synthetic_audit_pcb(true, true, 3.0, true, true));
        UnifiedAuditOptions opt;
        opt.board_name = "hygiene_refuse";
        opt.apply_hygiene_repairs = true;

        const UnifiedAuditResult res = run_unified_board_audit(pcb, nullptr, opt);
        REQUIRE(res.hygiene_repair.has_value());
        CHECK(res.hygiene_repair->refused);
        CHECK_FALSE(res.pcb_modified);
        CHECK(res.updated_pcb_text.empty());
        REQUIRE(res.gate_history.size() == 1);
        CHECK_THAT(res.gate_history[0].reason, ContainsSubstring("refused:"));
    }

    SECTION("ImprovementGate rolls back a regressing mutation that breaks connectivity") {
        const std::string raw = make_synthetic_audit_pcb(false, false, 3.0, false, true);
        KiCadPcb state = read_kicad_pcb(raw);
        UnifiedAuditOptions opt;
        opt.strict_fab_drills = true;
        opt.strict_decoupling = true;
        auto grade_fn = [&](const KiCadPcb& p) { return grade_kicad_pcb(p, nullptr, opt); };

        const BoardGrade baseline = grade_fn(state);
        CHECK(baseline.routed_connections >= 1);
        CHECK_FALSE(baseline.connected_pair_ids.empty());
        const std::size_t orig_seg_count = state.segments.size();

        ImprovementGate gate(GatePolicy{});
        const GateDecisionRecord rec = gate.run_step(
            "bad_break_route",
            state,
            [](KiCadPcb& p) { p.segments.clear(); },
            grade_fn);

        CHECK_FALSE(rec.accepted);
        CHECK(rec.rolled_back);
        CHECK(state.segments.size() == orig_seg_count);
    }
}

TEST_CASE("audit_report: gated teardrops, DRU disallow rollback, and clean rollback reporting",
          "[audit_report]") {
    SECTION("combined hygiene + teardrops accepted and idempotent") {
        const KiCadPcb pcb = read_kicad_pcb(make_synthetic_audit_pcb(true, false, 3.0, true, true));

        UnifiedAuditOptions opt;
        opt.board_name = "hygiene_plus_teardrops";
        opt.apply_hygiene_repairs = true;
        opt.apply_teardrops = true;
        opt.board_audit.impedance_request.target_z0_ohm = 50.0;
        opt.board_audit.impedance_request.target_zdiff_ohm = 100.0;

        const UnifiedAuditResult res = run_unified_board_audit(pcb, nullptr, opt);
        REQUIRE(res.hygiene_repair.has_value());
        REQUIRE(res.teardrops.has_value());
        CHECK(res.teardrops->teardrops_generated > 0);
        CHECK(res.pcb_modified);
        CHECK_FALSE(res.read_only);
        CHECK_THAT(res.updated_pcb_text, ContainsSubstring("$teardrop_padvia$"));
        CHECK_THAT(res.updated_pcb_text, ContainsSubstring("(type padvia)"));
        REQUIRE(res.gate_history.size() == 2);
        CHECK(res.gate_history[0].step_name == "hygiene_repair");
        CHECK(res.gate_history[0].accepted);
        CHECK(res.gate_history[1].step_name == "add_teardrops");
        CHECK(res.gate_history[1].accepted);

        // Re-running teardrops on the already-teardropped PCB is idempotent (no-op)
        const KiCadPcb second_pcb = read_kicad_pcb(res.updated_pcb_text);
        UnifiedAuditOptions opt2;
        opt2.board_name = "teardrops_idempotent";
        opt2.apply_teardrops = true;
        const UnifiedAuditResult res2 = run_unified_board_audit(second_pcb, nullptr, opt2);
        REQUIRE(res2.teardrops.has_value());
        CHECK(res2.teardrops->teardrops_generated == 0);
        CHECK_FALSE(res2.pcb_modified);
        REQUIRE(res2.gate_history.size() == 1);
        CHECK_THAT(res2.gate_history[0].reason, ContainsSubstring("no-op"));
    }

    // Regression for PR #247 findings #1 & #9: .kicad_dru disallowing zones causes ImprovementGate
    // to reject & roll back add_teardrops AND omit discarded teardrop counts/UUIDs from res/JSON/HTML!
    SECTION("DRU rule disallowing zones rolls back teardrops and does not publish discarded counts/UUIDs") {
        const KiCadPcb pcb = read_kicad_pcb(make_synthetic_audit_pcb(false, false, 3.0, false, true));

        UnifiedAuditOptions opt;
        opt.board_name = "dru_disallow_zones";
        opt.apply_teardrops = true;
        opt.raw_dru_text =
            "(version 1)\n"
            "(rule \"no_fcu_zones\"\n"
            "  (layer F.Cu)\n"
            "  (constraint disallow zone)\n"
            ")\n";

        const UnifiedAuditResult res = run_unified_board_audit(pcb, nullptr, opt);
        CHECK_FALSE(res.pcb_modified);
        CHECK(res.read_only);
        CHECK(res.updated_pcb_text.empty());
        // Gate rejected and rolled back!
        REQUIRE(res.gate_history.size() == 1);
        CHECK(res.gate_history[0].step_name == "add_teardrops");
        CHECK_FALSE(res.gate_history[0].accepted);
        CHECK(res.gate_history[0].rolled_back);
        CHECK(res.gate_history[0].after.drc_violations > res.gate_history[0].before.drc_violations);
        CHECK_THAT(res.gate_history[0].reason, ContainsSubstring("introduced new DRC violation"));
        // Discarded teardrop counts/UUIDs MUST NOT be published into res, JSON, or HTML!
        CHECK_FALSE(res.teardrops.has_value());
        const std::string json = format_unified_audit_json(res);
        const std::string html = render_unified_audit_html(res);
        CHECK_THAT(json, ContainsSubstring("\"teardrops\": null"));
        CHECK_THAT(json, !ContainsSubstring("\"teardrops_generated\""));
        CHECK_THAT(html, ContainsSubstring("ROLLED BACK"));
        CHECK_THAT(html, ContainsSubstring("No teardrop edits applied."));
    }
}

TEST_CASE("audit_report: JSON escaping, NaN/Inf safety, total-order sorting, and HTML XSS/self-containment",
          "[audit_report]") {
    UnifiedAuditResult res;
    res.board_name = "Board <script>alert('x')</script> & \"quote\"\t\n\r\b\f\x01";
    res.read_only = false;
    res.pcb_modified = true;

    StackupLayerImpedanceSummary s1;
    s1.layer = "F.Cu";
    s1.topology = ImpedanceTopology::Microstrip;
    s1.stackup_ready = true;
    ImpedanceInverseResult inv_se;
    inv_se.ok = true;
    inv_se.equation_id = "Hammerstad-Jensen-1980";
    inv_se.target_ohm = 50.0;
    inv_se.solved_width_um = 300.0;
    inv_se.achieved_ohm = 50.01;
    inv_se.delay_ps_per_mm = 6.12;
    inv_se.epsilon_eff = 3.38;
    s1.single_ended = inv_se;
    ImpedanceInverseResult inv_diff;
    inv_diff.ok = false;
    inv_diff.refusal_reason = "target <out> of range";
    inv_diff.target_ohm = std::numeric_limits<double>::quiet_NaN();
    inv_diff.achieved_ohm = std::numeric_limits<double>::infinity();
    inv_diff.error_ohm = -0.0;
    s1.differential = inv_diff;
    res.board_audit.stackup_impedances.push_back(s1);

    StackupLayerImpedanceSummary s2;
    s2.layer = "B.Cu";
    s2.topology = ImpedanceTopology::Unknown;
    s2.stackup_ready = false;
    s2.refusal_reason = "missing dielectric <er>";
    s2.missing_fields = {"epsilon_r", "dielectric_thickness"};
    res.board_audit.stackup_impedances.push_back(s2);

    res.board_audit.si.check_impedance = CheckStatus::Fail;
    res.board_audit.si.check_reference_planes = CheckStatus::Fail;
    res.board_audit.si.check_return_vias = CheckStatus::Fail;
    res.board_audit.si.impedance_unavailable_reasons = {"reason B", "reason A"};

    ImpedanceDeviationFinding d1;
    d1.net_name = "NET_B<1>";
    d1.layer = "F.Cu";
    d1.width_um = 200.0;
    d1.measured_ohm = 62.5;
    d1.target_ohm = 50.0;
    d1.deviation_ohm = 12.5;
    d1.equation_id = "HJ";
    d1.reason = "too high & narrow";
    ImpedanceDeviationFinding d2 = d1;
    d2.net_name = "NET_A";
    d2.is_differential = true;
    d2.gap_um = 150.0;
    res.board_audit.si.impedance_deviations = {d1, d2};

    ReferencePlaneSplitFinding sp;
    sp.net_name = "CLK<0>";
    sp.signal_layer = "F.Cu";
    sp.reference_layer = "In1.Cu";
    sp.kind = ReferenceSplitKind::PlaneVoid;
    sp.start_um = {1000.0, 2000.0};
    sp.end_um = {3000.0, 2000.0};
    sp.gap_length_um = 2000.0;
    sp.reason = "void";
    res.board_audit.si.reference_splits.push_back(sp);

    ReturnViaFinding rv;
    rv.net_name = "CLK<0>";
    rv.from_layer = "F.Cu";
    rv.to_layer = "B.Cu";
    rv.from_ref_layer = "In1.Cu";
    rv.to_ref_layer = "In2.Cu";
    rv.via_pos_um = {5000.0, 5000.0};
    rv.nearest_return_via_um = 4100.0;
    rv.max_allowed_um = 2500.0;
    rv.reason = "return via too far";
    res.board_audit.si.return_via_findings.push_back(rv);

    HygieneFinding hf;
    hf.kind = HygieneKind::AcuteAcidTrap;
    hf.severity = "warning";
    hf.net_name = "SIG<X>";
    hf.layer = "F.Cu";
    hf.pos_um = {1000.0, 1000.0};
    hf.measured_value = 45.0;
    hf.threshold_value = 89.5;
    hf.reference = "U1:1";
    hf.reason = "acute <90 deg>";
    res.board_audit.hygiene.counts.acute_acid_traps = 1;
    res.board_audit.hygiene.findings.push_back(hf);

    HygieneRepairResult hr;
    hr.refused = true;
    hr.refusal_reason = "arc present";
    res.hygiene_repair = hr;

    FabDrillViolation fv;
    fv.rule_id = "fab-rules.max-drill";
    fv.entity_kind = DrillEntityKind::NpthPad;
    fv.footprint_ref = "H1<bad>";
    fv.pad_number = "1";
    fv.drill_um = 7000.0;
    fv.limit_um = 6300.0;
    fv.message = "drill > max";
    res.fab_drills.total_drills_checked = 1;
    res.fab_drills.violations.push_back(fv);

    DecouplingFinding df;
    df.rule_id = "decoupling-review.net-uncoupled";
    df.ic_ref = "U1";
    df.pin_number = "1";
    df.net_name = "+3V3";
    df.threshold_um = 10000.0;
    df.distance_basis = "none";
    df.message = "uncoupled";
    res.decoupling.findings.push_back(df);

    // Regression for PR #247 finding #7: two skipped junctions identical except clearance & detail
    TeardropPlanResult td;
    td.junctions_evaluated = 3;
    td.teardrops_generated = 1;
    td.pad_teardrops_generated = 1;
    td.skipped_for_clearance = 2;
    GeneratedTeardrop gtd;
    gtd.anchor_kind = TeardropAnchorKind::Pad;
    gtd.footprint_ref = "U1";
    gtd.pad_number = "1";
    gtd.net_name = "+3V3";
    gtd.layer = "F.Cu";
    gtd.zone_uuid = "uuid-1";
    gtd.length_um = 500.0;
    gtd.base_width_um = 800.0;
    td.generated.push_back(gtd);
    SkippedTeardropJunction sk_a;
    sk_a.anchor_kind = TeardropAnchorKind::Pad;
    sk_a.footprint_ref = "U1";
    sk_a.pad_number = "2";
    sk_a.net_name = "SIG";
    sk_a.layer = "B.Cu";
    sk_a.anchor_pos_um = {1000.0, 1000.0};
    sk_a.reason = TeardropSkipReason::ClearanceForeignPad;
    sk_a.required_clearance_um = 210.0;
    sk_a.observed_clearance_um = 120.0;
    sk_a.detail = "detail A <pad>";
    SkippedTeardropJunction sk_b = sk_a;
    sk_b.observed_clearance_um = 150.0;
    sk_b.detail = "detail B <pad>";
    td.skipped = {sk_b, sk_a};
    res.teardrops = td;

    GateDecisionRecord g_acc;
    g_acc.step_name = "hygiene_repair";
    g_acc.accepted = true;
    g_acc.reason = "accepted";
    GateDecisionRecord g_rb;
    g_rb.step_name = "bad_step";
    g_rb.accepted = false;
    g_rb.rolled_back = true;
    g_rb.reason = "rolled back <test>";
    res.gate_history = {g_acc, g_rb};

    res.verdict = classify_board_verdict(BoardVerdictInput{4, 3, 1, 0, 1, false, {}, false});

    const std::string json_ba = format_unified_audit_json(res);
    const std::string html_ba = render_unified_audit_html(res);

    // Reverse skipped input order -> MUST produce byte-identical JSON and HTML!
    res.teardrops->skipped = {sk_a, sk_b};
    CHECK(format_unified_audit_json(res) == json_ba);
    CHECK(render_unified_audit_html(res) == html_ba);
    CHECK(json_ba.find("detail A <pad>") < json_ba.find("detail B <pad>"));

    CHECK_THAT(json_ba, ContainsSubstring("\"schema_version\": 1"));
    CHECK_THAT(json_ba, ContainsSubstring("\\u0001"));
    CHECK_THAT(json_ba, ContainsSubstring("\\t\\n\\r\\b\\f"));
    CHECK_THAT(json_ba, ContainsSubstring("\"target_ohm\":null"));
    CHECK_THAT(json_ba, ContainsSubstring("\"achieved_ohm\":null"));
    CHECK_THAT(json_ba, !ContainsSubstring("nan"));
    CHECK_THAT(json_ba, !ContainsSubstring("inf"));
    CHECK(json_ba.find("\"NET_A\"") < json_ba.find("\"NET_B<1>\""));

    CHECK_THAT(html_ba, ContainsSubstring("<!DOCTYPE html>"));
    CHECK_THAT(html_ba, ContainsSubstring("badge-failed"));
    CHECK_THAT(html_ba, ContainsSubstring("&lt;script&gt;alert(&#39;x&#39;)&lt;/script&gt;"));
    CHECK_THAT(html_ba, ContainsSubstring("&amp; &quot;quote&quot;"));
    CHECK_THAT(html_ba, !ContainsSubstring("<script>"));
    CHECK_THAT(html_ba, !ContainsSubstring("http://"));
    CHECK_THAT(html_ba, !ContainsSubstring("https://"));
    CHECK_THAT(html_ba, ContainsSubstring("ROLLED BACK"));
    CHECK_THAT(html_ba, ContainsSubstring("ACCEPTED"));
    CHECK_THAT(html_ba, ContainsSubstring("Hammerstad-Jensen-1980"));

    res.verdict = classify_board_verdict(BoardVerdictInput{4, 4, 0, 0, 0, false, {}, false});
    CHECK_THAT(render_unified_audit_html(res), ContainsSubstring("badge-clean"));
    res.verdict = classify_board_verdict(BoardVerdictInput{4, 4, 0, 0, 0, true, {"N1"}, false});
    CHECK_THAT(render_unified_audit_html(res), ContainsSubstring("badge-escalated"));
    res.verdict = classify_board_verdict(BoardVerdictInput{4, 3, 1, 0, 0, false, {}, false});
    CHECK_THAT(render_unified_audit_html(res), ContainsSubstring("badge-incomplete"));
}

TEST_CASE("audit_report: CLI validation, companion-file protection, standalone & post-route modes",
          "[audit_report][cli]") {
    TempDir d("cli");
    const std::string pcb_path = d.write("board.kicad_pcb", make_synthetic_audit_pcb(true, false, 4.0, true, true));
    const std::string pro_path = d.write("board.kicad_pro", "{\"board\": {}}");
    const std::string dru_path = d.write("board.kicad_dru", "(version 1)\n");
    const std::string cur_path = d.write("currents.json", "{\"nets\": {}}");

    SECTION("strict CLI argument validation including companion .kicad_pro/.kicad_dru/--currents-file protection") {
        CHECK(run_cli_capture({"--audit-board"}).code == kExitUsage);
        CHECK(run_cli_capture({"--audit-json"}).code == kExitUsage);
        CHECK(run_cli_capture({"--report-html"}).code == kExitUsage);
        CHECK(run_cli_capture({"--add-teardrops", "--pcb-in", pcb_path}).code == kExitUsage);
        CHECK(run_cli_capture({"--repair-hygiene", "--pcb-in", pcb_path}).code == kExitUsage);
        CHECK(run_cli_capture({"--max-drill-mm"}).code == kExitUsage);
        CHECK(run_cli_capture({"--max-drill-mm", "0"}).code == kExitUsage);
        CHECK(run_cli_capture({"--max-drill-mm", "-2.5"}).code == kExitUsage);
        CHECK(run_cli_capture({"--max-drill-mm", "nan"}).code == kExitUsage);
        CHECK(run_cli_capture({"--max-drill-mm", "inf"}).code == kExitUsage);
        CHECK(run_cli_capture({"--pcb-in", d.at("wrong.dsn"), "--audit-board"}).code == kExitUsage);
        CHECK(run_cli_capture({"--pcb-in", pcb_path, "--pcb-out", d.at("out.ses"), "--add-teardrops"}).code == kExitUsage);
        CHECK(run_cli_capture({"--pcb-in", pcb_path, "--pcb-out", pcb_path, "--add-teardrops"}).code == kExitUsage);
        CHECK(run_cli_capture({"--pcb-in", pcb_path, "--audit-json", pcb_path}).code == kExitUsage);
        CHECK(run_cli_capture({"--pcb-in", pcb_path, "--report-html", pcb_path}).code == kExitUsage);
        CHECK(run_cli_capture({"--pcb-in", pcb_path, "--audit-json", d.at("same.out"), "--report-html", d.at("same.out")}).code == kExitUsage);
        CHECK(run_cli_capture({"--pcb-in", pcb_path, "--audit-board", "--output", d.at("x.ses")}).code == kExitUsage);
        CHECK(run_cli_capture({"--pcb-in", d.at("missing.kicad_pcb"), "--audit-board"}).code == kExitError);

        // Regression for PR #247 finding #3: protect companion .kicad_pro, .kicad_dru, and --currents-file
        CHECK(run_cli_capture({"--pcb-in", pcb_path, "--audit-json", pro_path}).code == kExitUsage);
        CHECK(run_cli_capture({"--pcb-in", pcb_path, "--report-html", dru_path}).code == kExitUsage);
        CHECK(run_cli_capture({"--pcb-in", pcb_path, "--currents-file", cur_path, "--audit-json", cur_path}).code == kExitUsage);
        CHECK(run_cli_capture({"--pcb-in", pcb_path, "--currents-file", cur_path, "--report-html", cur_path}).code == kExitUsage);
        CHECK(read_text(pro_path) == "{\"board\": {}}");
        CHECK(read_text(dru_path) == "(version 1)\n");
        CHECK(read_text(cur_path) == "{\"nets\": {}}");
    }

    // Regression for PR #247 finding #10: whole-board SI ref-plane audit checks ordinary single-ended nets in CLI
    SECTION("standalone read-only audit reports single-ended ref-plane split and is byte-identical") {
        const std::string j1 = d.at("a1.json");
        const std::string h1 = d.at("a1.html");
        const std::string j2 = d.at("a2.json");
        const std::string h2 = d.at("a2.html");

        const CliRun r1 = run_cli_capture({"--pcb-in", pcb_path, "--audit-board", "--max-drill-mm", "3.0",
                                           "--audit-json", j1, "--report-html", h1});
        INFO(r1.err);
        CHECK(r1.code == kExitOk);
        CHECK_THAT(r1.out, ContainsSubstring("audit board: verdict=complete-clean"));
        CHECK_THAT(r1.out, ContainsSubstring("fab_drills=1"));
        const std::string j1_text = read_text(j1);
        CHECK_THAT(j1_text, ContainsSubstring("\"net\":\"SIG_A\""));
        CHECK_THAT(j1_text, ContainsSubstring("\"reference_layer\":\"In1.Cu\""));

        const CliRun r2 = run_cli_capture({"--pcb-in", pcb_path, "--audit-board", "--max-drill-mm", "3.0",
                                           "--audit-json", j2, "--report-html", h2});
        CHECK(r2.code == kExitOk);
        CHECK(j1_text == read_text(j2));
        CHECK(read_text(h1) == read_text(h2));
    }

    SECTION("standalone gated hygiene repair + teardrops") {
        const std::string out_pcb = d.at("out.kicad_pcb");
        const std::string out_json = d.at("out.json");
        const std::string out_html = d.at("out.html");
        const CliRun r = run_cli_capture({"--pcb-in", pcb_path, "--pcb-out", out_pcb,
                                          "--repair-hygiene", "--add-teardrops",
                                          "--audit-json", out_json, "--report-html", out_html});
        INFO(r.err);
        CHECK(r.code == kExitOk);
        CHECK_THAT(r.out, ContainsSubstring("hygiene_removed=2"));
        CHECK_THAT(r.out, ContainsSubstring("teardrops="));
        CHECK_THAT(read_text(out_pcb), ContainsSubstring("$teardrop_padvia$"));
        CHECK_THAT(read_text(out_pcb), ContainsSubstring("(type padvia)"));
        CHECK_THAT(read_text(out_json), ContainsSubstring("\"pcb_modified\": true"));
        CHECK_THAT(read_text(out_html), ContainsSubstring("ACCEPTED"));
    }

    SECTION("post-route mode keeps default .ses byte-identical and writes audited PCB") {
        std::string match_pcb_text;
        const std::string dsn_path = d.write("pair.dsn", make_matching_dsn_and_pcb(match_pcb_text));
        const std::string match_pcb_path = d.write("pair.kicad_pcb", match_pcb_text);

        const std::string ses_base = d.at("base.ses");
        const CliRun r_base = run_cli_capture({"--input", dsn_path, "--output", ses_base});
        REQUIRE(r_base.code == kExitOk);

        const std::string ses_post = d.at("post.ses");
        const std::string pcb_post = d.at("post.kicad_pcb");
        const std::string json_post = d.at("post.json");
        const std::string html_post = d.at("post.html");
        const CliRun r_post = run_cli_capture({
            "--input", dsn_path, "--output", ses_post,
            "--pcb-in", match_pcb_path, "--pcb-out", pcb_post,
            "--audit-board", "--add-teardrops", "--repair-hygiene",
            "--audit-json", json_post, "--report-html", html_post,
        });
        INFO(r_post.err);
        CHECK(r_post.code == kExitOk);
        CHECK_THAT(r_post.out, ContainsSubstring("audit pair: verdict=complete-clean"));
        CHECK_THAT(read_text(pcb_post), ContainsSubstring("$teardrop_padvia$"));
        CHECK_THAT(read_text(pcb_post), ContainsSubstring("(type padvia)"));
        CHECK_THAT(read_text(json_post), ContainsSubstring("\"schema_version\": 1"));
        CHECK_THAT(read_text(html_post), ContainsSubstring("<!DOCTYPE html>"));

        auto strip_ses_name = [](std::string s) {
            const auto p = s.find('\n');
            return p == std::string::npos ? s : s.substr(p + 1);
        };
        CHECK(strip_ses_name(read_text(ses_base)) == strip_ses_name(read_text(ses_post)));

        // Post-route read-only mode without --pcb-out
        const std::string ses_ro = d.at("ro.ses");
        const std::string json_ro = d.at("ro.json");
        const CliRun r_ro = run_cli_capture({
            "--input", dsn_path, "--output", ses_ro,
            "--pcb-in", match_pcb_path, "--audit-board", "--audit-json", json_ro,
        });
        INFO(r_ro.err);
        CHECK(r_ro.code == kExitOk);
        CHECK_THAT(read_text(json_ro), ContainsSubstring("\"read_only\": true"));
    }

    // Regression for PR #247 finding #11: incomplete post-route run returns verdict exit code 1
    // when audit is active (matching JSON/HTML), while preserving legacy kExitPartial (2) without audit.
    SECTION("incomplete post-route run returns unified verdict exit 1 with audit and legacy exit 2 without") {
        std::string blocked_pcb_text;
        const std::string wall =
            "    (keepout (rect F.Cu 9500 0 10500 10000))\n"
            "    (keepout (rect B.Cu 9500 0 10500 10000))\n";
        const std::string dsn_path = d.write("blocked.dsn", make_matching_dsn_and_pcb(blocked_pcb_text, wall));
        const std::string blocked_pcb_path = d.write("blocked.kicad_pcb", blocked_pcb_text);

        const CliRun r_legacy = run_cli_capture({"--input", dsn_path, "--output", d.at("blocked_legacy.ses")});
        CHECK(r_legacy.code == kExitPartial);  // legacy exit 2

        const std::string json_inc = d.at("blocked_audit.json");
        const CliRun r_audit = run_cli_capture({
            "--input", dsn_path, "--output", d.at("blocked_audit.ses"),
            "--pcb-in", blocked_pcb_path, "--audit-board", "--audit-json", json_inc,
        });
        INFO(r_audit.err);
        CHECK(r_audit.code == 1);  // unified Incomplete exit 1, matching JSON!
        CHECK_THAT(read_text(json_inc), ContainsSubstring("\"verdict\": \"incomplete\""));
        CHECK_THAT(read_text(json_inc), ContainsSubstring("\"exit_code\": 1"));
    }

    // Regression for PR #247 finding #4: existing clearance violations propagate into BoardVerdictInput
    SECTION("post-route existing_violations escalate verdict to drc-failed (exit 2)") {
        krtest::BoardSpec s;
        s.comps = {{"THT2", "R1", 5000, 5000}, {"THT2", "R2", 15000, 5000}};
        s.nets = {{"A", {"R1-2", "R2-1"}}, {"B", {"R1-1", "R2-2"}}};
        // Pre-existing wire on net B crossing directly through net A's wire on F.Cu (existing clearance violation!)
        s.wiring =
            "    (wire (path F.Cu 250 7540 5000 12460 5000) (net \"A\"))\n"
            "    (wire (path F.Cu 250 10000 3000 10000 7000) (net \"B\"))\n";
        const std::string dsn_path = d.write("exist_viol.dsn", krtest::make_dsn(s));

        std::string dummy_pcb;
        make_matching_dsn_and_pcb(dummy_pcb);
        const std::string pcb_viol = d.write("exist_viol.kicad_pcb", dummy_pcb);
        const std::string json_viol = d.at("exist_viol.json");

        const CliRun r = run_cli_capture({
            "--input", dsn_path, "--output", d.at("exist_viol.ses"),
            "--pcb-in", pcb_viol, "--audit-board", "--audit-json", json_viol,
        });
        INFO(r.err);
        CHECK(r.code == 2);
        CHECK_THAT(read_text(json_viol), ContainsSubstring("\"verdict\": \"drc-failed\""));
        CHECK_THAT(read_text(json_viol), ContainsSubstring("\"exit_code\": 2"));
    }
}
