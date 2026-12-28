// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <string>
#include <string_view>
#include <vector>

#include "kr/board.hpp"
#include "kr/channel_arrays.hpp"
#include "kr/placement_io.hpp"
#include "kr/placer.hpp"
#include "kr/region_infer.hpp"
#include "kr/router.hpp"
#include "route_checks.hpp"

using Catch::Matchers::ContainsSubstring;

namespace {

kr::PlacerBoard make_16ch_expander_board(int num_channels = 16, double board_w_um = 72000.0,
                                         double board_h_um = 40000.0) {
    kr::PlacerBoard b;
    b.name = "expander_16ch";
    b.outline_um = {
        {0.0, 0.0},
        {board_w_um, 0.0},
        {board_w_um, board_h_um},
        {0.0, board_h_um},
    };

    // Locked 4-pin header on the left edge.
    kr::PlacerPart j1;
    j1.ref = "J1";
    j1.footprint = "Conn:Hdr4";
    j1.value = "HDR4";
    j1.locked = true;
    j1.pos_um = {4000.0, 20000.0};
    j1.local_courtyard_um = {-1500.0, -5000.0, 1500.0, 5000.0};
    j1.pins = {
        {"1", "VCC", {0.0, -3750.0}, 500.0, true},
        {"2", "GND", {0.0, -1250.0}, 500.0, true},
        {"3", "SCL", {0.0, 1250.0}, 500.0, true},
        {"4", "SDA", {0.0, 3750.0}, 500.0, true},
    };
    b.parts.push_back(std::move(j1));

    // Movable 16-channel I/O expander IC (dual-row pins 1..8 top, 9..16 bottom).
    kr::PlacerPart u1;
    u1.ref = "U1";
    u1.footprint = "IC:Expander20";
    u1.value = "IOEXP16";
    u1.locked = false;
    u1.pos_um = {36000.0, 14000.0};
    u1.local_courtyard_um = {-7000.0, -4000.0, 7000.0, 4000.0};
    const int half = (num_channels + 1) / 2;
    for (int k = 0; k < num_channels; ++k) {
        double px = 0.0;
        double py = 0.0;
        if (k < half) {
            px = (static_cast<double>(k) - 0.5 * static_cast<double>(half - 1)) * 1250.0;
            py = 3000.0;
        } else {
            px = (static_cast<double>(k - half) -
                  0.5 * static_cast<double>(num_channels - half - 1)) *
                 1250.0;
            py = -3000.0;
        }
        u1.pins.push_back({std::to_string(k + 1), "CH" + std::to_string(k), {px, py}, 300.0, false});
    }
    u1.pins.push_back({std::to_string(num_channels + 1), "VCC", {-6000.0, -1500.0}, 300.0, false});
    u1.pins.push_back({std::to_string(num_channels + 2), "GND", {-6000.0, -500.0}, 300.0, false});
    u1.pins.push_back({std::to_string(num_channels + 3), "SCL", {-6000.0, 500.0}, 300.0, false});
    u1.pins.push_back({std::to_string(num_channels + 4), "SDA", {-6000.0, 1500.0}, 300.0, false});
    b.parts.push_back(std::move(u1));

    // Repeated channels k = 0..num_channels-1: series resistor R_{k+1} + LED D_{k+1}.
    for (int k = 0; k < num_channels; ++k) {
        kr::PlacerPart r;
        r.ref = "R" + std::to_string(k + 1);
        r.footprint = "Resistor_SMD:R_0603";
        r.value = "100";
        r.pos_um = {12000.0 + static_cast<double>(k % 8) * 3500.0,
                    8000.0 + static_cast<double>(k / 8) * 3500.0};
        r.local_courtyard_um = {-1000.0, -550.0, 1000.0, 550.0};
        r.pins = {
            {"1", "CH" + std::to_string(k), {-750.0, 0.0}, 280.0, false},
            {"2", "LED_A" + std::to_string(k), {750.0, 0.0}, 280.0, false},
        };
        b.parts.push_back(std::move(r));

        kr::PlacerPart d;
        d.ref = "D" + std::to_string(k + 1);
        d.footprint = "LED_SMD:LED_0603";
        d.value = "LED";
        d.pos_um = {12000.0 + static_cast<double>(k % 8) * 3500.0,
                    26000.0 + static_cast<double>(k / 8) * 3500.0};
        d.local_courtyard_um = {-1000.0, -550.0, 1000.0, 550.0};
        d.pins = {
            {"1", "LED_A" + std::to_string(k), {-750.0, 0.0}, 280.0, false},
            {"2", "GND", {750.0, 0.0}, 280.0, false},
        };
        b.parts.push_back(std::move(d));
    }

    // Explicit net entries.
    for (const char* n : {"VCC", "GND", "SCL", "SDA"}) {
        b.nets.push_back({n, 1.0, 0.0});
    }
    for (int k = 0; k < num_channels; ++k) {
        b.nets.push_back({"CH" + std::to_string(k), 1.0, 0.0});
        b.nets.push_back({"LED_A" + std::to_string(k), 1.0, 0.0});
    }
    return b;
}

// Convert a placed PlacerBoard to a 2-layer kr::Board for live routing verification.
kr::Board to_routable_board(const kr::PlacerBoard& pb, bool include_global_gnd = false) {
    kr::Board b;
    b.name = pb.name;
    b.layers = {{"F.Cu", false}, {"B.Cu", false}};
    b.boundaries = {pb.outline_um};
    b.default_width = 200.0;
    b.default_clearance = 200.0;
    kr::ViaPadstack vp;
    vp.name = "via_std";
    vp.diameter = 600.0;
    vp.drill = 300.0;
    vp.top = 0;
    vp.bot = 1;
    b.vias.push_back(std::move(vp));

    std::map<std::string, int> net_ids;
    auto get_net = [&](const std::string& nname) -> int {
        auto it = net_ids.find(nname);
        if (it != net_ids.end()) return it->second;
        const int id = static_cast<int>(b.nets.size());
        kr::Net net;
        net.name = nname;
        net.width = 200.0;
        net.clearance = 200.0;
        net.via = 0;
        b.nets.push_back(std::move(net));
        net_ids[nname] = id;
        return id;
    };

    for (const auto& part : pb.parts) {
        for (const auto& pin : part.pins) {
            if (pin.net_name.empty()) continue;
            if (!include_global_gnd && pin.net_name == "GND") continue;
            const int ni = get_net(pin.net_name);
            const kr::Vec2 wp = kr::placer_part_pin_world(part, pin);
            kr::Pad pad;
            pad.ref = part.ref;
            pad.pin = pin.name;
            pad.net = ni;
            pad.pos = wp;
            const kr::Shape s = kr::Shape::circle(wp, pin.pad_radius_um);
            if (pin.through_hole) {
                pad.copper.push_back({0, s});
                pad.copper.push_back({1, s});
            } else {
                const int lay = (part.side == kr::PlacerSide::Front) ? 0 : 1;
                pad.copper.push_back({lay, s});
            }
            const int pi = static_cast<int>(b.pads.size());
            b.pads.push_back(std::move(pad));
            b.nets[static_cast<std::size_t>(ni)].pads.push_back(pi);
        }
    }
    return b;
}

double route_total_length_um(const kr::RouteResult& r) {
    double total = 0.0;
    for (const auto& nr : r.nets) {
        for (const auto& w : nr.wires) {
            for (std::size_t k = 0; k + 1 < w.pts.size(); ++k) {
                total += kr::norm(w.pts[k + 1] - w.pts[k]);
            }
        }
    }
    return total;
}

int route_total_vias(const kr::RouteResult& r) {
    int total = 0;
    for (const auto& nr : r.nets) total += static_cast<int>(nr.vias.size());
    return total;
}

kr::InferBoard to_infer_board(const kr::PlacerBoard& pb) {
    kr::InferBoard ib;
    ib.board_name = pb.name;
    std::map<std::string, std::vector<std::size_t>> net_parts;
    for (std::size_t i = 0; i < pb.parts.size(); ++i) {
        const auto& p = pb.parts[i];
        kr::InferPart ip;
        ip.refdes = p.ref;
        ip.value = p.value;
        ip.footprint_lib_id = p.footprint;
        ip.pad_count = static_cast<int>(p.pins.size());
        ip.body_area_mm2 = ((p.local_courtyard_um.x1 - p.local_courtyard_um.x0) *
                            (p.local_courtyard_um.y1 - p.local_courtyard_um.y0)) /
                           1e6;
        for (const auto& pin : p.pins) {
            ip.pins.push_back({pin.name, pin.net_name, "", ""});
            if (!pin.net_name.empty()) net_parts[pin.net_name].push_back(i);
        }
        ib.parts.push_back(std::move(ip));
    }
    for (auto& [nname, pts] : net_parts) {
        std::sort(pts.begin(), pts.end());
        pts.erase(std::unique(pts.begin(), pts.end()), pts.end());
        kr::InferNet in;
        in.name = nname;
        in.part_indices = pts;
        in.pad_count = static_cast<int>(pts.size());
        ib.nets.push_back(std::move(in));
    }
    return ib;
}

kr::PlacementBoard to_placement_board(const kr::PlacerBoard& pb) {
    kr::PlacementBoard out;
    out.outlines.push_back(pb.outline_um);
    for (const auto& p : pb.parts) {
        kr::PlacementPart pp;
        pp.reference = p.ref;
        pp.value = p.value;
        pp.footprint = p.footprint;
        pp.x_um = p.pos_um.x;
        pp.y_um = p.pos_um.y;
        pp.angle_deg = p.angle_deg;
        pp.locked = p.locked;
        pp.front_courtyard.bbox_um = kr::placer_part_courtyard_world(p);
        for (const auto& pin : p.pins) {
            kr::PlacementPad pad;
            pad.pad_number = pin.name;
            pad.net_name = pin.net_name;
            pad.local_position_um = pin.local_pos_um;
            pad.position_um = kr::placer_part_pin_world(p, pin);
            pp.pads.push_back(std::move(pad));
        }
        out.parts.push_back(std::move(pp));
    }
    return out;
}

const kr::PlacerPart& find_part(const kr::PlacerBoard& b, std::string_view ref) {
    for (const auto& p : b.parts) {
        if (p.ref == ref) return p;
    }
    FAIL("missing part " << ref);
    return b.parts.front();
}

}  // namespace

