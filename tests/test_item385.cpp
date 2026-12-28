// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
// Plan item 385: four faults between the router and the KiCad check.
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "existing.hpp"
#include "fixtures.hpp"
#include "kr/board_input.hpp"
#include "kr/cli.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/dru_rules.hpp"
#include "kr/geometry.hpp"
#include "kr/kicad_pcb.hpp"
#include "kr/router.hpp"
#include "kr/rule_coverage.hpp"
#include "route_checks.hpp"

using namespace kr;
using Catch::Matchers::ContainsSubstring;
namespace fs = std::filesystem;

namespace {

struct TempDir385 {
    fs::path path;
    TempDir385() {
        static std::uint64_t seq = 0;
        ++seq;
        path = fs::temp_directory_path() /
               ("kr_item385_" + std::to_string(reinterpret_cast<std::uintptr_t>(this)) + "_" +
                std::to_string(seq));
        fs::create_directories(path);
    }
    ~TempDir385() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    std::string write(const std::string& name, const std::string& content) const {
        const fs::path p = path / name;
        std::ofstream(p, std::ios::binary) << content;
        return p.string();
    }
    std::string at(const std::string& name) const { return (path / name).string(); }
    std::string read(const std::string& name) const { return read_file(at(name)); }
};

struct CliOut {
    int code = 0;
    std::string out;
    std::string err;
};

CliOut run_cli_385(const std::vector<std::string>& args) {
    std::ostringstream out, err;
    const int code = run_cli(args, out, err);
    return {code, out.str(), err.str()};
}

krtest::BoardSpec simple_two_pad_board() {
    krtest::BoardSpec s;
    s.w = 20000;
    s.h = 10000;
    s.comps = {{"SMD1", "U1", 4000, 5000}, {"SMD1", "U2", 14000, 5000}};
    s.nets = {{"SIG", {"U1-1", "U2-1"}}};
    return s;
}

}  // namespace

TEST_CASE("The router refuses a project that it cannot read", "[item529][project-read]") {
    TempDir385 d;
    const auto dsn = d.write("b.dsn", krtest::make_dsn(simple_two_pad_board()));
    const auto pcb = d.write("b.kicad_pcb", R"((kicad_pcb (version 20260206) (generator "test")
        (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))))");
    const auto project = d.at("b.kicad_pro");
    REQUIRE_FALSE(load_companion_project(pcb));
    REQUIRE_NOTHROW(DruRuleEngine::compile_from_files(pcb));
    SECTION("The path is a directory") {
        REQUIRE(fs::create_directory(project));
    }
#ifndef _WIN32
    SECTION("The file has mode 000") {
        d.write("b.kicad_pro", "{}");
        fs::permissions(project, fs::perms::none);
        if (std::ifstream(project)) SKIP("This user can read a file with mode 000.");
    }
    SECTION("The target of the link is absent") {
        fs::create_symlink(d.at("absent"), project);
    }
#endif
    REQUIRE_THROWS_WITH(DruRuleEngine::compile_from_files(pcb), ContainsSubstring("b.kicad_pro"));
    const auto route = run_cli_385({"--input", dsn, "--output", d.at("out.ses")});
    CHECK(route.code == kExitError);
    CHECK_THAT(route.err, ContainsSubstring("b.kicad_pro"));
    CHECK_FALSE(fs::exists(d.at("out.ses")));
    const auto audit = run_cli_385({"--pcb-in", pcb, "--audit-board"});
    CHECK(audit.code == kExitError);
    CHECK_THAT(audit.err, ContainsSubstring("b.kicad_pro"));
}

TEST_CASE("A project with invalid JSON still gives a warning for a DSN check", "[item529]") {
    TempDir385 d;
    const auto dsn = d.write("b.dsn", krtest::make_dsn(simple_two_pad_board()));
    d.write("b.kicad_pro", "{");
    const auto route = run_cli_385({"--input", dsn, "--output", d.at("out.ses")});
    CHECK(route.code == kExitOk);
    CHECK_THAT(route.err, ContainsSubstring("cannot check the net class minimums"));
}

// ---------------------------------------------------------------------------
// Fault 1: KiCad 10.0.9 copper connectivity rule
// ---------------------------------------------------------------------------

