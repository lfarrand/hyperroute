// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 428: functional-block floorplan editor, advisory area estimate,
// Item 388 reference-circuit matcher, and private-copy placement and route preview.
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "kr/block_floorplan.hpp"
#include "route_checks.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

struct SynthPad {
    std::string num;
    std::string net;
    std::string pin_function;
};

struct SynthPart {
    std::string ref;
    std::string value;
    std::string lib_id;
    std::string uuid;
    std::string mpn;
    double x_mm = 0.0;
    double y_mm = 0.0;
    double angle = 0.0;
    bool locked = false;
    std::vector<SynthPad> pads;
};

std::string build_kicad_board(const std::vector<SynthPart>& parts,
                              double width_mm = 60.0,
                              double height_mm = 45.0) {
    std::set<std::string> net_set;
    for (const auto& p : parts) {
        for (const auto& pad : p.pads) {
            if (!pad.net.empty()) net_set.insert(pad.net);
        }
    }
    std::vector<std::string> nets(net_set.begin(), net_set.end());
    std::map<std::string, int> net_id;
    net_id[""] = 0;
    for (std::size_t i = 0; i < nets.size(); ++i) net_id[nets[i]] = static_cast<int>(i + 1);

    std::ostringstream os;
    os << "(kicad_pcb (version 20240108) (generator \"test_item428\")\n"
       << "  (layers (0 \"F.Cu\" signal) (31 \"B.Cu\" signal) "
          "(44 \"Edge.Cuts\" user) (46 \"B.CrtYd\" user) (47 \"F.CrtYd\" user))\n"
       << "  (net 0 \"\")\n";
    for (std::size_t i = 0; i < nets.size(); ++i) {
        os << "  (net " << (i + 1) << " \"" << nets[i] << "\")\n";
    }
    os << "  (gr_rect (start 0 0) (end " << width_mm << " " << height_mm
       << ") (layer \"Edge.Cuts\") (width 0.1))\n";

    for (const auto& p : parts) {
        os << "  (footprint \"" << p.lib_id << "\" " << (p.locked ? "(locked yes) " : "")
           << "(layer \"F.Cu\") (uuid \"" << p.uuid << "\") (at " << p.x_mm << " " << p.y_mm << " "
           << p.angle << ")\n"
           << "    (property \"Reference\" \"" << p.ref << "\" (at 0 0) (layer \"F.SilkS\"))\n"
           << "    (property \"Value\" \"" << p.value << "\" (at 0 1) (layer \"F.Fab\"))\n";
        if (!p.mpn.empty()) {
            os << "    (property \"MPN\" \"" << p.mpn << "\" (at 0 2) (layer \"F.Fab\"))\n";
        }
        const double half_w = std::max(1.2, 0.5 * static_cast<double>(p.pads.size()) * 1.0);
        os << "    (fp_rect (start " << -half_w << " -1.2) (end " << half_w
           << " 1.2) (layer \"F.CrtYd\") (width 0.05))\n";
        for (std::size_t pi = 0; pi < p.pads.size(); ++pi) {
            const double px = -half_w + 0.7 + static_cast<double>(pi) * 1.0;
            const auto& pad = p.pads[pi];
            os << "    (pad \"" << pad.num << "\" smd rect (at " << px << " 0 " << p.angle
               << ") (size 0.45 0.6) (layers \"F.Cu\") (net " << net_id.at(pad.net) << " \""
               << pad.net << "\")";
            if (!pad.pin_function.empty()) {
                os << " (pinfunction \"" << pad.pin_function << "\")";
            }
            os << ")\n";
        }
        os << "  )\n";
    }
    os << ")\n";
    return os.str();
}

std::vector<SynthPart> make_mixed_board_with_locked_connector() {
    return {
        // Locked edge connector J1 (must never move in edit or preview)
        {"J1", "Conn_01x02", "Connector_PinHeader_2.54mm:PinHeader_1x02",
         "10000000-0000-0000-0000-000000000001", "", 6.0, 10.0, 0.0, true,
         {{"1", "VIN", "VIN"}, {"2", "GND", "GND"}}},

        // Power stage
        {"U1", "TPS54302", "Package_TO_SOT_SMD:SOT-23-6",
         "10000000-0000-0000-0000-000000000002", "", 16.0, 10.0, 0.0, false,
         {{"1", "VIN", "VIN"}, {"2", "GND", "GND"}, {"3", "SW", "SW"}, {"4", "FB", "FB"}}},
        {"L1", "10uH", "Inductor_SMD:L_6060",
         "10000000-0000-0000-0000-000000000003", "", 24.0, 10.0, 0.0, false,
         {{"1", "SW", ""}, {"2", "+3V3", ""}}},
        {"R1", "10k", "Resistor_SMD:R_0603",
         "10000000-0000-0000-0000-000000000004", "", 30.0, 10.0, 0.0, false,
         {{"1", "FB", ""}, {"2", "+3V3", ""}}},

        // Analog stage
        {"U2", "OPA2376", "Package_SO:SOIC-8",
         "10000000-0000-0000-0000-000000000005", "", 16.0, 24.0, 0.0, false,
         {{"1", "AIN", ""}, {"2", "ADC_OUT", ""}, {"3", "GND", ""}, {"4", "+3V3", ""}}},
        {"R2", "1k", "Resistor_SMD:R_0603",
         "10000000-0000-0000-0000-000000000006", "", 26.0, 24.0, 0.0, false,
         {{"1", "AIN", ""}, {"2", "GND", ""}}},

        // Digital stage
        {"U3", "STM32G0", "Package_QFP:LQFP-32",
         "10000000-0000-0000-0000-000000000007", "", 16.0, 36.0, 0.0, false,
         {{"1", "+3V3", ""}, {"2", "GND", ""}, {"3", "SPI_CLK", ""}, {"4", "ADC_OUT", ""}}},
        {"R3", "4.7k", "Resistor_SMD:R_0603",
         "10000000-0000-0000-0000-000000000008", "", 28.0, 36.0, 0.0, false,
         {{"1", "SPI_CLK", ""}, {"2", "+3V3", ""}}},
    };
}

LayoutCitation make_cite() {
    return {7, "Layout guidelines", "Figure 7-1", "Put the input capacitor close to the IC."};
}