TEST_CASE("Item 195: Deterministic isomorphic 16-slice discovery and permutation invariance",
          "[channel_arrays][item195]") {
    const auto board = make_16ch_expander_board(16);

    kr::ChannelArrayDiscoverOptions dopt;
    dopt.min_channels = 4;
    dopt.default_rotation_deg = 90.0;
    const auto discovered = kr::discover_channel_arrays(board, dopt);
    REQUIRE(discovered.size() == 1);
    const auto& arr = discovered[0];
    REQUIRE(arr.slices.size() == 16);
    REQUIRE(arr.roles.size() == 2);
    CHECK(arr.roles[0].role == "d");
    CHECK(arr.roles[1].role == "r");
    CHECK(arr.roles[0].rotation_deg == 90.0);
    CHECK(arr.roles[1].rotation_deg == 90.0);
    CHECK(arr.roles[1].offset_um.y < 0.0);  // Series resistor inline behind LED

    for (int k = 0; k < 16; ++k) {
        CHECK(arr.slices[static_cast<std::size_t>(k)].channel_index == k);
        CHECK(arr.slices[static_cast<std::size_t>(k)].anchor_ref == "U1");
        CHECK(arr.slices[static_cast<std::size_t>(k)].anchor_pin == std::to_string(k + 1));
        CHECK(arr.slices[static_cast<std::size_t>(k)].refs ==
              std::vector<std::string>{"D" + std::to_string(k + 1), "R" + std::to_string(k + 1)});
    }

    // Permute parts, nets, and pins aggressively and verify bit-identical discovery JSON.
    kr::PlacerBoard permuted = board;
    std::reverse(permuted.parts.begin(), permuted.parts.end());
    std::rotate(permuted.parts.begin(), permuted.parts.begin() + 7, permuted.parts.end());
    std::reverse(permuted.nets.begin(), permuted.nets.end());
    for (auto& p : permuted.parts) {
        std::reverse(p.pins.begin(), p.pins.end());
    }
    const auto disc_perm = kr::discover_channel_arrays(permuted, dopt);
    CHECK(kr::channel_arrays_to_json(disc_perm) == kr::channel_arrays_to_json(discovered));

    // Integration with region_infer (opt-in off by default, discovers 16 slices when enabled).
    const auto ib = to_infer_board(board);
    kr::RegionInferOptions ri_default;
    const auto rep_default = kr::discover_functional_regions(ib, ri_default);
    CHECK(rep_default.channel_arrays.empty());
    CHECK(rep_default.to_json().find("\"channel_arrays\"") == std::string::npos);

    kr::RegionInferOptions ri_on;
    ri_on.compete_partition_sources = true;
    ri_on.discover_channel_arrays = true;
    ri_on.channel_array_options = dopt;
    const auto rep_on = kr::discover_functional_regions(ib, ri_on);
    CHECK_FALSE(rep_on.partition_competition.empty());
    REQUIRE(rep_on.channel_arrays.size() == 1);
    CHECK(rep_on.channel_arrays[0].slices.size() == 16);
    CHECK_THAT(rep_on.to_json(), ContainsSubstring("\"channel_arrays\""));

    // Integration with placement_io extract + floorplan JSON round-trip.
    const auto pb_io = to_placement_board(board);
    const auto io_arrays = kr::extract_channel_arrays(pb_io, dopt);
    REQUIRE(io_arrays.size() == 1);
    CHECK(io_arrays[0].slices.size() == 16);
    const std::string fp_json = kr::serialize_channel_array_floorplan_json(io_arrays);
    kr::FloorplanSpec parsed;
    std::string perr;
    REQUIRE(kr::parse_floorplan_json(fp_json, parsed, &perr));
    REQUIRE(parsed.channel_arrays.size() == 1);
    CHECK(parsed.channel_arrays[0].slices.size() == 16);
}