TEST_CASE("item385: shapes_connect matches KiCad 10.0.9 copper contact rules", "[item385][geometry]") {
    // Track-track (width 400 um, radius 200 um, sum of radii 400 um).
    const Shape t_base = Shape::capsule({0, 0}, {10000, 0}, 200);

    // Endpoint strictly inside the copper of the other track.
    CHECK(shapes_connect(t_base, Shape::capsule({10150, 0}, {20000, 0}, 200)));
    // Endpoint on the copper edge of the other track (cap overlaps by 200 um).
    CHECK(shapes_connect(t_base, Shape::capsule({10200, 0}, {20000, 0}, 200)));
    // Caps overlap by 1 nm (0.001 um) without an endpoint inside.
    CHECK(shapes_connect(t_base, Shape::capsule({10399.999, 0}, {20000, 0}, 200)));
    // Edges only touch (collinear): open in KiCad.
    CHECK_FALSE(shapes_connect(t_base, Shape::capsule({10400, 0}, {20000, 0}, 200)));
    // Parallel overlap by 1 nm vs edges only touch.
    CHECK(shapes_connect(t_base, Shape::capsule({2000, 399.999}, {8000, 399.999}, 200)));
    CHECK_FALSE(shapes_connect(t_base, Shape::capsule({2000, 400}, {8000, 400}, 200)));
    // Crossing without an endpoint (X intersection).
    CHECK(shapes_connect(t_base, Shape::capsule({5000, -3000}, {5000, 3000}, 200)));
    // T-junction: cap overlap by 1 nm vs edges only touch.
    CHECK(shapes_connect(t_base, Shape::capsule({5000, 399.999}, {5000, 4000}, 200)));
    CHECK_FALSE(shapes_connect(t_base, Shape::capsule({5000, 400}, {5000, 4000}, 200)));

    // Track-pad (rect pad [9500, 10500] x [-500, 500], track radius 200 um).
    const Shape rect_pad = Shape::rect(9500, -500, 10500, 500);
    CHECK(shapes_connect(Shape::capsule({0, 0}, {9300.001, 0}, 200), rect_pad));
    CHECK_FALSE(shapes_connect(Shape::capsule({0, 0}, {9300, 0}, 200), rect_pad));
    CHECK(shapes_connect(rect_pad, Shape::capsule({0, 0}, {9300.001, 0}, 200)));
    CHECK_FALSE(shapes_connect(rect_pad, Shape::capsule({0, 0}, {9300, 0}, 200)));

    // Track-via, via-via, via-pad.
    const Shape via_a = Shape::circle({10000, 0}, 400);
    CHECK(shapes_connect(Shape::capsule({0, 0}, {9400.001, 0}, 200), via_a));
    CHECK_FALSE(shapes_connect(Shape::capsule({0, 0}, {9400, 0}, 200), via_a));
    CHECK(shapes_connect(via_a, Shape::circle({10799.999, 0}, 400)));
    CHECK_FALSE(shapes_connect(via_a, Shape::circle({10800, 0}, 400)));
    CHECK(shapes_connect(Shape::circle({9100.001, 0}, 400), rect_pad));
    CHECK_FALSE(shapes_connect(Shape::circle({9100, 0}, 400), rect_pad));

    // Pad-pad: circle-circle edges touching is open; rect-rect edges touching is connected.
    CHECK(shapes_connect(Shape::circle({0, 0}, 500), Shape::circle({999.999, 0}, 500)));
    CHECK_FALSE(shapes_connect(Shape::circle({0, 0}, 500), Shape::circle({1000, 0}, 500)));
    CHECK(shapes_connect(Shape::rect(0, 0, 1000, 1000), Shape::rect(1000, 0, 2000, 1000)));
    CHECK_FALSE(shapes_connect(Shape::rect(0, 0, 1000, 1000), Shape::rect(1000.001, 0, 2000, 1000)));

    // Capsule against punctured polygon (plane with window): touching hole rim is open.
    Shape plane = Shape::rect(0, 0, 10000, 10000);
    plane.holes.push_back(Shape::rect(3000, 3000, 7000, 7000));
    CHECK_FALSE(shapes_connect(Shape::capsule({3200, 5000}, {6800, 5000}, 200), plane));
    CHECK(shapes_connect(Shape::capsule({3199.999, 5000}, {6800, 5000}, 200), plane));
}

