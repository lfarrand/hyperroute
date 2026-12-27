// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan Item 70 (PR 2 of 2): Bus corridor routing, middle-out ordering, neighbour attraction,
// User.* guide polylines (Soft + Hard), BGA/QFN escape parity, and allow-listed pin-swap
// + ECO + lossless .kicad_pcb write-back tests.
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "global_router.hpp"
#include "kr/bus_router.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"
#include "router_internal.hpp"

using namespace kr;
using krtest::BoardSpec;
using krtest::make_dsn;

namespace {

std::string to_ses(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "bus_router", "bus_router.dsn");
    return os.str();
}

void check_clean_and_connected(const Board& b, const RouteResult& r, double edge_clr = 300.0) {
    RouterOptions vo;
    vo.edge_clearance_um = edge_clr;
    const auto viols = verify_routes(b, r, vo);
    INFO("violation count = " << viols.size() << (viols.empty() ? "" : (" first: " + viols.front().what)));
    CHECK(viols.empty());
    CHECK(r.nets_dropped_by_verifier == 0);
    for (std::size_t n = 0; n < r.nets.size(); ++n) {
        if (r.nets[n].complete() && r.nets[n].connections > 0) {
            INFO("net " << b.nets[n].name);
            CHECK(krtest::copper_connected(b, r, static_cast<int>(n)));
        }
    }
}

void check_bit_identical(const Board& b, const RouteResult& a, const RouteResult& c) {
    CHECK(to_ses(b, a) == to_ses(b, c));
    CHECK(a.expansions == c.expansions);
    CHECK(a.searches == c.searches);
    CHECK(a.connections_routed == c.connections_routed);
    CHECK(a.nets_complete == c.nets_complete);
    CHECK(a.bus_clusters_planned == c.bus_clusters_planned);
    CHECK(a.bus_nets_guided == c.bus_nets_guided);
    CHECK(a.guide_polylines_applied == c.guide_polylines_applied);
    CHECK(a.bus_stub_layer_swaps == c.bus_stub_layer_swaps);
}

std::string smd_pad_lib(int layers, double pad_dia = 500.0) {
    (void)layers;
    std::ostringstream o;
    o << "    (image S1 (pin SmdTop 1 0 0))\n";
    o << "    (padstack SmdTop (shape (circle F.Cu " << pad_dia << ")) (attach off))\n";
    return o.str();
}

// ---------------------------------------------------------------------------
// Fixture 1: 8-bit 2-layer DDR bus with central congestion bottleneck (modeled on fb_t2q_*)
// ---------------------------------------------------------------------------
Board make_ddr_bus_congestion_board(bool invert_pair = false) {
    BoardSpec s;
    s.w = 34000;
    s.h = 24000;
    s.layers = 2;
    s.width = 180;
    s.clearance = 180;
    s.extra_library = smd_pad_lib(2, 500.0);

    // 8 parallel DDR data lines (DQ0..DQ7) spaced at 1200 um vertically, running from x=4000 to x=30000.
    for (int i = 0; i < 8; ++i) {
        const double y_left = 7000.0 + i * 1200.0;
        int right_slot = i;
        if (invert_pair && (i == 2 || i == 3)) right_slot = (i == 2) ? 3 : 2;
        const double y_right = 7000.0 + right_slot * 1200.0;
        const std::string rl = "L" + std::to_string(i);
        const std::string rr = "R" + std::to_string(i);
        s.comps.push_back({"S1", rl, 4000.0, y_left});
        s.comps.push_back({"S1", rr, 30000.0, y_right});
        s.nets.push_back({"DQ" + std::to_string(i), {rl + "-1", rr + "-1"}});
    }

    // Add a non-bus power net (should be filtered from bus clustering) and a cross-board net.
    s.comps.push_back({"S1", "G0", 4000.0, 2200.0});
    s.comps.push_back({"S1", "G1", 30000.0, 2200.0});
    s.nets.push_back({"GND", {"G0-1", "G1-1"}});

    // Central keepout pillars on F.Cu creating a bus corridor squeeze.
    s.extra_structure =
        "    (keepout \"\" (polygon F.Cu 0 15500 18500 18500 18500 18500 22500 15500 22500))\n"
        "    (keepout \"\" (polygon F.Cu 0 15500 3200 18500 3200 18500 5400 15500 5400))\n";

    return read_dsn(make_dsn(s));
}

// ---------------------------------------------------------------------------
// Fixture 2: Native KiCad .kicad_pcb + matching Board with User.Drawings U-detour guide
// ---------------------------------------------------------------------------
struct GuideFixture {
    Board board;
    KiCadPcb pcb;
    double detour_y_board_um = -14000.0;  // KiCad y = +14 mm -> Board y = -14 mm
};

GuideFixture make_user_guide_detour_fixture(bool tagged_with_label = true) {
    // KiCad Y-down coordinates: board [0..26 mm] x [0..20 mm].
    // Board Y-up coordinates:   board [0..26000 um] x [-20000..0 um].
    // Pads of SIG_DETOUR at KiCad (4 mm, 5 mm) and (22 mm, 5 mm) -> Board (4000, -5000) & (22000, -5000).
    // Designer User.Drawings U-detour goes down to KiCad y=14 mm -> Board y=-14000 um!
    std::ostringstream k;
    k << "(kicad_pcb\n"
      << "\t(version 20260206)\n"
      << "\t(generator \"pcbnew\")\n"
      << "\t(generator_version \"10.0\")\n"
      << "\t(layers\n"
      << "\t\t(0 \"F.Cu\" signal)\n"
      << "\t\t(2 \"B.Cu\" signal)\n"
      << "\t\t(40 \"Dwgs.User\" user \"User.Drawings\")\n"
      << "\t\t(44 \"Edge.Cuts\" user)\n"
      << "\t)\n"
      << "\t(net 0 \"\")\n"
      << "\t(net 1 \"SIG_DETOUR\")\n"
      << "\t(net 2 \"SIG_PLAIN\")\n"
      << "\t(gr_rect (start 0 0) (end 26 20) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))\n"
      << "\t(footprint \"Test:SMD\" (layer \"F.Cu\") (at 4 5)\n"
      << "\t\t(property \"Reference\" \"P1\") (property \"Value\" \"P\")\n"
      << "\t\t(pad \"1\" smd circle (at 0 0) (size 0.6 0.6) (layers \"F.Cu\") (net 1 \"SIG_DETOUR\"))\n"
      << "\t)\n"
      << "\t(footprint \"Test:SMD\" (layer \"F.Cu\") (at 22 5)\n"
      << "\t\t(property \"Reference\" \"P2\") (property \"Value\" \"P\")\n"
      << "\t\t(pad \"1\" smd circle (at 0 0) (size 0.6 0.6) (layers \"F.Cu\") (net 1 \"SIG_DETOUR\"))\n"
      << "\t)\n"
      << "\t(footprint \"Test:SMD\" (layer \"F.Cu\") (at 4 17)\n"
      << "\t\t(property \"Reference\" \"P3\") (property \"Value\" \"P\")\n"
      << "\t\t(pad \"1\" smd circle (at 0 0) (size 0.6 0.6) (layers \"F.Cu\") (net 2 \"SIG_PLAIN\"))\n"
      << "\t)\n"
      << "\t(footprint \"Test:SMD\" (layer \"F.Cu\") (at 22 17)\n"
      << "\t\t(property \"Reference\" \"P4\") (property \"Value\" \"P\")\n"
      << "\t\t(pad \"1\" smd circle (at 0 0) (size 0.6 0.6) (layers \"F.Cu\") (net 2 \"SIG_PLAIN\"))\n"
      << "\t)\n"
      // Designer U-shaped detour on User.Drawings: (4, 5) -> (4, 14) -> (22, 14) -> (22, 5)
      << "\t(gr_line (start 4 5) (end 4 14) (layer \"User.Drawings\"))\n"
      << "\t(gr_line (start 4 14) (end 22 14) (layer \"User.Drawings\"))\n"
      << "\t(gr_line (start 22 14) (end 22 5) (layer \"User.Drawings\"))\n";
    if (tagged_with_label) {
        k << "\t(gr_text \"net:SIG_DETOUR\" (at 13 14.2 0) (layer \"User.Drawings\"))\n";
    }
    k << ")\n";

    // Matching DSN Board in Y-up frame: x in [0, 26000], y in [-20000, 0].
    std::ostringstream dsn;
    dsn << "(pcb guide_detour\n"
        << "  (parser (string_quote \") (space_in_quoted_tokens on) (host_cad KiCad) (host_version 10))\n"
        << "  (resolution um 10)\n"
        << "  (unit um)\n"
        << "  (structure\n"
        << "    (layer F.Cu (type signal))\n"
        << "    (layer B.Cu (type signal))\n"
        << "    (boundary (path pcb 0 0 0 26000 0 26000 -20000 0 -20000 0 0))\n"
        << "    (via \"Via[0-1]_600:300_um\")\n"
        << "    (rule (width 200) (clearance 200))\n"
        << "  )\n"
        << "  (placement\n"
        << "    (component S1 (place P1 4000 -5000 front 0) (place P2 22000 -5000 front 0)\n"
        << "                  (place P3 4000 -17000 front 0) (place P4 22000 -17000 front 0))\n"
        << "  )\n"
        << "  (library\n"
        << "    (image S1 (pin SmdTop 1 0 0))\n"
        << "    (padstack SmdTop (shape (circle F.Cu 600)) (attach off))\n"
        << "    (padstack \"Via[0-1]_600:300_um\" (shape (circle F.Cu 600)) (shape (circle B.Cu 600)) (attach off))\n"
        << "  )\n"
        << "  (network\n"
        << "    (net SIG_DETOUR (pins P1-1 P2-1))\n"
        << "    (net SIG_PLAIN (pins P3-1 P4-1))\n"
        << "    (class kicad_default SIG_DETOUR SIG_PLAIN (circuit (use_via \"Via[0-1]_600:300_um\")) (rule (width 200) (clearance 200)))\n"
        << "  )\n"
        << "  (wiring)\n"
        << ")\n";

    GuideFixture fx;
    fx.pcb = read_kicad_pcb(k.str());
    fx.board = read_dsn(dsn.str());
    return fx;
}

// ---------------------------------------------------------------------------
// Fixture 3: Dense QFN with central thermal pad + 4 interior pads + 16 perimeter pads
// ---------------------------------------------------------------------------
Board make_dense_qfn_underpad_board() {
    BoardSpec s;
    s.w = 30000;
    s.h = 30000;
    s.layers = 2;
    s.width = 150;
    s.clearance = 150;

    std::ostringstream lib;
    lib << "    (image QFN21\n";
    // 4 pins per side (16 perimeter pins) on a 9600 x 9600 um package centered at (0,0), pitch 1200 um.
    int pin_id = 1;
    for (int i = 0; i < 4; ++i) {
        const double off = -1800.0 + i * 1200.0;
        lib << "      (pin QfnPadH " << pin_id++ << " -4800 " << off << ")\n";  // west
    }
    for (int i = 0; i < 4; ++i) {
        const double off = -1800.0 + i * 1200.0;
        lib << "      (pin QfnPadV " << pin_id++ << " " << off << " -4800)\n";  // south
    }
    for (int i = 0; i < 4; ++i) {
        const double off = -1800.0 + i * 1200.0;
        lib << "      (pin QfnPadH " << pin_id++ << " 4800 " << off << ")\n";   // east
    }
    for (int i = 0; i < 4; ++i) {
        const double off = -1800.0 + i * 1200.0;
        lib << "      (pin QfnPadV " << pin_id++ << " " << off << " 4800)\n";   // north
    }
    // 4 interior pads inside the QFN perimeter (modeled after qfn_interior_pads).
    lib << "      (pin QfnInt 17 -2600 -2600)\n"
        << "      (pin QfnInt 18 2600 -2600)\n"
        << "      (pin QfnInt 19 2600 2600)\n"
        << "      (pin QfnInt 20 -2600 2600)\n"
        // Central exposed thermal pad (2600 x 2600 um -> 1900 um gap to perimeter pads).
        << "      (pin QfnThermal 21 0 0)\n"
        << "    )\n"
        << "    (image D1 (pin SmdDest 1 0 0))\n"
        << "    (padstack QfnPadH (shape (rect F.Cu -400 -250 400 250)) (attach off))\n"
        << "    (padstack QfnPadV (shape (rect F.Cu -250 -400 250 400)) (attach off))\n"
        << "    (padstack QfnInt (shape (circle F.Cu 500)) (attach off))\n"
        << "    (padstack QfnThermal (shape (rect F.Cu -1300 -1300 1300 1300)) (attach off))\n"
        << "    (padstack SmdDest (shape (circle F.Cu 600)) (attach off))\n";
    s.extra_library = lib.str();

    s.comps.push_back({"QFN21", "U_QFN", 15000.0, 15000.0});
    int d_id = 0;
    auto add_dest = [&](double x, double y) -> std::string {
        const std::string ref = "D" + std::to_string(++d_id);
        s.comps.push_back({"D1", ref, x, y});
        return ref + "-1";
    };

    // Connect all 16 perimeter pins to outer destinations around the board.
    for (int i = 0; i < 4; ++i) {
        const double off = -1800.0 + i * 1200.0;
        s.nets.push_back({"QW" + std::to_string(i), {"U_QFN-" + std::to_string(1 + i), add_dest(3000.0, 15000.0 + off)}});
        s.nets.push_back({"QS" + std::to_string(i), {"U_QFN-" + std::to_string(5 + i), add_dest(15000.0 + off, 3000.0)}});
        s.nets.push_back({"QE" + std::to_string(i), {"U_QFN-" + std::to_string(9 + i), add_dest(27000.0, 15000.0 + off)}});
        s.nets.push_back({"QN" + std::to_string(i), {"U_QFN-" + std::to_string(13 + i), add_dest(15000.0 + off, 27000.0)}});
    }
    // Connect the 4 interior QFN pads to outer corner targets (forcing under-pad escape vias!).
    s.nets.push_back({"QINT0", {"U_QFN-17", add_dest(4000.0, 4000.0)}});
    s.nets.push_back({"QINT1", {"U_QFN-18", add_dest(26000.0, 4000.0)}});
    s.nets.push_back({"QINT2", {"U_QFN-19", add_dest(26000.0, 26000.0)}});
    s.nets.push_back({"QINT3", {"U_QFN-20", add_dest(4000.0, 26000.0)}});

    return read_dsn(make_dsn(s));
}

