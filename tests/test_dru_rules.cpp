// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "fixtures.hpp"
#include "route_checks.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "kr/dru_rules.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/place_route_loop.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

ClearanceQuery track_pair(int a, int b, int layer) {
    ClearanceQuery q;
    q.net_a = a;
    q.net_b = b;
    q.layer_idx = layer;
    return q;
}

WidthQuery track_width(int net, int layer) {
    WidthQuery q;
    q.net_idx = net;
    q.layer_idx = layer;
    return q;
}

std::string repo_path(const std::string& rel) { return std::string(KR_SOURCE_DIR) + "/" + rel; }

std::string make_test_pcb(bool kelvin_shortcut = false, bool kelvin_disconnected = false) {
    std::ostringstream os;
    os << "(kicad_pcb\n"
       << "\t(version 20260206)\n"
       << "\t(generator \"pcbnew\")\n"
       << "\t(layers\n"
       << "\t\t(0 \"F.Cu\" signal)\n"
       << "\t\t(4 \"In1.Cu\" power \"GND\")\n"
       << "\t\t(6 \"In2.Cu\" signal)\n"
       << "\t\t(2 \"B.Cu\" signal)\n"
       << "\t\t(37 \"F.Mask\" user)\n"
       << "\t\t(36 \"B.Mask\" user)\n"
       << "\t)\n"
       << "\t(setup\n"
       << "\t\t(pad_to_mask_clearance 0.08)\n"
       << "\t\t(solder_mask_to_copper_clearance 0.05)\n"
       << "\t)\n"
       << "\t(net 0 \"\")\n"
       << "\t(net 1 \"SIG_A\")\n"
       << "\t(net 2 \"SIG_B\")\n"
       << "\t(net 3 \"HV_RAIL\")\n"
       << "\t(net 4 \"RF_50\")\n"
       << "\t(net 5 \"USB_DP\")\n"
       << "\t(net 6 \"USB_DM\")\n"
       << "\t(net 7 \"PWR_ISENSE\")\n"
       << "\t(net 8 \"ANALOG_IN\")\n"
       << "\t(net 9 \"NOISY_CLK\")\n";

    // U1: footprint with local clearance override (0.28 mm) and pad 1 with pad override (0.35 mm)
    os << "\t(footprint \"Test:U1\"\n"
       << "\t\t(layer \"F.Cu\")\n"
       << "\t\t(at 10 10)\n"
       << "\t\t(clearance 0.28)\n"
       << "\t\t(uuid \"fp-u1\")\n"
       << "\t\t(property \"Reference\" \"U1\")\n"
       << "\t\t(pad \"1\" smd rect (at 0 0) (size 0.6 0.4) (layers \"F.Cu\" \"F.Mask\") (net 1 \"SIG_A\") (clearance 0.35) (uuid \"pad-u1-1\"))\n"
       << "\t\t(pad \"2\" smd rect (at 2 0) (size 0.6 0.4) (layers \"F.Cu\" \"F.Mask\") (net 2 \"SIG_B\") (uuid \"pad-u1-2\"))\n"
       << "\t\t(pad \"3\" smd rect (at 4 0) (size 0.6 0.4) (layers \"F.Cu\" \"F.Mask\") (net 3 \"HV_RAIL\") (uuid \"pad-u1-3\"))\n"
       << "\t\t(pad \"4\" smd rect (at 6 0) (size 0.6 0.4) (layers \"F.Cu\" \"F.Mask\") (net 4 \"RF_50\") (uuid \"pad-u1-4\"))\n"
       << "\t\t(pad \"5\" smd rect (at 8 0) (size 0.6 0.4) (layers \"F.Cu\" \"F.Mask\") (net 5 \"USB_DP\") (uuid \"pad-u1-5\"))\n"
       << "\t\t(pad \"6\" smd rect (at 10 0) (size 0.6 0.4) (layers \"F.Cu\" \"F.Mask\") (net 6 \"USB_DM\") (uuid \"pad-u1-6\"))\n"
       << "\t\t(fp_rect (start -1 2) (end 1 3) (stroke (width 0.1)) (fill solid) (layer \"B.Mask\"))\n"
       << "\t\t(fp_circle (center 5 5) (end 6 5) (stroke (width 0.2)) (fill none) (layer \"F.Mask\"))\n"
       << "\t)\n";

    // H1: Mounting hole (NPTH) + mechanical netless SMD pad
    os << "\t(footprint \"Test:Mech\"\n"
       << "\t\t(layer \"F.Cu\")\n"
       << "\t\t(at 50 50)\n"
       << "\t\t(uuid \"fp-h1\")\n"
       << "\t\t(property \"Reference\" \"H1\")\n"
       << "\t\t(pad \"1\" np_thru_hole circle (at 0 0) (size 3.2 3.2) (drill 3.2) (layers \"*.Cu\" \"*.Mask\") (uuid \"pad-h1-npth\"))\n"
       << "\t\t(pad \"2\" smd rect (at 10 0) (size 2.0 2.0) (layers \"F.Cu\") (clearance 0.40) (uuid \"pad-h1-mech\"))\n"
       << "\t)\n";

    // Kelvin sense circuit: R12 shunt (pad 2 is star pad), J_PWR power pad, U_SNS sense amplifier pad
    os << "\t(footprint \"Test:Shunt\"\n"
       << "\t\t(layer \"F.Cu\")\n"
       << "\t\t(at 30 30)\n"
       << "\t\t(uuid \"fp-r12\")\n"
       << "\t\t(property \"Reference\" \"R12\")\n"
       << "\t\t(pad \"2\" smd rect (at 0 0) (size 1.0 1.0) (layers \"F.Cu\") (net 7 \"PWR_ISENSE\") (uuid \"pad-r12-2\"))\n"
       << "\t)\n"
       << "\t(footprint \"Test:PwrSrc\"\n"
       << "\t\t(layer \"F.Cu\")\n"
       << "\t\t(at 10 30)\n"
       << "\t\t(uuid \"fp-jpwr\")\n"
       << "\t\t(property \"Reference\" \"J_PWR\")\n"
       << "\t\t(pad \"1\" smd rect (at 0 0) (size 1.0 1.0) (layers \"F.Cu\") (net 7 \"PWR_ISENSE\") (uuid \"pad-jpwr-1\"))\n"
       << "\t)\n"
       << "\t(footprint \"Test:SenseAmp\"\n"
       << "\t\t(layer \"F.Cu\")\n"
       << "\t\t(at 30 40)\n"
       << "\t\t(uuid \"fp-usns\")\n"
       << "\t\t(property \"Reference\" \"U_SNS\")\n"
       << "\t\t(pad \"1\" smd rect (at 0 0) (size 0.8 0.8) (layers \"F.Cu\") (net 7 \"PWR_ISENSE\") (uuid \"pad-usns-1\"))\n"
       << "\t)\n"
       << "\t(group \"sense:R12.2\"\n"
       << "\t\t(uuid \"grp-kelvin-1\")\n"
       << "\t\t(members \"pad-r12-2\" \"pad-usns-1\")\n"
       << "\t)\n";

    // Power path from J_PWR (10,30) to R12.2 (30,30)
    os << "\t(segment (start 10 30) (end 30 30) (width 0.8) (layer \"F.Cu\") (net 7) (uuid \"seg-pwr-1\"))\n";
    if (!kelvin_disconnected) {
        if (kelvin_shortcut) {
            // Illegal T-junction: sense amp taps midway on the high-current track at (20, 30)!
            os << "\t(segment (start 30 40) (end 20 30) (width 0.2) (layer \"F.Cu\") (net 7) (uuid \"seg-sns-bad\"))\n";
        } else {
            // Legal Kelvin star connection: sense amp routes directly to star pad R12.2 (30, 30).
            os << "\t(segment (start 30 40) (end 30 30) (width 0.2) (layer \"F.Cu\") (net 7) (uuid \"seg-sns-ok\"))\n";
        }
    }

    // Named BGA rule area (non-keepout) on all copper layers: x=[100..120], y=[100..120] mm
    os << "\t(zone\n"
       << "\t\t(name \"BGA_AREA\")\n"
       << "\t\t(layers \"*.Cu\")\n"
       << "\t\t(uuid \"zone-bga-1\")\n"
       << "\t\t(polygon (pts (xy 100 100) (xy 120 100) (xy 120 120) (xy 100 120)))\n"
       << "\t)\n";

    // Keepout zone on F.Cu blocking tracks and vias (allowing pads/pours): x=[70..80], y=[70..80] mm
    os << "\t(zone\n"
       << "\t\t(name \"ANTENNA_KO\")\n"
       << "\t\t(layer \"F.Cu\")\n"
       << "\t\t(uuid \"zone-ko-1\")\n"
       << "\t\t(keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour allowed) (footprints allowed))\n"
       << "\t\t(polygon (pts (xy 70 70) (xy 80 70) (xy 80 80) (xy 70 80)))\n"
       << "\t)\n";

    // L-shaped solder-mask opening on F.Mask (solid fill, 0 stroke):
    //  Vertical leg: x=[20..22], y=[60..70] mm; Horizontal leg: x=[20..30], y=[60..62] mm
    os << "\t(gr_poly\n"
       << "\t\t(pts (xy 20 60) (xy 30 60) (xy 30 62) (xy 22 62) (xy 22 70) (xy 20 70))\n"
       << "\t\t(fill solid)\n"
       << "\t\t(layer \"F.Mask\")\n"
       << "\t\t(uuid \"mask-lshape-1\")\n"
       << "\t)\n";

    os << ")\n";
    return os.str();
}

KiCadDesignRules make_test_rules() {
    KiCadDesignRules r;
    // Board absolute manufacturing minimums sit below normal class values so valid BGA/inner
    // tightening rules (100-140 um) stay above board min while still testing board-min clamping!
    r.board_rules.min_track_width_um = 90.0;
    r.board_rules.min_clearance_um = 100.0;
    r.board_rules.min_via_diameter_um = 300.0;
    r.board_rules.min_via_drill_um = 150.0;
    r.board_rules.min_via_annular_width_um = 75.0;
    r.board_rules.min_hole_clearance_um = 200.0;
    r.board_rules.min_hole_to_hole_um = 200.0;
    r.board_rules.allow_blind_buried_vias = true;
    r.board_rules.allow_microvias = true;

    KiCadNetClass def;
    def.name = "Default";
    def.priority = 100;
    def.clearance_um = 200.0;
    def.track_width_um = 250.0;
    def.via_diameter_um = 600.0;
    def.via_drill_um = 300.0;

    KiCadNetClass hv;
    hv.name = "HV";
    hv.priority = 10;
    hv.clearance_um = 500.0;
    hv.track_width_um = 400.0;

    KiCadNetClass rf;
    rf.name = "RF_50OHM";
    rf.priority = 20;
    rf.clearance_um = 250.0;
    rf.track_width_um = 300.0;

    KiCadNetClass analog;
    analog.name = "ANALOG";
    analog.priority = 30;
    analog.clearance_um = 200.0;
    analog.track_width_um = 200.0;

    KiCadNetClass noisy;
    noisy.name = "NOISY";
    noisy.priority = 30;
    noisy.clearance_um = 200.0;
    noisy.track_width_um = 200.0;

    r.net_classes = {def, hv, rf, analog, noisy};
    r.netclass_assignments = {
        {"HV_RAIL", {"HV"}},
        {"RF_50", {"RF_50OHM"}},
        {"ANALOG_IN", {"ANALOG"}},
        {"NOISY_CLK", {"NOISY"}},
    };
    return r;
}

}  // namespace

TEST_CASE("DRU parser handles priority, units, via_span, disallow, and warnings", "[dru_rules]") {
    const std::string dru = R"DRU(
        (version 1)
        # Comment line
        (rule "low_prio"
            (priority 5)
            (condition "A.NetClass == 'HV'")
            (constraint clearance (min 0.40mm) (opt 0.45mm) (max 1.0mm))
            (constraint skew (max 12ps))
        )
        (rule "high_prio"
            (priority 20)
            (layer "In1.Cu")
            (condition "A.NetName == 'SIG_*' && !A.insideArea('BGA_AREA')")
            (constraint track_width (min 5mil) (opt 150um))
            (constraint hole_clearance (min 0.35mm))
            (constraint hole_to_hole (min 0.40mm))
            (constraint via_diameter (min 0.35mm) (opt 0.45mm))
            (constraint via_drill (min 0.15mm))
            (constraint annular_width (min 0.08mm))
            (constraint via_span (layers "F.Cu" "In1.Cu"))
            (constraint disallow blind_via micro_via)
        )
        (rule "bad_values"
            (priority notanumber)
            (severity warning)
            (constraint clearance (min bogus_unit))
        )
    )DRU";

    std::vector<std::string> warnings;
    auto rules = parse_dru_rules(dru, &warnings);
    REQUIRE(rules.size() == 3);
    CHECK(rules[0].name == "low_prio");
    CHECK(rules[0].priority == 5);
    CHECK(rules[0].source_order == 0);
    REQUIRE(rules[0].constraints.size() == 2);
    CHECK(rules[0].constraints[0].min_um.value() == Approx(400.0));
    CHECK(rules[0].constraints[0].opt_um.value() == Approx(450.0));
    CHECK(rules[0].constraints[0].max_um.value() == Approx(1000.0));
    CHECK(rules[0].constraints[1].max_ps.value() == Approx(12.0));

    CHECK(rules[1].name == "high_prio");
    CHECK(rules[1].priority == 20);
    CHECK(rules[1].layer_filter == "In1.Cu");
    REQUIRE(rules[1].constraints.size() == 8);
    CHECK(rules[1].constraints[0].min_um.value() == Approx(127.0));
    CHECK(rules[1].constraints[0].opt_um.value() == Approx(150.0));
    CHECK(rules[1].constraints[6].kind == "via_span");
    CHECK(rules[1].constraints[6].span_start_layer == "F.Cu");
    CHECK(rules[1].constraints[6].span_end_layer == "In1.Cu");
    CHECK(rules[1].constraints[7].kind == "disallow");
    REQUIRE(rules[1].constraints[7].disallowed_items.size() == 2);

    CHECK(rules[2].severity == "warning");
    CHECK(warnings.size() == 2);
}

TEST_CASE("Precedence matrix: pad override vs net class vs .kicad_dru priority vs board minimum",
          "[dru_rules]") {
    KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    KiCadDesignRules rules = make_test_rules();

    DruEngineConfig cfg;
    cfg.raw_dru_text = R"DRU(
        (version 1)
        (rule "ignored_rule"
            (priority 999)
            (severity ignore)
            (condition "A.NetName == 'SIG_A'")
            (constraint clearance (min 9.9mm))
        )
        (rule "hv_early"
            (priority 10)
            (condition "A.NetClass == 'HV'")
            (constraint clearance (min 0.60mm))
        )
        (rule "hv_later_same_prio"
            (priority 10)
            (condition "A.NetClass == 'HV'")
            (constraint clearance (min 0.75mm))
        )
        (rule "hv_highest_prio"
            (priority 25)
            (condition "A.NetClass == 'HV' && B.NetName == 'SIG_A'")
            (constraint clearance (min 0.90mm))
        )
        (rule "general_zero_prio"
            (condition "A.Type == 'Track' && B.Type == 'Track' && A.NetName == 'SIG_A'")
            (constraint clearance (min 0.22mm))
        )
        (rule "bga_tight_pad_test"
            (priority 50)
            (condition "A.insideArea('BGA_AREA')")
            (constraint clearance (min 0.11mm))
        )
        (rule "diff_pair_rule"
            (condition "AB.inDiffPair('USB*')")
            (constraint clearance (min 0.14mm))
        )
    )DRU";

    auto eng = DruRuleEngine::compile(pcb, rules, cfg);
    REQUIRE(eng.ok());

    const int fcu = eng.layer_index("F.Cu");
    const int n_sig_a = eng.net_index("SIG_A");
    const int n_sig_b = eng.net_index("SIG_B");
    const int n_hv = eng.net_index("HV_RAIL");
    const int n_usb_p = eng.net_index("USB_DP");
    const int n_usb_n = eng.net_index("USB_DM");
    REQUIRE(fcu >= 0);
    REQUIRE(n_sig_a >= 0);
    REQUIRE(eng.is_diff_pair_net(n_usb_p));
    REQUIRE(eng.is_diff_pair_net(n_usb_n));

    // 1. Board minimum (netless vs netless, no matching custom rule) -> 100 um
    {
        auto r = eng.query_clearance(track_pair(-1, -1, fcu));
        CHECK(r.effective_um == Approx(100.0));
        CHECK(r.source_kind == RuleSourceKind::BoardMinimum);
    }

    // 2. Net class (SIG_B vs SIG_B, Default class = 200 um > board min 100 um)
    {
        auto r = eng.query_clearance(track_pair(n_sig_b, n_sig_b, fcu));
        CHECK(r.effective_um == Approx(200.0));
        CHECK(r.source_kind == RuleSourceKind::NetClass);
    }

    // 3. Pad local override stays ahead of custom rules (even inside bga_tight_pad_test!)
    {
        ClearanceQuery q;
        q.net_a = n_sig_a;
        q.net_b = n_sig_b;
        q.layer_idx = fcu;
        q.type_a = DruItemType::Pad;
        q.type_b = DruItemType::Track;
        q.pad_uuid_a = "pad-u1-1";
        q.footprint_ref_a = "U1";
        q.point_um = Vec2{105000.0, 105000.0};  // inside BGA_AREA (110 um rule)
        auto r = eng.query_clearance(q);
        CHECK(r.effective_um == Approx(350.0));
        CHECK(r.source_kind == RuleSourceKind::PadOverride);
    }

    // 4. Footprint local override (pad-u1-2 has no pad clearance, inherits U1's 280 um > Default 200 um)
    {
        ClearanceQuery q;
        q.net_a = n_sig_b;
        q.net_b = n_sig_b;
        q.layer_idx = fcu;
        q.type_a = DruItemType::Pad;
        q.pad_uuid_a = "pad-u1-2";
        q.footprint_ref_a = "U1";
        auto r = eng.query_clearance(q);
        CHECK(r.effective_um == Approx(280.0));
        CHECK(r.source_kind == RuleSourceKind::FootprintOverride);
    }

    // 5. Equal-priority .kicad_dru tie-break + single-sided symmetry (HV, SIG_B) == (SIG_B, HV)!
    {
        auto r1 = eng.query_clearance(track_pair(n_hv, n_sig_b, fcu));
        auto r2 = eng.query_clearance(track_pair(n_sig_b, n_hv, fcu));
        CHECK(r1.effective_um == Approx(750.0));
        CHECK(r1.source_kind == RuleSourceKind::CustomDruRule);
        CHECK(r1.source_name == "hv_later_same_prio");
        CHECK(r1.rule_priority == 10);
        CHECK(r2.effective_um == Approx(750.0));
        CHECK(r2.source_name == "hv_later_same_prio");
    }

    // 6. Higher explicit (priority 25) beats priority 10, AND is symmetric A<->B!
    {
        auto r1 = eng.query_clearance(track_pair(n_hv, n_sig_a, fcu));
        auto r2 = eng.query_clearance(track_pair(n_sig_a, n_hv, fcu));
        CHECK(r1.effective_um == Approx(900.0));
        CHECK(r1.source_name == "hv_highest_prio");
        CHECK(r2.effective_um == Approx(900.0));
        CHECK(r2.source_name == "hv_highest_prio");
    }

    // 7. AB.inDiffPair('USB*') applies between USB_DP and USB_DM, not between USB_DP and SIG_B
    {
        auto r_pair = eng.query_clearance(track_pair(n_usb_p, n_usb_n, fcu));
        CHECK(r_pair.effective_um == Approx(140.0));
        CHECK(r_pair.source_name == "diff_pair_rule");

        auto r_other = eng.query_clearance(track_pair(n_usb_p, n_sig_b, fcu));
        CHECK(r_other.effective_um == Approx(200.0));
        CHECK(r_other.source_kind == RuleSourceKind::NetClass);
    }
}

TEST_CASE("Area-scoped .kicad_dru rule and concave rule-area/keepout spatial queries", "[dru_rules]") {
    KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    KiCadDesignRules rules = make_test_rules();

    DruEngineConfig cfg;
    cfg.raw_dru_text = R"DRU(
        (version 1)
        (rule "bga_tight"
            (priority 10)
            (condition "A.insideArea('BGA_AREA')")
            (constraint clearance (min 0.11mm))
            (constraint track_width (min 0.09mm) (opt 0.10mm))
        )
        (rule "qfp_intersect"
            (priority 5)
            (condition "A.intersectsArea('QFP_L*')")
            (constraint clearance (min 0.13mm))
        )
    )DRU";

    RuleAreaSpec l_area;
    l_area.name = "QFP_L1";
    l_area.layers = {"F.Cu"};
    l_area.outline_um = {
        {140000, 140000}, {160000, 140000}, {160000, 145000},
        {145000, 145000}, {145000, 160000}, {140000, 160000},
    };
    cfg.extra_rule_areas.push_back(l_area);

    auto eng = DruRuleEngine::compile(pcb, rules, cfg);
    REQUIRE(eng.ok());
    const int fcu = eng.layer_index("F.Cu");
    const int bcu = eng.layer_index("B.Cu");
    const int n_a = eng.net_index("SIG_A");
    const int n_b = eng.net_index("SIG_B");

    // Inside BGA_AREA (105, 105 mm) -> tighter 110 um clearance and 100 um width (both >= board min 100/90 um)
    {
        ClearanceQuery q;
        q.net_a = n_a;
        q.net_b = n_b;
        q.layer_idx = fcu;
        q.point_um = Vec2{105000.0, 105000.0};
        auto c = eng.query_clearance(q);
        CHECK(c.effective_um == Approx(110.0));
        CHECK(c.source_name == "bga_tight");

        auto w = eng.query_track_width({n_a, fcu, DruItemType::Track, Vec2{105000.0, 105000.0}, {}});
        CHECK(w.effective_um == Approx(100.0));
        CHECK(w.min_um.value() == Approx(90.0));
        CHECK(w.source_name == "bga_tight");
    }

    // Outside BGA_AREA (10, 10 mm) -> normal net class clearance 200 um and width 250 um
    {
        ClearanceQuery q;
        q.net_a = n_a;
        q.net_b = n_b;
        q.layer_idx = fcu;
        q.point_um = Vec2{10000.0, 10000.0};
        auto c = eng.query_clearance(q);
        CHECK(c.effective_um == Approx(200.0));
        CHECK(c.source_kind == RuleSourceKind::NetClass);

        auto w = eng.query_track_width({n_a, fcu, DruItemType::Track, Vec2{10000.0, 10000.0}, {}});
        CHECK(w.effective_um == Approx(250.0));
        CHECK(w.source_kind == RuleSourceKind::NetClass);
    }

    // Concave L-shape check
    const Vec2 p_top{142000.0, 158000.0};
    const Vec2 p_right{158000.0, 142000.0};
    CHECK(eng.point_in_rule_area(p_top, "QFP_L1", fcu));
    CHECK(eng.point_in_rule_area(p_right, "QFP_L1", fcu));
    CHECK_FALSE(eng.point_in_rule_area({155000.0, 155000.0}, "QFP_L1", fcu));
    CHECK_FALSE(eng.segment_inside_rule_area(p_top, p_right, "QFP_L1", fcu));
    CHECK(eng.segment_intersects_rule_area(p_top, p_right, "QFP_L1", fcu));
    CHECK(eng.segment_inside_rule_area({141000.0, 141000.0}, {159000.0, 144000.0}, "QFP_L1", fcu));

    // Segment intersecting QFP_L1 on F.Cu triggers qfp_intersect (130 um); on B.Cu does NOT.
    {
        ClearanceQuery q;
        q.net_a = n_a;
        q.net_b = n_b;
        q.layer_idx = fcu;
        q.segment_um = std::make_pair(p_top, p_right);
        CHECK(eng.query_clearance(q).effective_um == Approx(130.0));
        q.layer_idx = bcu;
        CHECK(eng.query_clearance(q).effective_um == Approx(200.0));
    }

    // Keepout zone ANTENNA_KO on F.Cu
    std::string blocker;
    CHECK(eng.is_segment_blocked_by_keepout({72000, 75000}, {78000, 75000}, 100.0, 150.0, fcu,
                                            KeepoutQueryKind::Track, n_a, &blocker));
    CHECK(blocker == "ANTENNA_KO");
    CHECK_FALSE(eng.is_segment_blocked_by_keepout({72000, 75000}, {78000, 75000}, 100.0, 150.0, fcu,
                                                  KeepoutQueryKind::Pad, n_a));
    CHECK_FALSE(eng.is_segment_blocked_by_keepout({72000, 75000}, {78000, 75000}, 100.0, 150.0, bcu,
                                                  KeepoutQueryKind::Track, n_a));
    CHECK(eng.is_via_blocked_by_keepout({75000, 75000}, 200.0, 150.0, (1ULL << fcu) | (1ULL << bcu),
                                        n_a, &blocker));
    CHECK_FALSE(eng.is_via_blocked_by_keepout({75000, 75000}, 200.0, 150.0, (1ULL << bcu), n_a));
    CHECK_FALSE(eng.rule_areas_containing_point({75000, 75000}, fcu).empty());
    CHECK_FALSE(eng.rule_areas_intersecting_segment({65000, 75000}, {75000, 75000}, fcu).empty());
}

TEST_CASE("Per-layer width, clearance, and via-span / disallow rules", "[dru_rules]") {
    KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    KiCadDesignRules rules = make_test_rules();

    DruEngineConfig cfg;
    cfg.raw_dru_text = R"DRU(
        (version 1)
        (rule "outer_width"
            (layer outer)
            (constraint track_width (min 0.18mm) (opt 0.22mm))
            (constraint clearance (min 0.18mm))
        )
        (rule "in1_tight"
            (layer "In1.Cu")
            (constraint track_width (min 0.12mm) (opt 0.14mm))
            (constraint clearance (min 0.13mm))
        )
        (rule "bcu_wide"
            (priority 5)
            (layer "B.Cu")
            (constraint track_width (min 0.30mm))
            (constraint clearance (min 0.26mm))
        )
        (rule "no_blind_in_bga"
            (condition "A.insideArea('BGA_AREA')")
            (constraint via_diameter (min 0.32mm) (opt 0.36mm))
            (constraint via_drill (min 0.15mm))
            (constraint disallow blind_via micro_via)
            (constraint via_span (layers "F.Cu" "B.Cu"))
        )
    )DRU";

    auto eng = DruRuleEngine::compile(pcb, rules, cfg);
    REQUIRE(eng.ok());
    const int fcu = eng.layer_index("F.Cu");
    const int in1 = eng.layer_index("In1.Cu");
    const int bcu = eng.layer_index("B.Cu");
    const int n_a = eng.net_index("SIG_A");
    const int n_b = eng.net_index("SIG_B");

    CHECK(eng.query_track_width(track_width(n_a, fcu)).effective_um == Approx(220.0));
    CHECK(eng.query_track_width(track_width(n_a, in1)).effective_um == Approx(140.0));
    CHECK(eng.query_track_width(track_width(n_a, bcu)).effective_um == Approx(300.0));

    CHECK(eng.query_clearance(track_pair(n_a, n_b, fcu)).effective_um == Approx(180.0));
    CHECK(eng.query_clearance(track_pair(n_a, n_b, in1)).effective_um == Approx(130.0));
    CHECK(eng.query_clearance(track_pair(n_a, n_b, bcu)).effective_um == Approx(260.0));

    auto v_out = eng.query_via_rules(n_a, fcu, bcu, Vec2{10000.0, 10000.0});
    CHECK(v_out.diameter.effective_um == Approx(600.0));
    CHECK(v_out.drill.effective_um == Approx(300.0));
    CHECK(v_out.allow_through);
    CHECK(v_out.allow_blind);
    CHECK(v_out.allow_micro);

    auto v_in = eng.query_via_rules(n_a, fcu, bcu, Vec2{105000.0, 105000.0});
    CHECK(v_in.diameter.effective_um == Approx(360.0));
    CHECK(v_in.drill.effective_um == Approx(150.0));
    CHECK(v_in.allow_through);
    CHECK_FALSE(v_in.allow_blind);
    CHECK_FALSE(v_in.allow_micro);
    REQUIRE(v_in.allowed_spans.size() == 1);
}

TEST_CASE("Native hole_clearance, min_hole_to_hole, mounting-hole ring & netless-pad clearance",
          "[dru_rules]") {
    KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    KiCadDesignRules rules = make_test_rules();
    rules.board_rules.min_hole_clearance_um = 250.0;
    rules.board_rules.min_hole_to_hole_um = 220.0;

    DruEngineConfig cfg;
    cfg.default_mounting_hole_ring_um = 500.0;
    cfg.netless_pad_clearance_floor_um = 300.0;
    cfg.raw_dru_text = R"DRU(
        (version 1)
        (rule "hv_hole_clr"
            (priority 10)
            (condition "A.NetClass == 'HV'")
            (constraint hole_clearance (min 0.65mm))
        )
        (rule "hv_clearance"
            (priority 10)
            (condition "A.NetClass == 'HV'")
            (constraint clearance (min 1.0mm))
        )
        (rule "default_h2h"
            (priority 1)
            (condition "true")
            (constraint hole_to_hole (min 0.30mm))
        )
        (rule "bga_hole_to_hole"
            (priority 10)
            (condition "A.insideArea('BGA_AREA')")
            (constraint hole_to_hole (min 0.22mm))
        )
    )DRU";

    auto eng = DruRuleEngine::compile(pcb, rules, cfg);
    REQUIRE(eng.ok());
    const int fcu = eng.layer_index("F.Cu");
    const int n_a = eng.net_index("SIG_A");
    const int n_hv = eng.net_index("HV_RAIL");

    CHECK(eng.query_hole_clearance(n_a, fcu).effective_um == Approx(250.0));
    CHECK(eng.query_hole_clearance(n_hv, fcu).effective_um == Approx(650.0));

    CHECK(eng.query_hole_to_hole(fcu).effective_um == Approx(300.0));
    CHECK(eng.query_hole_to_hole(fcu, Vec2{105000.0, 105000.0}).effective_um == Approx(220.0));

    auto h2h_fail = eng.check_hole_to_hole_spacing({0, 0}, 300.0, {500, 0}, 300.0, fcu);
    CHECK_FALSE(h2h_fail.clear);
    CHECK(h2h_fail.min_gap_um == Approx(200.0));
    auto h2h_ok = eng.check_hole_to_hole_spacing({0, 0}, 300.0, {700, 0}, 300.0, fcu);
    CHECK(h2h_ok.clear);

    REQUIRE(eng.netless_pad_obstacles().size() == 2);

    // Mounting-hole ring of 500 um
    auto mh_fail = eng.check_netless_pad_and_hole_clearance({48000, 52100}, {52000, 52100}, 100.0, fcu, n_a);
    CHECK_FALSE(mh_fail.clear);
    CHECK_THAT(mh_fail.obstacle_label, ContainsSubstring("mounting_hole:H1.1"));
    auto mh_ok = eng.check_netless_pad_and_hole_clearance({48000, 52300}, {52000, 52300}, 100.0, fcu, n_a);
    CHECK(mh_ok.clear);

    // Netless pad local override 400 um for SIG_A
    auto np_fail = eng.check_netless_pad_and_hole_clearance({58000, 51450}, {62000, 51450}, 100.0, fcu, n_a);
    CHECK_FALSE(np_fail.clear);
    CHECK_THAT(np_fail.obstacle_label, ContainsSubstring("netless_pad:H1.2"));
    auto np_ok = eng.check_netless_pad_and_hole_clearance({58000, 51550}, {62000, 51550}, 100.0, fcu, n_a);
    CHECK(np_ok.clear);

    // Review Thread 20: HV_RAIL (1.0 mm custom clearance) MUST fail a 600 um gap to netless SMD pad H1.2!
    auto hv_np_fail = eng.check_netless_pad_and_hole_clearance({58000, 51700}, {62000, 51700}, 100.0, fcu, n_hv);
    CHECK_FALSE(hv_np_fail.clear);
    CHECK(hv_np_fail.required_um == Approx(1000.0));
    CHECK_THAT(hv_np_fail.obstacle_label, ContainsSubstring("netless_pad:H1.2"));
}

TEST_CASE("Exact-shape L-shaped solder-mask opening clearance passes in concave notch and rejects intrusion",
          "[dru_rules]") {
    KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    KiCadDesignRules rules = make_test_rules();
    auto eng = DruRuleEngine::compile(pcb, rules);
    REQUIRE(eng.ok());
    CHECK(eng.solder_mask_opening_count() >= 3);

    const int fcu = eng.layer_index("F.Cu");
    const int bcu = eng.layer_index("B.Cu");
    const int n_a = eng.net_index("SIG_A");

    // Track through the concave notch of L-shape (inside bbox, outside polygon) -> MUST PASS!
    auto notch_res = eng.check_solder_mask_clearance({25000, 65000}, {29000, 69000}, 100.0, fcu, n_a);
    CHECK(notch_res.clear);
    CHECK(notch_res.min_gap_um > 2500.0);

    // Track intruding within 50 um solder_mask_to_copper_clearance of vertical leg x=22 mm -> MUST FAIL!
    auto intrude_res = eng.check_solder_mask_clearance({22120, 65000}, {22120, 69000}, 100.0, fcu, n_a);
    CHECK_FALSE(intrude_res.clear);
    CHECK(intrude_res.blocking_opening_idx >= 0);
    CHECK_THAT(intrude_res.blocking_name, ContainsSubstring("F.Mask"));

    // Same coordinates on B.Cu ignore F.Mask -> PASS!
    auto other_face = eng.check_solder_mask_clearance({22120, 65000}, {22120, 69000}, 100.0, bcu, n_a);
    CHECK(other_face.clear);
}