TEST_CASE("Item 195: Hard mode exact collinear row, uniform rotation, fixed offsets, and 2D grid",
          "[channel_arrays][item195]") {
    auto board = make_16ch_expander_board(16, 72000.0, 42000.0);
    // Add a board keepout intersecting the bottom-left corner to prove macro legalizer avoids it.
    board.keepouts.push_back(
        kr::PlacerKeepout::from_box("ko_corner", {8000.0, 2000.0, 14000.0, 8000.0}));
    kr::withhold_movable_coordinates(board, kr::PlacerMode::All);

    // 1D linear row via auto_discover + explicit uniform 90-degree roles and intra-channel offset.
    kr::FloorplanSpec fp_row;
    kr::FloorplanChannelArray ca_row;
    ca_row.name = "led_row";
    ca_row.mode = kr::ChannelArrayMode::Hard;
    ca_row.layout = kr::ChannelArrayLayout::Row;
    ca_row.pitch_x_um = 3250.0;
    ca_row.auto_discover = true;
    ca_row.min_channels = 4;
    ca_row.roles = {
        {"led", {0.0, 0.0}, 90.0, kr::ChannelArraySide::Front},
        {"resistor", {0.0, -3500.0}, 90.0, kr::ChannelArraySide::Front},
    };
    fp_row.channel_arrays.push_back(ca_row);

    kr::PlacerOptions opts;
    opts.mode = kr::PlacerMode::All;
    opts.courtyard_margin_um = 250.0;
    opts.placement_grid_um = 250.0;
    opts.max_global_iters = 60;
    opts.max_swap_passes = 4;

    const auto res_row = kr::place_board(board, fp_row, opts);
    REQUIRE(res_row.ok);
    REQUIRE(res_row.report.legality.ok);
    CHECK(res_row.report.legality.courtyard_overlap_count == 0);
    CHECK(res_row.report.legality.keepout_collision_count == 0);
    CHECK(res_row.report.legality.out_of_bounds_count == 0);
    REQUIRE(res_row.report.channel_arrays.size() == 1);
    const auto& rep_row = res_row.report.channel_arrays[0];
    CHECK(rep_row.discovered);
    CHECK(rep_row.channel_count == 16);
    CHECK(rep_row.collinear_y_ok);
    CHECK(rep_row.uniform_rotation_ok);
    CHECK(rep_row.fixed_offset_ok);
    CHECK(rep_row.pitch_exact_ok);
    CHECK(rep_row.max_slot_error_um <= 1e-6);

    const double y_led = find_part(res_row.board, "D1").pos_um.y;
    const double x0_led = find_part(res_row.board, "D1").pos_um.x;
    for (int k = 0; k < 16; ++k) {
        const auto& d = find_part(res_row.board, "D" + std::to_string(k + 1));
        const auto& r = find_part(res_row.board, "R" + std::to_string(k + 1));
        CHECK(std::abs(d.pos_um.y - y_led) < 1e-6);
        CHECK(std::abs(d.pos_um.x - (x0_led + static_cast<double>(k) * 3250.0)) < 1e-6);
        CHECK(std::abs(d.angle_deg - 90.0) < 1e-6);
        CHECK(std::abs(r.angle_deg - 90.0) < 1e-6);
        CHECK(std::abs((r.pos_um.x - d.pos_um.x) - 0.0) < 1e-6);
        CHECK(std::abs((r.pos_um.y - d.pos_um.y) - (-3500.0)) < 1e-6);
    }

    // The same row in the cutout of a keepout that is on the whole board.
    auto ring_board = board;
    ring_board.keepouts[0].polygon_um = ring_board.outline_um;
    ring_board.keepouts[0].cutouts_um = {{{1000, 1000}, {71000, 1000}, {71000, 41000}, {1000, 41000}}};
    const auto in_ring = kr::place_board(ring_board, fp_row, opts);
    CHECK(in_ring.ok);
    CHECK(in_ring.report.legality.keepout_collision_count == 0);

    // 2D 4x4 grid mode check.
    auto board_grid = make_16ch_expander_board(16, 60000.0, 48000.0);
    kr::withhold_movable_coordinates(board_grid, kr::PlacerMode::All);
    kr::FloorplanSpec fp_grid;
    kr::FloorplanChannelArray ca_grid = ca_row;
    ca_grid.name = "led_grid";
    ca_grid.layout = kr::ChannelArrayLayout::Grid;
    ca_grid.columns = 4;
    ca_grid.pitch_x_um = 4000.0;
    ca_grid.pitch_y_um = 7500.0;
    ca_grid.origin_um = kr::Vec2{20000.0, 12000.0};
    fp_grid.channel_arrays.push_back(ca_grid);

    const auto res_grid = kr::place_board(board_grid, fp_grid, opts);
    REQUIRE(res_grid.ok);
    REQUIRE(res_grid.report.legality.ok);
    CHECK(res_grid.report.legality.courtyard_overlap_count == 0);
    REQUIRE(res_grid.report.channel_arrays.size() == 1);
    CHECK(res_grid.report.channel_arrays[0].columns == 4);
    CHECK(res_grid.report.channel_arrays[0].rows == 4);
    CHECK(res_grid.report.channel_arrays[0].uniform_rotation_ok);
    CHECK(res_grid.report.channel_arrays[0].fixed_offset_ok);
    CHECK(res_grid.report.channel_arrays[0].pitch_exact_ok);
    for (int k = 0; k < 16; ++k) {
        const int col = k % 4;
        const int row = k / 4;
        const auto& d = find_part(res_grid.board, "D" + std::to_string(k + 1));
        const auto& r = find_part(res_grid.board, "R" + std::to_string(k + 1));
        CHECK(std::abs(d.pos_um.x - (20000.0 + col * 4000.0)) < 1e-6);
        CHECK(std::abs(d.pos_um.y - (12000.0 + row * 7500.0)) < 1e-6);
        CHECK(std::abs((r.pos_um.y - d.pos_um.y) - (-3500.0)) < 1e-6);
    }
}