// ---------------------------------------------------------------------------
// Fixture 4: 4x4 BGA (regular or 45-degree rotated) on a 4-layer board
// ---------------------------------------------------------------------------
Board make_bga_4x4_board(bool rotated45) {
    BoardSpec s;
    s.w = 30000;
    s.h = 30000;
    s.layers = 4;
    s.width = 150;
    s.clearance = 150;

    std::ostringstream lib;
    lib << "    (image BGA16\n";
    const double pitch = 1600.0;
    const double inv_s2 = 0.70710678118654752440;
    int idx = 1;
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            const double lx = (c - 1.5) * pitch;
            const double ly = (r - 1.5) * pitch;
            const double px = rotated45 ? (lx - ly) * inv_s2 : lx;
            const double py = rotated45 ? (lx + ly) * inv_s2 : ly;
            lib << "      (pin BgaBall " << idx++ << " " << px << " " << py << ")\n";
        }
    }
    lib << "    )\n"
        << "    (image D1 (pin SmdDest 1 0 0))\n"
        << "    (padstack BgaBall (shape (circle F.Cu 450)) (attach off))\n"
        << "    (padstack SmdDest (shape (circle F.Cu 500)) (attach off))\n";
    s.extra_library = lib.str();

    s.comps.push_back({"BGA16", "U_BGA", 15000.0, 15000.0});
    int d_id = 0;
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            const int pin = r * 4 + c + 1;
            const bool inner = (r == 1 || r == 2) && (c == 1 || c == 2);
            // Offset inner-ring destination angle slightly and place on distinct radius so no two destinations overlap.
            const double base_ang = std::atan2(r - 1.5, c - 1.5);
            const double ang = inner ? (base_ang + 0.22) : base_ang;
            const double rad = inner ? 12200.0 : 9600.0;
            const double dx = 15000.0 + std::cos(ang) * rad;
            const double dy = 15000.0 + std::sin(ang) * rad;
            const std::string ref = "BD" + std::to_string(++d_id);
            s.comps.push_back({"D1", ref, dx, dy});
            s.nets.push_back({"B" + std::to_string(pin), {"U_BGA-" + std::to_string(pin), ref + "-1"}});
        }
    }
    return read_dsn(make_dsn(s));
}

// ---------------------------------------------------------------------------
// Fixture 5: KiCad 10 .kicad_pcb + matching Board for allow-listed pin-swap + live KiCad DRC
// ---------------------------------------------------------------------------
struct PinSwapFixture {
    Board board;
    KiCadPcb pcb;
};

PinSwapFixture make_pin_swap_kicad_fixture() {
    // KiCad Y-down frame: board [0..30 mm] x [0..22 mm].
    // Board Y-up frame:   board [0..30000 um] x [-22000..0 um].
    // U1 at x=6 mm, pins 1..4 at y=4, 7, 10, 13 mm (crossed to U2 at x=24 mm: D3, D2, D1, D0!)
    // plus non-allow-listed pin 5 at y=16 mm (FIXED_SIG) and pin 6 at y=19 mm (GND).
    std::ostringstream k;
    k << "(kicad_pcb\n"
      << "\t(version 20260206)\n"
      << "\t(generator \"pcbnew\")\n"
      << "\t(generator_version \"10.0\")\n"
      << "\t(general\n"
      << "\t\t(thickness 1.6)\n"
      << "\t\t(legacy_teardrops no)\n"
      << "\t)\n"
      << "\t(paper \"A4\")\n"
      << "\t(layers\n"
      << "\t\t(0 \"F.Cu\" signal)\n"
      << "\t\t(2 \"B.Cu\" signal)\n"
      << "\t\t(5 \"F.SilkS\" user)\n"
      << "\t\t(40 \"Dwgs.User\" user \"User.Drawings\")\n"
      << "\t\t(44 \"Edge.Cuts\" user)\n"
      << "\t)\n"
      << "\t(setup\n"
      << "\t\t(pad_to_mask_clearance 0)\n"
      << "\t)\n"
      << "\t(net 0 \"\")\n"
      << "\t(net 1 \"D0\")\n"
      << "\t(net 2 \"D1\")\n"
      << "\t(net 3 \"D2\")\n"
      << "\t(net 4 \"D3\")\n"
      << "\t(net 5 \"FIXED_SIG\")\n"
      << "\t(net 6 \"GND\")\n"
      << "\t(gr_rect\n"
      << "\t\t(start 0 0)\n"
      << "\t\t(end 30 22)\n"
      << "\t\t(stroke (width 0.1) (type solid))\n"
      << "\t\t(layer \"Edge.Cuts\")\n"
      << "\t\t(uuid \"10000000-0000-4000-8000-000000000001\")\n"
      << "\t)\n"
      << "\t(footprint \"Test:Bank6\"\n"
      << "\t\t(layer \"F.Cu\")\n"
      << "\t\t(uuid \"20000000-0000-4000-8000-000000000001\")\n"
      << "\t\t(at 6 4)\n"
      << "\t\t(property \"Reference\" \"U1\" (at 0 -2 0) (layer \"F.SilkS\") (uuid \"20000000-0000-4000-8000-000000000002\") (effects (font (size 1 1) (thickness 0.15))))\n"
      << "\t\t(property \"Value\" \"FPGA\" (at 0 17 0) (layer \"F.Fab\") (uuid \"20000000-0000-4000-8000-000000000003\") (effects (font (size 1 1) (thickness 0.15))))\n"
      // Reversed order D3, D2, D1, D0 on pins 1..4 so all 4 bus traces cross!
      << "\t\t(pad \"1\" smd rect (at 0 0) (size 1.0 1.0) (layers \"F.Cu\" \"F.Mask\" \"F.Paste\") (net 4 \"D3\") (uuid \"20000000-0000-4000-8000-000000000011\"))\n"
      << "\t\t(pad \"2\" smd rect (at 0 3) (size 1.0 1.0) (layers \"F.Cu\" \"F.Mask\" \"F.Paste\") (net 3 \"D2\") (uuid \"20000000-0000-4000-8000-000000000012\"))\n"
      << "\t\t(pad \"3\" smd rect (at 0 6) (size 1.0 1.0) (layers \"F.Cu\" \"F.Mask\" \"F.Paste\") (net 2 \"D1\") (uuid \"20000000-0000-4000-8000-000000000013\"))\n"
      << "\t\t(pad \"4\" smd rect (at 0 9) (size 1.0 1.0) (layers \"F.Cu\" \"F.Mask\" \"F.Paste\") (net 1 \"D0\") (uuid \"20000000-0000-4000-8000-000000000014\"))\n"
      << "\t\t(pad \"5\" smd rect (at 0 12) (size 1.0 1.0) (layers \"F.Cu\" \"F.Mask\" \"F.Paste\") (net 5 \"FIXED_SIG\") (uuid \"20000000-0000-4000-8000-000000000015\"))\n"
      << "\t\t(pad \"6\" smd rect (at 0 15) (size 1.0 1.0) (layers \"F.Cu\" \"F.Mask\" \"F.Paste\") (net 6 \"GND\") (uuid \"20000000-0000-4000-8000-000000000016\"))\n"
      << "\t)\n"
      << "\t(footprint \"Test:Bank6\"\n"
      << "\t\t(layer \"F.Cu\")\n"
      << "\t\t(uuid \"30000000-0000-4000-8000-000000000001\")\n"
      << "\t\t(at 24 4)\n"
      << "\t\t(property \"Reference\" \"U2\" (at 0 -2 0) (layer \"F.SilkS\") (uuid \"30000000-0000-4000-8000-000000000002\") (effects (font (size 1 1) (thickness 0.15))))\n"
      << "\t\t(property \"Value\" \"DRAM\" (at 0 17 0) (layer \"F.Fab\") (uuid \"30000000-0000-4000-8000-000000000003\") (effects (font (size 1 1) (thickness 0.15))))\n"
      << "\t\t(pad \"1\" smd rect (at 0 0) (size 1.0 1.0) (layers \"F.Cu\" \"F.Mask\" \"F.Paste\") (net 1 \"D0\") (uuid \"30000000-0000-4000-8000-000000000011\"))\n"
      << "\t\t(pad \"2\" smd rect (at 0 3) (size 1.0 1.0) (layers \"F.Cu\" \"F.Mask\" \"F.Paste\") (net 2 \"D1\") (uuid \"30000000-0000-4000-8000-000000000012\"))\n"
      << "\t\t(pad \"3\" smd rect (at 0 6) (size 1.0 1.0) (layers \"F.Cu\" \"F.Mask\" \"F.Paste\") (net 3 \"D2\") (uuid \"30000000-0000-4000-8000-000000000013\"))\n"
      << "\t\t(pad \"4\" smd rect (at 0 9) (size 1.0 1.0) (layers \"F.Cu\" \"F.Mask\" \"F.Paste\") (net 4 \"D3\") (uuid \"30000000-0000-4000-8000-000000000014\"))\n"
      << "\t\t(pad \"5\" smd rect (at 0 12) (size 1.0 1.0) (layers \"F.Cu\" \"F.Mask\" \"F.Paste\") (net 5 \"FIXED_SIG\") (uuid \"30000000-0000-4000-8000-000000000015\"))\n"
      << "\t\t(pad \"6\" smd rect (at 0 15) (size 1.0 1.0) (layers \"F.Cu\" \"F.Mask\" \"F.Paste\") (net 6 \"GND\") (uuid \"30000000-0000-4000-8000-000000000016\"))\n"
      << "\t)\n"
      << ")\n";

    // Matching Board in DSN Y-up frame: y_board = -y_kicad.
    std::ostringstream dsn;
    dsn << "(pcb pin_swap_demo\n"
        << "  (parser (string_quote \") (space_in_quoted_tokens on) (host_cad KiCad) (host_version 10))\n"
        << "  (resolution um 10)\n"
        << "  (unit um)\n"
        << "  (structure\n"
        << "    (layer F.Cu (type signal))\n"
        << "    (layer B.Cu (type signal))\n"
        << "    (boundary (path pcb 0 0 0 30000 0 30000 -22000 0 -22000 0 0))\n"
        << "    (via \"Via[0-1]_600:300_um\")\n"
        << "    (rule (width 250) (clearance 250))\n"
        << "  )\n"
        << "  (placement\n"
        << "    (component Bank6 (place U1 6000 -4000 front 0) (place U2 24000 -4000 front 0))\n"
        << "  )\n"
        << "  (library\n"
        << "    (image Bank6\n"
        << "      (pin Pad1mm 1 0 0)\n"
        << "      (pin Pad1mm 2 0 -3000)\n"
        << "      (pin Pad1mm 3 0 -6000)\n"
        << "      (pin Pad1mm 4 0 -9000)\n"
        << "      (pin Pad1mm 5 0 -12000)\n"
        << "      (pin Pad1mm 6 0 -15000)\n"
        << "    )\n"
        << "    (padstack Pad1mm (shape (rect F.Cu -500 -500 500 500)) (attach off))\n"
        << "    (padstack \"Via[0-1]_600:300_um\" (shape (circle F.Cu 600)) (shape (circle B.Cu 600)) (attach off))\n"
        << "  )\n"
        << "  (network\n"
        << "    (net D0 (pins U1-4 U2-1))\n"
        << "    (net D1 (pins U1-3 U2-2))\n"
        << "    (net D2 (pins U1-2 U2-3))\n"
        << "    (net D3 (pins U1-1 U2-4))\n"
        << "    (net FIXED_SIG (pins U1-5 U2-5))\n"
        << "    (net GND (pins U1-6 U2-6))\n"
        << "    (class kicad_default D0 D1 D2 D3 FIXED_SIG GND (circuit (use_via \"Via[0-1]_600:300_um\")) (rule (width 250) (clearance 250)))\n"
        << "  )\n"
        << "  (wiring)\n"
        << ")\n";

    PinSwapFixture fx;
    fx.pcb = read_kicad_pcb(k.str());
    fx.board = read_dsn(dsn.str());
    return fx;
}

}  // namespace

