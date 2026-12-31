// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <random>
#include <sstream>
#include <string>

#include "kr/dsn_reader.hpp"
#include "kr/board_input.hpp"
#include "kr/input_referee.hpp"
#include "kr/kicad_pcb.hpp"

using namespace kr;
using Catch::Approx;
using Catch::Matchers::ContainsSubstring;

namespace {

std::string repo_path(const std::string& rel) { return std::string(KR_SOURCE_DIR) + "/" + rel; }

std::string get_env_string(const char* name) {
#ifdef _MSC_VER
    char* buf = nullptr;
    std::size_t len = 0;
    if (_dupenv_s(&buf, &len, name) != 0 || !buf) return {};
    std::string out(buf);
    std::free(buf);
    return out;
#else
    const char* v = std::getenv(name);
    return v ? std::string(v) : std::string{};
#endif
}

std::string escape_json_str(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 2);
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back(static_cast<char>(c));
                }
        }
    }
    out.push_back('"');
    return out;
}

// Build a synthetic 4-layer KiCad 10 hand-routed differential pair board.
//  * Layers: F.Cu, In1.Cu, In2.Cu, B.Cu
//  * U1 (F.Cu): pad 1 = DIFF_P at (10, 10) mm, pad 2 = DIFF_N at (10, 10.6) mm
//  * J1 (B.Cu): pad 1 = DIFF_P at (35, 10) mm, pad 2 = DIFF_N at (35, 10.6) mm
//  * Both legs route on F.Cu from x=10 to x=28 mm, take a through via at x=28 mm
//    to B.Cu, and finish on B.Cu from x=28 to x=35 mm.
//  * In1.Cu has filled GND reference copper covering x=[5..20] and x=[24..40] when
//    `include_ref_gap == true` (creating a deliberate 4 mm gap at x=[20..24] mm),
//    or continuous x=[5..40] when `include_ref_gap == false`.
//  * In2.Cu has continuous filled GND reference copper covering x=[5..40].
std::string make_hand_routed_pair_pcb(bool include_stackup, bool include_er,
                                      bool include_die_thickness, bool include_ref_gap,
                                      bool split_ref_nets = false, double track_width_mm = 0.20,
                                      bool crlf = false, bool add_stub_branch = false) {
    const std::string nl = crlf ? "\r\n" : "\n";
    std::ostringstream os;
    os << "(kicad_pcb" << nl;
    os << "\t(version 20260206)" << nl;
    os << "\t(generator \"pcbnew\")" << nl;
    os << "\t(generator_version \"10.0\")" << nl;
    os << "\t(general" << nl;
    os << "\t\t(thickness 1.6)" << nl;
    os << "\t)" << nl;
    os << "\t(layers" << nl;
    os << "\t\t(0 \"F.Cu\" signal)" << nl;
    os << "\t\t(4 \"In1.Cu\" power \"GND\")" << nl;
    os << "\t\t(6 \"In2.Cu\" power \"GND2\")" << nl;
    os << "\t\t(2 \"B.Cu\" signal)" << nl;
    os << "\t\t(25 \"Edge.Cuts\" user)" << nl;
    os << "\t)" << nl;
    os << "\t(setup" << nl;
    if (include_stackup) {
        os << "\t\t(stackup" << nl;
        os << "\t\t\t(layer \"F.Mask\" (type \"Top Solder Mask\") (thickness 0.015) (material \"LPI\") (epsilon_r 3.8) (loss_tangent 0.02))" << nl;
        os << "\t\t\t(layer \"F.Cu\" (type \"copper\") (thickness 0.035))" << nl;
        os << "\t\t\t(layer \"dielectric 1\" (type \"prepreg\") (material \"FR4\")";
        if (include_die_thickness) os << " (thickness 0.12)";
        if (include_er) os << " (epsilon_r 4.2)";
        os << " (loss_tangent 0.018))" << nl;
        os << "\t\t\t(layer \"In1.Cu\" (type \"copper\") (thickness 0.0175))" << nl;
        os << "\t\t\t(layer \"dielectric 2\" (type \"core\") (material \"FR4\")";
        if (include_die_thickness) os << " (thickness 1.25)";
        if (include_er) os << " (epsilon_r 4.4)";
        os << " (loss_tangent 0.02))" << nl;
        os << "\t\t\t(layer \"In2.Cu\" (type \"copper\") (thickness 0.0175))" << nl;
        os << "\t\t\t(layer \"dielectric 3\" (type \"prepreg\") (material \"FR4\")";
        if (include_die_thickness) os << " (thickness 0.12)";
        if (include_er) os << " (epsilon_r 4.2)";
        os << " (loss_tangent 0.018))" << nl;
        os << "\t\t\t(layer \"B.Cu\" (type \"copper\") (thickness 0.035))" << nl;
        os << "\t\t\t(layer \"B.Mask\" (type \"Bottom Solder Mask\") (thickness 0.015))" << nl;
        os << "\t\t\t(copper_finish \"ENIG\")" << nl;
        os << "\t\t\t(dielectric_constraints yes)" << nl;
        os << "\t\t)" << nl;
    }
    os << "\t\t(pad_to_mask_clearance 0)" << nl;
    os << "\t)" << nl;

    // Source IC U1 on F.Cu with package length and delay metadata
    os << "\t(footprint \"Test:IC_2Pin\"" << nl;
    os << "\t\t(layer \"F.Cu\")" << nl;
    os << "\t\t(uuid \"10000000-0000-4000-8000-000000000001\")" << nl;
    os << "\t\t(at 10 10)" << nl;
    os << "\t\t(property \"Reference\" \"U1\" (at 0 -2 0) (layer \"F.SilkS\"))" << nl;
    os << "\t\t(property \"Value\" \"TX\" (at 0 2 0) (layer \"F.Fab\"))" << nl;
    os << "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.35) (layers \"F.Cu\" \"F.Mask\") (net \"DIFF_P\") (pinfunction \"TX_P\") (pintype \"output\") (die_length 0.45) (die_delay 3.2) (uuid \"20000000-0000-4000-8000-000000000001\"))" << nl;
    os << "\t\t(pad \"2\" smd rect (at 0 0.6) (size 0.5 0.35) (layers \"F.Cu\" \"F.Mask\") (net \"DIFF_N\") (pinfunction \"TX_N\") (pintype \"output\") (die_length 0.48) (die_delay 3.4) (uuid \"20000000-0000-4000-8000-000000000002\"))" << nl;
    os << "\t)" << nl;

    // Load connector J1 on B.Cu
    os << "\t(footprint \"Test:CONN_2Pin\"" << nl;
    os << "\t\t(layer \"B.Cu\")" << nl;
    os << "\t\t(uuid \"10000000-0000-4000-8000-000000000002\")" << nl;
    os << "\t\t(at 35 10)" << nl;
    os << "\t\t(property \"Reference\" \"J1\" (at 0 -2 0) (layer \"B.SilkS\"))" << nl;
    os << "\t\t(property \"Value\" \"RX\" (at 0 2 0) (layer \"B.Fab\"))" << nl;
    os << "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.35) (layers \"B.Cu\" \"B.Mask\") (net \"DIFF_P\") (uuid \"20000000-0000-4000-8000-000000000003\"))" << nl;
    os << "\t\t(pad \"2\" smd rect (at 0 0.6) (size 0.5 0.35) (layers \"B.Cu\" \"B.Mask\") (net \"DIFF_N\") (uuid \"20000000-0000-4000-8000-000000000004\"))" << nl;
    os << "\t)" << nl;

    // Board outline
    os << "\t(gr_rect (start 2 2) (end 43 20) (stroke (width 0.1) (type default)) (layer \"Edge.Cuts\") (uuid \"30000000-0000-4000-8000-000000000001\"))" << nl;

    // Hand-routed DIFF_P: F.Cu (10,10)->(28,10), Via (28,10) F.Cu..B.Cu, B.Cu (28,10)->(35,10)
    os << "\t(segment (start 10 10) (end 28 10) (width " << track_width_mm << ") (layer \"F.Cu\") (net \"DIFF_P\") (uuid \"40000000-0000-4000-8000-000000000001\"))" << nl;
    os << "\t(via (at 28 10) (size 0.5) (drill 0.25) (layers \"F.Cu\" \"B.Cu\") (net \"DIFF_P\") (uuid \"40000000-0000-4000-8000-000000000002\"))" << nl;
    os << "\t(segment (start 28 10) (end 35 10) (width " << track_width_mm << ") (layer \"B.Cu\") (net \"DIFF_P\") (uuid \"40000000-0000-4000-8000-000000000003\"))" << nl;

    if (add_stub_branch) {
        // Extra dead-end stub branching off (15, 10) on DIFF_P
        os << "\t(segment (start 15 10) (end 15 8) (width " << track_width_mm << ") (layer \"F.Cu\") (net \"DIFF_P\") (uuid \"40000000-0000-4000-8000-000000000099\"))" << nl;
    }

    // Hand-routed DIFF_N: F.Cu (10,10.6)->(28,10.6), Via (28,10.6) F.Cu..B.Cu, B.Cu (28,10.6)->(35,10.6)
    os << "\t(segment (start 10 10.6) (end 28 10.6) (width " << track_width_mm << ") (layer \"F.Cu\") (net \"DIFF_N\") (uuid \"40000000-0000-4000-8000-000000000004\"))" << nl;
    os << "\t(via (at 28 10.6) (size 0.5) (drill 0.25) (layers \"F.Cu\" \"B.Cu\") (net \"DIFF_N\") (uuid \"40000000-0000-4000-8000-000000000005\"))" << nl;
    os << "\t(segment (start 28 10.6) (end 35 10.6) (width " << track_width_mm << ") (layer \"B.Cu\") (net \"DIFF_N\") (uuid \"40000000-0000-4000-8000-000000000006\"))" << nl;

    // Filled reference copper on In1.Cu
    if (split_ref_nets) {
        os << "\t(zone (net \"GND\") (layer \"In1.Cu\") (uuid \"50000000-0000-4000-8000-000000000001\")" << nl;
        os << "\t\t(polygon (pts (xy 5 5) (xy 20 5) (xy 20 17) (xy 5 17)))" << nl;
        os << "\t\t(filled_polygon (layer \"In1.Cu\") (pts (xy 5 5) (xy 20 5) (xy 20 17) (xy 5 17)))" << nl;
        os << "\t)" << nl;
        os << "\t(zone (net \"VCC_3V3\") (layer \"In1.Cu\") (uuid \"50000000-0000-4000-8000-000000000009\")" << nl;
        os << "\t\t(polygon (pts (xy 20 5) (xy 40 5) (xy 40 17) (xy 20 17)))" << nl;
        os << "\t\t(filled_polygon (layer \"In1.Cu\") (pts (xy 20 5) (xy 40 5) (xy 40 17) (xy 20 17)))" << nl;
        os << "\t)" << nl;
    } else if (include_ref_gap) {
        os << "\t(zone (net \"GND\") (layer \"In1.Cu\") (uuid \"50000000-0000-4000-8000-000000000001\")" << nl;
        os << "\t\t(polygon (pts (xy 5 5) (xy 40 5) (xy 40 17) (xy 5 17)))" << nl;
        os << "\t\t(filled_polygon (layer \"In1.Cu\") (pts (xy 5 5) (xy 20 5) (xy 20 17) (xy 5 17)))" << nl;
        os << "\t\t(filled_polygon (layer \"In1.Cu\") (pts (xy 24 5) (xy 40 5) (xy 40 17) (xy 24 17)))" << nl;
        os << "\t)" << nl;
    } else {
        os << "\t(zone (net \"GND\") (layer \"In1.Cu\") (uuid \"50000000-0000-4000-8000-000000000001\")" << nl;
        os << "\t\t(polygon (pts (xy 5 5) (xy 40 5) (xy 40 17) (xy 5 17)))" << nl;
        os << "\t\t(filled_polygon (layer \"In1.Cu\") (pts (xy 5 5) (xy 40 5) (xy 40 17) (xy 5 17)))" << nl;
        os << "\t)" << nl;
    }

    // Continuous filled reference copper on In2.Cu
    os << "\t(zone (net \"GND\") (layer \"In2.Cu\") (uuid \"50000000-0000-4000-8000-000000000002\")" << nl;
    os << "\t\t(polygon (pts (xy 5 5) (xy 40 5) (xy 40 17) (xy 5 17)))" << nl;
    os << "\t\t(filled_polygon (layer \"In2.Cu\") (pts (xy 5 5) (xy 40 5) (xy 40 17) (xy 5 17)))" << nl;
    os << "\t)" << nl;

    os << "\t(embedded_fonts no)" << nl;
    os << ")" << nl;
    return os.str();
}

}  // namespace

TEST_CASE("KiCad S-expression parser preserves exact byte spans, escapes, and comments", "[kicad_pcb]") {
    const std::string text = "# comment\n(rule \"a \\\"b\\\" \\\\ \\n\\t\\r\\x\" (val 1.5))\n";
    auto root = parse_kicad_sexpr(text);
    REQUIRE(root.is_list);
    CHECK(root.head() == "rule");
    CHECK(text.substr(root.byte_start, root.byte_end - root.byte_start) ==
          "(rule \"a \\\"b\\\" \\\\ \\n\\t\\r\\x\" (val 1.5))");
    CHECK(root.atom_at(1) == "a \"b\" \\ \n\t\rx");
    REQUIRE(root.find("val") != nullptr);
    CHECK(root.find("val")->number_at(1) == Approx(1.5));
    CHECK(root.find("missing") == nullptr);
    CHECK(root.find_all("val").size() == 1);

    // Quote round-trip
    const std::string tricky = "line1\nline2\t\"quoted\"\\slash\r";
    const std::string q = quote_kicad_string(tricky);
    auto reparsed = parse_kicad_sexpr("(k " + q + ")");
    CHECK(reparsed.atom_at(1) == tricky);

    // Multiple top-level lists (.kicad_dru style)
    auto list = parse_kicad_sexpr_list("# hdr\n(version 1)\n(rule \"r1\")\n");
    REQUIRE(list.size() == 2);
    CHECK(list[0].head() == "version");
    CHECK(list[1].head() == "rule");

    // Malformed inputs & accessors
    CHECK_THROWS_WITH(parse_kicad_sexpr(""), ContainsSubstring("empty"));
    CHECK_THROWS_WITH(parse_kicad_sexpr("bare"), ContainsSubstring("expected '('"));
    CHECK_THROWS_WITH(parse_kicad_sexpr("(a (b)"), ContainsSubstring("unterminated list"));
    CHECK_THROWS_WITH(parse_kicad_sexpr("(a \"unterminated)"), ContainsSubstring("unterminated quoted string"));
    CHECK_THROWS_WITH(parse_kicad_sexpr("(a \"bad\\"), ContainsSubstring("unterminated escape"));
    CHECK_THROWS_WITH(parse_kicad_sexpr("(a) (b)"), ContainsSubstring("trailing"));
    CHECK_THROWS_WITH(parse_kicad_sexpr_list("notalist"), ContainsSubstring("expected '('"));

    std::string deep(513, '(');
    deep += std::string(513, ')');
    CHECK_THROWS_WITH(parse_kicad_sexpr(deep), ContainsSubstring("nesting too deep"));

    CHECK_THROWS_WITH(root.atom_at(99), ContainsSubstring("missing item"));
    CHECK_THROWS_WITH(root.atom_at(2), ContainsSubstring("should be an atom"));
    CHECK_THROWS_WITH(root.number_at(1), ContainsSubstring("expected a number"));
    KiCadSExpr empty_node;
    CHECK(empty_node.head().empty());
}

TEST_CASE("Native reader names unsupported board tokens and file versions", "[kicad_pcb][item136]") {
    const std::string unknown = "(kicad_pcb (version 20260206) (future_copper (layer F.Cu)))";
    const std::string newer = "(kicad_pcb (version 20260207) (generator pcbnew))";
    CHECK_THROWS_WITH(read_kicad_pcb(unknown), ContainsSubstring("unknown board token 'future_copper'"));
    CHECK_THROWS_WITH(read_kicad_pcb(newer), ContainsSubstring("unsupported board version 20260207"));
    CHECK_THROWS_WITH(read_kicad_pcb("(kicad_pcb (version 99999999999999999999))"),
                      ContainsSubstring("99999999999999999999"));
    CHECK_THROWS_WITH(read_kicad_pcb("(kicad_pcb (version 20260206) (version 20260207))"),
                      ContainsSubstring("duplicate board version"));
    CHECK_THROWS_WITH(read_kicad_pcb("(kicad_pcb (version 20260206.1))"),
                      ContainsSubstring("invalid board version"));
    CHECK_THROWS_WITH(read_kicad_pcb("(kicad_pcb (version))"), ContainsSubstring("invalid board version"));
    CHECK_THROWS_WITH(read_kicad_pcb("(kicad_pcb stray)"), ContainsSubstring("stray"));
    CHECK_THROWS_WITH(read_kicad_pcb("(kicad_pcb ())"), ContainsSubstring("board token"));

    // Placement must retain opaque records. It cannot interpret a newer file format.
    const auto policy = UnknownBoardToken::Preserve;
    CHECK(read_kicad_pcb(unknown, policy).serialize() == unknown);
    CHECK_THROWS_WITH(read_kicad_pcb(newer, policy), ContainsSubstring("unsupported board version 20260207"));
    const std::string current = "(kicad_pcb (version 20260206) (property \"future_copper\" \"ok\"))";
    CHECK(read_kicad_pcb(current).serialize() == current);

    // KiCad 10.99 nightly board format written by external nightly generators.
    const std::string nightly_1099 =
        "(kicad_pcb (version 20261031) (generator \"pcbnew\") (generator_version \"10.99\"))";
    CHECK_THROWS_WITH(
        read_kicad_pcb(nightly_1099),
        ContainsSubstring("unsupported board version 20261031") &&
            ContainsSubstring("KiCad 10.99 nightly") &&
            ContainsSubstring("11.0.0-rc1") &&
            ContainsSubstring("maximum 20260206") &&
            ContainsSubstring("kicad-cli pcb downgrade"));
    CHECK_THROWS_WITH(
        read_kicad_pcb(nightly_1099, policy),
        ContainsSubstring("unsupported board version 20261031") &&
            ContainsSubstring("kicad-cli pcb downgrade"));

    // Future KiCad 11 format versions must refuse with downgrade guidance.
    const std::string kicad11_future =
        "(kicad_pcb (version 20270101) (generator \"pcbnew\") (generator_version \"11.0\"))";
    CHECK_THROWS_WITH(
        read_kicad_pcb(kicad11_future),
        ContainsSubstring("unsupported board version 20270101") &&
            ContainsSubstring("maximum 20260206") &&
            ContainsSubstring("kicad-cli pcb downgrade"));
}