TEST_CASE("Routing policy controls: layer costs, allowed layers, symmetric keep-away, no-neckdown-classes",
          "[dru_rules]") {
    KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    KiCadDesignRules rules = make_test_rules();

    DruEngineConfig cfg;
    cfg.layer_cost_multipliers = {
        {"In1.Cu", 4.5},
        {"B.Cu", 1.25},
    };
    cfg.net_layer_restrictions = {
        {NetLayerRestriction::Target::Class, "RF_*", {"F.Cu", "B.Cu"}},
        {NetLayerRestriction::Target::Net, "SIG_A", {"outer"}},
    };
    cfg.keep_away_rules = {
        {"analog_vs_noisy",
         {KeepAwaySelector::Kind::Class, "ANALOG"},
         {KeepAwaySelector::Kind::Class, "NOISY"},
         800.0,
         2500.0,
         15.0},
    };
    cfg.no_neckdown_classes = {"RF_*", "HV"};

    auto eng = DruRuleEngine::compile(pcb, rules, cfg);
    REQUIRE(eng.ok());

    const int fcu = eng.layer_index("F.Cu");
    const int in1 = eng.layer_index("In1.Cu");
    const int in2 = eng.layer_index("In2.Cu");
    const int bcu = eng.layer_index("B.Cu");

    CHECK(eng.layer_cost_multiplier(fcu) == Approx(1.0));
    CHECK(eng.layer_cost_multiplier(in1) == Approx(4.5));
    CHECK(eng.layer_cost_multiplier(in2) == Approx(1.0));
    CHECK(eng.layer_cost_multiplier(bcu) == Approx(1.25));

    const int n_rf = eng.net_index("RF_50");
    const int n_a = eng.net_index("SIG_A");
    const int n_b = eng.net_index("SIG_B");
    CHECK(eng.is_layer_allowed(n_rf, fcu));
    CHECK(eng.is_layer_allowed(n_rf, bcu));
    CHECK_FALSE(eng.is_layer_allowed(n_rf, in1));
    CHECK_FALSE(eng.is_layer_allowed(n_rf, in2));
    CHECK(eng.is_layer_allowed(n_a, fcu));
    CHECK_FALSE(eng.is_layer_allowed(n_a, in1));
    CHECK(eng.is_layer_allowed(n_b, in1));

    const int n_analog = eng.net_index("ANALOG_IN");
    const int n_noisy = eng.net_index("NOISY_CLK");
    auto ka_ab = eng.query_keep_away(n_analog, n_noisy);
    auto ka_ba = eng.query_keep_away(n_noisy, n_analog);
    CHECK(ka_ab.hard_clearance_um == Approx(800.0));
    CHECK(ka_ab.soft_distance_um == Approx(2500.0));
    CHECK(ka_ab.soft_cost_penalty == Approx(15.0));
    CHECK(ka_ba.hard_clearance_um == Approx(800.0));
    CHECK(ka_ba.soft_distance_um == Approx(2500.0));
    CHECK(ka_ba.soft_cost_penalty == Approx(15.0));
    CHECK(eng.query_keep_away(n_analog, n_a).hard_clearance_um == Approx(0.0));

    auto clr_ka = eng.query_clearance(track_pair(n_analog, n_noisy, fcu));
    CHECK(clr_ka.effective_um == Approx(800.0));
    CHECK(clr_ka.source_kind == RuleSourceKind::KeepAwayHard);

    CHECK(eng.is_neckdown_forbidden(n_rf));
    CHECK(eng.is_neckdown_forbidden(eng.net_index("HV_RAIL")));
    CHECK_FALSE(eng.is_neckdown_forbidden(n_a));

    DruEngineConfig bad_cfg;
    bad_cfg.layer_cost_multipliers = {{"F.Cu", -2.0}, {"NoSuch.Cu", 2.0}};
    bad_cfg.net_layer_restrictions = {
        {NetLayerRestriction::Target::Net, "SIG_A", {"F.Cu"}},
        {NetLayerRestriction::Target::Net, "SIG_A", {"B.Cu"}},
        {NetLayerRestriction::Target::Net, "SIG_B", {"NoSuch.Cu"}},
    };
    auto bad_eng = DruRuleEngine::compile(pcb, rules, bad_cfg);
    CHECK_FALSE(bad_eng.ok());
    CHECK(bad_eng.errors().size() >= 3);
    CHECK_FALSE(bad_eng.warnings().empty());
}

TEST_CASE("Kelvin sense star-point policy (sense:REF.PAD) accepts star join and rejects T-junction shortcut",
          "[dru_rules]") {
    std::string ref, pad;
    CHECK(parse_kelvin_group_name("sense:R12.2", ref, pad));
    CHECK(ref == "R12");
    CHECK(pad == "2");
    CHECK(parse_kelvin_group_name("SENSE:R_SHUNT.A1", ref, pad));
    CHECK(ref == "R_SHUNT");
    CHECK(pad == "A1");
    CHECK_FALSE(parse_kelvin_group_name("other:R12.2", ref, pad));
    CHECK_FALSE(parse_kelvin_group_name("sense:R12", ref, pad));

    // 1. Legal Kelvin star routing
    {
        KiCadPcb pcb = read_kicad_pcb(make_test_pcb(/*kelvin_shortcut=*/false));
        auto eng = DruRuleEngine::compile(pcb, make_test_rules());
        REQUIRE(eng.ok());
        REQUIRE(eng.kelvin_sense_rules().size() == 1);

        const auto& krule = eng.kelvin_sense_rules()[0];
        CHECK(krule.star_footprint_ref == "R12");
        CHECK(krule.star_pad_number == "2");
        CHECK(krule.net_name == "PWR_ISENSE");
        REQUIRE(krule.sense_ref_pads.size() == 1);
        CHECK(krule.sense_ref_pads[0] == std::make_pair(std::string("U_SNS"), std::string("1")));
        REQUIRE(krule.power_pad_uuids.size() == 1);

        const int fcu = eng.layer_index("F.Cu");
        const int bcu = eng.layer_index("B.Cu");
        const int n_pwr = eng.net_index("PWR_ISENSE");

        CHECK(eng.check_kelvin_join(n_pwr, {30000.0, 30000.0}, fcu).verdict ==
              KelvinJoinVerdict::AcceptedAtStarPad);
        CHECK(eng.check_kelvin_join(n_pwr, {30000.0, 30000.0}, bcu).verdict ==
              KelvinJoinVerdict::RejectedWrongLayer);
        CHECK(eng.check_kelvin_join(n_pwr, {20000.0, 30000.0}, fcu).verdict ==
              KelvinJoinVerdict::RejectedNonStarJoin);
        CHECK(eng.check_kelvin_join(eng.net_index("SIG_A"), {10000.0, 10000.0}, fcu).verdict ==
              KelvinJoinVerdict::NotKelvinNet);

        auto audit = eng.verify_kelvin_routing(pcb, krule);
        CHECK(audit.valid);
        CHECK(audit.violations.empty());
    }

    // 2. Illegal mid-track T-junction shortcut
    {
        KiCadPcb pcb = read_kicad_pcb(make_test_pcb(/*kelvin_shortcut=*/true));
        auto eng = DruRuleEngine::compile(pcb, make_test_rules());
        REQUIRE(eng.ok());
        auto audit = eng.verify_kelvin_routing(pcb, eng.kelvin_sense_rules()[0]);
        CHECK_FALSE(audit.valid);
        REQUIRE_FALSE(audit.violations.empty());
        CHECK_THAT(audit.violations[0], ContainsSubstring("shorts to power branch outside star pad"));
    }

    // 3. Disconnected sense branch
    {
        KiCadPcb pcb = read_kicad_pcb(make_test_pcb(/*kelvin_shortcut=*/false, /*kelvin_disconnected=*/true));
        auto eng = DruRuleEngine::compile(pcb, make_test_rules());
        REQUIRE(eng.ok());
        auto audit = eng.verify_kelvin_routing(pcb, eng.kelvin_sense_rules()[0]);
        CHECK_FALSE(audit.valid);
        CHECK_THAT(audit.violations[0], ContainsSubstring("has no routed copper"));
    }
}

TEST_CASE("Strict-mode refusal vs opt-in disclosed fab-tier escalation ladder and JSON report",
          "[dru_rules]") {
    KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    KiCadDesignRules rules = make_test_rules();

    // 1. Default StrictSizes mode
    {
        auto strict_eng = DruRuleEngine::compile(pcb, rules);
        REQUIRE(strict_eng.ok());
        CHECK(strict_eng.escalation_policy().mode == EscalationMode::StrictSizes);

        EscalationRequest req;
        req.net_name = "SIG_A";
        req.peer_net_name = "SIG_B";
        req.requested_width_um = 150.0;
        req.requested_clearance_um = 150.0;
        auto e = strict_eng.evaluate_escalation(req);
        CHECK_FALSE(e.accepted);
        CHECK(e.effective_width_um == Approx(250.0));
        CHECK(e.effective_clearance_um == Approx(200.0));
        CHECK_THAT(e.reason, ContainsSubstring("strict-sizes"));

        EscalationRequest ok_req;
        ok_req.net_name = "SIG_A";
        ok_req.peer_net_name = "SIG_B";
        ok_req.requested_width_um = 250.0;
        ok_req.requested_clearance_um = 200.0;
        CHECK(strict_eng.evaluate_escalation(ok_req).accepted);
    }

    // 2. Opt-in Disclosed mode with Advanced fab tier + --no-neckdown-classes protection
    {
        DruEngineConfig cfg;
        cfg.no_neckdown_classes = {"RF_50OHM"};
        cfg.escalation.mode = EscalationMode::Disclosed;
        cfg.escalation.fab_tier = FabTier::Advanced;
        cfg.escalation.max_step = EscalationStep::FabFloorStepDown;
        cfg.escalation.neckdown_width_um = 120.0;

        auto eng = DruRuleEngine::compile(pcb, rules, cfg);
        REQUIRE(eng.ok());
        CHECK(eng.active_fab_floor().min_track_width_um == Approx(90.0));

        EscalationRequest r_grid;
        r_grid.net_name = "SIG_B";
        r_grid.needs_fine_grid = true;
        auto e_grid = eng.evaluate_escalation(r_grid);
        CHECK(e_grid.accepted);
        CHECK(e_grid.step_applied == EscalationStep::LocalFineGrid);

        EscalationRequest r_nd;
        r_nd.net_name = "SIG_A";
        r_nd.needs_neckdown = true;
        r_nd.requested_width_um = 140.0;
        auto e_nd = eng.evaluate_escalation(r_nd);
        CHECK(e_nd.accepted);
        CHECK(e_nd.step_applied == EscalationStep::TaperedNeckDown);
        CHECK(e_nd.original_width_um == Approx(250.0));
        CHECK(e_nd.effective_width_um == Approx(140.0));

        // FabFloorStepDown with valid via diameter/drill pair (350 - 180) / 2 = 85 um >= 75 um annular!
        EscalationRequest r_fab;
        r_fab.net_name = "ANALOG_IN";
        r_fab.requested_width_um = 100.0;
        r_fab.requested_clearance_um = 100.0;
        r_fab.requested_via_diameter_um = 350.0;
        r_fab.requested_via_drill_um = 180.0;
        auto e_fab = eng.evaluate_escalation(r_fab);
        CHECK(e_fab.accepted);
        CHECK(e_fab.step_applied == EscalationStep::FabFloorStepDown);
        CHECK(e_fab.effective_width_um == Approx(100.0));
        CHECK(e_fab.effective_clearance_um == Approx(100.0));

        EscalationRequest r_too_small;
        r_too_small.net_name = "NOISY_CLK";
        r_too_small.requested_width_um = 60.0;
        auto e_small = eng.evaluate_escalation(r_too_small);
        CHECK_FALSE(e_small.accepted);
        CHECK_THAT(e_small.reason, ContainsSubstring("below fab floor"));

        EscalationRequest r_rf;
        r_rf.net_name = "RF_50";
        r_rf.requested_width_um = 150.0;
        r_rf.requested_clearance_um = 150.0;
        auto e_rf = eng.evaluate_escalation(r_rf);
        CHECK_FALSE(e_rf.accepted);
        CHECK(e_rf.neckdown_protected);
        CHECK(e_rf.effective_width_um == Approx(300.0));
        CHECK_THAT(e_rf.reason, ContainsSubstring("--no-neckdown-classes"));

        auto report = eng.build_escalation_report({r_rf, r_fab, r_nd, r_grid});
        const std::string json = report.to_json();
        CHECK_THAT(json, ContainsSubstring("\"schema_version\": 1"));
        CHECK_THAT(json, ContainsSubstring("\"mode\": \"disclosed\""));
        CHECK_THAT(json, ContainsSubstring("\"fab_tier\": \"advanced\""));
        CHECK_THAT(json, ContainsSubstring("\"net_name\": \"ANALOG_IN\""));
        CHECK_THAT(json, ContainsSubstring("\"step_applied\": \"fab_floor_step_down\""));
        CHECK_THAT(json, ContainsSubstring("\"neckdown_protected\": true"));
        CHECK(json.find("\"ANALOG_IN\"") < json.find("\"RF_50\""));
        CHECK(json.find("\"RF_50\"") < json.find("\"SIG_A\""));
    }
}

TEST_CASE("Real KRT corpus smoke test: compile DruRuleEngine on all 6 keepout/zone boards deterministically",
          "[dru_rules]") {
    struct BoardExpectation {
        const char* rel_path;
        std::size_t min_rule_areas;
    };
    const BoardExpectation boards[] = {
        {"bench/corpus/krt/glasgow_revC.kicad_pcb", 1},
        {"bench/corpus/krt/orangecrab_ext_pll.kicad_pcb", 1},
        {"bench/corpus/krt/rp2350_fpga_eensy_prePlane.kicad_pcb", 2},
        {"bench/corpus/krt/tigard.kicad_pcb", 3},
        {"bench/corpus/krt/ulx3s.kicad_pcb", 32},
        {"bench/corpus/krt/watchy.kicad_pcb", 5},
    };

    for (const auto& b : boards) {
        INFO("board: " << b.rel_path);
        const std::string full = repo_path(b.rel_path);
        const DruRuleEngine eng1 = DruRuleEngine::compile_from_files(full);
        const DruRuleEngine eng2 = DruRuleEngine::compile_from_files(full);

        REQUIRE(eng1.ok());
        REQUIRE(eng2.ok());
        CHECK(eng1.num_layers() >= 2);
        CHECK(eng1.num_nets() > 0);
        CHECK(eng1.rule_area_count() >= b.min_rule_areas);
        CHECK(eng1.state_fingerprint() == eng2.state_fingerprint());

        // Thread 9 check on real corpus: glasgow_revC has F.Mask fp_line strokes (line 1654)!
        if (std::string(b.rel_path).find("glasgow_revC") != std::string::npos) {
            CHECK(eng1.solder_mask_opening_count() > 0);
        }
        // Thread 21 check on real corpus: watchy has oval slotted drills (0.55 x 0.85 mm at line 3251)!
        if (std::string(b.rel_path).find("watchy") != std::string::npos) {
            bool saw_oval = false;
            for (const auto& obs : eng1.netless_pad_obstacles()) {
                if (obs.drill_is_oval && obs.hole_shape.kind == Shape::Kind::Capsule) {
                    saw_oval = true;
                    break;
                }
            }
            CHECK(saw_oval);
        }

        const int fcu = eng1.layer_index("F.Cu");
        REQUIRE(fcu >= 0);
        auto w = eng1.query_track_width(track_width(0, fcu));
        auto c = eng1.query_clearance(track_pair(0, eng1.num_nets() > 1 ? 1 : 0, fcu));
        CHECK(w.effective_um >= 0.0);
        CHECK(c.effective_um >= 0.0);
    }
}

TEST_CASE("Condition AST edge cases, KiCadLayerConstraint, fallback defaults, and synthetic PCB",
          "[dru_rules]") {
    CHECK(std::string(dru_item_type_name(DruItemType::Track)) == "Track");
    CHECK(std::string(dru_item_type_name(DruItemType::Via)) == "Via");
    CHECK(std::string(dru_item_type_name(DruItemType::Pad)) == "Pad");
    CHECK(std::string(dru_item_type_name(DruItemType::Zone)) == "Zone");
    CHECK(std::string(dru_item_type_name(DruItemType::Hole)) == "Hole");
    CHECK(std::string(dru_item_type_name(DruItemType::NPTH)) == "NPTH");
    CHECK(std::string(dru_item_type_name(DruItemType::PTH)) == "PTH");
    CHECK(std::string(dru_item_type_name(DruItemType::BoardEdge)) == "BoardEdge");
    CHECK(std::string(dru_item_type_name(DruItemType::Any)) == "Any");

    CHECK(std::string(rule_source_kind_name(RuleSourceKind::Default)) == "default");
    CHECK(std::string(rule_source_kind_name(RuleSourceKind::BoardMinimum)) == "board_minimum");
    CHECK(std::string(rule_source_kind_name(RuleSourceKind::NetClass)) == "net_class");
    CHECK(std::string(rule_source_kind_name(RuleSourceKind::LayerConstraint)) == "layer_constraint");
    CHECK(std::string(rule_source_kind_name(RuleSourceKind::CustomDruRule)) == "custom_dru_rule");
    CHECK(std::string(rule_source_kind_name(RuleSourceKind::FootprintOverride)) == "footprint_override");
    CHECK(std::string(rule_source_kind_name(RuleSourceKind::PadOverride)) == "pad_override");
    CHECK(std::string(rule_source_kind_name(RuleSourceKind::KeepAwayHard)) == "keep_away_hard");
    CHECK(std::string(rule_source_kind_name(RuleSourceKind::FabFloorEscalation)) == "fab_floor_escalation");

    CHECK(std::string(fab_tier_name(FabTier::None)) == "none");
    CHECK(std::string(fab_tier_name(FabTier::Standard)) == "standard");
    CHECK(std::string(fab_tier_name(FabTier::Advanced)) == "advanced");
    CHECK(std::string(fab_tier_name(FabTier::Hdi)) == "hdi");
    CHECK(std::string(fab_tier_name(FabTier::Custom)) == "custom");
    CHECK(fab_tier_preset(FabTier::Standard).min_track_width_um == Approx(127.0));
    CHECK(fab_tier_preset(FabTier::Hdi).min_track_width_um == Approx(75.0));
    CHECK(fab_tier_preset(FabTier::Custom).min_track_width_um == Approx(0.0));

    CHECK(std::string(escalation_step_name(EscalationStep::None)) == "none");
    CHECK(std::string(escalation_step_name(EscalationStep::LocalFineGrid)) == "local_fine_grid");
    CHECK(std::string(escalation_step_name(EscalationStep::TaperedNeckDown)) == "tapered_neck_down");
    CHECK(std::string(escalation_step_name(EscalationStep::FabFloorStepDown)) == "fab_floor_step_down");

    KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    KiCadDesignRules rules = make_test_rules();

    KiCadLayerConstraint lc;
    lc.name = "inner_rule";
    lc.layer_pattern = "In2.Cu";
    lc.net_class_pattern = "Default";
    lc.min_width_um = 160.0;
    lc.opt_width_um = 180.0;
    lc.min_clearance_um = 170.0;
    rules.layer_constraints.push_back(lc);

    DruEngineConfig cfg;
    cfg.raw_dru_text = R"DRU(
        (version 1)
        (rule "same_class_and_layer"
            (priority 2)
            (condition "(A.NetClass == B.NetClass && A.Layer == B.Layer) && ('ANALOG' == A.NetClass)")
            (constraint clearance (min 0.24))
        )
        (rule "or_neq_footprint"
            (priority 3)
            (condition "(A.Reference == 'U1' && A.Reference == B.Reference && A.Type == B.Type) || (A.NetClass == 'ANALOG' && A.NetName != 'NO_SUCH')")
            (constraint clearance (min 0.21mm))
        )
        (rule "has_netclass_and_layer"
            (priority 12)
            (condition "A.hasNetclass('HV') && A.existsOnLayer('F.Cu') && A.Layer == 'F.Cu' && !false && ('x' == 'x')")
            (constraint clearance (min 0.72mm))
        )
        (rule "within_area_hole"
            (priority 15)
            (condition "A.withinArea('BGA_AREA') && (B.Type == 'NPTH' || B.Type == 'Hole')")
            (constraint hole_clearance (min 0.42mm))
        )
        (rule "global_h2h"
            (priority 5)
            (condition "true")
            (constraint hole_to_hole (min 0.33mm))
        )
        (rule "single_diffpair"
            (priority 14)
            (condition "A.inDiffPair('USB*') && A.NetName != B.NetName")
            (constraint track_width (min 0.16mm))
        )
        (rule "via_disallow_all_in_area"
            (priority 20)
            (condition "B.insideArea('BGA_AREA')")
            (constraint annular_width (min 0.09mm))
            (constraint via_span "F.Cu" "In1.Cu")
            (constraint disallow buried_via through_via all)
        )
    )DRU";

    DruRule extra_r;
    extra_r.name = "extra_rule_via_config";
    extra_r.priority = 11;
    extra_r.condition = "A.Reference == 'U1' && B.Reference == 'U1'";
    DruConstraint extra_clearance;
    extra_clearance.kind = "clearance";
    extra_clearance.min_um = 310.0;
    extra_r.constraints.push_back(extra_clearance);
    cfg.extra_rules.push_back(extra_r);

    cfg.extra_pad_overrides.push_back({"U1", "4", "", 410.0, std::nullopt});

    SolderMaskOpening custom_mo;
    custom_mo.name = "custom_exempt_mask";
    custom_mo.mask_layer = "F.Mask";
    custom_mo.shape = Shape::rect(85000, 85000, 90000, 90000);
    custom_mo.mask_clearance_um = 60.0;
    custom_mo.allowed_net_name = "SIG_A";
    cfg.extra_mask_openings.push_back(custom_mo);

    DruRuleEngine eng_tmp = DruRuleEngine::compile(pcb, rules, cfg);
    DruRuleEngine eng_moved(std::move(eng_tmp));
    DruRuleEngine eng;
    eng = std::move(eng_moved);
    REQUIRE(eng.ok());

    const int fcu = eng.layer_index("F.Cu");
    const int in2 = eng.layer_index("In2.Cu");
    const int n_a = eng.net_index("SIG_A");
    const int n_hv = eng.net_index("HV_RAIL");
    const int n_rf = eng.net_index("RF_50");
    const int n_an = eng.net_index("ANALOG_IN");

    CHECK(eng.layer_name(fcu) == "F.Cu");
    CHECK(eng.layer_name(-1).empty());
    CHECK(eng.net_name(n_a) == "SIG_A");
    CHECK(eng.net_name(-1).empty());
    CHECK(eng.net_classes_for(-1).empty());

    CHECK(eng.query_track_width(track_width(n_a, in2)).effective_um == Approx(180.0));
    CHECK(eng.query_track_width(track_width(n_a, in2)).source_kind == RuleSourceKind::LayerConstraint);

    CHECK(eng.query_clearance(track_pair(n_hv, n_a, fcu)).effective_um == Approx(720.0));
    CHECK(eng.query_clearance(track_pair(n_an, n_an, fcu)).effective_um == Approx(210.0));

    // extra_pad_overrides on U1.4 (pad-u1-4 = 410 um) stays ahead of custom rules!
    {
        ClearanceQuery q;
        q.net_a = n_rf;
        q.net_b = n_rf;
        q.layer_idx = fcu;
        q.type_a = DruItemType::Pad;
        q.pad_uuid_a = "pad-u1-4";
        CHECK(eng.query_clearance(q).effective_um == Approx(410.0));
    }

    CHECK(eng.query_hole_clearance(n_a, fcu, Vec2{105000, 105000}, DruItemType::NPTH).effective_um == Approx(420.0));
    CHECK(eng.query_hole_to_hole(fcu).effective_um == Approx(330.0));

    auto via_bga = eng.query_via_rules(n_a, fcu, in2, Vec2{105000, 105000});
    CHECK(via_bga.annular_width.effective_um == Approx(90.0));
    CHECK_FALSE(via_bga.allow_through);
    CHECK_FALSE(via_bga.allow_blind);
    CHECK_FALSE(via_bga.allow_buried);
    CHECK_FALSE(via_bga.allow_micro);

    CHECK(eng.check_solder_mask_clearance({86000, 86000}, {89000, 89000}, 100.0, fcu, n_a).clear);
    CHECK_FALSE(eng.check_solder_mask_clearance({86000, 86000}, {89000, 89000}, 100.0, fcu, n_rf).clear);

    CHECK(eng.segment_intersects_rule_area({95000, 110000}, {125000, 110000}, "BGA_AREA", fcu));
    CHECK(eng.rule_areas_containing_point({-50000, -50000}, fcu).empty());
    CHECK(eng.rule_areas_intersecting_segment({-50000, -50000}, {-40000, -40000}, fcu).empty());
    CHECK_FALSE(eng.point_in_rule_area({0, 0}, "NO_SUCH", fcu));
    CHECK_FALSE(eng.segment_inside_rule_area({0, 0}, {1000, 0}, "NO_SUCH", fcu));
    CHECK_FALSE(eng.segment_intersects_rule_area({0, 0}, {1000, 0}, "NO_SUCH", fcu));

    // Synthetic in-memory KiCadPcb without root + fallback defaults + convert_kicad_dru_rules
    KiCadPcb synth;
    synth.nets = {{1, "N1"}};
    KiCadZone sz;
    sz.name = "SYNTH_KO";
    sz.is_keepout = true;
    sz.outline_um = {{0, 0}, {5000, 0}, {5000, 5000}, {0, 5000}};
    synth.zones.push_back(sz);

    KiCadDesignRules srules;
    KiCadDruRule kdr;
    kdr.name = "from_kicad_rules";
    kdr.condition = "A.NetName == 'N1'";
    kdr.constraints.push_back({"clearance", 215.0, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt});
    srules.custom_rules.push_back(kdr);

    DruEngineConfig scfg;
    scfg.default_track_width_um = 180.0;
    scfg.default_clearance_um = 160.0;
    scfg.default_hole_clearance_um = 220.0;
    scfg.default_hole_to_hole_um = 280.0;
    RuleAreaSpec net_ko;
    net_ko.name = "NET_KO";
    net_ko.is_keepout = true;
    net_ko.keepout.disallow_vias = true;
    net_ko.keepout.disallow_copperpour = true;
    net_ko.keepout.disallow_footprints = true;
    net_ko.net_filter = "N1";
    net_ko.outline_um = {{10000, 0}, {15000, 0}, {15000, 5000}, {10000, 5000}};
    scfg.extra_rule_areas.push_back(net_ko);
    scfg.net_layer_restrictions.push_back({NetLayerRestriction::Target::Net, "UNMATCHED_*", {"F.Cu"}});

    auto seng = DruRuleEngine::compile(synth, srules, scfg);
    REQUIRE(seng.ok());
    CHECK(seng.num_layers() == 2);
    CHECK(seng.query_track_width(track_width(0, 0)).effective_um == Approx(180.0));
    CHECK(seng.query_clearance(track_pair(0, 0, 0)).effective_um == Approx(215.0));
    CHECK(seng.query_hole_clearance(0, 0).effective_um == Approx(220.0));
    CHECK(seng.query_hole_to_hole(0).effective_um == Approx(280.0));
    CHECK(seng.is_segment_blocked_by_keepout({12000, 2000}, {13000, 2000}, 50, 50, 0, KeepoutQueryKind::Via, 0));
    CHECK(seng.is_segment_blocked_by_keepout({12000, 2000}, {13000, 2000}, 50, 50, 0, KeepoutQueryKind::CopperPour, 0));
    CHECK(seng.is_segment_blocked_by_keepout({12000, 2000}, {13000, 2000}, 50, 50, 0, KeepoutQueryKind::Footprint, 0));
    CHECK(seng.is_segment_blocked_by_keepout({12000, 2000}, {13000, 2000}, 50, 50, 0, KeepoutQueryKind::Any, 0));
    CHECK_FALSE(seng.warnings().empty());
}

TEST_CASE("Footprint rotations, Kelvin errors/vias, and all escalation refusal branches", "[dru_rules]") {
    const std::string rot_pcb_text = R"PCB(
(kicad_pcb
    (version 20241229)
    (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (37 "F.Mask" user) (36 "B.Mask" user))
    (net 0 "")
    (net 1 "KNET")
    (footprint "T:FP90" (layer "F.Cu") (at 10 10 90) (tstamp "fp-90")
        (fp_text reference "R1" (at 0 0) (layer "F.SilkS"))
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "KNET") (tstamp "p-r1-1"))
        (fp_poly (pts (xy 0 0) (xy 2 0) (xy 2 2)) (fill solid) (layer "F.Mask"))
    )
    (footprint "T:FP180" (layer "F.Cu") (at 20 10 180) (uuid "fp-180")
        (property "Reference" "R2")
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "B.Cu") (net 1 "KNET") (uuid "p-r2-1"))
        (fp_poly (pts (xy 0 0) (xy 1 0) (xy 1 1)) (fill solid) (layer "F.Mask"))
    )
    (footprint "T:FP270" (layer "F.Cu") (at 30 10 270) (uuid "fp-270")
        (property "Reference" "R3")
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "KNET") (uuid "p-r3-1"))
        (fp_poly (pts (xy 0 0) (xy 1 0) (xy 1 1)) (fill solid) (layer "F.Mask"))
    )
    (footprint "T:FP45" (layer "F.Cu") (at 40 10 45) (uuid "fp-45")
        (property "Reference" "R4")
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (uuid "p-r4-netless"))
        (fp_poly (pts (xy 0 0) (xy 1 0) (xy 1 1)) (fill solid) (layer "F.Mask"))
    )
    (gr_rect (start 60 60) (end 65 65) (fill solid) (layer "B.Mask") (uuid "gr-m-rect"))
    (gr_circle (center 70 70) (end 72 70) (fill solid) (layer "B.Mask") (uuid "gr-m-circ"))
    (segment (start 10 10) (end 15 10) (width 0.3) (layer "F.Cu") (net 1) (uuid "s1"))
    (via (at 15 10) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1) (uuid "v1"))
    (segment (start 15 10) (end 20 10) (width 0.3) (layer "B.Cu") (net 1) (uuid "s2"))
    (segment (start 30 10) (end 32 10) (width 0.3) (layer "F.Cu") (net 1) (uuid "s3-isolated"))
)
)PCB";
    KiCadPcb pcb = read_kicad_pcb(rot_pcb_text);
    KiCadDesignRules rules = make_test_rules();

    DruEngineConfig cfg;
    cfg.extra_kelvin_groups.push_back({"sense:R1.1", "kg-1", {"fp-180"}, {{"R3", "1"}}});
    cfg.extra_kelvin_groups.push_back({"bad_group", "kg-2", {}, {}});
    cfg.extra_kelvin_groups.push_back({"sense:NO_SUCH.1", "kg-3", {}, {}});
    cfg.extra_kelvin_groups.push_back({"sense:R4.1", "kg-4", {}, {}});

    auto eng = DruRuleEngine::compile(pcb, rules, cfg);
    CHECK_FALSE(eng.ok());
    CHECK(eng.errors().size() == 3);
    CHECK(eng.solder_mask_opening_count() == 6);
    REQUIRE(eng.kelvin_sense_rules().size() == 1);

    auto audit = eng.verify_kelvin_routing(pcb, eng.kelvin_sense_rules()[0]);
    CHECK_FALSE(audit.valid);
    CHECK_THAT(audit.violations[0], ContainsSubstring("does not connect to star pad"));

    KelvinSenseRule ghost = eng.kelvin_sense_rules()[0];
    ghost.star_footprint_ref = "MISSING";
    CHECK_FALSE(eng.verify_kelvin_routing(pcb, ghost).valid);

    {
        auto strict_e = DruRuleEngine::compile(pcb, rules);
        EscalationRequest r_fg;
        r_fg.net_name = "KNET";
        r_fg.needs_fine_grid = true;
        CHECK_FALSE(strict_e.evaluate_escalation(r_fg).accepted);
    }
    {
        DruEngineConfig ecfg;
        ecfg.escalation.mode = EscalationMode::Disclosed;
        ecfg.escalation.fab_tier = FabTier::None;
        ecfg.escalation.max_step = EscalationStep::None;
        auto e0 = DruRuleEngine::compile(pcb, rules, ecfg);
        EscalationRequest r_fg{"KNET", -1, {}, {}, {}, {}, true, false, {}, {}, {}};
        CHECK_FALSE(e0.evaluate_escalation(r_fg).accepted);
        EscalationRequest r_ok{"KNET", -1, {}, {}, {}, {}, false, false, {}, {}, {}};
        CHECK(e0.evaluate_escalation(r_ok).accepted);
        EscalationRequest r_nd{"KNET", -1, 150.0, {}, {}, {}, false, true, {}, {}, {}};
        CHECK_FALSE(e0.evaluate_escalation(r_nd).accepted);
        EscalationRequest r_fab{"KNET", -1, 150.0, 150.0, {}, {}, false, false, {}, {}, {}};
        CHECK_FALSE(e0.evaluate_escalation(r_fab).accepted);

        ecfg.escalation.max_step = EscalationStep::FabFloorStepDown;
        auto e_no_floor = DruRuleEngine::compile(pcb, rules, ecfg);
        CHECK_FALSE(e_no_floor.evaluate_escalation(r_fab).accepted);

        ecfg.escalation.fab_tier = FabTier::Custom;
        ecfg.escalation.neckdown_width_um = 150.0;
        ecfg.escalation.overrides.min_track_width_um = 100.0;
        ecfg.escalation.overrides.min_clearance_um = 110.0;
        ecfg.escalation.overrides.min_via_diameter_um = 320.0;
        ecfg.escalation.overrides.min_via_drill_um = 160.0;
        ecfg.escalation.overrides.min_hole_clearance_um = 210.0;
        auto e_cust = DruRuleEngine::compile(pcb, rules, ecfg);
        CHECK_FALSE(e_cust.evaluate_escalation({"KNET", -1, 120.0, {}, {}, {}, false, true, {}, {}, {}}).accepted);
        CHECK_FALSE(e_cust.evaluate_escalation({"KNET", -1, 120.0, 80.0, {}, {}, false, false, {}, {}, {}}).accepted);
        CHECK_FALSE(e_cust.evaluate_escalation({"KNET", -1, 120.0, 120.0, 250.0, {}, false, false, {}, {}, {}}).accepted);
        CHECK_FALSE(e_cust.evaluate_escalation({"KNET", -1, 120.0, 120.0, 350.0, 100.0, false, false, {}, {}, {}}).accepted);
        CHECK_FALSE(e_cust.evaluate_escalation({"KNET", -1, -5.0, {}, {}, {}, false, false, {}, {}, {}}).accepted);
        CHECK_FALSE(e_cust.evaluate_escalation({"KNET", -1, std::numeric_limits<double>::quiet_NaN(), {}, {}, {}, false, false, {}, {}, {}}).accepted);

        EscalationRequest r_esc;
        r_esc.net_name = std::string("NET\"\\/\b\f\n\r\t\x01");
        auto rep_json = e_cust.build_escalation_report({r_esc}).to_json();
        CHECK_THAT(rep_json, ContainsSubstring("\\\"\\\\"));
        CHECK_THAT(rep_json, ContainsSubstring("\\u0001"));
    }
}

// ===========================================================================
// Dedicated regression tests for all 25 PR #214 Copilot review findings
// ===========================================================================