LayoutTemplatePin make_tpin(std::string num, std::string name, std::string fn,
                            std::optional<Vec2> pos_mm = std::nullopt) {
    LayoutTemplatePin p;
    p.number = std::move(num);
    p.name = std::move(name);
    p.function = std::move(fn);
    p.position_mm = pos_mm;
    p.citation = make_cite();
    return p;
}

LayoutTemplatePart make_tpart(std::string id, std::string kind, std::string a, std::string b,
                              std::optional<Vec2> pos_mm = std::nullopt,
                              std::optional<double> angle_deg = std::nullopt) {
    LayoutTemplatePart p;
    p.id = std::move(id);
    p.role = p.id;
    p.kind = std::move(kind);
    p.topology_basis = "cited_text";
    p.terminals = {{std::move(a), ""}, {std::move(b), ""}};
    p.position_mm = pos_mm;
    p.angle_deg = angle_deg;
    p.citations = {make_cite()};
    return p;
}

LayoutTemplate make_buck_template(std::string mpn = "ZX100DSGR", std::string pkg = "DSG") {
    LayoutTemplate t;
    t.mpn = std::move(mpn);
    t.package = std::move(pkg);
    t.device_kind = "switching_regulator";
    t.provider = "local_pdf";
    t.reviewed = true;
    t.file = "zx100_rev_c.pdf";
    t.title = "ZX100 Synchronous Buck Converter";
    t.revision = "C";
    t.sha256 = "0123456789abcdef0123456789abcdef";
    t.source_url = "https://example.invalid/zx100.pdf";
    t.figure = make_cite();
    t.pins = {
        make_tpin("1", "GND", "ground", Vec2{-1.3, 0.95}),
        make_tpin("2", "SW", "switch", Vec2{-1.3, 0.0}),
        make_tpin("3", "VIN", "supply_in", Vec2{-1.3, -0.95}),
        make_tpin("4", "FB", "feedback", Vec2{1.3, -0.95}),
        make_tpin("5", "EN", "enable", Vec2{1.3, 0.0}),
        make_tpin("6", "BST", "boot", Vec2{1.3, 0.95}),
    };
    t.parts = {
        make_tpart("input_capacitor", "capacitor", "VIN", "GND", Vec2{-4.5, -1.5}, 90.0),
        make_tpart("inductor", "inductor", "SW", "VOUT", Vec2{-9.0, 0.0}, 180.0),
        make_tpart("output_capacitor", "capacitor", "VOUT", "GND", Vec2{-9.0, 5.0}, 0.0),
        make_tpart("boot_capacitor", "capacitor", "BST", "SW", Vec2{0.0, 4.0}, 180.0),
        make_tpart("feedback_top", "resistor", "VOUT", "FB", Vec2{4.5, -1.0}, -90.0),
        make_tpart("feedback_bottom", "resistor", "FB", "GND", Vec2{4.5, -4.5}, 270.0),
    };
    return t;
}

PlacerPin make_pin(std::string name, std::string net, double x_mm, double y_mm) {
    PlacerPin p;
    p.name = std::move(name);
    p.net_name = std::move(net);
    p.local_pos_um = {x_mm * 1000.0, y_mm * 1000.0};
    p.pad_radius_um = 250.0;
    return p;
}

PlacerPart make_two_pad_part(std::string ref, std::string net1, std::string net2,
                             double x_mm, double y_mm, double half_mm = 0.8, bool locked = false) {
    PlacerPart p;
    p.ref = std::move(ref);
    p.pins = {make_pin("1", std::move(net1), -half_mm, 0.0),
              make_pin("2", std::move(net2), half_mm, 0.0)};
    p.local_courtyard_um = {-(half_mm + 0.4) * 1000.0, -600.0, (half_mm + 0.4) * 1000.0, 600.0};
    p.pos_um = {x_mm * 1000.0, y_mm * 1000.0};
    p.locked = locked;
    return p;
}

struct SyntheticBuck {
    PlacerBoard board;
    std::vector<LayoutPartFacts> facts;
};

SyntheticBuck make_synthetic_buck_board(bool include_pin_functions = true) {
    SyntheticBuck c;
    c.board.name = "buck_ref_test";
    c.board.outline_um = {{0.0, 0.0}, {60000.0, 0.0}, {60000.0, 45000.0}, {0.0, 45000.0}};

    PlacerPart u1;
    u1.ref = "U1";
    u1.pins = {
        make_pin("1", "GND", -1.3, 0.95),
        make_pin("2", "SW", -1.3, 0.0),
        make_pin("3", "VIN", -1.3, -0.95),
        make_pin("4", "FB", 1.3, -0.95),
        make_pin("5", "VIN", 1.3, 0.0),
        make_pin("6", "BST", 1.3, 0.95),
    };
    u1.local_courtyard_um = {-1900.0, -1700.0, 1900.0, 1700.0};
    u1.pos_um = {30000.0, 22000.0};
    u1.locked = true;
    c.board.parts.push_back(u1);

    LayoutPartFacts u1f;
    u1f.ref = "U1";
    u1f.mpn = "ZX100DSGR";
    u1f.value = "ZX100DSGR";
    u1f.fitted = true;
    if (include_pin_functions) {
        u1f.pin_functions = {{"1", "GND"}, {"2", "SW"}, {"3", "VIN"},
                             {"4", "FB"},  {"5", "EN"}, {"6", "BST"}};
    }
    c.facts.push_back(u1f);

    auto add_part = [&](PlacerPart p) {
        c.facts.push_back({p.ref, "", "", true, {}});
        c.board.parts.push_back(std::move(p));
    };
    add_part(make_two_pad_part("J1", "VIN", "GND", 6.0, 22.0, 1.0, true));
    add_part(make_two_pad_part("C1", "GND", "+3V3", 14.0, 12.0));
    add_part(make_two_pad_part("C2", "SW", "BST", 18.0, 12.0));
    add_part(make_two_pad_part("C3", "VIN", "GND", 22.0, 12.0));
    add_part(make_two_pad_part("L1", "SW", "+3V3", 28.0, 12.0, 1.8));
    add_part(make_two_pad_part("R1", "FB", "GND", 36.0, 12.0));
    add_part(make_two_pad_part("R2", "+3V3", "FB", 42.0, 12.0));
    return c;
}

const PlacerPart* find_part_by_ref(const PlacerBoard& b, std::string_view ref) {
    for (const PlacerPart& p : b.parts) {
        if (p.ref == ref) return &p;
    }
    return nullptr;
}

}  // namespace

