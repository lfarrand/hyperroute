// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include "kr/dru_rules.hpp"
#include "kr/kicad_pcb.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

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
        auto r = eng.query_clearance({-1, -1, fcu});
        CHECK(r.effective_um == Approx(100.0));
        CHECK(r.source_kind == RuleSourceKind::BoardMinimum);
    }

    // 2. Net class (SIG_B vs SIG_B, Default class = 200 um > board min 100 um)
    {
        auto r = eng.query_clearance({n_sig_b, n_sig_b, fcu});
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
        auto r1 = eng.query_clearance({n_hv, n_sig_b, fcu});
        auto r2 = eng.query_clearance({n_sig_b, n_hv, fcu});
        CHECK(r1.effective_um == Approx(750.0));
        CHECK(r1.source_kind == RuleSourceKind::CustomDruRule);
        CHECK(r1.source_name == "hv_later_same_prio");
        CHECK(r1.rule_priority == 10);
        CHECK(r2.effective_um == Approx(750.0));
        CHECK(r2.source_name == "hv_later_same_prio");
    }

    // 6. Higher explicit (priority 25) beats priority 10, AND is symmetric A<->B!
    {
        auto r1 = eng.query_clearance({n_hv, n_sig_a, fcu});
        auto r2 = eng.query_clearance({n_sig_a, n_hv, fcu});
        CHECK(r1.effective_um == Approx(900.0));
        CHECK(r1.source_name == "hv_highest_prio");
        CHECK(r2.effective_um == Approx(900.0));
        CHECK(r2.source_name == "hv_highest_prio");
    }

    // 7. AB.inDiffPair('USB*') applies between USB_DP and USB_DM, not between USB_DP and SIG_B
    {
        auto r_pair = eng.query_clearance({n_usb_p, n_usb_n, fcu});
        CHECK(r_pair.effective_um == Approx(140.0));
        CHECK(r_pair.source_name == "diff_pair_rule");

        auto r_other = eng.query_clearance({n_usb_p, n_sig_b, fcu});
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
            (layer "outer")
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

    CHECK(eng.query_track_width({n_a, fcu}).effective_um == Approx(220.0));
    CHECK(eng.query_track_width({n_a, in1}).effective_um == Approx(140.0));
    CHECK(eng.query_track_width({n_a, bcu}).effective_um == Approx(300.0));

    CHECK(eng.query_clearance({n_a, n_b, fcu}).effective_um == Approx(180.0));
    CHECK(eng.query_clearance({n_a, n_b, in1}).effective_um == Approx(130.0));
    CHECK(eng.query_clearance({n_a, n_b, bcu}).effective_um == Approx(260.0));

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

    auto clr_ka = eng.query_clearance({n_analog, n_noisy, fcu});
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
        req.requested_width_um = 150.0;
        req.requested_clearance_um = 150.0;
        auto e = strict_eng.evaluate_escalation(req);
        CHECK_FALSE(e.accepted);
        CHECK(e.effective_width_um == Approx(250.0));
        CHECK(e.effective_clearance_um == Approx(200.0));
        CHECK_THAT(e.reason, ContainsSubstring("strict-sizes"));

        EscalationRequest ok_req;
        ok_req.net_name = "SIG_A";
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
        auto w = eng1.query_track_width({0, fcu});
        auto c = eng1.query_clearance({0, eng1.num_nets() > 1 ? 1 : 0, fcu});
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
            (condition "(A.Footprint == 'U1' && A.Footprint == B.Footprint && A.Type == B.Type) || (A.NetClass == 'ANALOG' && A.NetName != 'NO_SUCH')")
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
    extra_r.condition = "A.Footprint == 'U1' && B.Footprint == 'U1'";
    extra_r.constraints.push_back({"clearance", 310.0, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt, {}, "", ""});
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

    CHECK(eng.query_track_width({n_a, in2}).effective_um == Approx(180.0));
    CHECK(eng.query_track_width({n_a, in2}).source_kind == RuleSourceKind::LayerConstraint);

    CHECK(eng.query_clearance({n_hv, n_a, fcu}).effective_um == Approx(720.0));
    CHECK(eng.query_clearance({n_an, n_an, fcu}).effective_um == Approx(210.0));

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
    CHECK(seng.query_track_width({0, 0}).effective_um == Approx(180.0));
    CHECK(seng.query_clearance({0, 0, 0}).effective_um == Approx(215.0));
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
        EscalationRequest r_fg{"KNET", -1, {}, {}, {}, {}, true, false, {}, {}};
        CHECK_FALSE(e0.evaluate_escalation(r_fg).accepted);
        EscalationRequest r_ok{"KNET", -1, {}, {}, {}, {}, false, false, {}, {}};
        CHECK(e0.evaluate_escalation(r_ok).accepted);
        EscalationRequest r_nd{"KNET", -1, 150.0, {}, {}, {}, false, true, {}, {}};
        CHECK_FALSE(e0.evaluate_escalation(r_nd).accepted);
        EscalationRequest r_fab{"KNET", -1, 150.0, 150.0, {}, {}, false, false, {}, {}};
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
        CHECK_FALSE(e_cust.evaluate_escalation({"KNET", -1, 120.0, {}, {}, {}, false, true, {}, {}}).accepted);
        CHECK_FALSE(e_cust.evaluate_escalation({"KNET", -1, 120.0, 80.0, {}, {}, false, false, {}, {}}).accepted);
        CHECK_FALSE(e_cust.evaluate_escalation({"KNET", -1, 120.0, 120.0, 250.0, {}, false, false, {}, {}}).accepted);
        CHECK_FALSE(e_cust.evaluate_escalation({"KNET", -1, 120.0, 120.0, 350.0, 100.0, false, false, {}, {}}).accepted);
        CHECK_FALSE(e_cust.evaluate_escalation({"KNET", -1, -5.0, {}, {}, {}, false, false, {}, {}}).accepted);
        CHECK_FALSE(e_cust.evaluate_escalation({"KNET", -1, std::numeric_limits<double>::quiet_NaN(), {}, {}, {}, false, false, {}, {}}).accepted);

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
    auto wr = eng.query_track_width({n_a, fcu});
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
    CHECK(eng.query_clearance({n_a, n_b, fcu}).effective_um == Approx(350.0));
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
    CHECK(eng.query_clearance({nx, nx, fcu}).effective_um == Approx(250.0));
    // min > max conflict flagged
    auto cy = eng.query_clearance({ny, ny, fcu});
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