TEST_CASE("Review regressions: tokenizer lone operators, unknown terms, !insideArea, and independent A/B areas",
          "[dru_rules]") {
    KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    KiCadDesignRules rules = make_test_rules();

    // Thread 2 & Thread 11: lone '=', '&', '|', unterminated string, and misspelled terms
    // must NEVER hang and must emit explicit compile-time errors naming rule and condition!
    {
        DruEngineConfig bad;
        bad.raw_dru_text = R"DRU(
            (version 1)
            (rule "lone_eq" (condition "A.NetName = 'SIG_A'") (constraint clearance (min 0.5mm)))
            (rule "lone_amp" (condition "A.NetName == 'SIG_A' & B.NetName == 'SIG_B'") (constraint clearance (min 0.5mm)))
            (rule "lone_pipe" (condition "A.NetName == 'SIG_A' | B.NetName == 'SIG_B'") (constraint clearance (min 0.5mm)))
            (rule "bad_term" (condition "A.NetClas == 'HV'") (constraint clearance (min 0.5mm)))
            (rule "bad_fn" (condition "A.noSuchFunc('X')") (constraint clearance (min 0.5mm)))
        )DRU";
        auto eng = DruRuleEngine::compile(pcb, rules, bad);
        CHECK_FALSE(eng.ok());
        REQUIRE(eng.errors().size() >= 5);
        std::string all_errs;
        for (const auto& e : eng.errors()) all_errs += e + "\n";
        CHECK_THAT(all_errs, ContainsSubstring("lone_eq"));
        CHECK_THAT(all_errs, ContainsSubstring("lone_amp"));
        CHECK_THAT(all_errs, ContainsSubstring("lone_pipe"));
        CHECK_THAT(all_errs, ContainsSubstring("bad_term"));
        CHECK_THAT(all_errs, ContainsSubstring("bad_fn"));
    }

    // Thread 1 & Thread 5: independent A/B geometries across area boundary + !A.insideArea() + || branch
    {
        DruEngineConfig cfg;
        cfg.raw_dru_text = R"DRU(
            (version 1)
            (rule "boundary_cross"
                (priority 20)
                (condition "A.insideArea('BGA_AREA') && !B.insideArea('BGA_AREA')")
                (constraint clearance (min 0.44mm))
                (constraint hole_to_hole (min 0.45mm))
            )
            (rule "outside_bga_width"
                (priority 10)
                (condition "A.NetName == 'SIG_A' && !A.insideArea('BGA_AREA')")
                (constraint track_width (min 0.32mm))
            )
            (rule "or_area_or_hv"
                (priority 15)
                (condition "A.insideArea('BGA_AREA') || A.NetClass == 'HV'")
                (constraint track_width (min 0.48mm))
            )
        )DRU";
        auto eng = DruRuleEngine::compile(pcb, rules, cfg);
        REQUIRE(eng.ok());
        const int fcu = eng.layer_index("F.Cu");
        const int n_a = eng.net_index("SIG_A");
        const int n_b = eng.net_index("SIG_B");
        const int n_hv = eng.net_index("HV_RAIL");

        // Thread 1: A inside BGA_AREA (105,105 mm), B outside (10,10 mm) -> matches boundary_cross (440 um)!
        ClearanceQuery q_cross;
        q_cross.net_a = n_a;
        q_cross.net_b = n_b;
        q_cross.layer_idx = fcu;
        q_cross.point_um = Vec2{105000.0, 105000.0};
        q_cross.point_b_um = Vec2{10000.0, 10000.0};
        CHECK(eng.query_clearance(q_cross).effective_um == Approx(440.0));
        // Swapped order (A outside, B inside) ALSO matches symmetrically!
        std::swap(q_cross.point_um, q_cross.point_b_um);
        CHECK(eng.query_clearance(q_cross).effective_um == Approx(440.0));
        // Both inside -> does NOT match boundary_cross!
        q_cross.point_um = Vec2{105000.0, 105000.0};
        q_cross.point_b_um = Vec2{106000.0, 106000.0};
        CHECK(eng.query_clearance(q_cross).effective_um == Approx(200.0));

        // Thread 1 hole_to_hole with independent hole_a (inside) & hole_b (outside)
        auto h2h = eng.check_hole_to_hole_spacing({119900, 110000}, 200.0, {120400, 110000}, 200.0, fcu);
        CHECK(h2h.required_um == Approx(450.0));
        CHECK_FALSE(h2h.clear);

        // Thread 5: !A.insideArea('BGA_AREA') matches SIG_A outside BGA_AREA (320 um), not inside (480 um via or_area_or_hv)
        CHECK(eng.query_track_width({n_a, fcu, DruItemType::Track, Vec2{10000.0, 10000.0}, {}}).effective_um == Approx(320.0));
        // Thread 5: OR rule matches HV_RAIL outside BGA_AREA AND even when no geometry is provided!
        CHECK(eng.query_track_width({n_hv, fcu, DruItemType::Track, Vec2{10000.0, 10000.0}, {}}).effective_um == Approx(480.0));
        CHECK(eng.query_track_width({n_hv, fcu, DruItemType::Track, std::nullopt, std::nullopt}).effective_um == Approx(480.0));
    }
}

TEST_CASE("Review regressions: via span existsOnLayer, max-only via bounds, priority via_span, board minimums",
          "[dru_rules]") {
    KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    KiCadDesignRules rules = make_test_rules();
    rules.board_rules.min_track_width_um = 120.0;
    rules.board_rules.min_clearance_um = 150.0;
    rules.board_rules.min_via_diameter_um = 350.0;
    rules.board_rules.min_via_drill_um = 150.0;

    DruEngineConfig cfg;
    cfg.raw_dru_text = R"DRU(
        (version 1)
        (rule "in1_via_restriction"
            (priority 20)
            (layer "In1.Cu")
            (condition "A.existsOnLayer('In1.Cu')")
            (constraint via_diameter (max 0.50mm))
            (constraint via_drill (max 0.25mm))
            (constraint via_span (layers "F.Cu" "In1.Cu"))
        )
        (rule "low_prio_via_span"
            (priority 5)
            (condition "true")
            (constraint via_span (layers "F.Cu" "B.Cu"))
        )
        (rule "below_board_min_width"
            (priority 10)
            (condition "A.NetName == 'SIG_A'")
            (constraint track_width (min 0.08mm) (max 0.10mm))
        )
    )DRU";

    auto eng = DruRuleEngine::compile(pcb, rules, cfg);
    REQUIRE(eng.ok());
    const int fcu = eng.layer_index("F.Cu");
    const int in1 = eng.layer_index("In1.Cu");
    const int bcu = eng.layer_index("B.Cu");
    const int n_a = eng.net_index("SIG_A");

    // Thread 4, 17, 18: through-via F.Cu->B.Cu spans In1.Cu -> matches in1_via_restriction:
    //  * max-only diameter clamps 600 -> 500 um, max-only drill clamps 300 -> 250 um
    //  * high-priority via_span (F.Cu..In1.Cu) does NOT union with low_prio_via_span (F.Cu..B.Cu)!
    auto vr = eng.query_via_rules(n_a, fcu, bcu);
    CHECK(vr.diameter.effective_um == Approx(500.0));
    CHECK(vr.drill.effective_um == Approx(250.0));
    REQUIRE(vr.allowed_spans.size() == 1);
    CHECK(vr.allowed_spans[0].first == (1ULL << fcu));
    CHECK(vr.allowed_spans[0].second == (1ULL << in1));

    // Thread 15: custom rule below board minimum (80-100 um vs 120 um board min) is clamped to 120 um and flags conflict!
    auto wr = eng.query_track_width(track_width(n_a, fcu));
    CHECK(wr.effective_um == Approx(120.0));
    CHECK(wr.conflict);
    CHECK_THAT(wr.conflict_reason, ContainsSubstring("below board minimum"));
}

TEST_CASE("Review regressions: stroked/hollow mask graphics, lines/arcs, allow_soldermask_bridges, sole exposed net, oval drills",
          "[dru_rules]") {
    const std::string pcb_txt = R"PCB(
(kicad_pcb
    (version 20260206)
    (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (37 "F.Mask" user) (36 "B.Mask" user))
    (setup
        (pad_to_mask_clearance 0.25)
        (solder_mask_to_copper_clearance 0.0)
    )
    (net 0 "")
    (net 1 "GND")
    (net 2 "SIG1")
    # Thread 7: unfilled F.Mask circle r=1mm at (10,10) with 0.2mm stroke -> annulus [0.9..1.1] mm
    (gr_circle (center 10 10) (end 11 10) (stroke (width 0.2)) (fill none) (layer "F.Mask") (uuid "c-ring"))
    # Thread 7: unfilled F.Mask rect [20..24]x[10..14] with 0.2mm stroke -> hollow interior clear
    (gr_rect (start 20 10) (end 24 14) (stroke (width 0.2)) (fill none) (layer "F.Mask") (uuid "r-hollow"))
    # Thread 9: F.Mask line and arc strokes
    (gr_line (start 30 10) (end 35 10) (stroke (width 0.4)) (layer "F.Mask") (uuid "l-mask"))
    (gr_arc (start 40 10) (mid 42 8) (end 44 10) (stroke (width 0.4)) (layer "F.Mask") (uuid "a-mask"))
    # Thread 10: footprint with allow_soldermask_bridges skips indexing its mask openings
    (footprint "T:Jumper" (layer "F.Cu") (at 50 10) (attr smd allow_soldermask_bridges) (uuid "fp-jmp")
        (property "Reference" "JP1")
        (fp_rect (start -2 -2) (end 2 2) (fill solid) (layer "F.Mask"))
    )
    # Thread 19: footprint with GND pad exposed by a solid F.Mask opening -> GND allowed, SIG1 blocked!
    (footprint "T:GndPad" (layer "F.Cu") (at 60 10) (uuid "fp-gnd")
        (property "Reference" "TP1")
        (pad "1" smd rect (at 0 0) (size 2 2) (layers "F.Cu") (net 1 "GND") (uuid "pad-tp1"))
        (fp_rect (start -1 -1) (end 1 1) (fill solid) (layer "F.Mask"))
    )
    # Thread 21: netless oval slot drill 0.55 x 0.85 mm (vertical, extends +-0.425 mm in Y!)
    (footprint "T:Slot" (layer "F.Cu") (at 70 10) (uuid "fp-slot")
        (property "Reference" "S1")
        (pad "" np_thru_hole oval (at 0 0) (size 0.55 0.85) (drill oval 0.55 0.85) (layers "*.Cu") (uuid "pad-slot"))
    )
)
)PCB";
    KiCadPcb pcb = read_kicad_pcb(pcb_txt);
    KiCadDesignRules rules;
    rules.board_rules.min_hole_clearance_um = 200.0;

    auto eng = DruRuleEngine::compile(pcb, rules);
    REQUIRE(eng.ok());
    const int fcu = eng.layer_index("F.Cu");
    const int n_gnd = eng.net_index("GND");
    const int n_sig = eng.net_index("SIG1");

    // Thread 8: pad_to_mask_clearance (0.25 mm) did NOT leak into mask_clearance_um (0.0 mm)!
    // Thread 7: hollow center of unfilled circle at (10, 10) mm passes; outer stroke at 11.05 mm fails!
    CHECK(eng.check_solder_mask_clearance({9900, 10000}, {10100, 10000}, 100.0, fcu, n_sig).clear);
    CHECK_FALSE(eng.check_solder_mask_clearance({11150, 9500}, {11150, 10500}, 100.0, fcu, n_sig).clear);

    // Thread 7: hollow interior of unfilled rect [20..24]x[10..14] passes; edge at x=20 fails!
    CHECK(eng.check_solder_mask_clearance({21500, 12000}, {22500, 12000}, 100.0, fcu, n_sig).clear);
    CHECK_FALSE(eng.check_solder_mask_clearance({20050, 11000}, {20050, 13000}, 100.0, fcu, n_sig).clear);

    // Thread 9: F.Mask line at y=10 (half_sw=200 um) & arc peak at (42,8) block crossing tracks!
    CHECK_FALSE(eng.check_solder_mask_clearance({32000, 9800}, {32000, 10200}, 100.0, fcu, n_sig).clear);
    CHECK_FALSE(eng.check_solder_mask_clearance({42000, 7500}, {42000, 8500}, 100.0, fcu, n_sig).clear);

    // Thread 10: JP1 has allow_soldermask_bridges -> its mask rect at (50, 10) does NOT block!
    CHECK(eng.check_solder_mask_clearance({49000, 10000}, {51000, 10000}, 100.0, fcu, n_sig).clear);

    // Thread 19: TP1's F.Mask opening exposes only GND -> GND passes, SIG1 is blocked!
    CHECK(eng.check_solder_mask_clearance({59500, 10000}, {60500, 10000}, 100.0, fcu, n_gnd).clear);
    CHECK_FALSE(eng.check_solder_mask_clearance({59500, 10000}, {60500, 10000}, 100.0, fcu, n_sig).clear);

    // Thread 21: oval slot 0.55 x 0.85 mm at (70, 10) extends to y = 10.425 mm!
    // Track at y = 10.60 mm (hw = 0.05 mm) has gap 125 um < 200 um hole_clearance (would wrongly pass
    // as a 0.55 mm circle with radius 0.275 mm -> gap 275 um!).
    REQUIRE(eng.netless_pad_obstacles().size() == 1);
    CHECK(eng.netless_pad_obstacles()[0].drill_is_oval);
    CHECK_FALSE(eng.check_netless_pad_and_hole_clearance({69000, 10600}, {71000, 10600}, 50.0, fcu, n_sig).clear);
    CHECK(eng.check_netless_pad_and_hole_clearance({69000, 10700}, {71000, 10700}, 50.0, fcu, n_sig).clear);
}

TEST_CASE("Review regressions: Kelvin empty group, multi-group per net, copper-width overlap, and escalation bounds",
          "[dru_rules]") {
    // Thread 12, 13, 22:
    //  * Two Kelvin groups on same net PWR: star R1.1 (sense U1.1) and star R2.1 (sense U2.1)
    //  * Plus an empty Kelvin group (zero sense pads) rejected during compile!
    //  * Plus parallel copper overlap: 0.8 mm power track at y=10 and 0.2 mm sense track at y=10.3
    //    (centerlines 0.3 mm apart, half-widths 0.4 + 0.1 = 0.5 mm -> physical copper overlap!)
    const std::string kpcb_txt = R"PCB(
(kicad_pcb
    (version 20260206)
    (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
    (net 0 "")
    (net 1 "PWR")
    (footprint "T:S1" (layer "F.Cu") (at 30 10) (uuid "f1") (property "Reference" "R1")
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "PWR") (uuid "p-star1")))
    (footprint "T:S2" (layer "F.Cu") (at 60 10) (uuid "f2") (property "Reference" "R2")
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "PWR") (uuid "p-star2")))
    (footprint "T:Pwr" (layer "F.Cu") (at 10 10) (uuid "f3") (property "Reference" "J1")
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "PWR") (uuid "p-pwr")))
    (footprint "T:U1" (layer "F.Cu") (at 15 10.3) (uuid "f4") (property "Reference" "U1")
        (pad "1" smd rect (at 0 0) (size 0.4 0.4) (layers "F.Cu") (net 1 "PWR") (uuid "p-sns1")))
    (footprint "T:U2" (layer "F.Cu") (at 60 20) (uuid "f5") (property "Reference" "U2")
        (pad "1" smd rect (at 0 0) (size 0.4 0.4) (layers "F.Cu") (net 1 "PWR") (uuid "p-sns2")))
    (group "sense:R1.1" (uuid "g1") (members "p-star1" "p-sns1"))
    (group "sense:R2.1" (uuid "g2") (members "p-star2" "p-sns2"))
    (group "sense:R2.1" (uuid "g-empty") (members "p-star2"))
    (segment (start 10 10) (end 30 10) (width 0.8) (layer "F.Cu") (net 1) (uuid "spwr"))
    (segment (start 15 10.3) (end 30 10.3) (width 0.2) (layer "F.Cu") (net 1) (uuid "ssns1-overlap"))
    (segment (start 60 20) (end 60 10) (width 0.2) (layer "F.Cu") (net 1) (uuid "ssns2-clean"))
)
)PCB";
    KiCadPcb kpcb = read_kicad_pcb(kpcb_txt);
    auto keng = DruRuleEngine::compile(kpcb, KiCadDesignRules{});
    // Thread 12: empty group g-empty rejected!
    CHECK_FALSE(keng.ok());
    REQUIRE(keng.errors().size() == 1);
    CHECK_THAT(keng.errors()[0], ContainsSubstring("zero valid sense pads"));

    // Thread 13: BOTH valid Kelvin groups on PWR retained, and sense_pad_uuid selects the exact star!
    const int n_pwr = keng.net_index("PWR");
    const int fcu = keng.layer_index("F.Cu");
    REQUIRE(keng.find_kelvin_rules_for_net(n_pwr).size() == 2);
    CHECK(keng.check_kelvin_join(n_pwr, {30000, 10000}, fcu, "p-sns1").verdict ==
          KelvinJoinVerdict::AcceptedAtStarPad);
    CHECK(keng.check_kelvin_join(n_pwr, {60000, 10000}, fcu, "p-sns1").verdict ==
          KelvinJoinVerdict::RejectedNonStarJoin);
    CHECK(keng.check_kelvin_join(n_pwr, {60000, 10000}, fcu, "p-sns2").verdict ==
          KelvinJoinVerdict::AcceptedAtStarPad);

    // Thread 22: physical copper overlap between 0.8 mm spwr and 0.2 mm ssns1-overlap (0.3 mm apart) is CAUGHT!
    auto bad_audit = keng.verify_kelvin_routing(kpcb, keng.kelvin_sense_rules()[0]);
    CHECK_FALSE(bad_audit.valid);
    CHECK_THAT(bad_audit.violations[0], ContainsSubstring("shorts to power branch outside star pad"));
    // Clean branch for R2.1 passes!
    auto ok_audit = keng.verify_kelvin_routing(kpcb, keng.kelvin_sense_rules()[1]);
    CHECK(ok_audit.valid);

    // Thread 14, 23, 24, 25: NaN policy overrides, conservative area bound, via annular check, zero neckdown floor
    KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    KiCadDesignRules rules = make_test_rules();
    rules.board_rules.min_via_annular_width_um = 100.0;

    // Thread 14: NaN override rejected at compile time!
    {
        DruEngineConfig bad_pol;
        bad_pol.escalation.mode = EscalationMode::Disclosed;
        bad_pol.escalation.fab_tier = FabTier::Custom;
        bad_pol.escalation.overrides.min_track_width_um = std::numeric_limits<double>::quiet_NaN();
        bad_pol.escalation.neckdown_width_um = -10.0;
        auto e = DruRuleEngine::compile(pcb, rules, bad_pol);
        CHECK_FALSE(e.ok());
        CHECK(e.errors().size() == 2);
    }

    // Thread 23: area-scoped 400 um width requirement inside BGA_AREA -> strict mode without location
    // uses conservative bound (refuses 250 um!), while explicit outside location accepts 250 um!
    {
        DruEngineConfig cfg;
        cfg.raw_dru_text = R"DRU(
            (version 1)
            (rule "bga_wide_pwr"
                (priority 10)
                (condition "A.insideArea('BGA_AREA')")
                (constraint track_width (min 0.40mm))
            )
        )DRU";
        auto e = DruRuleEngine::compile(pcb, rules, cfg);
        REQUIRE(e.ok());
        EscalationRequest no_loc;
        no_loc.net_name = "SIG_A";
        no_loc.requested_width_um = 250.0;
        CHECK_FALSE(e.evaluate_escalation(no_loc).accepted);

        EscalationRequest out_loc = no_loc;
        out_loc.point_um = Vec2{10000.0, 10000.0};
        CHECK(e.evaluate_escalation(out_loc).accepted);
    }

    // Thread 24: via diameter 300 um with 300 um drill -> annular width 0 < 100 um -> REFUSED!
    {
        DruEngineConfig cfg;
        cfg.escalation.mode = EscalationMode::Disclosed;
        cfg.escalation.fab_tier = FabTier::Advanced;
        cfg.escalation.max_step = EscalationStep::FabFloorStepDown;
        auto e = DruRuleEngine::compile(pcb, rules, cfg);
        REQUIRE(e.ok());
        EscalationRequest bad_via;
        bad_via.net_name = "SIG_A";
        bad_via.requested_via_diameter_um = 300.0;  // drill remains 300 um -> 0 um annular!
        auto res = e.evaluate_escalation(bad_via);
        CHECK_FALSE(res.accepted);
        CHECK_THAT(res.reason, ContainsSubstring("annular width"));
    }

    // Thread 25: Disclosed + TaperedNeckDown with NO positive neck-down or fab floor -> REFUSED!
    {
        DruEngineConfig cfg;
        cfg.escalation.mode = EscalationMode::Disclosed;
        cfg.escalation.fab_tier = FabTier::None;
        cfg.escalation.max_step = EscalationStep::TaperedNeckDown;
        cfg.escalation.neckdown_width_um = 0.0;
        auto e = DruRuleEngine::compile(pcb, rules, cfg);
        REQUIRE(e.ok());
        EscalationRequest req;
        req.net_name = "SIG_A";
        req.needs_neckdown = true;
        req.requested_width_um = 50.0;
        auto res = e.evaluate_escalation(req);
        CHECK_FALSE(res.accepted);
        CHECK_THAT(res.reason, ContainsSubstring("no positive neck-down or fab-tier width floor"));
    }
}

TEST_CASE("Review regression: raw_dru_text is authoritative and does not duplicate rules.custom_rules",
          "[dru_rules]") {
    KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    KiCadDesignRules rules = make_test_rules();
    // Simulate load_kicad_design_rules() lossy rule
    KiCadDruRule lossy;
    lossy.name = "via_rule";
    lossy.condition = "A.NetName == 'SIG_A'";
    lossy.constraints.push_back({"clearance", 999.0, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt});
    rules.custom_rules.push_back(lossy);

    // Authoritative raw_dru_text supersedes rules.custom_rules (no duplication!)
    DruEngineConfig cfg;
    cfg.raw_dru_text = R"DRU(
        (version 1)
        (rule "via_rule"
            (priority 10)
            (condition "A.NetName == 'SIG_A'")
            (constraint clearance (min 0.35mm))
            (constraint disallow blind_via)
        )
    )DRU";
    auto eng = DruRuleEngine::compile(pcb, rules, cfg);
    REQUIRE(eng.ok());
    const int fcu = eng.layer_index("F.Cu");
    const int bcu = eng.layer_index("B.Cu");
    const int n_a = eng.net_index("SIG_A");
    const int n_b = eng.net_index("SIG_B");
    CHECK(eng.query_clearance(track_pair(n_a, n_b, fcu)).effective_um == Approx(350.0));
    CHECK_FALSE(eng.query_via_rules(n_a, fcu, bcu).allow_blind);
}

TEST_CASE("Additional coverage: NetClass==NetClass, via-via Kelvin overlap, allow_soldermask_bridges form, syntax/conflict errors",
          "[dru_rules]") {
    const std::string pcb_txt = R"PCB(
(kicad_pcb
    (version 20260206)
    (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (37 "F.Mask" user))
    (net 0 "")
    (net 1 "NET_X")
    (net 2 "NET_Y")
    (footprint "T:A" (layer "F.Cu") (at 10 10) (allow_soldermask_bridges yes) (uuid "fa")
        (property "Reference" "U1")
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "NET_X") (uuid "p-x-star"))
        (fp_rect (start -2 -2) (end 2 2) (fill solid) (layer "F.Mask"))
    )
    (footprint "T:B" (layer "F.Cu") (at 30 10) (uuid "fb")
        (property "Reference" "U2")
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "NET_X") (uuid "p-x-pwr"))
    )
    (footprint "T:C" (layer "F.Cu") (at 20 20) (uuid "fc")
        (property "Reference" "U3")
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "NET_X") (uuid "p-x-sns"))
    )
    (group "sense:U1.1" (uuid "g-vx") (members "p-x-star" "p-x-sns"))
    (segment (start 10 10) (end 20 10) (width 0.3) (layer "F.Cu") (net 1) (uuid "sv1"))
    (via (at 20 10) (size 1.0) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1) (uuid "vv1"))
    (via (at 20.5 10) (size 1.0) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1) (uuid "vv2"))
    (segment (start 20.5 10) (end 30 10) (width 0.3) (layer "F.Cu") (net 1) (uuid "sv2"))
    (segment (start 20 20) (end 20 10) (width 0.3) (layer "F.Cu") (net 1) (uuid "sv3"))
)
)PCB";
    KiCadPcb pcb = read_kicad_pcb(pcb_txt);
    KiCadDesignRules rules;
    rules.board_rules.min_clearance_um = 150.0;
    KiCadNetClass nc;
    nc.name = "Default";
    nc.clearance_um = 200.0;
    rules.net_classes = {nc};

    DruEngineConfig cfg;
    cfg.raw_dru_text = R"DRU(
        (version 1)
        (rule "same_class_clr"
            (priority 5)
            (condition "A.NetClass == B.NetClass")
            (constraint clearance (min 0.25mm))
        )
        (rule "min_exceeds_max"
            (priority 10)
            (condition "A.NetName == 'NET_Y'")
            (constraint clearance (min 0.40mm) (max 0.20mm))
        )
    )DRU";
    auto eng = DruRuleEngine::compile(pcb, rules, cfg);
    REQUIRE(eng.ok());
    CHECK(eng.solder_mask_openings().empty());
    const int fcu = eng.layer_index("F.Cu");
    const int nx = eng.net_index("NET_X");
    const int ny = eng.net_index("NET_Y");

    // A.NetClass == B.NetClass -> 250 um
    CHECK(eng.query_clearance(track_pair(nx, nx, fcu)).effective_um == Approx(250.0));
    // min > max conflict flagged
    auto cy = eng.query_clearance(track_pair(ny, ny, fcu));
    CHECK(cy.conflict);
    CHECK(cy.effective_um == Approx(400.0));
    // find_kelvin_rule_for_net + via-via overlap outside star pad caught!
    const auto* krule = eng.find_kelvin_rule_for_net(nx);
    REQUIRE(krule != nullptr);
    CHECK(eng.find_kelvin_rule_for_net(ny) == nullptr);
    CHECK_FALSE(eng.verify_kelvin_routing(pcb, *krule).valid);
    CHECK(eng.state_fingerprint() != 0);

    // Additional malformed syntax forms (missing RHS, trailing tokens, bad RHS attr, empty expr)
    DruEngineConfig bad;
    bad.raw_dru_text = R"DRU(
        (version 1)
        (rule "e1" (condition "A.NetName == 'X' extra") (constraint clearance (min 0.2mm)))
        (rule "e2" (condition "A.NetName == ") (constraint clearance (min 0.2mm)))
        (rule "e3" (condition "'X' == B.NoAttr") (constraint clearance (min 0.2mm)))
        (rule "e4" (condition "&&") (constraint clearance (min 0.2mm)))
        (rule "e5" (condition "(A.NetName == 'X'") (constraint clearance (min 0.2mm)))
        (rule "e6" (condition "A.NetName == 'unterminated") (constraint clearance (min 0.2mm)))
    )DRU";
    auto beng = DruRuleEngine::compile(pcb, rules, bad);
    CHECK_FALSE(beng.ok());
    CHECK(beng.errors().size() >= 6);
}

TEST_CASE("Round-2 review regression: invalid bounds, attribute typos, depth/node limits, and symmetric area fallback",
          "[dru_rules]") {
    KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    KiCadDesignRules rules = make_test_rules();

    // R2 Thread 1: invalid bound `(min 0.8m)` is a compile error AND must NOT suppress lower-priority rule!
    {
        DruEngineConfig cfg;
        cfg.raw_dru_text = R"DRU(
            (version 1)
            (rule "valid_low"
                (priority 10)
                (condition "A.NetName == 'SIG_A'")
                (constraint clearance (min 0.60mm))
            )
            (rule "broken_high"
                (priority 50)
                (condition "A.NetName == 'SIG_A'")
                (constraint clearance (min 0.8m))
            )
        )DRU";
        auto eng = DruRuleEngine::compile(pcb, rules, cfg);
        CHECK_FALSE(eng.ok());
        CHECK(!eng.errors().empty());
        const int fcu = eng.layer_index("F.Cu");
        const int n_a = eng.net_index("SIG_A");
        const int n_b = eng.net_index("SIG_B");
        auto clr = eng.query_clearance(track_pair(n_a, n_b, fcu));
        CHECK(clr.effective_um == Approx(600.0));
        CHECK(clr.source_name == "valid_low");

        // Also reject extra_rules with NaN/negative bounds or unsupported disallow items
        DruEngineConfig cfg_extra;
        DruRule er;
        er.name = "extra_bad";
        er.priority = 20;
        DruConstraint bad_c;
        bad_c.kind = "clearance";
        bad_c.min_um = -5.0;
        er.constraints.push_back(bad_c);
        DruConstraint bad_d;
        bad_d.kind = "disallow";
        bad_d.disallowed_items = {"bogus_entity"};
        er.constraints.push_back(bad_d);
        cfg_extra.extra_rules.push_back(er);
        auto eng_extra = DruRuleEngine::compile(pcb, rules, cfg_extra);
        CHECK_FALSE(eng_extra.ok());
        CHECK(eng_extra.errors().size() >= 2);
    }

    // R2 Thread 2: unrecognized attribute escapes diagnostics when paired with a valid operand
    {
        DruEngineConfig cfg;
        cfg.raw_dru_text = R"DRU(
            (version 1)
            (rule "typo_rhs" (condition "A.NetClass == B.NetClas") (constraint clearance (min 0.5mm)))
            (rule "typo_lhs" (condition "A.NetClas == B.NetClass") (constraint clearance (min 0.5mm)))
            (rule "typo_other" (condition "A.NetClass == Foo.Bar") (constraint clearance (min 0.5mm)))
            (rule "valid_unquoted_layer" (condition "A.Layer == F.Cu") (constraint track_width (min 0.25mm)))
        )DRU";
        auto eng = DruRuleEngine::compile(pcb, rules, cfg);
        CHECK_FALSE(eng.ok());
        CHECK(eng.errors().size() == 3);
    }

    // R2 Thread 3: omitted B geometry fallback materialized before A/B swap
    {
        DruEngineConfig cfg;
        cfg.raw_dru_text = R"DRU(
            (version 1)
            (rule "hv_in_bga"
                (priority 30)
                (condition "A.NetName == 'HV_RAIL' && A.insideArea('BGA_AREA')")
                (constraint clearance (min 0.90mm))
            )
        )DRU";
        auto eng = DruRuleEngine::compile(pcb, rules, cfg);
        REQUIRE(eng.ok());
        const int fcu = eng.layer_index("F.Cu");
        const int n_a = eng.net_index("SIG_A");
        const int n_hv = eng.net_index("HV_RAIL");
        ClearanceQuery q_ab;
        q_ab.net_a = n_a;
        q_ab.net_b = n_hv;
        q_ab.layer_idx = fcu;
        q_ab.point_um = Vec2{105000.0, 105000.0};  // inside BGA_AREA, point_b_um omitted!
        ClearanceQuery q_ba = q_ab;
        q_ba.net_a = n_hv;
        q_ba.net_b = n_a;
        CHECK(eng.query_clearance(q_ab).effective_um == Approx(900.0));
        CHECK(eng.query_clearance(q_ba).effective_um == Approx(900.0));
    }

    // R2 Thread 22: condition nesting depth cap, total AST node cap, and flat N-ary chain safety
    {
        std::string deep_parens;
        for (int i = 0; i < 80; ++i) deep_parens += "(";
        deep_parens += "A.NetName == 'SIG_A'";
        for (int i = 0; i < 80; ++i) deep_parens += ")";

        std::string deep_not(80, '!');
        deep_not += "A.NetName == 'SIG_A'";

        std::string flat_chain;
        for (int i = 0; i < 300; ++i) {
            if (i > 0) flat_chain += " && ";
            flat_chain += "A.NetName == 'SIG_A'";
        }

        std::string huge_nodes;
        for (int i = 0; i < 4200; ++i) {
            if (i > 0) huge_nodes += " || ";
            huge_nodes += "true";
        }

        DruEngineConfig cfg;
        cfg.raw_dru_text =
            "(version 1)\n"
            "(rule \"deep_p\" (condition \"" + deep_parens + "\") (constraint clearance (min 0.3mm)))\n"
            "(rule \"deep_n\" (condition \"" + deep_not + "\") (constraint clearance (min 0.3mm)))\n"
            "(rule \"huge\" (condition \"" + huge_nodes + "\") (constraint clearance (min 0.3mm)))\n";
        auto bad_eng = DruRuleEngine::compile(pcb, rules, cfg);
        CHECK_FALSE(bad_eng.ok());
        CHECK(bad_eng.errors().size() >= 3);

        DruEngineConfig ok_cfg;
        ok_cfg.raw_dru_text =
            "(version 1)\n"
            "(rule \"flat_ok\" (priority 10) (condition \"" + flat_chain +
            "\") (constraint clearance (min 0.35mm)))\n";
        auto ok_eng = DruRuleEngine::compile(pcb, rules, ok_cfg);
        REQUIRE(ok_eng.ok());
        CHECK(ok_eng.query_clearance(track_pair(ok_eng.net_index("SIG_A"), ok_eng.net_index("SIG_B"),
                                      ok_eng.layer_index("F.Cu")))
                  .effective_um == Approx(350.0));
    }

    // R2 Thread 23: unknown nonempty net_filter on keepout area is an error and must NOT widen to all nets
    {
        DruEngineConfig cfg;
        RuleAreaSpec ko;
        ko.name = "bad_filter_ko";
        ko.is_keepout = true;
        ko.keepout.disallow_tracks = true;
        ko.keepout.disallow_vias = true;
        ko.net_filter = "NON_EXISTENT_NET";
        ko.outline_um = {{10000, 10000}, {20000, 10000}, {20000, 20000}, {10000, 20000}};
        cfg.extra_rule_areas.push_back(ko);
        auto eng = DruRuleEngine::compile(pcb, rules, cfg);
        CHECK_FALSE(eng.ok());
        CHECK(!eng.errors().empty());
        const int fcu = eng.layer_index("F.Cu");
        const int n_a = eng.net_index("SIG_A");
        CHECK_FALSE(eng.is_segment_blocked_by_keepout({12000, 15000}, {18000, 15000}, 100.0, 100.0,
                                                      fcu, KeepoutQueryKind::Track, n_a));
        CHECK_FALSE(eng.is_via_blocked_by_keepout({15000, 15000}, 200.0, 100.0,
                                                  (std::uint64_t{1} << fcu), n_a));
    }
}