// ===========================================================================
// 1. Bus corridor routing, middle-out ordering, stub layer swap & determinism
// ===========================================================================

TEST_CASE("bus_router: 8-bit 2-layer DDR bus corridor middle-out routing + baseline comparison + 1t==4t==8t",
          "[bus_router][router]") {
    const Board b = make_ddr_bus_congestion_board(/*invert_pair=*/true);

    BusRouteOptions opt;
    opt.router_options.edge_clearance_um = 300.0;
    opt.router_options.grid_um = 200.0;
    opt.router_options.threads = 1;
    opt.router_options.self_check = true;
    opt.enable_bus_corridors = true;
    opt.bus_options.endpoint_radius_um = 3500.0;
    opt.bus_options.min_cluster_size = 3;
    opt.optimize_stub_layers = true;
    opt.compute_baseline_comparison = true;

    const BusRouteResult r1 = route_with_bus_and_guides(b, nullptr, opt);
    check_clean_and_connected(r1.routed_board, r1.route);
    CHECK(r1.route.connections_routed == r1.route.connections);
    CHECK(r1.route.bus_clusters_planned >= 1);
    CHECK(r1.route.bus_nets_guided == 8);
    CHECK(r1.route.bus_stub_layer_swaps >= 1);
    CHECK(r1.bus_crossings_before >= 1);
    CHECK(r1.bus_crossings_after == 0);
    CHECK(r1.vias_routed >= 0);

    // Determinism across thread counts (1t == 4t == 8t bit-identical).
    opt.compute_baseline_comparison = false;
    for (int t : {4, 8}) {
        BusRouteOptions ot = opt;
        ot.router_options.threads = t;
        const BusRouteResult rt = route_with_bus_and_guides(b, nullptr, ot);
        check_clean_and_connected(rt.routed_board, rt.route);
        check_bit_identical(rt.routed_board, r1.route, rt.route);
    }

    // Exercise explicit bus_net_order_override path cleanly.
    RouterOptions ov = opt.router_options;
    ov.bus_corridors = true;
    ov.bus_options = opt.bus_options;
    ov.bus_net_order_override = {3, 4, 2, 5, 1, 6, 0, 7};
    const RouteResult rov = route_board(b, ov);
    check_clean_and_connected(b, rov);
    CHECK(rov.connections_routed == rov.connections);
}

// ===========================================================================
// 2. User.Drawings guide polylines (Soft + Hard mode) & Y-down -> Y-up transform
// ===========================================================================

TEST_CASE("bus_router: User.Drawings guide polyline steers track along detour in Soft and Hard modes",
          "[bus_router][router]") {
    const GuideFixture fx = make_user_guide_detour_fixture(/*tagged_with_label=*/true);

    // First verify plain baseline routing takes the straight shortcut near y = -5000 um.
    RouterOptions plain_ro;
    plain_ro.edge_clearance_um = 300.0;
    plain_ro.grid_um = 200.0;
    plain_ro.threads = 1;
    const RouteResult plain = route_board(fx.board, plain_ro);
    check_clean_and_connected(fx.board, plain);
    REQUIRE(plain.nets[0].complete());
    double plain_min_y = 0.0;
    for (const auto& w : plain.nets[0].wires)
        for (const auto& pt : w.pts) plain_min_y = std::min(plain_min_y, pt.y);
    CHECK(plain_min_y > -8000.0);  // stays near straight line y = -5000 um

    for (GuideCorridorMode mode : {GuideCorridorMode::Soft, GuideCorridorMode::Hard}) {
        BusRouteOptions opt;
        opt.router_options.edge_clearance_um = 300.0;
        opt.router_options.grid_um = 200.0;
        opt.router_options.threads = 1;
        opt.router_options.self_check = true;
        opt.enable_bus_corridors = false;
        opt.parse_pcb_guides = true;
        opt.flip_pcb_guides_y = true;
        opt.guide_corridor_options.mode = mode;
        opt.guide_corridor_options.half_width_um = 800.0;
        opt.guide_corridor_options.hard_limit_um = 1500.0;
        opt.guide_corridor_options.soft_weight_per_um = 0.05;

        const BusRouteResult res = route_with_bus_and_guides(fx.board, &fx.pcb, opt);
        check_clean_and_connected(res.routed_board, res.route);
        CHECK(res.route.connections_routed == res.route.connections);
        CHECK(res.route.guide_polylines_applied == 1);
        REQUIRE(res.guide_metrics.size() == 1);
        CHECK(res.guide_metrics[0].net_name == "SIG_DETOUR");
        CHECK(res.guide_metrics[0].wire_vertices_checked > 0);
        CHECK(res.max_guide_deviation_um < 1500.0);
        CHECK(res.mean_guide_deviation_um < 900.0);
        if (mode == GuideCorridorMode::Hard) {
            CHECK(res.guide_metrics[0].within_hard_limit);
        }

        // Inspect routed wire coordinates: track must detour down to y ~ -14000 um!
        double guided_min_y = 0.0;
        for (const auto& w : res.route.nets[0].wires)
            for (const auto& pt : w.pts) guided_min_y = std::min(guided_min_y, pt.y);
        CHECK(guided_min_y <= -12500.0);
        CHECK(guided_min_y >= -15500.0);

        // Determinism 1t == 4t == 8t for guided routing.
        for (int t : {4, 8}) {
            BusRouteOptions ot = opt;
            ot.router_options.threads = t;
            const BusRouteResult rt = route_with_bus_and_guides(fx.board, &fx.pcb, ot);
            check_clean_and_connected(rt.routed_board, rt.route);
            check_bit_identical(rt.routed_board, res.route, rt.route);
        }
    }

    // Untagged guide matching (endpoint proximity) + flip_y=false transform helper check.
    const GuideFixture untagged_fx = make_user_guide_detour_fixture(/*tagged_with_label=*/false);
    BusRouteOptions uopt;
    uopt.router_options.edge_clearance_um = 300.0;
    uopt.router_options.grid_um = 200.0;
    uopt.router_options.threads = 1;
    uopt.enable_bus_corridors = false;
    uopt.parse_pcb_guides = true;
    uopt.flip_pcb_guides_y = true;
    const BusRouteResult ures = route_with_bus_and_guides(untagged_fx.board, &untagged_fx.pcb, uopt);
    check_clean_and_connected(ures.routed_board, ures.route);
    CHECK(ures.route.guide_polylines_applied == 1);
    REQUIRE(ures.applied_guides.size() == 1);
    const GuidePolyline unflipped = transform_guide_kicad_to_board(ures.applied_guides[0], /*flip_y=*/false);
    CHECK(unflipped.pts_um.front().y == ures.applied_guides[0].pts_um.front().y);

    // Extra board-frame bus: glob guide matching path.
    GuidePolyline bus_glob = ures.applied_guides[0];
    bus_glob.tag = "bus:SIG_*";
    bus_glob.matched_net = "SIG_*";
    BusRouteOptions gopt;
    gopt.router_options.edge_clearance_um = 300.0;
    gopt.router_options.grid_um = 200.0;
    gopt.router_options.threads = 1;
    gopt.enable_bus_corridors = false;
    gopt.parse_pcb_guides = false;
    gopt.extra_guides_board = {bus_glob};
    const BusRouteResult gres = route_with_bus_and_guides(fx.board, nullptr, gopt);
    check_clean_and_connected(gres.routed_board, gres.route);
    CHECK(gres.route.guide_polylines_applied == 1);
    CHECK(gres.guide_metrics.size() == 2);
}

TEST_CASE("bus_router: GlobalRouter Hard guide blocks outside hard_limit_um while Soft detours around wall",
          "[bus_router][global]") {
    using kr::detail::GlobalGraph;
    using kr::detail::GlobalNetInput;
    using kr::detail::GlobalRouter;

    GlobalGraph g;
    g.nl = 1;
    g.nx = 10;
    g.ny = 8;
    g.cell_step_x = 1;
    g.cell_step_y = 1;
    g.child_nx = 10;
    g.child_ny = 8;
    g.cell_um = 1000.0;
    g.via_cost = 4.0f;
    g.layer_h_cost = {1.0f};
    g.layer_v_cost = {1.0f};
    g.cap_x.assign(g.node_count(), 2.0f);
    g.cap_y.assign(g.node_count(), 2.0f);
    g.cap_v.assign(g.plane_cells(), 0.0f);

    // Solid wall across y=1..3 at x=4->5 blocking the direct horizontal guide at y=2 (2500 um).
    for (int y = 1; y <= 3; ++y) g.cap_x[g.nidx(0, 4, y)] = -1.0f;

    GuidePolyline guide;
    guide.guide_id = 0;
    guide.layer = "User.Drawings";
    guide.pts_um = {{500.0, 2500.0}, {9500.0, 2500.0}};
    guide.total_length_um = 9000.0;

    GlobalNetInput in;
    in.net_id = 0;
    in.track_demand = 1.0f;
    in.allow_via = false;
    in.pad_cells = {{static_cast<int>(g.nidx(0, 0, 2))}, {static_cast<int>(g.nidx(0, 9, 2))}};
    in.pad_pos = {{500.0, 2500.0}, {9500.0, 2500.0}};
    in.guide = &guide;

    // Soft mode: detours cleanly around the wall (y=0 or y=4).
    in.guide_opt.mode = GuideCorridorMode::Soft;
    in.guide_opt.half_width_um = 500.0;
    in.guide_opt.hard_limit_um = 1100.0;
    in.guide_opt.soft_weight_per_um = 0.01;
    {
        GlobalRouter gr;
        gr.init(g);
        gr.route_all({in}, {0}, 4);
        REQUIRE(gr.route_of(0) != nullptr);
        CHECK_FALSE(gr.route_of(0)->pad_paths[1].empty());
    }

    // Hard mode with tight hard_limit_um = 1100 um: cells at y=0 and y=4 (dist=2000 um > 1100 um) are blocked!
    in.guide_opt.mode = GuideCorridorMode::Hard;
    {
        GlobalRouter gr;
        gr.init(g);
        gr.route_all({in}, {0}, 4);
        REQUIRE(gr.route_of(0) != nullptr);
        CHECK(gr.route_of(0)->pad_paths[1].empty());
    }
}

// ===========================================================================
// 3. QFN under-pad / paired-channel escape & BGA multi-ring escape parity
// ===========================================================================

TEST_CASE("bus_router: dense QFN under-pad + interior pad escape routes cleanly with 0 violations",
          "[bus_router][router]") {
    const Board b = make_dense_qfn_underpad_board();

    const auto qfns = analyze_qfn_packages(b);
    REQUIRE(qfns.size() == 1);
    CHECK(qfns[0].ref == "U_QFN");
    CHECK(qfns[0].perimeter_pads == 16);
    CHECK(qfns[0].interior_pads == 4);
    CHECK(qfns[0].has_thermal_pad);
    CHECK(qfns[0].underpad_channel_viable);

    BusRouteOptions opt;
    opt.router_options.edge_clearance_um = 300.0;
    opt.router_options.grid_um = 150.0;
    opt.router_options.threads = 1;
    opt.router_options.self_check = true;
    opt.enable_bus_corridors = false;
    opt.enable_qfn_underpad_escape = true;

    const BusRouteResult res = route_with_bus_and_guides(b, nullptr, opt);
    check_clean_and_connected(res.routed_board, res.route);
    CHECK(res.route.connections_routed == res.route.connections);
    CHECK(res.qfn_packages.size() == 1);

    // Determinism check 1t == 4t.
    BusRouteOptions o4 = opt;
    o4.router_options.threads = 4;
    const BusRouteResult r4 = route_with_bus_and_guides(b, nullptr, o4);
    check_clean_and_connected(r4.routed_board, r4.route);
    check_bit_identical(r4.routed_board, res.route, r4.route);
}

