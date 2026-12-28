// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "kr/bus_guidance.hpp"
#include "kr/bus_router.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/kicad_pcb.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

// Build a synthetic KiCad 10 (named-net) PCB with an 8-pin crossed bus (U1 <-> U2),
// a 4-channel crossed resistor array (RN1 between SRC and DST), a twisted differential
// pair (U3 <-> U4), an unswappable lock-pin net, a power rail (GND), plus comments and
// User.Drawings / User.Eco1 / F.SilkS graphics.
std::string build_synthetic_kicad10_pcb() {
    std::ostringstream os;
    os << "(kicad_pcb\n"
       << "\t(version 20260206)\n"
       << "\t(generator \"pcbnew\")\n"
       << "\t(generator_version \"10.0\")\n"
       << "\t# Preserve this exact header comment verbatim!\n"
       << "\t(layers\n"
       << "\t\t(0 \"F.Cu\" signal)\n"
       << "\t\t(2 \"B.Cu\" signal)\n"
       << "\t\t(5 \"F.SilkS\" user \"F.Silkscreen\")\n"
       << "\t\t(17 \"Dwgs.User\" user \"User.Drawings\")\n"
       << "\t\t(19 \"Cmts.User\" user \"User.Comments\")\n"
       << "\t\t(21 \"Eco1.User\" user \"User.Eco1\")\n"
       << "\t\t(23 \"Eco2.User\" user \"User.Eco2\")\n"
       << "\t\t(25 \"Edge.Cuts\" user)\n"
       << "\t)\n";

    // U1 at (10, 10): pads 1..8 vertically spaced 1.0 mm, plus pad 9 (LOCKED) and pad 10 (GND)
    // Connected in REVERSED order to U2 so all 8 pins cross!
    os << "\t(footprint \"Test:DIP10\"\n"
       << "\t\t(layer \"F.Cu\")\n"
       << "\t\t(at 10 10)\n"
       << "\t\t(property \"Reference\" \"U1\")\n"
       << "\t\t(property \"Value\" \"FPGA\")\n";
    for (int i = 0; i < 8; ++i) {
        const int rev_bit = 7 - i;
        os << "\t\t(pad \"" << (i + 1) << "\" smd rect (at 0 " << i
           << ") (size 0.5 0.5) (layers \"F.Cu\") (net \"D" << rev_bit << "\"))\n";
    }
    os << "\t\t(pad \"9\" smd rect (at 0 10) (size 0.5 0.5) (layers \"F.Cu\") (net \"LOCKED_SIG\"))\n"
       << "\t\t(pad \"10\" smd rect (at 0 11) (size 0.5 0.5) (layers \"F.Cu\") (net \"GND\"))\n"
       << "\t)\n";

    // U2 at (30, 10): pads 1..8 in normal order D0..D7, plus pad 9 (LOCKED_SIG) and pad 10 (GND)
    os << "\t(footprint \"Test:DIP10\"\n"
       << "\t\t(layer \"F.Cu\")\n"
       << "\t\t(at 30 10)\n"
       << "\t\t(property \"Reference\" \"U2\")\n"
       << "\t\t(property \"Value\" \"MEM\")\n";
    for (int i = 0; i < 8; ++i) {
        os << "\t\t(pad \"" << (i + 1) << "\" smd rect (at 0 " << i
           << ") (size 0.5 0.5) (layers \"F.Cu\") (net \"D" << i << "\"))\n";
    }
    os << "\t\t(pad \"9\" smd rect (at 0 10) (size 0.5 0.5) (layers \"F.Cu\") (net \"LOCKED_SIG\"))\n"
       << "\t\t(pad \"10\" smd rect (at 0 11) (size 0.5 0.5) (layers \"F.Cu\") (net \"GND\"))\n"
       << "\t)\n";

    // 4-channel resistor array RN1 at (20, 30):
    // channels (1,8), (2,7), (3,6), (4,5) vertically spaced by 1 mm; left pads at x=-1, right at x=+1.
    // Wired reversed (ch0->R3, ch1->R2, ch2->R1, ch3->R0) with SRC on left (x=10) and DST on right (x=30).
    os << "\t(footprint \"Test:R_Array4\"\n"
       << "\t\t(layer \"F.Cu\")\n"
       << "\t\t(at 20 30)\n"
       << "\t\t(property \"Reference\" \"RN1\")\n"
       << "\t\t(property \"Value\" \"33R\")\n";
    const int left_pads[4] = {1, 2, 3, 4};
    const int right_pads[4] = {8, 7, 6, 5};
    for (int c = 0; c < 4; ++c) {
        const int rev = 3 - c;
        os << "\t\t(pad \"" << left_pads[c] << "\" smd rect (at -1 " << c
           << ") (size 0.5 0.5) (layers \"F.Cu\") (net \"RA_IN" << rev << "\"))\n";
        os << "\t\t(pad \"" << right_pads[c] << "\" smd rect (at 1 " << c
           << ") (size 0.5 0.5) (layers \"F.Cu\") (net \"RA_OUT" << rev << "\"))\n";
    }
    os << "\t)\n";

    os << "\t(footprint \"Test:HDR4\"\n"
       << "\t\t(layer \"F.Cu\")\n"
       << "\t\t(at 10 30)\n"
       << "\t\t(property \"Reference\" \"J_SRC\")\n"
       << "\t\t(property \"Value\" \"SRC\")\n";
    for (int c = 0; c < 4; ++c) {
        os << "\t\t(pad \"" << (c + 1) << "\" smd rect (at 0 " << c
           << ") (size 0.5 0.5) (layers \"F.Cu\") (net \"RA_IN" << c << "\"))\n";
    }
    os << "\t)\n";

    os << "\t(footprint \"Test:HDR4\"\n"
       << "\t\t(layer \"F.Cu\")\n"
       << "\t\t(at 30 30)\n"
       << "\t\t(property \"Reference\" \"J_DST\")\n"
       << "\t\t(property \"Value\" \"DST\")\n";
    for (int c = 0; c < 4; ++c) {
        os << "\t\t(pad \"" << (c + 1) << "\" smd rect (at 0 " << c
           << ") (size 0.5 0.5) (layers \"F.Cu\") (net \"RA_OUT" << c << "\"))\n";
    }
    os << "\t)\n";

    // Twisted differential pair: U3 at (10, 45) has CLK_N at y=0, CLK_P at y=1;
    // U4 at (30, 45) has CLK_P at y=0, CLK_N at y=1 -> crossed!
    os << "\t(footprint \"Test:DIFF2\"\n"
       << "\t\t(layer \"F.Cu\")\n"
       << "\t\t(at 10 45)\n"
       << "\t\t(property \"Reference\" \"U3\")\n"
       << "\t\t(property \"Value\" \"TX\")\n"
       << "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"CLK_N\"))\n"
       << "\t\t(pad \"2\" smd rect (at 0 1) (size 0.5 0.5) (layers \"F.Cu\") (net \"CLK_P\"))\n"
       << "\t)\n"
       << "\t(footprint \"Test:DIFF2\"\n"
       << "\t\t(layer \"F.Cu\")\n"
       << "\t\t(at 30 45)\n"
       << "\t\t(property \"Reference\" \"U4\")\n"
       << "\t\t(property \"Value\" \"RX\")\n"
       << "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"CLK_P\"))\n"
       << "\t\t(pad \"2\" smd rect (at 0 1) (size 0.5 0.5) (layers \"F.Cu\") (net \"CLK_N\"))\n"
       << "\t)\n";

    // Unrelated graphic primitives on F.SilkS / F.Cu (must be ignored by user-layer guide parser)
    os << "\t(gr_line (start 0 0) (end 50 0) (layer \"F.SilkS\"))\n"
       << "\t(gr_line (start 0 5) (end 50 5) (layer \"F.Cu\"))\n"
       << "\t(gr_text \"SILK_LABEL\" (at 20 10) (layer \"F.SilkS\"))\n";

    // User.Drawings chained polyline (given out of order and reversed to verify deterministic chaining)
    os << "\t(gr_line (start 30 10) (end 22 14) (layer \"User.Drawings\"))\n"
       << "\t(gr_line (start 10 10) (end 16 14) (layer \"Dwgs.User\"))\n"
       << "\t(gr_arc (start 16 14) (mid 19 15.5) (end 22 14) (layer \"User.Drawings\"))\n"
       << "\t(gr_text \"net:D0\" (at 19 15) (layer \"User.Drawings\"))\n";

    // User.Eco1 polygon guide with text tag
    os << "\t(gr_poly (pts (xy 10 20) (xy 20 20) (xy 20 25) (xy 10 25)) (layer \"Eco1.User\"))\n"
       << "\t(gr_text \"bus:DDR_BYTE0\" (at 15 22) (layer \"User.Eco1\"))\n";

    // Untagged User.Comments guide connecting LOCKED_SIG endpoints (10,20) -> (30,20)
    os << "\t(gr_line (start 30 20) (end 20 22) (layer \"Cmts.User\"))\n"
       << "\t(gr_line (start 20 22) (end 10 20) (layer \"User.Comments\"))\n";

    // User.1 closed loop of lines + User.2 collinear arc + gr_poly with embedded arc
    os << "\t(gr_line (start 40 40) (end 44 40) (layer \"User.1\"))\n"
       << "\t(gr_line (start 44 40) (end 44 44) (layer \"User.1\"))\n"
       << "\t(gr_line (start 44 44) (end 40 44) (layer \"User.1\"))\n"
       << "\t(gr_line (start 40 44) (end 40 40) (layer \"User.1\"))\n"
       << "\t(gr_arc (start 50 10) (mid 55 10) (end 60 10) (layer \"User.2\"))\n"
       << "\t(gr_poly (pts (xy 50 20) (arc (start 50 20) (mid 52 22) (end 54 20)) (xy 52 18)) (layer \"User.3\"))\n";

    os << ")\n";
    return os.str();
}

// Legacy KiCad 8 numeric-net PCB for testing lossless numeric `(net <id> "<name>")` rewriting.
std::string build_legacy_numeric_pcb() {
    return "(kicad_pcb\r\n"
           "\t(version 20240108)\r\n"
           "\t(generator \"pcbnew\")\r\n"
           "\t(layers\r\n"
           "\t\t(0 \"F.Cu\" signal)\r\n"
           "\t\t(31 \"B.Cu\" signal)\r\n"
           "\t)\r\n"
           "\t(net 0 \"\")\r\n"
           "\t(net 1 \"SIG_A\")\r\n"
           "\t(net 2 \"SIG_B\")\r\n"
           "\t(footprint \"Test:P2\" (layer \"F.Cu\") (at 0 0)\r\n"
           "\t\t(fp_text reference \"U1\" (at 0 0) (layer \"F.SilkS\"))\r\n"
           "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net 2 \"SIG_B\"))\r\n"
           "\t\t(pad \"2\" smd rect (at 0 2) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"SIG_A\"))\r\n"
           "\t\t(pad \"3\" smd rect (at 0 4) (size 0.5 0.5) (layers \"F.Cu\"))\r\n"
           "\t)\r\n"
           "\t(footprint \"Test:P2\" (layer \"F.Cu\") (at 10 0)\r\n"
           "\t\t(fp_text reference \"U2\" (at 0 0) (layer \"F.SilkS\"))\r\n"
           "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"SIG_A\"))\r\n"
           "\t\t(pad \"2\" smd rect (at 0 2) (size 0.5 0.5) (layers \"F.Cu\") (net 2 \"SIG_B\"))\r\n"
           "\t)\r\n"
           ")\r\n";
}

bool same_bus_plan(const BusPlan& a, const BusPlan& b) {
    if (a.clusters.size() != b.clusters.size()) return false;
    if (a.unclustered_nets != b.unclustered_nets) return false;
    if (a.filtered_power_nets != b.filtered_power_nets) return false;
    for (std::size_t i = 0; i < a.clusters.size(); ++i) {
        const auto& ca = a.clusters[i];
        const auto& cb = b.clusters[i];
        if (ca.name != cb.name || ca.members.size() != cb.members.size()) return false;
        if (ca.middle_out_order != cb.middle_out_order) return false;
        if (ca.endpoint_inversions_before != cb.endpoint_inversions_before ||
            ca.endpoint_inversions_after != cb.endpoint_inversions_after ||
            ca.same_layer_crossings_before != cb.same_layer_crossings_before ||
            ca.same_layer_crossings_after != cb.same_layer_crossings_after) {
            return false;
        }
        for (std::size_t j = 0; j < ca.members.size(); ++j) {
            if (ca.members[j].net_name != cb.members[j].net_name ||
                ca.members[j].lane_index != cb.members[j].lane_index ||
                ca.members[j].route_order != cb.members[j].route_order ||
                ca.members[j].assigned_layer != cb.members[j].assigned_layer ||
                std::abs(ca.members[j].lane_offset_um - cb.members[j].lane_offset_um) > 1e-6) {
                return false;
            }
        }
    }
    return true;
}

}  // namespace

