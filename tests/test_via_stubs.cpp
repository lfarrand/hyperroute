// SPDX-License-Identifier: AGPL-3.0-or-later
#include "kr/audit_report.hpp"
#include "kr/via_stubs.hpp"
#include "kr/cli.hpp"

#include <sstream>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

using namespace kr;
using Catch::Approx;

namespace {
KiCadPcb stub_board() {
    return read_kicad_pcb(R"((kicad_pcb (version 20260206) (generator "pcbnew")
      (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal))
      (setup (stackup
        (layer "F.Cu" (type "copper") (thickness 0.04))
        (layer "dielectric 1" (type "prepreg") (thickness 0.10) (epsilon_r 4))
        (layer "In1.Cu" (type "copper") (thickness 0.02))
        (layer "dielectric 2" (type "core") (thickness 1.00) (epsilon_r 4))
        (layer "In2.Cu" (type "copper") (thickness 0.02))
        (layer "dielectric 3" (type "prepreg") (thickness 0.20) (epsilon_r 4))
        (layer "B.Cu" (type "copper") (thickness 0.04))))
      (net "CLK")
      (via (at 5 5) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net "CLK"))
      (segment (start 1 5) (end 5 5) (width 0.2) (layer "In1.Cu") (net "CLK"))
      (segment (start 5 5) (end 9 5) (width 0.2) (layer "In2.Cu") (net "CLK"))))");
}
}  // namespace

TEST_CASE("Via ends use the copper heights and net limits", "[via_stubs][item340]") {
    auto pcb = stub_board();
    const auto both = audit_via_stubs(pcb);
    REQUIRE(both.longest.size() == 2);
    CHECK(both.longest[0].length_um == Approx(230));
    CHECK(both.longest[0].side == "bottom");
    CHECK(both.longest[1].length_um == Approx(130));
    CHECK_FALSE(both.longest[0].limit_um);
    REQUIRE(both.longest[0].quarter_wave_ghz);
    CHECK(*both.longest[0].quarter_wave_ghz == Approx(299792.458 / (4 * 230 * 2)));

    // Item 142 has F.Cu and In1.Cu contacts. The thick core is below both.
    pcb.segments[1].layer = "F.Cu";
    BoardAuditOptions options;
    options.via_stubs.net_limits_um["CLK"] = 350;
    const auto report = audit_board(pcb, nullptr, options);
    REQUIRE(report.via_stubs.longest.size() == 1);
    CHECK(report.via_stubs.longest.front().length_um == Approx(1250));
    CHECK(report.via_stubs.exceeded.size() == 1);
    CHECK(format_board_audit_json(report).find("\"via_stubs\"") != std::string::npos);
    UnifiedAuditResult unified;
    unified.board_audit = report;
    CHECK(format_unified_audit_json(unified).find("\"quarter_wave_ghz\"") != std::string::npos);
    CHECK(render_unified_audit_html(unified).find("1250") != std::string::npos);

    // Reproduce the item 142 boundary with actual foil and ply heights.
    // Both unused centre distances are 200 um, then 175 um.
    pcb.stackup.dielectrics[1].thickness_um = 180;
    pcb.stackup.dielectrics[2].thickness_um = 170;
    CHECK(audit_via_stubs(pcb, nullptr, options.via_stubs).exceeded.size() == 1);
    pcb.stackup.dielectrics[1].thickness_um = 155;
    pcb.stackup.dielectrics[2].thickness_um = 145;
    CHECK(audit_via_stubs(pcb, nullptr, options.via_stubs).exceeded.empty());
    pcb.stackup.dielectrics[1].thickness_um.reset();
    CHECK(audit_via_stubs(pcb, nullptr, options.via_stubs).status == "unknown");
    pcb.stackup = stub_board().stackup;

    KiCadDesignRules rules;
    rules.netclass_assignments.emplace_back("CLK", std::vector<std::string>{"Slow", "Fast"});
    ViaStubOptions opt;
    opt.class_limits_um = {{"Slow", 1600}, {"Fast", 1249}};
    CHECK(audit_via_stubs(pcb, &rules, opt).exceeded.size() == 1);
    CHECK(audit_via_stubs(pcb, nullptr, opt).unmatched_classes.size() == 2);
    CHECK(audit_via_stubs(pcb, &rules, opt).unmatched_classes.empty());
    opt.class_limits_um["Fast"] = 1250;
    CHECK(audit_via_stubs(pcb, &rules, opt).exceeded.empty());
    opt.net_limits_um["CLK"] = 0;
    CHECK(audit_via_stubs(pcb, &rules, opt).exceeded.size() == 1);
}