TEST_CASE("KiCad 10.99 downgrade invariants hold under input referee", "[kicad_pcb][item136][input_referee]") {
    auto build_board = [](int version, const std::string& gen, const std::string& gen_ver,
                          double pad_x_mm, double drill_mm, const std::string& r1_pad2_net,
                          double locked_x_mm, bool add_routed_track) {
        std::ostringstream os;
        os << "(kicad_pcb\n"
           << "\t(version " << version << ")\n"
           << "\t(generator \"" << gen << "\")\n"
           << "\t(generator_version \"" << gen_ver << "\")\n"
           << "\t(general (thickness 1.6))\n"
           << "\t(layers\n"
           << "\t\t(0 \"F.Cu\" signal)\n"
           << "\t\t(4 \"In1.Cu\" power)\n"
           << "\t\t(6 \"In2.Cu\" signal)\n"
           << "\t\t(2 \"B.Cu\" signal)\n"
           << "\t\t(44 \"Edge.Cuts\" user)\n"
           << "\t\t(39 \"F.CrtYd\" user)\n"
           << "\t)\n"
           << "\t(net 0 \"\")\n"
           << "\t(net 1 \"GND\")\n"
           << "\t(net 2 \"SIG_A\")\n"
           << "\t(gr_rect (start 0 0) (end 40 30) (stroke (width 0.1) (type solid)) (layer \"Edge.Cuts\"))\n"
           << "\t(footprint \"Resistor_SMD:R_0603\" (layer \"F.Cu\") (at 10 10)\n"
           << "\t\t(property \"Reference\" \"R1\" (at 0 0 0) (layer \"F.SilkS\"))\n"
           << "\t\t(fp_rect (start -2 -1) (end 2 1) (stroke (width 0.05) (type solid)) (layer \"F.CrtYd\"))\n"
           << "\t\t(pad \"1\" smd roundrect (at " << std::fixed << std::setprecision(4) << pad_x_mm
           << " 0) (size 0.8 0.9) (layers \"F.Cu\" \"F.Mask\" \"F.Paste\") (roundrect_rratio 0.25) (net 1 \"GND\"))\n"
           << "\t\t(pad \"2\" smd roundrect (at 0.8 0) (size 0.8 0.9) (layers \"F.Cu\" \"F.Mask\" \"F.Paste\") (roundrect_rratio 0.25) (net "
           << (r1_pad2_net == "SIG_A" ? "2 \"SIG_A\"" : "1 \"GND\"") << "))\n"
           << "\t)\n"
           << "\t(footprint \"Connector_PinHeader:PinHeader_1x02\" (locked yes) (layer \"F.Cu\") (at "
           << locked_x_mm << " 15)\n"
           << "\t\t(property \"Reference\" \"J1\" (at 0 0 0) (layer \"F.SilkS\"))\n"
           << "\t\t(fp_rect (start -2 -2) (end 2 5) (stroke (width 0.05) (type solid)) (layer \"F.CrtYd\"))\n"
           << "\t\t(pad \"1\" thru_hole circle (at 0 0) (size 1.7 1.7) (drill " << drill_mm
           << ") (layers \"*.Cu\" \"*.Mask\") (net 1 \"GND\"))\n"
           << "\t\t(pad \"2\" thru_hole oval (at 0 2.54) (size 1.7 1.7) (drill " << drill_mm
           << ") (layers \"*.Cu\" \"*.Mask\") (net 2 \"SIG_A\"))\n"
           << "\t)\n"
           << "\t(zone (net 1) (net_name \"GND\") (layer \"In1.Cu\") (hatch edge 0.5)\n"
           << "\t\t(connect_pads (clearance 0.2))\n"
           << "\t\t(min_thickness 0.25)\n"
           << "\t\t(fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3))\n"
           << "\t\t(polygon (pts (xy 1 1) (xy 39 1) (xy 39 29) (xy 1 29)))\n"
           << "\t)\n";
        if (add_routed_track) {
            os << "\t(segment (start 10.8 10) (end 25 17.54) (width 0.2) (layer \"F.Cu\") (net 2))\n";
        }
        os << ")\n";
        return os.str();
    };

    const std::string pre_nightly = build_board(kKiCad1099NightlyBoardVersion, "NightlyTool", "10.99", -0.8, 1.0, "SIG_A", 25.0, false);
    const std::string ref_baseline = build_board(kMaxSupportedKiCadPcbVersion, "NightlyTool", "10.0", -0.8, 1.0, "SIG_A", 25.0, false);
    const std::string post_downgrade = build_board(kMaxSupportedKiCadPcbVersion, "kicad-cli", "10.0.9", -0.8, 1.0, "SIG_A", 25.0, true);

    // 1. Un-downgraded KiCad 10.99 nightly input must refuse cleanly in both reader and referee.
    CHECK_THROWS_WITH(
        verify_board_text_against_input_text(pre_nightly, post_downgrade),
        ContainsSubstring("20261031") && ContainsSubstring("kicad-cli pcb downgrade"));

    // 2. Cleanly downgraded board preserves 100% of pad centres, drills, nets, locked parts, and zones.
    const InputRefereeReport clean = verify_board_text_against_input_text(ref_baseline, post_downgrade);
    CHECK(clean.passed);
    CHECK(clean.violations.empty());
    CHECK(clean.components_checked == 2);
    CHECK(clean.copper_pads_checked == 4);
    CHECK(clean.zones_checked == 1);

    // 3. Detect a pad centre shift introduced during conversion.
    const std::string shifted_pad = build_board(kMaxSupportedKiCadPcbVersion, "kicad-cli", "10.0.9", -0.75, 1.0, "SIG_A", 25.0, false);
    const InputRefereeReport pad_report = verify_board_text_against_input_text(ref_baseline, shifted_pad);
    CHECK_FALSE(pad_report.passed);
    CHECK(pad_report.has_code(kRefCodePadPoseMismatch));

    // 4. Detect a drill diameter change introduced during conversion.
    const std::string bad_drill = build_board(kMaxSupportedKiCadPcbVersion, "kicad-cli", "10.0.9", -0.8, 1.15, "SIG_A", 25.0, false);
    const InputRefereeReport drill_report = verify_board_text_against_input_text(ref_baseline, bad_drill);
    CHECK_FALSE(drill_report.passed);
    CHECK(drill_report.has_code(kRefCodePadDrill));

    // 5. Detect a dropped or reassigned net introduced during conversion.
    const std::string bad_net = build_board(kMaxSupportedKiCadPcbVersion, "kicad-cli", "10.0.9", -0.8, 1.0, "GND", 25.0, false);
    const InputRefereeReport net_report = verify_board_text_against_input_text(ref_baseline, bad_net);
    CHECK_FALSE(net_report.passed);
    CHECK(net_report.has_code(kRefCodeNetPartitionChanged));

    // 6. Detect a moved locked component introduced during conversion.
    const std::string moved_locked = build_board(kMaxSupportedKiCadPcbVersion, "kicad-cli", "10.0.9", -0.8, 1.0, "SIG_A", 25.05, false);
    const InputRefereeReport lock_report = verify_board_text_against_input_text(ref_baseline, moved_locked);
    CHECK_FALSE(lock_report.passed);
    CHECK(lock_report.has_code(kRefCodeLockedPartMoved));
}

TEST_CASE("Native writer keeps copper on its DSN layer when display names overlap", "[kicad_pcb][item136]") {
    const auto pcb = read_kicad_pcb(R"((kicad_pcb (version 20260206)
        (layers (0 "F.Cu" signal "Upper Plane") (4 "In1.Cu" signal "B.Cu")
                (6 "In2.Cu" power "Ground") (2 "B.Cu" signal "Lower")
                (39 "User.1" signal "Notes.Cu"))))");
    auto board = read_dsn(R"((pcb test (structure
        (layer "Upper Plane" (type signal) (property (index 0)))
        (layer B.Cu (type signal) (property (index 1)))
        (layer Ground (type power) (property (index 2)))
        (layer Lower (type signal) (property (index 3))))))");
    REQUIRE(board.layer_index("B.Cu") == 1);
    ViaPadstack via;
    via.diameter = 600;
    via.drill = 300;
    via.kind = ViaKind::Blind;
    via.layer_from = 0;
    via.layer_to = 1;
    board.vias.push_back(via);

    KiCadEditSet edits;
    KiCadSegment segment;
    segment.start_um = {1000, 1000};
    segment.end_um = {2000, 1000};
    segment.width_um = 200;
    segment.layer = pcb.canonical_copper_layer(1, board.layers[1].name);
    edits.add_segments.push_back(segment);
    edits.add_vias.push_back(make_kicad_via(board, -1, 0, {2000, 1000}, false, &pcb));
    const auto saved = read_kicad_pcb(pcb.write_with_edits(edits));
    REQUIRE(saved.segments.size() == 1);
    CHECK(saved.segments.front().layer == "In1.Cu");
    REQUIRE(saved.vias.size() == 1);
    CHECK(saved.vias.front().start_layer == "F.Cu");
    CHECK(saved.vias.front().end_layer == "In1.Cu");
    CHECK(saved.vias.front().span_layers == std::vector<std::string>{"F.Cu", "In1.Cu"});

    // Native records use index -1 and prefer canonical names over aliases.
    CHECK(pcb.canonical_copper_layer(-1, "B.Cu") == "B.Cu");
    CHECK(pcb.canonical_copper_layer(-1, "Ground") == "In2.Cu");
    CHECK(pcb.canonical_copper_layer(-1, "unknown") == "unknown");

    // DSN lookups resolve collisions by stack position, then exported display name.
    CHECK(pcb.canonical_copper_layer(0, "Upper Plane") == "F.Cu");
    CHECK(pcb.canonical_copper_layer(1, "B.Cu") == "In1.Cu");
    CHECK(pcb.canonical_copper_layer(3, "B.Cu") == "B.Cu");
    CHECK(pcb.canonical_copper_layer(0, "B.Cu") == "In1.Cu");
    CHECK(pcb.canonical_copper_layer(1, "Ground") == "In2.Cu");
    CHECK(pcb.canonical_copper_layer(1, "In2.Cu") == "In2.Cu");
    CHECK(pcb.canonical_copper_layer(2, "Notes.Cu") == "In2.Cu");
    CHECK(pcb.canonical_copper_layer(0, "") == "F.Cu");
    CHECK(pcb.canonical_copper_layer(4, "unknown") == "unknown");
}

TEST_CASE("Native reader orders copper stack across KiCad layer orderings", "[kicad_pcb][item136]") {
    struct OrderingCase {
        const char* name;
        const char* layers_sexpr;
        int version;
    };
    const OrderingCase cases[] = {
        {"kicad10_standard",
         R"((0 "F.Cu" signal "Upper Plane") (4 "In1.Cu" signal "B.Cu")
            (6 "In2.Cu" signal "In1.Cu") (2 "B.Cu" signal "F.Cu"))",
         20260206},
        {"kicad10_reordered_inner",
         R"((0 "F.Cu" signal "Upper Plane") (6 "In2.Cu" signal "In1.Cu")
            (4 "In1.Cu" signal "B.Cu") (2 "B.Cu" signal "F.Cu"))",
         20260206},
        {"kicad8_legacy_ids",
         R"((0 "F.Cu" signal "Upper Plane") (1 "In1.Cu" signal "B.Cu")
            (2 "In2.Cu" signal "In1.Cu") (31 "B.Cu" signal "F.Cu"))",
         20240108},
        {"kicad8_reordered_inner",
         R"((0 "F.Cu" signal "Upper Plane") (2 "In2.Cu" signal "In1.Cu")
            (1 "In1.Cu" signal "B.Cu") (31 "B.Cu" signal "F.Cu"))",
         20240108},
    };
    const std::vector<std::string> dsn_names = {"Upper Plane", "B.Cu", "In1.Cu", "F.Cu"};
    const std::vector<std::string> expected_canon = {"F.Cu", "In1.Cu", "In2.Cu", "B.Cu"};

    auto board = read_dsn(R"((pcb test (structure
        (layer "Upper Plane" (type signal) (property (index 0)))
        (layer B.Cu (type signal) (property (index 1)))
        (layer In1.Cu (type signal) (property (index 2)))
        (layer F.Cu (type signal) (property (index 3))))))");
    ViaPadstack blind;
    blind.diameter = 600;
    blind.drill = 300;
    blind.kind = ViaKind::Blind;
    blind.layer_from = 0;
    blind.layer_to = 1;
    board.vias.push_back(blind);
    ViaPadstack buried;
    buried.diameter = 600;
    buried.drill = 300;
    buried.kind = ViaKind::Buried;
    buried.layer_from = 1;
    buried.layer_to = 2;
    board.vias.push_back(buried);

    for (const auto& c : cases) {
        CAPTURE(c.name);
        const std::string raw = "(kicad_pcb (version " + std::to_string(c.version) +
                                ") (layers " + c.layers_sexpr + R"( (39 "User.1" signal "Traces.Cu"))))";
        const auto pcb = read_kicad_pcb(raw);
        CHECK(pcb.copper_layer_names() == expected_canon);
        CHECK(pcb.is_outer_copper_layer("F.Cu"));
        CHECK(pcb.is_outer_copper_layer("B.Cu"));
        CHECK(pcb.is_inner_copper_layer("In1.Cu"));
        CHECK(pcb.is_inner_copper_layer("In2.Cu"));

        KiCadEditSet edits;
        for (int i = 0; i < 4; ++i) {
            CHECK(pcb.canonical_copper_layer(i, dsn_names[i]) == expected_canon[i]);
            KiCadSegment seg;
            seg.start_um = {1000.0 * (i + 1), 1000.0};
            seg.end_um = {1000.0 * (i + 1), 2000.0};
            seg.width_um = 200.0;
            seg.layer = pcb.canonical_copper_layer(i, dsn_names[i]);
            edits.add_segments.push_back(seg);
        }
        edits.add_vias.push_back(make_kicad_via(board, -1, 0, {1500, 3000}, false, &pcb));
        edits.add_vias.push_back(make_kicad_via(board, -1, 1, {2500, 3000}, false, &pcb));

        const auto saved = read_kicad_pcb(pcb.write_with_edits(edits));
        REQUIRE(saved.segments.size() == 4);
        for (int i = 0; i < 4; ++i) {
            CHECK(saved.segments[static_cast<std::size_t>(i)].layer == expected_canon[static_cast<std::size_t>(i)]);
        }
        REQUIRE(saved.vias.size() == 2);
        CHECK(saved.vias[0].start_layer == "F.Cu");
        CHECK(saved.vias[0].end_layer == "In1.Cu");
        CHECK(saved.vias[0].span_layers == std::vector<std::string>{"F.Cu", "In1.Cu"});
        CHECK(saved.vias[1].start_layer == "In1.Cu");
        CHECK(saved.vias[1].end_layer == "In2.Cu");
        CHECK(saved.vias[1].span_layers == std::vector<std::string>{"In1.Cu", "In2.Cu"});
    }

    // Two-layer board with swapped display names ("F.Cu" <-> "B.Cu").
    const auto swapped = read_kicad_pcb(R"((kicad_pcb (version 20260206)
        (layers (0 "F.Cu" signal "B.Cu") (2 "B.Cu" signal "F.Cu"))))");
    CHECK(swapped.canonical_copper_layer(0, "B.Cu") == "F.Cu");
    CHECK(swapped.canonical_copper_layer(1, "F.Cu") == "B.Cu");
    CHECK(swapped.canonical_copper_layer(-1, "F.Cu") == "F.Cu");
    CHECK(swapped.canonical_copper_layer(-1, "B.Cu") == "B.Cu");
}