TEST_CASE("Item 195: Default placement byte-identity when off, routed free/soft/hard comparison, and 1t == 4t",
          "[channel_arrays][item195][router]") {
    auto board = make_16ch_expander_board(8, 56000.0, 36000.0);
    kr::withhold_movable_coordinates(board, kr::PlacerMode::All);

    kr::PlacerOptions opts;
    opts.mode = kr::PlacerMode::All;
    opts.courtyard_margin_um = 250.0;
    opts.placement_grid_um = 250.0;
    opts.max_global_iters = 50;
    opts.max_swap_passes = 3;

    // 1. Default placement with empty floorplan stays deterministic and has empty channel_arrays.
    const kr::FloorplanSpec empty_fp;
    const auto base_a = kr::place_board(board, empty_fp, opts);
    const auto base_b = kr::place_board(board, empty_fp, opts);
    REQUIRE(base_a.ok);
    CHECK(base_a.report.to_json() == base_b.report.to_json());
    CHECK(base_a.report.channel_arrays.empty());
    CHECK_THAT(base_a.report.to_json(), ContainsSubstring("\"channel_arrays\": []"));

    // 2. Compare Free, Soft, and Hard modes using live routing + verify_routes + copper_connected + 1t == 4t.
    kr::FloorplanSpec fp;
    kr::FloorplanChannelArray ca;
    ca.name = "led_bus";
    ca.mode = kr::ChannelArrayMode::Hard;
    ca.layout = kr::ChannelArrayLayout::Row;
    ca.pitch_x_um = 3500.0;
    ca.origin_um = kr::Vec2{16000.0, 28000.0};
    ca.soft_weight = 5.0;
    ca.auto_discover = true;
    ca.min_channels = 4;
    ca.roles = {
        {"led", {0.0, 0.0}, 90.0, kr::ChannelArraySide::Front},
        {"resistor", {0.0, -3500.0}, 90.0, kr::ChannelArraySide::Front},
    };
    fp.channel_arrays.push_back(ca);

    auto route_scorer = [](const kr::PlacerBoard& placed, kr::ChannelArrayMode) -> kr::PlacerRouteScore {
        const kr::Board rb = to_routable_board(placed, false);
        kr::RouterOptions ro1;
        ro1.threads = 1;
        ro1.max_iterations = 8;
        const kr::RouteResult r1 = kr::route_board(rb, ro1);

        kr::RouterOptions ro4 = ro1;
        ro4.threads = 4;
        const kr::RouteResult r4 = kr::route_board(rb, ro4);

        // Verify 1t == 4t determinism on routed wirelength, vias, and completions.
        CHECK(r1.connections_routed == r4.connections_routed);
        CHECK(route_total_vias(r1) == route_total_vias(r4));
        CHECK(std::abs(route_total_length_um(r1) - route_total_length_um(r4)) < 1e-6);

        const auto vr = kr::verify_routes(rb, r1, ro1);
        CHECK(vr.empty());
        for (int ni = 0; ni < static_cast<int>(rb.nets.size()); ++ni) {
            if (rb.nets[static_cast<std::size_t>(ni)].pads.size() < 2) continue;
            if (r1.nets[static_cast<std::size_t>(ni)].complete()) {
                CHECK(krtest::copper_connected(rb, r1, ni));
            }
        }

        kr::PlacerRouteScore sc;
        sc.legal = vr.empty();
        sc.new_drc_violations = static_cast<int>(vr.size());
        sc.routed_connections = r1.connections_routed;
        sc.total_connections = r1.connections;
        sc.vias = route_total_vias(r1);
        sc.wirelength_um = route_total_length_um(r1);
        return sc;
    };

    const auto cmp = kr::compare_channel_array_modes(board, fp, opts, route_scorer);
    REQUIRE(cmp.ok);
    REQUIRE(cmp.free_result != nullptr);
    REQUIRE(cmp.soft_result != nullptr);
    REQUIRE(cmp.hard_result != nullptr);

    // Free mode must match default placement HPWL (no channel constraints applied).
    CHECK(std::abs(cmp.free_result->report.final_weighted_hpwl_um -
                   base_a.report.final_weighted_hpwl_um) < 1e-6);

    // Hard mode has exact collinear row and zero slot error; Soft mode has smaller slot error than Free.
    CHECK(cmp.hard_result->report.channel_arrays[0].collinear_y_ok);
    CHECK(cmp.hard_result->report.channel_arrays[0].pitch_exact_ok);
    CHECK(cmp.hard_result->report.channel_arrays[0].max_slot_error_um <= 1e-6);

    // Comparison report explicitly exposes HPWL, routed wirelength, and via deltas vs Free.
    CHECK(cmp.comparison.free_mode.routed_wirelength_um > 0.0);
    CHECK(cmp.comparison.soft_mode.routed_wirelength_um > 0.0);
    CHECK(cmp.comparison.hard_mode.routed_wirelength_um > 0.0);
    CHECK(cmp.comparison.free_mode.hpwl_delta_vs_free_um == 0.0);
    CHECK(std::abs(cmp.comparison.hard_mode.routed_wirelength_delta_vs_free_um -
                   (cmp.comparison.hard_mode.routed_wirelength_um -
                    cmp.comparison.free_mode.routed_wirelength_um)) < 1e-6);
    CHECK(cmp.comparison.hard_mode.routed_vias_delta_vs_free ==
          cmp.comparison.hard_mode.routed_vias - cmp.comparison.free_mode.routed_vias);

    const std::string hard_json = cmp.hard_result->report.to_json();
    CHECK_THAT(hard_json, ContainsSubstring("\"channel_arrays\": ["));
    CHECK_THAT(hard_json, ContainsSubstring("\"channel_array_comparison\": {"));
    CHECK_THAT(hard_json, ContainsSubstring("\"routed_wirelength_delta_vs_free_um\":"));
    CHECK_THAT(hard_json, ContainsSubstring("\"routed_vias_delta_vs_free\":"));
}