TEST_CASE("Round-2 review regression: arc sagitta, mask opening groups, filled-zone exposure, and .kicad_pro mask clearance",
          "[dru_rules]") {
    // R2 Thread 4: 100 mm-radius semicircle mask arc with 400 um stroke -> 10 um intrusion MUST fail!
    {
        const std::string arc_pcb_txt = R"PCB(
(kicad_pcb (version 20260206) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (38 "F.Mask" user))
  (setup (solder_mask_to_copper_clearance 0.0))
  (net 0 "") (net 1 "SIG")
  (gr_arc (start 0 100) (mid 100 0) (end 200 100) (stroke (width 0.4)) (layer "F.Mask") (uuid "big-arc"))
)
)PCB";
        auto pcb = read_kicad_pcb(arc_pcb_txt);
        auto eng = DruRuleEngine::compile(pcb, KiCadDesignRules{});
        REQUIRE(eng.ok());
        const int fcu = eng.layer_index("F.Cu");
        const int n_sig = eng.net_index("SIG");
        // Arc center is (100000, 100000), radius = 100000 um, half-stroke = 200 um.
        // Outer edge at top (angle -pi/2, y=0) is at y = -200 um.
        // Pick a midpoint angle between chords: r = 100000, track half-width = 100 um, intruding 10 um
        // -> track centerline at distance 100000 + 200 + 100 - 10 = 100290 um from center!
        const double ang = -3.14159265358979323846 * 0.5 + 0.02454369;
        const Vec2 p{100000.0 + 100290.0 * std::cos(ang), 100000.0 + 100290.0 * std::sin(ang)};
        auto res = eng.check_solder_mask_clearance(p, Vec2{p.x + 10.0, p.y}, 100.0, fcu, n_sig);
        CHECK_FALSE(res.clear);
    }

    // R2 Threads 8 & 9: complete-opening mask exemption across filled rect + stroke AND filled zone copper
    {
        const std::string mask_pcb_txt = R"PCB(
(kicad_pcb (version 20260206) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (38 "F.Mask" user))
  (setup (solder_mask_to_copper_clearance 0.0))
  (net 0 "") (net 1 "GND") (net 2 "SIG")
  (footprint "Test:RectOpen" (layer "F.Cu") (at 10 10)
    (property "Reference" "U1")
    (pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu") (net 1 "GND") (uuid "p-gnd"))
    (fp_rect (start -1.0 -1.0) (end 1.0 1.0) (stroke (width 0.2)) (fill solid) (layer "F.Mask") (uuid "m-rect"))
  )
  (footprint "Test:MixedOpen" (layer "F.Cu") (at 30 10)
    (property "Reference" "U2")
    (pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu") (net 2 "SIG") (uuid "p-sig"))
    (fp_rect (start -1.0 -1.0) (end 1.0 1.0) (fill solid) (layer "F.Mask") (uuid "m-mixed"))
  )
  (gr_rect (start 49 9) (end 51 11) (fill solid) (layer "F.Mask") (uuid "m-pour-only"))
  (zone (net 1) (net_name "GND") (layer "F.Cu") (uuid "z-gnd")
    (polygon (pts (xy 25 5) (xy 55 5) (xy 55 15) (xy 25 15)))
    (filled_polygon (layer "F.Cu")
      (pts (xy 25 5) (xy 55 5) (xy 55 15) (xy 25 15))
    )
  )
)
)PCB";
        auto pcb = read_kicad_pcb(mask_pcb_txt);
        auto eng = DruRuleEngine::compile(pcb, KiCadDesignRules{});
        REQUIRE(eng.ok());
        const int fcu = eng.layer_index("F.Cu");
        const int n_gnd = eng.net_index("GND");
        const int n_sig = eng.net_index("SIG");

        // Thread 8: GND track leaving filled+stroked 2 mm rect at (10,10) across edge x=11 mm -> CLEAR for GND, BLOCKED for SIG!
        CHECK(eng.check_solder_mask_clearance({10000, 10000}, {12000, 10000}, 100.0, fcu, n_gnd).clear);
        CHECK_FALSE(eng.check_solder_mask_clearance({10000, 10000}, {12000, 10000}, 100.0, fcu, n_sig).clear);

        // Thread 9a: aperture at (50,10) exposing ONLY GND pour -> GND exempt, SIG blocked!
        CHECK(eng.check_solder_mask_clearance({49500, 10000}, {50500, 10000}, 100.0, fcu, n_gnd).clear);
        CHECK_FALSE(eng.check_solder_mask_clearance({49500, 10000}, {50500, 10000}, 100.0, fcu, n_sig).clear);

        // Thread 9b: aperture at (30,10) exposing SIG pad AND GND pour -> NO single-net exemption!
        CHECK_FALSE(eng.check_solder_mask_clearance({29500, 10000}, {30500, 10000}, 100.0, fcu, n_sig).clear);
        CHECK_FALSE(eng.check_solder_mask_clearance({29500, 10000}, {30500, 10000}, 100.0, fcu, n_gnd).clear);
    }

    // R2 Thread 7: compile_from_files() reads solder_mask_to_copper_clearance from companion .kicad_pro!
    {
        const auto tmp_dir = std::filesystem::temp_directory_path() / "hr_dru_r2_pro_mask_test";
        std::filesystem::create_directories(tmp_dir);
        const auto pcb_file = tmp_dir / "board.kicad_pcb";
        const auto pro_file = tmp_dir / "board.kicad_pro";
        {
            std::ofstream out(pcb_file, std::ios::binary);
            out << "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
                << "  (layers (0 \"F.Cu\" signal) (31 \"B.Cu\" signal) (38 \"F.Mask\" user))\n"
                << "  (net 0 \"\") (net 1 \"SIG\")\n"
                << "  (gr_rect (start 10 10) (end 12 12) (fill solid) (layer \"F.Mask\") (uuid \"m1\"))\n"
                << ")\n";
        }
        {
            std::ofstream out(pro_file, std::ios::binary);
            out << "{\n"
                << "  \"meta\": { \"filename\": \"board.kicad_pro\", \"version\": 3, \"tags\": [\"a\", true, false, null] },\n"
                << "  \"board\": {\n"
                << "    \"design_settings\": {\n"
                << "      \"drc_exclusions\": [],\n"
                << "      \"rules\": {\n"
                << "        \"min_clearance\": 0.15,\n"
                << "        \"solder_mask_to_copper_clearance\": 0.12\n"
                << "      }\n"
                << "    }\n"
                << "  }\n"
                << "}\n";
        }
        auto eng = DruRuleEngine::compile_from_files(pcb_file.string());
        std::error_code ec;
        std::filesystem::remove_all(tmp_dir, ec);

        REQUIRE(eng.ok());
        REQUIRE(eng.solder_mask_opening_count() == 1);
        CHECK(eng.solder_mask_openings()[0].mask_clearance_um == Approx(120.0));
        const int fcu = eng.layer_index("F.Cu");
        const int n_sig = eng.net_index("SIG");
        // Track half-width 100 um at x=12.18 mm -> edge gap = 80 um < 120 um -> BLOCKED!
        CHECK_FALSE(eng.check_solder_mask_clearance({12180, 10500}, {12180, 11500}, 100.0, fcu, n_sig).clear);
        // Track at x=12.25 mm -> edge gap = 150 um >= 120 um -> CLEAR!
        CHECK(eng.check_solder_mask_clearance({12250, 10500}, {12250, 11500}, 100.0, fcu, n_sig).clear);
    }
}

TEST_CASE("Round-2 review regression: drill offset, footprint override vs HV rule, segment hole rule, and custom disallow",
          "[dru_rules]") {
    // R2 Threads 5, 11, 12: offset netless drill + footprint override not hiding HV rule + segment intersectsArea hole rule
    const std::string pcb_txt = R"PCB(
(kicad_pcb (version 20260206) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
  (net 0 "") (net 1 "SIG") (net 2 "HV")
  (footprint "Test:OffsetHole" (layer "F.Cu") (at 20 20)
    (property "Reference" "MH1")
    (clearance 0.28)
    (pad "1" thru_hole rect (at 0 0 90) (size 1.0 1.0) (drill 0.8 (offset 2.0 0.0)) (layers "*.Cu") (uuid "p-off"))
  )
  (zone (net 0) (net_name "") (layer "F.Cu") (name "BGA") (uuid "z-bga")
    (polygon (pts (xy 0 0) (xy 15 0) (xy 15 40) (xy 0 40)))
  )
)
)PCB";
    auto pcb = read_kicad_pcb(pcb_txt);
    KiCadDesignRules rules;
    rules.board_rules.min_clearance_um = 150.0;
    rules.board_rules.min_hole_clearance_um = 200.0;
    KiCadNetClass hv;
    hv.name = "HV";
    hv.clearance_um = 400.0;
    rules.net_classes.push_back(hv);
    rules.netclass_assignments.push_back({"HV", {"HV"}});

    DruEngineConfig cfg;
    cfg.raw_dru_text = R"DRU(
        (version 1)
        (rule "hv_vs_mh"
            (priority 20)
            (condition "A.NetClass == 'HV' && B.Reference == 'MH1'")
            (constraint clearance (min 1.0mm))
        )
        (rule "bga_hole_clr"
            (priority 20)
            (condition "A.Type == 'Track' && A.intersectsArea('BGA')")
            (constraint hole_clearance (min 0.70mm))
        )
        (rule "no_tracks_in_bga"
            (priority 20)
            (condition "A.intersectsArea('BGA')")
            (constraint disallow track pad)
        )
    )DRU";
    auto eng = DruRuleEngine::compile(pcb, rules, cfg);
    REQUIRE(eng.ok());
    const int fcu = eng.layer_index("F.Cu");
    const int n_sig = eng.net_index("SIG");
    const int n_hv = eng.net_index("HV");

    // KiCad 10.0.8 geometry: pad `(at 0 0 90)` + `(drill 0.8 (offset 2.0 0.0))` on footprint at (20,20):
    // the drill hole stays at pad origin (20000, 20000) while the 1x1 mm copper pad shifts by
    // kicad_rotate((2000, 0), 90 deg) = (0, -2000) to [19500..20500] x [17500..18500].
    REQUIRE(eng.netless_pad_obstacles().size() == 1);
    const auto& obs = eng.netless_pad_obstacles()[0];
    CHECK(obs.hole_position_um.x == Approx(20000.0));
    CHECK(obs.hole_position_um.y == Approx(20000.0));
    CHECK(obs.copper_bbox_um.x0 == Approx(19500.0));
    CHECK(obs.copper_bbox_um.y0 == Approx(17500.0));
    CHECK(obs.copper_bbox_um.x1 == Approx(20500.0));
    CHECK(obs.copper_bbox_um.y1 == Approx(18500.0));
    // Track at y=20.55 mm (half-width 100 um, drill radius 400 um at y=20.0 -> gap = 50 um < 200 um) -> BLOCKED!
    CHECK_FALSE(eng.check_netless_pad_and_hole_clearance({19000, 20550}, {21000, 20550}, 100.0, fcu, n_sig).clear);

    // Thread 11: HV track 600 um from MH1 copper pad (which has 280 um footprint override) -> MUST FAIL 1000 um HV rule!
    // Shifted pad copper is [19500..20500] x [17500..18500]. Track at x=21200, hw=100 -> edge gap = 600 um < 1000 um!
    auto hv_res = eng.check_netless_pad_and_hole_clearance({21200, 17500}, {21200, 18500}, 100.0, fcu, n_hv);
    CHECK_FALSE(hv_res.clear);
    CHECK(hv_res.required_um == Approx(1000.0));

    // Thread 12: long segment from (10, 19.1) to (25, 19.1): midpoint is (17.5, 19.1) OUTSIDE BGA [0..15],
    // yet segment intersects BGA! Hole is at (20, 20) radius 400 um; track hw=100 -> gap = 400 um < 700 um!
    auto seg_hole = eng.check_netless_pad_and_hole_clearance({10000, 19100}, {25000, 19100}, 100.0, fcu, n_sig);
    CHECK_FALSE(seg_hole.clear);
    CHECK(seg_hole.required_um == Approx(700.0));

    // Thread 10: (constraint disallow track pad) enforced via BOTH query_disallow AND is_segment_blocked_by_keepout!
    std::string blocker;
    CHECK(eng.is_segment_blocked_by_keepout({5000, 5000}, {10000, 5000}, 100.0, 100.0, fcu,
                                            KeepoutQueryKind::Track, n_sig, &blocker));
    CHECK(blocker == "no_tracks_in_bga");
    auto dis_track = eng.query_disallow(DruItemType::Track, n_sig, fcu, std::nullopt,
                                        std::make_pair(Vec2{5000, 5000}, Vec2{10000, 5000}));
    CHECK(dis_track.disallowed);
    CHECK(dis_track.rule_name == "no_tracks_in_bga");
    auto dis_pad = eng.query_disallow(DruItemType::Pad, n_sig, fcu, Vec2{5000, 5000});
    CHECK(dis_pad.disallowed);
    auto dis_out = eng.query_disallow(DruItemType::Track, n_sig, fcu, Vec2{30000, 5000});
    CHECK_FALSE(dis_out.disallowed);
}

TEST_CASE("Round-2 review regression: exact Kelvin geometry, star split, layer-only exclusion, filled zones, and missing sense pads",
          "[dru_rules]") {
    auto make_kelvin_pcb = [](const std::string& extra_body, bool drop_sense_pad = false,
                              const std::string& sense_net = "PWR") {
        std::ostringstream os;
        os << "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
           << "  (layers (0 \"F.Cu\" signal) (31 \"B.Cu\" signal))\n"
           << "  (net 0 \"\") (net 1 \"PWR\") (net 2 \"OTHER\")\n"
           << "  (footprint \"R:R\" (layer \"F.Cu\") (at 10 10)\n"
           << "    (property \"Reference\" \"R1\")\n"
           << "    (pad \"1\" smd rect (at 0 0) (size 0.1 0.1) (layers \"F.Cu\") (net 1 \"PWR\") (uuid \"p-star\"))\n"
           << "  )\n"
           << "  (footprint \"U:P\" (layer \"F.Cu\") (at 2 10)\n"
           << "    (property \"Reference\" \"U1\")\n"
           << "    (pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"PWR\") (uuid \"p-pwr\"))\n"
           << "  )\n";
        if (!drop_sense_pad) {
            const int nid = (sense_net == "PWR") ? 1 : 2;
            os << "  (footprint \"U:S\" (layer \"F.Cu\") (at 18 10)\n"
               << "    (property \"Reference\" \"U2\")\n"
               << "    (pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net " << nid << " \""
               << sense_net << "\") (uuid \"p-sense\"))\n"
               << "  )\n";
        }
        os << "  (group \"sense:R1.1\" (uuid \"g-k\") (members \"p-sense\"))\n"
           << extra_body << "\n)\n";
        return os.str();
    };

    // R2 Thread 6: two perpendicular 16 mm tracks of 200 um width crossing at center of 100 um star pad!
    {
        const std::string segs = R"PCB(
  (segment (start 2 10) (end 18 10) (width 0.2) (layer "F.Cu") (net 1))
  (segment (start 10 2) (end 10 18) (width 0.2) (layer "F.Cu") (net 1))
)PCB";
        // Put sense pad at (10, 18) and power pad at (2, 10)
        std::string txt = R"PCB(
(kicad_pcb (version 20260206) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
  (net 0 "") (net 1 "PWR")
  (footprint "R:R" (layer "F.Cu") (at 10 10) (property "Reference" "R1")
    (pad "1" smd rect (at 0 0) (size 0.1 0.1) (layers "F.Cu") (net 1 "PWR") (uuid "p-star")))
  (footprint "U:P" (layer "F.Cu") (at 2 10) (property "Reference" "U1")
    (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "PWR") (uuid "p-pwr")))
  (footprint "U:S" (layer "F.Cu") (at 10 18) (property "Reference" "U2")
    (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "PWR") (uuid "p-sense")))
  (group "sense:R1.1" (uuid "g-k") (members "p-sense"))
)PCB" + segs + "\n)\n";
        auto pcb = read_kicad_pcb(txt);
        auto eng = DruRuleEngine::compile(pcb, KiCadDesignRules{});
        REQUIRE(eng.ok());
        const auto* kr_rule = eng.find_kelvin_rule_for_net(eng.net_index("PWR"));
        REQUIRE(kr_rule != nullptr);
        auto audit = eng.verify_kelvin_routing(pcb, *kr_rule);
        CHECK_FALSE(audit.valid);
    }

    // R2 Thread 15: single continuous 80 um straight track crossing 500 um star pad -> VALID!
    {
        const std::string txt = R"PCB(
(kicad_pcb (version 20260206) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
  (net 0 "") (net 1 "PWR")
  (footprint "R:R" (layer "F.Cu") (at 10 10) (property "Reference" "R1")
    (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "PWR") (uuid "p-star")))
  (footprint "U:P" (layer "F.Cu") (at 2 10) (property "Reference" "U1")
    (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "PWR") (uuid "p-pwr")))
  (footprint "U:S" (layer "F.Cu") (at 18 10) (property "Reference" "U2")
    (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "PWR") (uuid "p-sense")))
  (group "sense:R1.1" (uuid "g-k") (members "p-sense"))
  (segment (start 2 10) (end 18 10) (width 0.08) (layer "F.Cu") (net 1))
)
)PCB";
        auto pcb = read_kicad_pcb(txt);
        auto eng = DruRuleEngine::compile(pcb, KiCadDesignRules{});
        REQUIRE(eng.ok());
        const auto* kr_rule = eng.find_kelvin_rule_for_net(eng.net_index("PWR"));
        REQUIRE(kr_rule != nullptr);
        CHECK(eng.verify_kelvin_routing(pcb, *kr_rule).valid);
    }

    // R2 Thread 16: power/sense crossing on B.Cu directly under F.Cu-only SMD star pad -> INVALID!
    {
        const std::string body = R"PCB(
  (segment (start 2 10) (end 10 10) (width 0.06) (layer "F.Cu") (net 1))
  (segment (start 10 10) (end 18 10) (width 0.06) (layer "F.Cu") (net 1))
  (via (at 2 10) (size 0.4) (drill 0.2) (layers "F.Cu" "B.Cu") (net 1))
  (via (at 18 10) (size 0.4) (drill 0.2) (layers "F.Cu" "B.Cu") (net 1))
  (segment (start 2 10) (end 10 10) (width 0.1) (layer "B.Cu") (net 1))
  (segment (start 10 10) (end 18 10) (width 0.1) (layer "B.Cu") (net 1))
)PCB";
        auto pcb = read_kicad_pcb(make_kelvin_pcb(body));
        auto eng = DruRuleEngine::compile(pcb, KiCadDesignRules{});
        REQUIRE(eng.ok());
        const auto* kr_rule = eng.find_kelvin_rule_for_net(eng.net_index("PWR"));
        REQUIRE(kr_rule != nullptr);
        CHECK_FALSE(eng.verify_kelvin_routing(pcb, *kr_rule).valid);
    }

    // R2 Thread 14: same-net filled zone pour bridging power and sense tracks outside star -> INVALID!
    {
        const std::string body = R"PCB(
  (segment (start 2 10) (end 10 10) (width 0.06) (layer "F.Cu") (net 1))
  (segment (start 10 10) (end 18 10) (width 0.06) (layer "F.Cu") (net 1))
  (zone (net 1) (net_name "PWR") (layer "F.Cu") (uuid "z-pwr")
    (polygon (pts (xy 4 11) (xy 16 11) (xy 16 9.5) (xy 4 9.5)))
    (filled_polygon (layer "F.Cu") (pts (xy 4 11) (xy 16 11) (xy 16 9.5) (xy 4 9.5)))
  )
)PCB";
        auto pcb = read_kicad_pcb(make_kelvin_pcb(body));
        auto eng = DruRuleEngine::compile(pcb, KiCadDesignRules{});
        REQUIRE(eng.ok());
        const auto* kr_rule = eng.find_kelvin_rule_for_net(eng.net_index("PWR"));
        REQUIRE(kr_rule != nullptr);
        CHECK_FALSE(eng.verify_kelvin_routing(pcb, *kr_rule).valid);
    }

    // R2 Thread 13: missing or reassigned configured sense pad MUST fail audit!
    {
        const std::string base_body = R"PCB(
  (segment (start 2 10) (end 10 10) (width 0.06) (layer "F.Cu") (net 1))
  (segment (start 10 10) (end 18 10) (width 0.06) (layer "F.Cu") (net 1))
)PCB";
        auto pcb_ok = read_kicad_pcb(make_kelvin_pcb(base_body));
        auto eng = DruRuleEngine::compile(pcb_ok, KiCadDesignRules{});
        REQUIRE(eng.ok());
        const auto* kr_rule = eng.find_kelvin_rule_for_net(eng.net_index("PWR"));
        REQUIRE(kr_rule != nullptr);

        auto pcb_missing = read_kicad_pcb(make_kelvin_pcb(base_body, /*drop_sense_pad=*/true));
        auto audit_missing = eng.verify_kelvin_routing(pcb_missing, *kr_rule);
        CHECK_FALSE(audit_missing.valid);
        CHECK(!audit_missing.violations.empty());

        auto pcb_reassigned = read_kicad_pcb(make_kelvin_pcb(base_body, false, "OTHER"));
        auto audit_reassigned = eng.verify_kelvin_routing(pcb_reassigned, *kr_rule);
        CHECK_FALSE(audit_reassigned.valid);
        CHECK(!audit_reassigned.violations.empty());
    }
}

TEST_CASE("Round-2 review regression: escalation layer/peer/spatial bounds, via checks, max bounds, effective dims, and fingerprint",
          "[dru_rules]") {
    KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    KiCadDesignRules rules = make_test_rules();

    // R2 Thread 17: default layer_idx == -1 must enforce stricter B.Cu layer rule (300 um)!
    {
        DruEngineConfig cfg;
        cfg.raw_dru_text = R"DRU(
            (version 1)
            (rule "bcu_wide" (layer "B.Cu") (priority 10) (constraint track_width (min 0.30mm)))
        )DRU";
        auto eng = DruRuleEngine::compile(pcb, rules, cfg);
        REQUIRE(eng.ok());
        EscalationRequest req;
        req.net_name = "SIG_A";
        req.requested_width_um = 250.0;
        CHECK_FALSE(eng.evaluate_escalation(req).accepted);
        req.layer_idx = eng.layer_index("F.Cu");
        CHECK(eng.evaluate_escalation(req).accepted);
    }

    // R2 Thread 18: ANALOG/NOISY 800 um hard keep-away enforced when peer_net_name is omitted or NOISY_CLK!
    {
        DruEngineConfig cfg;
        KeepAwayRule ka;
        ka.name = "analog_noisy";
        ka.group_a = {KeepAwaySelector::Kind::Class, "ANALOG"};
        ka.group_b = {KeepAwaySelector::Kind::Class, "NOISY"};
        ka.min_clearance_um = 800.0;
        cfg.keep_away_rules.push_back(ka);
        auto eng = DruRuleEngine::compile(pcb, rules, cfg);
        REQUIRE(eng.ok());

        EscalationRequest req;
        req.net_name = "ANALOG_IN";
        req.requested_clearance_um = 200.0;
        CHECK_FALSE(eng.evaluate_escalation(req).accepted);

        req.peer_net_name = "NOISY_CLK";
        CHECK_FALSE(eng.evaluate_escalation(req).accepted);

        req.peer_net_name = "SIG_A";
        CHECK(eng.evaluate_escalation(req).accepted);
    }

    // R2 Thread 19: overlapping rectangles whose intersection contains neither centroid + negated area rule!
    {
        DruEngineConfig cfg;
        RuleAreaSpec r1;
        r1.name = "R1";
        r1.outline_um = {{0, 0}, {10000, 0}, {10000, 10000}, {0, 10000}};  // centroid (5000, 5000)
        RuleAreaSpec r2;
        r2.name = "R2";
        r2.outline_um = {{8000, 0}, {18000, 0}, {18000, 10000}, {8000, 10000}};  // centroid (13000, 5000)
        cfg.extra_rule_areas = {r1, r2};
        cfg.raw_dru_text = R"DRU(
            (version 1)
            (rule "both_rects"
                (priority 20)
                (condition "A.insideArea('R1') && A.insideArea('R2')")
                (constraint track_width (min 0.40mm))
            )
            (rule "outside_r1"
                (priority 10)
                (condition "!A.insideArea('R1')")
                (constraint clearance (min 0.35mm))
            )
        )DRU";
        auto eng = DruRuleEngine::compile(pcb, rules, cfg);
        REQUIRE(eng.ok());

        EscalationRequest no_loc;
        no_loc.net_name = "SIG_A";
        no_loc.requested_width_um = 250.0;
        CHECK_FALSE(eng.evaluate_escalation(no_loc).accepted);

        EscalationRequest no_loc_clr;
        no_loc_clr.net_name = "SIG_A";
        no_loc_clr.peer_net_name = "SIG_B";
        no_loc_clr.requested_width_um = 400.0;
        no_loc_clr.requested_clearance_um = 200.0;
        CHECK_FALSE(eng.evaluate_escalation(no_loc_clr).accepted);

        // Inside R1 only (x=2000): neither rule triggers -> 250 um width & 200 um clearance pass!
        EscalationRequest in_r1;
        in_r1.net_name = "SIG_A";
        in_r1.peer_net_name = "SIG_B";
        in_r1.point_um = Vec2{2000.0, 5000.0};
        in_r1.requested_width_um = 250.0;
        in_r1.requested_clearance_um = 200.0;
        CHECK(eng.evaluate_escalation(in_r1).accepted);
    }

    // R2 Thread 20: LocalFineGrid AND TaperedNeckDown both validate requested via annular width!
    {
        DruEngineConfig cfg;
        cfg.escalation.mode = EscalationMode::Disclosed;
        cfg.escalation.fab_tier = FabTier::Advanced;
        cfg.escalation.max_step = EscalationStep::FabFloorStepDown;
        cfg.escalation.neckdown_width_um = 120.0;
        auto eng = DruRuleEngine::compile(pcb, rules, cfg);
        REQUIRE(eng.ok());

        EscalationRequest fg_bad_via;
        fg_bad_via.net_name = "SIG_A";
        fg_bad_via.needs_fine_grid = true;
        fg_bad_via.requested_via_drill_um = 600.0;  // 600 um dia / 600 um drill -> 0 annular!
        CHECK_FALSE(eng.evaluate_escalation(fg_bad_via).accepted);

        EscalationRequest nd_bad_via;
        nd_bad_via.net_name = "SIG_A";
        nd_bad_via.needs_neckdown = true;
        nd_bad_via.requested_width_um = 150.0;
        nd_bad_via.requested_via_drill_um = 600.0;
        CHECK_FALSE(eng.evaluate_escalation(nd_bad_via).accepted);
    }

    // R2 Thread 21 & Thread 24: max_um upper bounds, min > max conflicts, and effective_* populated on increases!
    {
        DruEngineConfig cfg;
        cfg.raw_dru_text = R"DRU(
            (version 1)
            (rule "sig_a_cap"
                (priority 10)
                (condition "A.NetName == 'SIG_A'")
                (constraint track_width (min 0.20mm) (max 0.30mm))
                (constraint clearance (min 0.20mm) (max 0.35mm))
            )
            (rule "sig_b_conflict"
                (priority 10)
                (condition "A.NetName == 'SIG_B'")
                (constraint track_width (min 0.40mm) (max 0.20mm))
            )
        )DRU";
        auto eng = DruRuleEngine::compile(pcb, rules, cfg);
        REQUIRE(eng.ok());

        // Strict mode refuses 400 um > 300 um max
        EscalationRequest over_max;
        over_max.net_name = "SIG_A";
        over_max.requested_width_um = 400.0;
        CHECK_FALSE(eng.evaluate_escalation(over_max).accepted);

        // Strict mode refuses impossible min > max rule on SIG_B
        EscalationRequest conflict_req;
        conflict_req.net_name = "SIG_B";
        conflict_req.requested_width_um = 400.0;
        CHECK_FALSE(eng.evaluate_escalation(conflict_req).accepted);

        // Thread 24: accepted increase populates effective_* from the request!
        EscalationRequest inc_req;
        inc_req.net_name = "SIG_A";
        inc_req.requested_width_um = 280.0;
        inc_req.requested_clearance_um = 300.0;
        inc_req.requested_via_diameter_um = 700.0;
        inc_req.requested_via_drill_um = 350.0;
        auto inc_res = eng.evaluate_escalation(inc_req);
        REQUIRE(inc_res.accepted);
        CHECK(inc_res.effective_width_um == Approx(280.0));
        CHECK(inc_res.effective_clearance_um == Approx(300.0));
        CHECK(inc_res.effective_via_diameter_um == Approx(700.0));
        CHECK(inc_res.effective_via_drill_um == Approx(350.0));

        // Disclosed mode also refuses exceeding max_um even when another dimension is reduced!
        DruEngineConfig disc = cfg;
        disc.escalation.mode = EscalationMode::Disclosed;
        disc.escalation.fab_tier = FabTier::Advanced;
        disc.escalation.max_step = EscalationStep::FabFloorStepDown;
        auto deng = DruRuleEngine::compile(pcb, rules, disc);
        REQUIRE(deng.ok());
        EscalationRequest disc_over;
        disc_over.net_name = "SIG_A";
        disc_over.requested_width_um = 400.0;     // exceeds 300 um max!
        disc_over.requested_clearance_um = 120.0; // narrowed
        CHECK_FALSE(deng.evaluate_escalation(disc_over).accepted);
    }

    // R2 Thread 25: state_fingerprint() detects changes in custom clearance, condition, keep-away, escalation, mask, and Kelvin!
    {
        DruEngineConfig c1;
        c1.raw_dru_text = "(version 1) (rule \"r\" (condition \"A.NetClass == 'HV'\") (constraint clearance (min 0.20mm)))";
        DruEngineConfig c2 = c1;
        c2.raw_dru_text = "(version 1) (rule \"r\" (condition \"A.NetClass == 'HV'\") (constraint clearance (min 0.80mm)))";
        DruEngineConfig c3 = c1;
        c3.raw_dru_text = "(version 1) (rule \"r\" (condition \"A.NetName == 'SIG_A'\") (constraint clearance (min 0.20mm)))";
        DruEngineConfig c4 = c1;
        c4.escalation.mode = EscalationMode::Disclosed;
        c4.escalation.fab_tier = FabTier::Advanced;
        DruEngineConfig c5 = c1;
        c5.keep_away_rules.push_back({"ka", {KeepAwaySelector::Kind::Class, "ANALOG"},
                                      {KeepAwaySelector::Kind::Class, "NOISY"}, 500.0, 0.0, 0.0});
        DruEngineConfig c6 = c1;
        c6.extra_mask_openings.push_back({"m_extra", "F.Mask", "F.Cu", -1,
                                          Shape::circle({5000, 5000}, 500.0), {}, 50.0, "", -1});

        const auto fp1 = DruRuleEngine::compile(pcb, rules, c1).state_fingerprint();
        const auto fp2 = DruRuleEngine::compile(pcb, rules, c2).state_fingerprint();
        const auto fp3 = DruRuleEngine::compile(pcb, rules, c3).state_fingerprint();
        const auto fp4 = DruRuleEngine::compile(pcb, rules, c4).state_fingerprint();
        const auto fp5 = DruRuleEngine::compile(pcb, rules, c5).state_fingerprint();
        const auto fp6 = DruRuleEngine::compile(pcb, rules, c6).state_fingerprint();
        CHECK(fp1 != fp2);
        CHECK(fp1 != fp3);
        CHECK(fp1 != fp4);
        CHECK(fp1 != fp5);
        CHECK(fp1 != fp6);
    }
}

TEST_CASE("Round-2 coverage & edge cases: non-convex Kelvin pour, tangent touch, disallow kinds, and escalation peer/via bounds",
          "[dru_rules]") {
    // 1. Non-convex (L-shaped) filled zone in Kelvin audit + tangent-touch tracks outside star + empty sense_ref_pads
    {
        const std::string l_pour_short = R"PCB(
(kicad_pcb (version 20260206) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
  (net 0 "") (net 1 "PWR")
  (footprint "R:R" (layer "F.Cu") (at 10 10) (property "Reference" "R1")
    (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "PWR") (uuid "p-star")))
  (footprint "U:P" (layer "F.Cu") (at 2 10) (property "Reference" "U1")
    (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "PWR") (uuid "p-pwr")))
  (footprint "U:S" (layer "F.Cu") (at 18 10) (property "Reference" "U2")
    (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "PWR") (uuid "p-sense")))
  (group "sense:R1.1" (uuid "g-k") (members "p-sense"))
  (segment (start 2 10) (end 10 10) (width 0.1) (layer "F.Cu") (net 1))
  (segment (start 10 10) (end 18 10) (width 0.1) (layer "F.Cu") (net 1))
  (zone (net 1) (net_name "PWR") (layer "F.Cu") (uuid "z-l")
    (polygon (pts (xy 4 12) (xy 16 12) (xy 16 9.9) (xy 14 9.9) (xy 14 11) (xy 6 11) (xy 6 9.9) (xy 4 9.9)))
    (filled_polygon (layer "F.Cu")
      (pts (xy 4 12) (xy 16 12) (xy 16 9.9) (xy 14 9.9) (xy 14 11) (xy 6 11) (xy 6 9.9) (xy 4 9.9)))
  )
)
)PCB";
        auto pcb = read_kicad_pcb(l_pour_short);
        auto eng = DruRuleEngine::compile(pcb, KiCadDesignRules{});
        REQUIRE(eng.ok());
        const auto* kr_rule = eng.find_kelvin_rule_for_net(eng.net_index("PWR"));
        REQUIRE(kr_rule != nullptr);
        CHECK_FALSE(eng.verify_kelvin_routing(pcb, *kr_rule).valid);

        // Non-convex L-shaped power pour that stays strictly on the power side (touches power track + star only) -> VALID!
        const std::string l_pour_ok = R"PCB(
(kicad_pcb (version 20260206) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
  (net 0 "") (net 1 "PWR")
  (footprint "R:R" (layer "F.Cu") (at 10 10) (property "Reference" "R1")
    (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "PWR") (uuid "p-star")))
  (footprint "U:P" (layer "F.Cu") (at 2 10) (property "Reference" "U1")
    (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "PWR") (uuid "p-pwr")))
  (footprint "U:S" (layer "F.Cu") (at 18 10) (property "Reference" "U2")
    (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "PWR") (uuid "p-sense")))
  (group "sense:R1.1" (uuid "g-k") (members "p-sense"))
  (segment (start 2 10) (end 10 10) (width 0.1) (layer "F.Cu") (net 1))
  (segment (start 10 10) (end 18 10) (width 0.1) (layer "F.Cu") (net 1))
  (zone (net 1) (net_name "PWR") (layer "F.Cu") (uuid "z-l")
    (polygon (pts (xy 4 12) (xy 10.05 12) (xy 10.05 9.95) (xy 9.95 9.95) (xy 9.95 11) (xy 6 11) (xy 6 9.95) (xy 4 9.95)))
    (filled_polygon (layer "F.Cu")
      (pts (xy 4 12) (xy 10.05 12) (xy 10.05 9.95) (xy 9.95 9.95) (xy 9.95 11) (xy 6 11) (xy 6 9.95) (xy 4 9.95)))
  )
)
)PCB";
        auto pcb_ok = read_kicad_pcb(l_pour_ok);
        CHECK(eng.verify_kelvin_routing(pcb_ok, *kr_rule).valid);

        // Tangent-touch tracks outside star pad (edges touch within 0.5 um tolerance, zero polygon overlap area!)
        const std::string tangent_short = R"PCB(
