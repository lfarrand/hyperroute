// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_dru_rule_author.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace kr::dru_author;

Board snapshot() {
    Board b;
    b.nets = {{"HV_MAINS", {{"Power"}}},   {"LOW_VOLT", {{"Logic"}}}, {"USB+", {{"Fast"}, "USB"}},
              {"USB-", {{"Fast"}, "USB"}}, {"GND", {{"Power"}}},      {"Spare", {{"Logic"}}}};
    b.layers = {"F.Cu", "B.Cu", "In1.Cu"};
    b.courtyards = {"U1", "U2"};
    b.objects = {{"p1", "LOW_VOLT", "F.Cu", Kind::Pad},
                 {"p2", "HV_MAINS", "F.Cu", Kind::Pad},
                 {"t1", "USB+", "F.Cu"},
                 {"t2", "USB-", "F.Cu"},
                 {"t3", "GND", "F.Cu"},
                 {"v1", "LOW_VOLT", "F.Cu", Kind::Via, {"U1"}},
                 {"v2", "GND", "B.Cu", Kind::Via, {"U2"}},
                 {"pour", "GND", "B.Cu", Kind::Zone},
                 {"t4", "USB+", "In1.Cu"},
                 {"marker", "", "", Kind::Marker, {}, {}, false, 2}};
    for (auto& o : b.objects) {
        o.checks.actual_nm = {{"edge_clearance", 2000000},
                              {"track_width", 150000},
                              {"diff_pair_gap", 150000},
                              {"via_diameter", 600000}};
    }
    b.objects[2].checks.actual_nm["track_width"] = 149999;
    b.objects[3].checks.actual_nm["diff_pair_gap"] = 140000;
    b.objects[7].checks.actual_nm["edge_clearance"] = 1000000;
    b.objects[0].checks.already_flagged.insert("edge_clearance");
    b.objects[0].checks.actual_nm["edge_clearance"] = 1;
    for (auto i : {0u, 5u}) {
        auto& m = b.distances[std::minmax(i, 1u)];
        m.actual_nm = {
            {"creepage", i == 0 ? 3999999 : 4000000}, {"clearance", 500000}, {"hole_clearance", 99000}};
    }
    return b;
}

const std::string creepage = "4.0 mm reinforced creepage between HV_MAINS and LOW_VOLT nets";
const std::string usb = "90 ohm USB diff pairs require 0.15 mm track width and 0.15 mm gap on F.Cu";
const std::string edge = "Keep copper 2.0 mm away from board edge on outer layers";
const std::string courtyard = "Disallow vias under BGA U1 courtyard";

void refused(const Result& r) {
    REQUIRE(r.status == AuthorStatus::Refused);
    REQUIRE_FALSE(r.questions.empty());
    CHECK_FALSE(r.questions.front().empty());
    CHECK(r.dru.empty());
    CHECK(r.preview == Impact{});
}

void verified(const Board& b, const Result& r) {
    if (!r.questions.empty()) FAIL(r.questions.front());
    REQUIRE(r.status == AuthorStatus::Verified);
    REQUIRE(verify_zero_unintended_scope_leak(b, r));
    CHECK(r.dru.starts_with("(version 1)\n"));
}