TEST_CASE("Blind barrels and controlled depth stop at the specified layers", "[via_stubs][item340]") {
    auto pcb = stub_board();
    auto& via = pcb.vias.front();
    via.via_type = "blind";
    via.end_layer = "In2.Cu";
    via.span_layers.pop_back();
    auto result = audit_via_stubs(pcb);
    REQUIRE(result.longest.size() == 1);
    CHECK(result.longest[0].length_um == Approx(130));

    pcb.segments[1].layer = "F.Cu";
    via.end_layer = "B.Cu";
    via.via_type = "through";
    via.backdrill_start_layer = "In2.Cu";
    via.backdrill_end_layer = "B.Cu";
    via.span_layers.pop_back();
    ViaStubOptions opt;
    opt.net_limits_um["CLK"] = 1030;
    result = audit_via_stubs(pcb, nullptr, opt);
    REQUIRE(result.longest.size() == 1);
    CHECK_FALSE(result.longest[0].max_um);
    CHECK(result.longest[0].comparison == "unknown");
    CHECK(result.attention.size() == 1);
    CHECK(result.status == "partial");
    opt.depth_tolerance_um = 20;
    result = audit_via_stubs(pcb, nullptr, opt);
    REQUIRE(result.longest.size() == 1);
    CHECK(result.longest[0].length_um == Approx(1020));
    CHECK(result.longest[0].min_um == 1000);
    CHECK(result.longest[0].max_um == 1040);
    CHECK(result.exceeded.size() == 1);
    opt.depth_tolerance_um = 1100;
    result = audit_via_stubs(pcb, nullptr, opt);
    REQUIRE(result.longest.size() == 1);
    CHECK(result.longest[0].min_um == 0);
    CHECK(result.longest[0].max_um == 1250);
    CHECK(result.longest[0].contact_at_risk);

    via.backdrill_start_layer = "F.Cu";
    via.backdrill_end_layer = "In1.Cu";
    via.span_layers = {"In2.Cu", "B.Cu"};
    CHECK(audit_via_stubs(pcb).unknown.size() == 1);
    pcb.segments[0].layer = "B.Cu";
    pcb.segments[1].layer = "In2.Cu";
    opt.depth_tolerance_um = 20;
    result = audit_via_stubs(pcb, nullptr, opt);
    REQUIRE(result.longest.size() == 1);
    CHECK(result.longest[0].side == "top");
    CHECK(result.longest[0].max_um == 1040);
}

TEST_CASE("Native back drill retains the raw ends and removes the drilled contacts", "[via_stubs][item340]") {
    auto text = stub_board().raw_text;
    const auto at = text.find("(via ");
    REQUIRE(at != std::string::npos);
    text.insert(at + 5, R"((backdrill (layers "B.Cu" "In2.Cu")) )");
    auto pcb = read_kicad_pcb(text);
    CHECK(audit_via_stubs(pcb).unknown.size() == 1);
    pcb.segments[1].layer = "F.Cu";
    ViaStubOptions options;
    options.depth_tolerance_um = 0;
    const auto report = audit_via_stubs(pcb, nullptr, options);
    REQUIRE(report.longest.size() == 1);
    CHECK(report.longest[0].backdrilled);
    CHECK(report.longest[0].max_um == 1020);
}