(kicad_pcb (version 20260206) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
  (net 0 "") (net 1 "PWR")
  (footprint "R:R" (layer "F.Cu") (at 10 10) (property "Reference" "R1")
    (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "PWR") (uuid "p-star")))
  (footprint "U:P" (layer "F.Cu") (at 2 10) (property "Reference" "U1")
    (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "PWR") (uuid "p-pwr")))
  (footprint "U:S" (layer "F.Cu") (at 18 10) (property "Reference" "U2")
    (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "PWR") (uuid "p-sense")))
  (group "sense:R1.1" (uuid "g-k") (members "p-sense"))
  (segment (start 2 10) (end 10 10) (width 0.2) (layer "F.Cu") (net 1))
  (segment (start 10 10) (end 18 10) (width 0.2) (layer "F.Cu") (net 1))
  (segment (start 14 10) (end 14 12) (width 0.2) (layer "F.Cu") (net 1))
  (segment (start 5 12.2005) (end 15 12.2005) (width 0.2) (layer "F.Cu") (net 1))
  (segment (start 5 10) (end 5 12) (width 0.2) (layer "F.Cu") (net 1))
)
)PCB";
        auto pcb_tan = read_kicad_pcb(tangent_short);
        CHECK_FALSE(eng.verify_kelvin_routing(pcb_tan, *kr_rule).valid);

        // Empty sense_ref_pads on a manually constructed KelvinSenseRule -> audit fails cleanly
        KelvinSenseRule empty_kr = *kr_rule;
        empty_kr.sense_ref_pads.clear();
        CHECK_FALSE(eng.verify_kelvin_routing(pcb_ok, empty_kr).valid);
    }

    // 2. All disallow item kinds in query_disallow, is_segment_blocked_by_keepout, is_via_blocked_by_keepout, and parser diagnostics
    {
        KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
        KiCadDesignRules rules = make_test_rules();
        DruEngineConfig cfg;
        cfg.raw_dru_text = R"DRU(
            (version 1)
            (rule "dis_all_kinds"
                (priority 10)
                (condition "A.intersectsArea('BGA_AREA')")
                (constraint disallow via pad zone footprint)
            )
        )DRU";
        auto eng = DruRuleEngine::compile(pcb, rules, cfg);
        REQUIRE(eng.ok());
        const int fcu = eng.layer_index("F.Cu");
        const int n_a = eng.net_index("SIG_A");
        CHECK(eng.query_disallow(DruItemType::Via, n_a, fcu, Vec2{105000, 105000}).disallowed);
        CHECK(eng.query_disallow(DruItemType::Zone, n_a, fcu, Vec2{105000, 105000}).disallowed);
        CHECK(eng.query_disallow(DruItemType::Any, n_a, fcu, Vec2{105000, 105000}, std::nullopt, "U1").disallowed);
        CHECK_FALSE(eng.query_disallow(DruItemType::BoardEdge, n_a, fcu, Vec2{105000, 105000}).disallowed);
        CHECK(eng.is_segment_blocked_by_keepout({105000, 105000}, {108000, 105000}, 100, 0, fcu, KeepoutQueryKind::Via, n_a));
        CHECK(eng.is_segment_blocked_by_keepout({105000, 105000}, {108000, 105000}, 100, 0, fcu, KeepoutQueryKind::Pad, n_a));
        CHECK(eng.is_segment_blocked_by_keepout({105000, 105000}, {108000, 105000}, 100, 0, fcu, KeepoutQueryKind::CopperPour, n_a));
        CHECK(eng.is_segment_blocked_by_keepout({105000, 105000}, {108000, 105000}, 100, 0, fcu, KeepoutQueryKind::Footprint, n_a));
        CHECK(eng.is_segment_blocked_by_keepout({105000, 105000}, {108000, 105000}, 100, 0, fcu, KeepoutQueryKind::Any, n_a));
        std::string vblk;
        CHECK(eng.is_via_blocked_by_keepout({105000, 105000}, 200.0, 0.0, (std::uint64_t{1} << fcu), n_a, &vblk));
        CHECK(vblk == "dis_all_kinds");

        // Parser diagnostics for unsupported disallow item, malformed bound, and unrecognized bound keyword
        std::vector<std::string> parse_errs;
        auto bad_rules = parse_dru_rules(R"DRU(
            (version 1)
            (rule "bad1" (constraint disallow mystery_obj))
            (rule "bad2" (constraint clearance bare_atom))
            (rule "bad3" (constraint clearance (median 0.2mm)))
        )DRU", nullptr, &parse_errs);
        CHECK(parse_errs.size() == 3);
        REQUIRE(bad_rules.size() == 3);
        CHECK(bad_rules[0].constraints.empty());
        CHECK(bad_rules[1].constraints.empty());
        CHECK(bad_rules[2].constraints.empty());
    }

    // 3. Escalation conservative peer/via/max_um bounds (exercises PairSameDiffPair, AttrCompareAttr, TypeMatch, FootprintMatch, via max_um)
    {
        KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
        KiCadDesignRules rules = make_test_rules();
        DruEngineConfig cfg;
        cfg.raw_dru_text = R"DRU(
            (version 1)
            (rule "dp_clr"
                (priority 30)
                (condition "AB.inDiffPair('USB*') && A.NetName != B.NetName && A.Layer == B.Layer")
                (constraint clearance (min 0.22mm) (max 0.40mm))
            )
            (rule "pad_fp_clr"
                (priority 20)
                (condition "A.NetName == 'SIG_A' && B.Type == 'Pad' && B.Reference == 'U1' && A.NetClass == B.NetClass")
                (constraint clearance (min 0.25mm) (max 0.35mm))
            )
            (rule "bga_via_bounds"
                (priority 20)
                (condition "A.insideArea('BGA_AREA')")
                (constraint via_diameter (min 0.50mm) (max 0.65mm))
                (constraint via_drill (min 0.25mm) (max 0.32mm))
                (constraint annular_width (min 0.09mm))
            )
        )DRU";
        auto eng = DruRuleEngine::compile(pcb, rules, cfg);
        REQUIRE(eng.ok());

        // USB_DP with empty peer exercises PairSameDiffPair + AttrCompareAttr + max_um clearance check!
        EscalationRequest dp_over_c;
        dp_over_c.net_name = "USB_DP";
        dp_over_c.requested_clearance_um = 500.0;  // exceeds 400 um max!
        CHECK_FALSE(eng.evaluate_escalation(dp_over_c).accepted);

        // SIG_A with empty peer exercises B.Type / B.Reference / A.NetClass == B.NetClass + via max_um!
        EscalationRequest over_vd;
        over_vd.net_name = "SIG_A";
        over_vd.requested_clearance_um = 260.0;
        over_vd.requested_via_diameter_um = 700.0;  // exceeds 650 um max in BGA_AREA!
        CHECK_FALSE(eng.evaluate_escalation(over_vd).accepted);

        EscalationRequest over_vdr;
        over_vdr.net_name = "SIG_A";
        over_vdr.requested_clearance_um = 260.0;
        over_vdr.requested_via_diameter_um = 650.0;
        over_vdr.requested_via_drill_um = 340.0;  // exceeds 320 um max in BGA_AREA!
        CHECK_FALSE(eng.evaluate_escalation(over_vdr).accepted);
    }
}

TEST_CASE("Keep-away groups separate nets whose rule signatures differ in one position", "[dru_rules][item220]") {
    const KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    const KiCadDesignRules rules = make_test_rules();
    using Kind = KeepAwaySelector::Kind;

    DruEngineConfig cfg;
    cfg.keep_away_rules = {
        {"a_b", {Kind::Net, "SIG_A"}, {Kind::Net, "SIG_B"}, 300.0, 0.0, 0.0},
        {"a_hv", {Kind::Net, "SIG_A"}, {Kind::Net, "HV_RAIL"}, 500.0, 0.0, 0.0},
        {"rf_b", {Kind::Net, "RF_50"}, {Kind::Net, "SIG_B"}, 700.0, 0.0, 0.0},
    };
    const auto eng = DruRuleEngine::compile(pcb, rules, cfg);
    REQUIRE(eng.ok());
    const auto hard = [](const DruRuleEngine& e, const char* a, const char* b) {
        const int na = e.net_index(a);
        const int nb = e.net_index(b);
        REQUIRE(na >= 0);
        REQUIRE(nb >= 0);
        CHECK(e.query_keep_away(na, nb).hard_clearance_um == e.query_keep_away(nb, na).hard_clearance_um);
        return e.query_keep_away(na, nb).hard_clearance_um;
    };
    CHECK(hard(eng, "SIG_A", "SIG_B") == 300.0);
    CHECK(hard(eng, "SIG_A", "HV_RAIL") == 500.0);
    CHECK(hard(eng, "RF_50", "SIG_B") == 700.0);
    CHECK(hard(eng, "HV_RAIL", "SIG_B") == 0.0);
    CHECK(hard(eng, "RF_50", "SIG_A") == 0.0);
    CHECK(hard(eng, "ANALOG_IN", "NOISY_CLK") == 0.0);

    // With no rule, each signature is empty and all nets are in one group.
    const auto plain = DruRuleEngine::compile(pcb, rules, DruEngineConfig{});
    REQUIRE(plain.ok());
    CHECK(hard(plain, "SIG_A", "SIG_B") == 0.0);
}

TEST_CASE("A pad without copper and without a hole is not an obstacle", "[dru_rules][item353]") {
    // KiCad footprints put paste apertures in pads of their own: no net, no copper, no drill.
    auto board = [](const std::string& pads) {
        return "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
               " (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (35 \"F.Paste\" user) (37 \"F.Mask\" user))\n"
               " (net 0 \"\") (net 1 \"SIG\")\n"
               " (footprint \"Test:D\" (layer \"F.Cu\") (at 5 5) (property \"Reference\" \"D1\")\n"
               "  (pad \"1\" smd rect (at 0 0) (size 0.3 0.5) (layers \"F.Cu\" \"F.Mask\") (net 1 \"SIG\"))\n" +
               pads + " ))\n";
    };
    auto compile = [&](const std::string& pads) {
        DruEngineConfig cfg;
        cfg.raw_dru_text = "(version 1)";
        return DruRuleEngine::compile(read_kicad_pcb(board(pads)), make_test_rules(), cfg);
    };
    const Vec2 center{5000.0, 5000.0};
    auto clear_at = [&](const DruRuleEngine& eng, const char* layer) {
        return eng.check_netless_pad_and_hole_clearance(center, center, 50.0, eng.layer_index(layer),
                                                        eng.net_index("SIG"));
    };

    for (const char* layers : {"\"F.Paste\"", "\"F.Mask\"", "\"F.Paste\" \"F.Mask\""}) {
        INFO("layers " << layers);
        const auto eng = compile(std::string("  (pad \"\" smd rect (at 0 0) (size 0.36 0.56) (layers ") + layers + "))\n");
        REQUIRE(eng.ok());
        CHECK(eng.netless_pad_obstacles().empty());
        CHECK(clear_at(eng, "F.Cu").clear);
        CHECK(clear_at(eng, "B.Cu").clear);
    }

    // Copper on one layer blocks that layer only.
    const auto copper = compile("  (pad \"\" smd rect (at 0 0) (size 0.36 0.56) (layers \"F.Cu\" \"F.Paste\"))\n");
    REQUIRE(copper.netless_pad_obstacles().size() == 1);
    CHECK(copper.netless_pad_obstacles()[0].has_copper);
    CHECK_FALSE(clear_at(copper, "F.Cu").clear);
    CHECK(clear_at(copper, "B.Cu").clear);

    // A hole blocks each layer. Only a plated hole has copper around it.
    for (const std::string type : {"thru_hole", "np_thru_hole"}) {
        INFO("type " << type);
        const auto hole = compile(std::string("  (pad \"\" ") + type +
                                  " circle (at 0 0) (size 1 1) (drill 1) (layers \"*.Mask\"))\n");
        REQUIRE(hole.netless_pad_obstacles().size() == 1);
        CHECK(hole.netless_pad_obstacles()[0].has_copper == (type == "thru_hole"));
        for (const char* layer : {"F.Cu", "B.Cu"}) {
            const auto hit = clear_at(hole, layer);
            CHECK_FALSE(hit.clear);
            CHECK_THAT(hit.obstacle_label, ContainsSubstring(type == "thru_hole" ? "netless_pad:D1." : "mounting_hole:D1."));
        }
    }
}

TEST_CASE("The copper of a pad without a net blocks the layers that KiCad gives it", "[dru_rules][item353]") {
    struct Case {
        const char* pad;
        std::vector<std::string> blocked;  // the layers with copper in KiCad 10.0.9
    };
    const std::vector<std::string> each{"F.Cu", "In1.Cu", "In2.Cu", "B.Cu"};
    const Case cases[] = {
        {"np_thru_hole circle (at 0 0) (size 1.4 1.4) (drill 0.4) (layers \"*In.Cu\")", {"In1.Cu", "In2.Cu"}},
        {"np_thru_hole circle (at 0 0) (size 1.4 1.4) (drill 0.4)", each},
        {"smd custom (at 0 0) (size 0.2 0.2) (layers \"*In.Cu\")"
         " (primitives (gr_rect (start -0.1 0) (end 0.1 0.7) (width 0) (fill yes)))", {"In1.Cu", "In2.Cu"}},
        {"smd circle (at 0 0) (size 1.4 1.4) (layers \"*In.Cu\")", {"In1.Cu", "In2.Cu"}},
        {"smd circle (at 0 0) (size 1.4 1.4) (layers \"F.Cu\" \"In2.Cu\")", {"F.Cu", "In2.Cu"}},
        {"thru_hole circle (at 0 0) (size 1.4 1.4) (drill 0.4) (layers \"*.Mask\")", each},
        {"thru_hole circle (at 0 0) (size 1.4 1.4) (drill 0.4) (layers \"F.Cu\" \"*.Mask\")", each},
        {"smd circle (at 0 0) (size 1.4 1.4)", each},
        {"smd circle (at 0 0) (size 1.4 1.4) (layers)", {}},
        {"connect circle (at 0 0) (size 1.4 1.4) (layers \"F.Mask\")", {}},
        // The board does not have this layer. The router cannot place the copper, so it blocks each layer.
        {"smd circle (at 0 0) (size 1.4 1.4) (layers \"In9.Cu\")", each},
    };
    for (const auto& c : cases) {
        INFO(c.pad);
        const KiCadPcb pcb = read_kicad_pcb(
            std::string("(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
                        " (layers (0 \"F.Cu\" signal) (4 \"In1.Cu\" signal) (6 \"In2.Cu\" signal) (2 \"B.Cu\" signal)"
                        " (37 \"F.Mask\" user) (39 \"B.Mask\" user))\n (net 0 \"\") (net 1 \"SIG\")\n"
                        " (footprint \"T:P\" (layer \"F.Cu\") (at 5 5) (property \"Reference\" \"P1\") (pad \"1\" ") +
            c.pad + ")))\n");
        DruEngineConfig cfg;
        cfg.raw_dru_text = "(version 1)";
        const auto eng = DruRuleEngine::compile(pcb, make_test_rules(), cfg);
        REQUIRE(eng.ok());
        CHECK(eng.netless_pad_obstacles().size() == (c.blocked.empty() ? 0u : 1u));
        if (std::string_view(c.pad).starts_with("np_thru_hole") || std::string_view(c.pad).starts_with("smd custom")) {
            const auto native = build_router_board_from_kicad_pcb(pcb, extract_placement_board(pcb));
            REQUIRE(native.pads.size() == 1);
            CHECK(native.pads.front().net == -1);
            for (const auto& layer : each) {
                const bool blocked = std::count(c.blocked.begin(), c.blocked.end(), layer) != 0;
                const auto& shapes = native.pads.front().copper;
                CHECK(std::any_of(shapes.begin(), shapes.end(), [&](const auto& copper) {
                    return copper.layer == eng.layer_index(layer) && dist_point_shape({5000, -5600}, copper.shape) <= 0;
                }) == blocked);
            }
        }
        // The track crosses the copper of the pad, but not its hole.
        const Vec2 a{3000.0, 5600.0}, b{7000.0, 5600.0};
        for (const auto& layer : each) {
            INFO(layer);
            const bool blocked = std::count(c.blocked.begin(), c.blocked.end(), layer) != 0;
            const auto hit = eng.check_netless_pad_and_hole_clearance(a, b, 50.0, eng.layer_index(layer),
                                                                      eng.net_index("SIG"));
            CHECK((hit.obstacle_label == "netless_pad:P1.1") == blocked);
        }
    }

    // A hole in a pad without copper stays an obstacle, whatever the type of the pad is.
    const KiCadPcb pcb = read_kicad_pcb(
        "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
        " (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (37 \"F.Mask\" user))\n (net 0 \"\") (net 1 \"SIG\")\n"
        " (footprint \"T:P\" (layer \"F.Cu\") (at 5 5) (property \"Reference\" \"P1\")\n"
        "  (pad \"1\" smd circle (at 0 0) (size 1 1) (drill 0.4) (layers \"F.Mask\"))))\n");
    const auto eng = DruRuleEngine::compile(pcb, make_test_rules(), DruEngineConfig{});
    REQUIRE(eng.netless_pad_obstacles().size() == 1);
    CHECK_FALSE(eng.netless_pad_obstacles()[0].has_copper);
    CHECK_THAT(eng.check_netless_pad_and_hole_clearance({5000, 5000}, {5000, 5000}, 50.0, eng.layer_index("B.Cu"),
                                                        eng.net_index("SIG")).obstacle_label,
               ContainsSubstring("drill_hole:P1.1"));
}

TEST_CASE("A net comparison gives the KiCad result for an item without a net", "[dru_rules][item353]") {
    const KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    auto compile = [&](const std::string& condition, const std::string& kind) {
        DruEngineConfig cfg;
        cfg.raw_dru_text = "(version 1)\n(rule \"r\" (condition \"" + condition + "\") (constraint " + kind + " (min 0.9mm)))";
        return DruRuleEngine::compile(pcb, make_test_rules(), cfg);
    };
    for (const std::string name : {"Net", "NetName"}) {
        for (const std::string op : {" != ", " == "}) {
            const std::string condition = "A." + name + op + "B." + name;
            INFO(condition);
            const auto eng = compile(condition, "clearance");
            REQUIRE(eng.ok());
            CHECK(eng.warnings().empty());
            auto applies = [&](int net_a, int net_b) {
                ClearanceQuery q;
                q.net_a = net_a;
                q.net_b = net_b;
                q.layer_idx = eng.layer_index("F.Cu");
                return eng.query_clearance(q).effective_um == Approx(900.0);
            };
            // An item without a net differs from each net, and equals a different item without a net.
            const int sig = eng.net_index("SIG_A");
            CHECK(applies(sig, -1) == (op == " != "));
            CHECK(applies(-1, sig) == (op == " != "));
            CHECK(applies(-1, -1) == (op == " == "));

            // A track near the pad H1.2, which has no net: the gap is 0.6 mm.
            const Vec2 a{58000.0, 51700.0}, b{62000.0, 51700.0};
            const auto near = eng.check_netless_pad_and_hole_clearance(a, b, 100.0, eng.layer_index("F.Cu"), sig);
            CHECK(near.clear == (op == " == "));

            // hole_to_hole applies two-net comparisons; hole_clearance still warns.
            {
                const auto h2h = compile(condition, "hole_to_hole");
                REQUIRE(h2h.ok());
                CHECK(h2h.warnings().empty());
                const bool want_diff = (op == " != ");
                CHECK((h2h.query_hole_to_hole(0, Vec2{0, 0}, Vec2{1000, 0}, false).effective_um >= 900.0) == want_diff);
                CHECK((h2h.query_hole_to_hole(0, Vec2{0, 0}, Vec2{1000, 0}, true).effective_um >= 900.0) == !want_diff);
                CHECK(h2h.query_hole_to_hole(0, Vec2{0, 0}, Vec2{1000, 0}).effective_um < 900.0);
            }
            {
                const auto hclr = compile(condition, "hole_clearance");
                REQUIRE(hclr.ok());
                REQUIRE(hclr.warnings().size() == 1);
                CHECK_THAT(hclr.warnings()[0], ContainsSubstring("rule 'r': hole_clearance is not applied in full"));
                CHECK(hclr.query_hole_clearance(sig, 0, Vec2{0, 0}).effective_um < 900.0);
            }
        }
    }
    const auto nested = compile("A.NetClass == 'HV' && !(B.Net == A.Net)", "hole_clearance");
    REQUIRE(nested.warnings().size() == 1);
    CHECK(compile("A.NetClass == 'HV'", "hole_clearance").warnings().empty());
}

TEST_CASE("A.Net and B.Net compare nets as A.NetName and B.NetName do", "[dru_rules][item353]") {
    const KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    auto compile = [&](const std::string& condition) {
        DruEngineConfig cfg;
        cfg.raw_dru_text = "(version 1)\n(rule \"r\" (condition \"" + condition +
                           "\") (constraint clearance (min 0.9mm)) (constraint hole_to_hole (min 0.8mm)))";
        return DruRuleEngine::compile(pcb, make_test_rules(), cfg);
    };
    const std::pair<const char*, const char*> same[] = {
        {"A.Net != B.Net", "A.NetName != B.NetName"},
        {"A.Net == B.Net", "A.NetName == B.NetName"},
        {"B.Net != A.Net", "B.NetName != A.NetName"},
        {"!(A.Net == B.Net)", "!(A.NetName == B.NetName)"},
        {"a.net != b.NET", "A.NetName != B.NetName"},
        {"A.Net != B.Net && A.NetClass == 'HV'", "A.NetName != B.NetName && A.NetClass == 'HV'"},
    };
    for (const auto& [code, name] : same) {
        INFO(code);
        const auto a = compile(code), b = compile(name);
        REQUIRE(a.ok());
        REQUIRE(b.ok());
        const int fcu = a.layer_index("F.Cu");
        for (const char* na : {"SIG_A", "SIG_B", "HV_RAIL"}) {
            for (const char* nb : {"SIG_A", "SIG_B", "HV_RAIL"}) {
                ClearanceQuery q;
                q.net_a = a.net_index(na);
                q.net_b = a.net_index(nb);
                q.layer_idx = fcu;
                CHECK(a.query_clearance(q).effective_um == b.query_clearance(q).effective_um);
            }
        }
        CHECK(a.query_hole_to_hole(fcu).effective_um == b.query_hole_to_hole(fcu).effective_um);
    }

    // The rule applies to two nets and not to one net.
    const auto diff = compile("A.Net != B.Net");
    ClearanceQuery q;
    q.net_a = diff.net_index("SIG_A");
    q.net_b = diff.net_index("SIG_B");
    q.layer_idx = diff.layer_index("F.Cu");
    CHECK(diff.query_clearance(q).effective_um == Approx(900.0));
    q.net_b = q.net_a;
    CHECK(diff.query_clearance(q).effective_um < 900.0);

    // In KiCad, A.Net is a number. It never equals a name, so each other use is an error here.
    for (const char* bad : {"A.Net == 'SIG_A'", "'SIG_A' != B.Net", "A.Net == B.NetName", "A.NetName != B.Net",
                            "A.Net == A.Net", "A.Net == B.NetClass"}) {
        INFO(bad);
        const auto eng = compile(bad);
        CHECK_FALSE(eng.ok());
        REQUIRE_FALSE(eng.errors().empty());
        CHECK_THAT(eng.errors().front(), ContainsSubstring("NetName"));
    }
    CHECK(extract_dru_condition_net_selectors("A.Net != B.Net").empty());
    CHECK(extract_dru_condition_net_selectors("A.Net == 'SIG_A'").empty());
}

namespace {

// The check without an index: it resolves the rules of each obstacle, as the engine did before item 354.
HoleClearanceCheck linear_obstacle_check(const DruRuleEngine& eng, Vec2 a, Vec2 b, double half_width, int layer,
                                         int net) {
    HoleClearanceCheck res;
    const double hw = std::max(0.0, half_width);
    auto overlap = [](const Box& p, const Box& q) {
        return !p.empty() && !q.empty() && p.x1 >= q.x0 - 1e-6 && q.x1 >= p.x0 - 1e-6 && p.y1 >= q.y0 - 1e-6 &&
               q.y1 >= p.y0 - 1e-6;
    };
    // Returns true when the obstacle ends the check.
    auto test = [&](const Shape& shape, double req, const std::string& label) {
        ++res.rule_queries;
        Box box;
        box.add(a);
        box.add(b);
        if (!overlap(box.inflated(hw + req + 1e-6), shape.bbox())) return false;
        const double gap = dist_segment_shape(a, b, shape) - hw;
        res.min_gap_um = std::min(res.min_gap_um, gap);
        if (!(gap < req - kZeroGap)) return false;
        res.clear = false;
        res.required_um = req;
        res.obstacle_label = label;
        return true;
    };
    for (const auto& obs : eng.netless_pad_obstacles()) {
        const std::string name = obs.footprint_ref + "." + obs.pad_number;
        if (obs.has_copper && (layer < 0 || (obs.layer_mask & (std::uint64_t{1} << layer)) != 0)) {
            ClearanceQuery q{
                .net_a = net,
                .net_b = -1,
                .layer_idx = layer,
                .type_a = DruItemType::Track,
                .type_b = obs.pad_type == "thru_hole" ? DruItemType::PTH : DruItemType::Pad,
                .point_um = std::nullopt,
                .segment_um = std::make_pair(a, b),
                .pad_uuid_a = {},
                .pad_uuid_b = obs.uuid,
                .footprint_ref_a = {},
                .footprint_ref_b = obs.footprint_ref,
                .point_b_um = obs.position_um,
                .segment_b_um = std::nullopt,
                .layer_mask_a = 0,
                .layer_mask_b = 0,
                .single_net = false,
            };
            const double req = std::max(obs.copper_clearance_um, eng.query_clearance(q).effective_um);
            if (test(obs.copper_shape, req, "netless_pad:" + name)) return res;
        }
        if (obs.drill_um > 0.0) {
            const DruItemType type = obs.pad_type == "np_thru_hole" ? DruItemType::NPTH : DruItemType::PTH;
            const double req = std::max(obs.hole_clearance_um,
                                        eng.query_hole_clearance(net, layer, obs.hole_position_um, type, std::nullopt,
                                                                 std::make_pair(a, b)).effective_um);
            if (test(obs.hole_shape, req, (obs.is_mounting_hole ? "mounting_hole:" : "drill_hole:") + name)) return res;
        }
    }
    return res;
}

}  // namespace

TEST_CASE("The obstacle index gives the result of the linear check with fewer rule lookups", "[dru_rules][item354]") {
    std::mt19937 rng(354);
    auto real = [&](double lo, double hi) { return std::uniform_real_distribution<double>(lo, hi)(rng); };
    auto pick = [&](int n) { return static_cast<int>(rng() % static_cast<unsigned>(n)); };
    auto board = [&](int parts, double size_mm, const std::string& pad_clearance) {
        std::ostringstream os;
        os << "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
              " (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (35 \"F.Paste\" user))\n"
              " (net 0 \"\") (net 1 \"SIG\") (net 2 \"HV\")\n";
        for (int i = 0; i < parts; ++i) {
            os << " (footprint \"T:P\" (layer \"F.Cu\") (at " << real(0, size_mm) << ' ' << real(0, size_mm) << ' '
               << 15 * pick(24) << ") (property \"Reference\" \"" << (pick(3) ? "U" : "J") << i << "\")\n";
            const double w = real(0.2, 4), h = real(0.2, 2);
            const std::string end = (pick(3) ? "" : pad_clearance) + ")\n";
            switch (pick(4)) {
                case 0:
                    os << "  (pad \"1\" smd rect (at 0 0) (size " << w << ' ' << h << ") (layers \"F.Cu\")" << end;
                    break;
                case 1:
                    os << "  (pad \"1\" smd oval (at 0.5 0) (size " << w << ' ' << h << ") (layers \"B.Cu\")" << end;
                    break;
                case 2:
                    os << "  (pad \"1\" thru_hole circle (at 0 0) (size " << h + 0.5 << ' ' << h + 0.5 << ") (drill "
                       << h << ") (layers \"*.Cu\")" << end;
                    break;
                default:
                    os << "  (pad \"\" np_thru_hole oval (at 0 0) (size " << w << ' ' << h << ") (drill oval " << w
                       << ' ' << h << ") (layers \"*.Cu\")" << end;
            }
            os << " )\n";
        }
        return os.str() + ")\n";
    };
    // Each case has one clearance that is wider than each default of the board.
    struct Case {
        const char* rules;
        const char* pad_clearance;
        double hole_ring_um;
    };
    const Case cases[] = {
        {"(version 1)", "", 0.0},
        {"(version 1)\n(rule \"hv\" (condition \"A.NetName == 'HV'\") (constraint clearance (min 2.5mm)))", "", 0.0},
        {"(version 1)\n(rule \"hv\" (condition \"A.NetName == 'HV'\") (constraint hole_clearance (min 3mm)))", "", 0.0},
        {"(version 1)\n(rule \"far\" (condition \"A.NetName == 'SIG' && B.memberOfFootprint('J*')\")\n"
         "  (constraint clearance (opt 1.7mm)))", "", 0.0},
        {"(version 1)", " (clearance 2.2)", 0.0},
        {"(version 1)", "", 2000.0},
    };
    const double inf = std::numeric_limits<double>::infinity();
    long indexed = 0, linear = 0;
    int blocked = 0, clear = 0;
    for (const auto& [parts, size_mm] : {std::pair{1, 5.0}, {7, 20.0}, {60, 30.0}, {300, 120.0}}) {
        for (const Case& c : cases) {
            DruEngineConfig cfg;
            cfg.raw_dru_text = c.rules;
            cfg.default_mounting_hole_ring_um = c.hole_ring_um;
            const auto eng = DruRuleEngine::compile(read_kicad_pcb(board(parts, size_mm, c.pad_clearance)), make_test_rules(), cfg);
            REQUIRE(eng.ok());
            REQUIRE(eng.netless_pad_obstacles().size() == static_cast<std::size_t>(parts));
            auto compare = [&](Vec2 a, Vec2 b, double hw, int layer, int net) {
                const auto got = eng.check_netless_pad_and_hole_clearance(a, b, hw, layer, net);
                const auto want = linear_obstacle_check(eng, a, b, hw, layer, net);
                INFO(a.x << ' ' << a.y << " to " << b.x << ' ' << b.y << " hw " << hw << " layer " << layer);
                REQUIRE(got.clear == want.clear);
                REQUIRE(got.min_gap_um == want.min_gap_um);
                REQUIRE(got.required_um == want.required_um);
                REQUIRE(got.obstacle_label == want.obstacle_label);
                REQUIRE(got.rule_queries <= want.rule_queries);
                ++(got.clear ? clear : blocked);
                if (parts == 300) indexed += got.rule_queries, linear += want.rule_queries;
            };
            const double um = size_mm * 1000;
            const int nets[] = {-1, eng.net_index("SIG"), eng.net_index("HV")};
            for (int i = 0; i < 800; ++i) {
                const Vec2 a{real(-0.2 * um, 1.2 * um), real(-0.2 * um, 1.2 * um)};
                const double reach = i % 10 ? 300.0 : um;  // most tracks of a search are short
                const Vec2 b = i % 5 ? a + Vec2{real(-reach, reach), real(-reach, reach)} : a;
                compare(a, b, i % 7 ? real(0, 400) : 0.0, pick(3) - 1, nets[pick(3)]);
            }
            for (const Vec2 a : {Vec2{inf, 0}, {-inf, inf}, {std::nan(""), 0}, {1e12, -1e12}, {0, 0}}) {
                for (const double hw : {-5.0, 0.0, 1e9, inf}) compare(a, {1000, 1000}, hw, 0, nets[1]);
            }
        }
    }
    CHECK(blocked > 1000);
    CHECK(clear > 1000);
    INFO("rule lookups: " << indexed << " with the index, " << linear << " without");
    CHECK(indexed * 20 < linear);
}

TEST_CASE("An obstacle with an extreme clearance blocks each track", "[dru_rules][item354]") {
    // Four pads with usual clearances and one with an extreme value. 1e306 mm is infinite in um.
    const std::string value = GENERATE("8e304", "1e305", "1.7e305", "1e306", "1e308");
    const bool rule = GENERATE(false, true);
    if (rule && value.back() != '5' && value != "8e304") return;  // The rule reader refuses an infinite value.
    std::ostringstream os;
    os << "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n"
          " (net 0 \"\") (net 1 \"SIG\")\n";
    for (int i = 0; i < 5; ++i)
        os << " (footprint \"T:P\" (layer \"F.Cu\") (at " << 10 + 20 * i << " 10) (property \"Reference\" \"" << (i == 3 ? "J" : "U")
           << i << "\")\n  (pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\")"
           << (i == 3 && !rule ? " (clearance " + value + ")" : "") << "))\n";
    DruEngineConfig cfg;
    cfg.raw_dru_text = "(version 1)";
    if (rule) cfg.raw_dru_text += "\n(rule \"far\" (condition \"B.memberOfFootprint('J*')\") (constraint clearance (min " + value + "mm)))";
    const auto eng = DruRuleEngine::compile(read_kicad_pcb(os.str() + ")\n"), make_test_rules(), cfg);
    INFO(value << " rule " << rule);
    REQUIRE(eng.ok());
    REQUIRE(eng.netless_pad_obstacles().size() == 5);
    const double inf = std::numeric_limits<double>::infinity();
    for (const Vec2 at : {Vec2{20000, 10000}, {0, 0}, {95000, 40000}, {-1e8, 3e7}, {1e12, -1e12}, {inf, 0}}) {
        const auto got = eng.check_netless_pad_and_hole_clearance(at, at, 100.0, 0, 1);
        const auto want = linear_obstacle_check(eng, at, at, 100.0, 0, 1);
        INFO(at.x << ' ' << at.y);
        CHECK(got.clear == want.clear);
        CHECK(got.obstacle_label == want.obstacle_label);
        CHECK(got.required_um == want.required_um);
        if (std::isfinite(at.x)) CHECK(got.obstacle_label == "netless_pad:J3.1");
    }
}

TEST_CASE("An obstacle outside its reach needs no rule lookup", "[dru_rules][item354]") {
    // One plated hole: the copper has a radius of 0.5 mm. The largest clearance is 0.5 mm.
    const auto eng = DruRuleEngine::compile(
        read_kicad_pcb("(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
                       " (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n (net 0 \"\") (net 1 \"SIG\")\n"
                       " (footprint \"T:P\" (layer \"F.Cu\") (at 10 10) (property \"Reference\" \"J1\")\n"
                       "  (pad \"1\" thru_hole circle (at 0 0) (size 1 1) (drill 0.6) (layers \"*.Cu\"))))\n"),
        make_test_rules(), {});
    REQUIRE(eng.ok());
    REQUIRE(eng.netless_pad_obstacles().size() == 1);
    auto lookups = [&](double x) {
        return eng.check_netless_pad_and_hole_clearance({x, 10000}, {x, 10000}, 100.0, 0, 1).rule_queries;
    };
    CHECK(lookups(10900) == 1);  // in the reach of the copper, but not of the hole
    CHECK(lookups(14000) == 0);
}


TEST_CASE("hole_to_hole rules distinguish same net and different nets", "[dru_rules][item358]") {
    const KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    KiCadDesignRules rules = make_test_rules();
    rules.board_rules.min_hole_to_hole_um = 254.0;

    auto compile = [&](const std::string& dru_text) {
        DruEngineConfig cfg;
        cfg.raw_dru_text = dru_text;
        return DruRuleEngine::compile(pcb, rules, cfg);
    };

    const auto plain = compile("(version 1)\n");
    REQUIRE(plain.ok());
    CHECK_FALSE(plain.net_hole_distances().has_value());
    CHECK(plain.hole_to_hole_bound_um() == Approx(254.0));

    const auto diff = compile("(version 1)\n"
                              "(rule \"diff_holes\" (condition \"A.Net != B.Net\")\n"
                              "  (constraint hole_to_hole (min 0.5mm)))\n");
    REQUIRE(diff.ok());
    CHECK(diff.warnings().empty());
    CHECK(diff.hole_to_hole_bound_um() == Approx(500.0));
    const auto d_net = diff.net_hole_distances();
    REQUIRE(d_net.has_value());
    CHECK(d_net->same_um == Approx(254.0));
    CHECK(d_net->other_um == Approx(500.0));
    CHECK(diff.query_hole_to_hole(0, std::nullopt, std::nullopt, true).effective_um == Approx(254.0));
    CHECK(diff.query_hole_to_hole(0, std::nullopt, std::nullopt, false).effective_um == Approx(500.0));
    CHECK(diff.query_hole_to_hole(0, std::nullopt, std::nullopt, std::nullopt).effective_um == Approx(254.0));

    // At 650 um center-to-center with 300 um drills, the wall gap is 350 um:
    // legal for same net (>= 254 um) and illegal for different nets (< 500 um).
    CHECK(diff.check_hole_to_hole_spacing({0, 0}, 300.0, {650, 0}, 300.0, 0, true).clear);
    CHECK_FALSE(diff.check_hole_to_hole_spacing({0, 0}, 300.0, {650, 0}, 300.0, 0, false).clear);
    CHECK(diff.check_hole_to_hole_spacing({0, 0}, 300.0, {800, 0}, 300.0, 0, false).clear);

    // State fingerprint distinguishes a different-net hole rule from no rule and from a wider rule.
    const auto wider = compile("(version 1)\n"
                               "(rule \"diff_holes\" (condition \"A.Net != B.Net\")\n"
                               "  (constraint hole_to_hole (min 0.6mm)))\n");
    REQUIRE(wider.ok());
    CHECK(diff.state_fingerprint() != plain.state_fingerprint());
    CHECK(diff.state_fingerprint() != wider.state_fingerprint());

    // Equivalent negated form !(A.Net == B.Net) matches the same distances.
    const auto neg = compile("(version 1)\n"
                             "(rule \"diff_holes\" (condition \"!(A.Net == B.Net)\")\n"
                             "  (constraint hole_to_hole (min 0.5mm)))\n");
    REQUIRE(neg.ok());
    REQUIRE(neg.net_hole_distances().has_value());
    CHECK(neg.net_hole_distances()->same_um == Approx(254.0));
    CHECK(neg.net_hole_distances()->other_um == Approx(500.0));

    // The router applies a rule only if the two nets decide the result. Each other rule that compares two nets
    // gives a warning, and the check does not apply it, because the search does not know it.
    const std::string nets = "A.Net != B.Net";
    struct Case { std::string condition; bool applied; };
    for (const Case& c : {Case{nets + " && A.Type == 'Via'", true},
                          Case{nets + " && (A.Type == 'Via' || B.Type == 'Pad')", true},
                          Case{nets + " && A.Type != 'Track'", true},
                          Case{nets + " && A.Type == 'Via' && B.Type == 'Via'", false},
                          Case{nets + " && A.Type == B.Type", false},
                          Case{nets + " && A.Type == 'Pad'", false},
                          Case{nets + " && A.Type == 'Hole'", false},
                          Case{nets + " && A.NetClass == 'Default'", false},
                          Case{nets + " && A.NetName == '*'", false},
                          Case{nets + " || A.NetName == 'no such net'", false},
                          Case{nets + " && A.Layer == 'F.Cu'", false}}) {
        INFO(c.condition);
        const auto engine = compile("(version 1)\n(rule \"r\" (condition \"" + c.condition +
                                    "\") (constraint hole_to_hole (min 0.5mm)))\n");
        REQUIRE(engine.ok());
        CHECK(engine.net_hole_distances().has_value() == c.applied);
        CHECK(engine.warnings().size() == (c.applied ? 0u : 1u));
        const double other = c.applied ? 500.0 : 254.0;
        CHECK(engine.query_hole_to_hole(0, std::nullopt, std::nullopt, false).effective_um == Approx(other));
        CHECK(engine.query_hole_to_hole(0, Vec2{0, 0}, Vec2{650, 0}, false).effective_um == Approx(other));
        CHECK(engine.query_hole_to_hole(0, Vec2{0, 0}, Vec2{650, 0}, true).effective_um == Approx(254.0));
    }
}