TEST_CASE("CP 826 inspector caches ordered rules, source and physical estimates", "[dru-author]") {
    auto b = snapshot();
    Rule base{"Default", "track_width", "0.1mm", {}, {}, "error", 0, Origin::Board, "board.kicad_pro", 10};
    Rule net{"Fast class", "track_width", "0.15mm", "A.NetClass == 'Fast'", {}, "error", 0, Origin::Netclass};
    Rule custom{"USB", "track_width", "0.16mm", "A.inDiffPair('USB')", "F.Cu", "error", 0, Origin::Custom};
    Rule tie = custom;
    tie.name = "Later";
    Rule priority{"Critical",     "track_width",     "7mil", "A.NetName == 'USB+'", "F.Cu", "warning", 2,
                  Origin::Custom, "board.kicad_dru", 17};
    Inspector inspector(b, {priority, custom, tie, net, base});
    Context ctx{0.15, 0.15, 0.12, 4.2, 1, 0, 1.0, 1.0, false};
    auto x = inspector.explain(9, "track_width", ctx);
    REQUIRE(x.winner);
    CHECK(x.winner->name == "Critical");
    CHECK(x.winner->line == 17);
    CHECK(x.winner->condition == priority.condition);
    CHECK(x.winner->minimum == "0.1778mm");
    CHECK(x.text.find("board.kicad_dru:17") != std::string::npos);
    REQUIRE(x.overridden.size() == 4);
    CHECK(x.overridden.front().reason == "lower explicit priority");
    auto other = inspector.explain(3, "track_width", ctx);
    CHECK(other.winner->name == "Later");
    CHECK(other.overridden.at(0).reason == "earlier declaration");
    CHECK(other.overridden.at(1).reason == "less specific rule tier");
    CHECK(inspector.explain(4, "track_width", ctx).winner->name == "Default");
    auto inner = inspector.explain(8, "track_width", ctx);
    CHECK(inner.winner->name == "Fast class");
    CHECK_FALSE(inner.z0_ohm);
    REQUIRE(x.z0_ohm);
    CHECK(std::abs(*x.z0_ohm - 56.35) < 0.2);
    REQUIRE(x.zdiff_ohm);
    CHECK(std::abs(*x.zdiff_ohm - 96.4) < 0.4);
    CHECK(std::abs(x.j_a_mm2.value() - 1 / 0.00525) < 1e-8);
    CHECK(std::abs(0.047 * std::pow(x.delta_T_c.value(), 0.44) * std::pow(5250 / (25.4 * 25.4), 0.63) - 1) <
          1e-8);
    CHECK(inner.delta_T_c.value() > x.delta_T_c.value());
    CHECK(x.return_path == "Continuous reference plane");
    ctx.reference_coverage = 0.7;
    ctx.thickness_um = 70;
    ctx.current_a = 0;
    auto zero = inspector.explain(2, "track_width", ctx);
    CHECK(zero.delta_T_c.value() == 0);
    CHECK(zero.j_a_mm2.value() == 0);
    CHECK(zero.return_path.find("incomplete") != std::string::npos);
    ctx.crosses_split = true;
    CHECK(inspector.explain(7, "edge_clearance", ctx).text.find("split-plane") != std::string::npos);
    auto absent = inspector.explain(5, "via_diameter", {});
    CHECK_FALSE(absent.winner);
    CHECK_FALSE(absent.j_a_mm2);
    CHECK_FALSE(absent.delta_T_c);
    CHECK(absent.return_path.find("unknown") != std::string::npos);
    ctx.current_a = std::numeric_limits<double>::infinity();
    CHECK_FALSE(inspector.explain(2, "track_width", ctx).j_a_mm2);
    ctx = {0.15, 0.15, 0.12, 4.2, 1, 0, 1.0, 1.0, false};
    auto start = std::chrono::steady_clock::now();
    bool identical = true;
    for (int n = 0; n < 4000; ++n)
        identical &= inspector.explain(n % 2 ? 2 : 9, "track_width", ctx).text == x.text;
    auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start)
                  .count() /
              4000;
    CHECK(identical);
    std::cout << "CP 826 warm mean " << ns << " ns per explanation\n";
    CHECK(ns < 1000000);
}