TEST_CASE("Bus clustering detects 16-bit bus, middle-out order, parallel lanes, stub swaps, and determinism",
          "[bus_guidance]") {
    std::vector<BusNetInput> nets;
    // 16-bit horizontal bus DATA0..DATA15 from x=10mm to x=40mm, pitch 800 um,
    // with intentional local pairwise crossings (swap adjacent pairs at end) to test stub layer swap!
    for (int i = 0; i < 16; ++i) {
        BusNetInput n;
        n.net_id = i + 1;
        n.net_name = "DATA_" + std::to_string(i);
        n.track_width_um = 150.0;
        n.clearance_um = 150.0;
        const double y_start = 10000.0 + static_cast<double>(i) * 800.0;
        // Cross pairs (0,1), (2,3), (4,5) at the destination end.
        const int end_slot = (i < 6) ? (i ^ 1) : i;
        const double y_end = 10000.0 + static_cast<double>(end_slot) * 800.0;
        n.pads.push_back({"U1", std::to_string(i + 1), {10000.0, y_start}, 0});
        n.pads.push_back({"U2", std::to_string(i + 1), {40000.0, y_end}, 0});
        // Add an intermediate termination tap on DATA_0 to verify >2-pin bus support.
        if (i == 0) {
            n.pads.push_back({"R_TERM", "1", {25000.0, y_start}, 0});
        }
        nets.push_back(std::move(n));
    }

    // Power/ground rails that must be filtered out.
    nets.push_back({100, "GND", 300.0, 200.0, {{"U1", "G1", {10000.0, 10000.0}, 0}, {"U2", "G1", {40000.0, 10000.0}, 0}}});
    nets.push_back({101, "+3V3", 300.0, 200.0, {{"U1", "P1", {10000.0, 10800.0}, 0}, {"U2", "P1", {40000.0, 10800.0}, 0}}});
    nets.push_back({102, "/PWR/VCC_IO", 300.0, 200.0, {{"U1", "P2", {10000.0, 11600.0}, 0}, {"U2", "P2", {40000.0, 11600.0}, 0}}});
    nets.push_back({103, "CORE_GND", 300.0, 200.0, {{"U1", "P3", {10000.0, 12400.0}, 0}, {"U2", "P3", {40000.0, 12400.0}, 0}}});

    // Unrelated nets far away / orthogonal that must stay unclustered.
    nets.push_back({200, "LED_STAT", 150.0, 150.0, {{"U1", "L1", {5000.0, 50000.0}, 0}, {"D1", "1", {5000.0, 80000.0}, 0}}});
    nets.push_back({201, "RESET_N", 150.0, 150.0, {{"SW1", "1", {60000.0, 10000.0}, 0}, {"U1", "RST", {60000.0, 40000.0}, 0}}});
    nets.push_back({202, "SINGLE_PAD", 150.0, 150.0, {{"TP1", "1", {20000.0, 20000.0}, 0}}});
    nets.push_back({203, "ZERO_LEN", 150.0, 150.0, {{"TP2", "1", {20000.0, 20000.0}, 0}, {"TP2", "2", {20000.0, 20000.0}, 0}}});

    BusClusterOptions opt;
    opt.endpoint_radius_um = 2000.0;
    opt.corridor_waypoints = 5;

    BusPlan run1 = cluster_buses(nets, opt);

    // Reverse and permute input net order & pad order -> result MUST be 100% identical!
    std::vector<BusNetInput> permuted = nets;
    std::reverse(permuted.begin(), permuted.end());
    for (auto& n : permuted) std::reverse(n.pads.begin(), n.pads.end());
    BusPlan run2 = cluster_buses(permuted, opt);

    REQUIRE(same_bus_plan(run1, run2));
    REQUIRE(run1.clusters.size() == 1);
    REQUIRE(run1.filtered_power_nets.size() == 4);
    REQUIRE(run1.unclustered_nets.size() == 4);

    BusCluster& bus = run1.clusters[0];
    REQUIRE(bus.name == "DATA");
    REQUIRE(bus.members.size() == 16);
    REQUIRE(bus.centerline_um.size() == 5);
    REQUIRE(bus.lane_pitch_um == Approx(300.0));
    REQUIRE(bus.endpoint_inversions_before == 3);
    REQUIRE(bus.segment_crossings_before == 3);
    REQUIRE(bus.total_euclidean_before_um > 0.0);
    REQUIRE(bus.total_manhattan_after_um > 0.0);

    // Verify middle-out routing order: for 16 lanes, mid = 7 -> 7, 8, 6, 9, 5, 10, ...
    REQUIRE(bus.middle_out_order.size() == 16);
    CHECK(bus.middle_out_order[0] == 7);
    CHECK(bus.middle_out_order[1] == 8);
    CHECK(bus.middle_out_order[2] == 6);
    CHECK(bus.middle_out_order[3] == 9);
    CHECK(bus.members[7].route_order == 0);
    CHECK(bus.members[8].route_order == 1);

    // Parallel lane offsets spaced strictly by lane_pitch_um (300 um).
    for (std::size_t i = 1; i < bus.members.size(); ++i) {
        CHECK(bus.members[i].lane_offset_um - bus.members[i - 1].lane_offset_um == Approx(300.0));
        CHECK(bus.members[i].lane_waypoints_um.size() >= 3);
    }

    // Intermediate tap on DATA_0 preserved.
    auto it_d0 = std::find_if(bus.members.begin(), bus.members.end(),
                              [](const BusMember& m) { return m.net_name == "DATA_0"; });
    REQUIRE(it_d0 != bus.members.end());
    CHECK(it_d0->tap_positions_um.size() == 1);

    // Neighbour-attraction cost: on-lane at target pitch < off-lane or overlapping neighbour.
    const BusMember& m7 = bus.members[7];
    const BusMember& m8 = bus.members[8];
    const Vec2 on_lane = m8.lane_waypoints_um[2];
    const Vec2 far_off = {on_lane.x, on_lane.y + 1500.0};
    const double cost_on = bus_neighbour_attraction_cost(on_lane, m8, bus, {m7.lane_waypoints_um});
    const double cost_off = bus_neighbour_attraction_cost(far_off, m8, bus, {m7.lane_waypoints_um});
    CHECK(cost_on == Approx(0.0).margin(1e-6));
    CHECK(cost_off > cost_on);

    // Pre-route stub layer-swap optimizer eliminates all 3 same-layer crossings on a 2-layer stack!
    CHECK(bus.same_layer_crossings_before == 3);
    optimize_bus_stub_layers(bus, {0, 1});
    CHECK(bus.same_layer_crossings_after == 0);
    CHECK(bus.vias_saved_estimate == 6);
    CHECK(!bus.stub_layer_swaps.empty());

    // Also test pairwise stub swap when layers are initially mixed in the wrong order!
    BusCluster mixed_bus = run2.clusters[0];
    // Assign layers so crossing pairs share the same layer: (0,1)->layer 0, (2,3)->layer 1
    mixed_bus.members[0].assigned_layer = 0;
    mixed_bus.members[1].assigned_layer = 0;
    mixed_bus.members[2].assigned_layer = 1;
    mixed_bus.members[3].assigned_layer = 1;
    // Swap layer between 1 (layer 0) and 2 (layer 1) resolves BOTH crossings in one pairwise swap!
    optimize_bus_stub_layers(mixed_bus, {0, 1});
    CHECK(mixed_bus.same_layer_crossings_after == 0);
    CHECK(!mixed_bus.stub_layer_swaps.empty());
    CHECK(!mixed_bus.stub_layer_swaps.front().net_b.empty());
}

TEST_CASE("Bus clustering works on Specctra Board model and filters power rails", "[bus_guidance]") {
    krtest::BoardSpec spec;
    spec.w = 40000;
    spec.h = 20000;
    spec.layers = 2;
    for (int i = 0; i < 4; ++i) {
        spec.comps.push_back({"SMD1", "A" + std::to_string(i), 5000.0, 5000.0 + i * 1000.0});
        spec.comps.push_back({"SMD1", "B" + std::to_string(i), 30000.0, 5000.0 + i * 1000.0});
        spec.nets.push_back({"SPI_" + std::to_string(i), {"A" + std::to_string(i) + "-1", "B" + std::to_string(i) + "-1"}});
    }
    spec.comps.push_back({"SMD1", "G1", 5000.0, 15000.0});
    spec.comps.push_back({"SMD1", "G2", 30000.0, 15000.0});
    spec.nets.push_back({"GND", {"G1-1", "G2-1"}});

    Board board = read_dsn(krtest::make_dsn(spec));
    BusPlan plan = cluster_buses(board);
    REQUIRE(plan.clusters.size() == 1);
    CHECK(plan.clusters[0].members.size() == 4);
    CHECK(plan.clusters[0].name == "SPI");
    CHECK(std::find(plan.filtered_power_nets.begin(), plan.filtered_power_nets.end(), "GND") !=
          plan.filtered_power_nets.end());
}

TEST_CASE("User-layer guide polyline parsing, chaining, tagging, sampling, and corridor penalties",
          "[bus_guidance]") {
    CHECK(canonical_user_layer_name("Dwgs.User") == "User.Drawings");
    CHECK(canonical_user_layer_name("User.Drawings") == "User.Drawings");
    CHECK(canonical_user_layer_name("Cmts.User") == "User.Comments");
    CHECK(canonical_user_layer_name("Eco1.User") == "User.Eco1");
    CHECK(canonical_user_layer_name("Eco2.User") == "User.Eco2");
    CHECK(canonical_user_layer_name("User.5") == "User.5");
    CHECK(!is_user_guide_layer("F.Cu"));
    CHECK(!is_user_guide_layer("F.SilkS"));
    CHECK(!is_user_guide_layer("User.10"));

    const std::string pcb_text = build_synthetic_kicad10_pcb();
    const KiCadPcb pcb = read_kicad_pcb(pcb_text);

    // Test warning when a non-user layer is explicitly requested alongside valid layers.
    GuideParseOptions filter_opt;
    filter_opt.layers = {"User.Drawings", "F.SilkS"};
    std::vector<std::string> warnings;
    auto filtered = parse_user_guide_polylines(pcb_text, filter_opt, &warnings);
    CHECK(filtered.size() == 1);
    CHECK(!warnings.empty());
    CHECK(parse_user_guide_polylines("   ").empty());

    // Parse all standard User.* layers (F.SilkS and F.Cu graphics must be ignored).
    auto guides = parse_user_guide_polylines(pcb_text);
    REQUIRE(guides.size() == 6);
    for (const auto& g : guides) {
        CHECK(is_user_guide_layer(g.layer));
        CHECK(g.pts_um.size() >= 2);
        CHECK(g.total_length_um > 0.0);
    }

    // Verify User.Drawings chain: (10,10)->(16,14)->arc(8 segs)->(22,14)->(30,10) in mm => um!
    auto it_dwg = std::find_if(guides.begin(), guides.end(),
                               [](const GuidePolyline& g) { return g.layer == "User.Drawings"; });
    REQUIRE(it_dwg != guides.end());
    CHECK(!it_dwg->closed);
    CHECK(it_dwg->tag == "net:D0");
    CHECK(it_dwg->matched_net == "D0");
    CHECK(it_dwg->pts_um.front().x == Approx(10000.0));
    CHECK(it_dwg->pts_um.front().y == Approx(10000.0));
    CHECK(it_dwg->pts_um.back().x == Approx(30000.0));
    CHECK(it_dwg->pts_um.back().y == Approx(10000.0));
    CHECK(it_dwg->pts_um.size() == 11);  // 2 line endpoints + 8-segment arc

    // Verify User.Eco1 polygon + bus tag.
    auto it_eco = std::find_if(guides.begin(), guides.end(),
                               [](const GuidePolyline& g) { return g.layer == "User.Eco1"; });
    REQUIRE(it_eco != guides.end());
    CHECK(it_eco->closed);
    CHECK(it_eco->tag == "bus:DDR_BYTE0");
    CHECK(it_eco->matched_net == "DDR_BYTE0");

    // Verify User.1 closed loop chained from 4 gr_line segments.
    auto it_u1 = std::find_if(guides.begin(), guides.end(),
                              [](const GuidePolyline& g) { return g.layer == "User.1"; });
    REQUIRE(it_u1 != guides.end());
    CHECK(it_u1->closed);
    CHECK(it_u1->pts_um.size() == 4);

    // Match untagged User.Comments guide to LOCKED_SIG via nearest pad-pair endpoints!
    auto it_cmt = std::find_if(guides.begin(), guides.end(),
                               [](const GuidePolyline& g) { return g.layer == "User.Comments"; });
    REQUIRE(it_cmt != guides.end());
    CHECK(it_cmt->matched_net.empty());
    match_guides_to_pcb(guides, pcb, 1000.0);
    it_cmt = std::find_if(guides.begin(), guides.end(),
                          [](const GuidePolyline& g) { return g.layer == "User.Comments"; });
    REQUIRE(it_cmt != guides.end());
    CHECK(it_cmt->matched_net == "LOCKED_SIG");

    // Waypoint sampling along User.Drawings guide.
    const auto waypoints = sample_guide_waypoints(*it_dwg, 2000.0);
    REQUIRE(waypoints.size() > it_dwg->pts_um.size());
    CHECK(waypoints.front().x == Approx(10000.0));
    CHECK(waypoints.back().x == Approx(30000.0));

    // Soft vs Hard corridor distance scoring and monotone forward step scoring.
    GuideCorridorOptions soft_opt;
    soft_opt.mode = GuideCorridorMode::Soft;
    soft_opt.half_width_um = 500.0;
    soft_opt.soft_weight_per_um = 0.02;

    const auto inside = evaluate_guide_corridor_cost({10000.0, 10200.0}, *it_dwg, soft_opt);
    CHECK(inside.allowed);
    CHECK(inside.penalty == Approx(0.0));

    const auto outside_soft = evaluate_guide_corridor_cost({10000.0, 8000.0}, *it_dwg, soft_opt);
    CHECK(outside_soft.allowed);
    CHECK(outside_soft.dist_um == Approx(2000.0));
    CHECK(outside_soft.penalty == Approx((2000.0 - 500.0) * 0.02));

    GuideCorridorOptions hard_opt = soft_opt;
    hard_opt.mode = GuideCorridorMode::Hard;
    hard_opt.hard_limit_um = 1000.0;
    const auto outside_hard = evaluate_guide_corridor_cost({10000.0, 8000.0}, *it_dwg, hard_opt);
    CHECK(!outside_hard.allowed);
    CHECK(outside_hard.penalty >= 1e11);

    // Step progression: moving forward pays no backtrack penalty; moving backward does.
    const auto fwd_step = evaluate_guide_step_cost({10000.0, 10000.0}, {13000.0, 12000.0}, *it_dwg, soft_opt);
    const auto bwd_step = evaluate_guide_step_cost({13000.0, 12000.0}, {10000.0, 10000.0}, *it_dwg, soft_opt);
    CHECK(fwd_step.allowed);
    CHECK(bwd_step.allowed);
    CHECK(bwd_step.penalty > fwd_step.penalty);
}