TEST_CASE("Only board-wide hole rules set a global distance", "[dru_rules][item391]") {
    const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20241229) (layers (0 "F.Cu" signal) (2 "B.Cu" signal))))");
    DruEngineConfig cfg;
    RuleAreaSpec area;
    area.name = "Z";
    area.outline_um = {{0, 0}, {10000, 0}, {10000, 10000}, {0, 10000}};
    cfg.extra_rule_areas = {area};
    cfg.raw_dru_text = R"dru((version 1)
        (rule "all" (constraint hole_to_hole (min 0.4mm)))
        (rule "different" (condition "A.Net != B.Net") (constraint hole_to_hole (min 0.6mm)))
        (rule "local" (condition "A.intersectsArea('Z')") (constraint hole_to_hole (min 0.8mm))))dru";
    const auto engine = DruRuleEngine::compile(pcb, {}, cfg);
    REQUIRE(engine.ok());
    REQUIRE(engine.warnings().empty());
    REQUIRE(engine.net_hole_distances());
    CHECK(engine.net_hole_distances()->same_um == 400);
    CHECK(engine.net_hole_distances()->other_um == 600);
    const Vec2 edge{10000, 5000}, outside{11000, 5000}, far{12000, 5000};
    for (bool same : {true, false}) {
        CHECK(engine.query_hole_to_hole(0, outside, far, same).effective_um == (same ? 400 : 600));
        CHECK(engine.query_hole_to_hole(0, edge, outside, same).effective_um == 800);
        CHECK(engine.query_hole_to_hole(0, outside, edge, same).effective_um == 800);
    }
    cfg.raw_dru_text = R"dru((version 1)
        (rule "unsupported" (condition "A.NetName == 'N5' || A.intersectsArea('Z')")
            (constraint hole_to_hole (min 0.8mm))))dru";
    const auto unsupported = DruRuleEngine::compile(pcb, {}, cfg);
    REQUIRE(unsupported.ok());
    REQUIRE_FALSE(unsupported.warnings().empty());
    CHECK_THAT(unsupported.warnings().front(), ContainsSubstring("unsupported"));
    CHECK_FALSE(unsupported.net_hole_distances());
    CHECK(unsupported.query_hole_to_hole(0, edge, outside, false).effective_um < 800);
}

TEST_CASE("KiCad 10 predicates, negated-B isolation, and per-pair clearance bounds", "[dru_rules][handover]") {
    const std::string pcb_text = R"((kicad_pcb (version 20241229) (generator "test")
  (layers
    (0 "F.Cu" signal)
    (31 "B.Cu" signal)
    (46 "F.CrtYd" user))
  (net 0 "")
  (net 1 "ISO_A")
  (net 2 "ISO_B")
  (net 3 "CTRL_A")
  (net 4 "CTRL_B")
  (footprint "Test:U1" (layer "F.Cu") (at 10 10)
    (property "Reference" "U1")
    (fp_rect (start -2 -2) (end 2 2) (layer "F.CrtYd"))
    (pad "1" thru_hole circle (at -1 0) (size 1.2 1.2) (drill 0.6) (layers "*.Cu") (net 1 "ISO_A") (uuid "pad-pth-1"))
    (pad "2" np_thru_hole circle (at 1 0) (size 1.0 1.0) (drill 1.0) (layers "*.Cu") (uuid "pad-npth-2"))
    (pad "3" smd rect (at 0 1) (size 0.6 0.6) (layers "F.Cu") (net 3 "CTRL_A") (property pad_prop_castellated) (uuid "pad-cast-3")))
))";
    const KiCadPcb pcb = read_kicad_pcb(pcb_text);
    KiCadDesignRules dr;
    dr.board_rules.min_clearance_um = 200.0;

    SECTION("A.isPlated, A.Pad_Type, A.Fabrication_Property, and B.intersectsCourtyard compile and evaluate") {
        DruEngineConfig cfg;
        cfg.raw_dru_text = R"DRU((version 2)
(rule "PTH hole sizes"
    (constraint hole_size (min 0.2mm) (max 6.35mm))
    (condition "A.isPlated() || (A.Type == 'pad' && !A.isPlated())"))
(rule "Castellated"
    (constraint hole_size (min 0.6mm))
    (condition "A.Type == 'pad' && A.Fabrication_Property == 'Castellated pad'"))
(rule "NPTH mech"
    (constraint hole_size (min 6.35mm) (max 8.4mm))
    (condition "A.Type == 'pad' && A.Pad_Type == 'NPTH, mechanical'"))
(rule "Courtyard rule"
    (constraint clearance (min 0.9mm))
    (condition "A.NetName == 'ISO_A' && B.intersectsCourtyard('U1')"))
(rule "Plated pad rule"
    (constraint clearance (min 0.5mm))
    (condition "A.Type == 'pad' && A.isPlated() && B.Type == 'track'"))
)DRU";
        const DruRuleEngine eng = DruRuleEngine::compile(pcb, dr, cfg);
        REQUIRE(eng.ok());
        CHECK_FALSE(eng.has_fatal_errors());

        const int fcu = eng.layer_index("F.Cu");
        const int n_iso = eng.net_index("ISO_A");
        const int n_ctrl = eng.net_index("CTRL_A");

        ClearanceQuery q_in;
        q_in.net_a = n_iso;
        q_in.net_b = n_ctrl;
        q_in.layer_idx = fcu;
        q_in.point_um = Vec2{10000.0, 10000.0};
        q_in.point_b_um = Vec2{10500.0, 10500.0};
        CHECK(eng.query_clearance(q_in).effective_um == Approx(900.0));

        ClearanceQuery q_out = q_in;
        q_out.point_um = Vec2{30000.0, 30000.0};
        q_out.point_b_um = Vec2{30500.0, 30500.0};
        CHECK(eng.query_clearance(q_out).effective_um == Approx(200.0));

        ClearanceQuery q_pth;
        q_pth.net_a = n_ctrl;
        q_pth.net_b = n_iso;
        q_pth.layer_idx = fcu;
        q_pth.type_a = DruItemType::Track;
        q_pth.type_b = DruItemType::PTH;
        q_pth.pad_uuid_b = "pad-pth-1";
        q_pth.point_um = Vec2{30000.0, 30000.0};
        CHECK(eng.query_clearance(q_pth).effective_um == Approx(500.0));

        ClearanceQuery q_npth = q_pth;
        q_npth.type_b = DruItemType::NPTH;
        q_npth.pad_uuid_b = "pad-npth-2";
        CHECK(eng.query_clearance(q_npth).effective_um == Approx(200.0));

        // The router has the item kind, while native board checks also have a UUID.
        ClearanceQuery q_smd = q_pth;
        q_smd.type_b = DruItemType::Pad;
        q_smd.pad_uuid_b = "pad-cast-3";
        CHECK(eng.query_clearance(q_smd).effective_um == Approx(200.0));
        q_smd.pad_uuid_b.clear();
        CHECK(eng.query_clearance(q_smd).effective_um == Approx(200.0));
        q_pth.pad_uuid_b.clear();
        CHECK(eng.query_clearance(q_pth).effective_um == Approx(500.0));
    }

    SECTION("Unsupported KiCad condition functions are non-fatal, while syntax errors remain fatal") {
        DruEngineConfig non_fatal_cfg;
        non_fatal_cfg.raw_dru_text = R"DRU((version 2)
(rule "Future predicate"
    (constraint clearance (min 0.5mm))
    (condition "A.hasComponentClass('HV')"))
(rule "Ignored creepage"
    (constraint creepage (min 8.0mm))
    (condition "A.unknownFutureProp == 'x'"))
)DRU";
        const DruRuleEngine nf = DruRuleEngine::compile(pcb, dr, non_fatal_cfg);
        CHECK_FALSE(nf.ok());
        CHECK_FALSE(nf.has_fatal_errors());

        DruEngineConfig fatal_cfg;
        fatal_cfg.raw_dru_text = R"DRU((version 2)
(rule "Broken syntax"
    (constraint clearance (min 0.5mm))
    (condition "(A.NetName == 'ISO_A'"))
)DRU";
        const DruRuleEngine ft = DruRuleEngine::compile(pcb, dr, fatal_cfg);
        CHECK_FALSE(ft.ok());
        CHECK(ft.has_fatal_errors());
    }

    SECTION("Negated-B pairwise rule skips single-net base queries and bounds only cross-domain pairs") {
        DruEngineConfig cfg;
        cfg.raw_dru_text = R"DRU((version 2)
(rule "ISO to CTRL 8mm"
    (constraint clearance (min 8.0mm))
    (condition "A.NetName == 'ISO_*' && !(B.NetName == 'ISO_*')"))
(rule "ISO internal 0.2mm"
    (constraint clearance (min 0.2mm))
    (condition "A.NetName == 'ISO_*' && B.NetName == 'ISO_*'"))
)DRU";
        const DruRuleEngine eng = DruRuleEngine::compile(pcb, dr, cfg);
        REQUIRE(eng.ok());

        const int fcu = eng.layer_index("F.Cu");
        const int iso_a = eng.net_index("ISO_A");
        const int iso_b = eng.net_index("ISO_B");
        const int ctrl_a = eng.net_index("CTRL_A");
        const int ctrl_b = eng.net_index("CTRL_B");

        // Single-net base query (no item B) must not match negated-B rule.
        ClearanceQuery single;
        single.net_a = iso_a;
        single.net_b = -1;
        single.layer_idx = fcu;
        single.single_net = true;
        CHECK(eng.query_clearance(single).effective_um == Approx(200.0));

        // Pairwise query against a real netless item (net_b == -1, single_net == false) still enforces 8 mm.
        ClearanceQuery vs_netless;
        vs_netless.net_a = iso_a;
        vs_netless.net_b = -1;
        vs_netless.layer_idx = fcu;
        CHECK(eng.query_clearance(vs_netless).effective_um == Approx(8000.0));

        // Pairwise queries stay exact and symmetric.
        CHECK(eng.query_clearance(track_pair(iso_a, iso_b, fcu)).effective_um == Approx(200.0));
        CHECK(eng.query_clearance(track_pair(iso_a, ctrl_a, fcu)).effective_um == Approx(8000.0));
        CHECK(eng.query_clearance(track_pair(ctrl_a, iso_a, fcu)).effective_um == Approx(8000.0));
        CHECK(eng.query_clearance(track_pair(ctrl_a, ctrl_b, fcu)).effective_um == Approx(200.0));

        // Pairwise upper bounds isolate 8 mm to cross-domain pairs only.
        CHECK(eng.pair_clearance_upper_bound_um(ctrl_a, ctrl_b) == Approx(200.0));
        CHECK(eng.pair_clearance_upper_bound_um(iso_a, iso_b) == Approx(200.0));
        CHECK(eng.pair_clearance_upper_bound_um(iso_a, ctrl_a) == Approx(8000.0));
        CHECK_FALSE(eng.pair_may_have_custom_clearance(ctrl_a, ctrl_b));
        CHECK(eng.pair_may_have_custom_clearance(iso_a, ctrl_a));
    }
}

namespace {

void check_clearance_result(const ResolvedScalarRule& actual, const ResolvedScalarRule& expected) {
    CHECK(actual.effective_um == expected.effective_um);
    CHECK(actual.min_um == expected.min_um);
    CHECK(actual.opt_um == expected.opt_um);
    CHECK(actual.max_um == expected.max_um);
    CHECK(actual.source_kind == expected.source_kind);
    CHECK(actual.source_name == expected.source_name);
    CHECK(actual.rule_priority == expected.rule_priority);
    CHECK(actual.conflict == expected.conflict);
    CHECK(actual.conflict_reason == expected.conflict_reason);
}

}  // namespace

TEST_CASE("Class pair lookup preserves full membership, precedence and layer spans", "[dru][dru_rules]") {
    const auto pcb = read_kicad_pcb(make_test_pcb());
    auto rules = make_test_rules();
    rules.netclass_assignments.push_back({"SIG_B", {"ANALOG", "HV"}});
    DruEngineConfig cfg;
    cfg.raw_dru_text = R"DRU((version 1)
        (rule "same" (condition "A.NetClass == B.NetClass && A.Layer == B.Layer")
              (constraint clearance (min 0.23mm)))
        (rule "hv" (condition "(A.hasNetclass('HV') || A.NetClass == 'RF*') && !(B.NetClass == 'NOISY')")
              (layer "F.Cu") (constraint clearance (min 0.34mm)))
        (rule "back" (condition "A.existsOnLayer('B.Cu')") (constraint clearance (min 0.41mm)))
        (rule "other" (constraint track_width (min 0.15mm))))DRU";
    cfg.clearance_metrics = std::make_shared<DruClearanceMetrics>();
    const auto off = DruRuleEngine::compile(pcb, rules, cfg);
    cfg.precompute_pair_clearance = true;
    cfg.clearance_metrics = std::make_shared<DruClearanceMetrics>();
    const auto on = DruRuleEngine::compile(pcb, rules, cfg);
    REQUIRE(on.ok());
    const auto info = on.clearance_table_info();
    REQUIRE(info.static_rules == 3);
    REQUIRE(info.dynamic_rules == 0);
    REQUIRE(info.cells > 0);
    CHECK(info.precompute_tests >= info.cells);
    CHECK(off.clearance_table_info().cells == 0);
    CHECK(on.state_fingerprint() == off.state_fingerprint());
    for (int a = -1; a < on.num_nets(); ++a) {
        for (int b = -1; b < on.num_nets(); ++b) {
            for (int l = 0; l < on.num_layers(); ++l) {
                const auto q = track_pair(a, b, l);
                check_clearance_result(on.query_edge_clearance(q), off.query_edge_clearance(q));
            }
        }
    }
    auto& m = *on.clearance_metrics();
    CHECK(m.table_lookups.load() == m.queries.load());
    CHECK(m.queries.load() > 0);
    CHECK(m.static_tests.load() == 0);
    CHECK(off.clearance_metrics()->static_tests.load() > 0);

    auto q = track_pair(on.net_index("SIG_A"), on.net_index("SIG_B"), on.layer_index("F.Cu"));
    CHECK(on.query_clearance(q).source_name == "hv");
    const auto lookups = m.table_lookups.load();
    q.layer_mask_b = std::uint64_t{1} << on.layer_index("B.Cu");
    CHECK(on.query_edge_clearance(q).source_name == "back");
    q.layer_mask_b = 0;
    q.single_net = true;
    check_clearance_result(on.query_edge_clearance(q), off.query_edge_clearance(q));
    q.single_net = false;
    q.layer_idx = -1;
    check_clearance_result(on.query_edge_clearance(q), off.query_edge_clearance(q));
    CHECK(m.table_lookups.load() == lookups);
    CHECK(m.static_tests.load() > 0);
}

TEST_CASE("Dynamic clearance predicates stay in priority order around a cached match", "[dru][dru_rules]") {
    const auto pcb = read_kicad_pcb(make_test_pcb());
    DruEngineConfig cfg;
    cfg.raw_dru_text = R"DRU((version 1)
        (rule "shadow" (condition "A.Type == 'Track'") (constraint clearance (min 0.4mm)))
        (rule "floor" (constraint clearance (min 0.21mm)))
        (rule "named" (condition "A.NetName == 'SIG_A'") (constraint clearance (min 0.25mm)))
        (rule "via" (condition "A.Type == 'Via'") (constraint clearance (min 0.26mm)))
        (rule "ref" (condition "B.Reference == 'J1'") (constraint clearance (min 0.27mm)))
        (rule "area" (condition "A.intersectsArea('BGA_AREA')") (constraint clearance (min 0.32mm)))
        (rule "hv" (priority 10) (condition "A.NetClass == 'HV'") (constraint clearance (min 0.5mm))))DRU";
    const auto rules = make_test_rules();
    const auto off = DruRuleEngine::compile(pcb, rules, cfg);
    cfg.precompute_pair_clearance = true;
    cfg.clearance_metrics = std::make_shared<DruClearanceMetrics>();
    const auto on = DruRuleEngine::compile(pcb, rules, cfg);
    REQUIRE(on.ok());
    CHECK(on.clearance_table_info().static_rules == 2);
    CHECK(on.clearance_table_info().dynamic_rules == 5);
    CHECK(on.clearance_table_info().area_rules == 1);
    auto q = track_pair(on.net_index("SIG_B"), on.net_index("USB_DP"), on.layer_index("F.Cu"));
    auto compare = [&]() {
        const auto actual = on.query_edge_clearance(q);
        check_clearance_result(actual, off.query_edge_clearance(q));
        return actual.source_name;
    };
    CHECK(compare() == "floor");
    q.net_a = on.net_index("SIG_A");
    CHECK(compare() == "named");
    q.type_b = DruItemType::Via;
    CHECK(compare() == "via");
    q.footprint_ref_a = "J1";
    CHECK(compare() == "ref");
    for (int x = 95000; x <= 125000; x += 250) {
        q.segment_um = std::make_pair(Vec2{double(x), 105000}, Vec2{double(x + 250), 105000});
        compare();
    }
    q.point_b_um = Vec2{105000, 105000};
    CHECK(compare() == "area");
    q.net_b = on.net_index("HV_RAIL");
    const auto before = cfg.clearance_metrics->dynamic_tests.load();
    CHECK(compare() == "hv");
    CHECK(cfg.clearance_metrics->dynamic_tests.load() == before);
    CHECK(cfg.clearance_metrics->area_tests.load() > 0);
    q.pad_uuid_a = "pad-u1-1";
    CHECK(compare() == "pad_uuid:pad-u1-1");
}

TEST_CASE("Edge clearance table preserves sessions and expansions across worker counts", "[dru][dru_rules]") {
    const auto pcb = read_kicad_pcb(make_test_pcb());
    krtest::BoardSpec spec;
    spec.comps = {{"SMD1","A",2000,5000}, {"SMD1","B",18000,5000},
                  {"SMD1","C",10000,5000}, {"SMD1","D",10000,8500}};
    spec.nets = {{"SIG_A", {"A-1", "B-1"}}, {"SIG_B", {"C-1", "D-1"}}};
    const auto board = read_dsn(krtest::make_dsn(spec));
    const int mode = GENERATE(0, 1, 2);
    DruEngineConfig cfg;
    cfg.raw_dru_text = "(version 1)\n";
    if (mode != 1)
        cfg.raw_dru_text += R"DRU((rule "static" (condition "A.NetClass == B.NetClass")
            (constraint clearance (min 0.25mm))))DRU";
    if (mode != 0) {
        RuleAreaSpec area;
        area.name = "window";
        area.outline_um = {{8000,-7000}, {12000,-7000}, {12000,-3000}, {8000,-3000}};
        cfg.extra_rule_areas.push_back(area);
        cfg.raw_dru_text += R"DRU((rule "window" (condition "A.intersectsArea('window')")
            (constraint clearance (min 0.38mm))))DRU";
    }
    std::string reference;
    long long expansions = 0;
    for (bool enabled : {false, true}) {
        cfg.precompute_pair_clearance = enabled;
        cfg.clearance_metrics = std::make_shared<DruClearanceMetrics>();
        const auto engine = DruRuleEngine::compile(pcb, make_test_rules(), cfg);
        REQUIRE(engine.ok());
        for (int threads : {1, 4, 16}) {
            RouterOptions opt;
            opt.threads = threads;
            opt.grid_um = 200;
            opt.dru_engine = &engine;
            const auto result = route_board(board, opt);
            REQUIRE(result.connections_routed == 2);
            CHECK(verify_routes(board, result, opt).empty());
            CHECK(krtest::copper_connected(board, result, 0));
            CHECK(krtest::copper_connected(board, result, 1));
            std::ostringstream session;
            write_ses(session, board, result, "edges.ses", "edges.dsn");
            if (reference.empty()) {
                reference = session.str();
                expansions = result.expansions;
                REQUIRE(expansions > 0);
            }
            CHECK(session.str() == reference);
            CHECK(result.expansions == expansions);
        }
        const auto& m = *cfg.clearance_metrics;
        CHECK(m.pair_checks.load() >= m.queries.load());
        REQUIRE(m.queries.load() > 0);
        CHECK((m.table_lookups.load() > 0) == (enabled && mode != 1));
        CHECK((m.area_tests.load() > 0) == (mode != 0));
    }
}

TEST_CASE("Rule explanations follow compiled priority and geometry", "[dru_rules][explain_rule]") {
    auto pcb = read_kicad_pcb(make_test_pcb());
    auto rules = make_test_rules();
    rules.source_stem = "example";
    KiCadLayerConstraint layer;
    layer.name = "surface";
    layer.layer_pattern = "F.Cu";
    layer.min_clearance_um = 290;
    layer.opt_width_um = 250;
    rules.layer_constraints.push_back(layer);
    DruEngineConfig cfg;
    cfg.precompute_pair_clearance = GENERATE(false, true);
    cfg.raw_dru_text = R"DRU((version 1)
(rule "class" (condition "A.NetClass == 'HV'") (constraint clearance (min 400um)))
(rule "pair" (condition "A.NetClass == 'HV' && B.NetName == 'SIG_A'") (constraint clearance (min 500um)))
(rule "layer" (layer "F.Cu") (constraint clearance (min 600um)))
(rule "area" (priority 2) (condition "A.insideArea('BGA_AREA')") (constraint clearance (min 700um)))
(rule "area" (priority 2) (condition "A.insideArea('BGA_AREA')") (constraint clearance (min 800um)))
(rule "other" (priority 3) (layer "B.Cu") (constraint clearance (min 900um)))
(rule "width" (constraint track_width (min 120um) (opt 200um) (max 250um)))
(rule "ignored" (severity ignore) (constraint clearance (min 4mm))))DRU";
    cfg.keep_away_rules = {{"guard", {KeepAwaySelector::Kind::Net, "SIG_B"},
                            {KeepAwaySelector::Kind::Net, "SIG_A"}, 1100, 0, 0}};
    auto engine = DruRuleEngine::compile(pcb, rules, cfg);
    REQUIRE(engine.ok());
    const int hv = engine.net_index("HV_RAIL"), sig = engine.net_index("SIG_A");
    auto q = track_pair(hv, sig, 0);
    q.point_um = Vec2{110000, 110000};
    const auto trace = engine.explain_rule(q);
    CHECK(trace.effective.effective_um == 800);
    CHECK(trace.effective.source_name == "area");
    std::vector<std::string> steps;
    for (const auto& c : trace.candidates) if (c.line) {
        CHECK(c.source_file == "example.kicad_dru");
        steps.push_back(c.name + "/" + std::to_string(c.line) + "/" + c.status);
    }
    CHECK(steps == std::vector<std::string>{"other/7/not_matched", "area/6/winner", "area/5/overridden",
                                          "layer/4/overridden", "pair/3/overridden", "class/2/overridden"});
    CHECK(trace.to_json() == engine.explain_rule(q).to_json());
    CHECK_THAT(trace.to_json(), ContainsSubstring("\"area\",\"layer\",\"pair\",\"class\"]"));
    auto verify = [&](const ClearanceQuery& query) {
        const auto actual = engine.query_clearance(query);
        const auto explained = engine.explain_rule(query);
        CHECK(explained.effective.effective_um == actual.effective_um);
        CHECK(explained.effective.source_name == actual.source_name);
        CHECK(std::count_if(explained.candidates.begin(), explained.candidates.end(),
                            [](const auto& c) { return c.status == "winner"; }) == 1);
        for (const auto& c : explained.candidates) if (c.status == "winner") CHECK(c.name == actual.source_name);
    };
    for (int l = 0; l < engine.num_layers(); ++l) {
        q.layer_idx = l;
        verify(q);
        q.point_um.reset();
        verify(q);
        std::swap(q.net_a, q.net_b);
        verify(q);
        q.single_net = true;
        verify(q);
        q.single_net = false;
        auto w = track_width(hv, l);
        CHECK(engine.explain_rule(w).effective.effective_um == engine.query_track_width(w).effective_um);
        CHECK_THAT(engine.explain_rule(w).to_json(), ContainsSubstring("\"opt_um\":200,\"max_um\":250"));
    }
    q.pad_uuid_a = "pad-u1-1";
    q.footprint_ref_a = "U1";
    verify(q);
    q.net_b = engine.net_index("SIG_B");
    q.net_a = sig;
    verify(q);
    CHECK(engine.explain_rule(q).effective.source_kind == RuleSourceKind::KeepAwayHard);
    cfg.raw_dru_text = R"DRU((rule "track" (condition "A.Type == 'Track'") (constraint track_width (min 190um))))DRU";
    const auto base = DruRuleEngine::compile(pcb, rules, cfg);
    auto via = track_width(hv, 0);
    via.item_type = DruItemType::Via;
    CHECK(base.explain_rule(via).candidates.back().status == "not_matched");
    CHECK(base.explain_rule(via).effective.source_kind == RuleSourceKind::LayerConstraint);
    CHECK(base.explain_rule(via).effective.effective_um == base.query_track_width(via).effective_um);
    const auto empty = DruRuleEngine::compile(pcb, {});
    CHECK(empty.explain_rule(track_width(sig, 0)).candidates.front().status == "winner");
}

TEST_CASE("Local constraint sets reject cycles and ambiguous limits", "[dru_rules][constraint_sets]") {
    auto sets = [](const std::string& definitions) {
        return constraint_set_rules("{\"schema_version\":1,\"sets\":{" + definitions + "},\"apply\":[{\"set\":\"a\"}]}");
    };
    CHECK_THROWS_WITH(sets(R"("b":{"extends":["a"]},"a":{"extends":["b"]})"),
                      ContainsSubstring("cycle at a"));
    CHECK_THROWS_WITH(sets(R"("a":{"extends":["b","c"]},"b":{"clearance_um":1},"c":{"clearance_um":2})"),
                      ContainsSubstring("conflicting clearance_um"));
    CHECK_THROWS(sets(R"("a":{"extends":["missing"]})"));
    CHECK_THROWS(sets(R"("a":{"track_width_um":0})"));
    CHECK_THROWS(sets(R"("a":{"unknown":12})"));
    CHECK_THROWS(sets(R"("a":{})"));
    CHECK_THROWS(sets(R"("a":{"clearance_um":1,"clearance_um":1})"));
    CHECK_THROWS(sets(R"("a":false)"));
    CHECK_THROWS(constraint_set_rules(R"({"schema_version":2})"));
    CHECK_THROWS(constraint_set_rules(R"({"schema_version":1,"sets":{},"apply":[]})"));
    CHECK_THROWS(constraint_set_rules(R"({"schema_version":1,"sets":{"a":{"clearance_um":2}},
                                         "apply":[{"set":"a"},{"set":"a"}]})"));
    const auto diamond = sets(R"("a":{"extends":["b","c"]},"b":{"extends":["c"]},"c":{"clearance_um":300})");
    CHECK(parse_dru_rules(diamond).front().constraints.front().min_um == 300);
}

// ===========================================================================
// Wave 99 Plan Item 1121 — 18 PR #214 DRU Engine Hardening Regression Tests
// ===========================================================================

TEST_CASE("Item 1121 T01: distinct DruItemType::Footprint prevents track-only disallow blocking footprints",
          "[dru][dru_rules][item1121]") {
    const KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    const KiCadDesignRules rules = make_test_rules();
    DruEngineConfig cfg;
    cfg.raw_dru_text = R"DRU(
        (version 1)
        (rule "no_tracks_in_bga"
            (priority 10)
            (condition "A.Type == 'Track' && A.insideArea('BGA_AREA')")
            (constraint disallow all)
        )
        (rule "no_footprints_in_ko"
            (priority 10)
            (condition "A.Type == 'Footprint' && A.insideArea('ANTENNA_KO')")
            (constraint disallow footprint)
        )
    )DRU";
    const auto eng = DruRuleEngine::compile(pcb, rules, cfg);
    REQUIRE(eng.ok());
    const int fcu = eng.layer_index("F.Cu");
    const int n_a = eng.net_index("SIG_A");

    CHECK(std::string(dru_item_type_name(DruItemType::Footprint)) == "Footprint");
    // Track-only disallow all inside BGA_AREA blocks tracks, NOT footprints!
    CHECK(eng.is_segment_blocked_by_keepout({105000, 105000}, {108000, 105000}, 100.0, 0.0, fcu,
                                            KeepoutQueryKind::Track, n_a));
    CHECK_FALSE(eng.is_segment_blocked_by_keepout({105000, 105000}, {108000, 105000}, 100.0, 0.0, fcu,
                                                  KeepoutQueryKind::Footprint, n_a));
    CHECK_FALSE(eng.query_disallow(DruItemType::Footprint, n_a, fcu, Vec2{105000, 105000}).disallowed);
    // Footprint-scoped rule inside ANTENNA_KO blocks footprints, NOT tracks via that rule.
    std::string blocker;
    CHECK(eng.is_segment_blocked_by_keepout({72000, 75000}, {78000, 75000}, 100.0, 0.0, fcu,
                                            KeepoutQueryKind::Footprint, n_a, &blocker));
    CHECK(blocker == "no_footprints_in_ko");
    CHECK(eng.query_disallow(DruItemType::Footprint, n_a, fcu, Vec2{75000, 75000}).disallowed);
}

TEST_CASE("Item 1121 T02: invalid or out-of-range priority tokens fail compilation",
          "[dru][dru_rules][item1121]") {
    const KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    const KiCadDesignRules rules = make_test_rules();
    for (const std::string bad_prio : {"(priority 1O)", "(priority 999999999999)", "(priority -999999999999)",
                                       "(priority 1e30)", "(priority 1.5)", "(priority)", "(priority (5))"}) {
        INFO(bad_prio);
        DruEngineConfig cfg;
        cfg.raw_dru_text = "(version 1)\n(rule \"bad_prio\" " + bad_prio +
                           " (constraint clearance (min 0.40mm)))\n";
        const auto eng = DruRuleEngine::compile(pcb, rules, cfg);
        CHECK_FALSE(eng.ok());
        CHECK(eng.has_fatal_errors());
        CHECK_FALSE(eng.errors().empty());
    }
    // Valid negative and positive integer priorities still compile cleanly.
    DruEngineConfig ok_cfg;
    ok_cfg.raw_dru_text = R"DRU(
        (version 1)
        (rule "neg_prio" (priority -5) (constraint clearance (min 0.30mm)))
        (rule "pos_prio" (priority 10) (constraint clearance (min 0.40mm)))
    )DRU";
    const auto ok_eng = DruRuleEngine::compile(pcb, rules, ok_cfg);
    REQUIRE(ok_eng.ok());
    CHECK(ok_eng.query_clearance(track_pair(ok_eng.net_index("SIG_A"), ok_eng.net_index("SIG_B"),
                                            ok_eng.layer_index("F.Cu")))
              .effective_um == Approx(400.0));
}

TEST_CASE("Item 1121 T03: dimensionally incompatible time bounds on length-only constraints fail compilation",
          "[dru][dru_rules][item1121]") {
    const KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    const KiCadDesignRules rules = make_test_rules();

    // Raw .kicad_dru text: time unit on clearance fails compilation and must NOT shadow lower-priority valid rule.
    {
        DruEngineConfig cfg;
        cfg.raw_dru_text = R"DRU(
            (version 1)
            (rule "valid_low" (priority 5) (constraint clearance (min 0.40mm)))
            (rule "bad_time_high" (priority 50) (constraint clearance (min 12ps)))
        )DRU";
        const auto eng = DruRuleEngine::compile(pcb, rules, cfg);
        CHECK_FALSE(eng.ok());
        CHECK(eng.has_fatal_errors());
        const auto clr = eng.query_clearance(track_pair(eng.net_index("SIG_A"), eng.net_index("SIG_B"),
                                                        eng.layer_index("F.Cu")));
        CHECK(clr.effective_um == Approx(400.0));
        CHECK(clr.source_name == "valid_low");
    }

    // Equivalent extra_rules input must also fail compilation and never shadow valid rules.
    {
        DruEngineConfig cfg;
        cfg.raw_dru_text = "(version 1)\n(rule \"valid_low\" (priority 5) (constraint clearance (min 0.35mm)))\n";
        DruRule extra;
        extra.name = "extra_bad_time";
        extra.priority = 50;
        DruConstraint c;
        c.kind = "clearance";
        c.min_ps = 12.0;
        extra.constraints.push_back(c);
        cfg.extra_rules.push_back(extra);

        const auto eng = DruRuleEngine::compile(pcb, rules, cfg);
        CHECK_FALSE(eng.ok());
        CHECK(eng.has_fatal_errors());
        const auto clr = eng.query_clearance(track_pair(eng.net_index("SIG_A"), eng.net_index("SIG_B"),
                                                        eng.layer_index("F.Cu")));
        CHECK(clr.effective_um == Approx(350.0));
        CHECK(clr.source_name == "valid_low");
    }

    // Time bounds remain valid on skew and length constraints.
    {
        DruEngineConfig cfg;
        cfg.raw_dru_text = R"DRU(
            (version 1)
            (rule "delay_ok" (constraint skew (max 15ps)) (constraint length (min 100ps) (max 500ps)))
        )DRU";
        const auto eng = DruRuleEngine::compile(pcb, rules, cfg);
        CHECK(eng.ok());
    }
}