TEST_CASE("item385: router and copper_connected reject edge-touching tracks and accept overlap",
          "[item385][router]") {
    krtest::BoardSpec s = simple_two_pad_board();
    // Two 400 um tracks whose edges only touch at x = 9200 (radius 200 + 200 = 400 um).
    s.wiring = "    (wire (path F.Cu 400 4000 5000 9000 5000) (net SIG))\n"
               "    (wire (path F.Cu 400 9400 5000 14000 5000) (net SIG))\n";
    const Board b = read_dsn(krtest::make_dsn(s));

    // Existing copper alone must not join the two pads.
    const auto ec = detail::analyse_existing(b, {}, {});
    CHECK(ec.pad_group[0] != ec.pad_group[1]);

    // RouteResult with only the edge-touching tracks is open in copper_connected and connection_detours.
    RouteResult touching;
    touching.nets.resize(1);
    touching.nets[0].wires.push_back({0, 400, {{4000, 5000}, {9000, 5000}}});
    touching.nets[0].wires.push_back({0, 400, {{9400, 5000}, {14000, 5000}}});
    CHECK_FALSE(krtest::copper_connected(b, touching, 0, /*existing=*/false));
    const auto det_open = connection_detours(b, touching, 0, RouterOptions{});
    REQUIRE(det_open.size() == 1);
    CHECK_FALSE(det_open[0].routed_mm.has_value());

    // Overlapping by 10 um (x = 9390) or crossing without an endpoint connects.
    RouteResult overlapping;
    overlapping.nets.resize(1);
    overlapping.nets[0].wires.push_back({0, 400, {{4000, 5000}, {9000, 5000}}});
    overlapping.nets[0].wires.push_back({0, 400, {{9390, 5000}, {14000, 5000}}});
    CHECK(krtest::copper_connected(b, overlapping, 0, /*existing=*/false));
    const auto det_ok = connection_detours(b, overlapping, 0, RouterOptions{});
    REQUIRE(det_ok.size() == 1);
    CHECK(det_ok[0].routed_mm.has_value());

    // Incremental routing sees the open connection and bridges it cleanly.
    RouterOptions opt;
    opt.threads = 1;
    opt.incremental = 1;
    const RouteResult routed = route_board(b, opt);
    CHECK(routed.nets[0].connections_existing == 0);
    CHECK(routed.nets[0].connections_routed == 1);
    CHECK(verify_routes(b, routed, opt).empty());
    CHECK(krtest::copper_connected(b, routed, 0, /*existing=*/true));
}

// ---------------------------------------------------------------------------
// Fault 2: Net class size below board minimum
// ---------------------------------------------------------------------------

