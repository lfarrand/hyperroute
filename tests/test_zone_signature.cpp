// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "kr/board_audit.hpp"
#include "kr/cli.hpp"
#include "kr/input_referee.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/zone_signature.hpp"

namespace {

namespace fs = std::filesystem;

std::string replace_once(std::string text, const std::string& from, const std::string& to) {
    const std::size_t pos = text.find(from);
    REQUIRE(pos != std::string::npos);
    text.replace(pos, from.size(), to);
    return text;
}

std::string make_4layer_zone_board() {
    return R"((kicad_pcb
	(version 20260206)
	(generator "pcbnew")
	(generator_version "10.0")
	(general (thickness 1.6))
	(paper "A4")
	(layers
		(0 "F.Cu" signal)
		(4 "In1.Cu" power)
		(6 "In2.Cu" power)
		(2 "B.Cu" signal)
		(37 "F.SilkS" user "F.Silkscreen")
		(39 "B.SilkS" user "B.Silkscreen")
		(44 "Edge.Cuts" user)
		(46 "F.CrtYd" user "F.Courtyard")
		(47 "B.CrtYd" user "B.Courtyard")
	)
	(setup
		(stackup
			(layer "F.Cu" (type "copper") (thickness 0.035))
			(layer "dielectric 1" (type "prepreg") (thickness 0.2) (material "FR4") (epsilon_r 4.5))
			(layer "In1.Cu" (type "copper") (thickness 0.035))
			(layer "dielectric 2" (type "core") (thickness 1.0) (material "FR4") (epsilon_r 4.5))
			(layer "In2.Cu" (type "copper") (thickness 0.035))
			(layer "dielectric 3" (type "prepreg") (thickness 0.2) (material "FR4") (epsilon_r 4.5))
			(layer "B.Cu" (type "copper") (thickness 0.035))
		)
	)
	(gr_rect (start 0 0) (end 40 30) (layer "Edge.Cuts") (stroke (width 0.1) (type solid)))
	(footprint "Test:R_0603"
		(layer "F.Cu")
		(uuid "11111111-1111-4111-8111-111111111111")
		(at 10 15)
		(property "Reference" "R1")
		(property "Value" "10k")
		(fp_rect (start -2 -1) (end 2 1) (layer "F.CrtYd") (stroke (width 0.05) (type solid)))
		(pad "1" smd rect (at -1 0) (size 1 1) (layers "F.Cu" "F.Mask") (net "GND"))
		(pad "2" smd rect (at 1 0) (size 1 1) (layers "F.Cu" "F.Mask") (net "/SW"))
	)
	(footprint "Test:Conn_TH"
		(layer "F.Cu")
		(uuid "22222222-2222-4222-8222-222222222222")
		(at 25 15)
		(property "Reference" "J1")
		(property "Value" "HDR")
		(fp_rect (start -3 -2) (end 3 2) (layer "F.CrtYd") (stroke (width 0.05) (type solid)))
		(pad "1" thru_hole circle (at -1 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu" "*.Mask") (net "GND"))
		(pad "1" thru_hole circle (at 0 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu" "*.Mask") (net "GND"))
		(pad "2" thru_hole circle (at 2 0) (size 1.6 1.6) (drill 0.8) (layers "*.Cu" "*.Mask") (net "/SW"))
	)
	(zone
		(net "GND")
		(layers "F.Cu" "B.Cu" "In1.Cu" "In2.Cu")
		(uuid "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaa1")
		(name "Ground return and heat spreading")
		(hatch edge 0.5)
		(priority 0)
		(connect_pads yes
			(clearance 0.24)
		)
		(min_thickness 0.2)
		(fill yes
			(thermal_gap 0.25)
			(thermal_bridge_width 0.3)
			(island_removal_mode 0)
		)
		(polygon
			(pts
				(xy 2 2) (xy 38 2) (xy 38 28) (xy 2 28)
			)
		)
		(filled_polygon
			(layer "F.Cu")
			(pts
				(xy 3 3) (xy 37 3) (xy 37 27) (xy 3 27)
			)
		)
		(filled_polygon
			(layer "In1.Cu")
			(pts
				(xy 3 3) (xy 37 3) (xy 37 27) (xy 3 27)
			)
		)
		(filled_polygon
			(layer "In2.Cu")
			(pts
				(xy 3 3) (xy 37 3) (xy 37 27) (xy 3 27)
			)
		)
		(filled_polygon
			(layer "B.Cu")
			(pts
				(xy 3 3) (xy 37 3) (xy 37 27) (xy 3 27)
			)
		)
	)
	(zone
		(net "/SW")
		(layer "F.Cu")
		(uuid "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaa2")
		(name "Compact SW bridge")
		(hatch edge 0.5)
		(priority 4)
		(connect_pads yes
			(clearance 0.24)
		)
		(min_thickness 0.2)
		(fill yes
			(thermal_gap 0.25)
			(thermal_bridge_width 0.3)
			(island_removal_mode 0)
		)
		(polygon
			(pts
				(xy 10 12) (xy 28 12) (xy 28 18) (xy 10 18)
			)
		)
		(filled_polygon
			(layer "F.Cu")
			(pts
				(xy 10 12) (xy 28 12) (xy 28 18) (xy 10 18)
			)
		)
	)
	(zone
		(net "GND")
		(layer "B.Cu")
		(uuid "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaa3")
		(name "Bottom thermal ground")
		(hatch edge 0.5)
		(priority 1)
		(connect_pads
			(clearance 0.16)
		)
		(min_thickness 0.2)
		(fill yes
			(thermal_gap 0.25)
			(thermal_bridge_width 0.3)
			(island_removal_mode 1)
		)
		(polygon
			(pts
				(xy 5 5) (xy 20 5) (xy 20 25) (xy 5 25)
			)
		)
	)
	(zone
		(net "")
		(layer "F.Cu")
		(uuid "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaa4")
		(name "Keepout")
		(keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour not_allowed))
		(polygon
			(pts
				(xy 30 4) (xy 35 4) (xy 35 8) (xy 30 8)
			)
		)
	)
)
)";
}

}  // namespace

TEST_CASE("zone_signature: multilayer round-trip, wildcards, and side-specific connect_pads", "[zone_signature]") {
    const std::string src = make_4layer_zone_board();
    const kr::KiCadPcb pcb = kr::read_kicad_pcb(src);
    const kr::BoardZoneSignature sig = kr::compute_board_zone_signature(pcb);

    REQUIRE(sig.copper_layers == std::vector<std::string>{"F.Cu", "In1.Cu", "In2.Cu", "B.Cu"});
    REQUIRE(sig.zones.size() == 3);     // Keepout zone excluded.
    REQUIRE(sig.families.size() == 2);  // "/SW" and "GND".

    // Verify 4-layer zone expanded and sorted in board stack order.
    const kr::ZoneSemanticSignature* gnd4 = nullptr;
    const kr::ZoneSemanticSignature* gnd_bot = nullptr;
    const kr::ZoneSemanticSignature* sw_top = nullptr;
    for (const auto& z : sig.zones) {
        if (z.name == "Ground return and heat spreading") gnd4 = &z;
        if (z.name == "Bottom thermal ground") gnd_bot = &z;
        if (z.name == "Compact SW bridge") sw_top = &z;
    }
    REQUIRE(gnd4 != nullptr);
    REQUIRE(gnd_bot != nullptr);
    REQUIRE(sw_top != nullptr);

    CHECK(gnd4->expanded_layers == std::vector<std::string>{"F.Cu", "In1.Cu", "In2.Cu", "B.Cu"});
    CHECK(gnd4->priority == 0);
    CHECK(gnd4->connect_pads_mode == "yes");
    CHECK(std::abs(gnd4->clearance_um - 240.0) < 1e-3);
    REQUIRE(gnd4->layer_fills.size() == 4);
    CHECK(gnd4->layer_fills[0].layer == "F.Cu");
    CHECK(gnd4->layer_fills[0].contacted_pads == std::vector<std::string>{"J1.1#0", "J1.1#1", "R1.1"});
    CHECK(gnd4->layer_fills[1].layer == "In1.Cu");
    CHECK(gnd4->layer_fills[1].contacted_pads == std::vector<std::string>{"J1.1#0", "J1.1#1"});

    CHECK(sw_top->expanded_layers == std::vector<std::string>{"F.Cu"});
    CHECK(sw_top->priority == 4);
    CHECK(sw_top->connect_pads_mode == "yes");
    CHECK(gnd_bot->expanded_layers == std::vector<std::string>{"B.Cu"});
    CHECK(gnd_bot->priority == 1);
    CHECK(gnd_bot->connect_pads_mode == "thermal");
    CHECK(std::abs(gnd_bot->clearance_um - 160.0) < 1e-3);
    CHECK(gnd_bot->island_removal_mode == 1);

    // Lossless native round-trip via write_with_edits preserves exact signature and digests.
    kr::KiCadEditSet empty_edits;
    const std::string rt_text = pcb.write_with_edits(empty_edits);
    CHECK(rt_text == src);
    const kr::KiCadPcb rt_pcb = kr::read_kicad_pcb(rt_text);
    const kr::BoardZoneSignature rt_sig = kr::compute_board_zone_signature(rt_pcb);
    CHECK(rt_sig.board_digest == sig.board_digest);

    // Programmatic format_kicad_zone round-trip (including multilayer + filled_polygon + island).
    kr::KiCadEditSet add_edits;
    kr::KiCadZone extra_zone = pcb.zones[0];
    extra_zone.name = "Rebuilt multilayer";
    extra_zone.uuid.clear();
    extra_zone.filled_polygons[0].is_island = true;
    add_edits.add_zones.push_back(extra_zone);
    const std::string added_text = pcb.write_with_edits(add_edits);
    const kr::KiCadPcb added_pcb = kr::read_kicad_pcb(added_text);
    REQUIRE(added_pcb.zones.size() == pcb.zones.size() + 1);
    const kr::BoardZoneSignature added_sig = kr::compute_board_zone_signature(added_pcb);
    CHECK(added_sig.zones.size() == 4);

    // Wildcard layer expansion ("*.Cu", "F&B.Cu", "In*.Cu") and nested connect_pads (mode solid).
    std::string wildcard_text = src;
    wildcard_text = replace_once(wildcard_text,
                                 "(layers \"F.Cu\" \"B.Cu\" \"In1.Cu\" \"In2.Cu\")",
                                 "(layer \"*.Cu\")");
    wildcard_text = replace_once(wildcard_text,
                                 "(connect_pads yes\n\t\t\t(clearance 0.24)\n\t\t)",
                                 "(connect_pads (mode solid)\n\t\t\t(clearance 0.24)\n\t\t)");
    const kr::KiCadPcb wildcard_pcb = kr::read_kicad_pcb(wildcard_text);
    const kr::BoardZoneSignature wildcard_sig = kr::compute_board_zone_signature(wildcard_pcb);
    CHECK(wildcard_sig.board_digest == sig.board_digest);

    // Reversed and cyclically shifted outline vertices produce the exact same outline/declaration digest.
    const std::string rotated_outline = replace_once(
        src,
        "(xy 2 2) (xy 38 2) (xy 38 28) (xy 2 28)",
        "(xy 38 28) (xy 38 2) (xy 2 2) (xy 2 28) (xy 38 28)");
    const kr::BoardZoneSignature rot_sig = kr::compute_board_zone_signature(kr::read_kicad_pcb(rotated_outline));
    CHECK(rot_sig.board_digest == sig.board_digest);

    // Wildcard "F&B.Cu" and "In*.Cu" expansion via compute_board_zone_signature.
    kr::KiCadPcb fb_pcb = pcb;
    fb_pcb.zones[2].layers = {"F&B.Cu"};
    fb_pcb.zones[1].layers = {"In*.Cu"};
    const kr::BoardZoneSignature fb_sig = kr::compute_board_zone_signature(fb_pcb);
    bool found_fb = false;
    bool found_in = false;
    for (const auto& z : fb_sig.zones) {
        if (z.name == "Bottom thermal ground") {
            CHECK(z.expanded_layers == std::vector<std::string>{"F.Cu", "B.Cu"});
            found_fb = true;
        }
        if (z.name == "Compact SW bridge") {
            CHECK(z.expanded_layers == std::vector<std::string>{"In1.Cu", "In2.Cu"});
            found_in = true;
        }
    }
    CHECK(found_fb);
    CHECK(found_in);

    // Conversion parity check passes on identical board; audit_board embeds zone_signature JSON.
    const kr::ZoneComparisonReport conv_ok = kr::audit_zone_conversion_parity(pcb, rt_pcb);
    CHECK(conv_ok.passed);
    CHECK(conv_ok.drifts.empty());
    CHECK(conv_ok.to_json().find("\"passed\": true") != std::string::npos);

    const kr::BoardAuditReport audit_rep = kr::audit_board(pcb);
    CHECK(audit_rep.zone_signature.board_digest == sig.board_digest);
    const std::string audit_json = kr::format_board_audit_json(audit_rep);
    CHECK(audit_json.find("\"zone_signature\"") != std::string::npos);
    CHECK(audit_json.find(sig.board_digest) != std::string::npos);
}

TEST_CASE("zone_signature: drift detection for dropped layer, priority, connect_pads, settings, outline, and fill",
          "[zone_signature]") {
    const std::string base = make_4layer_zone_board();
    const kr::KiCadPcb ref_pcb = kr::read_kicad_pcb(base);

    SECTION("dropping In1.Cu from 4-layer zone triggers ZoneSemanticDrift in referee") {
        const std::string dropped = replace_once(
            base,
            "(layers \"F.Cu\" \"B.Cu\" \"In1.Cu\" \"In2.Cu\")",
            "(layers \"F.Cu\" \"B.Cu\" \"In2.Cu\")");
        const kr::InputRefereeReport rep = kr::verify_board_text_against_input_text(base, dropped);
        CHECK_FALSE(rep.passed);
        CHECK(rep.has_code(kr::kRefCodeZoneSemanticDrift));
        REQUIRE_FALSE(rep.zone_drifts.empty());
        CHECK(rep.zone_drifts[0].kind == kr::ZoneDriftKind::LayersDropped);
        CHECK(rep.zone_drifts[0].detail.find("In1.Cu") != std::string::npos);
        CHECK(rep.to_json().find("\"zone_drifts\"") != std::string::npos);
        CHECK(rep.to_json().find("layers_dropped") != std::string::npos);
    }

    SECTION("adding an unexpected layer triggers LayersChanged") {
        const std::string added_layer = replace_once(
            base,
            "(layer \"F.Cu\")\n\t\t(uuid \"aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaa2\")",
            "(layers \"F.Cu\" \"In1.Cu\")\n\t\t(uuid \"aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaa2\")");
        const kr::ZoneComparisonReport cmp = kr::compare_pcb_zones(ref_pcb, kr::read_kicad_pcb(added_layer));
        CHECK_FALSE(cmp.passed);
        CHECK(cmp.has_kind(kr::ZoneDriftKind::LayersChanged));
    }

    SECTION("changing priority 4 -> 0 triggers PriorityChanged and referee drift") {
        const std::string prio = replace_once(base, "(priority 4)", "(priority 0)");
        const kr::InputRefereeReport rep = kr::verify_board_text_against_input_text(base, prio);
        CHECK_FALSE(rep.passed);
        CHECK(rep.has_code(kr::kRefCodeZoneSemanticDrift));
        REQUIRE_FALSE(rep.zone_drifts.empty());
        CHECK(rep.zone_drifts[0].kind == kr::ZoneDriftKind::PriorityChanged);
        CHECK(rep.zone_drifts[0].detail.find("4") != std::string::npos);
        CHECK(rep.zone_drifts[0].detail.find("0") != std::string::npos);
    }

    SECTION("flipping connect_pads yes -> thermal triggers ConnectPadsChanged") {
        const std::string flipped = replace_once(
            base,
            "(name \"Compact SW bridge\")\n\t\t(hatch edge 0.5)\n\t\t(priority 4)\n\t\t(connect_pads yes",
            "(name \"Compact SW bridge\")\n\t\t(hatch edge 0.5)\n\t\t(priority 4)\n\t\t(connect_pads");
        const kr::InputRefereeReport rep = kr::verify_board_text_against_input_text(base, flipped);
        CHECK_FALSE(rep.passed);
        CHECK(rep.has_code(kr::kRefCodeZoneSemanticDrift));
        REQUIRE_FALSE(rep.zone_drifts.empty());
        CHECK(rep.zone_drifts[0].kind == kr::ZoneDriftKind::ConnectPadsChanged);
    }

    SECTION("changing fill settings and outline triggers SettingsChanged and OutlineChanged") {
        std::string changed = replace_once(base, "(thermal_gap 0.25)", "(thermal_gap 0.45)");
        changed = replace_once(changed,
                               "(xy 10 12) (xy 28 12) (xy 28 18) (xy 10 18)",
                               "(xy 10 12) (xy 32 12) (xy 32 18) (xy 10 18)");
        const kr::ZoneComparisonReport cmp = kr::compare_pcb_zones(ref_pcb, kr::read_kicad_pcb(changed));
        CHECK_FALSE(cmp.passed);
        CHECK(cmp.has_kind(kr::ZoneDriftKind::SettingsChanged));
        CHECK(cmp.has_kind(kr::ZoneDriftKind::OutlineChanged));
    }

    SECTION("post-route filled_polygon updates pass default referee but fail conversion parity") {
        // Shrink SW filled polygon away from J1.2 (at x=27, y=15) so both area and pad contact drift.
        const std::string refilled = replace_once(
            base,
            "(filled_polygon\n\t\t\t(layer \"F.Cu\")\n\t\t\t(pts\n\t\t\t\t(xy 10 12) (xy 28 12) (xy 28 18) (xy 10 18)",
            "(filled_polygon\n\t\t\t(layer \"F.Cu\")\n\t\t\t(pts\n\t\t\t\t(xy 10 12) (xy 15 12) (xy 15 18) (xy 10 18)");
        const kr::KiCadPcb refilled_pcb = kr::read_kicad_pcb(refilled);

        // Default referee (routed write-back mode): declarations intact -> allowed.
        const kr::InputRefereeReport route_rep = kr::verify_board_against_input(ref_pcb, refilled_pcb);
        CHECK(route_rep.passed);
        CHECK(route_rep.zones_checked == 3);

        // Conversion-comparison mode: checks post-refill filled area and pad-contact parity.
        const kr::ZoneComparisonReport conv_rep = kr::audit_zone_conversion_parity(ref_pcb, refilled_pcb);
        CHECK_FALSE(conv_rep.passed);
        CHECK(conv_rep.has_kind(kr::ZoneDriftKind::FilledAreaDrift));
        CHECK(conv_rep.has_kind(kr::ZoneDriftKind::PadContactDrift));
        CHECK(conv_rep.to_json().find("filled_area_drift") != std::string::npos);
        CHECK(conv_rep.to_json().find("pad_contact_drift") != std::string::npos);
    }

    SECTION("missing and extra zones obey allow_extra_zones policy") {
        kr::KiCadPcb fewer = ref_pcb;
        fewer.zones.erase(fewer.zones.begin() + 1);
        const kr::ZoneComparisonReport miss_rep = kr::compare_pcb_zones(ref_pcb, fewer);
        CHECK_FALSE(miss_rep.passed);
        CHECK(miss_rep.has_kind(kr::ZoneDriftKind::ZoneMissing));

        const kr::ZoneComparisonReport extra_rep = kr::compare_pcb_zones(fewer, ref_pcb);
        CHECK_FALSE(extra_rep.passed);
        CHECK(extra_rep.has_kind(kr::ZoneDriftKind::ZoneExtra));

        kr::ZoneComparisonOptions allow_opt;
        allow_opt.allow_extra_zones = true;
        const kr::ZoneComparisonReport allowed_rep = kr::audit_zone_conversion_parity(fewer, ref_pcb, allow_opt);
        CHECK(allowed_rep.passed);
    }

    SECTION("all drift kind names and CLI --verify-against-input integration") {
        CHECK(kr::zone_drift_kind_name(kr::ZoneDriftKind::ZoneMissing) == "zone_missing");
        CHECK(kr::zone_drift_kind_name(kr::ZoneDriftKind::ZoneExtra) == "zone_extra");
        CHECK(kr::zone_drift_kind_name(kr::ZoneDriftKind::LayersDropped) == "layers_dropped");
        CHECK(kr::zone_drift_kind_name(kr::ZoneDriftKind::LayersChanged) == "layers_changed");
        CHECK(kr::zone_drift_kind_name(kr::ZoneDriftKind::PriorityChanged) == "priority_changed");
        CHECK(kr::zone_drift_kind_name(kr::ZoneDriftKind::ConnectPadsChanged) == "connect_pads_changed");
        CHECK(kr::zone_drift_kind_name(kr::ZoneDriftKind::SettingsChanged) == "settings_changed");
        CHECK(kr::zone_drift_kind_name(kr::ZoneDriftKind::OutlineChanged) == "outline_changed");
        CHECK(kr::zone_drift_kind_name(kr::ZoneDriftKind::FilledAreaDrift) == "filled_area_drift");
        CHECK(kr::zone_drift_kind_name(kr::ZoneDriftKind::PadContactDrift) == "pad_contact_drift");

        const fs::path tmp = fs::temp_directory_path() / "hr_test_zone_sig_cli";
        fs::create_directories(tmp);
        const fs::path ref_path = tmp / "ref.kicad_pcb";
        const fs::path bad_path = tmp / "bad.kicad_pcb";
        const fs::path rep_path = tmp / "report.json";
        {
            std::ofstream f(ref_path, std::ios::binary);
            f << base;
        }
        {
            std::ofstream f(bad_path, std::ios::binary);
            f << replace_once(base, "(priority 4)", "(priority 0)");
        }
        std::ostringstream out_s;
        std::ostringstream err_s;
        const int rc = kr::run_cli(
            {"--pcb-in", bad_path.string(), "--verify-against-input", ref_path.string(),
             "--report", rep_path.string()},
            out_s, err_s);
        CHECK(rc == kr::kExitDrcFailed);
        CHECK(err_s.str().find(kr::kRefCodeZoneSemanticDrift) != std::string::npos);
        fs::remove_all(tmp);
    }
}