TEST_CASE("item428: load --floorplan-out, split, join, drag, resize, preview, accept, save, and reload",
          "[block_floorplan]") {
    const std::string pcb_text = build_kicad_board(make_mixed_board_with_locked_connector());
    BlockFloorplanSession session = BlockFloorplanSession::from_kicad_pcb_text(pcb_text);

    // Load inferred functional groups from the --floorplan-out exporter.
    PlaceRouteLoopOptions exp_opt;
    exp_opt.enable_region_inference = true;
    std::string err;
    REQUIRE(session.load_inferred_from_board(exp_opt, &err));
    INFO(err);
    REQUIRE(session.committed_floorplan().blocks.size() >= 2);

    const std::string initial_json = session.save_floorplan_json(false);

    // Replace with explicit 3 blocks that exercise split, join, pair-rule rewrite, and locked J1.
    FloorplanSpec seed_spec;
    {
        FloorplanBlock afe;
        afe.name = "analog_afe";
        afe.domain = "analog_rf";
        afe.refs = {"R2", "U2"};
        afe.source = "inferred";
        seed_spec.blocks.push_back(afe);

        FloorplanBlock dig;
        dig.name = "digital_mcu";
        dig.domain = "digital";
        dig.refs = {"R3", "U3"};
        dig.source = "inferred";
        seed_spec.blocks.push_back(dig);

        FloorplanBlock pwr;
        pwr.name = "power_stage";
        pwr.domain = "power";
        pwr.refs = {"J1", "L1", "R1", "U1"};
        pwr.source = "inferred";
        seed_spec.blocks.push_back(pwr);

        seed_spec.keep_away.push_back({"analog_afe", "power_stage", 6000.0, 4.0, false, "inferred"});
        seed_spec.keep_away.push_back({"digital_mcu", "power_stage", 4000.0, 2.0, false, "inferred"});
        seed_spec.adjacency.push_back({"analog_afe", "digital_mcu", 2.0, 0.0, "inferred"});
        seed_spec.adjacency.push_back({"analog_afe", "power_stage", 1.0, 25000.0, "inferred"});
        seed_spec.adjacency.push_back({"digital_mcu", "power_stage", 1.5, 20000.0, "inferred"});
    }
    const std::string exported_like_json = format_floorplan_json(seed_spec);
    REQUIRE(session.load_floorplan_json(exported_like_json, &err));
    INFO(err);
    CHECK(session.save_floorplan_json(false) == exported_like_json);

    // Split power_stage into power_stage (J1, U1) and buck_output (L1, R1).
    const BlockEditResult split_res =
        session.split_block("power_stage", "buck_output", {"L1", "R1"}, "power");
    INFO(split_res.error);
    REQUIRE(split_res.ok);
    REQUIRE(split_res.estimate.has_value());
    CHECK(split_res.estimate->estimate_only);
    CHECK_FALSE(split_res.estimate->enforces_hard_constraint);
    CHECK(split_res.locked_parts_preserved == std::vector<std::string>{"J1"});

    // Give analog_afe and digital_mcu target boxes before join to exercise union target box.
    REQUIRE(session.set_block_box("analog_afe", {10000.0, -30000.0, 28000.0, -20000.0}).ok);
    REQUIRE(session.set_block_box("digital_mcu", {10000.0, -42000.0, 32000.0, -32000.0}).ok);

    // Join analog_afe and digital_mcu into mixed_core.
    const BlockEditResult join_res =
        session.join_blocks({"analog_afe", "digital_mcu"}, "mixed_core");
    INFO(join_res.error);
    REQUIRE(join_res.ok);
    REQUIRE(join_res.estimate.has_value());
    CHECK(join_res.estimate->member_count == 4);
    REQUIRE(join_res.applied_box_um.has_value());
    CHECK(join_res.applied_box_um->y0_um == Approx(-42000.0));
    CHECK(join_res.applied_box_um->y1_um == Approx(-20000.0));

    // Set, drag, and resize block boxes inside the 60 mm x 45 mm board (Y-up: y in [-45000, 0]).
    const BlockEditResult box_res =
        session.set_block_box("buck_output", {20000.0, -18000.0, 38000.0, -4000.0});
    INFO(box_res.error);
    REQUIRE(box_res.ok);

    const BlockEditResult drag_res = session.drag_block("buck_output", 4000.0, -2000.0);
    INFO(drag_res.error);
    REQUIRE(drag_res.ok);
    REQUIRE(drag_res.applied_box_um.has_value());
    CHECK(drag_res.applied_box_um->x0_um == Approx(24000.0));
    CHECK(drag_res.applied_box_um->y0_um == Approx(-20000.0));

    const BlockEditResult resize_res =
        session.resize_block("buck_output", 20000.0, 15000.0, BlockResizeAnchor::Center);
    INFO(resize_res.error);
    REQUIRE(resize_res.ok);
    REQUIRE(resize_res.applied_box_um.has_value());
    CHECK(resize_res.applied_box_um->width_um() == Approx(20000.0));
    CHECK(resize_res.applied_box_um->height_um() == Approx(15000.0));

    // Drag a block without an existing box (uses advisory default box, then translates).
    const BlockEditResult drag_default_res = session.drag_block("power_stage", 1000.0, -1000.0);
    INFO(drag_default_res.error);
    REQUIRE(drag_default_res.ok);
    REQUIRE(drag_default_res.applied_box_um.has_value());

    // Resize mixed_core with BottomLeft anchor.
    const BlockEditResult resize_bl =
        session.resize_block("mixed_core", 24000.0, 20000.0, BlockResizeAnchor::BottomLeft);
    INFO(resize_bl.error);
    REQUIRE(resize_bl.ok);
    CHECK(resize_bl.applied_box_um->width_um() == Approx(24000.0));
    CHECK(resize_bl.applied_box_um->height_um() == Approx(20000.0));

    // Committed floorplan is still untouched before preview acceptance!
    CHECK(session.save_floorplan_json(false) == exported_like_json);

    // Preview placement and routing on a private copy.
    BlockPreviewOptions popt;
    popt.placer_options.mode = PlacerMode::All;
    popt.placer_options.seed = 1;
    popt.router_options.threads = 1;
    popt.run_route = true;

    const BlockPreviewState& preview1 = session.preview_placement_and_route(popt);
    CHECK(session.has_pending_preview());
    CHECK(preview1.placement_legal);
    CHECK_FALSE(preview1.locked_part_moved);
    CHECK(preview1.locked_parts_verified == std::vector<std::string>{"J1"});
    REQUIRE(preview1.kicad_placement_legality.has_value());
    CHECK(preview1.kicad_placement_legality->legal);
    CHECK(preview1.route_summary.ran);
    CHECK(preview1.route_summary.verifier_violations == 0);
    CHECK(preview1.route_summary.all_nets_copper_connected);
    CHECK(preview1.route_summary.passed);
    CHECK(preview1.acceptable);

    // Base floorplan is STILL untouched while preview is pending.
    CHECK(session.save_floorplan_json(false) == exported_like_json);

    // Cancel preview and discard draft edits: base floorplan stays identical.
    session.cancel_preview(true);
    CHECK_FALSE(session.has_pending_preview());
    CHECK(session.save_floorplan_json(true) == exported_like_json);
    CHECK(session.save_floorplan_json(false) == exported_like_json);

    // Re-apply edits, preview again, test cancel_preview(false) keeps draft, then accept.
    REQUIRE(session.split_block("power_stage", "buck_output", {"L1", "R1"}, "power").ok);
    REQUIRE(session.join_blocks({"analog_afe", "digital_mcu"}, "mixed_core").ok);
    REQUIRE(session.set_block_box("buck_output", {24000.0, -20000.0, 44000.0, -5000.0}).ok);

    session.preview_placement_and_route(popt);
    session.cancel_preview(false);
    CHECK_FALSE(session.has_pending_preview());
    CHECK(session.draft_floorplan().blocks.size() == 3);

    const BlockPreviewState& preview2 = session.preview_placement_and_route(popt);
    REQUIRE(preview2.acceptable);
    REQUIRE(session.accept_preview(&err));
    INFO(err);
    CHECK_FALSE(session.has_pending_preview());
    CHECK(session.has_accepted_result());

    // Independent verifier + copper_connected check on accepted routed board (AGENTS.md rule).
    REQUIRE(session.accepted_router_board() != nullptr);
    REQUIRE(session.accepted_route_result() != nullptr);
    const auto viols = verify_routes(*session.accepted_router_board(),
                                     *session.accepted_route_result(), popt.router_options);
    CHECK(viols.empty());
    for (std::size_t ni = 0; ni < session.accepted_router_board()->nets.size(); ++ni) {
        CHECK(krtest::copper_connected(*session.accepted_router_board(),
                                       *session.accepted_route_result(), static_cast<int>(ni)));
    }

    // Confirm J1 did not move in either accepted PlacerBoard or accepted KiCad PCB text.
    const PlacerPart* j1_before = find_part_by_ref(session.base_board(), "J1");
    const PlacerPart* j1_after = find_part_by_ref(*session.accepted_placed_board(), "J1");
    REQUIRE(j1_before != nullptr);
    REQUIRE(j1_after != nullptr);
    CHECK(j1_after->pos_um.x == Approx(j1_before->pos_um.x));
    CHECK(j1_after->pos_um.y == Approx(j1_before->pos_um.y));
    CHECK(j1_after->angle_deg == Approx(j1_before->angle_deg));
    CHECK(j1_after->side == j1_before->side);

    REQUIRE_FALSE(session.accepted_pcb_text().empty());
    const PlacementBoard reloaded_pcb = extract_placement_board_from_text(session.accepted_pcb_text());
    const PlacementPart* j1_pcb = reloaded_pcb.find_part("J1");
    REQUIRE(j1_pcb != nullptr);
    CHECK(j1_pcb->x_um == Approx(6000.0));
    CHECK(j1_pcb->y_um == Approx(10000.0));
    CHECK(j1_pcb->locked);

    // Save accepted floorplan JSON and reload into a brand-new session.
    const std::string saved_json = session.save_floorplan_json(false);
    CHECK(saved_json != initial_json);

    BlockFloorplanSession reloaded = BlockFloorplanSession::from_kicad_pcb_text(pcb_text);
    REQUIRE(reloaded.reload_floorplan_json(saved_json, &err));
    INFO(err);
    CHECK(reloaded.save_floorplan_json(false) == saved_json);
    REQUIRE(reloaded.committed_floorplan().blocks.size() == 3);
    CHECK(reloaded.committed_floorplan().blocks[0].name == "buck_output");
    CHECK(reloaded.committed_floorplan().blocks[0].refs == std::vector<std::string>{"L1", "R1"});
    CHECK(reloaded.committed_floorplan().blocks[1].name == "mixed_core");
    CHECK(reloaded.committed_floorplan().blocks[1].refs ==
          std::vector<std::string>{"R2", "R3", "U2", "U3"});
    CHECK(reloaded.committed_floorplan().blocks[2].name == "power_stage");
    CHECK(reloaded.committed_floorplan().blocks[2].refs == std::vector<std::string>{"J1", "U1"});
}