TEST_CASE("item385: net class below each of the four board minimums gives one clear message",
          "[item385][rule_coverage]") {
    const std::string pro_below = R"({
      "board": {"design_settings": {"rules": {
        "min_track_width": 0.2,
        "min_clearance": 0.2,
        "min_via_diameter": 0.6,
        "min_through_hole_diameter": 0.3
      }}},
      "net_settings": {"classes": [
        {"name": "Default", "track_width": 0.15, "clearance": 0.12, "via_diameter": 0.5, "via_drill": 0.25},
        {"name": "EqualClass", "track_width": 0.2, "clearance": 0.2, "via_diameter": 0.6, "via_drill": 0.3}
      ]}
    })";
    const KiCadDesignRules rules = parse_kicad_project_rules(pro_below);
    const auto conflicts = find_net_class_below_minimum(rules);
    REQUIRE(conflicts.size() == 4);

    // EqualClass must produce zero findings; Default produces one for each of the four minimums.
    for (const auto& c : conflicts) {
        CHECK(c.net_class == "Default");
        CHECK_THAT(c.message, ContainsSubstring("net class 'Default'"));
        CHECK_THAT(c.message, ContainsSubstring("router uses"));
    }
    CHECK(conflicts[0].board_rule_key == "min_track_width");
    CHECK_THAT(conflicts[0].message, ContainsSubstring("0.15 mm"));
    CHECK_THAT(conflicts[0].message, ContainsSubstring("0.2 mm"));
    CHECK_THAT(conflicts[0].message, ContainsSubstring("router uses 0.15 mm"));

    CHECK(conflicts[1].board_rule_key == "min_clearance");
    CHECK_THAT(conflicts[1].message, ContainsSubstring("0.12 mm"));
    CHECK_THAT(conflicts[1].message, ContainsSubstring("0.2 mm"));
    CHECK_THAT(conflicts[1].message, ContainsSubstring("router uses 0.12 mm"));

    CHECK(conflicts[2].board_rule_key == "min_via_diameter");
    CHECK_THAT(conflicts[2].message, ContainsSubstring("0.5 mm"));
    CHECK_THAT(conflicts[2].message, ContainsSubstring("0.6 mm"));
    CHECK_THAT(conflicts[2].message, ContainsSubstring("router uses 0.5 mm"));

    CHECK(conflicts[3].board_rule_key == "min_through_hole_diameter");
    CHECK_THAT(conflicts[3].message, ContainsSubstring("0.25 mm"));
    CHECK_THAT(conflicts[3].message, ContainsSubstring("0.3 mm"));
    CHECK_THAT(conflicts[3].message, ContainsSubstring("router uses 0.25 mm"));

    // Equal to minimum (including IEEE-754 0.19999999999999998 vs 0.2) produces no conflict.
    const std::string pro_equal = R"({
      "board": {"design_settings": {"rules": {
        "min_track_width": 0.19999999999999998,
        "min_clearance": 0.2,
        "min_via_diameter": 0.6,
        "min_through_hole_diameter": 0.3
      }}},
      "net_settings": {"classes": [
        {"name": "Default", "track_width": 0.2, "clearance": 0.2, "via_diameter": 0.6, "via_drill": 0.3}
      ]}
    })";
    CHECK(find_net_class_below_minimum(parse_kicad_project_rules(pro_equal)).empty());

    // CLI on the DSN path warns for all four minimums without changing the routed session.
    TempDir385 d;
    krtest::BoardSpec s = simple_two_pad_board();
    s.width = 150;
    s.clearance = 120;
    s.with_via = false;
    s.extra_structure = "    (via \"Via[0-1]_500:250_um\")\n";
    s.extra_library =
        "    (padstack \"Via[0-1]_500:250_um\" (shape (circle F.Cu 500)) (shape (circle B.Cu 500)) (attach off))\n";
    const std::string dsn_path = d.write("b.dsn", krtest::make_dsn(s));
    const auto base = run_cli_385({"--input", dsn_path, "--output", d.at("out.ses"), "--threads", "1"});
    REQUIRE(base.code == kExitOk);
    const std::string base_ses = d.read("out.ses");

    d.write("b.kicad_pro", pro_below);
    const auto with_pro = run_cli_385({"--input", dsn_path, "--output", d.at("out.ses"), "--threads", "1"});
    REQUIRE(with_pro.code == kExitOk);
    CHECK(d.read("out.ses") == base_ses);
    CHECK_THAT(with_pro.err, ContainsSubstring("min_track_width"));
    CHECK_THAT(with_pro.err, ContainsSubstring("min_clearance"));
    CHECK_THAT(with_pro.err, ContainsSubstring("min_via_diameter"));
    CHECK_THAT(with_pro.err, ContainsSubstring("min_through_hole_diameter"));
    CHECK_THAT(with_pro.err, ContainsSubstring("router uses 0.12 mm"));

    // When --min-clearance-um raises the value in use to 0.2 mm, the warning names 0.2 mm as the value in use.
    const auto with_floor = run_cli_385(
        {"--input", dsn_path, "--output", d.at("floor.ses"), "--min-clearance-um", "200", "--threads", "1"});
    REQUIRE(with_floor.code == kExitOk);
    CHECK_THAT(with_floor.err, ContainsSubstring("clearance of 0.12 mm"));
    CHECK_THAT(with_floor.err, ContainsSubstring("router uses 0.2 mm"));

    // The second pad on the back forces a via.
    s.comps.back().side = "back";
    d.write("b.dsn", krtest::make_dsn(s));
    const auto before = run_cli_385({"--input", dsn_path, "--output", d.at("out.ses")});
    REQUIRE(before.code == kExitOk);
    CHECK_THAT(d.read("out.ses"), ContainsSubstring("Via[0-1]_500:250_um"));
    std::string session;
    for (const auto* threads : {"1", "4"}) {
        const auto clamped = run_cli_385({"--input", dsn_path, "--output", d.at("out.ses"), "--threads", threads,
                                          "--report", d.at("report.json"), "--clamp-net-class-min"});
        INFO(clamped.err);
        REQUIRE(clamped.code == kExitOk);
        const auto report = d.read("report.json");
        for (const auto* change : {"track width from 0.15 mm to 0.2 mm", "clearance from 0.12 mm to 0.2 mm",
                                   "via diameter from 0.5 mm to 0.6 mm", "via drill from 0.25 mm to 0.3 mm"}) {
            const std::string note = std::string("net class 'Default': clamped ") + change;
            CHECK_THAT(clamped.err, ContainsSubstring(note));
            CHECK_THAT(report, ContainsSubstring(note));
            CHECK(report.find(note) == report.rfind(note));
        }
        CHECK(clamped.err.find("warning: net class") == std::string::npos);
        const auto routed_ses = d.read("out.ses");
        CHECK_THAT(routed_ses, ContainsSubstring("Via[0-1]_600:300_um"));
        CHECK_THAT(routed_ses, ContainsSubstring("path F.Cu 2000 ") || ContainsSubstring("path B.Cu 2000 "));
        if (session.empty()) session = routed_ses;
        CHECK(routed_ses == session);
    }
    CHECK(d.read("b.kicad_pro") == pro_below);

    d.write("b.kicad_pro", "{");
    const auto broken = run_cli_385({"--input", dsn_path, "--output", d.at("out.ses"), "--clamp-net-class-min"});
    CHECK(broken.code == kExitError);
    CHECK_THAT(broken.err, ContainsSubstring("error: --clamp-net-class-min"));
}