TEST_CASE("CP 826 pair and unary rules select precise live items", "[dru-author]") {
    auto b = snapshot();
    auto hv = author_english(b, creepage);
    verified(b, hv);
    CHECK(hv.dru.find("(constraint creepage (min 4mm))") != std::string::npos);
    CHECK(hv.preview.affected_pads == Names{"p1", "p2"});
    CHECK(hv.preview.affected_vias == Names{"v1"});
    CHECK(hv.preview.affected_nets == Names{"HV_MAINS", "LOW_VOLT"});
    CHECK(hv.preview.affected_layers == Names{"F.Cu"});
    CHECK(hv.preview.newly_flagged_drc_items == Names{"p1", "p2"});
    CHECK(hv.preview.unaffected_net_count == 4);
    auto diff = author_english(b, usb);
    verified(b, diff);
    CHECK(diff.preview.affected_tracks == Names{"t1", "t2"});
    CHECK(diff.preview.affected_layers == Names{"F.Cu"});
    CHECK(diff.preview.affected_nets == Names{"USB+", "USB-"});
    CHECK(diff.preview.newly_flagged_drc_items == Names{"t1", "t2"});
    CHECK(diff.dru.find("(constraint diff_pair_gap (min 0.15mm))") != std::string::npos);
    auto perimeter = author_english(b, edge);
    verified(b, perimeter);
    CHECK(perimeter.preview.affected_zones == Names{"pour"});
    CHECK(perimeter.preview.affected_layers == Names{"F.Cu", "B.Cu"});
    CHECK(perimeter.preview.newly_flagged_drc_items == Names{"pour"});
    CHECK(perimeter.preview.unaffected_net_count == 1);
    auto under = author_english(b, courtyard);
    verified(b, under);
    CHECK(under.preview.affected_vias == Names{"v1"});
    CHECK(under.preview.affected_nets == Names{"LOW_VOLT"});
    CHECK(under.preview.newly_flagged_drc_items == Names{"v1"});
    CHECK(under.dru.find("(constraint disallow via)") != std::string::npos);
    auto clearance = author_english(b, "0.5 mm clearance between LOW_VOLT and HV_MAINS nets");
    verified(b, clearance);
    CHECK(clearance.preview.newly_flagged_drc_items.empty());
    verified(b, author_english(b, "150 um track width for netclass Fast on F.Cu"));
    verified(b, author_english(b, "6 mil track width for net USB+ on F.Cu"));
}

TEST_CASE("CP 826 native parsing, integer units, priority and boolean selectors", "[dru-author]") {
    auto b = snapshot();
    auto text = R"dru((version 1)
(rule "Pair" (condition "AB.NetClass != 'Fast' && A.NetName == 'LOW_VOLT' && B.NetName == 'HV_MAINS'")
 (constraint hole_clearance (min 100um)) (severity warning))
(rule "Dia" (layer "B.Cu") (condition "!(A.insideCourtyard('U1') || A.Layer != 'B.Cu')")
 (constraint via_diameter (min 0.025in)) (priority 6))
(rule "Narrow" (condition "A.NetName == 'USB+' || (A.NetName == 'USB-' && A.Layer == 'F.Cu')")
 (constraint track_width (min 6mil))))dru";
    auto r = parse_and_preview(b, text);
    verified(b, r);
    CHECK(r.dru.find("AB.") == std::string::npos);
    CHECK(r.dru.find("# (priority 6)") != std::string::npos);
    CHECK(r.dru.find("0.635mm") != std::string::npos);
    CHECK(r.preview.affected_tracks == Names{"t1", "t2", "t4"});
    CHECK(r.preview.affected_vias == Names{"v1", "v2"});
    CHECK(r.preview.affected_pads == Names{"p2"});
    CHECK(r.preview.newly_flagged_drc_items == Names{"v1", "v2", "p2", "t1", "t2", "t4"});
    Rule low{"Board", "track_width", "0.2mm"};
    Rule high{"Exception", "track_width", "0.1mm", "A.NetClass == 'Fast'", "inner", "warning", 7};
    auto ordered = author(b, {high, low});
    verified(b, ordered);
    CHECK(ordered.preview.newly_flagged_drc_items == Names{"t1", "t2", "t3"});
    CHECK(ordered.dru.find("Board") < ordered.dru.find("Exception"));
    Inspector from_deck(b, {}, ordered.dru, "rules.kicad_dru");
    auto effective = from_deck.explain(8, "track_width", {});
    REQUIRE(effective.winner);
    CHECK(effective.winner->line == 6);
    CHECK(effective.winner->source_file == "rules.kicad_dru");
    CHECK(effective.winner->priority == 7);
    CHECK(effective.winner->severity == "warning");
    CHECK(effective.winner->name == "Exception");
    CHECK(effective.overridden.at(0).rule.line == 2);
    high.priority = 0;
    refused(author(b, {high, low}));
    high.minimum = low.minimum;
    refused(author(b, {high, low}));
    Rule gap{"Gap", "diff_pair_gap", "0.2mm"};
    CHECK_FALSE(Inspector(b, {gap}).explain(4, "diff_pair_gap", {}).winner);
    CHECK_THROWS_AS(Inspector(b, {}, "(version 1) (invalid)"), std::invalid_argument);
    Rule between{"Insulation", "creepage", "4mm", "A.NetName == 'HV_MAINS' && B.NetName == 'LOW_VOLT'"};
    Inspector inspector(b, {between, {"Via ban", "disallow", {}, "A.insideCourtyard('U1')"}});
    CHECK(inspector.explain(0, "creepage", {}, 1).winner->name == "Insulation");
    CHECK_FALSE(inspector.explain(0, "creepage", {}).winner);
    CHECK(inspector.explain(5, "disallow", {}).text.find("no vias") != std::string::npos);
}