TEST_CASE("Unknown stub inputs do not give a pass", "[via_stubs][item340]") {
    auto pcb = stub_board();
    SECTION("Stackup") {
        pcb.stackup = {};
        const auto report = audit_via_stubs(pcb);
        CHECK(report.status == "unknown");
        CHECK(report.longest.empty());
        CHECK(format_via_stubs_json(report).find("unknown") != std::string::npos);
    }
    SECTION("Missing height") {
        pcb.stackup.dielectrics.back().thickness_um.reset();
        CHECK(audit_via_stubs(pcb).status == "unknown");
    }
    SECTION("Missing permittivity") {
        pcb.stackup.dielectrics.back().epsilon_r.reset();
        const auto report = audit_via_stubs(pcb);
        REQUIRE(report.longest.size() == 2);
        CHECK_FALSE(report.longest.front().quarter_wave_ghz);
        CHECK(report.longest.back().quarter_wave_ghz.has_value());
    }
    SECTION("No copper thickness or layer order") {
        pcb.stackup.copper_layers[0].thickness_um.reset();
        CHECK(audit_via_stubs(pcb).status == "unknown");
        pcb.stackup.copper_layers[0].thickness_um = 40;
        std::swap(pcb.stackup.copper_layers[1], pcb.stackup.copper_layers[2]);
        CHECK(audit_via_stubs(pcb).status == "unknown");
    }
    SECTION("Incomplete back drill") {
        pcb.vias[0].backdrill_start_layer = "B.Cu";
        CHECK(audit_via_stubs(pcb).unknown.size() == 1);
    }
    SECTION("No contacts") {
        pcb.segments.clear();
        CHECK(audit_via_stubs(pcb).unknown.size() == 1);
    }
}

TEST_CASE("Rank both ends before truncation and check even short stubs", "[via_stubs][item340]") {
    auto pcb = stub_board();
    for (int i = 1; i < 7; ++i) {
        auto via = pcb.vias.front();
        via.position_um.y += i * 1000;
        pcb.vias.push_back(via);
        for (int j : {0, 1}) {
            auto seg = pcb.segments[j];
            seg.start_um.y = seg.end_um.y = via.position_um.y;
            pcb.segments.push_back(seg);
        }
    }
    ViaStubOptions opt;
    opt.net_limits_um["CLK"] = 100;
    const auto report = audit_via_stubs(pcb, nullptr, opt);
    REQUIRE(report.longest.size() == 10);
    CHECK(report.exceeded.size() == 14);
    CHECK(report.longest[6].via_index == 6);
    CHECK(report.longest[7].via_index == 0);
    CHECK(report.longest[7].length_um == Approx(130));
}

TEST_CASE("Via contacts include filled zones, arcs and pads", "[via_stubs][item340]") {
    auto board = read_kicad_pcb_file(KR_SOURCE_DIR "/tests/fixtures/native-stackup-vias-zones.kicad_pcb");
    const auto result = audit_via_stubs(board);
    REQUIRE(result.longest.size() == 3);
    // An arc touches the buried via on In2.Cu. The GND fill reaches In1.Cu.
    CHECK(result.longest[0].net == "SIG");
    CHECK(result.longest[0].length_um == Approx(1217.5));
    CHECK(result.longest[1].net == "GND");
    CHECK(result.longest[1].length_um == Approx(176.25));
    CHECK(result.longest[2].length_um == Approx(176.25));
    board.vias[0].position_um = {5000, 12000};  // GND plated pad on all four layers.
    CHECK(audit_via_stubs(board).stub_count == 2);
}

TEST_CASE("Each dielectric ply supplies its share of delay", "[via_stubs][item340]") {
    auto pcb = stub_board();
    auto ply = pcb.stackup.dielectrics.back();
    ply.thickness_um = 100;
    ply.epsilon_r = 9;
    ply.sublayer_index = 1;
    pcb.stackup.dielectrics.push_back(ply);
    const auto result = audit_via_stubs(pcb);
    REQUIRE(result.longest.size() == 2);
    const auto& bottom = result.longest.front();
    CHECK(bottom.length_um == Approx(330));
    REQUIRE(bottom.quarter_wave_ghz);
    CHECK(*bottom.quarter_wave_ghz == Approx(299792.458 / (4 * 330 * (700.0 / 300))));
}

TEST_CASE("Via stub CLI rejects invalid limits and depth tolerances", "[via_stubs][item340]") {
    std::ostringstream out, err;
    for (const auto& value : {"=20", "CLK=", "CLK=-1", "CLK=nan", "CLK"}) {
        CHECK(run_cli({"--via-stub-net-um", value}, out, err) == kExitUsage);
    }
    CHECK(run_cli({"--via-stub-class-um", "HS=1", "--via-stub-class-um", "HS=2"}, out, err) == kExitUsage);
    CHECK(run_cli({"--backdrill-tolerance-um", "-1"}, out, err) == kExitUsage);
}