TEST_CASE("Exact integer Hungarian assignment handles square, rectangular, and invalid matrices",
          "[bus_guidance]") {
    CHECK(solve_hungarian({}).assignment.empty());
    CHECK(solve_hungarian({{}, {}}).assignment.size() == 2);
    CHECK_THROWS_AS(solve_hungarian({{1, 2}, {3}}), std::invalid_argument);

    // Classic 4x4 assignment: optimal = 14 (0->1:2, 1->0:3, 2->3:4, 3->2:5)
    const std::vector<std::vector<std::int64_t>> sq = {
        {9, 2, 7, 8},
        {3, 4, 3, 7},
        {5, 8, 9, 4},
        {7, 6, 5, 9},
    };
    const auto res_sq = solve_hungarian(sq);
    REQUIRE(res_sq.assignment == std::vector<int>({1, 0, 3, 2}));
    CHECK(res_sq.total_cost == 14);

    // Rectangular R < C (2x4)
    const std::vector<std::vector<std::int64_t>> wide = {
        {10, 1, 9, 8},
        {7, 5, 2, 6},
    };
    const auto res_wide = solve_hungarian(wide);
    REQUIRE(res_wide.assignment == std::vector<int>({1, 2}));
    CHECK(res_wide.total_cost == 3);

    // Rectangular R > C (4x2)
    const std::vector<std::vector<std::int64_t>> tall = {
        {10, 7},
        {1, 5},
        {9, 2},
        {8, 6},
    };
    const auto res_tall = solve_hungarian(tall);
    REQUIRE(res_tall.assignment == std::vector<int>({-1, 0, 1, -1}));
    CHECK(res_tall.total_cost == 3);
}

TEST_CASE("Allow-listed Hungarian pin swapper eliminates crossings, refuses unlisted pins, emits ECO JSON, and rewrites KiCad PCB losslessly",
          "[bus_guidance]") {
    const std::string pcb_text = build_synthetic_kicad10_pcb();
    const KiCadPcb pcb = read_kicad_pcb(pcb_text);

    std::vector<SwappablePinGroup> groups;

    // 1. 8-pin allow-listed FPGA bank on U1 (pads 1..8 only; pad 9 LOCKED_SIG and pad 10 GND excluded!)
    SwappablePinGroup bank;
    bank.name = "U1_BANK0_DATA";
    bank.kind = SwapGroupKind::PinGroup;
    bank.ref = "U1";
    bank.pads = {"1", "2", "3", "4", "5", "6", "7", "8"};
    groups.push_back(bank);

    // 2. 4-channel resistor array RN1
    SwappablePinGroup rarr;
    rarr.name = "RN1_CHANNELS";
    rarr.kind = SwapGroupKind::ChannelGroup;
    rarr.ref = "RN1";
    rarr.channel_pairs = {{"1", "8"}, {"2", "7"}, {"3", "6"}, {"4", "5"}};
    rarr.allow_channel_flip = true;
    groups.push_back(rarr);

    // 3. Allow-listed diff-pair polarity swap on U3 (pads 1, 2)
    SwappablePinGroup dp;
    dp.name = "U3_CLK_DIFF";
    dp.kind = SwapGroupKind::DiffPairPolarity;
    dp.ref = "U3";
    dp.pads = {"1", "2"};
    groups.push_back(dp);

    // 4. Invalid / refused edge cases:
    //    - Power pin accidentally put in a group (refused!)
    //    - Unknown footprint (refused!)
    //    - Invalid DiffPairPolarity with 3 pads (refused!)
    //    - Duplicate / already-claimed pad (refused!)
    SwappablePinGroup bad_power{"BAD_POWER", SwapGroupKind::PinGroup, "U1", {"10", "1", "1", "99"}, {}, false};
    SwappablePinGroup bad_fp{"MISSING_FP", SwapGroupKind::PinGroup, "U999", {"1", "2"}, {}, false};
    SwappablePinGroup bad_dp{"BAD_DP", SwapGroupKind::DiffPairPolarity, "U4", {"1", "2", "3"}, {}, false};
    groups.push_back(bad_power);
    groups.push_back(bad_fp);
    groups.push_back(bad_dp);

    PinSwapOptions opt;
    // Explicitly attempt to swap non-allow-listed pad U1.9 (LOCKED_SIG) -> must be refused!
    opt.requested_candidate_pads.push_back({"U1", "9"});
    opt.requested_candidate_pads.push_back({"U2", "1"});

    const PinSwapPlan plan1 = optimize_pin_swaps(pcb, groups, opt);
    const PinSwapPlan plan2 = optimize_pin_swaps(pcb, groups, opt);

    // Determinism of ECO JSON output.
    const std::string eco1 = format_pin_swap_eco_json(plan1);
    const std::string eco2 = format_pin_swap_eco_json(plan2);
    REQUIRE(eco1 == eco2);

    // Crossings dropped from positive to ZERO, wirelength strictly reduced!
    CHECK(plan1.crossings_before > 0);
    CHECK(plan1.crossings_after == 0);
    CHECK(plan1.wirelength_after_um < plan1.wirelength_before_um);
    CHECK(plan1.wirelength_delta_um < 0.0);
    CHECK(!plan1.swaps.empty());

    // Non-allow-listed pins U1.9 and U2.1 and power pin U1.10 MUST be refused and NEVER swapped.
    CHECK(plan1.refusals.size() >= 5);
    for (const auto& sw : plan1.swaps) {
        CHECK_FALSE((sw.ref == "U1" && (sw.pad_a == "9" || sw.pad_b == "9" || sw.pad_a == "10" || sw.pad_b == "10")));
        CHECK(sw.ref != "U2");
        CHECK(sw.ref != "U4");
    }

    // Verify ECO JSON schema fields.
    CHECK_THAT(eco1, ContainsSubstring("\"schema_version\": 1"));
    CHECK_THAT(eco1, ContainsSubstring("\"pad_a\""));
    CHECK_THAT(eco1, ContainsSubstring("\"old_net_a\""));
    CHECK_THAT(eco1, ContainsSubstring("\"new_net_a\""));
    CHECK_THAT(eco1, ContainsSubstring("\"pad_b\""));
    CHECK_THAT(eco1, ContainsSubstring("\"old_net_b\""));
    CHECK_THAT(eco1, ContainsSubstring("\"new_net_b\""));
    CHECK_THAT(eco1, ContainsSubstring("\"wirelength_delta_um\""));
    CHECK_THAT(eco1, ContainsSubstring("\"crossings_before\""));
    CHECK_THAT(eco1, ContainsSubstring("\"crossings_after\""));
    CHECK_THAT(eco1, ContainsSubstring("\"refusals\""));

    // Apply swaps losslessly to .kicad_pcb text!
    std::vector<std::string> apply_warnings;
    const std::string rewritten = apply_pin_swaps_to_pcb_text(pcb_text, plan1, &apply_warnings);
    CHECK(apply_warnings.empty());
    CHECK(rewritten != pcb_text);

    // Unrelated header comment and non-swapped footprint blocks must be preserved byte-for-byte!
    CHECK_THAT(rewritten, ContainsSubstring("# Preserve this exact header comment verbatim!"));
    CHECK_THAT(rewritten, ContainsSubstring("(pad \"9\" smd rect (at 0 10) (size 0.5 0.5) (layers \"F.Cu\") (net \"LOCKED_SIG\"))"));
    CHECK_THAT(rewritten, ContainsSubstring("(pad \"10\" smd rect (at 0 11) (size 0.5 0.5) (layers \"F.Cu\") (net \"GND\"))"));
    const std::size_t u2_orig = pcb_text.find("(footprint \"Test:DIP10\"\n\t\t(layer \"F.Cu\")\n\t\t(at 30 10)");
    const std::size_t u2_new = rewritten.find("(footprint \"Test:DIP10\"\n\t\t(layer \"F.Cu\")\n\t\t(at 30 10)");
    REQUIRE(u2_orig != std::string::npos);
    REQUIRE(u2_new != std::string::npos);
    const std::size_t u2_end_orig = pcb_text.find("\t)\n", u2_orig);
    const std::size_t u2_end_new = rewritten.find("\t)\n", u2_new);
    CHECK(pcb_text.substr(u2_orig, u2_end_orig - u2_orig) ==
          rewritten.substr(u2_new, u2_end_new - u2_new));

    // Re-parse rewritten .kicad_pcb cleanly with read_kicad_pcb() and verify every swapped pad net!
    const KiCadPcb reparsed = read_kicad_pcb(rewritten);
    for (int i = 0; i < 8; ++i) {
        const auto* pad = reparsed.find_pad("U1", std::to_string(i + 1));
        REQUIRE(pad != nullptr);
        CHECK(pad->net_name == "D" + std::to_string(i));
    }
    CHECK(reparsed.find_pad("U1", "9")->net_name == "LOCKED_SIG");
    CHECK(reparsed.find_pad("U1", "10")->net_name == "GND");
    // U3 diff-pair polarity swapped atomically: pad 1 -> CLK_P, pad 2 -> CLK_N!
    CHECK(reparsed.find_pad("U3", "1")->net_name == "CLK_P");
    CHECK(reparsed.find_pad("U3", "2")->net_name == "CLK_N");
    // RN1 channels uncrossed!
    CHECK(reparsed.find_pad("RN1", "1")->net_name == "RA_IN0");
    CHECK(reparsed.find_pad("RN1", "8")->net_name == "RA_OUT0");
    CHECK(reparsed.find_pad("RN1", "4")->net_name == "RA_IN3");
    CHECK(reparsed.find_pad("RN1", "5")->net_name == "RA_OUT3");

    // Re-running optimizer on the already-optimal board makes zero swaps and preserves text byte-identically!
    const PinSwapPlan optimal_again = optimize_pin_swaps(reparsed, {bank, rarr, dp});
    CHECK(optimal_again.swaps.empty());
    CHECK(optimal_again.crossings_before == 0);
    CHECK(optimal_again.crossings_after == 0);
    CHECK(apply_pin_swaps_to_pcb_text(rewritten, optimal_again) == rewritten);
}

TEST_CASE("Lossless .kicad_pcb pad-net rewriter supports legacy numeric nets and CRLF preservation",
          "[bus_guidance]") {
    const std::string legacy = build_legacy_numeric_pcb();
    const KiCadPcb pcb = read_kicad_pcb(legacy);

    SwappablePinGroup g{"U1_PAIR", SwapGroupKind::PinGroup, "U1", {"1", "2"}, {}, false};
    const PinSwapPlan plan = optimize_pin_swaps(pcb, {g});
    REQUIRE(plan.crossings_before == 1);
    REQUIRE(plan.crossings_after == 0);
    REQUIRE(plan.swaps.size() == 1);

    std::vector<std::string> warnings;
    const std::string rewritten = apply_pin_swaps_to_pcb_text(legacy, plan, &warnings);
    CHECK(warnings.empty());
    CHECK_THAT(rewritten, ContainsSubstring("\r\n"));
    CHECK_THAT(rewritten, ContainsSubstring("(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"SIG_A\"))"));
    CHECK_THAT(rewritten, ContainsSubstring("(pad \"2\" smd rect (at 0 2) (size 0.5 0.5) (layers \"F.Cu\") (net 2 \"SIG_B\"))"));

    const KiCadPcb reparsed = read_kicad_pcb(rewritten);
    CHECK(reparsed.find_pad("U1", "1")->net_name == "SIG_A");
    CHECK(reparsed.find_pad("U1", "2")->net_name == "SIG_B");

    // Verify inserting a net onto a previously unconnected pad ("3") succeeds atomically when valid.
    PinSwapPlan valid_insert;
    valid_insert.final_assignments.push_back({"U1", "3", "", "SIG_A"});
    warnings.clear();
    const std::string patched = apply_pin_swaps_to_pcb_text(legacy, valid_insert, &warnings);
    CHECK(warnings.empty());
    CHECK_THAT(patched, ContainsSubstring("(pad \"3\" smd rect (at 0 4) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"SIG_A\"))"));

    // Verify atomic rejection on missing pad, missing numeric net ID, and stale old_net (even with warnings == nullptr).
    PinSwapPlan bad_missing_pad;
    bad_missing_pad.final_assignments.push_back({"U1", "1", "SIG_B", "SIG_A"});
    bad_missing_pad.final_assignments.push_back({"U1", "99", "SIG_A", "SIG_B"});
    CHECK_THROWS_AS(apply_pin_swaps_to_pcb_text(legacy, bad_missing_pad, nullptr), std::runtime_error);
    warnings.clear();
    CHECK_THROWS_AS(apply_pin_swaps_to_pcb_text(legacy, bad_missing_pad, &warnings), std::runtime_error);
    CHECK(!warnings.empty());

    PinSwapPlan bad_missing_net;
    bad_missing_net.final_assignments.push_back({"U1", "1", "SIG_B", "NO_SUCH_NET"});
    CHECK_THROWS_AS(apply_pin_swaps_to_pcb_text(legacy, bad_missing_net, nullptr), std::runtime_error);

    PinSwapPlan stale_old_net;
    stale_old_net.final_assignments.push_back({"U1", "1", "WRONG_OLD_NET", "SIG_A"});
    CHECK_THROWS_AS(apply_pin_swaps_to_pcb_text(legacy, stale_old_net, nullptr), std::runtime_error);

    PinSwapPlan bad_swap_chain;
    bad_swap_chain.swaps.push_back({"G", "U1", "1", "SIG_B", "SIG_A", "2", "SIG_A", "SIG_B", -1.0, 1, 0});
    bad_swap_chain.swaps.push_back({"G", "U1", "1", "WRONG_MID", "SIG_B", "2", "SIG_B", "SIG_A", 0.0, 0, 0});
    CHECK_THROWS_AS(apply_pin_swaps_to_pcb_text(legacy, bad_swap_chain, nullptr), std::runtime_error);

    PinSwapPlan conflicting_final;
    conflicting_final.final_assignments.push_back({"U1", "1", "SIG_B", "SIG_A"});
    conflicting_final.final_assignments.push_back({"U1", "1", "SIG_B", ""});
    CHECK_THROWS_AS(apply_pin_swaps_to_pcb_text(legacy, conflicting_final, nullptr), std::runtime_error);

    // Verify clearing a numeric net to "" writes (net 0 "").
    PinSwapPlan clear_net;
    clear_net.final_assignments.push_back({"U1", "1", "SIG_B", ""});
    const std::string cleared = apply_pin_swaps_to_pcb_text(legacy, clear_net);
    CHECK_THAT(cleared, ContainsSubstring("(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net 0 \"\"))"));

    // Verify channel-flip resistor array swap when left/right nets enter from opposite sides.
    const std::string flipped_pcb_text =
        "(kicad_pcb\n"
        "\t(version 20260206)\n"
        "\t(layers (0 \"F.Cu\" signal))\n"
        "\t(footprint \"R2\" (layer \"F.Cu\") (at 20 10)\n"
        "\t\t(property \"Reference\" \"RN2\")\n"
        "\t\t(pad \"1\" smd rect (at -2 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"RIGHT_0\"))\n"
        "\t\t(pad \"4\" smd rect (at 2 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"LEFT_0\"))\n"
        "\t\t(pad \"2\" smd rect (at -2 2) (size 0.5 0.5) (layers \"F.Cu\") (net \"RIGHT_1\"))\n"
        "\t\t(pad \"3\" smd rect (at 2 2) (size 0.5 0.5) (layers \"F.Cu\") (net \"LEFT_1\"))\n"
        "\t)\n"
        "\t(footprint \"H2\" (layer \"F.Cu\") (at 5 10)\n"
        "\t\t(property \"Reference\" \"JL\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"LEFT_0\"))\n"
        "\t\t(pad \"2\" smd rect (at 0 2) (size 0.5 0.5) (layers \"F.Cu\") (net \"LEFT_1\"))\n"
        "\t)\n"
        "\t(footprint \"H2\" (layer \"F.Cu\") (at 35 10)\n"
        "\t\t(property \"Reference\" \"JR\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"RIGHT_0\"))\n"
        "\t\t(pad \"2\" smd rect (at 0 2) (size 0.5 0.5) (layers \"F.Cu\") (net \"RIGHT_1\"))\n"
        "\t)\n"
        ")\n";
    const KiCadPcb flip_pcb = read_kicad_pcb(flipped_pcb_text);
    SwappablePinGroup ch_flip;
    ch_flip.name = "RN2_FLIP";
    ch_flip.kind = SwapGroupKind::ChannelGroup;
    ch_flip.ref = "RN2";
    ch_flip.channel_pairs = {{"1", "4"}, {"2", "3"}};
    ch_flip.allow_channel_flip = true;
    const PinSwapPlan flip_plan = optimize_pin_swaps(flip_pcb, {ch_flip});
    REQUIRE(flip_plan.wirelength_after_um < flip_plan.wirelength_before_um);
    REQUIRE(flip_plan.swaps.size() == 2);
    const KiCadPcb flip_reparsed = read_kicad_pcb(apply_pin_swaps_to_pcb_text(flipped_pcb_text, flip_plan));
    CHECK(flip_reparsed.find_pad("RN2", "1")->net_name == "LEFT_0");
    CHECK(flip_reparsed.find_pad("RN2", "4")->net_name == "RIGHT_0");
    CHECK(flip_reparsed.find_pad("RN2", "2")->net_name == "LEFT_1");
    CHECK(flip_reparsed.find_pad("RN2", "3")->net_name == "RIGHT_1");
}