TEST_CASE("bus_router: regular and 45-degree rotated 4x4 BGA multi-ring escape ordering and routing",
          "[bus_router][router]") {
    for (bool rot : {false, true}) {
        const Board b = make_bga_4x4_board(rot);
        const auto rings = compute_bga_multi_ring_order(b);
        REQUIRE(rings.size() == 16);
        int ring0 = 0, ring1 = 0;
        for (const auto& e : rings) {
            CHECK(e.ref == "U_BGA");
            if (e.ring == 0) ++ring0;
            else if (e.ring >= 1) ++ring1;
        }
        CHECK(ring0 == 12);
        CHECK(ring1 == 4);
        // Outer ring must precede interior rings in deterministic ring order.
        CHECK(rings.front().ring == 0);
        CHECK(rings.back().ring >= 1);

        BusRouteOptions opt;
        opt.router_options.edge_clearance_um = 300.0;
        opt.router_options.grid_um = 150.0;
        opt.router_options.threads = 1;
        opt.router_options.self_check = true;
        opt.enable_bus_corridors = false;
        opt.enable_escape_lanes = true;
        opt.enable_bga_ring_order = true;

        const BusRouteResult res = route_with_bus_and_guides(b, nullptr, opt);
        check_clean_and_connected(res.routed_board, res.route);
        CHECK(res.route.connections_routed == res.route.connections);

        BusRouteOptions o4 = opt;
        o4.router_options.threads = 4;
        const BusRouteResult r4 = route_with_bus_and_guides(b, nullptr, o4);
        check_clean_and_connected(r4.routed_board, r4.route);
        check_bit_identical(r4.routed_board, res.route, r4.route);
    }
}

// ===========================================================================
// 4. Allow-listed pre-route pin swap + ECO + lossless .kicad_pcb + live KiCad DRC
// ===========================================================================

TEST_CASE("bus_router: allow-listed pin swap eliminates crossings, refuses non-allow-listed pins, writes KiCad PCB",
          "[bus_router][router]") {
    const PinSwapFixture fx = make_pin_swap_kicad_fixture();

    BusRouteOptions opt;
    opt.router_options.edge_clearance_um = 300.0;
    opt.router_options.grid_um = 250.0;
    opt.router_options.threads = 1;
    opt.router_options.self_check = true;
    opt.enable_bus_corridors = true;
    opt.bus_options.endpoint_radius_um = 10000.0;
    opt.bus_options.min_cluster_size = 3;
    opt.parse_pcb_guides = false;
    opt.emit_updated_pcb_text = true;

    SwappablePinGroup grp;
    grp.name = "FPGA_BANK0";
    grp.kind = SwapGroupKind::PinGroup;
    grp.ref = "U1";
    grp.pads = {"1", "2", "3", "4"};
    opt.swappable_pin_groups = {grp};
    // Explicitly request non-allow-listed pin 5 -> must be refused!
    opt.pin_swap_options.requested_candidate_pads = {{"U1", "5"}};

    const BusRouteResult res = route_with_bus_and_guides(fx.board, &fx.pcb, opt);
    check_clean_and_connected(res.routed_board, res.route);
    CHECK(res.route.connections_routed == res.route.connections);

    // Pin swap plan eliminated all crossings and emitted schema_version=1 ECO JSON.
    CHECK(res.pin_swap_plan.crossings_before == 6);
    CHECK(res.pin_swap_plan.crossings_after == 0);
    CHECK_FALSE(res.pin_swap_plan.swaps.empty());
    CHECK(res.eco_json.find("\"schema_version\": 1") != std::string::npos);

    // Non-allow-listed pin 5 was explicitly refused and stayed on FIXED_SIG.
    REQUIRE_FALSE(res.pin_swap_plan.refusals.empty());
    bool refused_pin5 = false;
    for (const auto& rf : res.pin_swap_plan.refusals) {
        if (rf.ref == "U1" && rf.pad == "5") refused_pin5 = true;
    }
    CHECK(refused_pin5);

    // Rewritten .kicad_pcb is valid, lossless on unrelated pads, and updated U1 pins 1..4 cleanly.
    REQUIRE(res.updated_pcb_text.has_value());
    const KiCadPcb swapped_pcb = read_kicad_pcb(*res.updated_pcb_text);
    REQUIRE(swapped_pcb.find_pad("U1", "1") != nullptr);
    REQUIRE(swapped_pcb.find_pad("U1", "4") != nullptr);
    REQUIRE(swapped_pcb.find_pad("U1", "5") != nullptr);
    REQUIRE(swapped_pcb.find_pad("U1", "6") != nullptr);
    CHECK(swapped_pcb.find_pad("U1", "1")->net_name == "D0");
    CHECK(swapped_pcb.find_pad("U1", "2")->net_name == "D1");
    CHECK(swapped_pcb.find_pad("U1", "3")->net_name == "D2");
    CHECK(swapped_pcb.find_pad("U1", "4")->net_name == "D3");
    CHECK(swapped_pcb.find_pad("U1", "5")->net_name == "FIXED_SIG");
    CHECK(swapped_pcb.find_pad("U1", "6")->net_name == "GND");

    // Emit final routed .kicad_pcb and confirm it parses cleanly with segments on all 6 nets.
    const std::string routed_pcb_text = write_routed_kicad_pcb(res.routed_board, res.route, swapped_pcb, true);
    const KiCadPcb routed_pcb = read_kicad_pcb(routed_pcb_text);
    CHECK_FALSE(routed_pcb.segments.empty());

    // Determinism across 1t == 4t == 8t for full pin-swap + routing + ECO + PCB output.
    for (int t : {4, 8}) {
        BusRouteOptions ot = opt;
        ot.router_options.threads = t;
        const BusRouteResult rt = route_with_bus_and_guides(fx.board, &fx.pcb, ot);
        check_clean_and_connected(rt.routed_board, rt.route);
        check_bit_identical(rt.routed_board, res.route, rt.route);
        CHECK(rt.eco_json == res.eco_json);
        REQUIRE(rt.updated_pcb_text.has_value());
        CHECK(*rt.updated_pcb_text == *res.updated_pcb_text);
    }

    // Optional live KiCad 10.0.8 DRC export when KR_BUS_ROUTER_DRC_OUT env var is set.
    std::string out_path_str;
#ifdef _MSC_VER
    {
        char* buf = nullptr;
        std::size_t len = 0;
        if (_dupenv_s(&buf, &len, "KR_BUS_ROUTER_DRC_OUT") == 0 && buf != nullptr) {
            out_path_str = buf;
            std::free(buf);
        }
    }
#else
    if (const char* p = std::getenv("KR_BUS_ROUTER_DRC_OUT"); p != nullptr) out_path_str = p;
#endif
    if (!out_path_str.empty()) {
        std::ofstream ofs(out_path_str, std::ios::binary);
        REQUIRE(ofs.good());
        ofs << routed_pcb_text;
        ofs.close();
    }
}

TEST_CASE("bus_router: apply_pin_swaps_to_board atomic preflight rejects invalid swaps without mutation",
          "[bus_router]") {
    const PinSwapFixture fx = make_pin_swap_kicad_fixture();

    // Unknown net throws without mutating board.
    {
        Board b = fx.board;
        PinSwapPlan bad;
        bad.final_assignments.push_back({"U1", "1", "D3", "NO_SUCH_NET"});
        CHECK_THROWS_AS(apply_pin_swaps_to_board(b, bad), std::runtime_error);
        CHECK(b.pads[0].net == fx.board.pads[0].net);
    }
    // Wrong old_net throws without mutating board.
    {
        Board b = fx.board;
        PinSwapPlan bad;
        bad.final_assignments.push_back({"U1", "1", "D0", "D1"});
        CHECK_THROWS_AS(apply_pin_swaps_to_board(b, bad), std::runtime_error);
        CHECK(b.pads[0].net == fx.board.pads[0].net);
    }
    // Missing pad throws without mutating board.
    {
        Board b = fx.board;
        PinSwapPlan bad;
        bad.final_assignments.push_back({"U1", "99", "D3", "D0"});
        CHECK_THROWS_AS(apply_pin_swaps_to_board(b, bad), std::runtime_error);
        CHECK(b.pads[0].net == fx.board.pads[0].net);
    }
    // No-op empty plan succeeds cleanly.
    {
        Board b = fx.board;
        PinSwapPlan empty;
        CHECK_NOTHROW(apply_pin_swaps_to_board(b, empty));
    }
}

TEST_CASE("bus_router: untagged/glob Board-frame guides, crossing counter, via write-back, and no-op pin swap",
          "[bus_router][router]") {
    // 1. Untagged Board-frame guide (reversed endpoints) + single-net glob guide (non-bus:).
    const GuideFixture fx = make_user_guide_detour_fixture(/*tagged_with_label=*/false);
    {
        GuidePolyline untagged;
        untagged.guide_id = 10;
        untagged.layer = "User.Drawings";
        // Reversed orientation from P2 (22000, -5000) -> detour -> P1 (4000, -5000).
        untagged.pts_um = {{22000.0, -5000.0}, {22000.0, -14000.0}, {4000.0, -14000.0}, {4000.0, -5000.0}};
        untagged.total_length_um = 36000.0;

        GuidePolyline single_glob;
        single_glob.guide_id = 11;
        single_glob.layer = "User.Drawings";
        single_glob.tag = "SIG_PLA*";
        single_glob.matched_net = "SIG_PLA*";
        single_glob.pts_um = {{4000.0, -17000.0}, {22000.0, -17000.0}};
        single_glob.total_length_um = 18000.0;

        BusRouteOptions opt;
        opt.router_options.edge_clearance_um = 300.0;
        opt.router_options.grid_um = 200.0;
        opt.router_options.threads = 1;
        opt.enable_bus_corridors = false;
        opt.parse_pcb_guides = false;
        opt.extra_guides_board = {untagged, single_glob};

        const BusRouteResult res = route_with_bus_and_guides(fx.board, nullptr, opt);
        check_clean_and_connected(res.routed_board, res.route);
        CHECK(res.route.guide_polylines_applied == 2);
        CHECK(res.guide_metrics.size() == 2);
    }

    // 2. count_routed_bus_same_layer_crossings detects an explicit same-layer crossing.
    {
        const Board db = make_ddr_bus_congestion_board(false);
        const BusPlan bp = cluster_buses(db);
        REQUIRE_FALSE(bp.clusters.empty());
        REQUIRE(bp.clusters[0].members.size() >= 2);
        RouteResult synth;
        synth.nets.resize(db.nets.size());
        const int n0 = bp.clusters[0].members[0].net_id;
        const int n1 = bp.clusters[0].members[1].net_id;
        synth.nets[static_cast<std::size_t>(n0)].wires.push_back({0, 180.0, {{5000.0, 7000.0}, {15000.0, 9000.0}}});
        synth.nets[static_cast<std::size_t>(n1)].wires.push_back({0, 180.0, {{5000.0, 9000.0}, {15000.0, 7000.0}}});
        CHECK(count_routed_bus_same_layer_crossings(db, synth, bp) == 1);
    }

    // 3. write_routed_kicad_pcb emits routed vias cleanly + no-op pin swap keeps PCB verbatim.
    {
        const PinSwapFixture pfx = make_pin_swap_kicad_fixture();
        // Run allow-listed swap on U2 pins 1..2 AFTER swapping U1 (or run with already-aligned U1+U2
        // on FIXED_SIG/GND — use swapped PCB where U1 is already optimal -> 0 swaps!).
        SwappablePinGroup grp;
        grp.name = "BANK0";
        grp.kind = SwapGroupKind::PinGroup;
        grp.ref = "U1";
        grp.pads = {"1", "2", "3", "4"};
        const PinSwapPlan initial_plan = optimize_pin_swaps(pfx.pcb, {grp});
        const std::string optimal_text = apply_pin_swaps_to_pcb_text(pfx.pcb.raw_text, initial_plan);
        const KiCadPcb optimal_pcb = read_kicad_pcb(optimal_text);
        Board optimal_board = pfx.board;
        apply_pin_swaps_to_board(optimal_board, initial_plan);

        BusRouteOptions opt;
        opt.router_options.edge_clearance_um = 300.0;
        opt.router_options.grid_um = 250.0;
        opt.router_options.threads = 1;
        opt.enable_bus_corridors = false;
        opt.parse_pcb_guides = false;
        opt.swappable_pin_groups = {grp};
        opt.emit_updated_pcb_text = true;

        const BusRouteResult noop_res = route_with_bus_and_guides(optimal_board, &optimal_pcb, opt);
        CHECK(noop_res.pin_swap_plan.final_assignments.empty());
        REQUIRE(noop_res.updated_pcb_text.has_value());
        CHECK(*noop_res.updated_pcb_text == optimal_pcb.raw_text);

        // Inject a synthetic routed via on net 0 and verify write_routed_kicad_pcb emits it cleanly.
        RouteResult with_via = noop_res.route;
        REQUIRE_FALSE(optimal_board.vias.empty());
        with_via.nets[0].vias.push_back({0, {15000.0, -4000.0}});
        const std::string pcb_with_via_text = write_routed_kicad_pcb(optimal_board, with_via, optimal_pcb, true);
        const KiCadPcb pcb_with_via = read_kicad_pcb(pcb_with_via_text);
        CHECK(pcb_with_via.vias.size() == 1);
    }
}