namespace {
KiCadPcb stub_with_pad(const std::string& shape, const std::string& xy, const std::string& extra = "") {
    auto text = stub_board().raw_text;
    text.pop_back();
    text += "(footprint \"Test\" (layer \"F.Cu\") (at " + xy + ") (property \"Reference\" \"U1\")"
            "(pad \"1\" smd " + shape + " (at 0 0) (size 1 1) " + extra + " (layers \"F.Cu\") (net \"CLK\"))))";
    return read_kicad_pcb(text);
}

void check_pad_ends(const KiCadPcb& pcb, bool top) {
    ViaStubOptions options;
    options.net_limits_um["CLK"] = 100;
    const auto report = audit_via_stubs(pcb, nullptr, options);
    REQUIRE(report.status == "ok");
    REQUIRE(report.exceeded.size() == (top ? 2 : 1));
    CHECK(report.longest.size() == report.exceeded.size());
    CHECK(report.longest[0].side == "bottom");
    CHECK(report.longest[0].length_um == Approx(230));
    if (top) {
        CHECK(report.longest[1].side == "top");
        CHECK(report.longest[1].length_um == Approx(130));
    }
}
}  // namespace

TEST_CASE("Via contact follows the copper at a pad corner", "[via_stubs][item340][entry202]") {
    SECTION("Separated rounded corner") {
        check_pad_ends(stub_with_pad("roundrect", "5.7 5.7", "(roundrect_rratio 0.4)"), true);
    }
    SECTION("Separated circle") { check_pad_ends(stub_with_pad("circle", "5.7 5.7"), true); }
    SECTION("Touching rectangle") { check_pad_ends(stub_with_pad("rect", "5.7 5.7"), false); }
    SECTION("Touching rounded corner") {
        check_pad_ends(stub_with_pad("roundrect", "5.5 5.5", "(roundrect_rratio 0.4)"), false);
    }
    SECTION("Narrow end of a trapezoid") {
        check_pad_ends(stub_with_pad("trapezoid", "4.3 5.7", "(rect_delta 0.6 0)"), true);
    }
    SECTION("Wide end of a trapezoid reaches past the nominal rectangle") {
        check_pad_ends(stub_with_pad("trapezoid", "5.6 5.9", "(rect_delta 0.6 0)"), false);
    }
    SECTION("Positive Y delta narrows the top edge") {
        check_pad_ends(stub_with_pad("trapezoid", "5.7 5.7", "(rect_delta 0 0.6)"), true);
    }
    SECTION("Positive Y delta widens the bottom edge") {
        check_pad_ends(stub_with_pad("trapezoid", "5.9 4.4", "(rect_delta 0 0.6)"), false);
    }
    SECTION("Rotated trapezoid keeps the narrow end on the rotated side") {
        auto text = stub_board().raw_text;
        text.pop_back();
        text += R"((footprint "Test" (layer "F.Cu") (at 5.7 5.7) (property "Reference" "U1")
            (pad "1" smd trapezoid (at 0 0 90) (size 1 1) (rect_delta 0.6 0) (layers "F.Cu") (net "CLK")))))";
        check_pad_ends(read_kicad_pcb(text), true);
    }
    SECTION("Circular custom anchor with copper on the far side") {
        check_pad_ends(stub_with_pad("custom", "5.7 5.7",
            "(options (anchor circle)) (primitives (gr_line (start 0 0) (end 1 0) (width 0.2)))"), true);
    }
    SECTION("Custom copper reaches outside the anchor") {
        check_pad_ends(stub_with_pad("custom", "6 5",
            "(options (anchor rect)) (primitives (gr_line (start 0 0) (end -1 0) (width 0.2)))"), false);
    }
    SECTION("Solid filled custom circle primitive reaches the via") {
        check_pad_ends(stub_with_pad("custom", "6.2 5",
            "(options (anchor circle)) (primitives (gr_circle (center -0.6 0) (end -1.0 0) (width 0.1) (fill solid)))"), false);
    }
    SECTION("Hollow custom rect with positive stroke misses the via inside the opening") {
        check_pad_ends(stub_with_pad("custom", "7 5",
            "(options (anchor circle)) (primitives (gr_rect (start -3 -1) (end -1 1) (width 0.1) (fill none)))"), true);
    }
}