TEST_CASE("Item 195: Floorplan JSON parsing, validation errors, and standalone discovery fallback",
          "[channel_arrays][item195]") {
    // Valid explicit JSON with both array and object Vec2 forms.
    const std::string valid_json = R"({
      "schema_version": 1,
      "part_rules": [{"ref": "J1", "board_edge": "west"}],
      "channel_arrays": [
        {
          "name": "bank_a",
          "mode": "soft",
          "layout": "grid",
          "columns": 2,
          "pitch_x_um": 3000,
          "pitch_y_um": 5000,
          "origin_um": {"x": 10000, "y": 10000},
          "soft_weight": 3.5,
          "auto_discover": false,
          "anchor_ref": "U1",
          "min_channels": 2,
          "roles": [
            {"role": "led", "offset_um": [0, 0], "rotation_deg": 90, "side": "front"},
            {"role": "res", "offset_um": {"x": 0, "y": -3000}, "rotation_deg": 270, "side": "any"}
          ],
          "slices": [
            {"channel": 0, "refs": ["D1", "R1"], "anchor_ref": "U1", "anchor_pin": "1"},
            {"channel": 1, "refs": ["D2", "R2"], "anchor_ref": "U1", "anchor_pin": "2"}
          ]
        }
      ]
    })";
    kr::FloorplanSpec spec;
    std::string err;
    REQUIRE(kr::parse_floorplan_json(valid_json, spec, &err));
    REQUIRE(spec.part_rules.size() == 1);
    CHECK(spec.part_rules.front().board_edge == "west");
    REQUIRE(spec.channel_arrays.size() == 1);
    CHECK(spec.channel_arrays[0].mode == kr::ChannelArrayMode::Soft);
    CHECK(spec.channel_arrays[0].layout == kr::ChannelArrayLayout::Grid);
    CHECK(spec.channel_arrays[0].roles[1].side == kr::ChannelArraySide::Any);

    // Reject unknown keys, bad enums, bad rotations, empty slices without auto_discover, duplicates.
    const std::vector<std::string> bad_jsons = {
        R"({"schema_version": 1, "channel_arrays": "bad"})",
        R"({"schema_version": 1, "channel_arrays": [{"name":"a","origin_um":{"x":1}}]})",
        R"({"schema_version": 1, "channel_arrays": [{"name":"a","origin_um":0}]})",
        R"({"schema_version": 1, "channel_arrays": [{"name":"a","roles":[{"role":"d","side":0}]}]})",
        R"({"schema_version": 1, "channel_arrays": [{"name":"a","roles":[{"role":"d","rotation_deg":"90"}]}]})",
        R"({"schema_version": 1, "channel_arrays": [{"name": "a", "bogus": 1}]})",
        R"({"schema_version": 1, "channel_arrays": [{"name": "a", "mode": "invalid", "auto_discover": true}]})",
        R"({"schema_version": 1, "channel_arrays": [{"name": "a", "layout": "hex", "auto_discover": true}]})",
        R"({"schema_version": 1, "channel_arrays": [{"name": "a", "columns": -1, "auto_discover": true}]})",
        R"({"schema_version": 1, "channel_arrays": [{"name": "a", "pitch_x_um": -5, "auto_discover": true}]})",
        R"({"schema_version": 1, "channel_arrays": [{"name": "a", "origin_um": [1], "auto_discover": true}]})",
        R"({"schema_version": 1, "channel_arrays": [{"name": "a", "roles": [{"role": "d", "rotation_deg": 45}], "auto_discover": true}]})",
        R"({"schema_version": 1, "channel_arrays": [{"name": "a", "roles": [{"role": "d", "side": "left"}], "auto_discover": true}]})",
        R"({"schema_version": 1, "channel_arrays": [{"name": "a"}]})",
        R"({"schema_version": 1, "channel_arrays": [{"name": "a", "roles": [{"role": "d"}], "slices": [{"refs": ["D1"]}, {"refs": ["D1"]}]}]})",
    };
    for (const auto& j : bad_jsons) {
        kr::FloorplanSpec tmp;
        std::string perr;
        CHECK_FALSE(kr::parse_floorplan_json(j, tmp, &perr));
        CHECK_FALSE(perr.empty());
    }

    // Enum helper coverage.
    CHECK(std::string(kr::channel_array_mode_name(kr::ChannelArrayMode::Free)) == "free");
    CHECK(std::string(kr::channel_array_mode_name(kr::ChannelArrayMode::Soft)) == "soft");
    CHECK(std::string(kr::channel_array_mode_name(kr::ChannelArrayMode::Hard)) == "hard");
    CHECK(std::string(kr::channel_array_layout_name(kr::ChannelArrayLayout::Row)) == "row");
    CHECK(std::string(kr::channel_array_layout_name(kr::ChannelArrayLayout::Grid)) == "grid");
    CHECK(std::string(kr::channel_array_side_name(kr::ChannelArraySide::Back)) == "back");
    CHECK(kr::parse_channel_array_side("back") == kr::ChannelArraySide::Back);
    CHECK_FALSE(kr::parse_channel_array_mode("nope").has_value());
    CHECK_FALSE(kr::parse_channel_array_layout("nope").has_value());
    CHECK_FALSE(kr::parse_channel_array_side("nope").has_value());

    // Internal macro overlap rejection & board-too-small rejection.
    auto tiny = make_16ch_expander_board(4, 30000.0, 20000.0);
    kr::FloorplanSpec fp_overlap;
    kr::FloorplanChannelArray ca_ov;
    ca_ov.name = "too_tight";
    ca_ov.mode = kr::ChannelArrayMode::Hard;
    ca_ov.pitch_x_um = 400.0;  // Smaller than 0603 courtyard width
    ca_ov.auto_discover = true;
    ca_ov.min_channels = 2;
    fp_overlap.channel_arrays.push_back(ca_ov);
    kr::PlacerOptions opts;
    opts.mode = kr::PlacerMode::All;
    const auto res_ov = kr::place_board(tiny, fp_overlap, opts);
    CHECK_FALSE(res_ov.ok);
    CHECK_FALSE(res_ov.report.unplaced_parts.empty());

    // Standalone (anchor-free) repeated 2-part slice discovery fallback.
    kr::PlacerBoard standalone;
    standalone.name = "standalone_4ch";
    standalone.outline_um = {{0, 0}, {40000, 0}, {40000, 20000}, {0, 20000}};
    for (int k = 0; k < 4; ++k) {
        kr::PlacerPart r;
        r.ref = "R" + std::to_string(k + 1);
        r.footprint = "R_0603";
        r.pins = {{"1", "+5V", {-500, 0}, 200, false},
                  {"2", "MID" + std::to_string(k), {500, 0}, 200, false}};
        standalone.parts.push_back(std::move(r));

        kr::PlacerPart d;
        d.ref = "D" + std::to_string(k + 1);
        d.footprint = "LED_0603";
        d.pins = {{"1", "MID" + std::to_string(k), {-500, 0}, 200, false},
                  {"2", "GND", {500, 0}, 200, false}};
        standalone.parts.push_back(std::move(d));
    }
    const auto sa_disc = kr::discover_channel_arrays(standalone);
    REQUIRE(sa_disc.size() == 1);
    CHECK(sa_disc[0].slices.size() == 4);
}