TEST_CASE("Lossless round-trip of real corpus .kicad_pcb boards and stackup extraction", "[kicad_pcb]") {
    // 1. qfn_csi_underpad_diff.kicad_pcb (KiCad 10 named nets, 4 copper layers, no stackup)
    {
        const std::string raw = read_file(repo_path("bench/corpus/krt/qfn_csi_underpad_diff.kicad_pcb"));
        KiCadPcb pcb = read_kicad_pcb(raw);
        CHECK(pcb.serialize() == raw);
        CHECK(pcb.write_with_edits({}) == raw);
        CHECK(pcb.format_version == 20260206);
        CHECK(pcb.uses_named_nets);
        CHECK(pcb.copper_layer_names() == std::vector<std::string>{"F.Cu", "In1.Cu", "In2.Cu", "B.Cu"});
        CHECK(pcb.is_outer_copper_layer("F.Cu"));
        CHECK(pcb.is_outer_copper_layer("B.Cu"));
        CHECK(pcb.is_inner_copper_layer("In1.Cu"));
        CHECK_FALSE(pcb.is_inner_copper_layer("F.Cu"));
        CHECK_FALSE(pcb.stackup.has_stackup);
        REQUIRE_FALSE(pcb.stackup.missing_fields.empty());

        auto pairs = discover_diff_pairs_by_name(pcb);
        REQUIRE(pairs.size() == 2);
        CHECK(pairs[0].name == "CSI_CLK");
        CHECK(pairs[0].net_p == "CSI_CLK_P");
        CHECK(pairs[0].net_n == "CSI_CLK_N");
        CHECK(pairs[0].identity_source == PairIdentitySource::NamingConvention);
        CHECK(pairs[0].naming_convention == "_P/_N");
        REQUIRE(pairs[0].source_p.has_value());
        REQUIRE(pairs[0].load_p.has_value());
        REQUIRE(pairs[0].source_n.has_value());
        REQUIRE(pairs[0].load_n.has_value());
        CHECK(pairs[1].name == "CSI_D0");

        // Exact KiCad 10.0.8 pad coordinate cross-check on qfn_csi_underpad_diff.kicad_pcb
        const std::pair<std::pair<const char*, const char*>, Vec2> kicad_pads[] = {
            {{"U1", "29"}, {18450.0, 15750.0}},
            {{"U1", "30"}, {18450.0, 15250.0}},
            {{"U1", "31"}, {18450.0, 14750.0}},
            {{"U1", "32"}, {18450.0, 14250.0}},
            {{"J1", "1"}, {13000.0, 28000.0}},
            {{"J1", "2"}, {13000.0, 30540.0}},
            {{"J1", "3"}, {13000.0, 33080.0}},
            {{"J1", "4"}, {13000.0, 35620.0}},
        };
        for (const auto& [id, want] : kicad_pads) {
            const auto* p = pcb.find_pad(id.first, id.second);
            REQUIRE(p != nullptr);
            CHECK(p->position_um.x == Approx(want.x).margin(0.5));
            CHECK(p->position_um.y == Approx(want.y).margin(0.5));
        }
        CHECK(pcb.find_layer_by_id(0) != nullptr);
        CHECK(pcb.find_layer_by_id(0)->canonical_name == "F.Cu");
        CHECK(pcb.find_layer_by_id(999) == nullptr);
        CHECK(pcb.find_net("CSI_CLK_P") != nullptr);
        CHECK(pcb.find_net_by_id(pcb.find_net("CSI_CLK_P")->id) != nullptr);
        CHECK(pcb.find_net_by_id(99999) == nullptr);
        CHECK(pcb.find_footprint("MISSING") == nullptr);
        CHECK(pcb.find_pad("U1", "999") == nullptr);
        CHECK(pcb.find_pad_by_uuid("") == nullptr);
        CHECK(pcb.find_pad_by_uuid("nonexistent") == nullptr);
    }

    // 2. lvds_converter_dualclk.kicad_pcb (KiCad 10 with 2-layer stackup)
    {
        const std::string raw = read_file(repo_path("bench/corpus/krt/lvds_converter_dualclk.kicad_pcb"));
        KiCadPcb pcb = read_kicad_pcb(raw);
        CHECK(pcb.serialize() == raw);
        CHECK(pcb.stackup.has_stackup);
        CHECK(pcb.stackup.copper_layers.size() == 2);
        REQUIRE(pcb.stackup.dielectrics.size() == 1);
        CHECK(pcb.stackup.dielectrics[0].thickness_um.value() == Approx(1510.0));
        CHECK(pcb.stackup.dielectrics[0].epsilon_r.value() == Approx(4.5));
        CHECK(pcb.stackup.dielectrics[0].upper_copper_layer == "F.Cu");
        CHECK(pcb.stackup.dielectrics[0].lower_copper_layer == "B.Cu");
        CHECK(pcb.stackup.missing_fields.empty());
    }

    // 3. fb_t2q_human.kicad_pcb (KiCad 6 numeric-net board with segments, vias, and .kicad_pro)
    {
        const std::string pcb_path = repo_path("bench/corpus/krt/fb_t2q_human.kicad_pcb");
        const std::string raw = read_file(pcb_path);
        KiCadPcb pcb = read_kicad_pcb(raw);
        CHECK(pcb.serialize() == raw);
        CHECK_FALSE(pcb.uses_named_nets);
        CHECK(pcb.segments.size() > 100);
        CHECK(pcb.vias.size() > 10);

        auto rules = load_kicad_design_rules(pcb_path);
        REQUIRE(rules.board_rules.min_track_width_um.has_value());
        CHECK(*rules.board_rules.min_track_width_um == Approx(88.9));
        CHECK(rules.net_classes.size() >= 3);
        auto cls = rules.net_classes_for_net("/DDR3 16x1/SCKP");
        REQUIRE_FALSE(cls.empty());
        CHECK(cls[0] == "DDR3_Signal");
    }
}

TEST_CASE("Lossless write_with_edits preserves CRLF and unrelated bytes verbatim", "[kicad_pcb]") {
    const std::string original = make_hand_routed_pair_pcb(
        true, true, true, false, false, 0.20, /*crlf=*/true);
    KiCadPcb pcb = read_kicad_pcb(original);
    CHECK(pcb.newline == "\r\n");
    CHECK(pcb.serialize() == original);

    // Add a new segment, a new via, and explicit pair-intent metadata with budgets
    DiffPairIntent intent;
    intent.name = "DIFF";
    intent.net_p = "DIFF_P";
    intent.net_n = "DIFF_N";
    intent.identity_source = PairIdentitySource::Explicit;
    intent.preferred_width_um = 200.0;
    intent.preferred_gap_um = 180.0;
    intent.preferred_via_gap_um = 500.0;
    intent.allowed_layers = {"F.Cu", "B.Cu"};
    intent.permitted_transitions.push_back({"F.Cu", "B.Cu", "through", 500.0, 250.0});
    intent.reference_layers = {"In1.Cu", "In2.Cu"};
    intent.reference_source = ReferenceLayerSource::Explicit;
    intent.reference_nets = {"GND"};
    intent.budgets.diff_impedance_ohm = 90.0;
    intent.budgets.diff_impedance_tolerance_ohm = 9.0;
    intent.budgets.skew_limit_ps = 5.0;
    intent.budgets.skew_limit_um = 500.0;
    intent.budgets.uncoupled_length_limit_um = 2000.0;
    intent.budgets.edge_rate_ps = 50.0;
    REQUIRE(resolve_pair_endpoints(pcb, intent));

    KiCadEditSet edits;
    KiCadSegment extra_seg;
    extra_seg.start_um = {10000.0, 12000.0};
    extra_seg.end_um = {15000.0, 12000.0};
    extra_seg.width_um = 200.0;
    extra_seg.layer = "F.Cu";
    extra_seg.net_name = "DIFF_P";
    edits.add_segments.push_back(extra_seg);

    KiCadVia extra_via;
    extra_via.position_um = {15000.0, 12000.0};
    extra_via.size_um = 500.0;
    extra_via.drill_um = 250.0;
    extra_via.start_layer = "F.Cu";
    extra_via.end_layer = "B.Cu";
    extra_via.net_name = "DIFF_P";
    edits.add_vias.push_back(extra_via);

    edits.upsert_properties.push_back(encode_pair_intent_property(intent));

    const std::string edited = pcb.write_with_edits(edits);
    // Unrelated prefix (everything before (embedded_fonts no)) is preserved byte-for-byte!
    const std::size_t ef_pos = original.find("\t(embedded_fonts no)");
    REQUIRE(ef_pos != std::string::npos);
    CHECK(edited.substr(0, ef_pos) == original.substr(0, ef_pos));
    CHECK(edited.substr(edited.size() - (original.size() - ef_pos)) == original.substr(ef_pos));
    // Deterministic second emission
    CHECK(pcb.write_with_edits(edits) == edited);

    // Re-parse edited board and verify round-tripped copper + pair metadata
    KiCadPcb pcb2 = read_kicad_pcb(edited);
    CHECK(pcb2.segments.size() == pcb.segments.size() + 1);
    CHECK(pcb2.vias.size() == pcb.vias.size() + 1);
    auto decoded = read_pair_intents_from_pcb(pcb2);
    REQUIRE(decoded.size() == 1);
    CHECK(decoded[0].name == "DIFF");
    CHECK(decoded[0].net_p == "DIFF_P");
    CHECK(decoded[0].net_n == "DIFF_N");
    CHECK(decoded[0].preferred_width_um == Approx(200.0));
    CHECK(decoded[0].preferred_gap_um == Approx(180.0));
    CHECK(decoded[0].preferred_via_gap_um == Approx(500.0));
    REQUIRE(decoded[0].budgets.diff_impedance_ohm.has_value());
    CHECK(*decoded[0].budgets.diff_impedance_ohm == Approx(90.0));
    CHECK(*decoded[0].budgets.diff_impedance_tolerance_ohm == Approx(9.0));
    CHECK(*decoded[0].budgets.skew_limit_ps == Approx(5.0));
    CHECK(*decoded[0].budgets.skew_limit_um == Approx(500.0));
    CHECK(*decoded[0].budgets.uncoupled_length_limit_um == Approx(2000.0));
    CHECK(*decoded[0].budgets.edge_rate_ps == Approx(50.0));
    REQUIRE(decoded[0].permitted_transitions.size() == 1);
    CHECK(decoded[0].permitted_transitions[0].from_layer == "F.Cu");
    CHECK(decoded[0].permitted_transitions[0].to_layer == "B.Cu");

    // In-place update of existing property + removal of added segment
    KiCadEditSet edits2;
    intent.budgets.skew_limit_ps = 3.5;
    edits2.upsert_properties.push_back(encode_pair_intent_property(intent));
    edits2.remove_top_level_indices.push_back(pcb2.segments.back().top_level_index);
    const std::string edited2 = pcb2.write_with_edits(edits2);
    KiCadPcb pcb3 = read_kicad_pcb(edited2);
    CHECK(pcb3.segments.size() == pcb.segments.size());
    auto decoded2 = read_pair_intents_from_pcb(pcb3);
    REQUIRE(decoded2.size() == 1);
    CHECK(*decoded2[0].budgets.skew_limit_ps == Approx(3.5));

    // Invalid edits rejected
    KiCadEditSet bad;
    bad.remove_top_level_indices.push_back(0);
    CHECK_THROWS_AS(pcb.write_with_edits(bad), std::invalid_argument);
    KiCadEditSet bad2;
    bad2.remove_top_level_indices.push_back(1);
    bad2.replace_top_level_raw.push_back({1, "(version 20260206)"});
    CHECK_THROWS_AS(pcb.write_with_edits(bad2), std::invalid_argument);
}

TEST_CASE("A copper arc needs two coordinates at each point", "[kicad_pcb][item90]") {
    auto parse = [](const std::string& points) {
        return read_kicad_pcb("(kicad_pcb (arc " + points + " (width 0.2) (layer \"F.Cu\") (net \"1\")))");
    };
    CHECK_THROWS_AS(parse("(start 2) (mid 1 1) (end 2 0)"), std::invalid_argument);
    CHECK_THROWS_AS(parse("(start 0 0) (mid 1) (end 2 0)"), std::invalid_argument);
    CHECK_THROWS_AS(parse("(start 0 0) (mid 1 1) (end)"), std::invalid_argument);
    const auto pcb = parse("(start 0 0) (mid 1 1) (end 2 0)");
    REQUIRE(pcb.arcs.size() == 1);
    CHECK(pcb.arcs.front().net_name == "1");
    CHECK(pcb.arcs.front().length_um() == Approx(1000 * std::acos(-1.0)));
    const auto flat = parse("(start 0 0) (mid 1 0) (end 2 0)");
    CHECK(flat.arcs.front().length_um() == 2000.0);
    CHECK(flat.arcs.front().chords().size() == 1);
    CHECK(flat.arcs.front().distance_um({1000, 100}) == Approx(100));
}

TEST_CASE("Native copper arcs retain handedness, metadata and unrelated raw bytes", "[kicad_pcb][item90]") {
    const std::string raw = R"pcb((kicad_pcb (version 20240108)
    (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
    (net 3 "PAIR_P")
    (arc (start 1 0) (mid -1 0) (end 0 1) (width 0.15) (layer "F.Cu")
        (net 3) (locked yes) (tstamp "original") (future_field 42))
    (gr_arc (start 1 0) (mid 0 1) (end -1 0) (layer "Edge.Cuts"))
))pcb";
    const auto pcb = read_kicad_pcb(raw);
    REQUIRE(pcb.arcs.size() == 1);
    CHECK(pcb.segments.empty());
    const auto& arc = pcb.arcs.front();
    CHECK(arc.net_name == "PAIR_P");
    CHECK(arc.net_id == 3);
    CHECK(arc.locked);
    CHECK(arc.uuid == "original");
    CHECK(arc.length_um() == Approx(1500 * std::acos(-1.0)));
    CHECK(pcb.serialize() == raw);
    KiCadEditSet edits;
    auto copy = arc;
    copy.mid_um = {600, 800};
    copy.uuid.clear();
    copy.net_name = "PAIR_N";
    copy.net_id = -1;
    edits.add_arcs.push_back(copy);
    const auto out = pcb.write_with_edits(edits);
    CHECK(out.find(raw.substr(arc.byte_start, arc.byte_end - arc.byte_start)) != std::string::npos);
    const auto after = read_kicad_pcb(out);
    REQUIRE(after.arcs.size() == 2);
    const auto& added = after.arcs.back();
    CHECK(added.length_um() == Approx(500 * std::acos(-1.0)));
    CHECK(added.mid_um.x == 600);
    CHECK(added.mid_um.y == 800);
    CHECK(added.width_um == 150);
    CHECK(added.layer == "F.Cu");
    CHECK(added.locked);
    CHECK(added.net_name == "PAIR_N");
    CHECK_FALSE(added.uuid.empty());
    CHECK(out == pcb.write_with_edits(edits));
}

TEST_CASE("Numeric-net KiCad 6-9 writer synthesizes new net declarations and preserves existing bytes", "[kicad_pcb]") {
    const std::string raw =
        "(kicad_pcb (version 20211014) (generator pcbnew)\n"
        "  (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n"
        "  (net 0 \"\")\n"
        "  (net 1 \"SIG_P\")\n"
        "  (footprint \"T\" (layer \"F.Cu\") (at 10 20 90)\n"
        "    (fp_text reference \"U1\" (at 0 0) (layer \"F.SilkS\"))\n"
        "    (fp_text value \"IC\" (at 0 0) (layer \"F.Fab\"))\n"
        "    (pad \"1\" thru_hole oval (at 1 2 90) (size 2 1) (drill 0.6) (layers \"*.Cu\") (net 1 \"SIG_P\") (tstamp 00000001))\n"
        "    (pad \"2\" smd circle (at 3 0) (size 1 1) (layers \"F&B.Cu\") (net 1 \"SIG_P\") (tstamp 00000002))\n"
        "  )\n"
        ")\n";
    KiCadPcb pcb = read_kicad_pcb(raw);
    CHECK_FALSE(pcb.uses_named_nets);
    CHECK(pcb.indent == "  ");
    const auto* pad1 = pcb.find_pad("U1", "1");
    REQUIRE(pad1 != nullptr);
    // Verified against KiCad 10: (10,20) + rot90(1,2) = (10+2, 20-1) = (12, 19) mm
    CHECK(pad1->position_um.x == Approx(12000.0));
    CHECK(pad1->position_um.y == Approx(19000.0));
    CHECK(pad1->copper_layers == std::vector<std::string>{"F.Cu", "B.Cu"});
    CHECK(pad1->copper_shape_world().kind == Shape::Kind::Capsule);
    const auto* pad2 = pcb.find_pad("U1", "2");
    REQUIRE(pad2 != nullptr);
    CHECK(pad2->copper_shape_world().kind == Shape::Kind::Circle);

    KiCadEditSet edits;
    KiCadSegment seg;
    seg.start_um = {12000.0, 19000.0};
    seg.end_um = {15000.0, 19000.0};
    seg.width_um = 200.0;
    seg.layer = "F.Cu";
    seg.net_name = "SIG_N";
    seg.locked = true;
    edits.add_segments.push_back(seg);
    const std::string out = pcb.write_with_edits(edits);
    KiCadPcb reparsed = read_kicad_pcb(out);
    REQUIRE(reparsed.find_net("SIG_N") != nullptr);
    CHECK(reparsed.find_net("SIG_N")->id == 2);
    REQUIRE(reparsed.segments.size() == 1);
    CHECK(reparsed.segments[0].net_name == "SIG_N");
    CHECK(reparsed.segments[0].locked);
}