// ===========================================================================
// 5. Code-review regression tests (per-net smoothing, per-net corridor flags,
//    ViaSpanRules in QFN escape, UBSan guide clamping, BusRouteOptions wiring)
// ===========================================================================

TEST_CASE("bus_router: per-net guide smoothing protects guided net while still smoothing unguided nets",
          "[bus_router][router]") {
    // Board with 1 guided net (SIG_DETOUR) + 1 unguided net (SIG_PLAIN) forced to jog around a
    // keepout corner so pull-tight produces measurable straightening on SIG_PLAIN.
    GuideFixture fx = make_user_guide_detour_fixture(/*tagged_with_label=*/true);
    // Add an F.Cu keepout obstacle squarely across SIG_PLAIN's straight line at y = -17000 so
    // SIG_PLAIN routes around it with grid staircases that pull-tight straightens.
    Keepout ko;
    ko.layer = 0;
    ko.kind = Keepout::Kind::All;
    ko.shape = Shape::polygon({{11000.0, -18200.0}, {15000.0, -18200.0}, {15000.0, -15800.0}, {11000.0, -15800.0}});
    fx.board.keepouts.push_back(ko);

    BusRouteOptions opt;
    opt.router_options.edge_clearance_um = 300.0;
    opt.router_options.grid_um = 200.0;
    opt.router_options.threads = 1;
    opt.router_options.cleanup = true;
    opt.enable_bus_corridors = false;
    opt.parse_pcb_guides = true;
    opt.flip_pcb_guides_y = true;
    opt.guide_corridor_options.mode = GuideCorridorMode::Hard;
    opt.guide_corridor_options.half_width_um = 800.0;
    opt.guide_corridor_options.hard_limit_um = 1500.0;

    const BusRouteResult res_clean = route_with_bus_and_guides(fx.board, &fx.pcb, opt);
    check_clean_and_connected(res_clean.routed_board, res_clean.route);
    CHECK(res_clean.route.connections_routed == res_clean.route.connections);
    CHECK(res_clean.route.guide_polylines_applied == 1);

    // Guided net SIG_DETOUR still preserves its U-detour down to y ~ -14000 um!
    double guided_min_y = 0.0;
    for (const auto& w : res_clean.route.nets[0].wires)
        for (const auto& pt : w.pts) guided_min_y = std::min(guided_min_y, pt.y);
    CHECK(guided_min_y <= -12500.0);
    CHECK(res_clean.guide_metrics.size() == 1);
    CHECK(res_clean.guide_metrics[0].within_hard_limit);

    // Unguided net SIG_PLAIN WAS smoothed by pull-tight (fewer segments or shorter length than cleanup=false,
    // and smoothing phase ran rather than being disabled board-wide!).
    bool saw_smoothing_phase = false;
    for (const auto& ph : res_clean.route.phases) {
        if (ph.name == "smoothing") saw_smoothing_phase = true;
    }
    CHECK(saw_smoothing_phase);

    BusRouteOptions opt_no_clean = opt;
    opt_no_clean.router_options.cleanup = false;
    const BusRouteResult res_raw = route_with_bus_and_guides(fx.board, &fx.pcb, opt_no_clean);
    check_clean_and_connected(res_raw.routed_board, res_raw.route);

    auto wire_len = [](const NetRoute& nr) {
        double len = 0.0;
        for (const auto& w : nr.wires)
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) len += norm(w.pts[k + 1] - w.pts[k]);
        return len;
    };
    auto seg_count = [](const NetRoute& nr) {
        std::size_t n = 0;
        for (const auto& w : nr.wires)
            if (w.pts.size() >= 2) n += w.pts.size() - 1;
        return n;
    };
    // Unguided net SIG_PLAIN (index 1) must have strictly shorter length or fewer segments with smoothing on.
    const bool unguided_smoothed =
        (wire_len(res_clean.route.nets[1]) < wire_len(res_raw.route.nets[1]) - 1e-3) ||
        (seg_count(res_clean.route.nets[1]) < seg_count(res_raw.route.nets[1]));
    CHECK(unguided_smoothed);
    // Guided net SIG_DETOUR (index 0) was untouched by pull-tight!
    CHECK(res_clean.route.nets[0].wires.size() == res_raw.route.nets[0].wires.size());
    CHECK(std::abs(wire_len(res_clean.route.nets[0]) - wire_len(res_raw.route.nets[0])) < 1e-3);
}

TEST_CASE("bus_router: Hard guide does not starve unguided net + expand_corridor per-net flags",
          "[bus_router][global]") {
    using kr::detail::GlobalGraph;
    using kr::detail::GlobalRouter;

    // 1. Direct GlobalRouter::expand_corridor check for per-net force_guided and tight_corridor flags.
    GlobalGraph g;
    g.nl = 1;
    g.nx = 8;
    g.ny = 8;
    g.cell_step_x = 4;
    g.cell_step_y = 4;
    g.child_nx = 32;
    g.child_ny = 32;
    g.cell_um = 1000.0;
    const std::vector<int> cpath = {
        static_cast<int>(g.nidx(0, 1, 3)), static_cast<int>(g.nidx(0, 2, 3)),
        static_cast<int>(g.nidx(0, 3, 3)), static_cast<int>(g.nidx(0, 4, 3)),
        static_cast<int>(g.nidx(0, 5, 3)),
    };
    const std::vector<uint8_t> hot(g.plane_cells(), 1);  // every cell congested
    std::vector<uint32_t> mark(g.plane_cells(), 0);
    std::vector<uint64_t> lpref(g.plane_cells(), 0);
    uint64_t ch = 0, lh = 0;
    int win_norm[4]{}, win_tight[4]{};
    const int marked_norm = GlobalRouter::expand_corridor(g, cpath, 1, mark, 1, ch, lpref, lh, win_norm, &hot, false, false);
    const int marked_tight_forced = GlobalRouter::expand_corridor(g, cpath, 1, mark, 2, ch, lpref, lh, win_tight, &hot, true, true);
    CHECK(marked_norm > 5);           // widened around congested trunk cells
    CHECK(marked_tight_forced == 1);  // force_guided returns 1 so guided detours are never skipped
    // Verify interior trunk cell (3, 4) was NOT marked in tight_corridor mode (rad=0 on interior!).
    CHECK(mark[g.cidx(3, 4)] != 2);
    CHECK(mark[g.cidx(3, 3)] == 2);

    // 2. Full routing check: unguided net routes freely around an all-layer obstacle even while
    //    another net has an active GuideCorridorMode::Hard guide.
    GuideFixture fx = make_user_guide_detour_fixture(/*tagged_with_label=*/true);
    Keepout wall;
    wall.layer = -1;  // all layers
    wall.kind = Keepout::Kind::All;
    wall.shape = Shape::polygon({{12000.0, -19500.0}, {14000.0, -19500.0}, {14000.0, -15500.0}, {12000.0, -15500.0}});
    fx.board.keepouts.push_back(wall);

    BusRouteOptions opt;
    opt.router_options.edge_clearance_um = 300.0;
    opt.router_options.grid_um = 200.0;
    opt.router_options.threads = 1;
    opt.enable_bus_corridors = false;
    opt.parse_pcb_guides = true;
    opt.flip_pcb_guides_y = true;
    opt.guide_corridor_options.mode = GuideCorridorMode::Hard;
    opt.guide_corridor_options.half_width_um = 800.0;
    opt.guide_corridor_options.hard_limit_um = 1500.0;

    const BusRouteResult res = route_with_bus_and_guides(fx.board, &fx.pcb, opt);
    check_clean_and_connected(res.routed_board, res.route);
    CHECK(res.route.connections_routed == res.route.connections);
    CHECK(res.route.nets[0].complete());
    CHECK(res.route.nets[1].complete());
    CHECK(res.guide_metrics.size() == 1);
    CHECK(res.guide_metrics[0].within_hard_limit);
}

TEST_CASE("bus_router: plan_qfn_underpad_escapes respects ViaSpanRules via_in_pad and stub limits",
          "[bus_router][router]") {
    Board b = make_dense_qfn_underpad_board();
    // Enforce ViaInPadPolicy forbidding via-in-pad on every pad + max_stub_layers = 0.
    // Place an extra same-net SMD pad right at the first escape site of QINT0 (net 16) so
    // via_in_pad_ok() actively hits and rejects that candidate via position.
    b.via_span_rules.via_in_pad.enforce = true;
    b.via_span_rules.via_in_pad.allow_global = false;
    b.via_span_rules.max_stub_layers = 0;
    {
        int qint0 = -1;
        for (std::size_t ni = 0; ni < b.nets.size(); ++ni)
            if (b.nets[ni].name == "QINT0") qint0 = static_cast<int>(ni);
        REQUIRE(qint0 >= 0);
        Pad blocker_pad;
        blocker_pad.ref = "TP_VIP";
        blocker_pad.pin = "1";
        blocker_pad.net = qint0;
        blocker_pad.pos = {11550.0, 11550.0};
        blocker_pad.copper.push_back({0, Shape::circle(blocker_pad.pos, 450.0)});
        const int new_pi = static_cast<int>(b.pads.size());
        b.pads.push_back(std::move(blocker_pad));
        b.nets[static_cast<std::size_t>(qint0)].pads.push_back(new_pi);
    }

    BusRouteOptions opt;
    opt.router_options.edge_clearance_um = 300.0;
    opt.router_options.grid_um = 150.0;
    opt.router_options.threads = 1;
    opt.enable_bus_corridors = false;
    opt.enable_qfn_underpad_escape = true;

    const BusRouteResult res = route_with_bus_and_guides(b, nullptr, opt);
    check_clean_and_connected(res.routed_board, res.route);
    CHECK(res.route.connections_routed == res.route.connections);
    // Validate zero ViaSpanRules / via-in-pad / stub-span violations!
    const auto span_issues = validate_via_span_rules(res.routed_board, res.route);
    INFO("span_issues=" << span_issues.size() << (span_issues.empty() ? "" : (" first: " + span_issues.front().message)));
    CHECK(span_issues.empty());

    // When enforce_drill_pairs is active with no matching rule, QFN escape safely emits 0 illegal vias.
    Board b_strict = make_dense_qfn_underpad_board();
    b_strict.via_span_rules.enforce_drill_pairs = true;
    b_strict.via_span_rules.drill_pairs.clear();
    const BusRouteResult res_strict = route_with_bus_and_guides(b_strict, nullptr, opt);
    check_clean_and_connected(res_strict.routed_board, res_strict.route);
}

TEST_CASE("bus_router: GlobalRouter::search_coarse safely handles NaN, Inf, and extreme guide coordinates",
          "[bus_router][global]") {
    using kr::detail::GlobalGraph;
    using kr::detail::GlobalNetInput;
    using kr::detail::GlobalRouter;

    GlobalGraph g;
    g.nl = 1;
    g.nx = 8;
    g.ny = 6;
    g.cell_step_x = 4;
    g.cell_step_y = 4;
    g.child_nx = 32;
    g.child_ny = 24;
    g.cell_um = 1000.0;
    g.fine_g = 250.0;
    g.origin_x = 0.0;
    g.origin_y = 0.0;
    g.via_cost = 4.0f;
    g.layer_h_cost = {1.0f};
    g.layer_v_cost = {1.0f};
    g.cap_x.assign(g.node_count(), 2.0f);
    g.cap_y.assign(g.node_count(), 2.0f);
    g.cap_v.assign(g.plane_cells(), 0.0f);

    GuidePolyline extreme;
    extreme.guide_id = 99;
    extreme.layer = "User.Drawings";
    extreme.pts_um = {
        {std::numeric_limits<double>::quiet_NaN(), 2500.0},
        {std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()},
        {-1e30, 1e30},
        {500.0, 2500.0},
        {7500.0, 2500.0},
    };
    extreme.total_length_um = 7000.0;

    GlobalNetInput in;
    in.net_id = 0;
    in.track_demand = 1.0f;
    in.allow_via = false;
    in.pad_cells = {{static_cast<int>(g.nidx(0, 0, 2))}, {static_cast<int>(g.nidx(0, 7, 2))}};
    in.pad_pos = {{500.0, 2500.0}, {7500.0, 2500.0}};
    in.guide = &extreme;
    in.guide_opt.mode = GuideCorridorMode::Soft;

    GlobalRouter gr;
    gr.init(g);
    gr.route_all({in}, {0}, 4);
    REQUIRE(gr.route_of(0) != nullptr);
    CHECK_FALSE(gr.route_of(0)->pad_paths[1].empty());
}