TEST_CASE("item385: the clamp preserves fixed copper and stricter rules", "[item385][rule_coverage]") {
    Board board = read_dsn(krtest::make_dsn(simple_two_pad_board()));
    auto rules = parse_kicad_project_rules(R"({
      "board": {"design_settings": {"rules": {
        "min_track_width": 0.2, "min_clearance": 0.25, "min_through_hole_diameter": 0.6
      }}},
      "net_settings": {"classes": [
        {"name": "Default", "via_drill": 0.3}, {"name": "HV", "via_diameter": 0.9}
      ]}
    })");
    auto& net = board.nets.at(0);
    net.min_width = 240;
    net.width = net.clearance = 0;
    board.fixed_vias.push_back({0, net.via, {4000, 5000}});
    REQUIRE_FALSE(clamp_net_class_minimums(board, rules).empty());
    CHECK(net.width == 250);
    CHECK(net.min_width == 240);
    CHECK(net.clearance == 250);
    CHECK(board.default_clearance == 250);
    CHECK(rules.net_classes.at(0).via_drill_um == 600);
    CHECK(board.vias.at(net.via).diameter == 900);
    CHECK(board.vias.at(net.via).drill == 600);
    CHECK(board.vias.at(board.fixed_vias.front().padstack).drill == 300);
    CHECK(clamp_net_class_minimums(board, rules).empty());
    RouterOptions opt;
    const auto result = route_board(board, opt);
    CHECK(verify_routes(board, result, opt).empty());
    CHECK(krtest::copper_connected(board, result, 0, true));
}

TEST_CASE("item385: only positive limits apply to each class", "[item385][rule_coverage]") {
    Board board = read_dsn(krtest::make_dsn(simple_two_pad_board()));
    KiCadDesignRules rules;
    rules.board_rules.min_clearance_um = 0;
    rules.board_rules.min_track_width_um = -1;
    CHECK(clamp_net_class_minimums(board, rules).empty());
    Net other = board.nets.at(0);
    other.class_name = "Power";
    other.width = 400;
    board.nets.push_back(other);
    rules.board_rules.min_via_drill_um = 500;
    rules.board_rules.min_via_annular_width_um = 100;
    const auto changes = clamp_net_class_minimums(board, rules);
    CHECK(changes.size() == 4);
    CHECK(board.nets[0].via == board.nets[1].via);
    CHECK(board.vias.at(board.nets[0].via).name == "Via[0-1]_700:500_um");
    CHECK(board.nets[1].width == 400);
    CHECK(board.nets[1].clearance == 200);
}