TEST_CASE("Unknown pad copper cannot suppress a known end or certify the other", "[via_stubs][item340][entry202]") {
    auto pcb = stub_with_pad("custom", "5.7 5.7",
        "(options (anchor circle)) (primitives (gr_arc (start 0 0) (mid 0.5 0.5) (end 1 0) (width 0.2)))");
    SECTION("Custom arc") { REQUIRE(pcb.footprints.size() == 1); }
    SECTION("Unknown custom anchor") {
        pcb = stub_with_pad("custom", "5.7 5.7",
            "(options (anchor unknown)) (primitives (gr_line (start 0 0) (end 1 0) (width 0.2)))");
    }
    SECTION("Hollow circle is not a disk") {
        pcb = stub_with_pad("custom", "5.7 5.7",
            "(options (anchor circle)) (primitives (gr_circle (center 0 0) (end 1 0) (width 0.1) (fill no)))");
    }
    SECTION("Unfilled custom rect without fill tag") {
        pcb = stub_with_pad("custom", "5.7 5.7",
            "(options (anchor circle)) (primitives (gr_rect (start 0 0) (end 1 1) (width 0.1)))");
    }
    SECTION("Hollow custom rect with zero stroke width") {
        pcb = stub_with_pad("custom", "5.7 5.7",
            "(options (anchor circle)) (primitives (gr_rect (start 0 0) (end 1 1) (width 0) (fill none)))");
    }
    SECTION("Malformed radius") { pcb = stub_with_pad("roundrect", "5.7 5.7", "(roundrect_rratio bad)"); }
    SECTION("Missing radius") { pcb = stub_with_pad("roundrect", "5.7 5.7"); }
    SECTION("Missing trapezoid dimensions") { pcb = stub_with_pad("trapezoid", "5.7 5.7"); }
    SECTION("Chamfer") { pcb = stub_with_pad("roundrect", "5.7 5.7", "(roundrect_rratio 0.4) (chamfer top_left)"); }
    ViaStubOptions options;
    options.net_limits_um["CLK"] = 100;
    const auto report = audit_via_stubs(pcb, nullptr, options);
    CHECK(report.status == "partial");
    REQUIRE(report.unknown.size() == 1);
    CHECK(report.unknown.front().reason.find("pad") != std::string::npos);
    REQUIRE(report.exceeded.size() == 1);
    CHECK(report.exceeded.front().side == "bottom");
    CHECK(report.exceeded.front().length_um == Approx(230));
}

TEST_CASE("Unknown pad copper at bottom or both ends reports only certain ends", "[via_stubs][item340][entry202]") {
    auto add_pad = [](std::string text, const std::string& layer) {
        text.pop_back();
        text += "(footprint \"Test\" (layer \"" + layer + "\") (at 5.7 5.7) (property \"Reference\" \"U1\")"
                "(pad \"1\" smd roundrect (at 0 0) (size 1 1) (layers \"" + layer + "\") (net \"CLK\"))))";
        return text;
    };
    ViaStubOptions options;
    options.net_limits_um["CLK"] = 100;
    SECTION("Unknown at bottom preserves top stub") {
        const auto report = audit_via_stubs(read_kicad_pcb(add_pad(stub_board().raw_text, "B.Cu")), nullptr, options);
        CHECK(report.status == "partial");
        REQUIRE(report.unknown.size() == 1);
        CHECK(report.unknown.front().reason == "unknown pad copper at bottom");
        REQUIRE(report.exceeded.size() == 1);
        CHECK(report.exceeded.front().side == "top");
        CHECK(report.exceeded.front().length_um == Approx(130));
    }
    SECTION("Unknown at both ends reports neither stub") {
        auto text = add_pad(stub_board().raw_text, "F.Cu");
        text = add_pad(std::move(text), "B.Cu");
        const auto report = audit_via_stubs(read_kicad_pcb(text), nullptr, options);
        CHECK(report.status == "partial");
        REQUIRE(report.unknown.size() == 1);
        CHECK(report.unknown.front().reason == "unknown pad copper at both ends");
        CHECK(report.exceeded.empty());
    }
}