TEST_CASE("Item 1121 T04: full copper extent honored in insideArea/withinArea and custom keepout queries",
          "[dru][dru_rules][item1121]") {
    const KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    const KiCadDesignRules rules = make_test_rules();
    // BGA_AREA is [100000..120000] x [100000..120000] um.
    DruEngineConfig cfg;
    cfg.raw_dru_text = R"DRU(
        (version 1)
        (rule "no_track_in_bga"
            (priority 10)
            (condition "A.insideArea('BGA_AREA')")
            (constraint disallow track)
        )
        (rule "no_via_in_bga"
            (priority 10)
            (condition "A.withinArea('BGA_AREA')")
            (constraint disallow via)
        )
        (rule "tight_w_in_bga"
            (priority 10)
            (condition "A.insideArea('BGA_AREA')")
            (constraint track_width (min 0.12mm))
        )
    )DRU";
    const auto eng = DruRuleEngine::compile(pcb, rules, cfg);
    REQUIRE(eng.ok());
    const int fcu = eng.layer_index("F.Cu");
    const int n_a = eng.net_index("SIG_A");

    // 200 um wide track (half_width=100 um) centered 50 um outside x=100000 -> 50 um copper intrusion!
    CHECK(eng.is_segment_blocked_by_keepout({99950, 105000}, {99950, 115000}, 100.0, 0.0, fcu,
                                            KeepoutQueryKind::Track, n_a));
    // Same track centered 150 um outside -> clear!
    CHECK_FALSE(eng.is_segment_blocked_by_keepout({99850, 105000}, {99850, 115000}, 100.0, 0.0, fcu,
                                                  KeepoutQueryKind::Track, n_a));
    // query_disallow with geom_expand_um honors full copper extent as well.
    CHECK(eng.query_disallow(DruItemType::Track, n_a, fcu, std::nullopt,
                             std::make_pair(Vec2{99950, 105000}, Vec2{99950, 115000}), {}, 0, {}, 100.0)
              .disallowed);
    CHECK_FALSE(eng.query_disallow(DruItemType::Track, n_a, fcu, std::nullopt,
                                   std::make_pair(Vec2{99850, 105000}, Vec2{99850, 115000}), {}, 0, {}, 100.0)
                    .disallowed);

    // 400 um via (radius=200 um) centered 50 um outside x=100000 -> 150 um copper intrusion!
    const std::uint64_t fcu_mask = std::uint64_t{1} << fcu;
    CHECK(eng.is_via_blocked_by_keepout({99950, 110000}, 200.0, 0.0, fcu_mask, n_a));
    CHECK_FALSE(eng.is_via_blocked_by_keepout({99750, 110000}, 200.0, 0.0, fcu_mask, n_a));

    // WidthQuery with geom_expand_um hits the bbox prefilter and applies tight_w_in_bga on intruding copper.
    WidthQuery wq;
    wq.net_idx = n_a;
    wq.layer_idx = fcu;
    wq.segment_um = std::make_pair(Vec2{99950, 105000}, Vec2{99950, 115000});
    wq.geom_expand_um = 100.0;
    CHECK(eng.query_track_width(wq).effective_um == Approx(120.0));
    wq.segment_um = std::make_pair(Vec2{99850, 105000}, Vec2{99850, 115000});
    CHECK(eng.query_track_width(wq).effective_um == Approx(250.0));
}

TEST_CASE("Item 1121 T05: hard keep-away floor rechecks winning max_um and flags conflict",
          "[dru][dru_rules][item1121]") {
    const KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    const KiCadDesignRules rules = make_test_rules();
    DruEngineConfig cfg;
    cfg.raw_dru_text = R"DRU(
        (version 1)
        (rule "cap_500"
            (priority 20)
            (condition "A.NetClass == 'ANALOG' && B.NetClass == 'NOISY'")
            (constraint clearance (min 0.20mm) (max 0.50mm))
        )
    )DRU";
    cfg.keep_away_rules = {
        {"analog_noisy_800", {KeepAwaySelector::Kind::Class, "ANALOG"},
         {KeepAwaySelector::Kind::Class, "NOISY"}, 800.0, 0.0, 0.0},
    };
    const auto eng = DruRuleEngine::compile(pcb, rules, cfg);
    REQUIRE(eng.ok());
    const auto clr = eng.query_clearance(
        track_pair(eng.net_index("ANALOG_IN"), eng.net_index("NOISY_CLK"), eng.layer_index("F.Cu")));
    CHECK(clr.effective_um == Approx(800.0));
    CHECK(clr.min_um.value() == Approx(800.0));
    CHECK(clr.max_um.value() == Approx(500.0));
    CHECK(clr.conflict);
    CHECK_FALSE(clr.conflict_reason.empty());
}

TEST_CASE("Item 1121 T08: assigned net classes fall back to Default for omitted fields without changing class predicates",
          "[dru][dru_rules][item1121]") {
    const KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    KiCadDesignRules rules;
    rules.board_rules.min_track_width_um = 100.0;
    rules.board_rules.min_clearance_um = 100.0;
    rules.board_rules.min_via_diameter_um = 300.0;
    rules.board_rules.min_via_drill_um = 150.0;

    KiCadNetClass def;
    def.name = "Default";
    def.track_width_um = 140.0;
    def.clearance_um = 180.0;
    def.via_diameter_um = 550.0;
    def.via_drill_um = 250.0;

    // HS class specifies only clearance, omitting width and via dimensions.
    KiCadNetClass hs;
    hs.name = "HS";
    hs.clearance_um = 220.0;

    // PartialWidth class specifies only track width, omitting clearance and via dimensions.
    KiCadNetClass pw;
    pw.name = "PartialWidth";
    pw.track_width_um = 300.0;

    rules.net_classes = {def, hs, pw};
    rules.netclass_assignments = {
        {"SIG_A", {"HS"}},
        {"SIG_B", {"PartialWidth"}},
    };

    DruEngineConfig cfg;
    cfg.raw_dru_text = R"DRU(
        (version 1)
        (rule "only_default_class"
            (priority 10)
            (condition "A.NetClass == 'Default'")
            (constraint track_width (min 0.77mm))
        )
    )DRU";
    const auto eng = DruRuleEngine::compile(pcb, rules, cfg);
    REQUIRE(eng.ok());
    const int fcu = eng.layer_index("F.Cu");
    const int n_a = eng.net_index("SIG_A");
    const int n_b = eng.net_index("SIG_B");
    const int n_hv = eng.net_index("HV_RAIL");  // unassigned -> Default class

    // Unassigned net IS in Default class -> matches only_default_class rule (770 um).
    CHECK(eng.query_track_width(track_width(n_hv, fcu)).effective_um == Approx(770.0));
    // SIG_A (HS class) is NOT in Default class (so 770 um custom rule does NOT fire),
    // yet inherits Default's 140 um track width and 550/250 um via dimensions!
    CHECK(eng.query_track_width(track_width(n_a, fcu)).effective_um == Approx(140.0));
    CHECK(eng.query_clearance(track_pair(n_a, n_a, fcu)).effective_um == Approx(220.0));
    const auto via_a = eng.query_via_rules(n_a, fcu, eng.layer_index("B.Cu"));
    CHECK(via_a.diameter.effective_um == Approx(550.0));
    CHECK(via_a.drill.effective_um == Approx(250.0));
    // SIG_B (PartialWidth) keeps its 300 um width and inherits Default's 180 um clearance.
    CHECK(eng.query_track_width(track_width(n_b, fcu)).effective_um == Approx(300.0));
    CHECK(eng.query_clearance(track_pair(n_b, n_b, fcu)).effective_um == Approx(180.0));
}

TEST_CASE("Item 1121 T09: mask aperture ownership honors solder_mask_min_width web and pad/via mask expansion",
          "[dru][dru_rules][item1121]") {
    auto make_web_pcb = [](const std::string& side, double gap_mm, bool foreign_exposed,
                           const std::string& extra_body = "") {
        const std::string cu = side + ".Cu";
        const std::string mk = side + ".Mask";
        const std::string foreign_mask = foreign_exposed ? mk : (side + ".Paste");
        std::ostringstream os;
        os << "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
           << "  (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (1 \"F.Mask\" user) (3 \"B.Mask\" user) "
           << "(13 \"F.Paste\" user) (15 \"B.Paste\" user))\n"
           << "  (setup (pad_to_mask_clearance 0.05) (solder_mask_min_width 0.25) (tenting front back))\n"
           << "  (net 0 \"\") (net 1 \"A\") (net 2 \"B\")\n"
           << "  (gr_rect (start 95 97) (end 100 99) (stroke (width 0) (type solid)) (fill yes) (layer \"" << mk << "\"))\n"
           << "  (footprint \"S:Pad1\" (layer \"" << cu << "\") (at 96 98) (property \"Reference\" \"A1\")\n"
           << "    (pad \"1\" smd rect (at 0 0) (size 1.0 1.0) (layers \"" << cu << "\" \"" << mk
           << "\") (net 1 \"A\") (uuid \"pad-a1\")))\n"
           << "  (footprint \"S:Pad1\" (layer \"" << cu << "\") (at " << (100.5 + gap_mm) << " 98) (property \"Reference\" \"B1\")\n"
           << "    (pad \"1\" smd rect (at 0 0) (size 1.0 1.0) (layers \"" << cu << "\" \"" << foreign_mask
           << "\") (net 2 \"B\") (uuid \"pad-b1\")))\n"
           << extra_body << ")\n";
        return os.str();
    };

    // Mirrors tests/python/test_graphic_keepouts.py::test_adjacent_foreign_aperture_web_on_both_faces_and_exports
    for (const std::string side : {"F", "B"}) {
        struct Case {
            double gap_mm;
            bool exposed;
            bool expect_bridge;
        };
        for (const auto& tc : {Case{0.20, true, true}, Case{0.40, true, false}, Case{0.20, false, false}}) {
            INFO(side << " gap=" << tc.gap_mm << " exposed=" << tc.exposed);
            const auto eng = DruRuleEngine::compile(read_kicad_pcb(make_web_pcb(side, tc.gap_mm, tc.exposed)), {});
            REQUIRE(eng.ok());
            REQUIRE(eng.solder_mask_opening_count() == 1);
            const int clayer = eng.layer_index(side + ".Cu");
            const int n_a = eng.net_index("A");
            const auto& mo = eng.solder_mask_openings()[0];
            if (tc.expect_bridge) {
                CHECK(mo.allowed_net_idx < 0);
                CHECK_FALSE(eng.check_solder_mask_clearance({96000, 98000}, {99000, 98000}, 100.0, clayer, n_a).clear);
            } else {
                CHECK(mo.allowed_net_idx == n_a);
                CHECK(eng.check_solder_mask_clearance({96000, 98000}, {99000, 98000}, 100.0, clayer, n_a).clear);
            }
        }

        // Foreign via web respects face-specific tenting (untented bridges across 200 um gap, tented does not).
        const std::string untented =
            "  (via (at 100.5 98) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 2) (tenting (front no) (back no)))\n";
        const std::string tented =
            "  (via (at 100.5 98) (size 0.6) (drill 0.3) (layers \"F.Cu\" \"B.Cu\") (net 2) (tenting (front yes) (back yes)))\n";
        const auto eng_open = DruRuleEngine::compile(read_kicad_pcb(make_web_pcb(side, 5.5, true, untented)), {});
        const auto eng_tent = DruRuleEngine::compile(read_kicad_pcb(make_web_pcb(side, 5.5, true, tented)), {});
        REQUIRE(eng_open.ok());
        REQUIRE(eng_tent.ok());
        CHECK(eng_open.solder_mask_openings()[0].allowed_net_idx < 0);
        CHECK(eng_tent.solder_mask_openings()[0].allowed_net_idx == eng_tent.net_index("A"));
    }
}

TEST_CASE("Item 1121 T10: via_span with missing endpoint or nonexistent copper layer fails compilation",
          "[dru][dru_rules][item1121]") {
    const KiCadPcb pcb = read_kicad_pcb(make_test_pcb());  // 4-layer: F.Cu, In1.Cu, In2.Cu, B.Cu
    const KiCadDesignRules rules = make_test_rules();

    for (const std::string bad_span : {
             "(constraint via_span (layers \"F.Cu\" \"In3.Cu\"))",
             "(constraint via_span (layers \"NoSuch.Cu\" \"B.Cu\"))",
             "(constraint via_span (layers \"F.Cu\"))",
             "(constraint via_span)",
         }) {
        INFO(bad_span);
        DruEngineConfig cfg;
        cfg.raw_dru_text = "(version 1)\n(rule \"bad_span\" " + bad_span + ")\n";
        const auto eng = DruRuleEngine::compile(pcb, rules, cfg);
        CHECK_FALSE(eng.ok());
        CHECK(eng.has_fatal_errors());
    }

    // Equivalent extra_rules with nonexistent copper layer also fails compilation.
    DruEngineConfig extra_cfg;
    DruRule er;
    er.name = "extra_bad_span";
    DruConstraint ec;
    ec.kind = "via_span";
    ec.span_start_layer = "F.Cu";
    ec.span_end_layer = "In3.Cu";
    er.constraints.push_back(ec);
    extra_cfg.extra_rules.push_back(er);
    const auto extra_eng = DruRuleEngine::compile(pcb, rules, extra_cfg);
    CHECK_FALSE(extra_eng.ok());
    CHECK(extra_eng.has_fatal_errors());
}

TEST_CASE("Item 1121 T11: hole_size normalizes to via_drill for min/opt/max across routing, via rules, and escalation",
          "[dru][dru_rules][item1121]") {
    const KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    const KiCadDesignRules rules = make_test_rules();

    // 1. min/opt/max on hole_size honored in query_via_rules() and escalation.
    {
        DruEngineConfig cfg;
        cfg.raw_dru_text = R"DRU(
            (version 1)
            (rule "hs_opt_max"
                (priority 10)
                (condition "A.insideArea('BGA_AREA')")
                (constraint hole_size (opt 0.25mm) (max 0.30mm))
            )
            (rule "hs_min"
                (priority 5)
                (condition "A.NetName == 'SIG_A'")
                (constraint hole_size (min 0.22mm) (opt 0.28mm) (max 0.35mm))
            )
        )DRU";
        const auto eng = DruRuleEngine::compile(pcb, rules, cfg);
        REQUIRE(eng.ok());
        const int fcu = eng.layer_index("F.Cu");
        const int bcu = eng.layer_index("B.Cu");
        const int n_a = eng.net_index("SIG_A");

        const auto v_in = eng.query_via_rules(n_a, fcu, bcu, Vec2{105000, 105000});
        CHECK(v_in.drill.opt_um.value() == Approx(250.0));
        CHECK(v_in.drill.max_um.value() == Approx(300.0));
        CHECK(v_in.drill.effective_um == Approx(250.0));
        CHECK(v_in.drill.source_name == "hs_opt_max");

        const auto v_out = eng.query_via_rules(n_a, fcu, bcu, Vec2{10000, 10000});
        CHECK(v_out.drill.min_um.value() == Approx(220.0));
        CHECK(v_out.drill.opt_um.value() == Approx(280.0));
        CHECK(v_out.drill.max_um.value() == Approx(350.0));
        CHECK(v_out.drill.effective_um == Approx(280.0));

        // Conservative location-free escalation enforces BGA_AREA max_um (300 um)!
        EscalationRequest req;
        req.net_name = "SIG_A";
        req.requested_via_diameter_um = 650.0;
        req.requested_via_drill_um = 320.0;
        const auto esc = eng.evaluate_escalation(req);
        CHECK_FALSE(esc.accepted);
        CHECK_THAT(esc.reason, ContainsSubstring("exceeds maximum"));
    }

    // 2. hole_size counts as a routing constraint in rule_has_routing_constraint() so syntax errors stay fatal.
    {
        DruEngineConfig cfg;
        cfg.raw_dru_text = "(version 1)\n(rule \"bad_hs_cond\" (condition \"A.NetName ==\") (constraint hole_size (opt 0.25mm)))\n";
        const auto eng = DruRuleEngine::compile(pcb, rules, cfg);
        CHECK_FALSE(eng.ok());
        CHECK(eng.has_fatal_errors());
    }
}

TEST_CASE("Item 1121 T12: NetlessPadObstacle::hole_clearance_um caches only board floor so area rules can tighten",
          "[dru][dru_rules][item1121]") {
    // Place NPTH hole H1.1 at (110, 110) mm inside BGA_AREA ([100..120] x [100..120]) and H2.1 at (50, 50) outside.
    std::string pcb_txt = R"PCB(
(kicad_pcb (version 20260206) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
  (net 0 "") (net 1 "SIG_A")
  (zone (name "BGA_AREA") (layers "*.Cu")
    (polygon (pts (xy 100 100) (xy 120 100) (xy 120 120) (xy 100 120))))
  (footprint "T:MH" (layer "F.Cu") (at 110 110) (property "Reference" "H1")
    (pad "1" np_thru_hole circle (at 0 0) (size 1.0 1.0) (drill 1.0) (layers "*.Cu") (uuid "h1-npth")))
  (footprint "T:MH" (layer "F.Cu") (at 50 50) (property "Reference" "H2")
    (pad "1" np_thru_hole circle (at 0 0) (size 1.0 1.0) (drill 1.0) (layers "*.Cu") (uuid "h2-npth")))
)
)PCB";
    const KiCadPcb pcb = read_kicad_pcb(pcb_txt);
    KiCadDesignRules rules;
    rules.board_rules.min_clearance_um = 100.0;
    rules.board_rules.min_hole_clearance_um = 200.0;

    DruEngineConfig cfg;
    cfg.raw_dru_text = R"DRU(
        (version 1)
        (rule "global_600" (priority 5) (constraint hole_clearance (min 0.60mm)))
        (rule "bga_250" (priority 20) (condition "B.insideArea('BGA_AREA')") (constraint hole_clearance (min 0.25mm)))
    )DRU";
    const auto eng = DruRuleEngine::compile(pcb, rules, cfg);
    REQUIRE(eng.ok());
    const int fcu = eng.layer_index("F.Cu");
    const int n_a = eng.net_index("SIG_A");

    REQUIRE(eng.netless_pad_obstacles().size() == 2);
    CHECK(eng.netless_pad_obstacles()[0].hole_clearance_um == Approx(200.0));

    // Inside BGA_AREA (H1.1, drill radius 500 um): track hw=100 at y=110.90 has edge gap = 300 um (>= 250, < 600).
    CHECK(eng.query_hole_clearance(n_a, fcu, Vec2{110000, 110000}, DruItemType::NPTH).effective_um == Approx(250.0));
    CHECK(eng.check_netless_pad_and_hole_clearance({108000, 110900}, {112000, 110900}, 100.0, fcu, n_a).clear);
    // Track at y=110.80 has edge gap = 200 um < 250 um -> still blocked!
    CHECK_FALSE(eng.check_netless_pad_and_hole_clearance({108000, 110800}, {112000, 110800}, 100.0, fcu, n_a).clear);

    // Outside BGA_AREA (H2.1, drill radius 500 um): track at y=50.90 has edge gap = 300 um < 600 um -> blocked!
    CHECK_FALSE(eng.check_netless_pad_and_hole_clearance({48000, 50900}, {52000, 50900}, 100.0, fcu, n_a).clear);
    // Track at y=51.25 has edge gap = 650 um >= 600 um -> clear!
    CHECK(eng.check_netless_pad_and_hole_clearance({48000, 51250}, {52000, 51250}, 100.0, fcu, n_a).clear);
}

TEST_CASE("Item 1121 T13: non-finite or negative keep-away distances and penalties fail compilation",
          "[dru][dru_rules][item1121]") {
    const KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    const KiCadDesignRules rules = make_test_rules();
    const double kNan = std::numeric_limits<double>::quiet_NaN();
    const double kInf = std::numeric_limits<double>::infinity();

    const std::vector<KeepAwayRule> bad_cases = {
        {"nan_hard", {KeepAwaySelector::Kind::Class, "ANALOG"}, {KeepAwaySelector::Kind::Class, "NOISY"}, kNan, 0.0, 0.0},
        {"neg_hard", {KeepAwaySelector::Kind::Class, "ANALOG"}, {KeepAwaySelector::Kind::Class, "NOISY"}, -100.0, 0.0, 0.0},
        {"inf_soft_d", {KeepAwaySelector::Kind::Class, "ANALOG"}, {KeepAwaySelector::Kind::Class, "NOISY"}, 0.0, kInf, 10.0},
        {"neg_soft_d", {KeepAwaySelector::Kind::Class, "ANALOG"}, {KeepAwaySelector::Kind::Class, "NOISY"}, 0.0, -50.0, 10.0},
        {"nan_soft_p", {KeepAwaySelector::Kind::Class, "ANALOG"}, {KeepAwaySelector::Kind::Class, "NOISY"}, 0.0, 500.0, kNan},
        {"neg_soft_p", {KeepAwaySelector::Kind::Class, "ANALOG"}, {KeepAwaySelector::Kind::Class, "NOISY"}, 0.0, 500.0, -5.0},
    };
    for (const auto& br : bad_cases) {
        INFO(br.name);
        DruEngineConfig cfg;
        cfg.keep_away_rules = {br};
        const auto eng = DruRuleEngine::compile(pcb, rules, cfg);
        CHECK_FALSE(eng.ok());
        CHECK(eng.has_fatal_errors());
        const auto ka = eng.query_keep_away(eng.net_index("ANALOG_IN"), eng.net_index("NOISY_CLK"));
        CHECK(ka.hard_clearance_um == Approx(0.0));
        CHECK(ka.soft_distance_um == Approx(0.0));
        CHECK(ka.soft_cost_penalty == Approx(0.0));
        CHECK(ka.soft_bands.empty());
    }
}

TEST_CASE("Item 1121 T15: pre-custom baselines prevent stale Hole/Track custom winners on NPTH and non-Track queries",
          "[dru][dru_rules][item1121]") {
    const KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    KiCadDesignRules rules = make_test_rules();
    rules.board_rules.min_hole_clearance_um.reset();

    DruEngineConfig cfg;
    cfg.default_hole_clearance_um = 500.0;
    cfg.raw_dru_text = R"DRU(
        (version 1)
        (rule "non_npth_hole"
            (priority 10)
            (condition "A.Type == 'Track' && B.Type == 'Hole' && B.Type != 'NPTH'")
            (constraint hole_clearance (min 0.10mm))
        )
        (rule "track_only_width"
            (priority 10)
            (condition "A.Type == 'Track'")
            (constraint track_width (min 0.15mm))
        )
    )DRU";
    const auto eng = DruRuleEngine::compile(pcb, rules, cfg);
    REQUIRE(eng.ok());
    const int fcu = eng.layer_index("F.Cu");
    const int n_a = eng.net_index("SIG_A");
    const int n_hv = eng.net_index("HV_RAIL");

    // NPTH does NOT match B.Type != 'NPTH' -> must retain 500 um fallback, NOT stale 100 um generic Hole winner!
    const auto hc_npth = eng.query_hole_clearance(n_a, fcu, Vec2{50000, 50000}, DruItemType::NPTH);
    CHECK(hc_npth.effective_um == Approx(500.0));
    CHECK(hc_npth.source_kind == RuleSourceKind::Default);

    // PTH DOES match -> gets 100 um custom rule.
    const auto hc_pth = eng.query_hole_clearance(n_a, fcu, Vec2{50000, 50000}, DruItemType::PTH);
    CHECK(hc_pth.effective_um == Approx(100.0));
    CHECK(hc_pth.source_name == "non_npth_hole");

    // Non-Track width query does NOT match A.Type == 'Track' -> retains HV net-class width (400 um), NOT 150 um!
    WidthQuery w_via = track_width(n_hv, fcu);
    w_via.item_type = DruItemType::Via;
    CHECK(eng.query_track_width(w_via).effective_um == Approx(400.0));
    CHECK(eng.query_track_width(w_via).source_kind == RuleSourceKind::NetClass);
    CHECK(eng.query_track_width(track_width(n_hv, fcu)).effective_um == Approx(150.0));
}

TEST_CASE("Item 1121 T16: plural disallow vias is enforced consistently in query_via_rules()",
          "[dru][dru_rules][item1121]") {
    const KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    const KiCadDesignRules rules = make_test_rules();
    DruEngineConfig cfg;
    cfg.raw_dru_text = R"DRU(
        (version 1)
        (rule "no_vias_plural"
            (priority 10)
            (condition "A.insideArea('BGA_AREA')")
            (constraint disallow vias)
        )
    )DRU";
    const auto eng = DruRuleEngine::compile(pcb, rules, cfg);
    REQUIRE(eng.ok());
    const int fcu = eng.layer_index("F.Cu");
    const int bcu = eng.layer_index("B.Cu");
    const int n_a = eng.net_index("SIG_A");

    const auto vr = eng.query_via_rules(n_a, fcu, bcu, Vec2{105000, 105000});
    CHECK_FALSE(vr.allow_through);
    CHECK_FALSE(vr.allow_blind);
    CHECK_FALSE(vr.allow_buried);
    CHECK_FALSE(vr.allow_micro);
    CHECK_FALSE(vr.disallow_reason.empty());
    CHECK(eng.query_disallow(DruItemType::Via, n_a, fcu, Vec2{105000, 105000}).disallowed);
    CHECK(eng.is_via_blocked_by_keepout({105000, 105000}, 200.0, 0.0, (1ULL << fcu) | (1ULL << bcu), n_a));
}

TEST_CASE("Item 1121 T17: exact via-subtype disallow matching is consistent across all three via APIs",
          "[dru][dru_rules][item1121]") {
    const KiCadPcb pcb = read_kicad_pcb(make_test_pcb());  // 4-layer: F.Cu(0), In1.Cu(1), In2.Cu(2), B.Cu(3)
    const KiCadDesignRules rules = make_test_rules();
    const int fcu = 0, in1 = 1, in2 = 2, bcu = 3;
    const std::uint64_t m_through = (1ULL << fcu) | (1ULL << in1) | (1ULL << in2) | (1ULL << bcu);
    const std::uint64_t m_blind = (1ULL << fcu) | (1ULL << in1);
    const std::uint64_t m_buried = (1ULL << in1) | (1ULL << in2);

    struct Subtype {
        std::string rule_item;
        std::string kind_str;
        int l0;
        int l1;
        std::uint64_t mask;
    };
    const std::vector<Subtype> subtypes = {
        {"through_via", "through", fcu, bcu, m_through},
        {"blind_via", "blind", fcu, in1, m_blind},
        {"buried_via", "buried", in1, in2, m_buried},
        {"micro_via", "micro", fcu, in1, m_blind},
    };

    for (const auto& banned : subtypes) {
        INFO("banned=" << banned.rule_item);
        DruEngineConfig cfg;
        cfg.raw_dru_text = "(version 1)\n(rule \"ban\" (condition \"A.insideArea('BGA_AREA')\") (constraint disallow " +
                           banned.rule_item + "))\n";
        const auto eng = DruRuleEngine::compile(pcb, rules, cfg);
        REQUIRE(eng.ok());
        const int n_a = eng.net_index("SIG_A");
        const Vec2 pt{105000, 105000};

        // Generic Via query without subtype represents a through-via: blocked ONLY when through_via is banned!
        CHECK(eng.query_disallow(DruItemType::Via, n_a, fcu, pt).disallowed == (banned.kind_str == "through"));

        for (const auto& probe : subtypes) {
            const bool expect_blocked = (probe.kind_str == banned.kind_str);
            const auto vr = eng.query_via_rules(n_a, probe.l0, probe.l1, pt);
            const bool vr_blocked = (probe.kind_str == "through") ? !vr.allow_through
                                  : (probe.kind_str == "blind")   ? !vr.allow_blind
                                  : (probe.kind_str == "buried")  ? !vr.allow_buried
                                                                  : !vr.allow_micro;
            CHECK(vr_blocked == expect_blocked);
            CHECK(eng.query_disallow(DruItemType::Via, n_a, probe.l0, pt, std::nullopt, {}, probe.mask, probe.kind_str)
                      .disallowed == expect_blocked);
            CHECK(eng.is_via_blocked_by_keepout(pt, 200.0, 0.0, probe.mask, n_a, nullptr, probe.kind_str) ==
                  expect_blocked);
        }
    }
}

TEST_CASE("Item 1121 T24: disallow hole enforced on drilled items and vias, while text/graphic warn without failing",
          "[dru][dru_rules][item1121]") {
    const KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    const KiCadDesignRules rules = make_test_rules();
    DruEngineConfig cfg;
    cfg.raw_dru_text = R"DRU(
        (version 1)
        (rule "no_holes_bga"
            (priority 10)
            (condition "A.insideArea('BGA_AREA')")
            (constraint disallow hole)
        )
        (rule "no_text_or_graphic"
            (priority 5)
            (condition "A.insideArea('ANTENNA_KO')")
            (constraint disallow text graphic)
        )
        (rule "mixed_via_and_text"
            (priority 10)
            (condition "A.insideArea('ANTENNA_KO')")
            (constraint disallow via text)
        )
    )DRU";
    const auto eng = DruRuleEngine::compile(pcb, rules, cfg);
    REQUIRE(eng.ok());
    CHECK_FALSE(eng.warnings().empty());

    const int fcu = eng.layer_index("F.Cu");
    const int bcu = eng.layer_index("B.Cu");
    const int n_a = eng.net_index("SIG_A");
    const Vec2 bga{105000, 105000};

    // disallow hole blocks Hole, PTH, NPTH, and all vias, but NOT SMD Pad or Track!
    CHECK(eng.query_disallow(DruItemType::Hole, n_a, fcu, bga).disallowed);
    CHECK(eng.query_disallow(DruItemType::PTH, n_a, fcu, bga).disallowed);
    CHECK(eng.query_disallow(DruItemType::NPTH, n_a, fcu, bga).disallowed);
    CHECK(eng.query_disallow(DruItemType::Via, n_a, fcu, bga).disallowed);
    CHECK_FALSE(eng.query_disallow(DruItemType::Pad, n_a, fcu, bga).disallowed);
    CHECK_FALSE(eng.query_disallow(DruItemType::Track, n_a, fcu, bga).disallowed);
    const auto vr = eng.query_via_rules(n_a, fcu, bcu, bga);
    CHECK_FALSE(vr.allow_through);
    CHECK_FALSE(vr.allow_blind);
    CHECK_FALSE(vr.allow_buried);
    CHECK_FALSE(vr.allow_micro);
    CHECK(eng.is_via_blocked_by_keepout(bga, 200.0, 0.0, (1ULL << fcu) | (1ULL << bcu), n_a));

    // Sibling `via` in `(constraint disallow via text)` stays enforced inside ANTENNA_KO!
    CHECK(eng.query_disallow(DruItemType::Via, n_a, fcu, Vec2{75000, 75000}).disallowed);
}

TEST_CASE("Item 1121 T26: enclosedByArea() compiles and enforces strict full-copper containment",
          "[dru][dru_rules][item1121]") {
    const KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    const KiCadDesignRules rules = make_test_rules();
    // BGA_AREA is [100000..120000] x [100000..120000] um.
    DruEngineConfig cfg;
    cfg.raw_dru_text = R"DRU(
        (version 1)
        (rule "enclosed_track"
            (priority 10)
            (condition "A.enclosedByArea('BGA_AREA')")
            (constraint disallow track)
        )
        (rule "enclosed_via"
            (priority 10)
            (condition "A.enclosedByArea('BGA_AREA')")
            (constraint disallow via)
        )
    )DRU";
    const auto eng = DruRuleEngine::compile(pcb, rules, cfg);
    REQUIRE(eng.ok());
    const int fcu = eng.layer_index("F.Cu");
    const int n_a = eng.net_index("SIG_A");
    const std::uint64_t fcu_mask = std::uint64_t{1} << fcu;

    // 200 um wide track (half_width=100 um):
    //  - centered at x=99950 (outside intruding): NOT enclosed
    CHECK_FALSE(eng.is_segment_blocked_by_keepout({99950, 105000}, {99950, 115000}, 100.0, 0.0, fcu,
                                                  KeepoutQueryKind::Track, n_a));
    //  - centered at x=100050 (inside protruding 50 um across x=100000 edge): NOT enclosed!
    CHECK_FALSE(eng.is_segment_blocked_by_keepout({100050, 105000}, {100050, 115000}, 100.0, 0.0, fcu,
                                                  KeepoutQueryKind::Track, n_a));
    //  - centered at x=100200 (entire [100100..100300] inside): ENCLOSED -> blocked!
    CHECK(eng.is_segment_blocked_by_keepout({100200, 105000}, {100200, 115000}, 100.0, 0.0, fcu,
                                            KeepoutQueryKind::Track, n_a));

    // 400 um via (radius=200 um): centered 100 um inside edge protrudes -> NOT enclosed; 300 um inside -> ENCLOSED!
    CHECK_FALSE(eng.is_via_blocked_by_keepout({100100, 110000}, 200.0, 0.0, fcu_mask, n_a));
    CHECK(eng.is_via_blocked_by_keepout({100300, 110000}, 200.0, 0.0, fcu_mask, n_a));
}

TEST_CASE("Item 1121 T27: multi-band soft keep-away preserves intermediate distance bands",
          "[dru][dru_rules][item1121]") {
    const KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    const KiCadDesignRules rules = make_test_rules();
    DruEngineConfig cfg;
    cfg.keep_away_rules = {
        {"near_band", {KeepAwaySelector::Kind::Class, "ANALOG"}, {KeepAwaySelector::Kind::Class, "NOISY"},
         0.0, 100.0, 15.0},
        {"far_band", {KeepAwaySelector::Kind::Class, "ANALOG"}, {KeepAwaySelector::Kind::Class, "NOISY"},
         0.0, 2500.0, 10.0},
        {"dominated_band", {KeepAwaySelector::Kind::Class, "ANALOG"}, {KeepAwaySelector::Kind::Class, "NOISY"},
         0.0, 500.0, 8.0},
    };
    const auto eng = DruRuleEngine::compile(pcb, rules, cfg);
    REQUIRE(eng.ok());
    const int n_analog = eng.net_index("ANALOG_IN");
    const int n_noisy = eng.net_index("NOISY_CLK");

    const auto ka_ab = eng.query_keep_away(n_analog, n_noisy);
    const auto ka_ba = eng.query_keep_away(n_noisy, n_analog);
    REQUIRE(ka_ab.soft_bands.size() == 2);
    REQUIRE(ka_ba.soft_bands.size() == 2);
    CHECK(ka_ab.soft_bands[0].distance_um == Approx(100.0));
    CHECK(ka_ab.soft_bands[0].cost_penalty == Approx(15.0));
    CHECK(ka_ab.soft_bands[1].distance_um == Approx(2500.0));
    CHECK(ka_ab.soft_bands[1].cost_penalty == Approx(10.0));

    // Resolve applicable penalty at near, intermediate (1000 um), boundary, and far separations!
    CHECK(ka_ab.soft_penalty_at(50.0) == Approx(15.0));
    CHECK(ka_ab.soft_penalty_at(100.0) == Approx(15.0));
    CHECK(ka_ab.soft_penalty_at(1000.0) == Approx(10.0));
    CHECK(ka_ab.soft_penalty_at(2500.0) == Approx(10.0));
    CHECK(ka_ab.soft_penalty_at(3000.0) == Approx(0.0));
    CHECK(eng.query_keep_away_soft_penalty(n_noisy, n_analog, 1000.0) == Approx(10.0));
}

TEST_CASE("Item 1121 T29: state_fingerprint hashes net-class via diameter and drill dimensions",
          "[dru][dru_rules][item1121]") {
    const KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    KiCadDesignRules r1 = make_test_rules();
    // Give HV explicit via dimensions in r1, then mutate only via_diameter / via_drill.
    r1.net_classes[1].via_diameter_um = 700.0;
    r1.net_classes[1].via_drill_um = 350.0;

    KiCadDesignRules r_dia = r1;
    r_dia.net_classes[1].via_diameter_um = 850.0;

    KiCadDesignRules r_drl = r1;
    r_drl.net_classes[1].via_drill_um = 400.0;

    KiCadDesignRules r_def_dia = r1;
    r_def_dia.net_classes[0].via_diameter_um = 650.0;

    const auto e1 = DruRuleEngine::compile(pcb, r1);
    const auto e_dia = DruRuleEngine::compile(pcb, r_dia);
    const auto e_drl = DruRuleEngine::compile(pcb, r_drl);
    const auto e_def = DruRuleEngine::compile(pcb, r_def_dia);
    REQUIRE(e1.ok());
    REQUIRE(e_dia.ok());
    REQUIRE(e_drl.ok());
    REQUIRE(e_def.ok());

    CHECK(e1.state_fingerprint() != e_dia.state_fingerprint());
    CHECK(e1.state_fingerprint() != e_drl.state_fingerprint());
    CHECK(e1.state_fingerprint() != e_def.state_fingerprint());
    CHECK(e_dia.state_fingerprint() != e_drl.state_fingerprint());
}