TEST_CASE("bus_router: BusRouteOptions::optimize_stub_layers=false and guide_endpoint_match_tol_um are honored",
          "[bus_router][router]") {
    // 1. optimize_stub_layers = false prevents GridRouter from performing stub layer swaps.
    {
        const Board b = make_ddr_bus_congestion_board(/*invert_pair=*/true);
        BusRouteOptions opt;
        opt.router_options.edge_clearance_um = 300.0;
        opt.router_options.grid_um = 200.0;
        opt.router_options.threads = 1;
        opt.enable_bus_corridors = true;
        opt.bus_options.endpoint_radius_um = 3500.0;
        opt.bus_options.min_cluster_size = 3;
        opt.optimize_stub_layers = false;

        const BusRouteResult res = route_with_bus_and_guides(b, nullptr, opt);
        check_clean_and_connected(res.routed_board, res.route);
        CHECK(res.route.bus_clusters_planned >= 1);
        CHECK(res.route.bus_stub_layer_swaps == 0);
    }

    // 2. guide_endpoint_match_tol_um is forwarded into measure_guide_adherence().
    {
        const GuideFixture fx = make_user_guide_detour_fixture(/*tagged_with_label=*/false);
        GuidePolyline offset_guide;
        offset_guide.guide_id = 42;
        offset_guide.layer = "User.Drawings";
        // Endpoints sit 1200 um away from P1 (4000, -5000) and P2 (22000, -5000).
        offset_guide.pts_um = {{4000.0, -6200.0}, {4000.0, -14000.0}, {22000.0, -14000.0}, {22000.0, -6200.0}};
        offset_guide.total_length_um = 33600.0;

        BusRouteOptions tight_tol;
        tight_tol.router_options.edge_clearance_um = 300.0;
        tight_tol.router_options.grid_um = 200.0;
        tight_tol.router_options.threads = 1;
        tight_tol.enable_bus_corridors = false;
        tight_tol.parse_pcb_guides = false;
        tight_tol.extra_guides_board = {offset_guide};
        tight_tol.guide_endpoint_match_tol_um = 500.0;  // < 1200 um -> no match in measure_guide_adherence
        const BusRouteResult res_tight = route_with_bus_and_guides(fx.board, nullptr, tight_tol);
        CHECK(res_tight.guide_metrics.empty());

        BusRouteOptions wide_tol = tight_tol;
        wide_tol.guide_endpoint_match_tol_um = 2000.0;  // > 1200 um -> matches SIG_DETOUR!
        const BusRouteResult res_wide = route_with_bus_and_guides(fx.board, nullptr, wide_tol);
        REQUIRE(res_wide.guide_metrics.size() == 1);
        CHECK(res_wide.guide_metrics[0].net_name == "SIG_DETOUR");
    }
}

namespace {

// 2-layer bus fixture (4 parallel nets BUS0..BUS3, 5 connections) whose default order strands
// its last member (BUS3) while the reversed lane order completes all 5 connections cleanly.
Board make_stranded_last_bus_member_board() {
    BoardSpec s;
    s.w = 18000;
    s.h = 12000;
    s.layers = 2;
    s.width = 200;
    s.clearance = 200;
    s.extra_library = smd_pad_lib(2, 500.0);

    // 4 parallel bus nets BUS0..BUS3 clustered as one bus (1200 um endpoint spacing).
    // BUS2 has a small tap pad right next to BL2 (connections = 2), while BUS3 has connections = 1.
    // On default wide-batch pass 0, both BUS2 and BUS3 greedily claim the single-track F.Cu upper
    // corridor (y=8600) and its 1-track gates at x=5400 and x=12600. During endgame settlement,
    // BUS3 (connections=1 < BUS2's 2) is settled first while BUS2 still seals both gates and the
    // slot, leaving BUS3 stranded (4/5 routed). With --bus-lane-orders, Reversed routes BUS3 first
    // on pass 0 with pres=0.5; BUS2 sees BUS3 stamped along the entire upper corridor and cleanly
    // takes the lower bypass on pass 0, completing all 5/5 connections with zero violations.
    const double ys[4] = {4800.0, 6000.0, 7200.0, 8600.0};
    const double xl[4] = {2800.0, 2900.0, 3000.0, 3400.0};
    const double xr[4] = {15200.0, 15100.0, 15000.0, 14600.0};
    for (int i = 0; i < 4; ++i) {
        const std::string rl = "BL" + std::to_string(i);
        const std::string rr = "BR" + std::to_string(i);
        s.comps.push_back({"S1", rl, xl[i], ys[i]});
        s.comps.push_back({"S1", rr, xr[i], ys[i]});
        if (i == 2) {
            s.comps.push_back({"S1", "BT2", 4200.0, 7200.0});
            s.nets.push_back({"BUS2", {rl + "-1", "BT2-1", rr + "-1"}});
        } else {
            s.nets.push_back({"BUS" + std::to_string(i), {rl + "-1", rr + "-1"}});
        }
    }

    // Upper corridor at y in [8200, 9000] (800 um tall: fits 1 track on F.Cu; B.Cu blocked inside).
    // Two 1-track gates at x in [5000, 5800] and x in [12200, 13000] connect the upper corridor
    // to the lower half (y < 7800), where a wide lower bypass at y in [600, 2800] crosses the
    // center barrier at x in [8400, 9600].
    s.extra_structure =
        // Top cap above upper corridor across whole board (y: 9000..12000) on both layers
        "    (keepout \"\" (polygon F.Cu 0 0 9000 18000 9000 18000 12000 0 12000))\n"
        "    (keepout \"\" (polygon B.Cu 0 0 9000 18000 9000 18000 12000 0 12000))\n"
        // Block B.Cu throughout upper corridor (y: 7800..9000) so only 1 F.Cu track fits
        "    (keepout \"\" (polygon B.Cu 0 0 7800 18000 7800 18000 9000 0 9000))\n"
        // F.Cu divider at y in [7800, 8200] with 1-track gates at x in [5000, 5800] and [12200, 13000]
        "    (keepout \"\" (polygon F.Cu 0 0 7800 5000 7800 5000 8200 0 8200))\n"
        "    (keepout \"\" (polygon F.Cu 0 5800 7800 12200 7800 12200 8200 5800 8200))\n"
        "    (keepout \"\" (polygon F.Cu 0 13000 7800 18000 7800 18000 8200 13000 8200))\n"
        // Center barrier at x in [8400, 9600], y in [2800, 7800] on both layers (leaves lower bypass y=600..2800)
        "    (keepout \"\" (polygon F.Cu 0 8400 2800 9600 2800 9600 7800 8400 7800))\n"
        "    (keepout \"\" (polygon B.Cu 0 8400 2800 9600 2800 9600 7800 8400 7800))\n"
        // Bottom cap (y: 0..600) across center barrier on both layers
        "    (keepout \"\" (polygon F.Cu 0 8400 0 9600 0 9600 600 8400 600))\n"
        "    (keepout \"\" (polygon B.Cu 0 8400 0 9600 0 9600 600 8400 600))\n";
    return read_dsn(make_dsn(s));
}

}  // namespace

TEST_CASE("bus_lane_orders: bound the work for all buses in one order", "[bus_router][router]") {
    using grid_router::bus_lane_order_budget;
    RouteResult base;
    base.expansions = 710'020'715;
    // Use the PolarFire total and negotiation count with synthetic phases.
    base.phases.resize(3);
    base.phases[0].name = "negotiate 1";
    base.phases[0].expansions = 430'875'123;
    base.phases[1].name = "endgame";
    base.phases[1].expansions = 120'000'000;
    base.phases[2].name = "mask claims, discarded: negotiate 1";
    base.phases[2].expansions = 159'145'592;
    CHECK(bus_lane_order_budget(base, 362, 14) == 506'800'000);
    CHECK(bus_lane_order_budget(base, 161, 14) == base.expansions);
    CHECK(bus_lane_order_budget(base, 362, 6) == base.expansions);
    CHECK(bus_lane_order_budget(base, std::numeric_limits<long long>::max(), 8) == base.expansions);

    base.phases[0].coarse_expansions = 20'000'000;
    CHECK(bus_lane_order_budget(base, 162, 8) == 410'875'123);
    base.expansions = 0;
    base.phases.clear();
    CHECK(bus_lane_order_budget(base, 162, 8) == 2'000'000);
}

TEST_CASE("bus_lane_orders: deterministic lane-order permutations and ranking", "[bus_router][bus_guidance]") {
    BusCluster empty;
    CHECK(compute_bus_lane_order(empty, BusLaneOrder::Default).empty());
    CHECK(compute_bus_lane_order(empty, BusLaneOrder::Reversed).empty());
    CHECK(compute_bus_lane_order(empty, BusLaneOrder::OutsideIn).empty());
    CHECK(compute_bus_lane_order(empty, BusLaneOrder::PadRowPosition).empty());

    CHECK(std::string(bus_lane_order_name(BusLaneOrder::Default)) == "middle-out");
    CHECK(std::string(bus_lane_order_name(BusLaneOrder::Reversed)) == "reversed");
    CHECK(std::string(bus_lane_order_name(BusLaneOrder::OutsideIn)) == "outside-in");
    CHECK(std::string(bus_lane_order_name(BusLaneOrder::PadRowPosition)) == "pad-row-position");

    // 5-member bus with staggered start pads so PadRowPosition differs from transverse mean order.
    BusCluster cl;
    cl.start_centroid_um = {0.0, 0.0};
    cl.end_centroid_um = {10000.0, 0.0};
    cl.axis = {1.0, 0.0};
    cl.perp = {0.0, 1.0};
    const double sy[5] = {2000.0, -2000.0, 0.0, 0.0, 1000.0};
    const double sx[5] = {0.0, 0.0, 500.0, -500.0, 0.0};
    for (int i = 0; i < 5; ++i) {
        BusMember m;
        m.net_id = i;
        m.net_name = "D" + std::to_string(i);
        m.start_pad.pos_um = {sx[i], sy[i]};
        m.end_pad.pos_um = {10000.0, static_cast<double>(i) * 1000.0};
        cl.members.push_back(std::move(m));
    }

    // Default fallback when middle_out_order is empty.
    const auto def_ord = compute_bus_lane_order(cl, BusLaneOrder::Default);
    CHECK(def_ord == std::vector<std::size_t>{2, 3, 1, 4, 0});
    cl.middle_out_order = def_ord;
    CHECK(compute_bus_lane_order(cl, BusLaneOrder::Default) == def_ord);

    CHECK(compute_bus_lane_order(cl, BusLaneOrder::Reversed) == std::vector<std::size_t>{4, 3, 2, 1, 0});
    CHECK(compute_bus_lane_order(cl, BusLaneOrder::OutsideIn) == std::vector<std::size_t>{0, 4, 1, 3, 2});
    // PadRowPosition: sy = {-2000 (1), 0 with sx=500 (2), 0 with sx=-500 (3), 1000 (4), 2000 (0)}.
    CHECK(compute_bus_lane_order(cl, BusLaneOrder::PadRowPosition) == std::vector<std::size_t>{1, 2, 3, 4, 0});

    // Exact coordinate tie-breaks in PadRowPosition fall through to net_name, net_id, then index.
    BusCluster tie_cl = cl;
    tie_cl.members.resize(4);
    for (int i = 0; i < 4; ++i) {
        tie_cl.members[static_cast<std::size_t>(i)].start_pad.pos_um = {0.0, 0.0};
    }
    tie_cl.members[0].net_name = "B";
    tie_cl.members[0].net_id = 10;
    tie_cl.members[1].net_name = "A";
    tie_cl.members[1].net_id = 5;
    tie_cl.members[2].net_name = "A";
    tie_cl.members[2].net_id = 2;
    tie_cl.members[3].net_name = "A";
    tie_cl.members[3].net_id = 2;
    CHECK(compute_bus_lane_order(tie_cl, BusLaneOrder::PadRowPosition) == std::vector<std::size_t>{2, 3, 1, 0});

    // Fixed deterministic ranking: violations -> routed -> vias -> quantized track_mm -> index.
    BusLaneOrderAttemptReport a{0, "default", 10, 12, 0, 4, 100.0, 5000, false};
    BusLaneOrderAttemptReport b{1, "reversed", 11, 12, 1, 2, 50.0, 5000, false};
    CHECK(bus_lane_order_better(a, b));   // 0 violations beats 1 violation
    CHECK_FALSE(bus_lane_order_better(b, a));

    b.violations = 0;
    CHECK(bus_lane_order_better(b, a));   // 11 routed beats 10 routed
    b.routed = 10;
    CHECK(bus_lane_order_better(b, a));   // 2 vias beats 4 vias
    b.vias = 4;
    CHECK(bus_lane_order_better(b, a));   // 50 mm beats 100 mm
    b.track_mm = 100.0;
    CHECK(bus_lane_order_better(a, b));   // lower index wins exact tie
    b.track_mm = std::numeric_limits<double>::quiet_NaN();
    CHECK(bus_lane_order_better(a, b));   // finite track_mm beats non-finite
}