TEST_CASE("Multi-ply addsublayer stackup and missing dielectric tracking", "[kicad_pcb]") {
    const std::string raw =
        "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
        "\t(layers (0 \"F.Cu\" signal) (4 \"In1.Cu\" power) (2 \"B.Cu\" signal))\n"
        "\t(setup\n"
        "\t\t(stackup\n"
        "\t\t\t(layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n"
        "\t\t\t(layer \"dielectric 1\" (type \"prepreg\")\n"
        "\t\t\t\t(thickness 0.07) (material \"PR1080\") (epsilon_r 3.96) (loss_tangent 0.02) addsublayer\n"
        "\t\t\t\t(thickness 0.07) (material \"PR1080\") (epsilon_r 3.96) (loss_tangent 0.02)\n"
        "\t\t\t)\n"
        "\t\t\t(layer \"In1.Cu\" (type \"copper\"))\n"
        "\t\t\t(layer \"dielectric 2\" (type \"core\") (thickness 1.0))\n"
        "\t\t\t(layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n"
        "\t\t)\n"
        "\t)\n"
        ")\n";
    KiCadPcb pcb = read_kicad_pcb(raw);
    REQUIRE(pcb.stackup.has_stackup);
    auto d1 = pcb.stackup.dielectrics_between("F.Cu", "In1.Cu");
    REQUIRE(d1.size() == 2);
    CHECK(d1[0]->sublayer_index == 0);
    CHECK(d1[1]->sublayer_index == 1);
    CHECK(*d1[0]->thickness_um == Approx(70.0));
    CHECK(*d1[1]->thickness_um == Approx(70.0));
    // Missing copper thickness on In1.Cu and missing epsilon_r on dielectric 2 are recorded explicitly
    bool saw_in1_th = false;
    bool saw_d2_er = false;
    for (const auto& mf : pcb.stackup.missing_fields) {
        if (mf.find("In1.Cu") != std::string::npos) saw_in1_th = true;
        if (mf.find("dielectric 2") != std::string::npos && mf.find("epsilon_r") != std::string::npos) saw_d2_er = true;
    }
    CHECK(saw_in1_th);
    CHECK(saw_d2_er);
}

TEST_CASE("Rule and floor resolution reproduces Waffle 0.15 mm preference vs 0.20 mm board minimum", "[kicad_pcb]") {
    KiCadPcb pcb = read_kicad_pcb(make_hand_routed_pair_pcb(true, true, true, false));

    const std::string pro_json = R"({
      "board": {
        "design_settings": {
          "rules": {
            "min_track_width": 0.20,
            "min_clearance": 0.15,
            "allow_blind_buried_vias": false,
            "allow_microvias": false
          },
          "diff_pair_dimensions": [
            {"width": 0.18, "gap": 0.18, "via_gap": 0.25}
          ]
        }
      },
      "net_settings": {
        "classes": [
          {"name": "Default", "priority": 2147483647, "clearance": 0.15, "track_width": 0.20, "diff_pair_width": 0.15, "diff_pair_gap": 0.15},
          {"name": "DIFF90", "priority": 0, "clearance": 0.16, "track_width": 0.15, "diff_pair_width": 0.15, "diff_pair_gap": 0.18}
        ],
        "netclass_patterns": [
          {"pattern": "DIFF_*", "netclass": "DIFF90"}
        ],
        "netclass_assignments": {
          "DIFF_P": ["DIFF90"],
          "DIFF_N": "DIFF90"
        }
      }
    })";
    KiCadDesignRules rules = parse_kicad_project_rules(pro_json);

    // Case 1: Waffle import — 0.15 mm (150 um) preference vs 0.20 mm (200 um) board minimum
    DiffPairIntent intent;
    intent.name = "DIFF";
    intent.net_p = "DIFF_P";
    intent.net_n = "DIFF_N";
    intent.preferred_width_um = 150.0;
    intent.preferred_gap_um = 180.0;

    ResolvedPairRules resolved = resolve_diff_pair_rules(pcb, intent, rules);
    REQUIRE(resolved.ok);
    CHECK(resolved.hard_limit_conflicts.empty());
    CHECK(resolved.effective_width_um == Approx(200.0));
    CHECK(resolved.width_raised_by_floor);
    CHECK_THAT(resolved.width_source, ContainsSubstring("board minimum"));
    CHECK(resolved.leg_p.width.requested_um == Approx(150.0));
    CHECK(resolved.leg_p.width.floor_um == Approx(200.0));
    CHECK(resolved.leg_p.width.effective_um == Approx(200.0));
    CHECK(resolved.leg_n.width.effective_um == Approx(200.0));
    CHECK(resolved.effective_gap_um == Approx(180.0));
    CHECK_FALSE(resolved.gap_raised_by_floor);
    CHECK(resolved.effective_clearance_um == Approx(160.0));

    // Case 2: Strict preference refuses silently raising 150 um to 200 um
    DiffPairIntent strict_intent = intent;
    strict_intent.strict_preference = true;
    ResolvedPairRules strict_res = resolve_diff_pair_rules(pcb, strict_intent, rules);
    CHECK_FALSE(strict_res.ok);
    REQUIRE(strict_res.hard_limit_conflicts.size() >= 2);
    CHECK_THAT(strict_res.hard_limit_conflicts[0], ContainsSubstring("150"));
    CHECK_THAT(strict_res.hard_limit_conflicts[0], ContainsSubstring("200"));

    // Case 3: Incompatible hard maximum (max_width = 150 um < 200 um board minimum)
    DiffPairIntent hard_max_intent = intent;
    hard_max_intent.max_width_um = 150.0;
    ResolvedPairRules hard_res = resolve_diff_pair_rules(pcb, hard_max_intent, rules);
    CHECK_FALSE(hard_res.ok);
    REQUIRE_FALSE(hard_res.hard_limit_conflicts.empty());
    CHECK_THAT(hard_res.hard_limit_conflicts[0], ContainsSubstring("incompatible width hard limits"));
    CHECK_THAT(hard_res.hard_limit_conflicts[0], ContainsSubstring("200"));
    CHECK_THAT(hard_res.hard_limit_conflicts[0], ContainsSubstring("150"));

    // Case 4: .kicad_dru custom per-layer rules (outer vs inner + zone clearance non-interference)
    const std::string dru = R"DRU(
      (version 1)
      # Outer layer exact width/gap
      (rule "outer_diff"
        (layer outer)
        (condition "A.inDiffPair('*') && A.NetClass == 'DIFF90'")
        (constraint track_width (min 0.22mm) (max 0.25mm))
        (constraint diff_pair_gap (min 0.20mm) (max 0.30mm))
      )
      (rule "inner_diff"
        (layer inner)
        (condition "A.inDiffPair('*')")
        (constraint track_width (min 0.14mm) (max 0.18mm))
      )
      (rule "zone_only"
        (condition "(A.NetClass == 'DIFF90') && (B.Type == 'Zone')")
        (constraint clearance (min 1.0mm))
      )
      (rule "ignored_rule"
        (severity ignore)
        (condition "A.NetName == 'DIFF_P'")
        (constraint track_width (min 5.0mm))
      )
      (rule "area_rule"
        (condition "A.intersectsArea('BGA')")
        (constraint track_width (min 0.5mm))
      )
    )DRU";
    rules.custom_rules = parse_kicad_dru_rules(dru);

    // Outer layer F.Cu: raised to 220 um width and 200 um gap; zone_only (B.Type == 'Zone') does NOT raise track gap to 1000 um!
    ResolvedPairRules outer_res = resolve_diff_pair_rules(pcb, intent, rules, "F.Cu");
    REQUIRE(outer_res.ok);
    CHECK(outer_res.effective_width_um == Approx(220.0));
    CHECK_THAT(outer_res.width_source, ContainsSubstring("outer_diff"));
    CHECK(outer_res.effective_gap_um == Approx(200.0));
    CHECK_THAT(outer_res.gap_source, ContainsSubstring("outer_diff"));

    // Inner layer In1.Cu: board minimum 200 um conflicts with inner_diff max 180 um -> refused cleanly!
    ResolvedPairRules inner_res = resolve_diff_pair_rules(pcb, intent, rules, "In1.Cu");
    CHECK_FALSE(inner_res.ok);
    REQUIRE_FALSE(inner_res.hard_limit_conflicts.empty());
    CHECK_THAT(inner_res.hard_limit_conflicts[0], ContainsSubstring("inner_diff"));

    // Board-wide resolution without layer does NOT falsely collide disjoint outer/inner layer rules
    ResolvedPairRules wide_res = resolve_diff_pair_rules(pcb, intent, rules);
    CHECK(wide_res.ok);
    CHECK(wide_res.effective_width_um == Approx(200.0));

    // Cross-leg hard limit conflict (DIFF_P floor 250 um vs DIFF_N hard max 210 um)
    KiCadDesignRules cross_rules = rules;
    cross_rules.custom_rules.clear();
    KiCadLayerConstraint lp;
    lp.name = "p_wide";
    lp.layer_pattern = "F.Cu";
    lp.net_pattern = "DIFF_P";
    lp.min_width_um = 250.0;
    KiCadLayerConstraint ln;
    ln.name = "n_narrow";
    ln.layer_pattern = "F.Cu";
    ln.net_pattern = "DIFF_N";
    ln.max_width_um = 210.0;
    cross_rules.layer_constraints = {lp, ln};
    ResolvedPairRules cross_res = resolve_diff_pair_rules(pcb, intent, cross_rules, "F.Cu");
    CHECK_FALSE(cross_res.ok);
    bool saw_cross = false;
    for (const auto& c : cross_res.hard_limit_conflicts) {
        if (c.find("cross-leg") != std::string::npos) saw_cross = true;
    }
    CHECK(saw_cross);
}

TEST_CASE("Hand-routed pair inspection: pads, tracks, vias, reference gap, byte-identical read, and missing dielectric", "[kicad_pcb]") {
    const std::string raw_with_gap = make_hand_routed_pair_pcb(
        /*include_stackup=*/true, /*include_er=*/true, /*include_die_thickness=*/true,
        /*include_ref_gap=*/true, /*split_ref_nets=*/false, /*track_width_mm=*/0.20,
        /*crlf=*/false, /*add_stub_branch=*/true);

    // Write fixture to a temp file and verify read-only inspection leaves it byte-identical on disk.
    static std::atomic<std::uint64_t> kicad_pcb_seq{0};
    const auto tmp_dir = std::filesystem::temp_directory_path() /
        ("hr_test_kicad_pcb_" + std::to_string(std::random_device{}()) + "_" +
         std::to_string(kicad_pcb_seq.fetch_add(1, std::memory_order_relaxed)));
    std::filesystem::create_directories(tmp_dir);
    const std::string pcb_path = (tmp_dir / "hand_routed_gap.kicad_pcb").string();
    {
        std::ofstream os(pcb_path, std::ios::binary | std::ios::trunc);
        os.write(raw_with_gap.data(), static_cast<std::streamsize>(raw_with_gap.size()));
    }

    DiffPairIntent intent;
    intent.name = "DIFF";
    intent.net_p = "DIFF_P";
    intent.net_n = "DIFF_N";
    intent.source_p = DiffPairEndpoint{"U1", "1", "", {}, {}, std::nullopt, std::nullopt};
    intent.load_p = DiffPairEndpoint{"J1", "1", "", {}, {}, std::nullopt, std::nullopt};
    intent.source_n = DiffPairEndpoint{"U1", "2", "", {}, {}, std::nullopt, std::nullopt};
    intent.load_n = DiffPairEndpoint{"J1", "2", "", {}, {}, std::nullopt, std::nullopt};
    intent.preferred_width_um = 200.0;
    intent.preferred_gap_um = 400.0;
    intent.permitted_transitions.push_back({"F.Cu", "B.Cu", "through", 500.0, 250.0});
    intent.budgets.diff_impedance_ohm = 100.0;
    intent.budgets.diff_impedance_tolerance_ohm = 10.0;
    intent.budgets.skew_limit_ps = 5.0;
    intent.budgets.uncoupled_length_limit_um = 1500.0;
    intent.budgets.edge_rate_ps = 35.0;

    RoutedPairView view = inspect_routed_diff_pair_file(pcb_path, intent, false);
    // File on disk is strictly byte-identical after read-only inspection!
    CHECK(read_file(pcb_path) == raw_with_gap);
    std::filesystem::remove_all(tmp_dir);

    REQUIRE(view.geometry_complete);
    CHECK(view.leg_p.complete);
    CHECK(view.leg_n.complete);
    CHECK(view.leg_p.has_branches);
    CHECK(view.leg_p.unused_segment_count == 1);
    CHECK_FALSE(view.leg_n.has_branches);

    // Endpoints + package length/delay carried from KiCad pad metadata
    REQUIRE(view.leg_p.source_pad.has_value());
    CHECK(view.leg_p.source_pad->pad_uuid == "20000000-0000-4000-8000-000000000001");
    CHECK(view.leg_p.source_pad->package_length_um.value() == Approx(450.0));
    CHECK(view.leg_p.source_pad->package_delay_ps.value() == Approx(3.2));
    REQUIRE(view.leg_n.source_pad.has_value());
    CHECK(view.leg_n.source_pad->package_length_um.value() == Approx(480.0));
    CHECK(view.leg_n.source_pad->package_delay_ps.value() == Approx(3.4));

    // Copper length: (10->28 mm) + (28->35 mm) = 25 mm = 25000 um on both legs
    CHECK(view.leg_p.copper_length_um == Approx(25000.0));
    CHECK(view.leg_n.copper_length_um == Approx(25000.0));

    // Via transition F.Cu -> B.Cu at (28, 10) mm and (28, 10.6) mm with barrel length from stackup
    // Barrel mid-to-mid = 0.5*(35+35) + 120 + 17.5 + 1250 + 17.5 + 120 = 1560 um
    REQUIRE(view.leg_p.vias.size() == 1);
    CHECK(view.leg_p.vias[0].from_layer == "F.Cu");
    CHECK(view.leg_p.vias[0].to_layer == "B.Cu");
    CHECK(view.leg_p.vias[0].position_um.x == Approx(28000.0));
    CHECK(view.leg_p.vias[0].position_um.y == Approx(10000.0));
    CHECK(view.leg_p.vias[0].dist_along_leg_um == Approx(18000.0));
    REQUIRE(view.leg_p.vias[0].barrel_length_um.has_value());
    CHECK(*view.leg_p.vias[0].barrel_length_um == Approx(1560.0));
    CHECK(view.leg_p.vias[0].transition_permitted);

    REQUIRE(view.leg_n.vias.size() == 1);
    CHECK(view.leg_n.vias[0].position_um.y == Approx(10600.0));
    CHECK(view.leg_n.vias[0].span_layers == std::vector<std::string>{"F.Cu", "In1.Cu", "In2.Cu", "B.Cu"});

    // Reference-plane gap on In1.Cu at x = 20..24 mm (dist 10000..14000 um, length 4000 um) on BOTH legs!
    REQUIRE(view.leg_p.reference_gaps.size() == 1);
    CHECK(view.leg_p.reference_gaps[0].reference_layer == "In1.Cu");
    CHECK(view.leg_p.reference_gaps[0].start_um.x == Approx(20000.0));
    CHECK(view.leg_p.reference_gaps[0].end_um.x == Approx(24000.0));
    CHECK(view.leg_p.reference_gaps[0].start_dist_um == Approx(10000.0));
    CHECK(view.leg_p.reference_gaps[0].end_dist_um == Approx(14000.0));
    CHECK(view.leg_p.reference_gaps[0].gap_length_um == Approx(4000.0));

    REQUIRE(view.leg_n.reference_gaps.size() == 1);
    CHECK(view.leg_n.reference_gaps[0].start_um.x == Approx(20000.0));
    CHECK(view.leg_n.reference_gaps[0].end_um.x == Approx(24000.0));
    CHECK(view.leg_n.reference_gaps[0].gap_length_um == Approx(4000.0));

    // B.Cu span is over continuous In2.Cu GND plane and IS electrical-model ready;
    // F.Cu gap-crossing span is refused with ReferencePlaneGap!
    CHECK(view.leg_n.spans.size() == 2);
    CHECK_FALSE(view.leg_n.spans[0].electrical_model_ready);
    CHECK(view.leg_n.spans[1].electrical_model_ready);
    CHECK(view.leg_n.spans[1].topology == "microstrip");
    CHECK_FALSE(view.electrical_model_ready);

    // Now test the continuous-plane version: electrical_model_ready must be TRUE!
    {
        KiCadPcb clean_pcb = read_kicad_pcb(make_hand_routed_pair_pcb(true, true, true, false));
        RoutedPairView clean_view = inspect_routed_diff_pair(clean_pcb, intent);
        CHECK(clean_view.geometry_complete);
        CHECK(clean_view.electrical_model_ready);
        CHECK(clean_view.electrical_issues.empty());
        CHECK(clean_view.refusal_reasons.empty());
        CHECK(clean_view.leg_p.reference_gaps.empty());
        CHECK(clean_view.leg_n.reference_gaps.empty());
    }

    // Remove dielectric epsilon_r and thickness: copper geometry & gap detection preserved identically,
    // and exact missing model inputs are reported per span!
    {
        KiCadPcb no_die_pcb = read_kicad_pcb(make_hand_routed_pair_pcb(
            /*include_stackup=*/true, /*include_er=*/false, /*include_die_thickness=*/false,
            /*include_ref_gap=*/true));
        RoutedPairView no_die_view = inspect_routed_diff_pair(no_die_pcb, intent);
        REQUIRE(no_die_view.geometry_complete);
        CHECK(no_die_view.leg_p.copper_length_um == Approx(25000.0));
        CHECK(no_die_view.leg_n.copper_length_um == Approx(25000.0));
        REQUIRE(no_die_view.leg_p.reference_gaps.size() == 1);
        CHECK(no_die_view.leg_p.reference_gaps[0].start_um.x == Approx(20000.0));
        CHECK(no_die_view.leg_p.reference_gaps[0].end_um.x == Approx(24000.0));
        CHECK_FALSE(no_die_view.leg_p.vias[0].barrel_length_um.has_value());
        CHECK_FALSE(no_die_view.electrical_model_ready);

        bool saw_missing_er = false;
        bool saw_missing_th = false;
        for (const auto& iss : no_die_view.electrical_issues) {
            if (iss.kind == ElectricalIssueKind::MissingDielectricEpsilonR &&
                iss.missing_or_ambiguous_input == "dielectric.epsilon_r") {
                saw_missing_er = true;
            }
            if (iss.kind == ElectricalIssueKind::MissingDielectricThickness &&
                iss.missing_or_ambiguous_input == "dielectric.thickness_um") {
                saw_missing_th = true;
            }
        }
        CHECK(saw_missing_er);
        CHECK(saw_missing_th);
    }

    // Remove entire stackup: geometry & reference gaps STILL preserved identically, MissingStackup reported!
    {
        KiCadPcb no_st_pcb = read_kicad_pcb(make_hand_routed_pair_pcb(
            /*include_stackup=*/false, false, false, /*include_ref_gap=*/true));
        RoutedPairView no_st_view = inspect_routed_diff_pair(no_st_pcb, intent);
        REQUIRE(no_st_view.geometry_complete);
        CHECK(no_st_view.leg_p.copper_length_um == Approx(25000.0));
        REQUIRE(no_st_view.leg_p.reference_gaps.size() == 1);
        CHECK(no_st_view.leg_p.reference_gaps[0].gap_length_um == Approx(4000.0));
        CHECK_FALSE(no_st_view.electrical_model_ready);
        bool saw_missing_stackup = false;
        for (const auto& iss : no_st_view.electrical_issues) {
            if (iss.kind == ElectricalIssueKind::MissingStackup) saw_missing_stackup = true;
        }
        CHECK(saw_missing_stackup);
    }
}