// ===========================================================================
// Wave 99 Plan Item 1122 — 9 PR #214 Kelvin Audit & Escalation Hardening Tests
// ===========================================================================

TEST_CASE("Item 1122 T07: analytic curved overlap catches two 1000 um-radius vias at x=+-500 vs +-600 x +-862 star",
          "[dru][dru_rules][item1122]") {
    // Two circular vias of radius 1000 um (size 2.0 mm) centered at (19.5, 10) and (20.5, 10) mm
    // (x = +-500 um relative to star center (20, 10)). Their exact analytic intersection lens
    // peaks at (20, 10 +- 0.8660254 mm) = +-866.0254 um, extending 4.0254 um past a +-600 x +-862 um
    // star pad (1.200 x 1.724 mm). Inscribed polygonization previously hid this non-star overlap!
    auto make_via_lens_pcb = [](double star_h_mm) {
        std::ostringstream os;
        os << "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
           << "  (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n"
           << "  (net 0 \"\") (net 1 \"PWR\")\n"
           << "  (footprint \"R:R\" (layer \"F.Cu\") (at 20 10) (property \"Reference\" \"R1\")\n"
           << "    (pad \"1\" smd rect (at 0 0) (size 1.2 " << star_h_mm
           << ") (layers \"F.Cu\") (net 1 \"PWR\") (uuid \"p-star\")))\n"
           << "  (footprint \"U:P\" (layer \"F.Cu\") (at 10 10) (property \"Reference\" \"U1\")\n"
           << "    (pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"PWR\") (uuid \"p-pwr\")))\n"
           << "  (footprint \"U:S\" (layer \"F.Cu\") (at 30 10) (property \"Reference\" \"U2\")\n"
           << "    (pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"PWR\") (uuid \"p-sns\")))\n"
           << "  (group \"sense:R1.1\" (uuid \"g-t07\") (members \"p-sns\"))\n"
           << "  (segment (start 10 10) (end 19.5 10) (width 0.2) (layer \"F.Cu\") (net 1))\n"
           << "  (segment (start 20.5 10) (end 30 10) (width 0.2) (layer \"F.Cu\") (net 1))\n"
           << "  (via (at 19.5 10) (size 2.0) (drill 0.3) (layers \"F.Cu\" \"F.Cu\") (net 1))\n"
           << "  (via (at 20.5 10) (size 2.0) (drill 0.3) (layers \"F.Cu\" \"F.Cu\") (net 1))\n"
           << ")\n";
        return os.str();
    };

    // Star +-600 x +-862 um (height 1.724 mm): lens peaks at +-866.0254 um -> MUST FAIL!
    {
        const auto pcb = read_kicad_pcb(make_via_lens_pcb(1.724));
        const auto eng = DruRuleEngine::compile(pcb, {});
        REQUIRE(eng.ok());
        REQUIRE(eng.kelvin_sense_rules().size() == 1);
        const auto audit = eng.verify_kelvin_routing(pcb, eng.kelvin_sense_rules()[0]);
        CHECK_FALSE(audit.valid);
        REQUIRE_FALSE(audit.violations.empty());
        CHECK_THAT(audit.violations[0], ContainsSubstring("shorts to power branch outside star pad"));
    }

    // Even tighter star +-600 x +-864.5 um (height 1.729 mm, only 1.525 um shy of 866.0254) -> MUST FAIL!
    {
        const auto pcb = read_kicad_pcb(make_via_lens_pcb(1.729));
        const auto eng = DruRuleEngine::compile(pcb, {});
        REQUIRE(eng.ok());
        CHECK_FALSE(eng.verify_kelvin_routing(pcb, eng.kelvin_sense_rules()[0]).valid);
    }

    // Star +-600 x +-868 um (height 1.736 mm): encloses entire +-866.0254 lens -> VALID!
    {
        const auto pcb = read_kicad_pcb(make_via_lens_pcb(1.736));
        const auto eng = DruRuleEngine::compile(pcb, {});
        REQUIRE(eng.ok());
        CHECK(eng.verify_kelvin_routing(pcb, eng.kelvin_sense_rules()[0]).valid);
    }
}

TEST_CASE("Item 1122 T14: exact roundrect, trapezoid, and custom star pad copper and refusal of unsupported shapes",
          "[dru][dru_rules][item1122]") {
    // 1. Roundrect star pad 2.0 x 2.0 mm (roundrect_rratio 0.25 -> corner radius 500 um) at (20, 20):
    //    Corner bbox reaches (21.0, 21.0), but actual rounded copper stops at (20.85355, 20.85355).
    //    A join at (20.95, 20.95) is inside the bounding rect yet 136.4 um outside the roundrect!
    {
        const std::string rr_pcb_bad = R"PCB(
(kicad_pcb (version 20260206) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
  (net 0 "") (net 1 "PWR")
  (footprint "R:R" (layer "F.Cu") (at 20 20) (property "Reference" "R1")
    (pad "1" smd roundrect (at 0 0) (size 2.0 2.0) (layers "F.Cu") (roundrect_rratio 0.25) (net 1 "PWR") (uuid "p-star")))
  (footprint "U:P" (layer "F.Cu") (at 25 20.95) (property "Reference" "U1")
    (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "PWR") (uuid "p-pwr")))
  (footprint "U:S" (layer "F.Cu") (at 20.95 25) (property "Reference" "U2")
    (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "PWR") (uuid "p-sns")))
  (group "sense:R1.1" (uuid "g-rr") (members "p-sns"))
  (segment (start 25 20.95) (end 20.95 20.95) (width 0.1) (layer "F.Cu") (net 1))
  (segment (start 20.95 25) (end 20.95 20.95) (width 0.1) (layer "F.Cu") (net 1))
  (segment (start 20.95 20.95) (end 20 20) (width 0.1) (layer "F.Cu") (net 1))
)
)PCB";
        const auto pcb = read_kicad_pcb(rr_pcb_bad);
        const auto eng = DruRuleEngine::compile(pcb, {});
        REQUIRE(eng.ok());
        REQUIRE(eng.kelvin_sense_rules().size() == 1);
        const int fcu = eng.layer_index("F.Cu");
        const int npwr = eng.net_index("PWR");

        // check_kelvin_join rejects the rounded-off corner at (20950, 20950) and accepts true copper at (20700, 20700).
        CHECK(eng.check_kelvin_join(npwr, {20950.0, 20950.0}, fcu).verdict == KelvinJoinVerdict::RejectedNonStarJoin);
        CHECK(eng.check_kelvin_join(npwr, {20700.0, 20700.0}, fcu).verdict == KelvinJoinVerdict::AcceptedAtStarPad);
        // verify_kelvin_routing rejects the corner join outside the roundrect copper!
        CHECK_FALSE(eng.verify_kelvin_routing(pcb, eng.kelvin_sense_rules()[0]).valid);
    }

    // 2. Trapezoid star pad: 2.0 x 2.0 mm at (20, 20) with (rect_delta 0.0 1.2) ->
    //    top edge y=19 narrows to x in [19.6..20.4] (half-width 0.4 mm), bottom edge y=21 widens to [18.4..21.6].
    //    Point (20.8, 19.1) is inside the 2x2 bounding rect yet OUTSIDE the tapered top corner!
    {
        const std::string trap_pcb = R"PCB(
(kicad_pcb (version 20260206) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
  (net 0 "") (net 1 "PWR")
  (footprint "R:R" (layer "F.Cu") (at 20 20) (property "Reference" "R1")
    (pad "1" smd trapezoid (at 0 0) (size 2.0 2.0) (rect_delta 0.0 1.2) (layers "F.Cu") (net 1 "PWR") (uuid "p-star")))
  (footprint "U:P" (layer "F.Cu") (at 25 19.1) (property "Reference" "U1")
    (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "PWR") (uuid "p-pwr")))
  (footprint "U:S" (layer "F.Cu") (at 20.8 15) (property "Reference" "U2")
    (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "PWR") (uuid "p-sns")))
  (group "sense:R1.1" (uuid "g-trap") (members "p-sns"))
  (segment (start 25 19.1) (end 20.8 19.1) (width 0.1) (layer "F.Cu") (net 1))
  (segment (start 20.8 15) (end 20.8 19.1) (width 0.1) (layer "F.Cu") (net 1))
  (segment (start 20.8 19.1) (end 20 20) (width 0.1) (layer "F.Cu") (net 1))
)
)PCB";
        const auto pcb = read_kicad_pcb(trap_pcb);
        const auto eng = DruRuleEngine::compile(pcb, {});
        REQUIRE(eng.ok());
        const int fcu = eng.layer_index("F.Cu");
        const int npwr = eng.net_index("PWR");
        CHECK(eng.check_kelvin_join(npwr, {20800.0, 19100.0}, fcu).verdict == KelvinJoinVerdict::RejectedNonStarJoin);
        CHECK(eng.check_kelvin_join(npwr, {20800.0, 20900.0}, fcu).verdict == KelvinJoinVerdict::AcceptedAtStarPad);
        CHECK_FALSE(eng.verify_kelvin_routing(pcb, eng.kelvin_sense_rules()[0]).valid);
    }

    // 3. Custom star pad with gr_rect wing extending to x=+3.0 mm: join on custom wing is ACCEPTED,
    //    join outside custom copper is REJECTED; unsupported custom gr_arc primitive is REFUSED at compile & audit!
    {
        const std::string custom_ok_pcb = R"PCB(
(kicad_pcb (version 20260206) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
  (net 0 "") (net 1 "PWR")
  (footprint "R:R" (layer "F.Cu") (at 20 20) (property "Reference" "R1")
    (pad "1" smd custom (at 0 0) (size 0.6 0.6) (layers "F.Cu") (net 1 "PWR") (uuid "p-star")
      (options (clearance outline) (anchor rect))
      (primitives
        (gr_rect (start 0 -0.5) (end 3.0 0.5) (width 0) (fill yes)))))
  (footprint "U:P" (layer "F.Cu") (at 10 20) (property "Reference" "U1")
    (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "PWR") (uuid "p-pwr")))
  (footprint "U:S" (layer "F.Cu") (at 22.5 25) (property "Reference" "U2")
    (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "PWR") (uuid "p-sns")))
  (group "sense:R1.1" (uuid "g-cust") (members "p-sns"))
  (segment (start 10 20) (end 20 20) (width 0.2) (layer "F.Cu") (net 1))
  (segment (start 22.5 25) (end 22.5 20) (width 0.2) (layer "F.Cu") (net 1))
)
)PCB";
        const auto pcb = read_kicad_pcb(custom_ok_pcb);
        const auto eng = DruRuleEngine::compile(pcb, {});
        REQUIRE(eng.ok());
        const int fcu = eng.layer_index("F.Cu");
        const int npwr = eng.net_index("PWR");
        CHECK(eng.check_kelvin_join(npwr, {22500.0, 20000.0}, fcu).verdict == KelvinJoinVerdict::AcceptedAtStarPad);
        CHECK(eng.check_kelvin_join(npwr, {22500.0, 21000.0}, fcu).verdict == KelvinJoinVerdict::RejectedNonStarJoin);
        CHECK(eng.verify_kelvin_routing(pcb, eng.kelvin_sense_rules()[0]).valid);

        // Unsupported custom primitive (gr_arc) and chamfered pad are refused at compile AND audit time!
        const std::string custom_unsupported = R"PCB(
(kicad_pcb (version 20260206) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
  (net 0 "") (net 1 "PWR")
  (footprint "R:R" (layer "F.Cu") (at 20 20) (property "Reference" "R1")
    (pad "1" smd custom (at 0 0) (size 0.6 0.6) (layers "F.Cu") (net 1 "PWR") (uuid "p-star")
      (primitives (gr_arc (start 0 0) (mid 1 1) (end 2 0) (width 0.2)))))
  (footprint "U:S" (layer "F.Cu") (at 22.5 25) (property "Reference" "U2")
    (pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "PWR") (uuid "p-sns")))
  (group "sense:R1.1" (uuid "g-cust-bad") (members "p-sns"))
)
)PCB";
        const auto bad_pcb = read_kicad_pcb(custom_unsupported);
        const auto bad_eng = DruRuleEngine::compile(bad_pcb, {});
        CHECK_FALSE(bad_eng.ok());
        CHECK(bad_eng.kelvin_sense_rules().empty());
        // Direct audit against a pre-compiled rule also explicitly refuses the unsupported star shape!
        const auto bad_audit = eng.verify_kelvin_routing(bad_pcb, eng.kelvin_sense_rules()[0]);
        CHECK_FALSE(bad_audit.valid);
        REQUIRE_FALSE(bad_audit.violations.empty());
        CHECK_THAT(bad_audit.violations[0], ContainsSubstring("unsupported"));
    }
}

TEST_CASE("Item 1122 T18: verify_kelvin_routing validates star net and uses audited board star geometry",
          "[dru][dru_rules][item1122]") {
    auto make_t18_pcb = [](double star_x_mm, const std::string& star_net, int star_net_id,
                           double join_x_mm) {
        std::ostringstream os;
        os << "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
           << "  (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n"
           << "  (net 0 \"\") (net 1 \"PWR\") (net 2 \"OTHER\")\n"
           << "  (footprint \"R:R\" (layer \"F.Cu\") (at " << star_x_mm << " 10) (property \"Reference\" \"R1\")\n"
           << "    (pad \"1\" smd rect (at 0 0) (size 1.0 1.0) (layers \"F.Cu\") (net " << star_net_id << " \""
           << star_net << "\") (uuid \"p-star\")))\n"
           << "  (footprint \"U:P\" (layer \"F.Cu\") (at 2 10) (property \"Reference\" \"U1\")\n"
           << "    (pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"PWR\") (uuid \"p-pwr\")))\n"
           << "  (footprint \"U:S\" (layer \"F.Cu\") (at 10 20) (property \"Reference\" \"U2\")\n"
           << "    (pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"PWR\") (uuid \"p-sns\")))\n"
           << "  (group \"sense:R1.1\" (uuid \"g-t18\") (members \"p-sns\"))\n"
           << "  (segment (start 2 10) (end " << join_x_mm << " 10) (width 0.2) (layer \"F.Cu\") (net 1))\n"
           << "  (segment (start 10 20) (end " << join_x_mm << " 10) (width 0.2) (layer \"F.Cu\") (net 1))\n"
           << ")\n";
        return os.str();
    };

    const auto orig_pcb = read_kicad_pcb(make_t18_pcb(10.0, "PWR", 1, 10.0));
    const auto eng = DruRuleEngine::compile(orig_pcb, {});
    REQUIRE(eng.ok());
    REQUIRE(eng.kelvin_sense_rules().size() == 1);
    const auto& krule = eng.kelvin_sense_rules()[0];
    CHECK(eng.verify_kelvin_routing(orig_pcb, krule).valid);

    // 1. Star pad reassigned to another net on the audited PCB -> MUST FAIL!
    const auto reassigned_pcb = read_kicad_pcb(make_t18_pcb(10.0, "OTHER", 2, 10.0));
    const auto reassigned_audit = eng.verify_kelvin_routing(reassigned_pcb, krule);
    CHECK_FALSE(reassigned_audit.valid);
    REQUIRE_FALSE(reassigned_audit.violations.empty());
    CHECK_THAT(reassigned_audit.violations[0], ContainsSubstring("OTHER"));

    // 2. Star pad moved from x=10 to x=20 while tracks still join at stale x=10 -> MUST FAIL!
    const auto moved_stale_pcb = read_kicad_pcb(make_t18_pcb(20.0, "PWR", 1, 10.0));
    const auto moved_stale_audit = eng.verify_kelvin_routing(moved_stale_pcb, krule);
    CHECK_FALSE(moved_stale_audit.valid);
    CHECK_FALSE(moved_stale_audit.violations.empty());

    // 3. Star pad moved to x=20 AND tracks cleanly re-routed to audited star at x=20 -> VALID!
    const auto moved_rerouted_pcb = read_kicad_pcb(make_t18_pcb(20.0, "PWR", 1, 20.0));
    CHECK(eng.verify_kelvin_routing(moved_rerouted_pcb, krule).valid);
}

TEST_CASE("Item 1122 T28: non-star plated sense pad acts as F.Cu-B.Cu connectivity bridge in Kelvin audit",
          "[dru][dru_rules][item1122]") {
    // Plated through-hole sense pad U_SNS1.1 (F.Cu & B.Cu) at (30, 40) bridges F.Cu and B.Cu:
    //  - Case A (legal bridge): U_SNS2.1 on B.Cu connects via B.Cu trace to U_SNS1.1, which
    //    bridges through its plated barrel to F.Cu trace reaching star R12.2 -> VALID!
    //  - Case B (illegal short via bridge): B.Cu power trace from J_PWR.1 hits U_SNS1.1 on B.Cu,
    //    shorting power through U_SNS1.1's plated barrel into the F.Cu sense branch (U_SNS2.1) -> INVALID!
    const std::string legal_bridge_pcb = R"PCB(
(kicad_pcb (version 20260206) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
  (net 0 "") (net 1 "PWR")
  (footprint "R:R" (layer "F.Cu") (at 30 30) (property "Reference" "R12")
    (pad "2" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu") (net 1 "PWR") (uuid "p-star")))
  (footprint "J:P" (layer "F.Cu") (at 10 30) (property "Reference" "J_PWR")
    (pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu") (net 1 "PWR") (uuid "p-pwr")))
  (footprint "U:S1" (layer "F.Cu") (at 30 40) (property "Reference" "U_SNS1")
    (pad "1" thru_hole circle (at 0 0) (size 1.2 1.2) (drill 0.6) (layers "*.Cu") (net 1 "PWR") (uuid "p-sns1")))
  (footprint "U:S2" (layer "B.Cu") (at 30 50) (property "Reference" "U_SNS2")
    (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "B.Cu") (net 1 "PWR") (uuid "p-sns2")))
  (group "sense:R12.2" (uuid "g-t28-ok") (members "p-sns1" "p-sns2"))
  (segment (start 10 30) (end 30 30) (width 0.5) (layer "F.Cu") (net 1))
  (segment (start 30 40) (end 30 30) (width 0.2) (layer "F.Cu") (net 1))
  (segment (start 30 50) (end 30 40) (width 0.2) (layer "B.Cu") (net 1))
)
)PCB";
    {
        const auto pcb = read_kicad_pcb(legal_bridge_pcb);
        const auto eng = DruRuleEngine::compile(pcb, {});
        REQUIRE(eng.ok());
        REQUIRE(eng.kelvin_sense_rules().size() == 1);
        const auto audit = eng.verify_kelvin_routing(pcb, eng.kelvin_sense_rules()[0]);
        CHECK(audit.valid);
        CHECK(audit.violations.empty());
    }

    const std::string short_bridge_pcb = R"PCB(
(kicad_pcb (version 20260206) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
  (net 0 "") (net 1 "PWR")
  (footprint "R:R" (layer "F.Cu") (at 30 30) (property "Reference" "R12")
    (pad "2" smd rect (at 0 0) (size 1.0 1.0) (layers "F.Cu") (net 1 "PWR") (uuid "p-star")))
  (footprint "J:P" (layer "B.Cu") (at 10 40) (property "Reference" "J_PWR")
    (pad "1" smd rect (at 0 0) (size 1.0 1.0) (layers "B.Cu") (net 1 "PWR") (uuid "p-pwr")))
  (footprint "U:S1" (layer "F.Cu") (at 30 40) (property "Reference" "U_SNS1")
    (pad "1" thru_hole circle (at 0 0) (size 1.2 1.2) (drill 0.6) (layers "*.Cu") (net 1 "PWR") (uuid "p-sns1")))
  (footprint "U:S2" (layer "F.Cu") (at 30 35) (property "Reference" "U_SNS2")
    (pad "1" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "PWR") (uuid "p-sns2")))
  (group "sense:R12.2" (uuid "g-t28-bad") (members "p-sns1" "p-sns2"))
  (segment (start 30 40) (end 30 30) (width 0.2) (layer "F.Cu") (net 1))
  (segment (start 10 40) (end 30 40) (width 0.5) (layer "B.Cu") (net 1))
)
)PCB";
    {
        const auto pcb = read_kicad_pcb(short_bridge_pcb);
        const auto eng = DruRuleEngine::compile(pcb, {});
        REQUIRE(eng.ok());
        const auto audit = eng.verify_kelvin_routing(pcb, eng.kelvin_sense_rules()[0]);
        CHECK_FALSE(audit.valid);
        // BOTH U_SNS1.1 and U_SNS2.1 (which reaches J_PWR ONLY through U_SNS1.1's F.Cu-B.Cu barrel!) must report shorts!
        bool sns2_shorted = false;
        for (const auto& v : audit.violations) {
            if (v.find("U_SNS2.1") != std::string::npos && v.find("shorts to power branch") != std::string::npos) {
                sns2_shorted = true;
            }
        }
        CHECK(sns2_shorted);
    }
}

TEST_CASE("Item 1122 T19: evaluate_escalation rejects unresolved primary or misspelled peer net names",
          "[dru][dru_rules][item1122]") {
    const KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    const KiCadDesignRules rules = make_test_rules();
    DruEngineConfig cfg;
    cfg.keep_away_rules = {
        {"analog_noisy", {KeepAwaySelector::Kind::Class, "ANALOG"},
         {KeepAwaySelector::Kind::Class, "NOISY"}, 800.0, 0.0, 0.0},
    };
    const auto eng = DruRuleEngine::compile(pcb, rules, cfg);
    REQUIRE(eng.ok());

    // Misspelled peer "NOISY_CLKK" must be refused rather than silently bypassing the 800 um keep-away!
    EscalationRequest bad_peer;
    bad_peer.net_name = "ANALOG_IN";
    bad_peer.peer_net_name = "NOISY_CLKK";
    bad_peer.requested_clearance_um = 200.0;
    const auto peer_res = eng.evaluate_escalation(bad_peer);
    CHECK_FALSE(peer_res.accepted);
    CHECK_THAT(peer_res.reason, ContainsSubstring("unknown peer net"));

    // Unknown and empty primary net names are also explicitly refused.
    EscalationRequest bad_primary;
    bad_primary.net_name = "DOES_NOT_EXIST";
    const auto prim_res = eng.evaluate_escalation(bad_primary);
    CHECK_FALSE(prim_res.accepted);
    CHECK_THAT(prim_res.reason, ContainsSubstring("unknown primary net"));

    EscalationRequest empty_primary;
    const auto empty_res = eng.evaluate_escalation(empty_primary);
    CHECK_FALSE(empty_res.accepted);
    CHECK_THAT(empty_res.reason, ContainsSubstring("empty primary net"));
}

TEST_CASE("Item 1122 T20: peer-omitted escalation merges ordinary net-class and layer clearances across all peer nets",
          "[dru][dru_rules][item1122]") {
    const KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    KiCadDesignRules rules = make_test_rules();
    // Add an inner-layer clearance constraint on RF_50 (650 um on In2.Cu) to verify layer clearances too.
    KiCadLayerConstraint rf_in2;
    rf_in2.name = "rf_in2_clr";
    rf_in2.layer_pattern = "In2.Cu";
    rf_in2.net_class_pattern = "RF_50OHM";
    rf_in2.min_clearance_um = 650.0;
    rules.layer_constraints.push_back(rf_in2);

    const auto eng = DruRuleEngine::compile(pcb, rules);
    REQUIRE(eng.ok());
    const int fcu = eng.layer_index("F.Cu");

    // On F.Cu with peer omitted, SIG_A (Default 200 um) must merge HV_RAIL's 500 um class clearance!
    EscalationRequest omitted_fcu;
    omitted_fcu.net_name = "SIG_A";
    omitted_fcu.layer_idx = fcu;
    omitted_fcu.requested_width_um = 250.0;
    omitted_fcu.requested_clearance_um = 200.0;
    const auto r_fcu_bad = eng.evaluate_escalation(omitted_fcu);
    CHECK_FALSE(r_fcu_bad.accepted);
    CHECK(r_fcu_bad.original_clearance_um == Approx(500.0));

    omitted_fcu.requested_clearance_um = 500.0;
    CHECK(eng.evaluate_escalation(omitted_fcu).accepted);

    // Explicitly targeting Default peer SIG_B on F.Cu needs only 200 um.
    EscalationRequest explicit_sig_b;
    explicit_sig_b.net_name = "SIG_A";
    explicit_sig_b.peer_net_name = "SIG_B";
    explicit_sig_b.layer_idx = fcu;
    explicit_sig_b.requested_width_um = 250.0;
    explicit_sig_b.requested_clearance_um = 200.0;
    const auto r_sig_b = eng.evaluate_escalation(explicit_sig_b);
    CHECK(r_sig_b.accepted);
    CHECK(r_sig_b.original_clearance_um == Approx(200.0));

    // Board-wide (layer_idx = -1) with peer omitted also merges RF_50's 650 um In2.Cu layer clearance!
    EscalationRequest board_wide;
    board_wide.net_name = "SIG_A";
    board_wide.requested_width_um = 250.0;
    board_wide.requested_clearance_um = 500.0;
    const auto r_bw = eng.evaluate_escalation(board_wide);
    CHECK_FALSE(r_bw.accepted);
    CHECK(r_bw.original_clearance_um == Approx(650.0));
}

TEST_CASE("Item 1122 T21: segment-only escalation request conservatively enforces via-area bounds",
          "[dru][dru_rules][item1122]") {
    const KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    const KiCadDesignRules rules = make_test_rules();
    DruEngineConfig cfg;
    cfg.raw_dru_text = R"DRU(
        (version 1)
        (rule "bga_large_via"
            (priority 20)
            (condition "A.insideArea('BGA_AREA')")
            (constraint via_diameter (min 0.80mm))
        )
    )DRU";
    const auto eng = DruRuleEngine::compile(pcb, rules, cfg);
    REQUIRE(eng.ok());

    // Segment-only request (segment outside BGA_AREA, point_um omitted!):
    // via location is unknown, so the 800 um BGA_AREA via rule MUST still be enforced!
    EscalationRequest seg_only;
    seg_only.net_name = "SIG_A";
    seg_only.peer_net_name = "SIG_B";
    seg_only.segment_um = std::make_pair(Vec2{10000.0, 10000.0}, Vec2{20000.0, 10000.0});
    seg_only.requested_via_diameter_um = 600.0;
    const auto res_seg = eng.evaluate_escalation(seg_only);
    CHECK_FALSE(res_seg.accepted);
    CHECK(res_seg.original_via_diameter_um == Approx(800.0));

    // Requesting 800 um via diameter on the same segment-only request succeeds.
    seg_only.requested_via_diameter_um = 800.0;
    CHECK(eng.evaluate_escalation(seg_only).accepted);

    // Supplying explicit via point_um outside BGA_AREA allows the 600 um default via.
    EscalationRequest with_point = seg_only;
    with_point.point_um = Vec2{15000.0, 10000.0};
    with_point.requested_via_diameter_um = 600.0;
    const auto res_pt = eng.evaluate_escalation(with_point);
    CHECK(res_pt.accepted);
    CHECK(res_pt.original_via_diameter_um == Approx(600.0));
}

TEST_CASE("Item 1122 T22: check_via_annular enforces annular_width max_um",
          "[dru][dru_rules][item1122]") {
    const KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    const KiCadDesignRules rules = make_test_rules();
    DruEngineConfig cfg;
    cfg.raw_dru_text = R"DRU(
        (version 1)
        (rule "max_annular_100"
            (priority 20)
            (condition "A.NetName == 'SIG_A'")
            (constraint annular_width (max 0.10mm))
        )
    )DRU";
    cfg.escalation.mode = EscalationMode::Disclosed;
    cfg.escalation.fab_tier = FabTier::Advanced;
    cfg.escalation.max_step = EscalationStep::FabFloorStepDown;
    const auto eng = DruRuleEngine::compile(pcb, rules, cfg);
    REQUIRE(eng.ok());

    // 600 um via / 300 um drill -> 150 um annular > 100 um max -> REFUSED!
    EscalationRequest over_ann;
    over_ann.net_name = "SIG_A";
    over_ann.peer_net_name = "SIG_B";
    over_ann.requested_via_diameter_um = 600.0;
    over_ann.requested_via_drill_um = 300.0;
    const auto r_over = eng.evaluate_escalation(over_ann);
    CHECK_FALSE(r_over.accepted);
    CHECK_THAT(r_over.reason, ContainsSubstring("exceeding maximum"));

    // 550 um via / 300 um drill -> 125 um annular > 100 um max -> REFUSED!
    over_ann.requested_via_diameter_um = 550.0;
    CHECK_FALSE(eng.evaluate_escalation(over_ann).accepted);

    // 500 um via / 300 um drill -> 100 um annular (<= 100 um max and >= 75 um min) -> ACCEPTED!
    EscalationRequest ok_ann = over_ann;
    ok_ann.requested_via_diameter_um = 500.0;
    ok_ann.requested_via_drill_um = 300.0;
    const auto r_ok = eng.evaluate_escalation(ok_ann);
    CHECK(r_ok.accepted);
    CHECK(r_ok.effective_via_diameter_um == Approx(500.0));
    CHECK(r_ok.effective_via_drill_um == Approx(300.0));

    // 440 um via / 300 um drill -> 70 um annular < 75 um board min -> REFUSED!
    ok_ann.requested_via_diameter_um = 440.0;
    const auto r_under = eng.evaluate_escalation(ok_ann);
    CHECK_FALSE(r_under.accepted);
    CHECK_THAT(r_under.reason, ContainsSubstring("below minimum"));
}

TEST_CASE("Item 1122 T23: finalize_accept enforces non-relaxable board_rules.min_* and hard keep-away floors across disclosed steps",
          "[dru][dru_rules][item1122]") {
    const KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    KiCadDesignRules rules = make_test_rules();
    // Set board manufacturing minimums strictly ABOVE HDI fab preset (75 / 75 / 200 / 100):
    rules.board_rules.min_track_width_um = 120.0;
    rules.board_rules.min_clearance_um = 150.0;
    rules.board_rules.min_via_diameter_um = 350.0;
    rules.board_rules.min_via_drill_um = 180.0;
    rules.board_rules.min_via_annular_width_um = 75.0;

    DruEngineConfig cfg;
    cfg.keep_away_rules = {
        {"analog_noisy_800", {KeepAwaySelector::Kind::Class, "ANALOG"},
         {KeepAwaySelector::Kind::Class, "NOISY"}, 800.0, 0.0, 0.0},
    };
    cfg.escalation.mode = EscalationMode::Disclosed;
    cfg.escalation.fab_tier = FabTier::Hdi;  // 75 / 75 / 200 / 100 (below board_rules.min_*)
    cfg.escalation.max_step = EscalationStep::FabFloorStepDown;
    cfg.escalation.neckdown_width_um = 80.0;

    const auto eng = DruRuleEngine::compile(pcb, rules, cfg);
    REQUIRE(eng.ok());

    // 1. TaperedNeckDown below board_rules.min_track_width_um (90 < 120) -> REFUSED!
    EscalationRequest nd_low;
    nd_low.net_name = "SIG_A";
    nd_low.peer_net_name = "SIG_B";
    nd_low.needs_neckdown = true;
    nd_low.requested_width_um = 90.0;
    const auto r_nd_low = eng.evaluate_escalation(nd_low);
    CHECK_FALSE(r_nd_low.accepted);
    CHECK_THAT(r_nd_low.reason, ContainsSubstring("non-relaxable board minimum"));

    // TaperedNeckDown at board minimum (120 >= 120) -> ACCEPTED!
    nd_low.requested_width_um = 120.0;
    CHECK(eng.evaluate_escalation(nd_low).accepted);

    // 2. FabFloorStepDown below each board_rules.min_* (width, clearance, via_diameter, via_drill) -> REFUSED!
    {
        EscalationRequest w_low;
        w_low.net_name = "SIG_A";
        w_low.peer_net_name = "SIG_B";
        w_low.requested_width_um = 100.0;      // < 120
        w_low.requested_clearance_um = 150.0;
        CHECK_FALSE(eng.evaluate_escalation(w_low).accepted);

        EscalationRequest c_low;
        c_low.net_name = "SIG_A";
        c_low.peer_net_name = "SIG_B";
        c_low.requested_width_um = 120.0;
        c_low.requested_clearance_um = 100.0;  // < 150
        CHECK_FALSE(eng.evaluate_escalation(c_low).accepted);

        EscalationRequest vd_low;
        vd_low.net_name = "SIG_A";
        vd_low.peer_net_name = "SIG_B";
        vd_low.requested_via_diameter_um = 330.0;  // < 350 (with drill 180 -> 75 um annular ok, still < min_via_diameter!)
        vd_low.requested_via_drill_um = 180.0;
        CHECK_FALSE(eng.evaluate_escalation(vd_low).accepted);

        EscalationRequest vdr_low;
        vdr_low.net_name = "SIG_A";
        vdr_low.peer_net_name = "SIG_B";
        vdr_low.requested_via_diameter_um = 360.0;
        vdr_low.requested_via_drill_um = 150.0;  // < 180
        CHECK_FALSE(eng.evaluate_escalation(vdr_low).accepted);

        // Meeting every board minimum (120 / 150 / 350 / 180 -> annular 85 >= 75) -> ACCEPTED!
        EscalationRequest valid_step;
        valid_step.net_name = "SIG_A";
        valid_step.peer_net_name = "SIG_B";
        valid_step.requested_width_um = 120.0;
        valid_step.requested_clearance_um = 150.0;
        valid_step.requested_via_diameter_um = 350.0;
        valid_step.requested_via_drill_um = 180.0;
        const auto r_valid = eng.evaluate_escalation(valid_step);
        CHECK(r_valid.accepted);
        CHECK(r_valid.step_applied == EscalationStep::FabFloorStepDown);
    }

    // 3. Disclosed FabFloorStepDown MUST NOT relax clearance below hard --keep-away floor (800 um),
    //    whether peer_net_name is NOISY_CLK or omitted!
    {
        EscalationRequest ka_explicit;
        ka_explicit.net_name = "ANALOG_IN";
        ka_explicit.peer_net_name = "NOISY_CLK";
        ka_explicit.requested_width_um = 120.0;
        ka_explicit.requested_clearance_um = 400.0;  // >= 150 board min, < 800 hard keep-away!
        const auto r_ka1 = eng.evaluate_escalation(ka_explicit);
        CHECK_FALSE(r_ka1.accepted);
        CHECK_THAT(r_ka1.reason, ContainsSubstring("hard keep-away floor"));

        EscalationRequest ka_omitted;
        ka_omitted.net_name = "ANALOG_IN";
        ka_omitted.requested_width_um = 120.0;
        ka_omitted.requested_clearance_um = 400.0;
        const auto r_ka2 = eng.evaluate_escalation(ka_omitted);
        CHECK_FALSE(r_ka2.accepted);
        CHECK_THAT(r_ka2.reason, ContainsSubstring("hard keep-away floor"));

        // Keeping clearance at 800 um while stepping down width to 120 um IS accepted!
        ka_explicit.requested_clearance_um = 800.0;
        const auto r_ka_ok = eng.evaluate_escalation(ka_explicit);
        CHECK(r_ka_ok.accepted);
        CHECK(r_ka_ok.effective_width_um == Approx(120.0));
        CHECK(r_ka_ok.effective_clearance_um == Approx(800.0));
    }
}