TEST_CASE("bus_lane_orders: reject a portfolio size above one before the CLI reads the board",
          "[bus_router][cli]") {
    std::ostringstream out, err;
    const int rc = run_cli({"--input", "missing.dsn", "--output", "bus.ses",
                            "--bus-lane-orders", "--portfolio", "2"}, out, err);
    CHECK(rc == kExitUsage);
    CHECK(err.str() == "error: Do not use --bus-lane-orders with --portfolio values above 1.\n");
    CHECK(out.str().empty());
}

TEST_CASE("bus_lane_orders: opt-in alternatives, 1t == 4t determinism, no-bus passthrough, and CLI report",
          "[bus_router][router]") {
    const Board b = make_stranded_last_bus_member_board();

    // 1. Flag off stays 100% byte-identical across repeated calls and thread counts, and under
    //    single-pass negotiation strands the last bus member (BUS3: 4/5 routed).
    RouterOptions off1;
    off1.edge_clearance_um = 300.0;
    off1.grid_um = 200.0;
    off1.threads = 1;
    off1.max_iterations = 1;
    off1.repair_rounds = 0;
    off1.bus_lane_orders = false;
    const RouteResult r_off1 = route_board(b, off1);
    RouterOptions off4 = off1;
    off4.threads = 4;
    const RouteResult r_off4 = route_board(b, off4);
    check_bit_identical(b, r_off1, r_off4);
    CHECK_FALSE(r_off1.bus_lane_orders.enabled);
    CHECK(r_off1.connections == 5);
    CHECK(r_off1.connections_routed < r_off1.connections);

    // 2. Opt-in --bus-lane-orders: reversed lane order completes all 5/5 connections, 1t == 4t
    //    byte-identical, zero verifier violations, and every net copper-connected.
    RouterOptions on1 = off1;
    on1.bus_lane_orders = true;
    const RouteResult r_on1 = route_board(b, on1);
    RouterOptions on4 = on1;
    on4.threads = 4;
    const RouteResult r_on4 = route_board(b, on4);

    check_clean_and_connected(b, r_on1);
    check_bit_identical(b, r_on1, r_on4);
    CHECK(r_on1.bus_lane_orders.enabled);
    CHECK(r_on1.bus_lane_orders.clusters >= 1);
    CHECK(r_on1.connections_routed == r_on1.connections);
    CHECK(r_on1.connections_routed > r_off1.connections_routed);
    CHECK(r_on1.bus_lane_orders.winner_index == 2);
    CHECK(r_on1.bus_lane_orders.winner_label == "reversed");
    CHECK(r_on1.bus_lane_orders.attempts.size() == 5);
    // Item 293. Check the work for all five orders.
    CHECK(r_on1.bus_lane_orders.budget_per_order == 2'000'000);
    const auto repeat = route_board(b, on1);
    check_bit_identical(b, r_on1, repeat);
    for (const auto* other : {&repeat, &r_on4}) {
        const auto& report = other->bus_lane_orders;
        CHECK(report.budget_per_order == r_on1.bus_lane_orders.budget_per_order);
        CHECK(report.winner_index == r_on1.bus_lane_orders.winner_index);
        CHECK(report.winner_label == r_on1.bus_lane_orders.winner_label);
        REQUIRE(report.attempts.size() == r_on1.bus_lane_orders.attempts.size());
        for (std::size_t i = 0; i < report.attempts.size(); ++i) {
            const auto& expected = r_on1.bus_lane_orders.attempts[i];
            const auto& actual = report.attempts[i];
            CHECK(actual.label == expected.label);
            CHECK(actual.expansions == expected.expansions);
            CHECK(actual.budget_stopped == expected.budget_stopped);
            CHECK(actual.routed == expected.routed);
        }
    }

    // 3. Pass-boundary expansion limit is deterministic across 1t == 4t, stays false when a pass
    //    converges with zero remaining conflicts, and fires when conflicts remain.
    RouterOptions bud1 = off1;
    bud1.max_iterations = 5;
    bud1.bus_lane_order_override_active = true;
    bud1.bus_lane_order = BusLaneOrder::Reversed;
    bud1.bus_serial_pass0 = true;
    bud1.pass_expansions_budget = 1;  // Reversed converges on pass 1 with 0 conflicts
    const RouteResult rb1 = route_board(b, bud1);
    RouterOptions bud4 = bud1;
    bud4.threads = 4;
    const RouteResult rb4 = route_board(b, bud4);
    check_bit_identical(b, rb1, rb4);
    check_clean_and_connected(b, rb1);
    CHECK_FALSE(rb1.pass_budget_stopped);

    // On a conflicting pass, pass_expansions_budget stops negotiation cleanly and deterministically.
    RouterOptions stop1 = off1;
    stop1.max_iterations = 5;
    stop1.bus_lane_order_override_active = true;
    stop1.bus_lane_order = BusLaneOrder::Default;
    stop1.bus_serial_pass0 = true;
    stop1.pass_expansions_budget = 1;
    const RouteResult rs1 = route_board(b, stop1);
    RouterOptions stop4 = stop1;
    stop4.threads = 4;
    const RouteResult rs4 = route_board(b, stop4);
    check_bit_identical(b, rs1, rs4);
    CHECK(rs1.pass_budget_stopped);
    CHECK(rs1.iterations == 1);

    // 4. Board with no bus cluster (< 3 nets) takes zero-overhead passthrough.
    BoardSpec small_spec;
    small_spec.w = 12000;
    small_spec.h = 8000;
    small_spec.layers = 2;
    small_spec.width = 200;
    small_spec.clearance = 200;
    small_spec.extra_library = smd_pad_lib(2, 500.0);
    small_spec.comps = {{"S1", "A0", 2000, 4000}, {"S1", "A1", 10000, 4000}};
    small_spec.nets = {{"SIG0", {"A0-1", "A1-1"}}};
    const Board small_board = read_dsn(make_dsn(small_spec));
    RouterOptions small_off;
    small_off.edge_clearance_um = 300.0;
    small_off.grid_um = 200.0;
    small_off.threads = 1;
    const RouteResult small_r0 = route_board(small_board, small_off);
    RouterOptions small_on = small_off;
    small_on.bus_lane_orders = true;
    const RouteResult small_r1 = route_board(small_board, small_on);
    check_bit_identical(small_board, small_r0, small_r1);
    CHECK(small_r1.bus_lane_orders.enabled);
    CHECK(small_r1.bus_lane_orders.clusters == 0);
    CHECK(small_r1.bus_lane_orders.attempts.empty());

    // 5. The CLI writes the bus lane orders to the report with --portfolio 1.
    const std::filesystem::path tmp =
        std::filesystem::temp_directory_path() / "kr_test_bus_lane_orders_cli";
    std::error_code ec;
    std::filesystem::remove_all(tmp, ec);
    REQUIRE(!ec);
    std::filesystem::create_directories(tmp);
    const std::filesystem::path dsn_p = tmp / "bus.dsn";
    const std::filesystem::path ses_p = tmp / "bus.ses";
    const std::filesystem::path rep_p = tmp / "bus.json";
    {
        BoardSpec s;
        s.w = 18000;
        s.h = 14000;
        s.layers = 2;
        s.width = 200;
        s.clearance = 200;
        s.extra_library = smd_pad_lib(2, 500.0);
        for (int i = 0; i < 4; ++i) {
            s.comps.push_back({"S1", "L" + std::to_string(i), 3000.0, 4000.0 + i * 1200.0});
            s.comps.push_back({"S1", "R" + std::to_string(i), 15000.0, 4000.0 + i * 1200.0});
            s.nets.push_back({"B" + std::to_string(i), {"L" + std::to_string(i) + "-1", "R" + std::to_string(i) + "-1"}});
        }
        std::ofstream f(dsn_p, std::ios::binary);
        f << make_dsn(s);
        f.close();
        REQUIRE(f);
    }
    std::ostringstream out_s, err_s;
    const int rc = run_cli(
        {"--input", dsn_p.string(), "--output", ses_p.string(), "--report", rep_p.string(),
         "--portfolio", "1", "--bus-lane-orders", "--grid-um", "200", "--threads", "1"},
        out_s, err_s);
    CHECK(rc == 0);
    std::ifstream rf(rep_p);
    std::ostringstream rep_buf;
    rep_buf << rf.rdbuf();
    rf.close();
    const std::string rep_json = rep_buf.str();
    CHECK(rep_json.find("\"bus_lane_orders\"") != std::string::npos);
    CHECK(rep_json.find("\"winner_label\"") != std::string::npos);
    std::filesystem::remove_all(tmp, ec);
    REQUIRE(!ec);
    REQUIRE(!std::filesystem::exists(tmp));

    // 6. Cooperative cancel stops before running extra alternatives, and mid-loop cancel stops cleanly.
    RouterOptions cancel_opt = on1;
    cancel_opt.cancel = []() { return true; };
    cancel_opt.cancel_poll_ms = 0;
    const RouteResult r_cancel = route_board(b, cancel_opt);
    CHECK(r_cancel.bus_lane_orders.enabled);
    CHECK(r_cancel.bus_lane_orders.attempts.size() == 1);

    int base_polls = 0;
    RouterOptions probe_opt = off1;
    probe_opt.cancel_poll_ms = 0;
    probe_opt.cancel = [&]() {
        ++base_polls;
        return false;
    };
    (void)route_board(b, probe_opt);
    int mid_polls = 0;
    RouterOptions mid_cancel = on1;
    mid_cancel.cancel_poll_ms = 0;
    mid_cancel.cancel = [&]() { return ++mid_polls > base_polls + 2; };
    const RouteResult r_mid = route_board(b, mid_cancel);
    CHECK(r_mid.bus_lane_orders.enabled);
    CHECK(r_mid.stopped_early);
    CHECK(r_mid.bus_lane_orders.attempts.size() >= 1);
    CHECK(r_mid.bus_lane_orders.attempts.size() < 5);

    // Non-bus net alongside a bus cluster exercises mixed wave batching in bus_serial_pass0.
    BoardSpec mixed;
    mixed.w = 18000;
    mixed.h = 12000;
    mixed.layers = 2;
    mixed.width = 200;
    mixed.clearance = 200;
    mixed.extra_library = smd_pad_lib(2, 500.0);
    for (int i = 0; i < 4; ++i) {
        mixed.comps.push_back({"S1", "ML" + std::to_string(i), 2800.0, 4800.0 + i * 1200.0});
        mixed.comps.push_back({"S1", "MR" + std::to_string(i), 15200.0, 4800.0 + i * 1200.0});
        mixed.nets.push_back({"MB" + std::to_string(i), {"ML" + std::to_string(i) + "-1", "MR" + std::to_string(i) + "-1"}});
    }
    mixed.comps.push_back({"S1", "AUX0", 2800.0, 1400.0});
    mixed.comps.push_back({"S1", "AUX1", 15200.0, 1400.0});
    mixed.nets.push_back({"AUX_SIG", {"AUX0-1", "AUX1-1"}});
    const Board mixed_board = read_dsn(make_dsn(mixed));
    RouterOptions mixed_opt = off1;
    mixed_opt.bus_lane_order_override_active = true;
    mixed_opt.bus_lane_order = BusLaneOrder::Reversed;
    mixed_opt.bus_serial_pass0 = true;
    const RouteResult mixed_res = route_board(mixed_board, mixed_opt);
    check_clean_and_connected(mixed_board, mixed_res);
    CHECK(mixed_res.connections_routed == 5);
}