TEST_CASE("A native buried via obeys the blind and buried via rule", "[kicad_pcb][fab158]") {
    auto board = make_hand_routed_pair_pcb(true, true, true, false);
    const auto start = board.find("(via (at 28 10)");
    REQUIRE(start != std::string::npos);
    board.replace(start, board.find('\n', start) - start, R"(
        (via micro (at 28 10) (size 0.4) (drill 0.1) (layers "F.Cu" "In1.Cu") (net "DIFF_P"))
        (via buried (at 28 10) (size 0.5) (drill 0.2) (layers "In1.Cu" "In2.Cu") (net "DIFF_P"))
        (via micro (at 28 10) (size 0.4) (drill 0.1) (layers "In2.Cu" "B.Cu") (net "DIFF_P")))");
    DiffPairIntent intent;
    intent.name = "DIFF";
    intent.net_p = "DIFF_P";
    intent.net_n = "DIFF_N";
    KiCadDesignRules rules;
    rules.board_rules.allow_blind_buried_vias = false;
    const auto pcb = read_kicad_pcb(board);
    const auto view = inspect_routed_diff_pair(pcb, intent, &rules);
    REQUIRE(view.leg_p.vias.size() == 3);
    CHECK(view.leg_p.vias[0].transition_permitted);
    CHECK(view.leg_p.vias[1].via_type == "buried");
    CHECK_FALSE(view.leg_p.vias[1].transition_permitted);
    CHECK(view.leg_p.vias[2].transition_permitted);

    rules.board_rules.allow_blind_buried_vias = true;
    const auto allowed = inspect_routed_diff_pair(pcb, intent, &rules);
    REQUIRE(allowed.leg_p.vias.size() == 3);
    CHECK(allowed.leg_p.vias[1].transition_permitted);
}

TEST_CASE("Refusal of ambiguous or unsupported electrical models and floor violations on routed legs", "[kicad_pcb]") {
    DiffPairIntent intent;
    intent.name = "DIFF";
    intent.net_p = "DIFF_P";
    intent.net_n = "DIFF_N";

    // 1. Split reference plane (GND + VCC_3V3 on In1.Cu) -> SplitOrAmbiguousReference
    {
        KiCadPcb pcb = read_kicad_pcb(make_hand_routed_pair_pcb(
            true, true, true, false, /*split_ref_nets=*/true));
        RoutedPairView view = inspect_routed_diff_pair(pcb, intent);
        REQUIRE(view.geometry_complete);
        CHECK_FALSE(view.electrical_model_ready);
        bool saw_split = false;
        for (const auto& iss : view.electrical_issues) {
            if (iss.kind == ElectricalIssueKind::SplitOrAmbiguousReference) saw_split = true;
        }
        CHECK(saw_split);
    }

    // 2. Routed track width 0.15 mm below 0.20 mm board minimum -> rule_violations catches both legs
    {
        KiCadPcb pcb = read_kicad_pcb(make_hand_routed_pair_pcb(
            true, true, true, false, false, /*track_width_mm=*/0.15));
        KiCadDesignRules rules;
        rules.board_rules.min_track_width_um = 200.0;
        rules.board_rules.min_clearance_um = 150.0;
        RoutedPairView view = inspect_routed_diff_pair(pcb, intent, &rules);
        REQUIRE(view.geometry_complete);
        CHECK(view.rule_violations.size() == 4);  // 2 spans per leg * 2 legs
        CHECK_THAT(view.rule_violations[0], ContainsSubstring("150"));
        CHECK_THAT(view.rule_violations[0], ContainsSubstring("200"));
    }

    // 3. Disallowed via transition (permitted_transitions only allows F.Cu <-> In1.Cu blind)
    {
        KiCadPcb pcb = read_kicad_pcb(make_hand_routed_pair_pcb(true, true, true, false));
        DiffPairIntent restricted = intent;
        restricted.permitted_transitions.push_back({"F.Cu", "In1.Cu", "blind", 300.0, 150.0});
        RoutedPairView view = inspect_routed_diff_pair(pcb, restricted);
        REQUIRE(view.leg_p.vias.size() == 1);
        CHECK_FALSE(view.leg_p.vias[0].transition_permitted);
        CHECK_THAT(view.leg_p.vias[0].transition_note, ContainsSubstring("not in permitted_transitions"));
    }

    // 4. Heterogeneous multi-ply dielectric (Er 3.0 vs 4.8) -> UnsupportedStackupGeometry
    {
        const std::string raw =
            "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
            "\t(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n"
            "\t(setup (stackup\n"
            "\t\t(layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n"
            "\t\t(layer \"dielectric 1\" (type \"prepreg\")\n"
            "\t\t\t(thickness 0.10) (epsilon_r 3.0) addsublayer\n"
            "\t\t\t(thickness 0.10) (epsilon_r 4.8)\n"
            "\t\t)\n"
            "\t\t(layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n"
            "\t))\n"
            "\t(footprint \"T\" (layer \"F.Cu\") (at 0 0)\n"
            "\t\t(property \"Reference\" \"U1\")\n"
            "\t\t(pad \"1\" smd rect (at 0 0) (size 0.4 0.4) (layers \"F.Cu\") (net \"DIFF_P\"))\n"
            "\t\t(pad \"2\" smd rect (at 0 1) (size 0.4 0.4) (layers \"F.Cu\") (net \"DIFF_N\"))\n"
            "\t)\n"
            "\t(footprint \"T\" (layer \"F.Cu\") (at 10 0)\n"
            "\t\t(property \"Reference\" \"J1\")\n"
            "\t\t(pad \"1\" smd rect (at 0 0) (size 0.4 0.4) (layers \"F.Cu\") (net \"DIFF_P\"))\n"
            "\t\t(pad \"2\" smd rect (at 0 1) (size 0.4 0.4) (layers \"F.Cu\") (net \"DIFF_N\"))\n"
            "\t)\n"
            "\t(segment (start 0 0) (end 10 0) (width 0.2) (layer \"F.Cu\") (net \"DIFF_P\"))\n"
            "\t(segment (start 0 1) (end 10 1) (width 0.2) (layer \"F.Cu\") (net \"DIFF_N\"))\n"
            "\t(zone (net \"GND\") (layer \"B.Cu\")\n"
            "\t\t(filled_polygon (layer \"B.Cu\") (pts (xy -2 -2) (xy 12 -2) (xy 12 4) (xy -2 4)))\n"
            "\t)\n"
            ")\n";
        KiCadPcb pcb = read_kicad_pcb(raw);
        RoutedPairView view = inspect_routed_diff_pair(pcb, intent);
        REQUIRE(view.geometry_complete);
        CHECK_FALSE(view.electrical_model_ready);
        bool saw_unsup = false;
        for (const auto& iss : view.electrical_issues) {
            if (iss.kind == ElectricalIssueKind::UnsupportedStackupGeometry) saw_unsup = true;
        }
        CHECK(saw_unsup);
    }

    // 5. Malformed JSON rules & invalid DRU throw ParseError
    CHECK_THROWS_AS(parse_kicad_project_rules("{invalid"), ParseError);
    CHECK_THROWS_AS(parse_kicad_dru_rules("(rule \"unclosed\""), ParseError);
    CHECK_THROWS_AS(read_kicad_pcb("(not_a_pcb)"), ParseError);
}

TEST_CASE("JSON escapes, DRU units/expressions, and rule resolution edge cases", "[kicad_pcb]") {
    // JSON parser coverage: unicode escapes (1/2/3-byte UTF-8), control escapes, null, arrays, empty containers
    const std::string pro = R"JSON({
      "meta": {
        "note": "a\"b\\c\/d\be\ff\ng\rh\ti\u0041\u00e9\u20ac",
        "empty_arr": [],
        "empty_obj": {},
        "flag_t": true,
        "flag_f": false,
        "nothing": null,
        "exp_num": -1.5e-2
      },
      "board": {
        "design_settings": {
          "rules": {
            "min_track_width": 0.10,
            "min_clearance": 0.10,
            "min_via_diameter": 0.45,
            "min_via_drill": 0.20,
            "min_via_annular_width": 0.125,
            "min_microvia_diameter": 0.20,
            "min_microvia_drill": 0.10,
            "min_hole_clearance": 0.25,
            "min_hole_to_hole": 0.25,
            "min_copper_edge_clearance": 0.30,
            "allow_blind_buried_vias": false,
            "allow_microvias": false,
            "use_height_for_length_calcs": true
          },
          "diff_pair_dimensions": [
            {"width": 0.16, "gap": 0.17, "via_gap": 0.25}
          ]
        }
      },
      "net_settings": {
        "classes": [
          {"name": "Default", "priority": 2147483647, "clearance": 0.12, "track_width": 0.14},
          {"name": "HS", "priority": 1, "clearance": 0.13, "diff_pair_width": 0.15, "diff_pair_gap": 0.18, "tuning_profile": "lvds"}
        ],
        "netclass_patterns": [
          {"pattern": "LVDS_*", "netclass": "HS"}
        ]
      }
    })JSON";
    KiCadDesignRules rules = parse_kicad_project_rules(pro);
    CHECK(rules.board_rules.min_via_diameter_um.value() == Approx(450.0));
    CHECK(rules.board_rules.use_height_for_length_calcs.value() == true);
    CHECK(rules.net_classes_for_net("UNMATCHED") == std::vector<std::string>{"Default"});
    CHECK(rules.net_classes_for_net("LVDS_P") == std::vector<std::string>{"HS"});
    CHECK(rules.find_net_class("MISSING") == nullptr);

    // JSON malformed error branches
    CHECK_THROWS_AS(parse_kicad_project_rules(""), ParseError);
    CHECK_THROWS_AS(parse_kicad_project_rules("{} trailing"), ParseError);
    CHECK_THROWS_AS(parse_kicad_project_rules("{\"a\": \"\\x\"}"), ParseError);
    CHECK_THROWS_AS(parse_kicad_project_rules("{\"a\": \"\\u12\"}"), ParseError);
    CHECK_THROWS_AS(parse_kicad_project_rules("{\"a\": \"\\u123g\"}"), ParseError);
    CHECK_THROWS_AS(parse_kicad_project_rules("{\"a\": \"unterm"), ParseError);
    CHECK_THROWS_AS(parse_kicad_project_rules("{\"a\": \"unterm\\"), ParseError);
    CHECK_THROWS_AS(parse_kicad_project_rules("[1, 2"), ParseError);
    CHECK_THROWS_AS(parse_kicad_project_rules("[1 2]"), ParseError);
    CHECK_THROWS_AS(parse_kicad_project_rules("{1: 2}"), ParseError);
    CHECK_THROWS_AS(parse_kicad_project_rules("{\"a\" 2}"), ParseError);
    CHECK_THROWS_AS(parse_kicad_project_rules("{\"a\": 1 \"b\": 2}"), ParseError);
    CHECK_THROWS_AS(parse_kicad_project_rules("{\"a\": 1"), ParseError);
    CHECK_THROWS_AS(parse_kicad_project_rules("{\"a\": -}"), ParseError);

    // DRU length/time units, warnings, and condition evaluator (||, !, !=, A.Layer == B.Layer, opt, skew)
    const std::string dru = R"DRU(
      (version 1)
      (rule "units_and_ops"
        (condition "!(A.NetName == 'OTHER') && (A.Layer == 'F.Cu' || A.Layer == 'B.Cu') && A.Layer == B.Layer && A.Type == 'Track' && B.Type != 'Zone' && B.NetClass != 'PWR' && B.NetName != 'GND' && A.inDiffPair('LVDS*')")
        (constraint track_width (min 5mil) (opt 0.18mm) (max 1cm))
        (constraint diff_pair_gap (min 150um) (opt 8th) (max 0.02in))
        (constraint clearance (min 0.14) (max 10mm))
        (constraint skew (min 500fs) (opt 2ps) (max 0.01ns))
      )
      (rule "bad_val"
        (condition "A.NetName == 'LVDS_P'")
        (constraint track_width (min bogus_unit))
      )
      (rule "more_time"
        (constraint skew (min 1us) (opt 1ms) (max 1s))
      )
    )DRU";
    std::vector<std::string> dru_warnings;
    rules.custom_rules = parse_kicad_dru_rules(dru, &dru_warnings);
    REQUIRE(rules.custom_rules.size() == 3);
    CHECK(dru_warnings.size() == 1);
    CHECK_THAT(dru_warnings[0], ContainsSubstring("bogus_unit"));
    CHECK(rules.custom_rules[0].constraints[0].min_um.value() == Approx(127.0));   // 5 mil
    CHECK(rules.custom_rules[0].constraints[1].opt_um.value() == Approx(203.2));   // 8 th
    CHECK(rules.custom_rules[0].constraints[1].max_um.value() == Approx(508.0));   // 0.02 in
    CHECK(rules.custom_rules[0].constraints[2].min_um.value() == Approx(140.0));   // 0.14 bare mm
    CHECK(rules.custom_rules[0].constraints[3].min_ps.value() == Approx(0.5));     // 500 fs
    CHECK(rules.custom_rules[0].constraints[3].max_ps.value() == Approx(10.0));    // 0.01 ns

    KiCadPcb pcb = read_kicad_pcb(make_hand_routed_pair_pcb(true, true, true, false));
    DiffPairIntent intent;
    intent.name = "LVDS";
    intent.net_p = "LVDS_P";
    intent.net_n = "LVDS_N";
    // No preferred width/gap -> resolves from net class HS (150/180 um)
    ResolvedPairRules r1 = resolve_diff_pair_rules(pcb, intent, rules, "F.Cu");
    CHECK(r1.ok);
    CHECK(r1.effective_width_um == Approx(150.0));
    CHECK(r1.effective_gap_um == Approx(180.0));
    CHECK(r1.effective_clearance_um == Approx(140.0));

    // Requested > max: non-strict clamps; strict refuses
    DiffPairIntent clamped_intent = intent;
    clamped_intent.preferred_width_um = 300.0;
    clamped_intent.max_width_um = 220.0;
    ResolvedPairRules r_clamp = resolve_diff_pair_rules(pcb, clamped_intent, rules, "F.Cu");
    CHECK(r_clamp.ok);
    CHECK(r_clamp.effective_width_um == Approx(220.0));
    clamped_intent.strict_preference = true;
    ResolvedPairRules r_strict = resolve_diff_pair_rules(pcb, clamped_intent, rules, "F.Cu");
    CHECK_FALSE(r_strict.ok);

    // Zero / unspecified width rule -> conflict
    KiCadDesignRules empty_rules;
    ResolvedPairRules r_zero = resolve_diff_pair_rules(pcb, intent, empty_rules);
    CHECK_FALSE(r_zero.ok);

    // Net class fallback -> diff_pair_dimensions fallback when no net class matches
    KiCadDesignRules dim_only;
    dim_only.diff_pair_dimensions.push_back({165.0, 175.0, 250.0});
    ResolvedPairRules r_dim = resolve_diff_pair_rules(pcb, intent, dim_only);
    CHECK(r_dim.ok);
    CHECK(r_dim.effective_width_um == Approx(165.0));
    CHECK(r_dim.effective_gap_um == Approx(175.0));

    // Layer constraints opt_width / opt_gap / partial layer scope
    KiCadDesignRules lc_rules;
    KiCadLayerConstraint lc;
    lc.name = "outer_opt";
    lc.layer_pattern = "outer";
    lc.net_class_pattern = "Default";
    lc.opt_width_um = 190.0;
    lc.opt_gap_um = 210.0;
    lc.min_clearance_um = 120.0;
    lc.min_gap_um = 150.0;
    lc.max_gap_um = 300.0;
    lc_rules.net_classes.emplace_back().name = "Default";
    lc_rules.layer_constraints.push_back(lc);
    ResolvedPairRules r_lc_f = resolve_diff_pair_rules(pcb, intent, lc_rules, "F.Cu");
    CHECK(r_lc_f.ok);
    CHECK(r_lc_f.effective_width_um == Approx(190.0));
    CHECK(r_lc_f.effective_gap_um == Approx(210.0));
    // Board-wide hits Partial scope note
    ResolvedPairRules r_lc_all = resolve_diff_pair_rules(pcb, intent, lc_rules);
    CHECK_FALSE(r_lc_all.notes.empty());
}

