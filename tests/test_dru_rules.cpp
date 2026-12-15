// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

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
       << "\t\t(pad_to_mask_clearance 0.05)\n"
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
       << "\t\t(fp_rect (start -1 2) (end 1 3) (layer \"B.Mask\"))\n"
       << "\t\t(fp_circle (center 5 5) (end 6 5) (layer \"F.Mask\"))\n"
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

    // L-shaped solder-mask opening on F.Mask:
    //  Vertical leg: x=[20..22], y=[60..70] mm
    //  Horizontal leg: x=[20..30], y=[60..62] mm
    //  Concave notch is x=(22..30], y=(62..70] mm — inside bbox [20..30]x[60..70], outside L-shape!
    os << "\t(gr_poly\n"
       << "\t\t(pts (xy 20 60) (xy 30 60) (xy 30 62) (xy 22 62) (xy 22 70) (xy 20 70))\n"
       << "\t\t(layer \"F.Mask\")\n"
       << "\t\t(uuid \"mask-lshape-1\")\n"
       << "\t)\n";

    os << ")\n";
    return os.str();
}

KiCadDesignRules make_test_rules() {
    KiCadDesignRules r;
    r.board_rules.min_track_width_um = 120.0;
    r.board_rules.min_clearance_um = 150.0;
    r.board_rules.min_via_diameter_um = 400.0;
    r.board_rules.min_via_drill_um = 200.0;
    r.board_rules.min_via_annular_width_um = 100.0;
    r.board_rules.min_hole_clearance_um = 250.0;
    r.board_rules.min_hole_to_hole_um = 300.0;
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
        (rule "pad_specific_high_prio"
            (priority 50)
            (condition "A.Type == 'Pad' && A.NetName == 'HV_RAIL'")
            (constraint clearance (min 0.85mm))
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

    // 1. Board minimum (netless vs netless, no matching custom rule) -> 150 um
    {
        auto r = eng.query_clearance({-1, -1, fcu});
        CHECK(r.effective_um == Approx(150.0));
        CHECK(r.source_kind == RuleSourceKind::BoardMinimum);
    }

    // 2. Net class (SIG_B vs SIG_B, Default class = 200 um > board min 150 um)
    {
        auto r = eng.query_clearance({n_sig_b, n_sig_b, fcu});
        CHECK(r.effective_um == Approx(200.0));
        CHECK(r.source_kind == RuleSourceKind::NetClass);
    }

    // 3. Pad local override (pad-u1-1 has 350 um > Default net class 200 um & general rule)
    {
        ClearanceQuery q;
        q.net_a = n_sig_a;
        q.net_b = n_sig_b;
        q.layer_idx = fcu;
        q.type_a = DruItemType::Pad;
        q.type_b = DruItemType::Track;
        q.pad_uuid_a = "pad-u1-1";
        q.footprint_ref_a = "U1";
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

    // 5. Equal-priority .kicad_dru tie-break: later source declaration wins (hv_later_same_prio = 750 um)
    {
        auto r = eng.query_clearance({n_hv, n_sig_b, fcu});
        CHECK(r.effective_um == Approx(750.0));
        CHECK(r.source_kind == RuleSourceKind::CustomDruRule);
        CHECK(r.source_name == "hv_later_same_prio");
        CHECK(r.rule_priority == 10);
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

    // 7. High-priority pad-targeted .kicad_dru rule (priority 50) overrides footprint clearance
    {
        ClearanceQuery q;
        q.net_a = n_hv;
        q.net_b = n_sig_b;
        q.layer_idx = fcu;
        q.type_a = DruItemType::Pad;
        q.pad_uuid_a = "pad-u1-3";
        q.footprint_ref_a = "U1";
        auto r = eng.query_clearance(q);
        CHECK(r.effective_um == Approx(850.0));
        CHECK(r.source_name == "pad_specific_high_prio");
    }

    // 8. AB.inDiffPair('USB*') applies between USB_DP and USB_DM, not between USB_DP and SIG_B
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

    // Add a concave L-shaped rule area QFP_L1: x=[140..160]x[140..145] U [140..145]x[140..160] mm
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

    // Inside BGA_AREA (105, 105 mm) -> tighter 110 um clearance and 100 um width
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

    // Concave L-shape check: diagonal from (142, 158) to (158, 142) has both ends inside QFP_L1
    // but passes through the concave notch -> NOT inside, DOES intersect!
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

    // Keepout zone ANTENNA_KO on F.Cu: blocks tracks and vias on F.Cu, allows pads/pours, allows B.Cu tracks.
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

    // Outside BGA_AREA: net class via rules (600/300 um, blind/micro allowed from board_rules)
    auto v_out = eng.query_via_rules(n_a, fcu, bcu, Vec2{10000.0, 10000.0});
    CHECK(v_out.diameter.effective_um == Approx(600.0));
    CHECK(v_out.drill.effective_um == Approx(300.0));
    CHECK(v_out.allow_through);
    CHECK(v_out.allow_blind);
    CHECK(v_out.allow_micro);

    // Inside BGA_AREA: custom via rules override diameter/drill, disallow blind/micro, add via_span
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

    // Board hole_clearance = 250 um for SIG_A; custom rule 650 um for HV_RAIL
    CHECK(eng.query_hole_clearance(n_a, fcu).effective_um == Approx(250.0));
    CHECK(eng.query_hole_clearance(n_hv, fcu).effective_um == Approx(650.0));

    // Board hole_to_hole = 300 um outside BGA_AREA; 220 um inside BGA_AREA
    CHECK(eng.query_hole_to_hole(fcu).effective_um == Approx(300.0));
    CHECK(eng.query_hole_to_hole(fcu, Vec2{105000.0, 105000.0}).effective_um == Approx(220.0));

    // Hole-to-hole spacing check: two 300 um drills 500 um apart -> gap = 200 um < 300 um (fail)
    auto h2h_fail = eng.check_hole_to_hole_spacing({0, 0}, 300.0, {500, 0}, 300.0, fcu);
    CHECK_FALSE(h2h_fail.clear);
    CHECK(h2h_fail.min_gap_um == Approx(200.0));
    auto h2h_ok = eng.check_hole_to_hole_spacing({0, 0}, 300.0, {700, 0}, 300.0, fcu);
    CHECK(h2h_ok.clear);

    // Indexed netless obstacles: H1.1 (NPTH 3.2 mm drill at 50,50 mm) & H1.2 (netless SMD 2x2 mm at 60,50 mm, clr 400 um)
    REQUIRE(eng.netless_pad_obstacles().size() == 2);

    // Track passing 400 um from H1.1's drill edge (drill radius 1600 um + hw 100 um + 400 um = 2100 um from center)
    // fails mounting-hole ring of 500 um!
    auto mh_fail = eng.check_netless_pad_and_hole_clearance({48000, 52100}, {52000, 52100}, 100.0, fcu, n_a);
    CHECK_FALSE(mh_fail.clear);
    CHECK_THAT(mh_fail.obstacle_label, ContainsSubstring("mounting_hole:H1.1"));

    // Track passing 600 um from H1.1's drill edge (2300 um from center) passes!
    auto mh_ok = eng.check_netless_pad_and_hole_clearance({48000, 52300}, {52000, 52300}, 100.0, fcu, n_a);
    CHECK(mh_ok.clear);

    // Track passing 350 um from H1.2 netless pad edge (pad at x=[59..61], y=[49..51] mm; track at y=51.45 mm, hw=0.1 -> gap=350 um < 400 um override)
    auto np_fail = eng.check_netless_pad_and_hole_clearance({58000, 51450}, {62000, 51450}, 100.0, fcu, n_a);
    CHECK_FALSE(np_fail.clear);
    CHECK_THAT(np_fail.obstacle_label, ContainsSubstring("netless_pad:H1.2"));

    // Track passing 450 um from H1.2 netless pad edge passes!
    auto np_ok = eng.check_netless_pad_and_hole_clearance({58000, 51550}, {62000, 51550}, 100.0, fcu, n_a);
    CHECK(np_ok.clear);
}

TEST_CASE("Exact-shape L-shaped solder-mask opening clearance passes in concave notch and rejects intrusion",
          "[dru_rules]") {
    KiCadPcb pcb = read_kicad_pcb(make_test_pcb());
    KiCadDesignRules rules = make_test_rules();
    auto eng = DruRuleEngine::compile(pcb, rules);
    REQUIRE(eng.ok());
    // 1 gr_poly on F.Mask + 1 fp_rect on B.Mask + 1 fp_circle on F.Mask = 3
    REQUIRE(eng.solder_mask_opening_count() == 3);

    const int fcu = eng.layer_index("F.Cu");
    const int bcu = eng.layer_index("B.Cu");
    const int n_a = eng.net_index("SIG_A");

    // L-shape mask opening occupies [20..30]x[60..62] U [20..22]x[60..70] mm, mask_clearance = 50 um.
    // Its bounding box is [20..30]x[60..70] mm.
    // Track through the concave notch at (25, 65) -> (29, 69) mm is INSIDE the bbox,
    // yet 3000 um away from the L-shape polygon -> MUST PASS!
    auto notch_res = eng.check_solder_mask_clearance({25000, 65000}, {29000, 69000}, 100.0, fcu, n_a);
    CHECK(notch_res.clear);
    CHECK(notch_res.min_gap_um > 2500.0);

    // Track intruding within 50 um mask clearance of vertical leg x=22 mm (at x=22.12 mm, hw=0.10 mm -> gap=20 um < 50 um) -> MUST FAIL!
    auto intrude_res = eng.check_solder_mask_clearance({22120, 65000}, {22120, 69000}, 100.0, fcu, n_a);
    CHECK_FALSE(intrude_res.clear);
    CHECK(intrude_res.blocking_opening_idx >= 0);
    CHECK_THAT(intrude_res.blocking_name, ContainsSubstring("F.Mask"));

    // Same coordinates on B.Cu ignore the F.Mask opening -> PASS!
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

    // Layer cost multipliers
    CHECK(eng.layer_cost_multiplier(fcu) == Approx(1.0));
    CHECK(eng.layer_cost_multiplier(in1) == Approx(4.5));
    CHECK(eng.layer_cost_multiplier(in2) == Approx(1.0));
    CHECK(eng.layer_cost_multiplier(bcu) == Approx(1.25));

    // Per-net allowed layers
    const int n_rf = eng.net_index("RF_50");
    const int n_a = eng.net_index("SIG_A");
    const int n_b = eng.net_index("SIG_B");
    CHECK(eng.is_layer_allowed(n_rf, fcu));
    CHECK(eng.is_layer_allowed(n_rf, bcu));
    CHECK_FALSE(eng.is_layer_allowed(n_rf, in1));
    CHECK_FALSE(eng.is_layer_allowed(n_rf, in2));
    CHECK(eng.is_layer_allowed(n_a, fcu));
    CHECK_FALSE(eng.is_layer_allowed(n_a, in1));
    CHECK(eng.is_layer_allowed(n_b, in1));  // unrestricted

    // Pairwise symmetric keep-away (O(1) A<->B) + hard clearance integration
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

    // --no-neckdown-classes
    CHECK(eng.is_neckdown_forbidden(n_rf));
    CHECK(eng.is_neckdown_forbidden(eng.net_index("HV_RAIL")));
    CHECK_FALSE(eng.is_neckdown_forbidden(n_a));

    // Error handling: empty allowed-layer mask and invalid layer cost rejected cleanly!
    DruEngineConfig bad_cfg;
    bad_cfg.layer_cost_multipliers = {{"F.Cu", -2.0}, {"NoSuch.Cu", 2.0}};
    bad_cfg.net_layer_restrictions = {
        {NetLayerRestriction::Target::Net, "SIG_A", {"F.Cu"}},
        {NetLayerRestriction::Target::Net, "SIG_A", {"B.Cu"}},  // intersection is empty!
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

        // Join at star pad R12.2 (30, 30 mm) on F.Cu -> Accepted
        auto j_ok = eng.check_kelvin_join(n_pwr, {30000.0, 30000.0}, fcu);
        CHECK(j_ok.verdict == KelvinJoinVerdict::AcceptedAtStarPad);

        // Join at star pad xy on B.Cu (star pad is F.Cu SMD) -> RejectedWrongLayer
        auto j_layer = eng.check_kelvin_join(n_pwr, {30000.0, 30000.0}, bcu);
        CHECK(j_layer.verdict == KelvinJoinVerdict::RejectedWrongLayer);

        // Mid-track T-junction at (20, 30 mm) -> RejectedNonStarJoin
        auto j_bad = eng.check_kelvin_join(n_pwr, {20000.0, 30000.0}, fcu);
        CHECK(j_bad.verdict == KelvinJoinVerdict::RejectedNonStarJoin);

        // Non-Kelvin net -> NotKelvinNet
        CHECK(eng.check_kelvin_join(eng.net_index("SIG_A"), {10000.0, 10000.0}, fcu).verdict ==
              KelvinJoinVerdict::NotKelvinNet);

        // Full copper topology audit passes
        auto audit = eng.verify_kelvin_routing(pcb, krule);
        CHECK(audit.valid);
        CHECK(audit.violations.empty());
    }

    // 2. Illegal mid-track T-junction shortcut
    {
        KiCadPcb pcb = read_kicad_pcb(make_test_pcb(/*kelvin_shortcut=*/true));
        auto eng = DruRuleEngine::compile(pcb, make_test_rules());
        REQUIRE(eng.ok());
        REQUIRE(eng.kelvin_sense_rules().size() == 1);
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

    // 1. Default StrictSizes mode: refuses any narrowing below active rules
    {
        auto strict_eng = DruRuleEngine::compile(pcb, rules);
        REQUIRE(strict_eng.ok());
        CHECK(strict_eng.escalation_policy().mode == EscalationMode::StrictSizes);

        EscalationRequest req;
        req.net_name = "SIG_A";
        req.requested_width_um = 150.0;      // active is 250 um
        req.requested_clearance_um = 150.0;  // active is 200 um
        auto e = strict_eng.evaluate_escalation(req);
        CHECK_FALSE(e.accepted);
        CHECK(e.effective_width_um == Approx(250.0));
        CHECK(e.effective_clearance_um == Approx(200.0));
        CHECK_THAT(e.reason, ContainsSubstring("strict-sizes"));

        // Request meeting active rules is accepted cleanly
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
        cfg.escalation.fab_tier = FabTier::Advanced;  // 90 um track/clr, 300/150 um via
        cfg.escalation.max_step = EscalationStep::FabFloorStepDown;
        cfg.escalation.neckdown_width_um = 120.0;

        auto eng = DruRuleEngine::compile(pcb, rules, cfg);
        REQUIRE(eng.ok());
        CHECK(eng.active_fab_floor().min_track_width_um == Approx(90.0));

        // Step 1: LocalFineGrid (no narrowing) -> accepted
        EscalationRequest r_grid;
        r_grid.net_name = "SIG_B";
        r_grid.needs_fine_grid = true;
        auto e_grid = eng.evaluate_escalation(r_grid);
        CHECK(e_grid.accepted);
        CHECK(e_grid.step_applied == EscalationStep::LocalFineGrid);

        // Step 2: TaperedNeckDown on normal net -> accepted
        EscalationRequest r_nd;
        r_nd.net_name = "SIG_A";
        r_nd.needs_neckdown = true;
        r_nd.requested_width_um = 140.0;
        auto e_nd = eng.evaluate_escalation(r_nd);
        CHECK(e_nd.accepted);
        CHECK(e_nd.step_applied == EscalationStep::TaperedNeckDown);
        CHECK(e_nd.original_width_um == Approx(250.0));
        CHECK(e_nd.effective_width_um == Approx(140.0));

        // Step 3: FabFloorStepDown on normal net down to 100 um (>= 90 um Advanced floor) -> accepted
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

        // Below fab floor (60 um < 90 um) -> REFUSED
        EscalationRequest r_too_small;
        r_too_small.net_name = "NOISY_CLK";
        r_too_small.requested_width_um = 60.0;
        auto e_small = eng.evaluate_escalation(r_too_small);
        CHECK_FALSE(e_small.accepted);
        CHECK_THAT(e_small.reason, ContainsSubstring("below fab floor"));

        // --no-neckdown-classes guard: RF_50 stays protected even under FabFloorStepDown!
        EscalationRequest r_rf;
        r_rf.net_name = "RF_50";
        r_rf.requested_width_um = 150.0;
        r_rf.requested_clearance_um = 150.0;
        auto e_rf = eng.evaluate_escalation(r_rf);
        CHECK_FALSE(e_rf.accepted);
        CHECK(e_rf.neckdown_protected);
        CHECK(e_rf.effective_width_um == Approx(300.0));
        CHECK_THAT(e_rf.reason, ContainsSubstring("--no-neckdown-classes"));

        // Structured versioned JSON disclosure report
        auto report = eng.build_escalation_report({r_rf, r_fab, r_nd, r_grid});
        const std::string json = report.to_json();
        CHECK_THAT(json, ContainsSubstring("\"schema_version\": 1"));
        CHECK_THAT(json, ContainsSubstring("\"mode\": \"disclosed\""));
        CHECK_THAT(json, ContainsSubstring("\"fab_tier\": \"advanced\""));
        CHECK_THAT(json, ContainsSubstring("\"net_name\": \"ANALOG_IN\""));
        CHECK_THAT(json, ContainsSubstring("\"step_applied\": \"fab_floor_step_down\""));
        CHECK_THAT(json, ContainsSubstring("\"neckdown_protected\": true"));
        // Entries sorted deterministically by net_name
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
        {"bench/corpus/krt/rp2350_fpga_eensy_prePlane.kicad_pcb", 2},  // 1 top-level + 1 footprint-nested zone!
        {"bench/corpus/krt/tigard.kicad_pcb", 3},
        {"bench/corpus/krt/ulx3s.kicad_pcb", 32},
        {"bench/corpus/krt/watchy.kicad_pcb", 5},
    };

    for (const auto& b : boards) {
        INFO("board: " << b.rel_path);
        const std::string full = repo_path(b.rel_path);
        const KiCadPcb pcb = read_kicad_pcb_file(full);
        const KiCadDesignRules rules = load_kicad_design_rules(full);

        const DruRuleEngine eng1 = DruRuleEngine::compile(pcb, rules);
        const DruRuleEngine eng2 = DruRuleEngine::compile(pcb, rules);

        REQUIRE(eng1.ok());
        REQUIRE(eng2.ok());
        CHECK(eng1.num_layers() >= 2);
        CHECK(eng1.num_nets() > 0);
        CHECK(eng1.rule_area_count() >= b.min_rule_areas);
        CHECK(eng1.state_fingerprint() == eng2.state_fingerprint());

        // Exercise hot-loop queries on real board data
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
    // 1. All enum name helpers and fab tier presets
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

    // 2. Full expression AST: ||, !=, !, (), reversed literals, AttrCompareAttr, Footprint,
    //    hasNetclass, existsOnLayer, withinArea, inDiffPair, KiCadLayerConstraint, convert_kicad_dru_rules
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

    KiCadDruRule kdr;
    kdr.name = "from_kicad_rules";
    kdr.condition = "A.NetName == 'SIG_B' && B.NetName == 'SIG_B'";
    kdr.constraints.push_back({"clearance", 215.0, std::nullopt, std::nullopt, std::nullopt, std::nullopt, std::nullopt});
    rules.custom_rules.push_back(kdr);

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
        (rule "malformed_expr_ignored_gracefully"
            (priority 100)
            (condition "A.unknownFn(1, 2) && (A.NetName == ) trailing")
            (constraint clearance (min 5.0mm))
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

    // Move construction & move assignment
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

    // KiCadLayerConstraint on In2.Cu
    CHECK(eng.query_track_width({n_a, in2}).effective_um == Approx(180.0));
    CHECK(eng.query_track_width({n_a, in2}).source_kind == RuleSourceKind::LayerConstraint);

    // hasNetclass + existsOnLayer + A.Layer == 'F.Cu'
    CHECK(eng.query_clearance({n_hv, n_a, fcu}).effective_um == Approx(720.0));

    // A.NetClass == B.NetClass && A.Layer == B.Layer && 'ANALOG' == A.NetClass (priority 2 vs or_neq priority 3)
    CHECK(eng.query_clearance({n_an, n_an, fcu}).effective_um == Approx(210.0));

    // extra_rule_via_config with A.Footprint == 'U1' && B.Footprint == 'U1' (priority 11)
    {
        ClearanceQuery q;
        q.net_a = n_a;
        q.net_b = n_a;
        q.layer_idx = fcu;
        q.footprint_ref_a = "U1";
        q.footprint_ref_b = "U1";
        CHECK(eng.query_clearance(q).effective_um == Approx(310.0));
    }

    // extra_pad_overrides on U1.4 (pad-u1-4 = 410 um)
    {
        ClearanceQuery q;
        q.net_a = n_rf;
        q.net_b = n_rf;
        q.layer_idx = fcu;
        q.type_a = DruItemType::Pad;
        q.pad_uuid_a = "pad-u1-4";
        CHECK(eng.query_clearance(q).effective_um == Approx(410.0));
    }

    // Area-scoped hole_clearance with NPTH
    CHECK(eng.query_hole_clearance(n_a, fcu, Vec2{105000, 105000}, DruItemType::NPTH).effective_um == Approx(420.0));
    CHECK(eng.query_hole_to_hole(fcu).effective_um == Approx(330.0));

    // Via rules inside BGA_AREA (disallow all + annular_width + via_span)
    auto via_bga = eng.query_via_rules(n_a, fcu, in2, Vec2{105000, 105000});
    CHECK(via_bga.annular_width.effective_um == Approx(90.0));
    CHECK_FALSE(via_bga.allow_through);
    CHECK_FALSE(via_bga.allow_blind);
    CHECK_FALSE(via_bga.allow_buried);
    CHECK_FALSE(via_bga.allow_micro);

    // Exempt solder-mask opening allows SIG_A, blocks RF_50
    CHECK(eng.check_solder_mask_clearance({86000, 86000}, {89000, 89000}, 100.0, fcu, n_a).clear);
    CHECK_FALSE(eng.check_solder_mask_clearance({86000, 86000}, {89000, 89000}, 100.0, fcu, n_rf).clear);

    // Segment crossing polygon edge cleanly without either endpoint inside
    CHECK(eng.segment_intersects_rule_area({95000, 110000}, {125000, 110000}, "BGA_AREA", fcu));
    CHECK(eng.rule_areas_containing_point({-50000, -50000}, fcu).empty());
    CHECK(eng.rule_areas_intersecting_segment({-50000, -50000}, {-40000, -40000}, fcu).empty());
    CHECK_FALSE(eng.point_in_rule_area({0, 0}, "NO_SUCH", fcu));
    CHECK_FALSE(eng.segment_inside_rule_area({0, 0}, {1000, 0}, "NO_SUCH", fcu));
    CHECK_FALSE(eng.segment_intersects_rule_area({0, 0}, {1000, 0}, "NO_SUCH", fcu));

    // 3. Synthetic in-memory KiCadPcb without root + fallback defaults + keepout kinds
    KiCadPcb synth;
    synth.nets = {{1, "N1"}};
    KiCadZone sz;
    sz.name = "SYNTH_KO";
    sz.is_keepout = true;
    sz.outline_um = {{0, 0}, {5000, 0}, {5000, 5000}, {0, 5000}};
    synth.zones.push_back(sz);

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

    auto seng = DruRuleEngine::compile(synth, KiCadDesignRules{}, scfg);
    REQUIRE(seng.ok());
    CHECK(seng.num_layers() == 2);
    CHECK(seng.query_track_width({0, 0}).effective_um == Approx(180.0));
    CHECK(seng.query_clearance({0, 0, 0}).effective_um == Approx(160.0));
    CHECK(seng.query_hole_clearance(0, 0).effective_um == Approx(220.0));
    CHECK(seng.query_hole_to_hole(0).effective_um == Approx(280.0));
    CHECK(seng.is_segment_blocked_by_keepout({12000, 2000}, {13000, 2000}, 50, 50, 0, KeepoutQueryKind::Via, 0));
    CHECK(seng.is_segment_blocked_by_keepout({12000, 2000}, {13000, 2000}, 50, 50, 0, KeepoutQueryKind::CopperPour, 0));
    CHECK(seng.is_segment_blocked_by_keepout({12000, 2000}, {13000, 2000}, 50, 50, 0, KeepoutQueryKind::Footprint, 0));
    CHECK(seng.is_segment_blocked_by_keepout({12000, 2000}, {13000, 2000}, 50, 50, 0, KeepoutQueryKind::Any, 0));
    CHECK_FALSE(seng.warnings().empty());
}

TEST_CASE("Footprint rotations, Kelvin errors/vias, and all escalation refusal branches", "[dru_rules]") {
    // PCB with rotated footprints (90, 180, 270, 45 deg), fp_poly on F.Mask, gr_rect/gr_circle on B.Mask,
    // KiCad 6 fp_text reference, tstamp, and a via on the Kelvin net.
    const std::string rot_pcb_text = R"PCB(
(kicad_pcb
    (version 20241229)
    (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (37 "F.Mask" user) (36 "B.Mask" user))
    (net 0 "")
    (net 1 "KNET")
    (footprint "T:FP90" (layer "F.Cu") (at 10 10 90) (tstamp "fp-90")
        (fp_text reference "R1" (at 0 0) (layer "F.SilkS"))
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "KNET") (tstamp "p-r1-1"))
        (fp_poly (pts (xy 0 0) (xy 2 0) (xy 2 2)) (layer "F.Mask"))
    )
    (footprint "T:FP180" (layer "F.Cu") (at 20 10 180) (uuid "fp-180")
        (property "Reference" "R2")
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "B.Cu") (net 1 "KNET") (uuid "p-r2-1"))
        (fp_poly (pts (xy 0 0) (xy 1 0) (xy 1 1)) (layer "F.Mask"))
    )
    (footprint "T:FP270" (layer "F.Cu") (at 30 10 270) (uuid "fp-270")
        (property "Reference" "R3")
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "KNET") (uuid "p-r3-1"))
        (fp_poly (pts (xy 0 0) (xy 1 0) (xy 1 1)) (layer "F.Mask"))
    )
    (footprint "T:FP45" (layer "F.Cu") (at 40 10 45) (uuid "fp-45")
        (property "Reference" "R4")
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (uuid "p-r4-netless"))
        (fp_poly (pts (xy 0 0) (xy 1 0) (xy 1 1)) (layer "F.Mask"))
    )
    (gr_rect (start 60 60) (end 65 65) (layer "B.Mask") (uuid "gr-m-rect"))
    (gr_circle (center 70 70) (end 72 70) (layer "B.Mask") (uuid "gr-m-circ"))
    (segment (start 10 10) (end 15 10) (width 0.3) (layer "F.Cu") (net 1) (uuid "s1"))
    (via (at 15 10) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1) (uuid "v1"))
    (segment (start 15 10) (end 20 10) (width 0.3) (layer "B.Cu") (net 1) (uuid "s2"))
    (segment (start 30 10) (end 32 10) (width 0.3) (layer "F.Cu") (net 1) (uuid "s3-isolated"))
)
)PCB";
    KiCadPcb pcb = read_kicad_pcb(rot_pcb_text);
    KiCadDesignRules rules = make_test_rules();

    DruEngineConfig cfg;
    // Valid Kelvin group referencing footprint UUID ("fp-180") and explicit ref/pad ("R3", "1")
    cfg.extra_kelvin_groups.push_back({"sense:R1.1", "kg-1", {"fp-180"}, {{"R3", "1"}}});
    // Invalid Kelvin groups to test error diagnostics
    cfg.extra_kelvin_groups.push_back({"bad_group", "kg-2", {}, {}});
    cfg.extra_kelvin_groups.push_back({"sense:NO_SUCH.1", "kg-3", {}, {}});
    cfg.extra_kelvin_groups.push_back({"sense:R4.1", "kg-4", {}, {}});  // netless star pad

    auto eng = DruRuleEngine::compile(pcb, rules, cfg);
    CHECK_FALSE(eng.ok());
    CHECK(eng.errors().size() == 3);
    CHECK(eng.solder_mask_opening_count() == 6);
    REQUIRE(eng.kelvin_sense_rules().size() == 1);

    // R2.1 connects to R1.1 via v1 (valid), while R3.1 is on an isolated segment not reaching R1.1!
    auto audit = eng.verify_kelvin_routing(pcb, eng.kelvin_sense_rules()[0]);
    CHECK_FALSE(audit.valid);
    CHECK_THAT(audit.violations[0], ContainsSubstring("does not connect to star pad"));

    // Missing star pad audit
    KelvinSenseRule ghost = eng.kelvin_sense_rules()[0];
    ghost.star_footprint_ref = "MISSING";
    CHECK_FALSE(eng.verify_kelvin_routing(pcb, ghost).valid);

    // Escalation edge cases: strict fine-grid refusal, max_step caps, no fab floor, via/clr refusals, JSON escapes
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
        EscalationRequest r_fg{"KNET", -1, {}, {}, {}, {}, true, false};
        CHECK_FALSE(e0.evaluate_escalation(r_fg).accepted);
        EscalationRequest r_ok{"KNET", -1, {}, {}, {}, {}, false, false};
        CHECK(e0.evaluate_escalation(r_ok).accepted);
        EscalationRequest r_nd{"KNET", -1, 150.0, {}, {}, {}, false, true};
        CHECK_FALSE(e0.evaluate_escalation(r_nd).accepted);
        EscalationRequest r_fab{"KNET", -1, 150.0, 150.0, {}, {}, false, false};
        CHECK_FALSE(e0.evaluate_escalation(r_fab).accepted);

        // max_step = FabFloorStepDown but FabTier::None -> no floor configured
        ecfg.escalation.max_step = EscalationStep::FabFloorStepDown;
        auto e_no_floor = DruRuleEngine::compile(pcb, rules, ecfg);
        CHECK_FALSE(e_no_floor.evaluate_escalation(r_fab).accepted);

        // FabFloorOverrides + refusals on neckdown, clearance, via_diameter, via_drill
        ecfg.escalation.fab_tier = FabTier::Custom;
        ecfg.escalation.neckdown_width_um = 150.0;
        ecfg.escalation.overrides.min_track_width_um = 100.0;
        ecfg.escalation.overrides.min_clearance_um = 110.0;
        ecfg.escalation.overrides.min_via_diameter_um = 320.0;
        ecfg.escalation.overrides.min_via_drill_um = 160.0;
        ecfg.escalation.overrides.min_hole_clearance_um = 210.0;
        auto e_cust = DruRuleEngine::compile(pcb, rules, ecfg);
        CHECK_FALSE(e_cust.evaluate_escalation({"KNET", -1, 120.0, {}, {}, {}, false, true}).accepted);
        CHECK_FALSE(e_cust.evaluate_escalation({"KNET", -1, 120.0, 80.0, {}, {}, false, false}).accepted);
        CHECK_FALSE(e_cust.evaluate_escalation({"KNET", -1, 120.0, 120.0, 250.0, {}, false, false}).accepted);
        CHECK_FALSE(e_cust.evaluate_escalation({"KNET", -1, 120.0, 120.0, 350.0, 100.0, false, false}).accepted);
        CHECK_FALSE(e_cust.evaluate_escalation({"KNET", -1, -5.0, {}, {}, {}, false, false}).accepted);
        CHECK_FALSE(e_cust.evaluate_escalation({"KNET", -1, std::numeric_limits<double>::quiet_NaN(), {}, {}, {}, false, false}).accepted);

        // JSON escaping with special & control characters
        EscalationRequest r_esc;
        r_esc.net_name = std::string("NET\"\\/\b\f\n\r\t\x01");
        auto rep_json = e_cust.build_escalation_report({r_esc}).to_json();
        CHECK_THAT(rep_json, ContainsSubstring("\\\"\\\\"));
        CHECK_THAT(rep_json, ContainsSubstring("\\u0001"));
    }
}