TEST_CASE("item278: guide corridor reports longer-side adherence and departure causes deterministically",
          "[item278][bus_router][router]") {
    // 1. Obstacle between two pads; User.Drawings guide goes around on the longer bottom side.
    const GuideFixture fx = make_user_guide_detour_fixture(/*tagged_with_label=*/true);
    {
        BusRouteOptions opt;
        opt.router_options.edge_clearance_um = 300.0;
        opt.router_options.grid_um = 200.0;
        opt.router_options.threads = 1;
        opt.enable_bus_corridors = false;
        opt.parse_pcb_guides = true;
        opt.flip_pcb_guides_y = true;
        opt.guide_corridor_options.mode = GuideCorridorMode::Soft;
        opt.guide_corridor_options.half_width_um = 1500.0;
        opt.guide_corridor_options.hard_limit_um = 2000.0;

        const BusRouteResult res = route_with_bus_and_guides(fx.board, &fx.pcb, opt);
        check_clean_and_connected(res.routed_board, res.route);
        const auto reports = analyze_guide_corridors(res.routed_board, res.route, res.applied_guides,
                                                     opt.guide_corridor_options, 300.0, true);
        REQUIRE(reports.size() == 1);
        CHECK(reports[0].net_name == "SIG_DETOUR");
        CHECK(reports[0].guide_layer == "User.Drawings");
        CHECK(reports[0].mode == "soft");
        CHECK(reports[0].stayed_in_corridor);
        CHECK(reports[0].departures.empty());
        CHECK(reports[0].wire_samples_checked > 0);
    }

    // 2. Synthetic departure cause checks: board_edge, keepout, obstacle_clearance, via_transition,
    //    and corridor_width_exceeded.
    auto make_base_board = []() {
        Board b;
        b.layers.push_back({"F.Cu", false});
        b.layers.push_back({"B.Cu", false});
        b.boundaries.push_back({{0, 0}, {30000, 0}, {30000, -20000}, {0, -20000}});
        b.default_width = 250.0;
        b.default_clearance = 200.0;
        ViaPadstack vp;
        vp.name = "V";
        vp.diameter = 600.0;
        vp.drill = 300.0;
        b.vias.push_back(vp);
        Net n0;
        n0.name = "SIG";
        n0.width = 250.0;
        n0.clearance = 200.0;
        b.nets.push_back(n0);
        Net n1;
        n1.name = "BLK";
        n1.width = 250.0;
        n1.clearance = 200.0;
        b.nets.push_back(n1);
        return b;
    };

    auto make_detour_result = [](bool with_via, bool with_other_net_wire) {
        RouteResult r;
        r.nets.resize(2);
        RoutedWire w;
        w.layer = 0;
        w.width = 250.0;
        // Leaves y=-10000 corridor up to y=-7000 around x=15000 (deviation 3000 um > 500 um).
        w.pts = {{4000, -10000}, {12000, -10000}, {13000, -7000}, {17000, -7000}, {18000, -10000}, {26000, -10000}};
        r.nets[0].wires.push_back(w);
        if (with_via) {
            RoutedVia v;
            v.pos = {15000, -7000};
            v.padstack = 0;
            r.nets[0].vias.push_back(v);
        }
        if (with_other_net_wire) {
            RoutedWire ow;
            ow.layer = 0;
            ow.width = 250.0;
            ow.pts = {{15000, -11000}, {15000, -9000}};
            r.nets[1].wires.push_back(ow);
            RoutedVia ov;
            ov.pos = {15200, -10000};
            ov.padstack = 0;
            r.nets[1].vias.push_back(ov);
        }
        return r;
    };

    GuidePolyline gp;
    gp.guide_id = 0;
    gp.layer = "User.Drawings";
    gp.matched_net = "SIG";
    gp.pts_um = {{4000, -10000}, {26000, -10000}};
    gp.total_length_um = 22000.0;

    GuideCorridorOptions gopt;
    gopt.mode = GuideCorridorMode::Soft;
    gopt.half_width_um = 500.0;
    gopt.hard_limit_um = 1000.0;

    // 2a. Keepout blocker.
    {
        Board b = make_base_board();
        Keepout ko;
        ko.kind = Keepout::Kind::All;
        ko.layer = 0;
        ko.name = "KO_RF";
        ko.shape = Shape::rect(14000, -11000, 16000, -9000);
        b.keepouts.push_back(ko);
        const RouteResult r = make_detour_result(false, false);
        const auto reps = analyze_guide_corridors(b, r, {gp}, gopt, 300.0, true);
        REQUIRE(reps.size() == 1);
        CHECK_FALSE(reps[0].stayed_in_corridor);
        REQUIRE(reps[0].departures.size() == 1);
        CHECK(reps[0].departures[0].cause == "keepout");
        CHECK(reps[0].departures[0].peak_um.y > 0.0);  // KiCad Y-down frame
        CHECK(reps[0].departures[0].max_deviation_um > 2500.0);
        CHECK(reps[0].departures[0].detail.find("keepout:KO_RF") != std::string::npos);
    }

    // 2b. Board cutout / board_edge blocker.
    {
        Board b = make_base_board();
        b.cutouts.push_back(Shape::rect(14000, -11000, 16000, -9000));
        const RouteResult r = make_detour_result(false, false);
        const auto reps = analyze_guide_corridors(b, r, {gp}, gopt, 300.0, true);
        REQUIRE(reps.size() == 1);
        REQUIRE(reps[0].departures.size() == 1);
        CHECK(reps[0].departures[0].cause == "board_edge");
        CHECK(reps[0].departures[0].detail.find("board edge") != std::string::npos);
    }

    // 2c. Obstacle clearance (pads + fixed wires + routed wires + vias of other net).
    {
        Board b = make_base_board();
        for (int i = 0; i < 4; ++i) {
            Pad p;
            p.ref = "U" + std::to_string(i + 1);
            p.pin = "1";
            p.net = 1;
            p.pos = {14500.0 + i * 300.0, -10000.0};
            p.copper.push_back({0, Shape::circle(p.pos, 300.0)});
            b.pads.push_back(p);
        }
        FixedWire fw;
        fw.net = 1;
        fw.layer = 0;
        fw.width = 250.0;
        fw.pts = {{14500, -10200}, {15500, -10200}};
        b.fixed_wires.push_back(fw);
        FixedVia fv;
        fv.net = 1;
        fv.padstack = 0;
        fv.pos = {15000, -10000};
        b.fixed_vias.push_back(fv);
        const RouteResult r = make_detour_result(false, true);
        const auto reps = analyze_guide_corridors(b, r, {gp}, gopt, 300.0, true);
        REQUIRE(reps.size() == 1);
        REQUIRE(reps[0].departures.size() == 1);
        CHECK(reps[0].departures[0].cause == "obstacle_clearance");
        CHECK(reps[0].departures[0].blockers.size() >= 4);
        CHECK(reps[0].departures[0].detail.find("obstacle clearance") != std::string::npos);
    }

    // 2d. Via transition departure.
    {
        Board b = make_base_board();
        const RouteResult r = make_detour_result(true, false);
        const auto reps = analyze_guide_corridors(b, r, {gp}, gopt, 300.0, true);
        REQUIRE(reps.size() == 1);
        REQUIRE(reps[0].departures.size() == 1);
        CHECK(reps[0].departures[0].cause == "via_transition");
        CHECK(reps[0].departures[0].detail.find("via") != std::string::npos);
    }

    // 2e. Corridor width exceeded with no blocker, plus Hard-mode limit check and adjacent span merge.
    {
        Board b = make_base_board();
        RouteResult r = make_detour_result(false, false);
        // Split the detour into two touching wires so the merge path is exercised.
        r.nets[0].wires.clear();
        r.nets[0].wires.push_back({0, 250.0, {{4000, -10000}, {12000, -10000}, {15000, -7000}}});
        r.nets[0].wires.push_back({0, 250.0, {{15000, -7000}, {18000, -10000}, {26000, -10000}}});
        GuideCorridorOptions hard_opt = gopt;
        hard_opt.mode = GuideCorridorMode::Hard;
        const auto reps = analyze_guide_corridors(b, r, {gp}, hard_opt, 300.0, false);
        REQUIRE(reps.size() == 1);
        CHECK(reps[0].mode == "hard");
        CHECK_FALSE(reps[0].within_hard_limit);
        REQUIRE(reps[0].departures.size() == 1);
        CHECK(reps[0].departures[0].cause == "corridor_width_exceeded");
        CHECK(reps[0].departures[0].peak_um.y < 0.0);  // unflipped Board Y-up frame
    }

    // 3. CLI end-to-end check: --guide-layer emits guide_corridor_reports in --report JSON and stdout.
    {
        const auto tmp = std::filesystem::temp_directory_path() / "kr_item278_cli_guide";
        std::error_code ec;
        std::filesystem::remove_all(tmp, ec);
        std::filesystem::create_directories(tmp, ec);
        const auto dsn_p = tmp / "board.dsn";
        const auto pcb_p = tmp / "board.kicad_pcb";
        const auto ses_p = tmp / "board.ses";
        const auto rep_p = tmp / "board.route.json";
        {
            std::ofstream f(pcb_p);
            f << fx.pcb.raw_text;
        }
        // Build DSN with a keepout right across the guide bottom segment so the route must depart!
        std::ostringstream dsn;
        dsn << "(pcb guide_dep\n"
            << "  (parser (string_quote \") (space_in_quoted_tokens on) (host_cad KiCad) (host_version 10))\n"
            << "  (resolution um 10)\n"
            << "  (unit um)\n"
            << "  (structure\n"
            << "    (layer F.Cu (type signal))\n"
            << "    (layer B.Cu (type signal))\n"
            << "    (boundary (path pcb 0 0 0 26000 0 26000 -20000 0 -20000 0 0))\n"
            << "    (keepout \"KO_BLOCK\" (polygon F.Cu 0 10000 -12000 16000 -12000 16000 -16000 10000 -16000))\n"
            << "    (keepout \"KO_BLOCK\" (polygon B.Cu 0 10000 -12000 16000 -12000 16000 -16000 10000 -16000))\n"
            << "    (via \"Via[0-1]_600:300_um\")\n"
            << "    (rule (width 200) (clearance 200))\n"
            << "  )\n"
            << "  (placement\n"
            << "    (component S1 (place P1 4000 -5000 front 0) (place P2 22000 -5000 front 0)\n"
            << "                  (place P3 4000 -17000 front 0) (place P4 22000 -17000 front 0))\n"
            << "  )\n"
            << "  (library\n"
            << "    (image S1 (pin SmdTop 1 0 0))\n"
            << "    (padstack SmdTop (shape (circle F.Cu 600)) (attach off))\n"
            << "    (padstack \"Via[0-1]_600:300_um\" (shape (circle F.Cu 600)) (shape (circle B.Cu 600)) (attach off))\n"
            << "  )\n"
            << "  (network\n"
            << "    (net SIG_DETOUR (pins P1-1 P2-1))\n"
            << "    (net SIG_PLAIN (pins P3-1 P4-1))\n"
            << "    (class kicad_default SIG_DETOUR SIG_PLAIN (circuit (use_via \"Via[0-1]_600:300_um\")) (rule (width 200) (clearance 200)))\n"
            << "  )\n"
            << "  (wiring)\n"
            << ")\n";
        {
            std::ofstream f(dsn_p);
            f << dsn.str();
        }
        std::ostringstream out_s, err_s;
        const int rc = run_cli(
            {"--input", dsn_p.string(), "--output", ses_p.string(), "--pcb-in", pcb_p.string(),
             "--guide-layer", "User.Drawings", "--guide-mode", "soft", "--report", rep_p.string(),
             "--grid-um", "200", "--threads", "1"},
            out_s, err_s);
        CHECK(rc == 0);
        std::ifstream rf(rep_p);
        std::ostringstream rep_buf;
        rep_buf << rf.rdbuf();
        rf.close();
        const std::string rep_json = rep_buf.str();
        CHECK(rep_json.find("\"guide_corridor_reports\"") != std::string::npos);
        CHECK(rep_json.find("\"stayed_in_corridor\": false") != std::string::npos);
        CHECK(rep_json.find("\"cause\": \"keepout\"") != std::string::npos);
        CHECK(out_s.str().find("guide corridor (SIG_DETOUR, User.Drawings):") != std::string::npos);
        std::filesystem::remove_all(tmp, ec);
    }
}