TEST_CASE("Discovery, endpoint errors, property decode errors, file I/O, stripline and electrical refusals", "[kicad_pcb]") {
    // 1. Pair naming conventions (+ / -, _p / _n, DP / DM, P / N) and rotated pads (0/90/180/270/45 deg)
    const std::string raw =
        "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
        "\t(layers (0 \"F.Cu\" signal) (4 \"In1.Cu\" signal) (6 \"In2.Cu\" power) (2 \"B.Cu\" signal))\n"
        "\t(setup (stackup\n"
        "\t\t(layer \"F.Cu\" (type \"copper\") (thickness 0.035))\n"
        "\t\t(layer \"dielectric 1\" (type \"prepreg\") (thickness 0.12) (epsilon_r 4.2))\n"
        "\t\t(layer \"In1.Cu\" (type \"copper\") (thickness 0.0175))\n"
        "\t\t(layer \"dielectric 2\" (type \"core\") (thickness 0.20) (epsilon_r 4.2))\n"
        "\t\t(layer \"In2.Cu\" (type \"copper\") (thickness 0.0175))\n"
        "\t\t(layer \"dielectric 3\" (type \"prepreg\") (thickness 0.12) (epsilon_r 4.2))\n"
        "\t\t(layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n"
        "\t))\n"
        "\t(footprint \"T\" (layer \"F.Cu\") (at 0 0 180)\n"
        "\t\t(property \"Reference\" \"U1\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0 45) (size 0.5 0.5) (layers \"F.Cu\") (net \"USB+\"))\n"
        "\t\t(pad \"2\" smd oval (at 0 1 270) (size 0.5 0.5) (layers \"F.Cu\") (net \"USB-\"))\n"
        "\t\t(pad \"3\" smd rect (at 0 2) (size 0.5 0.5) (layers \"In1.Cu\") (net \"SL_P\"))\n"
        "\t\t(pad \"4\" smd rect (at 0 3) (size 0.5 0.5) (layers \"In1.Cu\") (net \"SL_N\"))\n"
        "\t\t(pad \"5\" smd rect (at 0 4) (size 0.5 0.5) (layers \"F.Cu\") (net \"THREE_P\"))\n"
        "\t\t(pad \"6\" smd rect (at 0 5) (size 0.5 0.5) (layers \"F.Cu\") (net \"THREE_P\"))\n"
        "\t\t(pad \"7\" smd rect (at 0 6) (size 0.5 0.5) (layers \"F.Cu\") (net \"THREE_P\"))\n"
        "\t)\n"
        "\t(footprint \"T\" (layer \"F.Cu\") (at 20 0 270)\n"
        "\t\t(property \"Reference\" \"J1\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net \"USB-\"))\n"
        "\t\t(pad \"2\" smd rect (at 0 1) (size 0.5 0.5) (layers \"F.Cu\") (net \"USB+\"))\n"
        "\t\t(pad \"3\" smd rect (at 0 2) (size 0.5 0.5) (layers \"In1.Cu\") (net \"SL_P\"))\n"
        "\t\t(pad \"4\" smd rect (at 0 3) (size 0.5 0.5) (layers \"In1.Cu\") (net \"SL_N\"))\n"
        "\t)\n"
        "\t(segment (start 0 -2) (end 18 0) (width 0.15) (layer \"In1.Cu\") (net \"SL_P\"))\n"
        "\t(segment (start 0 -3) (end 17 0) (width 0.15) (layer \"In1.Cu\") (net \"SL_N\"))\n"
        "\t(zone (net \"GND\") (layer \"F.Cu\") (filled_polygon (layer \"F.Cu\") (pts (xy -5 -8) (xy 25 -8) (xy 25 8) (xy -5 8))))\n"
        "\t(zone (net \"GND\") (layer \"In2.Cu\") (filled_polygon (layer \"In2.Cu\") (pts (xy -5 -8) (xy 25 -8) (xy 25 8) (xy -5 8))))\n"
        "\t(property \"hyperroute.diff_pair.BAD\" \"(not_hr_diff_pair)\")\n"
        "\t(property \"hyperroute.diff_pair.BROKEN\" \"(unclosed\")\n"
        "\t(property \"other.key\" \"hello\")\n"
        ")\n";
    KiCadPcb pcb = read_kicad_pcb(raw);
    auto pairs = discover_diff_pairs_by_name(pcb);
    REQUIRE(pairs.size() == 2);
    CHECK(pairs[0].name == "SL");
    CHECK(pairs[1].name == "USB");
    CHECK(pairs[1].naming_convention == "+/-");
    CHECK(pairs[1].source_p->footprint_ref == "U1");
    CHECK(pairs[1].source_n->footprint_ref == "U1");

    // Pad shape coverage (square oval -> Circle, 45 deg rect -> Polygon)
    CHECK(pcb.find_pad("U1", "1")->copper_shape_world().kind == Shape::Kind::Polygon);
    CHECK(pcb.find_pad("U1", "2")->copper_shape_world().kind == Shape::Kind::Circle);

    // Stripline topology on inner layer In1.Cu between F.Cu and In2.Cu planes!
    DiffPairIntent sl_intent;
    sl_intent.name = "SL";
    sl_intent.net_p = "SL_P";
    sl_intent.net_n = "SL_N";
    RoutedPairView sl_view = inspect_routed_diff_pair(pcb, sl_intent);
    REQUIRE(sl_view.geometry_complete);
    REQUIRE(sl_view.leg_p.spans.size() == 1);
    CHECK(sl_view.leg_p.spans[0].topology == "stripline");
    CHECK(sl_view.electrical_model_ready);

    // Non-adjacent declared reference layer & single-ref stripline refusals
    DiffPairIntent bad_ref = sl_intent;
    bad_ref.reference_layers = {"B.Cu"};
    RoutedPairView bad_ref_view = inspect_routed_diff_pair(pcb, bad_ref);
    CHECK_FALSE(bad_ref_view.electrical_model_ready);
    bool saw_unsup = false;
    for (const auto& iss : bad_ref_view.electrical_issues) {
        if (iss.kind == ElectricalIssueKind::UnsupportedStackupGeometry) saw_unsup = true;
    }
    CHECK(saw_unsup);

    // Missing copper on unrouted USB pair
    DiffPairIntent usb_intent;
    usb_intent.name = "USB";
    usb_intent.net_p = "USB+";
    usb_intent.net_n = "USB-";
    RoutedPairView usb_view = inspect_routed_diff_pair(pcb, usb_intent);
    CHECK_FALSE(usb_view.geometry_complete);
    CHECK_FALSE(usb_view.electrical_model_ready);
    CHECK_FALSE(usb_view.refusal_reasons.empty());

    // Endpoint resolution edge cases (missing net, 3-pad net, one-sided 2-pad net, bad pad ref)
    {
        DiffPairIntent ep_test;
        ep_test.net_p = "NO_SUCH_NET";
        ep_test.net_n = "THREE_P";
        std::vector<std::string> errs;
        CHECK_FALSE(resolve_pair_endpoints(pcb, ep_test, &errs));
        CHECK(errs.size() == 2);
    }
    {
        DiffPairIntent one_side;
        one_side.net_p = "USB+";
        one_side.net_n = "USB-";
        one_side.source_p = DiffPairEndpoint{"U1", "1", "", {}, {}, std::nullopt, std::nullopt};
        one_side.load_n = DiffPairEndpoint{"J1", "1", "", {}, {}, std::nullopt, std::nullopt};
        CHECK(resolve_pair_endpoints(pcb, one_side));
        REQUIRE(one_side.load_p.has_value());
        CHECK(one_side.load_p->footprint_ref == "J1");
        REQUIRE(one_side.source_n.has_value());
        CHECK(one_side.source_n->footprint_ref == "U1");
    }
    {
        DiffPairIntent bad_ep;
        bad_ep.net_p = "USB+";
        bad_ep.net_n = "THREE_P";
        bad_ep.source_p = DiffPairEndpoint{"U1", "99", "", {}, {}, std::nullopt, std::nullopt};
        bad_ep.source_n = DiffPairEndpoint{"U1", "5", "", {}, {}, std::nullopt, std::nullopt};
        std::vector<std::string> errs;
        CHECK_FALSE(resolve_pair_endpoints(pcb, bad_ep, &errs));
        CHECK(errs.size() >= 2);
    }

    // Corrupt property decoding warnings
    std::vector<std::string> prop_warns;
    auto intents = read_pair_intents_from_pcb(pcb, &prop_warns);
    CHECK(intents.empty());
    CHECK(prop_warns.size() == 2);
    KiCadBoardProperty non_hr{"other.key", "x", 0, 0, 0};
    CHECK_FALSE(decode_pair_intent_property(non_hr).has_value());

    // write_kicad_pcb_file + inspect_routed_diff_pair_file with companion .kicad_pro and .kicad_dru +
    // blind/micro via serialization + duplicate upsert_properties deduplication + replace_top_level_raw
    static std::atomic<std::uint64_t> kicad_pcb_io_seq{0};
    const auto tmp_dir = std::filesystem::temp_directory_path() /
        ("hr_test_kicad_pcb_io_" + std::to_string(std::random_device{}()) + "_" +
         std::to_string(kicad_pcb_io_seq.fetch_add(1, std::memory_order_relaxed)));
    std::filesystem::create_directories(tmp_dir);
    const std::string p_path = (tmp_dir / "board.kicad_pcb").string();
    const std::string pro_path = (tmp_dir / "board.kicad_pro").string();
    const std::string dru_path = (tmp_dir / "board.kicad_dru").string();
    {
        KiCadEditSet ed;
        KiCadVia bv;
        bv.position_um = {5000.0, 5000.0};
        bv.size_um = 400.0;
        bv.drill_um = 200.0;
        bv.via_type = "blind";
        bv.start_layer = "F.Cu";
        bv.end_layer = "In1.Cu";
        bv.net_name = "SL_P";
        ed.add_vias.push_back(bv);
        ed.upsert_properties.push_back({"other.key", "first", 0, 0, 0});
        ed.upsert_properties.push_back({"other.key", "second", 0, 0, 0});
        ed.append_raw_elements.push_back("\t(property \"extra\" \"v\")");
        write_kicad_pcb_file(p_path, pcb, ed);
    }
    {
        std::ofstream os(pro_path, std::ios::binary);
        os << R"({"board":{"design_settings":{"rules":{"min_track_width":0.20,"allow_blind_buried_vias":false,"allow_microvias":false}}}})";
    }
    {
        std::ofstream os(dru_path, std::ios::binary);
        os << "(version 1)\n(rule \"min_w\" (constraint track_width (min 0.20mm)))\n";
    }
    KiCadPcb reread = read_kicad_pcb_file(p_path);
    CHECK(reread.vias.size() == 1);
    CHECK(reread.vias[0].via_type == "blind");
    int other_key_count = 0;
    std::string other_key_val;
    for (const auto& pr : reread.properties) {
        if (pr.key == "other.key") {
            ++other_key_count;
            other_key_val = pr.value;
        }
    }
    CHECK(other_key_count == 1);
    CHECK(other_key_val == "second");

    // Companion rule loading catches 0.15 mm SL tracks against 0.20 mm floor
    RoutedPairView comp_view = inspect_routed_diff_pair_file(p_path, sl_intent, true);
    CHECK(comp_view.geometry_complete);
    CHECK(comp_view.rule_violations.size() == 2);

    std::filesystem::remove_all(tmp_dir);

    // Invalid dielectric values (thickness <= 0, epsilon_r < 1), missing reference copper, zero track width, 1-layer board
    const std::string bad_elec_raw =
        "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
        "\t(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n"
        "\t(setup (stackup\n"
        "\t\t(layer \"F.Cu\" (type \"copper\"))\n"
        "\t\t(layer \"dielectric 1\" (type \"core\") (thickness 0) (epsilon_r 0.5))\n"
        "\t\t(layer \"B.Cu\" (type \"copper\") (thickness 0.035))\n"
        "\t))\n"
        "\t(footprint \"T\" (layer \"F.Cu\") (at 0 0) (property \"Reference\" \"U1\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.4 0.4) (layers \"F.Cu\") (net \"A_P\"))\n"
        "\t\t(pad \"2\" smd rect (at 0 1) (size 0.4 0.4) (layers \"F.Cu\") (net \"A_N\"))\n"
        "\t)\n"
        "\t(footprint \"T\" (layer \"F.Cu\") (at 10 0) (property \"Reference\" \"J1\")\n"
        "\t\t(pad \"1\" smd rect (at 0 0) (size 0.4 0.4) (layers \"F.Cu\") (net \"A_P\"))\n"
        "\t\t(pad \"2\" smd rect (at 0 1) (size 0.4 0.4) (layers \"F.Cu\") (net \"A_N\"))\n"
        "\t)\n"
        "\t(segment (start 0 0) (end 10 0) (width 0) (layer \"F.Cu\") (net \"A_P\"))\n"
        "\t(segment (start 0 1) (end 10 1) (width 0.2) (layer \"F.Cu\") (net \"A_N\"))\n"
        ")\n";
    KiCadPcb bad_elec = read_kicad_pcb(bad_elec_raw);
    DiffPairIntent a_intent;
    a_intent.name = "A";
    a_intent.net_p = "A_P";
    a_intent.net_n = "A_N";
    RoutedPairView bad_v = inspect_routed_diff_pair(bad_elec, a_intent);
    REQUIRE(bad_v.geometry_complete);
    CHECK_FALSE(bad_v.electrical_model_ready);
    bool saw_zero_w = false, saw_no_cu_th = false, saw_no_ref_cu = false, saw_inv_die = false;
    for (const auto& iss : bad_v.electrical_issues) {
        if (iss.kind == ElectricalIssueKind::MissingTrackWidth) saw_zero_w = true;
        if (iss.kind == ElectricalIssueKind::MissingCopperThickness) saw_no_cu_th = true;
        if (iss.kind == ElectricalIssueKind::MissingReferenceCopper) saw_no_ref_cu = true;
        if (iss.kind == ElectricalIssueKind::InvalidDielectricValue) saw_inv_die = true;
    }
    CHECK(saw_zero_w);
    CHECK(saw_no_cu_th);
    CHECK(saw_no_ref_cu);
    CHECK(saw_inv_die);
}