TEST_CASE("Real corpus smoke test: deterministic DDR3 bus clustering on fb_t2q_fresh.kicad_pcb",
          "[bus_guidance][corpus]") {
    const fs::path pcb_path = fs::path(KR_SOURCE_DIR) / "bench" / "corpus" / "krt" / "fb_t2q_fresh.kicad_pcb";
    REQUIRE(fs::exists(pcb_path));

    const KiCadPcb pcb = read_kicad_pcb_file(pcb_path.string());
    REQUIRE(!pcb.footprints.empty());
    REQUIRE(!pcb.nets.empty());

    BusClusterOptions opt;
    opt.endpoint_radius_um = 3500.0;
    opt.min_cluster_size = 3;

    const BusPlan plan1 = cluster_buses(pcb, opt);
    const BusPlan plan2 = cluster_buses(pcb, opt);

    REQUIRE(same_bus_plan(plan1, plan2));
    REQUIRE(!plan1.clusters.empty());

    // Power/ground/reference rails must be filtered out of DDR3 signal clusters.
    CHECK(std::find(plan1.filtered_power_nets.begin(), plan1.filtered_power_nets.end(), "GND") !=
          plan1.filtered_power_nets.end());
    CHECK(std::find(plan1.filtered_power_nets.begin(), plan1.filtered_power_nets.end(), "VCC-DRAM") !=
          plan1.filtered_power_nets.end());
    CHECK(std::find(plan1.filtered_power_nets.begin(), plan1.filtered_power_nets.end(), "/DDR3 16x1/SVREF") !=
          plan1.filtered_power_nets.end());

    // Count total clustered DDR3 signal nets between Allwinner H3 (U1) and DDR3 (DU1).
    std::size_t total_clustered = 0;
    bool found_sdq = false;
    bool found_sa = false;
    for (const auto& c : plan1.clusters) {
        total_clustered += c.members.size();
        CHECK(c.centerline_um.size() == opt.corridor_waypoints);
        CHECK(c.middle_out_order.size() == c.members.size());
        for (const auto& m : c.members) {
            if (m.net_name.find("SDQ") != std::string::npos) found_sdq = true;
            if (m.net_name.find("SA") != std::string::npos) found_sa = true;
            CHECK(m.net_name != "GND");
            CHECK(m.net_name != "VCC-DRAM");
            CHECK(m.net_name.find("ZQ") == std::string::npos);
        }
    }
    CHECK(found_sdq);
    CHECK(found_sa);
    CHECK(total_clustered >= 30);

    // Pre-route stub layer optimization across 4 layers reduces same-layer DDR3 crossings cleanly.
    BusCluster ddr_bus = plan1.clusters[0];
    if (ddr_bus.same_layer_crossings_before > 0) {
        optimize_bus_stub_layers(ddr_bus, {0, 1, 2, 3});
        CHECK(ddr_bus.same_layer_crossings_after < ddr_bus.same_layer_crossings_before);
        CHECK(ddr_bus.vias_saved_estimate > 0);
    }
}


// ===========================================================================
// PR #224 Code Review Regression Tests (all 16 inline findings)
// ===========================================================================

TEST_CASE("Review #1: Pairwise lane spacing prevents clearance under-spacing on mixed width/clearance buses",
          "[bus_guidance][review]") {
    std::vector<BusNetInput> nets;
    // Lane 0: 600 um width, 100 um clearance
    nets.push_back({1, "MIX_0", 600.0, 100.0, {{"U1", "1", {0.0, 0.0}, 0}, {"U2", "1", {30000.0, 0.0}, 0}}});
    // Lane 1: 100 um width, 600 um clearance (requires 0.5*600 + 0.5*100 + max(100, 600) = 950 um from Lane 0!)
    nets.push_back({2, "MIX_1", 100.0, 600.0, {{"U1", "2", {0.0, 1000.0}, 0}, {"U2", "2", {30000.0, 1000.0}, 0}}});
    // Lane 2: 200 um width, 200 um clearance (requires 0.5*100 + 0.5*200 + max(600, 200) = 750 um from Lane 1!)
    nets.push_back({3, "MIX_2", 200.0, 200.0, {{"U1", "3", {0.0, 2000.0}, 0}, {"U2", "3", {30000.0, 2000.0}, 0}}});

    const BusPlan plan = cluster_buses(nets);
    REQUIRE(plan.clusters.size() == 1);
    const auto& c = plan.clusters[0];
    REQUIRE(c.members.size() == 3);

    const double gap01 = c.members[1].lane_offset_um - c.members[0].lane_offset_um;
    const double gap12 = c.members[2].lane_offset_um - c.members[1].lane_offset_um;
    CHECK(gap01 == Approx(950.0));
    CHECK(gap12 == Approx(750.0));
    // Verify actual edge-to-edge copper clearance satisfies the stricter neighbour rule.
    const double copper_clr01 = gap01 - 0.5 * c.members[0].track_width_um - 0.5 * c.members[1].track_width_um;
    const double copper_clr12 = gap12 - 0.5 * c.members[1].track_width_um - 0.5 * c.members[2].track_width_um;
    CHECK(copper_clr01 >= 600.0 - 1e-6);
    CHECK(copper_clr12 >= 600.0 - 1e-6);
    CHECK(c.lane_pitch_um == Approx(950.0));
}

TEST_CASE("Review #2 & #7: Power-rail classifier and electrical pin-type guard protect supply pads without blocking VCC_EN",
          "[bus_guidance][review]") {
    // Power rails recognized (including 3V3, VIN, 0V, GNDA, V3P3, SVREF, VDDQ)
    CHECK(is_power_or_ground_net_name("3V3"));
    CHECK(is_power_or_ground_net_name("3.3V"));
    CHECK(is_power_or_ground_net_name("VIN"));
    CHECK(is_power_or_ground_net_name("0V"));
    CHECK(is_power_or_ground_net_name("GNDA"));
    CHECK(is_power_or_ground_net_name("V3P3"));
    CHECK(is_power_or_ground_net_name("/PWR/VDDQ"));
    CHECK(is_power_or_ground_net_name("/DDR3/SVREF"));
    // Control/signal suffixes excluded from power classification
    CHECK_FALSE(is_power_or_ground_net_name("VCC_EN"));
    CHECK_FALSE(is_power_or_ground_net_name("VDD_PGOOD"));
    CHECK_FALSE(is_power_or_ground_net_name("GND_SENSE"));
    CHECK_FALSE(is_power_or_ground_net_name("VIN_FAULT"));
    CHECK_FALSE(is_power_or_ground_net_name("DATA_0"));

    // PCB with:
    //  - crossed control signals VCC_EN / VDD_PGOOD (MUST be allowed to swap)
    //  - power rail 3V3 and VIN (MUST be refused by name)
    //  - obscure net name "Net-(U1-P5)" with (pintype "power_in") & "Net-(U1-P6)" with (pintype "power_out") (MUST be refused by pin_type!)
    const std::string pcb_text =
        "(kicad_pcb\n"
        "\t(version 20260206)\n"
        "\t(layers (0 \"F.Cu\" signal))\n"
        "\t(footprint \"F\" (layer \"F.Cu\") (at 10 10)\n"
        "\t\t(property \"Reference\" \"U1\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"VDD_PGOOD\") (pintype \"output\"))\n"
        "\t\t(pad \"2\" smd rect (at 0 2) (size 0.5 0.5) (layers \"F.Cu\") (net \"VCC_EN\") (pintype \"input\"))\n"
        "\t\t(pad \"3\" smd rect (at 0 4) (size 0.5 0.5) (layers \"F.Cu\") (net \"3V3\") (pintype \"passive\"))\n"
        "\t\t(pad \"4\" smd rect (at 0 6) (size 0.5 0.5) (layers \"F.Cu\") (net \"VIN\") (pintype \"passive\"))\n"
        "\t\t(pad \"5\" smd rect (at 0 8) (size 0.5 0.5) (layers \"F.Cu\") (net \"Net-(U1-P5)\") (pintype \"power_in\"))\n"
        "\t\t(pad \"6\" smd rect (at 0 10) (size 0.5 0.5) (layers \"F.Cu\") (net \"Net-(U1-P6)\") (pintype \"power_out\"))\n"
        "\t)\n"
        "\t(footprint \"F\" (layer \"F.Cu\") (at 30 10)\n"
        "\t\t(property \"Reference\" \"U2\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"VCC_EN\"))\n"
        "\t\t(pad \"2\" smd rect (at 0 2) (size 0.5 0.5) (layers \"F.Cu\") (net \"VDD_PGOOD\"))\n"
        "\t\t(pad \"3\" smd rect (at 0 4) (size 0.5 0.5) (layers \"F.Cu\") (net \"VIN\"))\n"
        "\t\t(pad \"4\" smd rect (at 0 6) (size 0.5 0.5) (layers \"F.Cu\") (net \"3V3\"))\n"
        "\t\t(pad \"5\" smd rect (at 0 8) (size 0.5 0.5) (layers \"F.Cu\") (net \"Net-(U1-P6)\"))\n"
        "\t\t(pad \"6\" smd rect (at 0 10) (size 0.5 0.5) (layers \"F.Cu\") (net \"Net-(U1-P5)\"))\n"
        "\t)\n"
        ")\n";
    const KiCadPcb pcb = read_kicad_pcb(pcb_text);

    SwappablePinGroup g{"U1_ALL", SwapGroupKind::PinGroup, "U1", {"1", "2", "3", "4", "5", "6"}, {}, false};
    const PinSwapPlan plan = optimize_pin_swaps(pcb, {g});
    // Pads 3, 4 (3V3, VIN) and pads 5, 6 (power_in, power_out) must ALL be refused.
    CHECK(plan.refusals.size() == 4);
    // Pads 1 and 2 (VCC_EN, VDD_PGOOD) MUST uncross and swap cleanly!
    REQUIRE(plan.swaps.size() == 1);
    CHECK(plan.swaps[0].pad_a == "1");
    CHECK(plan.swaps[0].pad_b == "2");
    CHECK(plan.crossings_after == 0);

    // ChannelGroup must also refuse channels with power_in / power_out pads.
    SwappablePinGroup cg{"U1_CH", SwapGroupKind::ChannelGroup, "U1", {}, {{"1", "2"}, {"5", "6"}}, false};
    const PinSwapPlan ch_plan = optimize_pin_swaps(pcb, {cg});
    CHECK(ch_plan.swaps.empty());
    CHECK(!ch_plan.refusals.empty());
}