// ---------------------------------------------------------------------------
// Fault 3: Custom .kicad_dru rules not reaching the router on the DSN path
// ---------------------------------------------------------------------------

TEST_CASE("item385: DSN path names each custom .kicad_dru rule that did not reach the router",
          "[item385][rule_coverage]") {
    const std::string dru_three = R"((version 1)
(rule "board_clearance"
  (constraint clearance (min 0.3mm)))
(rule "track_to_pad_gap"
  (condition "A.Type == 'Track' && B.Type == 'Pad'")
  (constraint clearance (min 0.35mm)))
(rule "min_via_size"
  (constraint via_diameter (min 0.8mm)))
)";

    const Board b = read_dsn(krtest::make_dsn(simple_two_pad_board()));

    // With --min-clearance-um 300, the DSN path carries rule 1 ("board_clearance") and reports rules 2 and 3.
    RouterOptions carried_opt;
    carried_opt.min_clearance_um = 300.0;
    const DsnCustomRuleReport rep_carried = analyze_dsn_custom_rules(dru_three, b, carried_opt);
    CHECK(rep_carried.rules_total == 3);
    REQUIRE(rep_carried.rules.size() == 3);
    CHECK(rep_carried.rules[0].rule_name == "board_clearance");
    CHECK(rep_carried.rules[0].dsn_can_carry);
    CHECK(rep_carried.rules[0].reached_router);
    CHECK_FALSE(rep_carried.rules[1].dsn_can_carry);
    CHECK_FALSE(rep_carried.rules[1].reached_router);
    CHECK_FALSE(rep_carried.rules[2].dsn_can_carry);
    CHECK_FALSE(rep_carried.rules[2].reached_router);
    CHECK(rep_carried.unreached_rule_names == std::vector<std::string>{"track_to_pad_gap", "min_via_size"});

    // Without --min-clearance-um (board default clearance is 0.2 mm < 0.3 mm), all three are unreached.
    RouterOptions bare_opt;
    const DsnCustomRuleReport rep_bare = analyze_dsn_custom_rules(dru_three, b, bare_opt);
    CHECK(rep_bare.unreached_rule_names ==
          std::vector<std::string>{"board_clearance", "track_to_pad_gap", "min_via_size"});

    // CLI on the DSN path prints warnings naming the unreached rules and records them in --report.
    TempDir385 d;
    const std::string dsn_path = d.write("dru_test.dsn", krtest::make_dsn(simple_two_pad_board()));
    d.write("dru_test.kicad_dru", dru_three);
    const auto r = run_cli_385({"--input", dsn_path, "--output", d.at("out.ses"), "--report", d.at("rep.json"),
                                "--min-clearance-um", "300", "--threads", "1"});
    REQUIRE(r.code == kExitOk);
    CHECK_THAT(r.err, ContainsSubstring("track_to_pad_gap"));
    CHECK_THAT(r.err, ContainsSubstring("min_via_size"));
    CHECK_THAT(r.err, !ContainsSubstring("board_clearance"));
    const std::string rep_text = d.read("rep.json");
    CHECK_THAT(rep_text, ContainsSubstring("track_to_pad_gap"));
    CHECK_THAT(rep_text, ContainsSubstring("min_via_size"));

    // Additional rule kinds: layer clause, simple net selector, edge/hole floors, max bound,
    // unconditional track_width, unknown constraint, syntax error, assertion, ignore.
    const std::string dru_extra = R"((version 1)