TEST_CASE("All 21 KRT corpus boards and installed KiCad demos round-trip losslessly across KiCad 6-10 schemas",
          "[kicad_pcb]") {
    namespace fs = std::filesystem;

    auto verify_board = [](const std::string& path) {
        INFO("board: " << path);
        const std::string raw = read_file(path);
        REQUIRE_FALSE(raw.empty());

        auto input = read_kicad_input(raw, path);
        REQUIRE(eligibility(input.board.input.value(), InputOperation::Inspect).allowed());
        CHECK_FALSE(eligibility(input.board.input.value(), InputOperation::Route).allowed());
        KiCadPcb pcb = std::move(std::get<KiCadPcb>(input.records));
        CHECK(pcb.format_version >= 20210000);
        CHECK(pcb.copper_layer_names().size() >= 2);
        CHECK_FALSE(pcb.footprints.empty());
        std::size_t total_pads = 0;
        std::size_t net_pads = 0;
        for (const auto& fp : pcb.footprints) {
            CHECK(std::isfinite(fp.position_um.x));
            CHECK(std::isfinite(fp.position_um.y));
            for (const auto& pad : fp.pads) {
                ++total_pads;
                if (!pad.net_name.empty()) ++net_pads;
                CHECK(std::isfinite(pad.position_um.x));
                CHECK(std::isfinite(pad.position_um.y));
            }
        }
        CHECK(total_pads > 0);
        CHECK(net_pads > 0);
        CHECK(pcb.serialize() == raw);
        CHECK(pcb.write_with_edits({}) == raw);

        // Synthetic harmless segment add -> re-parse -> remove restores exact original bytes!
        const std::string layer = pcb.copper_layer_names().front();
        std::string target_net;
        int target_net_id = 0;
        for (const auto& n : pcb.nets) {
            if (!n.name.empty()) {
                target_net = n.name;
                target_net_id = n.id;
                break;
            }
        }
        KiCadEditSet add_edits;
        KiCadSegment synth;
        synth.start_um = {-1000000.0, -1000000.0};
        synth.end_um = {-999000.0, -1000000.0};
        synth.width_um = 200.0;
        synth.layer = layer;
        synth.net_name = target_net;
        synth.net_id = pcb.uses_named_nets ? -1 : target_net_id;
        synth.uuid = "00000000-0000-4000-8000-000000006565";
        add_edits.add_segments.push_back(synth);

        const std::string with_synth = pcb.write_with_edits(add_edits);
        CHECK(with_synth != raw);
        KiCadPcb reparsed = read_kicad_pcb(with_synth);
        REQUIRE(reparsed.segments.size() == pcb.segments.size() + 1);
        const KiCadSegment* found_synth = nullptr;
        for (const auto& seg : reparsed.segments) {
            if (seg.uuid == synth.uuid) {
                found_synth = &seg;
                break;
            }
        }
        REQUIRE(found_synth != nullptr);
        CHECK(found_synth->layer == layer);
        CHECK(found_synth->net_name == target_net);

        KiCadEditSet rem_edits;
        rem_edits.remove_top_level_indices.push_back(found_synth->top_level_index);
        const std::string restored = reparsed.write_with_edits(rem_edits);
        CHECK(restored == raw);

        // Companion .kicad_pro / .kicad_dru (when present) must parse cleanly.
        KiCadDesignRules rules = load_kicad_design_rules(path);
        (void)rules;
        return pcb;
    };

    // 1. All 21 KRT corpus boards (always present in the repository).
    const fs::path krt_dir = repo_path("bench/corpus/krt");
    std::vector<std::string> krt_files;
    for (const auto& entry : fs::directory_iterator(krt_dir)) {
        if (entry.is_regular_file() && entry.path().extension() == ".kicad_pcb") {
            krt_files.push_back(entry.path().string());
        }
    }
    std::sort(krt_files.begin(), krt_files.end());
    REQUIRE(krt_files.size() == 21);

    int saw_2021 = 0, saw_2024 = 0, saw_2026 = 0;
    for (const auto& path : krt_files) {
        KiCadPcb pcb = verify_board(path);
        if (pcb.format_version == 20211014) ++saw_2021;
        else if (pcb.format_version == 20241229) ++saw_2024;
        else if (pcb.format_version == 20260206) ++saw_2026;

        const std::string stem = fs::path(path).stem().string();
        if (stem == "fb_t2q_human") {
            // KiCad 6 bare `locked` token parsed on pads/segments/vias/footprints
            int locked_total = 0;
            for (const auto& fp : pcb.footprints) {
                locked_total += fp.locked ? 1 : 0;
                for (const auto& p : fp.pads) locked_total += p.locked ? 1 : 0;
            }
            for (const auto& s : pcb.segments) locked_total += s.locked ? 1 : 0;
            for (const auto& v : pcb.vias) locked_total += v.locked ? 1 : 0;
            CHECK(locked_total > 0);
            CHECK_FALSE(pcb.uses_named_nets);
        } else if (stem == "glasgow_revC") {
            // KiCad 10 `(locked yes)`, rule area keepout, and physically overlapping J1 USB-C pads
            int locked_total = 0;
            for (const auto& fp : pcb.footprints) locked_total += fp.locked ? 1 : 0;
            for (const auto& s : pcb.segments) locked_total += s.locked ? 1 : 0;
            for (const auto& v : pcb.vias) locked_total += v.locked ? 1 : 0;
            CHECK(locked_total > 0);
            bool has_keepout = false;
            for (const auto& z : pcb.zones) has_keepout = has_keepout || z.is_keepout;
            CHECK(has_keepout);
            const auto* a4 = pcb.find_pad("J1", "A4");
            const auto* b9 = pcb.find_pad("J1", "B9");
            const auto* a9 = pcb.find_pad("J1", "A9");
            const auto* b4 = pcb.find_pad("J1", "B4");
            REQUIRE(a4 != nullptr);
            REQUIRE(b9 != nullptr);
            REQUIRE(a9 != nullptr);
            REQUIRE(b4 != nullptr);
            CHECK(a4->net_name == b9->net_name);
            CHECK(norm(a4->position_um - b9->position_um) < 1.0);
            CHECK(a9->net_name == b4->net_name);
            CHECK(norm(a9->position_um - b4->position_um) < 1.0);
        } else if (stem == "haasoscope_pro_max_test") {
            CHECK(pcb.copper_layer_names().size() == 10);
            CHECK(pcb.stackup.has_stackup);
        } else if (stem == "ulx3s") {
            CHECK(pcb.copper_layer_names().size() == 4);
            CHECK(pcb.stackup.has_stackup);
            bool has_keepout = false;
            for (const auto& z : pcb.zones) has_keepout = has_keepout || z.is_keepout;
            CHECK(has_keepout);
        }
    }
    CHECK(saw_2021 == 1);
    CHECK(saw_2024 == 3);
    CHECK(saw_2026 == 17);

    // 2. All 8 KiCad demos when installed on this machine (Linux / Windows / macOS).
    const char* demo_roots[] = {
        "/usr/share/kicad/demos",
        "/usr/local/share/kicad/demos",
        "C:/Program Files/KiCad/10.0/share/kicad/demos",
        "/Applications/KiCad/KiCad.app/Contents/SharedSupport/demos",
    };
    const char* demo_rels[] = {
        "ecc83/ecc83-pp.kicad_pcb",
        "interf_u/interf_u.kicad_pcb",
        "pic_programmer/pic_programmer.kicad_pcb",
        "stickhub/StickHub.kicad_pcb",
        "multichannel/multichannel_mixer-unrouted.kicad_pcb",
        "complex_hierarchy/complex_hierarchy.kicad_pcb",
        "kit-dev-coldfire-xilinx_5213/kit-dev-coldfire-xilinx_5213.kicad_pcb",
        "video/video.kicad_pcb",
    };
    for (const char* root : demo_roots) {
        if (!fs::is_directory(root)) continue;
        int checked_demos = 0;
        for (const char* rel : demo_rels) {
            const fs::path p = fs::path(root) / rel;
            if (!fs::is_regular_file(p)) continue;
            KiCadPcb pcb = verify_board(p.string());
            if (std::string(rel).find("multichannel_mixer-unrouted") != std::string::npos) {
                // multichannel declares User.1..User.9 with raw type `signal`; they must stay non-copper.
                CHECK(pcb.copper_layer_names() == std::vector<std::string>{"F.Cu", "B.Cu"});
                CHECK(pcb.is_outer_copper_layer("F.Cu"));
                CHECK(pcb.is_outer_copper_layer("B.Cu"));
            }
            ++checked_demos;
        }
        CHECK(checked_demos == 8);
        break;
    }
}

TEST_CASE("KiCad 6 bare locked pad and User.* layers with signal type parse accurately", "[kicad_pcb]") {
    const std::string raw =
        "(kicad_pcb (version 20241030) (generator \"pcbnew\")\n"
        "\t(layers\n"
        "\t\t(0 \"F.Cu\" signal \"top_copper\")\n"
        "\t\t(2 \"B.Cu\" signal \"bottom_copper\")\n"
        "\t\t(39 \"User.1\" signal)\n"
        "\t\t(41 \"User.2\" signal)\n"
        "\t)\n"
        "\t(net 0 \"\")\n"
        "\t(net 1 \"SIG\")\n"
        "\t(footprint \"T\" (layer \"F.Cu\") (at 5 5)\n"
        "\t\t(property \"Reference\" \"U1\")\n"
        "\t\t(pad \"1\" smd circle locked (at 0 0) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"SIG\"))\n"
        "\t\t(pad \"2\" smd circle (locked yes) (at 1 0) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"SIG\"))\n"
        "\t\t(pad \"3\" smd circle (locked no) (at 2 0) (size 0.5 0.5) (layers \"F.Cu\") (net 1 \"SIG\"))\n"
        "\t)\n"
        ")\n";
    KiCadPcb pcb = read_kicad_pcb(raw);
    CHECK(pcb.serialize() == raw);
    CHECK(pcb.copper_layer_names() == std::vector<std::string>{"F.Cu", "B.Cu"});
    CHECK(pcb.is_outer_copper_layer("F.Cu"));
    CHECK(pcb.is_outer_copper_layer("B.Cu"));
    const auto* u1_layer = pcb.find_layer("User.1");
    REQUIRE(u1_layer != nullptr);
    CHECK_FALSE(u1_layer->is_copper);
    CHECK(u1_layer->kind == KiCadLayerKind::User);
    REQUIRE(pcb.find_pad("U1", "1") != nullptr);
    REQUIRE(pcb.find_pad("U1", "2") != nullptr);
    REQUIRE(pcb.find_pad("U1", "3") != nullptr);
    CHECK(pcb.find_pad("U1", "1")->locked);
    CHECK(pcb.find_pad("U1", "2")->locked);
    CHECK_FALSE(pcb.find_pad("U1", "3")->locked);
}

TEST_CASE("Production C++ read_kicad_pcb matches read_dsn pad positions and nets", "[kicad_pcb]") {
    const std::string pcb_text =
        "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
        "\t(layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n"
        "\t(footprint \"Lib:U\" (layer \"F.Cu\") (at 10 20 90)\n"
        "\t\t(property \"Reference\" \"U1\")\n"
        "\t\t(pad \"1\" smd rect (at 2 1 90) (size 0.8 0.5) (layers \"F.Cu\") (net \"SIG_A\"))\n"
        "\t\t(pad \"2\" smd rect (at -2 1 90) (size 0.8 0.5) (layers \"F.Cu\") (net \"GND\"))\n"
        "\t)\n"
        "\t(footprint \"Lib:J\" (layer \"B.Cu\") (at 30 15 180)\n"
        "\t\t(property \"Reference\" \"J1\")\n"
        "\t\t(pad \"1\" smd rect (at 1.5 -0.5 180) (size 0.8 0.5) (layers \"B.Cu\") (net \"SIG_A\"))\n"
        "\t\t(pad \"2\" smd rect (at -1.5 -0.5 180) (size 0.8 0.5) (layers \"B.Cu\") (net \"GND\"))\n"
        "\t)\n"
        ")\n";
    // Equivalent KiCad Specctra DSN (Y-up; back-side placement mirrors X in DSN image coordinates).
    const std::string dsn_text =
        "(pcb \"cross.dsn\"\n"
        "  (parser (string_quote \"))\n"
        "  (resolution um 10)\n"
        "  (unit um)\n"
        "  (structure (layer F.Cu (type signal)) (layer B.Cu (type signal)) (rule (width 200) (clearance 150)))\n"
        "  (placement\n"
        "    (component \"Lib:U\" (place U1 10000 -20000 front 90))\n"
        "    (component \"Lib:J\" (place J1 30000 -15000 back 180))\n"
        "  )\n"
        "  (library\n"
        "    (image \"Lib:U\" (pin \"P1\" 1 2000 -1000) (pin \"P1\" 2 -2000 -1000))\n"
        "    (image \"Lib:J\" (pin \"P1\" 1 -1500 500) (pin \"P1\" 2 1500 500))\n"
        "    (padstack \"P1\" (shape (rect F.Cu -400 -250 400 250)))\n"
        "  )\n"
        "  (network (net \"SIG_A\" (pins U1-1 J1-1)) (net \"GND\" (pins U1-2 J1-2)))\n"
        ")\n";

    KiCadPcb pcb = read_kicad_pcb(pcb_text);
    Board dsn_board = read_dsn(dsn_text);
    REQUIRE(dsn_board.pads.size() == 4);
    for (const auto& dpad : dsn_board.pads) {
        const auto* kpad = pcb.find_pad(dpad.ref, dpad.pin);
        REQUIRE(kpad != nullptr);
        CHECK(kpad->position_um.x == Approx(dpad.pos.x).margin(0.5));
        CHECK(kpad->position_um.y == Approx(-dpad.pos.y).margin(0.5));
        REQUIRE(dpad.net >= 0);
        CHECK(kpad->net_name == dsn_board.nets[static_cast<std::size_t>(dpad.net)].name);
    }
}

TEST_CASE("KiCadPcb pad named \"locked\" is not treated as a bare locked flag", "[kicad_pcb]") {
    const std::string pcb_text =
        "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
        "  (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n"
        "  (footprint \"Lib:Test\" (layer \"F.Cu\") (at 0 0)\n"
        "    (property \"Reference\" \"U1\")\n"
        "    (pad \"locked\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\") (net \"N1\"))\n"
        "    (pad \"locked\" smd rect (locked no) (at 2 0) (size 1 1) (layers \"F.Cu\") (net \"N2\"))\n"
        "    (pad \"locked\" smd rect (locked yes) (at 4 0) (size 1 1) (layers \"F.Cu\") (net \"N3\"))\n"
        "    (pad \"1\" smd rect locked (at 6 0) (size 1 1) (layers \"F.Cu\") (net \"N4\"))\n"
        "  )\n"
        ")\n";
    KiCadPcb pcb = read_kicad_pcb(pcb_text);
    REQUIRE(pcb.footprints.size() == 1);
    REQUIRE(pcb.footprints[0].pads.size() == 4);
    CHECK(pcb.footprints[0].pads[0].pad_number == "locked");
    CHECK_FALSE(pcb.footprints[0].pads[0].locked);
    CHECK(pcb.footprints[0].pads[1].pad_number == "locked");
    CHECK_FALSE(pcb.footprints[0].pads[1].locked);
    CHECK(pcb.footprints[0].pads[2].pad_number == "locked");
    CHECK(pcb.footprints[0].pads[2].locked);
    CHECK(pcb.footprints[0].pads[3].pad_number == "1");
    CHECK(pcb.footprints[0].pads[3].locked);
}

TEST_CASE("KiCadPcb pad drill offset shifts world copper shape centre", "[kicad_pcb]") {
    const std::string pcb_text =
        "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
        "  (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n"
        "  (footprint \"Lib:U\" (layer \"F.Cu\") (at 10 20)\n"
        "    (property \"Reference\" \"U101\")\n"
        "    (pad \"3\" thru_hole rect (at 0 0 90) (size 1.1 1.8) (drill 0.75 (offset 0 0.4)) (layers \"*.Cu\") (net \"+12V\"))\n"
        "  )\n"
        ")\n";
    KiCadPcb pcb = read_kicad_pcb(pcb_text);
    REQUIRE(pcb.footprints.size() == 1);
    REQUIRE(pcb.footprints[0].pads.size() == 1);
    const auto& p = pcb.footprints[0].pads[0];
    CHECK(p.drill_offset_um.x == Approx(0.0).margin(0.1));
    CHECK(p.drill_offset_um.y == Approx(400.0).margin(0.1));
    const Box cb = p.copper_shape_world().bbox();
    // At pad rot 90 deg, local (0, 400) shifts world copper centre by (+400, 0) from (10000, 20000).
    CHECK(0.5 * (cb.x0 + cb.x1) == Approx(10400.0).margin(0.5));
    CHECK(0.5 * (cb.y0 + cb.y1) == Approx(20000.0).margin(0.5));
    CHECK((cb.x1 - cb.x0) == Approx(1800.0).margin(0.5));
    CHECK((cb.y1 - cb.y0) == Approx(1100.0).margin(0.5));
}

TEST_CASE("Production C++ read_kicad_pcb/write_with_edits JSON cross-check helper", "[.kicad_pcb_dump]") {
    const std::string in_path = get_env_string("KR_DUMP_PCB_IN");
    const std::string out_path = get_env_string("KR_DUMP_PCB_OUT");
    REQUIRE_FALSE(in_path.empty());
    REQUIRE_FALSE(out_path.empty());

    const std::string raw = read_file(in_path);
    KiCadPcb pcb = read_kicad_pcb(raw);
    const bool zero_ok = (pcb.serialize() == raw) && (pcb.write_with_edits({}) == raw);

    // Synthetic add + remove round-trip through production C++ write_with_edits()
    const std::string layer = pcb.copper_layer_names().empty() ? "F.Cu" : pcb.copper_layer_names().front();
    std::string target_net;
    int target_net_id = 0;
    for (const auto& n : pcb.nets) {
        if (!n.name.empty()) {
            target_net = n.name;
            target_net_id = n.id;
            break;
        }
    }
    KiCadEditSet add_ed;
    KiCadSegment seg;
    seg.start_um = {-1000000.0, -1000000.0};
    seg.end_um = {-999000.0, -1000000.0};
    seg.width_um = 200.0;
    seg.layer = layer;
    seg.net_name = target_net;
    seg.net_id = pcb.uses_named_nets ? -1 : target_net_id;
    seg.uuid = "00000000-0000-4000-8000-000000006565";
    add_ed.add_segments.push_back(seg);
    const std::string with_synth = pcb.write_with_edits(add_ed);
    KiCadPcb reparsed = read_kicad_pcb(with_synth);
    bool add_remove_ok = false;
    for (const auto& s : reparsed.segments) {
        if (s.uuid == seg.uuid) {
            KiCadEditSet rem_ed;
            rem_ed.remove_top_level_indices.push_back(s.top_level_index);
            add_remove_ok = (reparsed.write_with_edits(rem_ed) == raw);
            break;
        }
    }

    std::ostringstream os;
    os << std::fixed << std::setprecision(3);
    os << "{\n";
    os << "  \"format_version\": " << pcb.format_version << ",\n";
    os << "  \"uses_named_nets\": " << (pcb.uses_named_nets ? "true" : "false") << ",\n";
    os << "  \"zero_edit_byte_identical\": " << (zero_ok ? "true" : "false") << ",\n";
    os << "  \"add_remove_byte_identical\": " << (add_remove_ok ? "true" : "false") << ",\n";
    os << "  \"copper_layers\": [";
    const auto cu = pcb.copper_layer_names();
    for (std::size_t i = 0; i < cu.size(); ++i) {
        if (i > 0) os << ", ";
        os << escape_json_str(cu[i]);
    }
    os << "],\n";
    os << "  \"supported_features\": {\"routed_arcs\": true, \"custom_pad_primitives\": false},\n";
    os << "  \"counts\": {\"footprints\": " << pcb.footprints.size()
       << ", \"segments\": " << pcb.segments.size()
       << ", \"arcs\": " << pcb.arcs.size()
       << ", \"vias\": " << pcb.vias.size()
       << ", \"zones\": " << pcb.zones.size() << "},\n";
    os << "  \"pads\": [\n";
    bool first_pad = true;
    for (const auto& fp : pcb.footprints) {
        for (const auto& p : fp.pads) {
            if (!first_pad) os << ",\n";
            first_pad = false;
            const Box cb = p.copper_shape_world().bbox();
            os << "    {\"ref\": " << escape_json_str(p.footprint_ref)
               << ", \"pad\": " << escape_json_str(p.pad_number)
               << ", \"net\": " << escape_json_str(p.net_name)
               << ", \"pad_shape\": " << escape_json_str(p.pad_shape)
               << ", \"x_um\": " << p.position_um.x
               << ", \"y_um\": " << p.position_um.y
               << ", \"size_x_um\": " << p.size_um.x
               << ", \"size_y_um\": " << p.size_um.y
               << ", \"rotation_deg\": " << p.rotation_deg
               << ", \"copper_layers\": [";
            for (std::size_t li = 0; li < p.copper_layers.size(); ++li) {
                if (li > 0) os << ", ";
                os << escape_json_str(p.copper_layers[li]);
            }
            os << "], \"copper_bbox_um\": [" << cb.x0 << ", " << cb.y0 << ", " << cb.x1 << ", " << cb.y1
               << "], \"locked\": " << (p.locked ? "true" : "false") << "}";
        }
    }
    os << "\n  ]\n}\n";
    std::ofstream f(out_path, std::ios::binary | std::ios::trunc);
    REQUIRE(f.good());
    f << os.str();
}