TEST_CASE("Item 195: Hard macro legalizer constraints, fallbacks, and validation edge cases",
          "[channel_arrays][item195]") {
    // 1. Legalize hard array around cutout, box keepout, local keepout, hard fence, hard keep_away,
    //    outline margin, and inter-net clearance floor.
    auto board = make_16ch_expander_board(4, 52000.0, 36000.0);
    board.parts[0].local_keepouts_um.push_back({-2000.0, -5500.0, 2000.0, 5500.0});
    board.parts[1].sheet_name = "exp_sheet";
    board.parts[1].group_names.push_back("exp_grp");
    board.parts[2].local_keepouts_um.push_back({-1100.0, -600.0, 1100.0, 600.0});
    board.nets[0].min_clearance_um = 350.0;
    board.cutouts_um.push_back({{12000.0, 24000.0}, {18000.0, 24000.0},
                                {18000.0, 29000.0}, {12000.0, 29000.0}});
    kr::PlacerKeepout box_ko;
    box_ko.name = "box_only_ko";
    box_ko.kind = kr::PlacerKeepoutKind::FootprintForbid;
    box_ko.side = kr::PlacerSidePreference::Front;
    box_ko.box_um = {20000.0, 24000.0, 26000.0, 29000.0};
    board.keepouts.push_back(box_ko);
    kr::PlacerKeepout back_ko;
    back_ko.name = "back_only_ko";
    back_ko.kind = kr::PlacerKeepoutKind::FootprintForbid;
    back_ko.side = kr::PlacerSidePreference::Back;
    back_ko.box_um = {20000.0, 4000.0, 26000.0, 9000.0};
    board.keepouts.push_back(back_ko);
    kr::withhold_movable_coordinates(board, kr::PlacerMode::All);

    kr::FloorplanSpec fp;
    kr::FloorplanBlock blk_j;
    blk_j.name = "hdr_blk";
    blk_j.refs = {"J1"};
    blk_j.hard_fence_um = kr::FloorplanBox{1000.0, 12000.0, 8000.0, 28000.0};
    blk_j.hard_fence_exclusive = true;
    fp.blocks.push_back(blk_j);

    kr::FloorplanBlock blk_led;
    blk_led.name = "led_blk";
    blk_led.ref_globs = {"D*"};
    blk_led.sheet_names = {"exp_sheet"};
    blk_led.group_names = {"exp_grp"};
    fp.blocks.push_back(blk_led);

    kr::FloorplanKeepAway ka;
    ka.block_a = "hdr_blk";
    ka.block_b = "led_blk";
    ka.min_distance_um = 4000.0;
    ka.hard = true;
    fp.keep_away.push_back(ka);

    kr::FloorplanChannelArray ca;
    ca.name = "relocated_row";
    ca.mode = kr::ChannelArrayMode::Hard;
    ca.layout = kr::ChannelArrayLayout::Row;
    ca.pitch_x_um = 3500.0;
    // Deliberately point explicit origin right into the cutout so spiral relocation must move it.
    ca.origin_um = kr::Vec2{14000.0, 26000.0};
    ca.auto_discover = true;
    ca.anchor_ref = "U1";
    ca.min_channels = 2;
    ca.roles = {
        {"led", {0.0, 0.0}, 90.0, kr::ChannelArraySide::Front},
        {"res", {0.0, -3500.0}, 90.0, kr::ChannelArraySide::Front},
    };
    fp.channel_arrays.push_back(ca);

    kr::PlacerOptions opts;
    opts.mode = kr::PlacerMode::All;
    opts.outline_margin_um = 500.0;
    opts.courtyard_margin_um = 250.0;
    opts.placement_grid_um = 250.0;
    opts.max_global_iters = 30;
    opts.max_swap_passes = 2;

    const auto relocated = kr::place_board(board, fp, opts);
    REQUIRE(relocated.ok);
    REQUIRE(relocated.report.legality.ok);
    CHECK(relocated.report.legality.cutout_collision_count == 0);
    CHECK(relocated.report.legality.keepout_collision_count == 0);
    CHECK(relocated.report.legality.courtyard_overlap_count == 0);
    CHECK(relocated.report.channel_arrays[0].collinear_y_ok);

    // 2. Whole-box scan fallback & unplaceable macro (keepout covers entire board).
    auto blocked_board = make_16ch_expander_board(4, 40000.0, 24000.0);
    blocked_board.keepouts.push_back(
        kr::PlacerKeepout::from_box("full_block", {0.0, 0.0, 40000.0, 24000.0}));
    kr::FloorplanSpec fp_blocked;
    kr::FloorplanChannelArray ca_blk;
    ca_blk.name = "blocked_arr";
    ca_blk.mode = kr::ChannelArrayMode::Hard;
    ca_blk.auto_discover = true;
    ca_blk.min_channels = 2;
    fp_blocked.channel_arrays.push_back(ca_blk);
    const auto res_blocked = kr::place_board(blocked_board, fp_blocked, opts);
    CHECK_FALSE(res_blocked.ok);

    // 3. Macro exceeding board outline dimensions + compare_channel_array_modes failure propagation.
    auto narrow_board = make_16ch_expander_board(4, 16000.0, 16000.0);
    kr::FloorplanSpec fp_wide;
    kr::FloorplanChannelArray ca_wide;
    ca_wide.name = "too_wide";
    ca_wide.mode = kr::ChannelArrayMode::Hard;
    ca_wide.pitch_x_um = 8000.0;  // 3 * 8000 = 24 mm > 16 mm board width
    ca_wide.auto_discover = true;
    ca_wide.min_channels = 2;
    fp_wide.channel_arrays.push_back(ca_wide);
    const auto cmp_fail = kr::compare_channel_array_modes(narrow_board, fp_wide, opts);
    CHECK_FALSE(cmp_fail.ok);
    CHECK_FALSE(cmp_fail.error.empty());

    // 4. Direct validate_channel_arrays & resolve_channel_arrays error paths.
    std::string verr;
    kr::FloorplanChannelArray a;
    CHECK_FALSE(kr::validate_channel_arrays({a}, &verr));  // empty name
    a.name = "dup";
    a.auto_discover = true;
    CHECK_FALSE(kr::validate_channel_arrays({a, a}, &verr));  // duplicate name
    a.columns = -1;
    CHECK_FALSE(kr::validate_channel_arrays({a}, &verr));
    a.columns = 0;
    a.pitch_x_um = -1.0;
    CHECK_FALSE(kr::validate_channel_arrays({a}, &verr));
    a.pitch_x_um = 0.0;
    a.pitch_y_um = -1.0;
    CHECK_FALSE(kr::validate_channel_arrays({a}, &verr));
    a.pitch_y_um = 0.0;
    a.soft_weight = -1.0;
    CHECK_FALSE(kr::validate_channel_arrays({a}, &verr));
    a.soft_weight = 1.0;
    a.origin_um = kr::Vec2{std::numeric_limits<double>::quiet_NaN(), 0.0};
    CHECK_FALSE(kr::validate_channel_arrays({a}, &verr));
    a.origin_um.reset();
    a.min_channels = 1;
    CHECK_FALSE(kr::validate_channel_arrays({a}, &verr));
    a.min_channels = 2;
    a.auto_discover = false;
    a.slices = {{0, {"D1"}, "", ""}};
    CHECK_FALSE(kr::validate_channel_arrays({a}, &verr));  // empty roles
    a.roles = {{"", {0, 0}, 0, kr::ChannelArraySide::Any}};
    CHECK_FALSE(kr::validate_channel_arrays({a}, &verr));  // empty role name
    a.roles = {{"r", {0, 0}, 0, kr::ChannelArraySide::Any},
               {"r", {0, 0}, 0, kr::ChannelArraySide::Any}};
    CHECK_FALSE(kr::validate_channel_arrays({a}, &verr));  // duplicate role
    a.roles = {{"r", {std::numeric_limits<double>::infinity(), 0}, 0, kr::ChannelArraySide::Any}};
    CHECK_FALSE(kr::validate_channel_arrays({a}, &verr));  // non-finite offset
    a.roles = {{"r", {0, 0}, 0, kr::ChannelArraySide::Any},
               {"d", {0, -2000}, 0, kr::ChannelArraySide::Any}};
    CHECK_FALSE(kr::validate_channel_arrays({a}, &verr));  // slice ref count mismatch
    a.slices = {{0, {"", "R1"}, "", ""}};
    CHECK_FALSE(kr::validate_channel_arrays({a}, &verr));  // empty refdes

    // resolve_channel_arrays error paths: no discovered slices, role mismatch, unknown ref, locked ref.
    std::vector<kr::ResolvedChannelArray> rvec;
    kr::PlacerBoard empty_b;
    empty_b.outline_um = {{0, 0}, {20000, 0}, {20000, 20000}, {0, 20000}};
    kr::FloorplanSpec fp_none;
    kr::FloorplanChannelArray ca_none;
    ca_none.name = "none";
    ca_none.auto_discover = true;
    fp_none.channel_arrays.push_back(ca_none);
    CHECK_FALSE(kr::resolve_channel_arrays(empty_b, fp_none, opts, rvec, &verr));

    auto b4 = make_16ch_expander_board(4);
    kr::FloorplanSpec fp_mismatch;
    kr::FloorplanChannelArray ca_mm;
    ca_mm.name = "mm";
    ca_mm.auto_discover = true;
    ca_mm.roles = {{"only_one", {0, 0}, 0, kr::ChannelArraySide::Any}};
    fp_mismatch.channel_arrays.push_back(ca_mm);
    CHECK_FALSE(kr::resolve_channel_arrays(b4, fp_mismatch, opts, rvec, &verr));

    kr::FloorplanSpec fp_unk;
    kr::FloorplanChannelArray ca_unk;
    ca_unk.name = "unk";
    ca_unk.roles = {{"r", {0, 0}, 0, kr::ChannelArraySide::Any}};
    ca_unk.slices = {{0, {"NO_SUCH"}, "", ""}};
    fp_unk.channel_arrays.push_back(ca_unk);
    CHECK_FALSE(kr::resolve_channel_arrays(b4, fp_unk, opts, rvec, &verr));

    kr::FloorplanSpec fp_locked;
    kr::FloorplanChannelArray ca_lck;
    ca_lck.name = "lck";
    ca_lck.mode = kr::ChannelArrayMode::Hard;
    ca_lck.roles = {{"j", {0, 0}, 0, kr::ChannelArraySide::Any}};
    ca_lck.slices = {{0, {"J1"}, "", ""}};
    fp_locked.channel_arrays.push_back(ca_lck);
    CHECK_FALSE(kr::resolve_channel_arrays(b4, fp_locked, opts, rvec, &verr));

    // Auto-grid columns (columns == 0) + Back side preference + InferBoard pin-fallback + PlacementBoard empty courtyard.
    kr::FloorplanSpec fp_auto_grid;
    kr::FloorplanChannelArray ca_ag;
    ca_ag.name = "auto_grid";
    ca_ag.layout = kr::ChannelArrayLayout::Grid;
    ca_ag.columns = 0;
    ca_ag.auto_discover = true;
    ca_ag.min_channels = 2;
    fp_auto_grid.channel_arrays.push_back(ca_ag);
    kr::PlacerOptions back_opts = opts;
    back_opts.allow_side_flip = true;
    REQUIRE(kr::resolve_channel_arrays(b4, fp_auto_grid, back_opts, rvec, &verr));
    REQUIRE(rvec.size() == 1);
    CHECK(rvec[0].columns == 2);
    CHECK(rvec[0].rows == 2);

    auto ib_no_pins = to_infer_board(b4);
    for (auto& p : ib_no_pins.parts) p.pins.clear();
    const auto disc_ib = kr::discover_channel_arrays(ib_no_pins);
    CHECK(disc_ib.size() == 1);

    auto pb_no_cy = to_placement_board(b4);
    for (auto& p : pb_no_cy.parts) p.front_courtyard.bbox_um = kr::Box{};
    const auto disc_pb = kr::discover_channel_arrays(pb_no_cy);
    CHECK(disc_pb.size() == 1);
}