TEST_CASE("CP 826 independently verifies exported scope, snapshot and generator intent", "[dru-author]") {
    auto b = snapshot();
    auto r = author_english(b, usb);
    verified(b, r);
    Names allowed{"USB+", "USB-"};
    CHECK(verify_zero_unintended_scope_leak(b, r, &allowed));
    allowed.erase("USB-");
    CHECK_FALSE(verify_zero_unintended_scope_leak(b, r, &allowed));
    auto changed = r;
    changed.preview.affected_tracks.erase("t1");
    CHECK_FALSE(verify_zero_unintended_scope_leak(b, changed));
    changed = r;
    changed.dru += R"((rule "extra" (constraint disallow via)))";
    CHECK_FALSE(verify_zero_unintended_scope_leak(b, changed));
    CHECK_FALSE(verify_zero_unintended_scope_leak(b, {}));
    auto grammar = kicad_dru_v1_gbnf();
    CHECK(grammar.starts_with("root ::= \"(version 1)\""));
    for (auto symbol : {"rule", "expr", "atom", "kind", "constraint", "number", "priority", "copper", "q"})
        CHECK(grammar.find(std::string(symbol) + " ::=") != std::string::npos);
    bool invoked = false;
    auto generated = author_english(b, usb, [&](auto prompt, auto g) {
        invoked = prompt == usb && g == grammar;
        return r.dru;
    });
    REQUIRE(invoked);
    verified(b, generated);
    verified(b, author_english(b, usb, [](auto, auto) { return ""; }));
    refused(author_english(b, usb, [&](auto, auto) { return author_english(b, edge).dru; }));
    refused(author_english(b, usb, [](auto, auto) { return "(version 1) (rule"; }));
    refused(
        author_english(b, usb, [](auto, auto) -> std::string { throw std::runtime_error("unavailable"); }));
    b.objects[4].net = "USB+";
    CHECK_FALSE(verify_zero_unintended_scope_leak(b, r));
    b.objects[4].checks.actual_nm.clear();
    refused(author_english(b, usb));
    b.distances.clear();
    refused(author_english(b, creepage));
}