TEST_CASE("Native reader fuzz regressions: NUL bytes, empty zone_connect, and stackup/via/zone fixture",
          "[kicad_pcb]") {
    // Regression 1 (fuzz/regressions/nul-byte-root-token.kicad_pcb):
    // Embedded NUL bytes must be rejected with a ParseError instead of truncating error tokens.
    {
        std::string with_nul = "(kicad_pcb\n\t(version 20260206)\n\t";
        with_nul.push_back('\0');
        with_nul += ")";
        CHECK_THROWS_WITH(parse_kicad_sexpr(with_nul), ContainsSubstring("NUL byte"));
        CHECK_THROWS_WITH(parse_kicad_sexpr_list(with_nul), ContainsSubstring("NUL byte"));
        CHECK_THROWS_WITH(read_kicad_pcb(with_nul), ContainsSubstring("NUL byte"));

        const std::string reg = read_file(repo_path("fuzz/regressions/nul-byte-root-token.kicad_pcb"));
        CHECK_THROWS_WITH(read_kicad_pcb(reg), ContainsSubstring("NUL byte"));
    }

    // Regression 2 (fuzz/regressions/empty-pad-zone-connect.kicad_pcb):
    // Replacing an empty or malformed (zone_connect) node must update it in place so the
    // override persists on re-read without moving any pad.
    {
        const std::string reg =
            read_file(repo_path("fuzz/regressions/empty-pad-zone-connect.kicad_pcb"));
        KiCadPcb pcb = read_kicad_pcb(reg);
        REQUIRE_FALSE(pcb.footprints.empty());
        REQUIRE_FALSE(pcb.footprints.front().pads.empty());
        const auto& pad = pcb.footprints.front().pads.front();
        CHECK_FALSE(pad.zone_connect.has_value());

        KiCadEditSet edits;
        edits.set_pad_zone_connect.push_back({pad.footprint_ref, pad.pad_number, 2, pad.position_um});
        const std::string updated_text = pcb.write_with_edits(edits);
        const KiCadPcb updated = read_kicad_pcb(updated_text);
        REQUIRE(updated.footprints.size() == pcb.footprints.size());
        REQUIRE(updated.footprints.front().pads.size() == pcb.footprints.front().pads.size());
        const auto& updated_pad = updated.footprints.front().pads.front();
        REQUIRE(updated_pad.zone_connect.has_value());
        CHECK(*updated_pad.zone_connect == 2);
        CHECK(updated_pad.position_um.x == Approx(pad.position_um.x));
        CHECK(updated_pad.position_um.y == Approx(pad.position_um.y));
    }

    // Extended fixture: explicit 4-layer stackup, through/blind/buried vias, copper + keepout zones.
    {
        const std::string raw = read_file(repo_path("tests/fixtures/native-stackup-vias-zones.kicad_pcb"));
        KiCadPcb pcb = read_kicad_pcb(raw);
        CHECK(pcb.write_with_edits({}) == raw);
        CHECK(pcb.stackup.has_stackup);
        CHECK(pcb.stackup.copper_layers.size() == 4);
        CHECK(pcb.stackup.dielectrics.size() == 3);
        CHECK(pcb.stackup.solder_masks.size() == 2);
        CHECK(pcb.stackup.missing_fields.empty());
        REQUIRE(pcb.vias.size() == 3);
        CHECK(pcb.vias[0].via_type == "through");
        CHECK(pcb.vias[0].span_layers == std::vector<std::string>{"F.Cu", "In1.Cu", "In2.Cu", "B.Cu"});
        CHECK(pcb.vias[1].via_type == "blind");
        CHECK(pcb.vias[1].span_layers == std::vector<std::string>{"F.Cu", "In1.Cu"});
        CHECK(pcb.vias[2].via_type == "blind");
        CHECK(pcb.vias[2].span_layers == std::vector<std::string>{"In1.Cu", "In2.Cu"});
        REQUIRE(pcb.zones.size() == 2);
        CHECK_FALSE(pcb.zones[0].is_keepout);
        CHECK(pcb.zones[0].filled_polygons.size() == 1);
        CHECK(pcb.zones[1].is_keepout);
        CHECK(pcb.zones[1].layers == std::vector<std::string>{"F.Cu", "In2.Cu"});
    }
}

TEST_CASE("Native board headers and net IDs fail with a named diagnostic", "[kicad_pcb]") {
    CHECK_THROWS_WITH(read_kicad_pcb_file(repo_path("fuzz/regressions/incomplete-arc.kicad_pcb")),
                      ContainsSubstring("incomplete KiCad copper arc"));
    CHECK_THROWS_WITH(read_kicad_pcb_file(repo_path("fuzz/kicad_pcb_corpus/06_refusal_version.kicad_pcb")),
                      ContainsSubstring("version") && ContainsSubstring("invalid_header"));
    for (const char* header : {"(version)", "(version (bad))", "(version 1.5)", "(version 1e12)"}) {
        CHECK_THROWS_WITH(read_kicad_pcb(std::string("(kicad_pcb ") + header + ")"),
                          ContainsSubstring("version"));
    }
    CHECK_THROWS_WITH(read_kicad_pcb_file(repo_path("fuzz/regressions/net-id-exhausted.kicad_pcb")),
                      ContainsSubstring("net id"));
    const auto full = read_kicad_pcb(R"((kicad_pcb (net 2147483647 "last")))");
    KiCadEditSet edit;
    edit.add_vias.emplace_back().net_name = "next";
    CHECK_THROWS_WITH(full.write_with_edits(edit), ContainsSubstring("net id"));
}

TEST_CASE("Pad thermal edits replace malformed fields in place", "[kicad_pcb]") {
    const auto pcb = read_kicad_pcb_file(repo_path("fuzz/regressions/empty-pad-thermal.kicad_pcb"));
    KiCadEditSet edit;
    edit.set_pad_thermal_relief.push_back({"J1", "1", 200., 300., std::nullopt});
    const auto after = read_kicad_pcb(pcb.write_with_edits(edit));
    const auto& pad = after.footprints.at(0).pads.at(0);
    CHECK(pad.thermal_gap_um == 200.);
    CHECK(pad.thermal_bridge_width_um == 300.);
    CHECK(pad.net_name == "GND");
    CHECK(pad.position_um.x == 1000.);
    CHECK(pad.position_um.y == 1000.);
}

TEST_CASE("Native edits keep both via faces and the nested thermal zones", "[kicad_pcb]") {
    const auto pcb = read_kicad_pcb_file(repo_path("fuzz/kicad_pcb_corpus/05_thermal_family.kicad_pcb"));
    for (int mode : {0, 1, 2}) {
        KiCadEditSet edit;
        edit.set_pad_zone_connect.push_back({"U1", "1", mode, std::nullopt});
        const auto after = read_kicad_pcb(pcb.write_with_edits(edit));
        const auto& pad = after.footprints.at(0).pads.at(0);
        CHECK(pad.zone_connect == mode);
        CHECK(pad.net_name == "FP_01");
        CHECK(pad.position_um.x == Approx(21400.));
        CHECK(pad.position_um.y == Approx(26250.));
        REQUIRE(after.vias.size() == 2);
        CHECK(after.vias[0].via_type == "blind");
        CHECK(after.vias[0].span_layers == std::vector<std::string>{"F.Cu", "In1.Cu"});
        CHECK(after.vias[1].via_type == "micro");
        CHECK(after.vias[1].span_layers == std::vector<std::string>{"In2.Cu", "B.Cu"});
        for (const auto& via : after.vias) {
            const auto* tent = after.root.items.at(via.top_level_index).find("tenting");
            REQUIRE(tent);
            REQUIRE(tent->find("front"));
            REQUIRE(tent->find("back"));
            CHECK(tent->find("front")->atom_at(1) == (via.via_type == "blind" ? "yes" : "no"));
            CHECK(tent->find("back")->atom_at(1) == (via.via_type == "blind" ? "no" : "yes"));
        }
        REQUIRE(after.zones.size() == 2);
        const auto& outer = after.zones[0];
        const auto& inner = after.zones[1];
        CHECK(outer.layers == std::vector<std::string>{"F.Cu", "In1.Cu", "B.Cu"});
        CHECK(outer.priority == 1);
        CHECK(outer.net_name == "GND");
        CHECK(outer.connect_pads_mode == "thermal");
        CHECK(outer.thermal_gap_um == 350.);
        CHECK(outer.thermal_bridge_width_um == 400.);
        CHECK(inner.net_name == pad.net_name);
        CHECK(inner.priority == 3);
        CHECK(inner.connect_pads_mode == "thru_hole_only");
        CHECK(inner.layers == std::vector<std::string>{"F.Cu"});
    }
}

TEST_CASE("Wildcard layer tokens in the layer table are not copper layers", "[kicad_pcb]") {
    const auto pcb = read_kicad_pcb_file(repo_path("fuzz/regressions/wildcard-copper-layer.kicad_pcb"));
    CHECK(pcb.copper_layer_names() == std::vector<std::string>{"B.Cu"});
    const auto* fb = pcb.find_layer("F&B.Cu");
    REQUIRE(fb != nullptr);
    CHECK_FALSE(fb->is_copper);
    CHECK(fb->copper_order == -1);
    const auto* bot = pcb.find_layer("B.Cu");
    REQUIRE(bot != nullptr);
    CHECK(bot->is_copper);
    CHECK(bot->copper_order == 0);
    REQUIRE(pcb.footprints.size() == 1);
    REQUIRE(pcb.footprints[0].pads.size() == 2);
    CHECK(pcb.footprints[0].pads[1].copper_layers == std::vector<std::string>{"F.Cu", "B.Cu"});

    const auto mixed = read_kicad_pcb(
        "(kicad_pcb (version 20260206)\n"
        "  (layers (0 \"F&B.Cu\" signal) (1 \"*.Cu\" signal) (2 \"In*.Cu\" signal)\n"
        "          (3 \"?.Cu\" signal) (4 \"F.Cu\" signal) (31 \"B.Cu\" signal))\n"
        "  (footprint \"R\" (layer \"F.Cu\") (at 10 10)\n"
        "    (property \"Reference\" \"R1\")\n"
        "    (pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F&B.Cu\") (net \"SIG\"))))\n");
    CHECK(mixed.copper_layer_names() == std::vector<std::string>{"F.Cu", "B.Cu"});
    for (const char* wildcard : {"F&B.Cu", "*.Cu", "In*.Cu", "?.Cu"}) {
        const auto* wl = mixed.find_layer(wildcard);
        REQUIRE(wl != nullptr);
        CHECK_FALSE(wl->is_copper);
        CHECK(wl->copper_order == -1);
    }
    REQUIRE(mixed.footprints.size() == 1);
    REQUIRE(mixed.footprints[0].pads.size() == 1);
    CHECK(mixed.footprints[0].pads[0].copper_layers == std::vector<std::string>{"F.Cu", "B.Cu"});

    KiCadEditSet edit;
    KiCadZone zone;
    zone.net_name = "SIG";
    zone.layers = {mixed.copper_layer_names().front()};
    zone.priority = 1;
    zone.clearance_um = 200.0;
    zone.min_thickness_um = 250.0;
    zone.outline_um = {{2000.0, 2000.0}, {8000.0, 2000.0}, {8000.0, 8000.0}, {2000.0, 8000.0}};
    edit.add_zones.push_back(zone);
    const auto after = read_kicad_pcb(mixed.write_with_edits(edit));
    REQUIRE(after.zones.size() == 1);
    CHECK(after.zones[0].layers == std::vector<std::string>{"F.Cu"});
}

TEST_CASE("The KiCad key for the smallest hole sets the drill minimum of a via", "[kicad_pcb][item353]") {
    auto drill = [](const std::string& keys) {
        return parse_kicad_project_rules("{\"board\": {\"design_settings\": {\"rules\": {" + keys + "}}}}")
            .board_rules.min_via_drill_um;
    };
    CHECK(drill("\"min_through_hole_diameter\": 0.15").value() == Approx(150.0));
    CHECK(drill("\"min_via_drill\": 0.2").value() == Approx(200.0));
    // KiCad 10.0.9 reads only its own key, so that key decides in either order.
    CHECK(drill("\"min_through_hole_diameter\": 0.15, \"min_via_drill\": 0.4").value() == Approx(150.0));
    CHECK(drill("\"min_via_drill\": 0.4, \"min_through_hole_diameter\": 0.15").value() == Approx(150.0));
    CHECK(drill("\"min_through_hole_diameter\": 0.4, \"min_via_drill\": 0.15").value() == Approx(400.0));
    CHECK_FALSE(drill("\"min_clearance\": 0.1").has_value());
    CHECK_FALSE(drill("\"min_through_hole_diameter\": \"x\"").has_value());
}

TEST_CASE("The reader expands the inner layer wildcard of a pad and keeps a missing layer list apart", "[kicad_pcb][item353]") {
    const KiCadPcb pcb = read_kicad_pcb(
        "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
        " (layers (0 \"F.Cu\" signal) (4 \"In1.Cu\" signal) (6 \"In2.Cu\" signal) (2 \"B.Cu\" signal) (35 \"F.Paste\" user))\n"
        " (footprint \"T:P\" (layer \"F.Cu\") (at 5 5) (property \"Reference\" \"P1\")\n"
        "  (pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"*In.Cu\"))\n"
        "  (pad \"2\" smd rect (at 2 0) (size 1 1) (layers \"F.Paste\"))\n"
        "  (pad \"3\" smd rect (at 4 0) (size 1 1))))\n");
    const auto& pads = pcb.footprints.at(0).pads;
    REQUIRE(pads.size() == 3);
    CHECK(pads[0].copper_layers == std::vector<std::string>{"In1.Cu", "In2.Cu"});
    CHECK(pads[1].copper_layers.empty());
    CHECK(pads[1].has_layer_list);
    CHECK(pads[2].copper_layers.empty());
    CHECK_FALSE(pads[2].has_layer_list);
}

TEST_CASE("The size of a KiCad file sets its record limit", "[kicad_pcb][item355]") {
    CHECK(kicad_record_limit(0) == 4'000'000);
    CHECK(kicad_record_limit(12'000'000) == 4'000'000);
    CHECK(kicad_record_limit(30'000'000) == 10'000'000);
    CHECK(kicad_record_limit(std::numeric_limits<std::size_t>::max()) == 16'000'000);

    // A filled zone with more records than the fixed limit of 4,000,000. Each point has 4 records.
    constexpr std::size_t kPoints = 1'000'100;
    std::string text =
        "(kicad_pcb (version 20260206) (generator \"pcbnew\")\n"
        " (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal))\n (net 0 \"\") (net 1 \"GND\")\n"
        " (zone (net 1) (net_name \"GND\") (layer \"F.Cu\") (fill yes)\n"
        "  (polygon (pts (xy 0 0) (xy 90 0) (xy 90 90) (xy 0 90)))\n  (filled_polygon (layer \"F.Cu\") (pts\n";
    text.reserve(text.size() + kPoints * 16 + 10);
    for (std::size_t i = 0; i < kPoints; ++i) {
        text += "(xy ";
        text += std::to_string(10 + i % 80);
        text += ".25 ";
        text += std::to_string(10 + i / 12'600);
        text += ".5)\n";
    }
    text += "))))\n";
    const KiCadPcb pcb = read_kicad_pcb(text);
    REQUIRE(pcb.zones.size() == 1);
    REQUIRE(pcb.zones[0].filled_polygons.size() == 1);
    CHECK(pcb.zones[0].filled_polygons[0].pts_um.size() == kPoints);
}

TEST_CASE("Hostile KiCad input stops at a limit", "[kicad_pcb][item355]") {
    // Two bytes for each record: more records than the limit for this size.
    std::string dense = "(kicad_pcb";
    for (int i = 0; i < 4'000'001; ++i) dense += " a";
    dense += ")";
    CHECK_THROWS_WITH(parse_kicad_sexpr(dense),
                      ContainsSubstring("input.limit: more than 4000000 records in a KiCad file of " +
                                        std::to_string(dense.size()) + " bytes"));
    CHECK_THROWS_WITH(parse_kicad_sexpr(std::string(20'000'000, '(')), ContainsSubstring("nesting too deep"));
}

TEST_CASE("KiCad 6 migrates class members in file order before direct assignments", "[item384][kicad_pcb]") {
    const auto rules = parse_kicad_project_rules(R"({
        "net_settings":{"meta":{"version":2},"classes":[
            {"name":"Default"},{"name":"Wide","nets":["SIG","BUS*"],"priority":9},
            {"name":"Other","priority":0}],
            "netclass_assignments":{"SIG":["Other"]},
            "netclass_patterns":[{"pattern":"S*","netclass":"Other"}]}})");
    CHECK(rules.net_classes_for_net("SIG") == std::vector<std::string>{"Wide", "Other"});
    CHECK(rules.net_classes_for_net("BUS2") == std::vector<std::string>{"Wide"});
    CHECK(rules.net_classes_for_net("S2") == std::vector<std::string>{"Default"});
    const auto modern = parse_kicad_project_rules(R"({"net_settings":{"meta":{"version":3},
        "classes":[{"name":"Wide","nets":["SIG"]},{"name":"Other"}],
        "netclass_patterns":[{"pattern":"S*","netclass":"Other"}]}})");
    CHECK(modern.net_classes_for_net("SIG") == std::vector<std::string>{"Other"});
}