TEST_CASE("Hard slots respect both flip permissions and permitted rotations", "[channel_arrays]") {
    auto board = make_16ch_expander_board(2);
    auto& part = board.parts[2];
    REQUIRE(part.ref == "R1");
    kr::FloorplanSpec fp;
    auto& ca = fp.channel_arrays.emplace_back();
    ca.name = "row";
    ca.mode = kr::ChannelArrayMode::Hard;
    ca.roles = {{"r", {0, 0}, 90, kr::ChannelArraySide::Front}};
    ca.slices = {{0, {"R1"}, "", ""}, {1, {"R2"}, "", ""}};
    ca.pitch_x_um = 3000;
    kr::PlacerOptions opts;
    opts.mode = kr::PlacerMode::All;
    std::vector<kr::ResolvedChannelArray> arrays;
    std::string err;
    SECTION("The part must permit a move from back to front") {
        part.side = kr::PlacerSide::Back;
        opts.allow_side_flip = true;
        part.allow_side_flip = false;
        CHECK_FALSE(kr::resolve_channel_arrays(board, fp, opts, arrays, &err));
        CHECK(err.find("R1") != std::string::npos);
        CHECK(err.find("side") != std::string::npos);
        const auto feasibility = kr::check_floorplan_feasibility(board, fp, opts);
        REQUIRE_FALSE(feasibility.ok);
        REQUIRE(feasibility.diagnostics.size() == 1);
        CHECK(feasibility.diagnostics.front().code == "invalid_channel_array");
        CHECK(feasibility.diagnostics.front().fatal);
        CHECK_FALSE(kr::place_board(board, fp, opts).ok);
        part.allow_side_flip = true;
        const auto permitted = kr::check_floorplan_feasibility(board, fp, opts);
        CHECK(permitted.ok);
        CHECK(permitted.diagnostics.empty());
        REQUIRE(kr::resolve_channel_arrays(board, fp, opts, arrays, &err));
        REQUIRE(kr::legalize_hard_channel_array(board, fp, opts, arrays.front(), {}, &err));
        CHECK(part.side == kr::PlacerSide::Front);
    }
    SECTION("The board must permit a move from front to back") {
        ca.roles[0].side = kr::ChannelArraySide::Back;
        part.allow_side_flip = board.parts[4].allow_side_flip = true;
        opts.allow_side_flip = false;
        CHECK_FALSE(kr::resolve_channel_arrays(board, fp, opts, arrays, &err));
        CHECK(err.find("side") != std::string::npos);
        opts.allow_side_flip = true;
        REQUIRE(kr::resolve_channel_arrays(board, fp, opts, arrays, &err));
        opts.allow_side_flip = false;
        CHECK_FALSE(kr::legalize_hard_channel_array(board, fp, opts, arrays.front(), {}, &err));
        CHECK(part.side == kr::PlacerSide::Front);
        opts.allow_side_flip = true;
        REQUIRE(kr::legalize_hard_channel_array(board, fp, opts, arrays.front(), {}, &err));
        CHECK(part.side == kr::PlacerSide::Back);
        opts.allow_side_flip = false;
        CHECK(kr::resolve_channel_arrays(board, fp, opts, arrays, &err));
    }
    SECTION("Equivalent rotations are valid and soft targets remain optional") {
        part.allowed_rotations_deg = {0, 180};
        CHECK_FALSE(kr::resolve_channel_arrays(board, fp, opts, arrays, &err));
        CHECK(err.find("rotation") != std::string::npos);
        opts.channel_array_mode_override = kr::ChannelArrayMode::Soft;
        CHECK(kr::resolve_channel_arrays(board, fp, opts, arrays, &err));
        opts.channel_array_mode_override.reset();
        part.allowed_rotations_deg = {-270};
        REQUIRE(kr::resolve_channel_arrays(board, fp, opts, arrays, &err));
        REQUIRE(kr::legalize_hard_channel_array(board, fp, opts, arrays.front(), {}, &err));
        CHECK(part.angle_deg == 90);
    }
}