(rule "ignored_rule" (severity ignore) (constraint via_diameter (min 1.0mm)))
(rule "edge_gap" (constraint edge_clearance (min 0.6mm)))
(rule "hole_gap" (constraint hole_clearance (min 0.4mm)))
(rule "h2h_gap" (constraint hole_to_hole (min 0.45mm)))
(rule "all_width" (constraint track_width (min 0.3mm)))
(rule "max_width" (constraint track_width (min 0.2mm) (max 0.5mm)))
(rule "front_only" (layer "F.Cu") (constraint clearance (min 0.25mm)))
(rule "sig_wide" (condition "A.NetName == 'SIG'") (constraint track_width (min 0.35mm)))
(rule "cls_clr" (condition "A.NetClass == 'Default'") (constraint clearance (min 0.25mm)))
(rule "bad_assert" (constraint assertion "A.NetName != ''"))
(rule "unknown_kind" (constraint not_a_kicad_rule (min 0.1mm)))
)";
    RouterOptions extra_opt;
    extra_opt.edge_clearance_um = 600.0;
    extra_opt.hole_clearance_um = 400.0;
    extra_opt.hole_to_hole_um = 450.0;
    RuleFloor sig_floor;
    sig_floor.target = RuleFloor::Target::Net;
    sig_floor.pattern = "SIG";
    sig_floor.width = 350.0;
    const DsnCustomRuleReport rep_extra = analyze_dsn_custom_rules(dru_extra, b, extra_opt, {sig_floor});
    CHECK(rep_extra.unreached_rule_names ==
          std::vector<std::string>{"bad_assert", "unknown_kind", "all_width", "max_width", "front_only", "cls_clr"});

    // Unmet board floors and malformed DRU text report clear messages.
    const DsnCustomRuleReport rep_unmet = analyze_dsn_custom_rules(dru_extra, b, RouterOptions{});
    CHECK(std::find(rep_unmet.unreached_rule_names.begin(), rep_unmet.unreached_rule_names.end(), "edge_gap") !=
          rep_unmet.unreached_rule_names.end());
    CHECK(std::find(rep_unmet.unreached_rule_names.begin(), rep_unmet.unreached_rule_names.end(), "hole_gap") !=
          rep_unmet.unreached_rule_names.end());
    CHECK(std::find(rep_unmet.unreached_rule_names.begin(), rep_unmet.unreached_rule_names.end(), "h2h_gap") !=
          rep_unmet.unreached_rule_names.end());
    const DsnCustomRuleReport rep_syntax = analyze_dsn_custom_rules("(rule \"broken\"", b, RouterOptions{});
    CHECK_FALSE(rep_syntax.file_error.empty());
    CHECK_FALSE(rep_syntax.messages.empty());
}

// ---------------------------------------------------------------------------
// Fault 4: Invalid plane window (src/dsn_reader.cpp)
// ---------------------------------------------------------------------------