TEST_CASE("item428: locked connector never moves and hard fence guards respect locks, outlines, keepouts, and rule areas",
          "[block_floorplan]") {
    PlacerBoard board;
    board.name = "guard_test";
    board.outline_um = {{0.0, 0.0}, {50000.0, 0.0}, {50000.0, 40000.0}, {0.0, 40000.0}};
    board.cutouts_um.push_back({{35000.0, 25000.0}, {42000.0, 25000.0}, {42000.0, 32000.0}, {35000.0, 32000.0}});
    board.keepouts.push_back(PlacerKeepout::from_box(
        "front_keepout", {20000.0, 25000.0, 28000.0, 33000.0},
        PlacerKeepoutKind::FootprintForbid, PlacerSidePreference::Front));
    board.keepouts.push_back(PlacerKeepout::from_box(
        "back_only_keepout", {10000.0, 25000.0, 16000.0, 31000.0},
        PlacerKeepoutKind::FootprintForbid, PlacerSidePreference::Back));

    board.parts.push_back(make_two_pad_part("J1", "VIN", "GND", 5.0, 10.0, 1.0, true));
    board.parts.push_back(make_two_pad_part("J2", "VOUT", "GND", 45.0, 10.0, 1.0, true));
    board.parts.push_back(make_two_pad_part("R1", "VIN", "VOUT", 15.0, 10.0, 0.8, false));
    board.parts.push_back(make_two_pad_part("R2", "VOUT", "GND", 22.0, 10.0, 0.8, false));

    BlockFloorplanSession session = BlockFloorplanSession::from_placer_board(board);

    FloorplanSpec spec;
    FloorplanBlock b_io;
    b_io.name = "io_block";
    b_io.domain = "power";
    b_io.refs = {"J1", "R1"};
    b_io.preferred_side = PlacerSidePreference::Front;
    spec.blocks.push_back(b_io);

    FloorplanBlock b_ra;
    b_ra.name = "rule_area_block";
    b_ra.domain = "analog";
    b_ra.refs = {"R2"};
    b_ra.from_rule_area = true;
    b_ra.hard_fence_um = FloorplanBox{10000.0, 5000.0, 30000.0, 20000.0};
    spec.blocks.push_back(b_ra);

    std::string err;
    REQUIRE(session.load_floorplan_spec(spec, &err));

    // 1. Soft box moved away from locked connector J1 succeeds with advisory notice; J1 never moves.
    const BlockEditResult soft_away =
        session.set_block_box("io_block", {10000.0, 5000.0, 22000.0, 18000.0}, false);
    REQUIRE(soft_away.ok);
    CHECK(soft_away.locked_parts_preserved == std::vector<std::string>{"J1"});
    bool saw_locked_advisory = false;
    for (const auto& d : soft_away.diagnostics) {
        if (d.code == "locked_part_stays_fixed") {
            CHECK(d.advisory);
            CHECK_FALSE(d.hard_violation);
            CHECK(d.part_ref == "J1");
            saw_locked_advisory = true;
        }
    }
    CHECK(saw_locked_advisory);

    // 2. Hard fence excluding locked member J1 is rejected.
    const BlockEditResult hard_excl =
        session.set_block_box("io_block", {10000.0, 5000.0, 22000.0, 18000.0}, true);
    CHECK_FALSE(hard_excl.ok);
    CHECK(std::any_of(hard_excl.diagnostics.begin(), hard_excl.diagnostics.end(),
                      [](const BlockEditDiagnostic& d) {
                          return d.code == "locked_part_outside_hard_fence" && d.hard_violation;
                      }));

    // 3. Exclusive hard fence overlapping locked foreign connector J2 is rejected.
    const BlockEditResult hard_foreign =
        session.set_block_box("io_block", {2000.0, 5000.0, 48000.0, 18000.0}, true);
    CHECK_FALSE(hard_foreign.ok);
    CHECK(std::any_of(hard_foreign.diagnostics.begin(), hard_foreign.diagnostics.end(),
                      [](const BlockEditDiagnostic& d) {
                          return d.code == "locked_foreign_part_inside_hard_fence" && d.hard_violation;
                      }));

    // 4. Drag/set outside board outline is rejected.
    const BlockEditResult out_res =
        session.set_block_box("io_block", {-5000.0, 5000.0, 15000.0, 15000.0}, false);
    CHECK_FALSE(out_res.ok);
    CHECK(std::any_of(out_res.diagnostics.begin(), out_res.diagnostics.end(),
                      [](const BlockEditDiagnostic& d) {
                          return d.code == "outside_outline" && d.hard_violation;
                      }));

    // 5. Box overlapping board cutout is rejected.
    const BlockEditResult cut_res =
        session.set_block_box("io_block", {34000.0, 24000.0, 44000.0, 34000.0}, false);
    CHECK_FALSE(cut_res.ok);
    CHECK(std::any_of(cut_res.diagnostics.begin(), cut_res.diagnostics.end(),
                      [](const BlockEditDiagnostic& d) {
                          return d.code == "cutout_overlap" && d.hard_violation;
                      }));

    // 6. Box overlapping front FootprintForbid keepout is rejected for front block.
    const BlockEditResult ko_res =
        session.set_block_box("io_block", {19000.0, 24000.0, 29000.0, 34000.0}, false);
    CHECK_FALSE(ko_res.ok);
    CHECK(std::any_of(ko_res.diagnostics.begin(), ko_res.diagnostics.end(),
                      [](const BlockEditDiagnostic& d) {
                          return d.code == "keepout_overlap" && d.hard_violation;
                      }));

    // 7. Back-only keepout does not block a front-only block.
    const BlockEditResult back_ko_ok =
        session.set_block_box("io_block", {10000.0, 25000.0, 16000.0, 31000.0}, false);
    CHECK(back_ko_ok.ok);

    // 8. Dragging a hard placement rule area block outside its rule area is rejected.
    const BlockEditResult ra_res = session.drag_block("rule_area_block", 5000.0, 0.0);
    CHECK_FALSE(ra_res.ok);
    CHECK(std::any_of(ra_res.diagnostics.begin(), ra_res.diagnostics.end(),
                      [](const BlockEditDiagnostic& d) {
                          return d.code == "rule_area_conflict" && d.hard_violation;
                      }));

    // 8b. A separate block sharing a member with a hard rule area cannot leave that rule area.
    FloorplanSpec shared_ra_spec = spec;
    FloorplanBlock b_ra_poly;
    b_ra_poly.name = "poly_rule_area";
    b_ra_poly.refs = {"R1"};
    b_ra_poly.from_rule_area = true;
    b_ra_poly.hard_fence_polygon_um = {{4000.0, 4000.0}, {22000.0, 4000.0},
                                       {22000.0, 20000.0}, {4000.0, 20000.0}};
    shared_ra_spec.blocks.push_back(b_ra_poly);
    BlockFloorplanSession shared_ra_session = BlockFloorplanSession::from_placer_board(board);
    REQUIRE(shared_ra_session.load_floorplan_spec(shared_ra_spec));
    const BlockEditResult shared_ra_fail =
        shared_ra_session.set_block_box("io_block", {5000.0, 5000.0, 30000.0, 18000.0}, false);
    CHECK_FALSE(shared_ra_fail.ok);
    CHECK(std::any_of(shared_ra_fail.diagnostics.begin(), shared_ra_fail.diagnostics.end(),
                      [](const BlockEditDiagnostic& d) {
                          return d.code == "rule_area_conflict" && d.hard_violation;
                      }));

    // 9. Joining a hard rule-area block is rejected.
    const BlockEditResult ra_join = session.join_blocks({"io_block", "rule_area_block"}, "bad_join");
    CHECK_FALSE(ra_join.ok);
    CHECK(ra_join.diagnostics.front().code == "rule_area_conflict");

    // 10. Preview placement & route on pure PlacerBoard keeps J1 and J2 at exact original poses.
    BlockPreviewOptions popt;
    popt.placer_options.mode = PlacerMode::All;
    popt.placer_options.seed = 1;
    popt.router_options.threads = 1;
    popt.run_route = true;
    const BlockPreviewState& preview = session.preview_placement_and_route(popt);
    CHECK(preview.placement_legal);
    CHECK_FALSE(preview.locked_part_moved);
    CHECK(preview.locked_parts_verified == std::vector<std::string>{"J1", "J2"});
    CHECK(preview.route_summary.ran);
    CHECK(preview.route_summary.verifier_violations == 0);
    CHECK(preview.route_summary.all_nets_copper_connected);
    CHECK(preview.acceptable);
    REQUIRE(session.accept_preview(&err));
}