TEST_CASE("Review #3 & #11: Staggered endpoints use 2D segment crossings and canonical reversal keeps final start layer",
          "[bus_guidance][review]") {
    // Exact horizontal corridor axis (sum start.y == sum end.y == 48100 => axis=(1,0), perp=(0,1)):
    //   STAG_0: (10000, 10500) -> (30000,  8500)  (below)
    //   STAG_2: (10000, 11000) -> (30000, 13000)  (at x=12000: y=11200; at x=28000: y=12800)
    //   STAG_3: (12000, 11100) -> (28000, 13100)  (crosses STAG_2 in 2D at (20000, 12000)!)
    //   STAG_1: (10000, 15500) -> (30000, 13500)  (above)
    // Along perp=(0,1): start.y order (10500 < 11000 < 11100 < 15500) matches end.y order
    // (8500 < 13000 < 13100 < 13500) => 0 projected inversions, yet 1 real 2D segment crossing!
    // Also place U_R (x=30000, layer 0) before U_L (x=10000, layer 1) so canonical reversal flips
    // the corridor and derives initial_layer / assigned_layer from the final start_pad (layer 1).
    std::vector<BusNetInput> nets;
    nets.push_back({1, "STAG_0", 150.0, 150.0,
                    {{"U_R", "1", {30000.0, 8500.0}, 0}, {"U_L", "1", {10000.0, 10500.0}, 1}}});
    nets.push_back({2, "STAG_1", 150.0, 150.0,
                    {{"U_R", "2", {30000.0, 13500.0}, 0}, {"U_L", "2", {10000.0, 15500.0}, 1}}});
    nets.push_back({3, "STAG_2", 150.0, 150.0,
                    {{"U_R", "3", {30000.0, 13000.0}, 0}, {"U_L", "3", {10000.0, 11000.0}, 1}}});
    nets.push_back({4, "STAG_3", 150.0, 150.0,
                    {{"U_R", "4", {28000.0, 13100.0}, 0}, {"U_L", "4", {12000.0, 11100.0}, 1}}});

    BusClusterOptions opt;
    opt.endpoint_radius_um = 5000.0;
    BusPlan plan = cluster_buses(nets, opt);
    REQUIRE(plan.clusters.size() == 1);
    BusCluster& c = plan.clusters[0];
    REQUIRE(c.members.size() == 4);

    // Review #11: canonical direction put x=10000..12000 at start_pad (layer 1), so every member's
    // initial_layer and assigned_layer MUST be 1 (matching final start_pad.preferred_layer)!
    for (const auto& m : c.members) {
        CHECK(m.start_pad.preferred_layer == 1);
        CHECK(m.initial_layer == 1);
        CHECK(m.assigned_layer == 1);
    }

    // Review #3: projected inversions are 0, yet 2D segment crossings are 1 -> optimizer MUST detect & fix it!
    CHECK(c.endpoint_inversions_after == 0);
    CHECK(c.same_layer_crossings_before == 1);
    optimize_bus_stub_layers(c, {0, 1});
    CHECK(c.same_layer_crossings_after == 0);
    CHECK(c.vias_saved_estimate == 2);
}

TEST_CASE("Review #4 & #15: solve_hungarian handles arbitrary int64_t costs and jagged zero-column matrices",
          "[bus_guidance][review]") {
    // Review #15: jagged zero-column matrix MUST throw std::invalid_argument!
    CHECK_THROWS_AS(solve_hungarian({{}, {1}}), std::invalid_argument);

    // Review #4: costs >= INT64_MAX/4 (previous kInf) MUST select the cheaper column!
    const std::vector<std::vector<std::int64_t>> huge = {
        {2305843009213693953LL, 2305843009213693952LL},
    };
    const auto res_huge = solve_hungarian(huge);
    REQUIRE(res_huge.assignment == std::vector<int>({1}));
    CHECK(res_huge.total_cost == 2305843009213693952LL);

    // Mixed huge positive and huge negative int64_t costs (difference > INT64_MAX) handled cleanly!
    constexpr std::int64_t kHalfMax = std::numeric_limits<std::int64_t>::max() / 2;
    const std::vector<std::vector<std::int64_t>> mixed = {
        {kHalfMax, -kHalfMax},
        {-kHalfMax, kHalfMax},
    };
    const auto res_mixed = solve_hungarian(mixed);
    REQUIRE(res_mixed.assignment == std::vector<int>({1, 0}));
    CHECK(res_mixed.total_cost == -2 * kHalfMax);

    // Optimal sum exceeding int64_t range throws std::overflow_error rather than silently wrapping.
    const std::vector<std::vector<std::int64_t>> ovf = {
        {std::numeric_limits<std::int64_t>::max(), std::numeric_limits<std::int64_t>::max()},
        {std::numeric_limits<std::int64_t>::max(), std::numeric_limits<std::int64_t>::max()},
    };
    CHECK_THROWS_AS(solve_hungarian(ovf), std::overflow_error);
}

TEST_CASE("Review #5, #6, #10, #16: Two-ended bus never double-swaps, self-duplicate channels rejected, claims don't leak, and ECO JSON is locale-safe",
          "[bus_guidance][review]") {
    const std::string pcb_text =
        "(kicad_pcb\n"
        "\t(version 20260206)\n"
        "\t(layers (0 \"F.Cu\" signal))\n"
        "\t(footprint \"F\" (layer \"F.Cu\") (at 10 10)\n"
        "\t\t(property \"Reference\" \"U1\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"N1\"))\n"
        "\t\t(pad \"2\" smd rect (at 0 2) (size 0.5 0.5) (layers \"F.Cu\") (net \"N0\"))\n"
        "\t)\n"
        "\t(footprint \"F\" (layer \"F.Cu\") (at 30 10)\n"
        "\t\t(property \"Reference\" \"U2\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"N0\"))\n"
        "\t\t(pad \"2\" smd rect (at 0 2) (size 0.5 0.5) (layers \"F.Cu\") (net \"N1\"))\n"
        "\t)\n"
        "\t(footprint \"R\" (layer \"F.Cu\") (at 20 25)\n"
        "\t\t(property \"Reference\" \"RN1\")\n"
        "\t\t(pad \"1\" smd rect (at -1 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"IN1\"))\n"
        "\t\t(pad \"4\" smd rect (at 1 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"OUT1\"))\n"
        "\t\t(pad \"2\" smd rect (at -1 2) (size 0.5 0.5) (layers \"F.Cu\") (net \"IN0\"))\n"
        "\t\t(pad \"3\" smd rect (at 1 2) (size 0.5 0.5) (layers \"F.Cu\") (net \"OUT0\"))\n"
        "\t)\n"
        "\t(footprint \"H\" (layer \"F.Cu\") (at 10 25)\n"
        "\t\t(property \"Reference\" \"JL\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"IN0\"))\n"
        "\t\t(pad \"2\" smd rect (at 0 2) (size 0.5 0.5) (layers \"F.Cu\") (net \"IN1\"))\n"
        "\t)\n"
        "\t(footprint \"H\" (layer \"F.Cu\") (at 30 25)\n"
        "\t\t(property \"Reference\" \"JR\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"OUT0\"))\n"
        "\t\t(pad \"2\" smd rect (at 0 2) (size 0.5 0.5) (layers \"F.Cu\") (net \"OUT1\"))\n"
        "\t)\n"
        ")\n";
    const KiCadPcb pcb = read_kicad_pcb(pcb_text);

    // Review #5: BOTH ends U1 and U2 of the crossed 2-net bus are allow-listed!
    SwappablePinGroup g_u1{"U1_END", SwapGroupKind::PinGroup, "U1", {"1", "2"}, {}, false};
    SwappablePinGroup g_u2{"U2_END", SwapGroupKind::PinGroup, "U2", {"1", "2"}, {}, false};
    const PinSwapPlan two_end = optimize_pin_swaps(pcb, {g_u1, g_u2});
    REQUIRE(two_end.crossings_before == 1);
    REQUIRE(two_end.crossings_after == 0);
    REQUIRE(two_end.wirelength_after_um < two_end.wirelength_before_um);
    // Only ONE end swaps (never double-swapped back to crossed!).
    REQUIRE(two_end.swaps.size() == 1);
    const KiCadPcb two_end_pcb = read_kicad_pcb(apply_pin_swaps_to_pcb_text(pcb_text, two_end));
    CHECK(two_end_pcb.find_pad("U1", "1")->net_name == two_end_pcb.find_pad("U2", "1")->net_name);
    CHECK(two_end_pcb.find_pad("U1", "2")->net_name == two_end_pcb.find_pad("U2", "2")->net_name);

    // Review #6 & #16:
    //  - First group ("A_BAD_CH") has 1 valid channel ("1","4") plus a self-duplicate channel ("2","2") ->
    //    rejects ("2","2") AND aborts with <2 valid channels WITHOUT leaking claims on ("1","4")!
    //  - Second group ("B_GOOD_CH") reuses ("1","4") and ("2","3") -> MUST succeed!
    SwappablePinGroup bad_ch{"A_BAD_CH", SwapGroupKind::ChannelGroup, "RN1", {}, {{"1", "4"}, {"2", "2"}}, false};
    SwappablePinGroup good_ch{"B_GOOD_CH", SwapGroupKind::ChannelGroup, "RN1", {}, {{"1", "4"}, {"2", "3"}}, false};
    const PinSwapPlan ch_plan = optimize_pin_swaps(pcb, {bad_ch, good_ch});
    REQUIRE(ch_plan.refusals.size() == 1);
    CHECK_THAT(ch_plan.refusals[0].reason, ContainsSubstring("identical pad numbers"));
    REQUIRE(ch_plan.crossings_before > 0);
    REQUIRE(ch_plan.crossings_after == 0);
    REQUIRE(!ch_plan.swaps.empty());

    // Review #10: ECO JSON formats fractional numbers with classic '.' decimal and escapes special chars.
    PinSwapPlan esc_plan = two_end;
    esc_plan.wirelength_before_um = 1234.5;
    esc_plan.wirelength_after_um = 1000.25;
    esc_plan.wirelength_delta_um = -234.25;
    esc_plan.refusals.push_back({"G\"1\\x", "U1", "1", "line1\nline2\t\x01"});
    const std::string eco = format_pin_swap_eco_json(esc_plan);
    CHECK_THAT(eco, ContainsSubstring("1234.5"));
    CHECK_THAT(eco, ContainsSubstring("1000.25"));
    CHECK_THAT(eco, ContainsSubstring("-234.25"));
    CHECK_THAT(eco, ContainsSubstring("G\\\"1\\\\x"));
    CHECK_THAT(eco, ContainsSubstring("line1\\nline2\\t\\u0001"));
}

TEST_CASE("Review #8: Pads with attached routed copper (tracks, vias, filled zones) are refused from swapping unless explicitly allowed",
          "[bus_guidance][review]") {
    const std::string routed_pcb_text =
        "(kicad_pcb\n"
        "\t(version 20260206)\n"
        "\t(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n"
        "\t(footprint \"F\" (layer \"F.Cu\") (at 10 10)\n"
        "\t\t(property \"Reference\" \"U1\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"N1\"))\n"
        "\t\t(pad \"2\" smd rect (at 0 2) (size 0.5 0.5) (layers \"F.Cu\") (net \"N0\"))\n"
        "\t)\n"
        "\t(footprint \"F\" (layer \"F.Cu\") (at 30 10)\n"
        "\t\t(property \"Reference\" \"U2\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"N0\"))\n"
        "\t\t(pad \"2\" smd rect (at 0 2) (size 0.5 0.5) (layers \"F.Cu\") (net \"N1\"))\n"
        "\t)\n"
        "\t(segment (start 10 10) (end 15 10) (width 0.2) (layer \"F.Cu\") (net \"N1\"))\n"
        ")\n";
    const KiCadPcb pcb = read_kicad_pcb(routed_pcb_text);

    SwappablePinGroup g{"U1_ROUTED", SwapGroupKind::PinGroup, "U1", {"1", "2"}, {}, false};
    // Default (allow_routed_pads = false): U1.1 has attached copper -> refused, zero swaps!
    const PinSwapPlan refused_plan = optimize_pin_swaps(pcb, {g});
    CHECK(refused_plan.swaps.empty());
    REQUIRE(refused_plan.refusals.size() == 1);
    CHECK(refused_plan.refusals[0].pad == "1");
    CHECK_THAT(refused_plan.refusals[0].reason, ContainsSubstring("attached routed copper"));

    // Opt-in (allow_routed_pads = true): optimizer produces the swap, AND apply_pin_swaps_to_pcb_text
    // STILL rejects rewriting the routed board unless caller also passes allow_routed_pads=true!
    PinSwapOptions opt;
    opt.allow_routed_pads = true;
    const PinSwapPlan optin_plan = optimize_pin_swaps(pcb, {g}, opt);
    REQUIRE(optin_plan.swaps.size() == 1);
    CHECK_THROWS_AS(apply_pin_swaps_to_pcb_text(routed_pcb_text, optin_plan, nullptr, false), std::runtime_error);
    const std::string forced = apply_pin_swaps_to_pcb_text(routed_pcb_text, optin_plan, nullptr, true);
    CHECK(read_kicad_pcb(forced).find_pad("U1", "1")->net_name == "N0");

    // Also test via-attached pad, filled-zone-attached pad, and 3-pin net Prim MST combined metrics,
    // plus swaps-only replay (empty final_assignments) in apply_pin_swaps_to_pcb_text.
    const std::string via_zone_pcb_text =
        "(kicad_pcb\n"
        "\t(version 20260206)\n"
        "\t(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n"
        "\t(footprint \"F\" (layer \"F.Cu\") (at 10 10)\n"
        "\t\t(property \"Reference\" \"U1\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"VNET\"))\n"
        "\t\t(pad \"2\" smd rect (at 0 2) (size 0.5 0.5) (layers \"F.Cu\") (net \"ZNET\"))\n"
        "\t\t(pad \"3\" smd rect (at 0 4) (size 0.5 0.5) (layers \"F.Cu\") (net \"T1\"))\n"
        "\t\t(pad \"4\" smd rect (at 0 6) (size 0.5 0.5) (layers \"F.Cu\") (net \"T0\"))\n"
        "\t)\n"
        "\t(footprint \"F\" (layer \"F.Cu\") (at 30 10)\n"
        "\t\t(property \"Reference\" \"U2\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"ZNET\"))\n"
        "\t\t(pad \"2\" smd rect (at 0 2) (size 0.5 0.5) (layers \"F.Cu\") (net \"VNET\"))\n"
        "\t\t(pad \"3\" smd rect (at 0 4) (size 0.5 0.5) (layers \"F.Cu\") (net \"T0\"))\n"
        "\t\t(pad \"4\" smd rect (at 0 6) (size 0.5 0.5) (layers \"F.Cu\") (net \"T1\"))\n"
        "\t)\n"
        "\t(footprint \"T\" (layer \"F.Cu\") (at 40 14)\n"
        "\t\t(property \"Reference\" \"U3\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"T0\"))\n"
        "\t)\n"
        "\t(via (at 10 10) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net \"VNET\"))\n"
        "\t(zone (net \"ZNET\") (layer \"F.Cu\")\n"
        "\t\t(polygon (pts (xy 9 11) (xy 11 11) (xy 11 13) (xy 9 13)))\n"
        "\t\t(filled_polygon (layer \"F.Cu\") (pts (xy 9 11) (xy 11 11) (xy 11 13) (xy 9 13)))\n"
        "\t)\n"
        ")\n";
    const KiCadPcb vz_pcb = read_kicad_pcb(via_zone_pcb_text);
    SwappablePinGroup g_vz{"U1_VZ", SwapGroupKind::PinGroup, "U1", {"1", "2", "3", "4"}, {}, false};
    const PinSwapPlan vz_plan = optimize_pin_swaps(vz_pcb, {g_vz});
    // Pads 1 (via) and 2 (filled zone) refused; pads 3 and 4 (including 3-pin net T0) swap cleanly!
    CHECK(vz_plan.refusals.size() == 2);
    REQUIRE(vz_plan.swaps.size() == 1);
    CHECK(vz_plan.wirelength_after_um < vz_plan.wirelength_before_um);

    // Replay swaps directly when final_assignments is empty.
    PinSwapPlan swaps_only = vz_plan;
    swaps_only.final_assignments.clear();
    const KiCadPcb vz_reparsed = read_kicad_pcb(apply_pin_swaps_to_pcb_text(via_zone_pcb_text, swaps_only));
    CHECK(vz_reparsed.find_pad("U1", "3")->net_name == "T0");
    CHECK(vz_reparsed.find_pad("U1", "4")->net_name == "T1");
}