TEST_CASE("item385: zero-area plane window is ignored safely with position; damaged window stops",
          "[item385][dsn]") {
    // Reduced i2c-moist-sensor case: KiCad exports a 2-vertex degenerate cutout on In2.Cu.
    krtest::BoardSpec reduced;
    reduced.layers = 4;
    reduced.w = 20000;
    reduced.h = 20000;
    reduced.comps = {{"SMD1", "U1", 4000, 10000}, {"SMD1", "U2", 16000, 10000}, {"TP1", "G1", 10000, 4000}};
    reduced.nets = {{"GND", {"G1-1"}}, {"SIG", {"U1-1", "U2-1"}}};
    reduced.extra_structure =
        "    (plane GND (polygon In2.Cu 0  1000 1000  19000 1000  19000 19000  1000 19000  1000 1000)\n"
        "      (window (polygon In2.Cu 0  9700 5680  9700 9530  9700 5680))\n"
        "      (window (rect In2.Cu 5000 5000 5000 7000))\n"
        "    )\n";
    const Board b_ok = read_dsn(krtest::make_dsn(reduced));
    REQUIRE(b_ok.input.has_value());
    CHECK(eligibility(*b_ok.input, InputOperation::Route).allowed());
    REQUIRE(b_ok.planes.size() == 1);
    CHECK(b_ok.planes[0].windows.empty());
    bool warned_pos = false;
    for (const auto& w : b_ok.warnings) {
        if (w.find("GND") != std::string::npos && w.find("9.7") != std::string::npos &&
            w.find("5.68") != std::string::npos) {
            warned_pos = true;
        }
    }
    CHECK(warned_pos);

    RouterOptions opt;
    opt.threads = 1;
    const RouteResult res = route_board(b_ok, opt);
    CHECK(res.nets[b_ok.net_index("SIG")].complete());
    CHECK(verify_routes(b_ok, res, opt).empty());
    CHECK(krtest::copper_connected(b_ok, res, b_ok.net_index("SIG")));

    // Valid rect window and window listed before the outer polygon are read cleanly.
    krtest::BoardSpec rect_win = reduced;
    rect_win.extra_structure =
        "    (plane GND\n"
        "      (window (rect In2.Cu 6000 6000 8000 8000))\n"
        "      (polygon In2.Cu 0  1000 1000  19000 1000  19000 19000  1000 19000  1000 1000)\n"
        "    )\n";
    const Board b_rect = read_dsn(krtest::make_dsn(rect_win));
    CHECK(eligibility(*b_rect.input, InputOperation::Route).allowed());
    REQUIRE(b_rect.planes.size() == 1);
    REQUIRE(b_rect.planes[0].windows.size() == 1);
    CHECK(b_rect.planes[0].windows[0].size() == 4);

    // Damaged window (wrong layer): plane is not safe to ignore, so stop is kept with position.
    krtest::BoardSpec wrong_layer = reduced;
    wrong_layer.extra_structure =
        "    (plane GND (polygon In2.Cu 0  1000 1000  19000 1000  19000 19000  1000 19000  1000 1000)\n"
        "      (window (polygon F.Cu 0  4000 4000  6000 4000  6000 6000  4000 6000  4000 4000))\n"
        "    )\n";
    const Board b_wrong = read_dsn(krtest::make_dsn(wrong_layer));
    const auto check_wrong = eligibility(*b_wrong.input, InputOperation::Route);
    CHECK_FALSE(check_wrong.allowed());
    REQUIRE_FALSE(check_wrong.reasons.empty());
    CHECK_THAT(check_wrong.reasons.front().message, ContainsSubstring("F.Cu"));
    CHECK_THAT(check_wrong.reasons.front().message, ContainsSubstring("line"));

    // Damaged window (unsupported circle shape): plane is not safe to ignore, so stop is kept.
    krtest::BoardSpec bad_shape = reduced;
    bad_shape.extra_structure =
        "    (plane GND (polygon In2.Cu 0  1000 1000  19000 1000  19000 19000  1000 19000  1000 1000)\n"
        "      (window (circle In2.Cu 2000 5000 5000))\n"
        "    )\n";
    const Board b_bad = read_dsn(krtest::make_dsn(bad_shape));
    const auto check_bad = eligibility(*b_bad.input, InputOperation::Route);
    CHECK_FALSE(check_bad.allowed());
    REQUIRE_FALSE(check_bad.reasons.empty());
    CHECK_THAT(check_bad.reasons.front().message, ContainsSubstring("circle"));
    CHECK_THAT(check_bad.reasons.front().message, ContainsSubstring("line"));

    // Damaged empty polygon window and empty (window): stop is kept.
    krtest::BoardSpec empty_win = reduced;
    empty_win.extra_structure =
        "    (plane GND (polygon In2.Cu 0  1000 1000  19000 1000  19000 19000  1000 19000  1000 1000)\n"
        "      (window (polygon In2.Cu 0))\n"
        "      (window)\n"
        "    )\n";
    const Board b_empty = read_dsn(krtest::make_dsn(empty_win));
    CHECK_FALSE(eligibility(*b_empty.input, InputOperation::Route).allowed());

    // Damaged rect window on wrong layer: stop is kept.
    krtest::BoardSpec wrong_rect = reduced;
    wrong_rect.extra_structure =
        "    (plane GND (polygon In2.Cu 0  1000 1000  19000 1000  19000 19000  1000 19000  1000 1000)\n"
        "      (window (rect F.Cu 4000 4000 6000 6000))\n"
        "    )\n";
    CHECK_FALSE(eligibility(*read_dsn(krtest::make_dsn(wrong_rect)).input, InputOperation::Route).allowed());
}