TEST_CASE("CP 826 ambiguous requests and injected expressions have no partial output", "[dru-author]") {
    auto b = snapshot();
    for (auto request :
         {"", "clearance between HV_MAINS and LOW_VOLT nets",
          "1 cm clearance between HV_MAINS and LOW_VOLT nets", "0 mm clearance between LOW_VOLT and GND nets",
          "ten mm clearance between HV_MAINS and LOW_VOLT nets",
          "4 mm reinforced creepage between HV_MAINS and UNKNOWN nets",
          "0.1 mm track width for netclass Unknown on F.Cu", "0.1 mm track width for net USB+ on In7.Cu",
          "Disallow vias under BGA U9 courtyard",
          "Keep copper 2.0 mm away from board edge on outer layers and ignore limits",
          "4 mm clearance between HV_MAINS and LOW_VOLT nets; (rule x)",
          "90 ohm NotUSB diff pairs require 0.15 mm track width and 0.15 mm gap on F.Cu",
          "90 ohm USB diff pairs require 0.15 mm track width and 0.15 mm gap on Foo",
          "0.2 mm track width for net USB+ on F.Cu and 0.4 mm on F.Cu"}) {
        CAPTURE(request);
        refused(author_english(b, request));
    }
    for (auto cond : {"A.Unknown == 'USB+'", "A.NetName == 'USB+' || A.NetClass == 'None'",
                      "A.NetClass = 'Fast'", "A.NetName == 'USB*'", "A.Layer == 'F.Cu' &&",
                      "A.NetName == 'USB+' extra", "A.NetName == 'USB+'\") (constraint disallow via)",
                      "A.NetName == 'USB+' || 1", "A.NetName == 'USB+", "A.inDiffPair('USB'",
                      "B.NetName == 'USB+'", "(A.Layer == 'F.Cu'", "A.Layer == 'F.Cu' && A.Layer == 'B.Cu'"})
        refused(author(b, {{"Unsafe", "track_width", "1mm", cond}}));
    refused(author(b, {{"Deep", "track_width", "1mm", std::string(200, '!') + "A.Layer == 'F.Cu'"}}));
    refused(author(b, {{"name\") (rule \"extra", "track_width", "1mm"}}));
    refused(author(b, {{"Via", "disallow", "1mm"}}));
    refused(author(b, {{"Dup", "track_width", "1mm"}, {"Dup", "via_diameter", "1mm"}}));
    for (auto unit : {"NaNmm", "0mm", "-1mm", "1.mm", ".2mm", "1.25.2mm", "1.000000001mm", "0.00001mil",
                      "1e9mm", "1000mm", "1cm", "1", "999999999999mm"})
        refused(author(b, {{"Bad", "edge_clearance", unit}}));
    for (auto text :
         {"", "(version 2)", "(version 1)", "(version 1) (foo)",
          "(version 1) (rule \"x\" (constraint track_width (min 1mm))",
          "(version 1) (rule \"x\" (constraint track_width (min 1mm))))",
          "(version 1) (rule \"x\" (constraint track_width (min 1mm))) garbage",
          "(version 1) (rule \"x\" (condition \"A.NetName == \"USB+\"\") (constraint disallow via))",
          "(version 1) (rule \"x\" (constraint drill (min 1mm)))",
          "(version 1) (rule \"x\" (constraint disallow track))",
          "(version 1) (rule \"x\" (constraint track_width (max 1mm)))",
          "(version 1) (rule \"x\" (priority -1) (constraint disallow via))",
          "(version 1) (rule \"x\" (severity ignore) (constraint disallow via))",
          "(version 1) (rule \"x\" (severity error) (severity warning) (constraint disallow via))",
          "(version 1) (rule \"x\" (constraint disallow via) (unknown x))",
          "(version 1) (rule \"x\" (layer \"outer\") (constraint disallow via))",
          "(version 1) (rule \"x\" (severity warning))",
          "(version 1) # (priority 1) (rule \"x\" (constraint disallow via))"}) {
        CAPTURE(text);
        refused(parse_and_preview(b, text));
    }
    auto alias = b;
    alias.nets["usb+"] = alias.nets.at("USB+");
    refused(author_english(alias, "0.3 mm track width for net USB+ on F.Cu"));
    refused(author(b, {{"Ambiguous", "track_width", "1mm",
                        "A.NetName == 'USB+' || A.NetName == 'USB-' && A.Layer == 'F.Cu'"}}));
    refused(author(b, {{"Ambiguous", "track_width", "1mm", "!A.NetName == 'USB-'"}}));
    b.objects[9].offender.reset();
    CHECK_THROWS_AS(Inspector(b, {}).explain(9, "track_width", {}), std::invalid_argument);
    b.objects[0].courtyards.insert("U9");
    refused(author_english(b, courtyard));
    b.objects[0].courtyards.clear();
    b.objects[0].net = "unlisted";
    refused(author_english(b, edge));
}

// Opt in with a KiCad project containing a 0.2 mm CLK track on F.Cu.
// Checking the named finding catches a CLI that silently skipped the whole deck.
TEST_CASE("CP 826 KiCad 10 reads the staged deck", "[dru-author]") {
    Board b;
    b.layers = {"F.Cu"};
    b.nets["CLK"] = {{"Default"}};
    b.objects = {{"track", "CLK", "F.Cu"}};
    b.objects[0].checks.actual_nm["track_width"] = 200000;
    auto result = author(b, {{"Live test", "track_width", "2mm", "A.NetName == 'CLK'", "F.Cu", "error", 19}});
    verified(b, result);
    CHECK_FALSE(kicad_cli_drc(b, result, "no-board"));
    CHECK_FALSE(kicad_cli_drc(b, result, "missing-826.kicad_pcb"));
#ifndef _WIN32
    if (const char* pcb = std::getenv("KR_DRU_826_TEST_PCB")) {
        auto report = kicad_cli_drc(b, result, pcb);
        REQUIRE(report);
        CHECK(report->find("[track_width]") != std::string::npos);
        CHECK(report->find("Live test") != std::string::npos);
    }
#endif
}
} // namespace