TEST_CASE("item428: undersized block is flagged as advisory and estimate is never a hard constraint",
          "[block_floorplan]") {
    PlacerBoard board;
    board.name = "undersized_test";
    board.outline_um = {{0.0, 0.0}, {40000.0, 0.0}, {40000.0, 30000.0}, {0.0, 30000.0}};
    board.parts.push_back(make_two_pad_part("R1", "NET_A", "GND", 10.0, 15.0, 1.5, false));
    board.parts.push_back(make_two_pad_part("R2", "NET_A", "NET_B", 18.0, 15.0, 1.5, false));
    board.parts.push_back(make_two_pad_part("R3", "NET_B", "GND", 26.0, 15.0, 1.5, false));

    BlockFloorplanSession session = BlockFloorplanSession::from_placer_board(board);
    FloorplanSpec spec;
    FloorplanBlock blk;
    blk.name = "dense_block";
    blk.domain = "digital";
    blk.refs = {"R1", "R2", "R3"};
    spec.blocks.push_back(blk);
    REQUIRE(session.load_floorplan_spec(spec));

    // Check advisory estimate components (courtyards + gaps + space for traces).
    const std::vector<BlockAreaEstimate> all_est = session.estimate_all_blocks();
    REQUIRE(all_est.size() == 1);
    const BlockAreaEstimate& est0 = all_est[0];
    CHECK(est0.estimate_only);
    CHECK_FALSE(est0.enforces_hard_constraint);
    CHECK(est0.member_count == 3);
    CHECK(est0.courtyard_area_um2 > 0.0);
    CHECK(est0.gap_area_um2 > 0.0);
    CHECK(est0.trace_allowance_um2 > 0.0);
    CHECK(est0.total_estimated_area_um2 ==
          Approx(est0.courtyard_area_um2 + est0.gap_area_um2 + est0.trace_allowance_um2));
    CHECK(est0.suggested_width_um >= est0.min_member_width_um);
    CHECK(est0.suggested_height_um >= est0.min_member_height_um);
    CHECK_FALSE(est0.undersized);

    // Resize block to a tiny 2 mm x 2 mm soft target box (much smaller than estimate and member span).
    const BlockEditResult tiny_set =
        session.set_block_box("dense_block", {10000.0, 10000.0, 12000.0, 12000.0}, false);
    REQUIRE(tiny_set.ok);  // Soft edit MUST NOT be blocked by the advisory estimate!
    CHECK(tiny_set.undersized);
    REQUIRE(tiny_set.estimate.has_value());
    CHECK(tiny_set.estimate->undersized);
    CHECK(tiny_set.estimate->estimate_only);
    CHECK_FALSE(tiny_set.estimate->enforces_hard_constraint);
    CHECK(tiny_set.estimate->utilization_ratio > 1.0);
    CHECK_THAT(tiny_set.estimate->undersized_reason, ContainsSubstring("Advisory"));
    REQUIRE(std::any_of(tiny_set.diagnostics.begin(), tiny_set.diagnostics.end(),
                        [](const BlockEditDiagnostic& d) {
                            return d.code == "undersized_block" && d.advisory && !d.hard_violation;
                        }));

    // Preview placement and routing: estimate is NEVER enforced as a hard constraint, so the
    // placer places all parts legally on the board while keeping the advisory undersized flag.
    BlockPreviewOptions popt;
    popt.placer_options.mode = PlacerMode::All;
    popt.placer_options.seed = 1;
    popt.router_options.threads = 1;
    popt.run_route = true;
    const BlockPreviewState& preview = session.preview_placement_and_route(popt);
    CHECK(preview.placement_legal);
    CHECK(preview.placement_legality.ok);
    CHECK(preview.route_summary.passed);
    CHECK(preview.acceptable);
    REQUIRE(preview.estimates.size() == 1);
    CHECK(preview.estimates[0].undersized);
    CHECK(preview.estimates[0].estimate_only);
    CHECK_FALSE(preview.estimates[0].enforces_hard_constraint);

    const BlockAreaEstimate est_preview = preview.estimates[0];

    // Accepting succeeds and saved floorplan contains no hard_fence_um synthesized from estimate.
    REQUIRE(session.accept_preview());
    REQUIRE(session.committed_floorplan().blocks.size() == 1);
    CHECK_FALSE(session.committed_floorplan().blocks[0].hard_fence_um.has_value());

    // JSON report keeps estimate_only and enforces_hard_constraint explicit.
    const std::string est_json = format_block_area_estimate_json(est_preview);
    CHECK_THAT(est_json, ContainsSubstring("\"estimate_only\":true"));
    CHECK_THAT(est_json, ContainsSubstring("\"enforces_hard_constraint\":false"));
    CHECK_THAT(est_json, ContainsSubstring("\"undersized\":true"));
}