TEST_CASE("Review #12, #13, #14: Guide sort total order, exclusive nearest net label, glob orientation, and unresolved comment fallthrough",
          "[bus_guidance][review]") {
    // Review #12: Identical-endpoint arcs and polygons with different interior vertices ->
    // both piece sort and final guide sort must yield identical guide ordering and vertex
    // sequences regardless of input order in the .kicad_pcb file!
    const std::string arcs_fwd =
        "(kicad_pcb (version 20260206)\n"
        "\t(gr_arc (start 10 10) (mid 15 12) (end 20 10) (layer \"User.Drawings\"))\n"
        "\t(gr_arc (start 10 10) (mid 15 10) (end 20 10) (layer \"User.Drawings\"))\n"
        "\t(gr_arc (start 10 10) (mid 15 8) (end 20 10) (layer \"User.Drawings\"))\n"
        "\t(gr_poly (pts (xy 0 0) (xy 5 3) (xy 10 0)) (layer \"User.Eco1\"))\n"
        "\t(gr_poly (pts (xy 0 0) (xy 5 -3) (xy 10 0)) (layer \"User.Eco1\"))\n"
        ")\n";
    const std::string arcs_rev =
        "(kicad_pcb (version 20260206)\n"
        "\t(gr_poly (pts (xy 0 0) (xy 5 -3) (xy 10 0)) (layer \"User.Eco1\"))\n"
        "\t(gr_poly (pts (xy 0 0) (xy 5 3) (xy 10 0)) (layer \"User.Eco1\"))\n"
        "\t(gr_arc (start 10 10) (mid 15 8) (end 20 10) (layer \"User.Drawings\"))\n"
        "\t(gr_arc (start 10 10) (mid 15 10) (end 20 10) (layer \"User.Drawings\"))\n"
        "\t(gr_arc (start 10 10) (mid 15 12) (end 20 10) (layer \"User.Drawings\"))\n"
        ")\n";
    const auto g_fwd = parse_user_guide_polylines(arcs_fwd);
    const auto g_rev = parse_user_guide_polylines(arcs_rev);
    // Each end has degree three. Keep the three arcs and the two polygons separate.
    REQUIRE(g_fwd.size() == 5);
    REQUIRE(g_rev.size() == 5);
    for (std::size_t gi = 0; gi < g_fwd.size(); ++gi) {
        CHECK(g_fwd[gi].layer == g_rev[gi].layer);
        CHECK(g_fwd[gi].closed == g_rev[gi].closed);
        REQUIRE(g_fwd[gi].pts_um.size() == g_rev[gi].pts_um.size());
        for (std::size_t k = 0; k < g_fwd[gi].pts_um.size(); ++k) {
            CHECK(g_fwd[gi].pts_um[k].x == Approx(g_rev[gi].pts_um[k].x));
            CHECK(g_fwd[gi].pts_um[k].y == Approx(g_rev[gi].pts_um[k].y));
        }
    }

    // Review #13 & #14:
    //  - Two parallel User.Drawings guides 1 mm apart (for D0 at y=10 and D1 at y=11), with ONE
    //    `net:D0` label placed next to D0 -> ONLY D0 gets tagged; D1 stays untagged and resolves by endpoints!
    //  - One reversed guide on User.Eco1 with glob label `net:GLOB_*` -> resolves AND orients on first call!
    //  - One guide on User.Comments with descriptive non-net comment `"Keep away from crystal"` ->
    //    clears unresolved matched_net and falls through to endpoint matching for SIG_FALL!
    const std::string pcb_text =
        "(kicad_pcb\n"
        "\t(version 20260206)\n"
        "\t(layers (0 \"F.Cu\" signal) (17 \"Dwgs.User\" user \"User.Drawings\"))\n"
        "\t(footprint \"F\" (layer \"F.Cu\") (at 10 10)\n"
        "\t\t(property \"Reference\" \"U1\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"D0\"))\n"
        "\t\t(pad \"2\" smd rect (at 0 1) (size 0.5 0.5) (layers \"F.Cu\") (net \"D1\"))\n"
        "\t\t(pad \"3\" smd rect (at 0 10) (size 0.5 0.5) (layers \"F.Cu\") (net \"GLOB_CLK\"))\n"
        "\t\t(pad \"4\" smd rect (at 0 20) (size 0.5 0.5) (layers \"F.Cu\") (net \"SIG_FALL\"))\n"
        "\t)\n"
        "\t(footprint \"F\" (layer \"F.Cu\") (at 30 10)\n"
        "\t\t(property \"Reference\" \"U2\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"D0\"))\n"
        "\t\t(pad \"2\" smd rect (at 0 1) (size 0.5 0.5) (layers \"F.Cu\") (net \"D1\"))\n"
        "\t\t(pad \"3\" smd rect (at 0 10) (size 0.5 0.5) (layers \"F.Cu\") (net \"GLOB_CLK\"))\n"
        "\t\t(pad \"4\" smd rect (at 0 20) (size 0.5 0.5) (layers \"F.Cu\") (net \"SIG_FALL\"))\n"
        "\t)\n"
        "\t(gr_line (start 10 10) (end 30 10) (layer \"User.Drawings\"))\n"
        "\t(gr_line (start 10 11) (end 30 11) (layer \"User.Drawings\"))\n"
        "\t(gr_text \"net:D0\" (at 20 9.8) (layer \"User.Drawings\"))\n"
        "\t(gr_line (start 30 20) (end 10 20) (layer \"User.Eco1\"))\n"
        "\t(gr_text \"net:GLOB_*\" (at 20 20.1) (layer \"User.Eco1\"))\n"
        "\t(gr_line (start 30 30) (end 10 30) (layer \"User.Comments\"))\n"
        "\t(gr_text \"Keep away from crystal\" (at 20 30.1) (layer \"User.Comments\"))\n"
        ")\n";
    const KiCadPcb pcb = read_kicad_pcb(pcb_text);
    auto guides = parse_user_guide_polylines(pcb_text);
    REQUIRE(guides.size() == 4);

    // Review #13: Only one of the two User.Drawings guides received `net:D0`!
    int dwg_tagged = 0;
    for (const auto& g : guides) {
        if (g.layer == "User.Drawings" && g.matched_net == "D0") ++dwg_tagged;
    }
    CHECK(dwg_tagged == 1);

    // Force reversed order on the GLOB_CLK guide before match_guides_to_pcb to prove glob matching orients it!
    for (auto& g : guides) {
        if (g.layer == "User.Eco1") std::reverse(g.pts_um.begin(), g.pts_um.end());
    }
    match_guides_to_pcb(guides, pcb, 1000.0);

    // Verify all 4 guides resolved cleanly and oriented from x=10mm to x=30mm!
    std::set<std::string> resolved_nets;
    for (const auto& g : guides) {
        resolved_nets.insert(g.matched_net);
        CHECK(g.pts_um.front().x == Approx(10000.0));
        CHECK(g.pts_um.back().x == Approx(30000.0));
    }
    CHECK(resolved_nets == std::set<std::string>({"D0", "D1", "GLOB_CLK", "SIG_FALL"}));

    // Second call to match_guides_to_pcb must be completely idempotent (no direction flip!).
    const auto snapshot = guides;
    match_guides_to_pcb(guides, pcb, 1000.0);
    for (std::size_t i = 0; i < guides.size(); ++i) {
        CHECK(guides[i].matched_net == snapshot[i].matched_net);
        CHECK(guides[i].pts_um.front().x == Approx(snapshot[i].pts_um.front().x));
    }
}


// ===========================================================================
// PR #224 Round-2 Code Review Regression Tests (findings 1-5)
// ===========================================================================

TEST_CASE("Review R2 #1: Routed copper (arc ...) tracks in pcb.root are detected as attached copper",
          "[bus_guidance][review]") {
    const std::string arc_pcb_text =
        "(kicad_pcb\n"
        "\t(version 20260206)\n"
        "\t(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n"
        "\t(footprint \"F\" (layer \"F.Cu\") (at 10 10)\n"
        "\t\t(property \"Reference\" \"U1\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"N1\"))\n"
        "\t\t(pad \"2\" smd rect (at 0 2) (size 0.5 0.5) (layers \"F.Cu\") (net \"N0\"))\n"
        "\t)\n"
        "\t(footprint \"F\" (layer \"F.Cu\") (at 30 10)\n"
        "\t\t(property \"Reference\" \"U2\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"N0\"))\n"
        "\t\t(pad \"2\" smd rect (at 0 2) (size 0.5 0.5) (layers \"F.Cu\") (net \"N1\"))\n"
        "\t)\n"
        "\t(arc (start 10 10) (mid 12 11) (end 14 10) (width 0.2) (layer \"F.Cu\") (net \"N1\"))\n"
        ")\n";
    const KiCadPcb pcb = read_kicad_pcb(arc_pcb_text);
    REQUIRE(pcb.segments.empty());  // arc lives only in pcb.root, not pcb.segments

    SwappablePinGroup g{"U1_ARC", SwapGroupKind::PinGroup, "U1", {"1", "2"}, {}, false};
    const PinSwapPlan refused = optimize_pin_swaps(pcb, {g});
    CHECK(refused.swaps.empty());
    REQUIRE(refused.refusals.size() == 1);
    CHECK(refused.refusals[0].pad == "1");
    CHECK_THAT(refused.refusals[0].reason, ContainsSubstring("attached routed copper"));

    PinSwapOptions opt;
    opt.allow_routed_pads = true;
    const PinSwapPlan allowed = optimize_pin_swaps(pcb, {g}, opt);
    REQUIRE(allowed.swaps.size() == 1);
    CHECK_THROWS_AS(apply_pin_swaps_to_pcb_text(arc_pcb_text, allowed, nullptr, false), std::runtime_error);
    const std::string forced = apply_pin_swaps_to_pcb_text(arc_pcb_text, allowed, nullptr, true);
    CHECK(read_kicad_pcb(forced).find_pad("U1", "1")->net_name == "N0");
}

TEST_CASE("Review R2 #2: Duplicate same-numbered physical pads are all checked for attached copper",
          "[bus_guidance][review]") {
    // Pad "1" on RN1/U1 has TWO physical copies: copy #1 at (0,0) has no copper, copy #2 at (0,0.8)
    // has an attached track. Optimizer (PinGroup & ChannelGroup) and rewriter must ALL catch copy #2!
    const std::string dup_pcb_text =
        "(kicad_pcb\n"
        "\t(version 20260206)\n"
        "\t(layers (0 \"F.Cu\" signal))\n"
        "\t(footprint \"R\" (layer \"F.Cu\") (at 20 10)\n"
        "\t\t(property \"Reference\" \"RN1\")\n"
        "\t\t(pad \"1\" smd rect (at -1 0) (size 0.4 0.4) (layers \"F.Cu\") (net \"IN1\"))\n"
        "\t\t(pad \"1\" smd rect (at -1 0.8) (size 0.4 0.4) (layers \"F.Cu\") (net \"IN1\"))\n"
        "\t\t(pad \"4\" smd rect (at 1 0) (size 0.4 0.4) (layers \"F.Cu\") (net \"OUT1\"))\n"
        "\t\t(pad \"2\" smd rect (at -1 3) (size 0.4 0.4) (layers \"F.Cu\") (net \"IN0\"))\n"
        "\t\t(pad \"3\" smd rect (at 1 3) (size 0.4 0.4) (layers \"F.Cu\") (net \"OUT0\"))\n"
        "\t)\n"
        "\t(footprint \"H\" (layer \"F.Cu\") (at 10 10)\n"
        "\t\t(property \"Reference\" \"JL\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.4 0.4) (layers \"F.Cu\") (net \"IN0\"))\n"
        "\t\t(pad \"2\" smd rect (at 0 3) (size 0.4 0.4) (layers \"F.Cu\") (net \"IN1\"))\n"
        "\t)\n"
        "\t(footprint \"H\" (layer \"F.Cu\") (at 30 10)\n"
        "\t\t(property \"Reference\" \"JR\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.4 0.4) (layers \"F.Cu\") (net \"OUT0\"))\n"
        "\t\t(pad \"2\" smd rect (at 0 3) (size 0.4 0.4) (layers \"F.Cu\") (net \"OUT1\"))\n"
        "\t)\n"
        "\t(segment (start 19 10.8) (end 16 10.8) (width 0.2) (layer \"F.Cu\") (net \"IN1\"))\n"
        ")\n";
    const KiCadPcb pcb = read_kicad_pcb(dup_pcb_text);

    // ChannelGroup must refuse channel ("1","4") due to copper on physical copy #2 of pad "1".
    SwappablePinGroup cg{"RN1_CH", SwapGroupKind::ChannelGroup, "RN1", {}, {{"1", "4"}, {"2", "3"}}, false};
    const PinSwapPlan ch_refused = optimize_pin_swaps(pcb, {cg});
    CHECK(ch_refused.swaps.empty());
    REQUIRE(ch_refused.refusals.size() == 1);
    CHECK_THAT(ch_refused.refusals[0].reason, ContainsSubstring("attached routed copper"));

    // PinGroup must also refuse pad "1".
    SwappablePinGroup pg{"RN1_PG", SwapGroupKind::PinGroup, "RN1", {"1", "2"}, {}, false};
    const PinSwapPlan pg_refused = optimize_pin_swaps(pcb, {pg});
    CHECK(pg_refused.swaps.empty());
    REQUIRE(pg_refused.refusals.size() == 1);
    CHECK(pg_refused.refusals[0].pad == "1");

    // Rewriter preflight must also reject rewriting pad "1" when allow_routed_pads == false.
    PinSwapOptions opt;
    opt.allow_routed_pads = true;
    const PinSwapPlan allowed = optimize_pin_swaps(pcb, {pg}, opt);
    REQUIRE(allowed.swaps.size() == 1);
    CHECK_THROWS_AS(apply_pin_swaps_to_pcb_text(dup_pcb_text, allowed, nullptr, false), std::runtime_error);
}