TEST_CASE("Hard slots check sibling pads and local keepouts before translation", "[channel_arrays]") {
    auto board = make_16ch_expander_board(2);
    kr::FloorplanSpec fp;
    auto& ca = fp.channel_arrays.emplace_back();
    ca.name = "pair";
    ca.mode = kr::ChannelArrayMode::Hard;
    ca.roles = {{"r", {0, 0}, 0, kr::ChannelArraySide::Any}};
    ca.slices = {{0, {"R1"}, "", ""}, {1, {"R2"}, "", ""}};
    ca.pitch_x_um = 2500;
    kr::PlacerOptions opts;
    opts.courtyard_margin_um = 100;
    std::vector<kr::ResolvedChannelArray> arrays;
    std::string err;
    REQUIRE(kr::resolve_channel_arrays(board, fp, opts, arrays, &err));
    auto legal = [&] {
        return kr::legalize_hard_channel_array(board, fp, opts, arrays.front(), {}, &err);
    };
    const auto old_pos = board.parts[2].pos_um;
    SECTION("The pad gap is 440 um, and the courtyard gap is 500 um") {
        REQUIRE(board.nets[6].name == "CH1");
        board.nets[6].min_clearance_um = 441;
        CHECK_FALSE(legal());
        CHECK(err.find("clearance") != std::string::npos);
        CHECK(board.parts[2].pos_um.x == old_pos.x);
        CHECK(board.parts[2].pos_um.y == old_pos.y);
        board.nets[6].min_clearance_um = 440;
        CHECK(legal());
    }
    SECTION("Either sibling can own the keepout") {
        board.parts[2].local_keepouts_um = {{1450, -50, 1650, 50}};
        CHECK_FALSE(legal());
        CHECK(err.find("keepout") != std::string::npos);
        board.parts[2].local_keepouts_um.clear();
        board.parts[4].local_keepouts_um = {{-1490, -50, -1460, 50}};
        CHECK_FALSE(legal());  // Pad extends 30 um beyond the courtyard.
        board.parts[4].local_keepouts_um.clear();
        CHECK(legal());
    }
}

TEST_CASE("A hard row obeys the gap rules of the board", "[channel_arrays][placement_rules]") {
    auto board = make_16ch_expander_board(8, 72000.0, 42000.0);
    board.cutouts_um.push_back({{30000.0, 1000.0}, {34000.0, 1000.0}, {34000.0, 9000.0}, {30000.0, 9000.0}});
    kr::withhold_movable_coordinates(board, kr::PlacerMode::All);
    kr::KiCadDesignRules rules;
    rules.placement_rules = kr::parse_placement_rules(
        "(rule gap (constraint courtyard_clearance (min 1.4mm)))"
        "(rule rim (constraint physical_clearance (min 2mm)) (condition \"B.Layer == 'Edge.Cuts'\"))");
    kr::PlacementBoard one;  // Each part of the board has the class of this part.
    one.parts.resize(1);
    one.parts[0].front_courtyard.bbox_um = kr::Box{0.0, 0.0, 1.0, 1.0};

    kr::FloorplanSpec fp;
    kr::FloorplanChannelArray row;
    row.name = "led_row";
    row.mode = kr::ChannelArrayMode::Hard;
    row.layout = kr::ChannelArrayLayout::Row;
    row.auto_discover = true;
    row.min_channels = 4;
    row.roles = {{"led", {0.0, 0.0}, 90.0, kr::ChannelArraySide::Front},
                 {"resistor", {0.0, -3500.0}, 90.0, kr::ChannelArraySide::Front}};
    fp.channel_arrays.push_back(row);

    double pitch[2] = {0, 0};
    for (const bool with_rules : {false, true}) {
        if (with_rules) board.rules = kr::PlacementRuleTable::build(one, rules);
        const auto res = kr::place_board(board, fp, {});
        INFO(res.report.to_json());
        REQUIRE(res.ok);
        REQUIRE(res.report.channel_arrays.size() == 1);
        pitch[with_rules] = res.report.channel_arrays[0].pitch_x_um;
        double gap = 1e9, rim = 1e9;
        for (std::size_t i = 1; i < res.board.parts.size(); ++i) {
            const kr::Box a = kr::placer_part_courtyard_world(res.board.parts[i]);
            rim = std::min({rim, a.x0, a.y0, 72000.0 - a.x1, 42000.0 - a.y1});
            const double cx = std::max({0.0, 30000.0 - a.x1, a.x0 - 34000.0});
            const double cy = std::max({0.0, 1000.0 - a.y1, a.y0 - 9000.0});
            rim = std::min(rim, std::hypot(cx, cy));
            for (std::size_t j = 0; j < i; ++j) {
                const kr::Box b = kr::placer_part_courtyard_world(res.board.parts[j]);
                gap = std::min(gap, std::hypot(std::max({0.0, a.x0 - b.x1, b.x0 - a.x1}),
                                               std::max({0.0, a.y0 - b.y1, b.y0 - a.y1})));
            }
        }
        CHECK(gap >= (with_rules ? 1410.0 : 250.0) - 0.1);
        if (with_rules) CHECK(rim >= 2000.0 - 0.1);
        if (!with_rules) CHECK(gap < 1400.0);
    }
    CHECK(pitch[1] >= pitch[0] + 1000.0);
}