TEST_CASE("item428: Item 388 reference-circuit matcher handles valid template, wrong pin map, partial, and ambiguous",
          "[block_floorplan]") {
    const LayoutTemplate buck_t = make_buck_template();

    SECTION("valid template matches pins, nets, supporting parts, and exact source") {
        const SyntheticBuck c = make_synthetic_buck_board(true);
        BlockFloorplanSession session = BlockFloorplanSession::from_placer_board(c.board, c.facts);

        const ReferenceMatchReport rep = session.match_reference_circuits({buck_t});
        REQUIRE(rep.matches.size() == 1);
        const ReferenceCircuitMatch& m = rep.matches[0];
        CHECK(m.ic_ref == "U1");
        CHECK(m.status == ReferenceMatchStatus::Matched);
        CHECK(m.accepted_for_placement);
        CHECK(m.deviations.empty());
        CHECK(m.source.mpn == "ZX100DSGR");
        CHECK(m.source.file == "zx100_rev_c.pdf");
        CHECK(m.source.title == "ZX100 Synchronous Buck Converter");
        CHECK(m.source.revision == "C");
        CHECK(m.source.sha256 == "0123456789abcdef0123456789abcdef");
        CHECK(m.source.provider == "local_pdf");
        CHECK(m.pins.size() == 6);
        for (const auto& pin : m.pins) CHECK(pin.matched);
        CHECK(m.matched_nets.at("VIN") == "VIN");
        CHECK(m.matched_nets.at("SW") == "SW");
        CHECK(m.matched_nets.at("VOUT") == "+3V3");
        CHECK(m.parts.size() == 6);
        for (const auto& part : m.parts) CHECK(part.matched);
        CHECK_FALSE(rep.accepted_layout_plan.targets.empty());

        // Preview with valid template keeps locked U1 and J1 fixed and routes cleanly.
        BlockPreviewOptions popt;
        popt.placer_options.mode = PlacerMode::All;
        popt.placer_options.seed = 1;
        popt.run_route = true;
        popt.reference_templates = {buck_t};
        const BlockPreviewState& preview = session.preview_placement_and_route(popt);
        CHECK(preview.placement_legal);
        CHECK_FALSE(preview.locked_part_moved);
        CHECK(preview.reference_matches.size() == 1);
        CHECK(preview.reference_matches[0].status == ReferenceMatchStatus::Matched);

        const std::string pjson = format_block_preview_json(preview);
        CHECK_THAT(pjson, ContainsSubstring("\"zx100_rev_c.pdf\""));
        CHECK_THAT(pjson, ContainsSubstring("\"matched\""));
        CHECK_THAT(pjson, ContainsSubstring("\"advisory_estimates\""));
    }

    SECTION("wrong pin map reports every deviation and is never accepted") {
        SyntheticBuck c = make_synthetic_buck_board(true);
        // Swap pin functions on pads 2 and 4, tie supply pin 3 (VIN) to GND, put GND pin 1 on +3V3,
        // drop pad 6 (BST), and add two extra non-thermal pads 7 and 8.
        c.facts[0].pin_functions["2"] = "FB";
        c.facts[0].pin_functions["4"] = "SW";
        PlacerPart& u1 = c.board.parts[0];
        u1.pins[0].net_name = "+3V3";  // ground pin off ground
        u1.pins[2].net_name = "GND";   // VIN tied to ground
        u1.pins.pop_back();            // remove pad 6 (BST)
        u1.pins.push_back(make_pin("7", "AUX1", 0.0, 2.0));
        u1.pins.push_back(make_pin("8", "AUX2", 0.5, 2.0));

        const ReferenceMatchReport rep = match_reference_circuits(c.board, c.facts, {buck_t});
        REQUIRE(rep.matches.size() == 1);
        const ReferenceCircuitMatch& m = rep.matches[0];
        CHECK(m.status == ReferenceMatchStatus::PinMapMismatch);
        CHECK_FALSE(m.accepted_for_placement);
        CHECK(rep.accepted_layout_plan.targets.empty());
        CHECK(m.source.mpn == "ZX100DSGR");
        CHECK(m.source.file == "zx100_rev_c.pdf");

        std::set<std::string> kinds;
        for (const auto& d : m.deviations) kinds.insert(d.kind);
        CHECK(kinds.contains("pin_function_mismatch"));
        CHECK(kinds.contains("power_pin_on_ground"));
        CHECK(kinds.contains("ground_pin_off_ground"));
        CHECK(kinds.contains("missing_pad"));
        CHECK(kinds.contains("extra_pad"));

        const std::string rjson = format_reference_matches_json(rep.matches);
        CHECK_THAT(rjson, ContainsSubstring("\"pin_map_mismatch\""));
        CHECK_THAT(rjson, ContainsSubstring("\"accepted_for_placement\":false"));
        CHECK_THAT(rjson, ContainsSubstring("\"pin_function_mismatch\""));
    }

    SECTION("partial match reports missing supporting parts and ambiguous templates are rejected") {
        SyntheticBuck c = make_synthetic_buck_board(true);
        // Remove boot capacitor C2.
        c.board.parts.erase(std::remove_if(c.board.parts.begin(), c.board.parts.end(),
                                           [](const PlacerPart& p) { return p.ref == "C2"; }),
                            c.board.parts.end());

        const ReferenceMatchReport partial_rep = match_reference_circuits(c.board, c.facts, {buck_t});
        REQUIRE(partial_rep.matches.size() == 1);
        CHECK(partial_rep.matches[0].status == ReferenceMatchStatus::Partial);
        CHECK(std::any_of(partial_rep.matches[0].deviations.begin(),
                          partial_rep.matches[0].deviations.end(),
                          [](const ReferenceDeviation& d) {
                              return d.kind == "missing_supporting_part" &&
                                     d.template_name == "boot_capacitor";
                          }));

        // Two equally matching templates produce Ambiguous and are rejected for placement.
        LayoutTemplate buck_t2 = make_buck_template("ZX100DSGR", "DSG-B");
        const ReferenceMatchReport amb_rep =
            match_reference_circuits(c.board, c.facts, {buck_t, buck_t2});
        REQUIRE(amb_rep.matches.size() == 1);
        CHECK(amb_rep.matches[0].status == ReferenceMatchStatus::Ambiguous);
        CHECK_FALSE(amb_rep.matches[0].accepted_for_placement);
        CHECK(amb_rep.accepted_layout_plan.targets.empty());
        CHECK(amb_rep.matches[0].deviations.front().kind == "ambiguous_template");
    }
}