TEST_CASE("Review R2 #3 & #4: Multi-pin guide orientation is idempotent and bus:D* tags are never collapsed to a single net",
          "[bus_guidance][review]") {
    // Review R2 #3: Multi-pin net MNET with sorted pads (-1,10), (0,0), (1,10), (2,0) mm
    // and untagged guide (0,0)->(1,10). Both first and second match_guides_to_pcb calls must keep
    // the exact (0,0)->(1,10) direction instead of flipping against the (-1,10)-(2,0) extrema!
    // Review R2 #4: `bus:D*` tag on User.Eco1 must stay `matched_net == "D*"` and NOT collapse to "D0".
    const std::string pcb_text =
        "(kicad_pcb\n"
        "\t(version 20260206)\n"
        "\t(layers (0 \"F.Cu\" signal) (17 \"Dwgs.User\" user \"User.Drawings\") (21 \"Eco1.User\" user \"User.Eco1\"))\n"
        "\t(footprint \"F\" (layer \"F.Cu\") (at 0 0)\n"
        "\t\t(property \"Reference\" \"U1\")\n"
        "\t\t(pad \"1\" smd rect (at -1 10) (size 0.5 0.5) (layers \"F.Cu\") (net \"MNET\"))\n"
        "\t\t(pad \"2\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"MNET\"))\n"
        "\t\t(pad \"3\" smd rect (at 1 10) (size 0.5 0.5) (layers \"F.Cu\") (net \"MNET\"))\n"
        "\t\t(pad \"4\" smd rect (at 2 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"MNET\"))\n"
        "\t\t(pad \"5\" smd rect (at 10 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"D0\"))\n"
        "\t\t(pad \"6\" smd rect (at 10 2) (size 0.5 0.5) (layers \"F.Cu\") (net \"D1\"))\n"
        "\t)\n"
        "\t(gr_line (start 0 0) (end 1 10) (layer \"User.Drawings\"))\n"
        "\t(gr_line (start 10 0) (end 30 0) (layer \"User.Eco1\"))\n"
        "\t(gr_text \"bus:D*\" (at 20 0.2) (layer \"User.Eco1\"))\n"
        ")\n";
    const KiCadPcb pcb = read_kicad_pcb(pcb_text);
    auto guides = parse_user_guide_polylines(pcb_text);
    REQUIRE(guides.size() == 2);

    match_guides_to_pcb(guides, pcb, 1000.0);
    auto it_dwg = std::find_if(guides.begin(), guides.end(),
                               [](const GuidePolyline& g) { return g.layer == "User.Drawings"; });
    auto it_eco = std::find_if(guides.begin(), guides.end(),
                               [](const GuidePolyline& g) { return g.layer == "User.Eco1"; });
    REQUIRE(it_dwg != guides.end());
    REQUIRE(it_eco != guides.end());

    // After call 1: MNET matched with (0,0)->(1,10); bus:D* preserved as "D*" (not "D0"!).
    CHECK(it_dwg->matched_net == "MNET");
    CHECK(it_dwg->pts_um.front().x == Approx(0.0));
    CHECK(it_dwg->pts_um.front().y == Approx(0.0));
    CHECK(it_dwg->pts_um.back().x == Approx(1000.0));
    CHECK(it_dwg->pts_um.back().y == Approx(10000.0));
    CHECK(it_eco->tag == "bus:D*");
    CHECK(it_eco->matched_net == "D*");

    // After call 2: orientation MUST remain identical (idempotent)!
    match_guides_to_pcb(guides, pcb, 1000.0);
    CHECK(it_dwg->matched_net == "MNET");
    CHECK(it_dwg->pts_um.front().x == Approx(0.0));
    CHECK(it_dwg->pts_um.front().y == Approx(0.0));
    CHECK(it_dwg->pts_um.back().x == Approx(1000.0));
    CHECK(it_dwg->pts_um.back().y == Approx(10000.0));
    CHECK(it_eco->matched_net == "D*");
}

TEST_CASE("Review R2 #5: PinGroup and ChannelGroup reject swaps that shorten centroid surrogate but worsen true MST wirelength",
          "[bus_guidance][review]") {
    // Construct multi-pin nets where averaged external-anchor centroids favour swapping, while true
    // Prim MST wirelength is ~38 mm WORSE after swapping (with 0 crossings in both states):
    //   Net A: pad at (0,0), external pads at (1,0), (100,30), (101,30) -> centroid (67.3, 20)
    //   Net B: pad at (0,20), external pads at (-1,20), (-100,-10), (-101,-10) -> centroid (-67.3, 0)
    // Plus a symmetric 2-channel resistor array RN1 using the same multi-pin geometry!
    const std::string mst_pcb_text =
        "(kicad_pcb\n"
        "\t(version 20260206)\n"
        "\t(layers (0 \"F.Cu\" signal))\n"
        "\t(footprint \"F\" (layer \"F.Cu\") (at 0 0)\n"
        "\t\t(property \"Reference\" \"U1\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"A\"))\n"
        "\t\t(pad \"2\" smd rect (at 0 20) (size 0.5 0.5) (layers \"F.Cu\") (net \"B\"))\n"
        "\t)\n"
        "\t(footprint \"EA\" (layer \"F.Cu\") (at 0 0)\n"
        "\t\t(property \"Reference\" \"EXT_A\")\n"
        "\t\t(pad \"1\" smd rect (at 1 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"A\"))\n"
        "\t\t(pad \"2\" smd rect (at 100 30) (size 0.5 0.5) (layers \"F.Cu\") (net \"A\"))\n"
        "\t\t(pad \"3\" smd rect (at 101 30) (size 0.5 0.5) (layers \"F.Cu\") (net \"A\"))\n"
        "\t)\n"
        "\t(footprint \"EB\" (layer \"F.Cu\") (at 0 0)\n"
        "\t\t(property \"Reference\" \"EXT_B\")\n"
        "\t\t(pad \"1\" smd rect (at -1 20) (size 0.5 0.5) (layers \"F.Cu\") (net \"B\"))\n"
        "\t\t(pad \"2\" smd rect (at -100 -10) (size 0.5 0.5) (layers \"F.Cu\") (net \"B\"))\n"
        "\t\t(pad \"3\" smd rect (at -101 -10) (size 0.5 0.5) (layers \"F.Cu\") (net \"B\"))\n"
        "\t)\n"
        "\t(footprint \"R\" (layer \"F.Cu\") (at 0 100)\n"
        "\t\t(property \"Reference\" \"RN1\")\n"
        "\t\t(pad \"1\" smd rect (at -1 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"CA_L\"))\n"
        "\t\t(pad \"4\" smd rect (at 1 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"CA_R\"))\n"
        "\t\t(pad \"2\" smd rect (at -1 20) (size 0.5 0.5) (layers \"F.Cu\") (net \"CB_L\"))\n"
        "\t\t(pad \"3\" smd rect (at 1 20) (size 0.5 0.5) (layers \"F.Cu\") (net \"CB_R\"))\n"
        "\t)\n"
        "\t(footprint \"EC\" (layer \"F.Cu\") (at 0 100)\n"
        "\t\t(property \"Reference\" \"EXT_C\")\n"
        "\t\t(pad \"1\" smd rect (at -2 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"CA_L\"))\n"
        "\t\t(pad \"2\" smd rect (at -100 30) (size 0.5 0.5) (layers \"F.Cu\") (net \"CA_L\"))\n"
        "\t\t(pad \"3\" smd rect (at -101 30) (size 0.5 0.5) (layers \"F.Cu\") (net \"CA_L\"))\n"
        "\t\t(pad \"4\" smd rect (at 2 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"CA_R\"))\n"
        "\t\t(pad \"5\" smd rect (at 100 30) (size 0.5 0.5) (layers \"F.Cu\") (net \"CA_R\"))\n"
        "\t\t(pad \"6\" smd rect (at 101 30) (size 0.5 0.5) (layers \"F.Cu\") (net \"CA_R\"))\n"
        "\t\t(pad \"7\" smd rect (at -2 20) (size 0.5 0.5) (layers \"F.Cu\") (net \"CB_L\"))\n"
        "\t\t(pad \"8\" smd rect (at -100 -10) (size 0.5 0.5) (layers \"F.Cu\") (net \"CB_L\"))\n"
        "\t\t(pad \"9\" smd rect (at -101 -10) (size 0.5 0.5) (layers \"F.Cu\") (net \"CB_L\"))\n"
        "\t\t(pad \"10\" smd rect (at 2 20) (size 0.5 0.5) (layers \"F.Cu\") (net \"CB_R\"))\n"
        "\t\t(pad \"11\" smd rect (at 100 -10) (size 0.5 0.5) (layers \"F.Cu\") (net \"CB_R\"))\n"
        "\t\t(pad \"12\" smd rect (at 101 -10) (size 0.5 0.5) (layers \"F.Cu\") (net \"CB_R\"))\n"
        "\t)\n"
        ")\n";
    const KiCadPcb pcb = read_kicad_pcb(mst_pcb_text);

    SwappablePinGroup pg{"U1_MST", SwapGroupKind::PinGroup, "U1", {"1", "2"}, {}, false};
    const PinSwapPlan pg_plan = optimize_pin_swaps(pcb, {pg});
    CHECK(pg_plan.swaps.empty());
    CHECK(pg_plan.wirelength_delta_um == Approx(0.0).margin(1e-6));

    SwappablePinGroup cg{"RN1_MST", SwapGroupKind::ChannelGroup, "RN1", {}, {{"1", "4"}, {"2", "3"}}, false};
    const PinSwapPlan cg_plan = optimize_pin_swaps(pcb, {cg});
    CHECK(cg_plan.swaps.empty());
    CHECK(cg_plan.wirelength_delta_um == Approx(0.0).margin(1e-6));
}

namespace {

const SwappablePinGroup signal_pair{"pair", SwapGroupKind::PinGroup, "U1", {"1", "2"}, {}, false};
const SwappablePinGroup signal_channels{"pair", SwapGroupKind::ChannelGroup, "U1", {},
                                         {{"1", "3"}, {"2", "4"}}, false};

std::string crossed_pair_board(const std::string& extra = "", const std::string& shape = "circle",
                               const std::string& primitive = "") {
    return R"((kicad_pcb (version 20260206) (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
      (footprint "F" (layer "F.Cu") (at 0 0) (property "Reference" "U1")
        (pad "1" smd )" + shape + R"( (at 0 0) (size 0.2 0.2) (layers "F.Cu") (net "A") )" + primitive + R"()
        (pad "2" smd circle (at 0 10) (size 0.2 0.2) (layers "F.Cu") (net "B"))
        (pad "3" smd circle (at 0 20) (size 0.2 0.2) (layers "F.Cu") (net "C"))
        (pad "4" smd circle (at 0 22) (size 0.2 0.2) (layers "F.Cu") (net "D")))
      (footprint "F" (layer "F.Cu") (at 10 0) (property "Reference" "U2")
        (pad "1" smd circle (at 0 10) (size 0.2 0.2) (layers "F.Cu") (net "A"))
        (pad "2" smd circle (at 0 0) (size 0.2 0.2) (layers "F.Cu") (net "B"))
        (pad "3" smd circle (at 0 21) (size 0.2 0.2) (layers "F.Cu") (net "C"))
        (pad "4" smd circle (at 1 21) (size 0.2 0.2) (layers "F.Cu") (net "D")))
    )" + extra + ")";
}

void check_contact_refusal(const std::string& text) {
    const auto pcb = read_kicad_pcb(text);
    for (const auto& group : {signal_pair, signal_channels}) {
        const auto plan = optimize_pin_swaps(pcb, {group});
        CHECK(plan.swaps.empty());
        REQUIRE(plan.refusals.size() == 1);
        CHECK_THAT(plan.refusals.front().reason, ContainsSubstring("attached routed copper"));
    }
    // A contact can appear after the optimizer produced a valid plan.
    const auto allowed = optimize_pin_swaps(read_kicad_pcb(crossed_pair_board()), {signal_pair});
    REQUIRE(allowed.swaps.size() == 1);
    CHECK_THROWS_AS(apply_pin_swaps_to_pcb_text(text, allowed), std::runtime_error);
    CHECK_NOTHROW(apply_pin_swaps_to_pcb_text(text, allowed, nullptr, true));
}

}  // namespace

TEST_CASE("Bus filters and pin swaps use the full rail list", "[bus_guidance][577]") {
    for (const std::string rail : {"VIO", "VUSB", "VAUX", "VMAIN", "VDC", "VANA", "VDIG", "VCHG",
                                   "VEXT", "VMCU", "VFPGA", "VINT", "/bank/vio_1", "VCCQ"}) {
        CAPTURE(rail);
        auto pcb = read_kicad_pcb(crossed_pair_board());
        for (auto& fp : pcb.footprints) fp.pads[0].net_name = rail;
        const auto plan = optimize_pin_swaps(pcb, {signal_pair});
        REQUIRE(plan.refusals.size() == 1);
        CHECK(plan.refusals[0].pad == "1");
        CHECK(cluster_buses(pcb).filtered_power_nets == std::vector<std::string>{rail});
        CHECK_FALSE(is_power_or_ground_net_name(rail + "_EN"));
    }
}

TEST_CASE("A remote power pin protects its passive partner in both swap modes", "[bus_guidance][577]") {
    auto pcb = read_kicad_pcb(crossed_pair_board());
    pcb.footprints[0].pads[0].pin_type = "passive";
    for (const auto& type : {"power_in", "power_out"}) {
        pcb.footprints[1].pads[0].pin_type = type;
        for (const auto& group : {signal_pair, signal_channels}) {
            const auto denied = optimize_pin_swaps(pcb, {group});
            REQUIRE(denied.refusals.size() == 1);
            CHECK_THAT(denied.refusals[0].reason, ContainsSubstring("power/ground"));
            CHECK(denied.swaps.empty());
            PinSwapOptions opt;
            opt.allow_power_pins = true;
            CHECK_FALSE(optimize_pin_swaps(pcb, {group}, opt).swaps.empty());
        }
    }
}