TEST_CASE("item428: validation errors for split, join, drag, resize, load, and accept",
          "[block_floorplan]") {
    PlacerBoard board;
    board.outline_um = {{0.0, 0.0}, {40000.0, 0.0}, {40000.0, 30000.0}, {0.0, 30000.0}};
    board.parts.push_back(make_two_pad_part("R1", "N1", "GND", 10.0, 10.0));
    board.parts.push_back(make_two_pad_part("R2", "N1", "GND", 18.0, 10.0));

    BlockFloorplanSession session = BlockFloorplanSession::from_placer_board(board);
    std::string err;
    CHECK_FALSE(session.load_inferred_from_board({}, &err));
    CHECK_THAT(err, ContainsSubstring("No KiCad PCB"));
    CHECK_FALSE(session.accept_preview(&err));
    CHECK_THAT(err, ContainsSubstring("No pending preview"));
    CHECK_FALSE(session.load_floorplan_json("{bad json", &err));

    FloorplanSpec spec;
    FloorplanBlock blk;
    blk.name = "g1";
    blk.refs = {"R1", "R2"};
    spec.blocks.push_back(blk);
    REQUIRE(session.load_floorplan_spec(spec));

    // Split error paths
    CHECK_FALSE(session.split_block("g1", "", {"R1"}).ok);
    CHECK_FALSE(session.split_block("g1", "g1", {"R1"}).ok);
    CHECK_FALSE(session.split_block("missing", "g2", {"R1"}).ok);
    CHECK_FALSE(session.split_block("g1", "g2", {"R99"}).ok);
    CHECK_FALSE(session.split_block("g1", "g2", {}).ok);
    CHECK_FALSE(session.split_block("g1", "g2", {"R1", "R2"}).ok);

    // Join error paths
    CHECK_FALSE(session.join_blocks({"g1"}, "g2").ok);
    CHECK_FALSE(session.join_blocks({"g1", "g1"}, "g2").ok);
    CHECK_FALSE(session.join_blocks({"g1", "missing"}, "g2").ok);
    CHECK_FALSE(session.join_blocks({"g1", "missing"}, "").ok);

    // Split + duplicate-name join check + EP/no_connect/split_pin_nets template check.
    REQUIRE(session.split_block("g1", "g2", {"R2"}).ok);
    CHECK(session.join_blocks({"g1", "g2"}, "g1").ok);  // Joining into source name is valid.
    REQUIRE(session.split_block("g1", "g2", {"R2"}).ok);
    FloorplanSpec three_spec = session.draft_floorplan();
    FloorplanBlock g3;
    g3.name = "g3";
    g3.refs = {"R3"};
    three_spec.blocks.push_back(g3);
    REQUIRE(session.load_floorplan_spec(three_spec));
    CHECK_FALSE(session.join_blocks({"g1", "g2"}, "g3").ok);

    // Check exposed pad, no_connect pin, and split_pin_nets in reference matcher.
    LayoutTemplate ep_tmpl = make_buck_template("ZX200EP", "QFN");
    ep_tmpl.title = "ZX200 \"Quoted\" \\ Ref\nLine";
    ep_tmpl.pins.push_back(make_tpin("EP", "GND", "ground", Vec2{0.0, 0.0}));
    ep_tmpl.pins.push_back(make_tpin("7", "NC", "no_connect"));
    SyntheticBuck ep_board = make_synthetic_buck_board(true);
    ep_board.facts[0].mpn = "ZX200EP";
    ep_board.board.parts[0].pins.push_back(make_pin("9", "PGND", 0.0, 0.0));
    const ReferenceMatchReport ep_rep =
        match_reference_circuits(ep_board.board, ep_board.facts, {ep_tmpl});
    REQUIRE(ep_rep.matches.size() == 1);
    CHECK(std::any_of(ep_rep.matches[0].deviations.begin(), ep_rep.matches[0].deviations.end(),
                      [](const ReferenceDeviation& d) { return d.kind == "split_pin_nets"; }));
    const std::string ep_json = format_reference_matches_json(ep_rep.matches);
    CHECK_THAT(ep_json, ContainsSubstring("\\\"Quoted\\\""));
    CHECK_THAT(ep_json, ContainsSubstring("split_pin_nets"));

    // Preview with an impossible hard fence is rejected by accept_preview.
    PlacerBoard tiny_board;
    tiny_board.outline_um = {{0.0, 0.0}, {10000.0, 0.0}, {10000.0, 10000.0}, {0.0, 10000.0}};
    tiny_board.parts.push_back(make_two_pad_part("R1", "N1", "GND", 5.0, 5.0, 2.0, false));
    BlockFloorplanSession tiny_session = BlockFloorplanSession::from_placer_board(tiny_board);
    FloorplanSpec tiny_spec;
    FloorplanBlock tb;
    tb.name = "impossible";
    tb.refs = {"R1"};
    tb.hard_fence_um = FloorplanBox{2000.0, 2000.0, 3000.0, 3000.0};
    tiny_spec.blocks.push_back(tb);
    REQUIRE(tiny_session.load_floorplan_spec(tiny_spec));
    BlockPreviewOptions tiny_opt;
    tiny_opt.placer_options.mode = PlacerMode::All;
    tiny_opt.run_route = false;
    const BlockPreviewState& tiny_prev = tiny_session.preview_placement_and_route(tiny_opt);
    CHECK_FALSE(tiny_prev.acceptable);
    CHECK_FALSE(tiny_session.accept_preview(&err));
    CHECK_FALSE(err.empty());

    // Box / drag / resize error paths
    CHECK_FALSE(session.set_block_box("missing", {1000.0, 1000.0, 5000.0, 5000.0}).ok);
    CHECK_FALSE(session.set_block_box("g1", {5000.0, 1000.0, 1000.0, 5000.0}).ok);
    CHECK_FALSE(session.drag_block("missing", 1000.0, 1000.0).ok);
    CHECK_FALSE(session.drag_block("g1", std::numeric_limits<double>::quiet_NaN(), 0.0).ok);
    CHECK_FALSE(session.resize_block("missing", 5000.0, 5000.0).ok);
    CHECK_FALSE(session.resize_block("g1", -100.0, 5000.0).ok);

    CHECK(std::string(reference_match_status_name(ReferenceMatchStatus::Matched)) == "matched");
    CHECK(std::string(reference_match_status_name(ReferenceMatchStatus::Partial)) == "partial");
    CHECK(std::string(reference_match_status_name(ReferenceMatchStatus::PinMapMismatch)) == "pin_map_mismatch");
    CHECK(std::string(reference_match_status_name(ReferenceMatchStatus::Ambiguous)) == "ambiguous");
}