TEST_CASE("An unconnected power pin protects only its own pad", "[bus_guidance][577][unconnected]") {
    auto pcb = read_kicad_pcb(crossed_pair_board());
    auto& candidate = pcb.footprints[0].pads[0];
    candidate.net_name.clear();
    candidate.net_id = -1;
    auto& remote = pcb.footprints[1].pads[0];
    remote.net_name.clear();
    remote.net_id = -1;
    remote.pin_type = "power_in";

    for (const auto& group : {signal_pair, signal_channels}) {
        candidate.pin_type = "passive";
        const auto passive = optimize_pin_swaps(pcb, {group});
        REQUIRE(passive.refusals.size() == 1);
        CHECK_THAT(passive.refusals.front().reason, ContainsSubstring("external endpoint anchor"));

        candidate.pin_type = "power_in";
        const auto power = optimize_pin_swaps(pcb, {group});
        REQUIRE(power.refusals.size() == 1);
        CHECK_THAT(power.refusals.front().reason, ContainsSubstring("power/ground"));
    }
}

TEST_CASE("An unconnected custom pad does not block an unrelated pad", "[bus_guidance][577][unconnected]") {
    const std::string text = R"((kicad_pcb (version 20260206) (layers (0 "F.Cu" signal))
        (footprint "F" (layer "F.Cu") (at 0 0) (property "Reference" "U1")
          (pad "1" smd circle (at 0 0) (size 0.2 0.2) (layers "F.Cu"))
          (pad "2" smd circle (at 0 2) (size 0.2 0.2) (layers "F.Cu") (net "B")))
        (footprint "F" (layer "F.Cu") (at 30 0) (property "Reference" "U2")
          (pad "1" smd custom (at 0 0) (size 0.2 0.2) (layers "F.Cu")
            (primitives (gr_line (start 0 0) (end 1 0) (width 0.1))))
          (pad "2" smd circle (at 0 2) (size 0.2 0.2) (layers "F.Cu") (net "B")))))";
    const auto plan = optimize_pin_swaps(read_kicad_pcb(text), {signal_pair});
    REQUIRE(plan.refusals.size() == 1);
    CHECK_THAT(plan.refusals.front().reason, ContainsSubstring("external endpoint anchor"));
    PinSwapPlan assign;
    assign.final_assignments.push_back({"U1", "1", "", "B"});
    const auto updated = read_kicad_pcb(apply_pin_swaps_to_pcb_text(text, assign));
    CHECK(updated.find_pad("U1", "1")->net_name == "B");
    CHECK(updated.find_pad("U2", "1")->net_name.empty());
}

TEST_CASE("A custom pad can contact a track outside the anchor", "[bus_guidance][577]") {
    check_contact_refusal(crossed_pair_board(
        R"((segment (start 1 0) (end 2 0) (width 0.1) (layer "F.Cu") (net "A")))",
        "custom", R"((primitives (gr_line (start 0 0) (end 1 0) (width 0.1))))"));
}

TEST_CASE("A swap cannot separate two pads in contact on the same layer", "[bus_guidance][577]") {
    auto contact = [](const std::string& layer) {
        return crossed_pair_board(R"((footprint "F" (layer "F.Cu") (at 0.2 0) (property "Reference" "J1")
            (pad "7" smd circle (at 0 0) (size 0.2 0.2) (layers ")" + layer + R"(") (net "A"))))");
    };
    check_contact_refusal(contact("F.Cu"));
    CHECK(optimize_pin_swaps(read_kicad_pcb(contact("B.Cu")), {signal_pair}).refusals.empty());
}

TEST_CASE("The arc touches a pad between two chord samples", "[bus_guidance][577]") {
    // The pad center is on a 50 mm arc at pi/32 from its first endpoint.
    check_contact_refusal(crossed_pair_board(
        R"((arc (start 0.240764 -4.900857) (mid -49.759236 45.099143) (end -99.759236 -4.900857)
                 (width 0.1) (layer "F.Cu") (net "A")))"));
}

TEST_CASE("Both board writers reject a partial or inconsistent swap record", "[bus_guidance][577]") {
    const auto text = crossed_pair_board();
    const auto plan = optimize_pin_swaps(read_kicad_pcb(text), {signal_pair});
    REQUIRE(plan.final_assignments.size() == 2);
    auto partial = plan;
    partial.final_assignments.pop_back();
    std::vector<std::string> warnings;
    CHECK_THROWS_AS(apply_pin_swaps_to_pcb_text(text, partial, &warnings), std::runtime_error);
    REQUIRE_FALSE(warnings.empty());
    Board board;
    CHECK_THROWS_WITH(apply_pin_swaps_to_board(board, partial), ContainsSubstring("final_assignments"));
    auto stale = plan;
    stale.swaps.front().new_net_b = "C";
    CHECK_THROWS_AS(apply_pin_swaps_to_pcb_text(text, stale), std::runtime_error);
    stale = plan;
    stale.swaps.push_back(plan.swaps.front());
    CHECK_THROWS_AS(apply_pin_swaps_to_pcb_text(text, stale), std::runtime_error);
    auto only = plan;
    only.swaps.clear();
    CHECK(apply_pin_swaps_to_pcb_text(text, only) == apply_pin_swaps_to_pcb_text(text, plan));
}

TEST_CASE("Co-located pin copies keep the same layer in reverse order", "[bus_guidance][577]") {
    std::vector<BusNetInput> nets;
    for (int i = 0; i < 3; ++i) {
        const double y = i * 500.0;
        nets.push_back({i, "D" + std::to_string(i), 100, 100,
                        {{"U1", "1", {0, y}, 2}, {"U1", "1", {0, y}, 1}, {"U2", "1", {10000, y}, 0}}});
    }
    const auto first = cluster_buses(nets);
    for (auto& net : nets) std::reverse(net.pads.begin(), net.pads.end());
    std::reverse(nets.begin(), nets.end());
    const auto second = cluster_buses(nets);
    REQUIRE(first.clusters.size() == 1);
    REQUIRE(same_bus_plan(first, second));
    CHECK(first.clusters[0].members[0].initial_layer == 1);
    CHECK(second.clusters[0].members[0].initial_layer == 1);
}

TEST_CASE("Duplicate group names give the same ECO in reverse order", "[bus_guidance][577]") {
    const auto pcb = read_kicad_pcb(crossed_pair_board());
    auto overlap = signal_pair;
    overlap.pads = {"2", "3"};
    const auto a = optimize_pin_swaps(pcb, {signal_pair, overlap});
    const auto b = optimize_pin_swaps(pcb, {overlap, signal_pair});
    CHECK(a.swaps.size() == 1);
    CHECK(format_pin_swap_eco_json(a) == format_pin_swap_eco_json(b));
}

TEST_CASE("An internal improvement cannot add two crossings with fixed nets", "[bus_guidance][577]") {
    const auto pcb = read_kicad_pcb(crossed_pair_board(R"(
        (footprint "F" (layer "F.Cu") (at 5 0) (property "Reference" "J")
          (pad "1" smd circle (at 0 -1) (size 0.2 0.2) (layers "F.Cu") (net "X"))
          (pad "2" smd circle (at 0 1) (size 0.2 0.2) (layers "F.Cu") (net "X"))
          (pad "3" smd circle (at 0 9) (size 0.2 0.2) (layers "F.Cu") (net "Y"))
          (pad "4" smd circle (at 0 11) (size 0.2 0.2) (layers "F.Cu") (net "Y"))))"));
    for (const auto& group : {signal_pair, signal_channels}) {
        const auto plan = optimize_pin_swaps(pcb, {group});
        CHECK(plan.refusals.empty());
        CHECK(plan.swaps.empty());
        CHECK(plan.crossings_before == 1);
        CHECK(plan.crossings_after == 1);
    }
    auto fixed = pcb;
    fixed.footprints.back().pads[1].position_um.y = 7000;
    CHECK(optimize_pin_swaps(fixed, {signal_pair}).crossings_before == 3);
}

TEST_CASE("Each layer delta agrees with a full recount after the move", "[bus_guidance][577]") {
    BusCluster original;
    const int ends[] = {4, 2, 5, 0, 1, 3};
    for (int i = 0; i < 6; ++i) {
        BusMember m;
        m.net_name = std::to_string(i);
        m.start_pad.pos_um = {0, i * 100.0};
        m.end_pad.pos_um = {1000, ends[i] * 100.0};
        original.members.push_back(m);
    }
    original.middle_out_order = {2, 3, 1, 4, 0, 5};
    bool pair = false, single = false;
    for (int mask = 0; mask < 64; ++mask) {
        auto replay = original;
        for (std::size_t i = 0; i < replay.members.size(); ++i) replay.members[i].assigned_layer = (mask >> i) & 1;
        auto optimized = replay;
        optimize_bus_stub_layers(optimized, {1, 0, 1});
        for (const auto& move : optimized.stub_layer_swaps) {
            CHECK(move.crossings_before == count_bus_segment_crossings(replay.members, true));
            replay.members.at(std::stoul(move.net_a)).assigned_layer = move.new_layer_a;
            if (!move.net_b.empty()) {
                pair = true;
                replay.members.at(std::stoul(move.net_b)).assigned_layer = move.new_layer_b;
            } else {
                single = true;
            }
            CHECK(move.crossings_after == count_bus_segment_crossings(replay.members, true));
            CHECK(move.crossings_after < move.crossings_before);
        }
        CHECK(optimized.same_layer_crossings_after == count_bus_segment_crossings(optimized.members, true));
    }
    CHECK(pair);
    CHECK(single);
}

TEST_CASE("Pin and channel refinement break a length tie with the local crossing delta", "[bus_guidance][577]") {
    // A 1 um offset over 10 mm does not change a length in whole nm.
    // The Hungarian assignment keeps the original crossing. Only 2-opt removes it.
    auto pcb = read_kicad_pcb(crossed_pair_board());
    pcb.footprints[0].pads[1].position_um.y = 1;
    pcb.footprints[1].pads[0].position_um.y = 1;
    pcb.footprints[0].pads[3].position_um.y = 20001;
    pcb.footprints[1].pads[2].position_um.y = 20001;
    pcb.footprints[1].pads[3].position_um = {10000, 20000};
    for (auto& fp : pcb.footprints) {
        for (auto& pad : fp.pads) pad.size_um = {0.5, 0.5};
    }
    auto pins = signal_pair;
    pins.pads = {"1", "2", "3", "4"};
    for (const auto& group : {pins, signal_channels}) {
        const auto plan = optimize_pin_swaps(pcb, {group});
        CHECK(plan.crossings_before == 2);
        CHECK(plan.crossings_after == 0);
        REQUIRE(plan.final_assignments.size() == 4);
        CHECK(plan.final_assignments[0].new_net == "B");
        CHECK(plan.wirelength_after_um == Approx(40000));
        auto reversed = pcb;
        std::reverse(reversed.footprints.begin(), reversed.footprints.end());
        CHECK(format_pin_swap_eco_json(optimize_pin_swaps(reversed, {group})) == format_pin_swap_eco_json(plan));
    }
}

TEST_CASE("The nearest routed lane sets the target gap on a mixed bus", "[bus_guidance][577]") {
    const std::vector<BusNetInput> nets{
        {0, "S0", 600, 100, {{"A", "0", {0, 0}, 0}, {"B", "0", {30000, 0}, 0}}},
        {1, "S1", 100, 600, {{"A", "1", {0, 1000}, 0}, {"B", "1", {30000, 1000}, 0}}},
        {2, "S2", 200, 200, {{"A", "2", {0, 2000}, 0}, {"B", "2", {30000, 2000}, 0}}}};
    const auto plan = cluster_buses(nets);
    REQUIRE(plan.clusters.size() == 1);
    const auto& cluster = plan.clusters[0];
    const auto& middle = cluster.members[1];
    const auto& outer = cluster.members[2];
    const Vec2 on_lane = outer.lane_waypoints_um.at(2);
    std::vector<std::vector<Vec2>> paths(3);
    paths[1] = middle.lane_waypoints_um;
    CHECK(bus_neighbour_attraction_cost(on_lane, outer, cluster, paths) == Approx(0).margin(1e-9));
    CHECK(bus_neighbour_attraction_cost(on_lane + cluster.perp * 200, outer, cluster, paths) > 0.8);
    CHECK(bus_neighbour_attraction_cost(on_lane, outer, cluster, {paths[1]}) == Approx(0).margin(1e-9));
    paths[1].clear();
    paths[0] = cluster.members[0].lane_waypoints_um;
    CHECK(bus_neighbour_attraction_cost(on_lane, outer, cluster, paths) == Approx(0).margin(1e-9));
}

TEST_CASE("Guide traces stop at a junction after another trace uses one branch", "[bus_guidance][577]") {
    const std::string a = R"((gr_line (start 0 0) (end 5 5) (layer "User.1")))";
    const std::string b = R"((gr_line (start 0 10) (end 5 5) (layer "User.1")))";
    const std::string c = R"((gr_line (start 5 5) (end 10 5) (layer "User.1")))";
    for (const auto& lines : {a + b + c, c + b + a}) {
        const auto guides = parse_user_guide_polylines("(kicad_pcb " + lines + ")");
        REQUIRE(guides.size() == 3);
        for (const auto& guide : guides) CHECK(guide.pts_um.size() == 2);
    }
}

TEST_CASE("A second net label cannot move from an occupied guide to another guide", "[bus_guidance][577]") {
    const std::string a = R"((gr_text "net:D0" (at 1 0) (layer "User.1")))";
    const std::string b = R"((gr_text "net:D0" (at 9 0) (layer "User.1")))";
    for (const auto& labels : {a + b, b + a}) {
        const auto guides = parse_user_guide_polylines(R"((kicad_pcb
            (gr_line (start 0 0) (end 10 0) (layer "User.1"))
            (gr_line (start 0 2) (end 10 2) (layer "User.1")))" + labels + ")");
        REQUIRE(guides.size() == 2);
        CHECK(guides[0].matched_net == "D0");
        CHECK(guides[1].tag.empty());
    }
}
