// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <numbers>
#include <set>
#include <string_view>

#include "kr/diff_pair_concentric.hpp"
#include "kr/diff_pair_inspector.hpp"
#include "kr/diff_pair_tuner.hpp"
#include "kr/place_route_loop.hpp"
#include "kicad_drc.hpp"
#include "route_checks.hpp"
#include "strict_json.hpp"

namespace {
using namespace kr;
using Catch::Approx;

constexpr auto dru = R"((version 1)
(rule "pair" (constraint diff_pair_gap (min 0.24mm) (max 0.26mm))
             (constraint diff_pair_uncoupled (max 0.05mm))))";
constexpr auto project = R"({"board":{"design_settings":{"rules":{"min_track_width":0.15}}}})";

struct Pair {
    KiCadPcb pcb;
    DiffPairIntent intent;
    KiCadDesignRules rules;
    KiCadEditSet edits;

    explicit Pair(bool opposite = false) {
        std::string text = R"((kicad_pcb (version 20260206) (generator "pcbnew")
          (general (thickness 1.6))
          (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
          (gr_rect (start 0 0) (end 30 30) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
          (footprint "Test:Source" (at 5 10) (layer "F.Cu")
            (property "Reference" "U1" (at 0 -1) (layer "F.SilkS"))
            (pad "1" smd circle (at 0 0.4) (size 0.15 0.15) (layers "F.Cu") (net "DP_P"))
            (pad "2" smd circle (at 0 0) (size 0.15 0.15) (layers "F.Cu") (net "DP_N")))
          (footprint "Test:Load" (layer "F.Cu")
            (property "Reference" "U2" (at 0 -1) (layer "F.SilkS"))
        )";
        text += opposite ? R"((at 25 20)
            (pad "1" smd circle (at 0 0.4) (size 0.15 0.15) (layers "F.Cu") (net "DP_P"))
            (pad "2" smd circle (at 0 0) (size 0.15 0.15) (layers "F.Cu") (net "DP_N")))))"
                         : R"((at 15 20)
            (pad "1" smd circle (at 0 0) (size 0.15 0.15) (layers "F.Cu") (net "DP_P"))
            (pad "2" smd circle (at 0.4 0) (size 0.15 0.15) (layers "F.Cu") (net "DP_N")))))";
        pcb = read_kicad_pcb(text);
        intent.name = "DP";
        intent.net_p = "DP_P";
        intent.net_n = "DP_N";
        intent.preferred_width_um = 150;
        intent.preferred_gap_um = 250;
        rules = parse_kicad_project_rules(project);
        rules.custom_rules = parse_kicad_dru_rules(dru);
        for (bool p : {true, false}) {
            const double x = p ? 15000 : 15400;
            const double y = p ? 10400 : 10000;
            const double end = opposite && p ? 20400 : 20000;
            KiCadSegment s;
            s.net_name = p ? intent.net_p : intent.net_n;
            s.layer = "F.Cu";
            s.width_um = 150;
            s.start_um = {5000, y};
            auto line = [&](Vec2 point) {
                s.end_um = point;
                edits.add_segments.push_back(s);
                s.start_um = point;
            };
            line({x, y});
            line({x, end});
            if (opposite) line({25000, end});
        }
    }

    KiCadPcb apply(double radius, std::size_t count = 1) {
        const auto result = round_diff_pair_bends(pcb, intent, rules, edits, radius);
        INFO(result.refusal);
        REQUIRE(result.bends == count);
        const auto after = read_kicad_pcb(pcb.write_with_edits(edits));
        const auto report = inspect_diff_pair(after, intent, &rules);
        REQUIRE(report.polarity_preserved);
        CHECK(report.end_to_end_length_mismatch_um == result.signed_skew_um);
        REQUIRE(report.uncoupled_totals.size() == 1);
        CHECK(report.uncoupled_totals.front().check.status == CheckStatus::Pass);
        return after;
    }

    void refused(double radius, const std::string& cause) {
        const auto original = pcb.write_with_edits(edits);
        const auto result = round_diff_pair_bends(pcb, intent, rules, edits, radius);
        INFO(result.refusal);
        CHECK(result.bends == 0);
        CHECK(result.refusal.find(cause) != std::string::npos);
        CHECK(pcb.write_with_edits(edits) == original);
    }
};

void check_copper(const KiCadPcb& pcb, const KiCadDesignRules& rules) {
    auto board = build_verifier_board_from_kicad_pcb(pcb, extract_placement_board(pcb), &rules);
    RouteResult route;
    route.nets.resize(board.nets.size());
    auto flip = [](Vec2 v) { return Vec2{v.x, -v.y}; };
    for (const auto& v : pcb.vias) {
        const int index = static_cast<int>(board.vias.size());
        board.vias.push_back({"through", v.size_um, v.drill_um, 0, 1});
        route.nets.at(board.net_index(v.net_name)).vias.push_back({index, flip(v.position_um)});
    }
    for (const auto& s : pcb.segments)
        route.nets.at(board.net_index(s.net_name)).wires.push_back(
            {board.layer_index(s.layer), s.width_um, {flip(s.start_um), flip(s.end_um)}});
    for (const auto& a : pcb.arcs) {
        route.nets.at(board.net_index(a.net_name)).arcs.push_back(
            {board.layer_index(a.layer), a.width_um, flip(a.start_um), flip(a.mid_um), flip(a.end_um)});
        for (Vec2 end : {a.start_um, a.end_um}) {
            const auto tracks = pcb.segments_on_net(a.net_name);
            CHECK(std::count_if(tracks.begin(), tracks.end(), [&](const auto* s) {
                return s->layer == a.layer && (norm(s->start_um - end) == 0 || norm(s->end_um - end) == 0);
            }) == 1);
        }
    }
    CHECK(verify_routes(board, route, {}).empty());
    for (const auto* name : {"DP_P", "DP_N"})
        CHECK(krtest::copper_connected(board, route, board.net_index(name)));
}

TEST_CASE("A quarter turn preserves the full gap at the KiCad radius limit", "[concentric][item570]") {
    Pair pair;
    const auto after = pair.apply(600);
    REQUIRE(after.arcs.size() == 2);
    const auto& p = after.arcs[0];
    const auto& n = after.arcs[1];
    CHECK(p.net_name == "DP_P");
    CHECK(n.net_name == "DP_N");
    CHECK(p.length_um() - n.length_um() == Approx(-400 * std::numbers::pi / 2).margin(0.003));
    const Vec2 center{14600, 10800};
    for (int i = 0; i <= 90; ++i) {
        const Vec2 a = p.point_at(i / 90.0), b = n.point_at(i / 90.0);
        CHECK(norm(a - center) == Approx(400).margin(0.002));
        CHECK(norm(b - center) == Approx(800).margin(0.002));
        CHECK(norm(a - b) - (p.width_um + n.width_um) / 2 == Approx(250).margin(0.002));
    }
    check_copper(after, pair.rules);
    pair.refused(600, "already contains arcs");
}

TEST_CASE("Opposite turns cancel signed arc skew on the native board", "[concentric][item570]") {
    Pair pair(true);
    pair.intent.budgets.skew_limit_um = 0.01;
    const auto after = pair.apply(1000, 2);
    REQUIRE(after.arcs.size() == 4);
    const auto& a = after.arcs;
    CHECK(a[0].length_um() - a[1].length_um() == Approx(-200 * std::numbers::pi).margin(0.003));
    CHECK(a[2].length_um() - a[3].length_um() == Approx(200 * std::numbers::pi).margin(0.003));
    check_copper(after, pair.rules);
}

TEST_CASE("The optional step accepts a miter from the joint pair router", "[concentric][item570]") {
    Pair pair;
    pair.rules.custom_rules.clear();
    KiCadNetClass defaults;
    defaults.name = "Default";
    defaults.clearance_um = 100;
    pair.rules.net_classes.push_back(defaults);
    DiffPairRouteOptions options;
    options.use_kicad_default_floors = false;
    const auto routed = route_diff_pairs(pair.pcb, {pair.intent}, pair.rules, options);
    REQUIRE(routed.all_routed);
    CHECK(routed.edits.add_arcs.empty());
    auto trial = routed.edits;
    const auto result = round_diff_pair_bends(pair.pcb, pair.intent, pair.rules, trial, 650, options);
    INFO(result.refusal);
    REQUIRE(result.bends == 1);
    const auto after = read_kicad_pcb(pair.pcb.write_with_edits(trial));
    REQUIRE(after.arcs.size() == 2);
    CHECK(after.arcs[0].length_um() - after.arcs[1].length_um() == Approx(-100 * std::numbers::pi).margin(0.005));
    check_copper(after, pair.rules);
    CHECK(pair.pcb.write_with_edits(routed.edits) == routed.routed_pcb_text);
}

TEST_CASE("Paired vias retain their positions and straight entries", "[concentric][item570]") {
    Pair pair;
    auto text = pair.pcb.serialize();
    auto pos = text.find("Test:Load");
    for (int i = 0; i < 2; ++i) {
        pos = text.find("(layers \"F.Cu\")", pos);
        REQUIRE(pos != std::string::npos);
        text.replace(pos, std::string_view("(layers \"F.Cu\")").size(), "(layers \"B.Cu\")");
    }
    pair.pcb = read_kicad_pcb(text);
    for (std::size_t i : {1, 3}) {
        auto tail = pair.edits.add_segments[i];
        tail.layer = "B.Cu";
        tail.start_um.y = 17000;
        pair.edits.add_segments[i].end_um = tail.start_um;
        pair.edits.add_segments.push_back(tail);
        KiCadVia v;
        v.net_name = tail.net_name;
        v.position_um = tail.start_um;
        v.size_um = 190;
        v.drill_um = 80;
        v.start_layer = "F.Cu";
        v.end_layer = "B.Cu";
        pair.edits.add_vias.push_back(v);
    }
    const auto after = pair.apply(1000);
    REQUIRE(after.vias.size() == 2);
    for (std::size_t i = 0; i < after.vias.size(); ++i) {
        CHECK(norm(after.vias[i].position_um - pair.edits.add_vias[i].position_um) == 0);
        CHECK(after.vias[i].net_name == pair.edits.add_vias[i].net_name);
        CHECK(after.arcs[i].layer == "F.Cu");
    }
    check_copper(after, pair.rules);
}

TEST_CASE("Both legs survive a rejected bend byte for byte", "[concentric][item570]") {
    Pair pair;
    auto& s = pair.edits.add_segments;
    SECTION("One nanometer below the KiCad radius limit") { pair.refused(599.999, "radius"); }
    SECTION("Invalid radius") { pair.refused(0, "Invalid radius"); }
    SECTION("No room for the straight entry") { pair.refused(9900, "straight"); }
    SECTION("A width transition") { s[3].width_um = 130; pair.refused(800, "No matching"); }
    SECTION("Different layer") { s[3].layer = "B.Cu"; pair.refused(800, "No matching"); }
    SECTION("Locked track") { s[1].locked = true; pair.refused(800, "Protected"); }
    SECTION("Tuning pattern member") { s[0].uuid = "tuned"; pair.refused(800, "Protected"); }
    SECTION("Tuner metadata") {
        TunedSpanMetadata span;
        span.tuned_net = pair.intent.net_p;
        span.pair_name = pair.intent.name;
        span.tuned_leg = "P";
        span.layer = "F.Cu";
        span.locked_segment_uuids = {"tuned"};
        KiCadEditSet metadata;
        metadata.upsert_properties.push_back(encode_tuned_spans_property({span}));
        pair.pcb = read_kicad_pcb(pair.pcb.write_with_edits(metadata));
        pair.refused(800, "tuned");
    }
    SECTION("Locked via") {
        KiCadVia via;
        via.locked = true;
        via.net_name = pair.intent.net_n;
        via.start_layer = "F.Cu";
        via.end_layer = "B.Cu";
        via.size_um = 500;
        via.drill_um = 250;
        pair.edits.add_vias.push_back(via);
        pair.refused(800, "Locked via");
    }
    SECTION("Branch") {
        auto branch = s.front();
        branch.start_um = {8000, 10400};
        branch.end_um = {8000, 13000};
        s.push_back(branch);
        pair.refused(800, "contacts");
    }
    SECTION("Open end") { s[3].end_um.y -= 1000; pair.refused(800, "contacts"); }
    SECTION("The topology tolerance hides a track end one nanometer from its mate") {
        auto first = s.front();
        first.end_um.x = 8000;
        s.front().start_um.x = 8000.001;
        s.insert(s.begin(), first);
        pair.refused(800, "contacts");
    }
    SECTION("Existing copper") {
        pair.pcb = read_kicad_pcb(pair.pcb.write_with_edits(pair.edits));
        pair.refused(800, "new");
    }
    SECTION("Gap maximum") {
        pair.intent.max_gap_um = 245;
        pair.refused(800, "gap");
    }
    SECTION("Signed skew budget") {
        pair.intent.budgets.skew_limit_um = 620;
        pair.refused(800, "skew");
    }
    SECTION("Longest run") {
        s[0].start_um.x += 60;
        pair.intent.budgets.uncoupled_length_limit_um = 30;
        pair.refused(800, "run");
    }
    SECTION("KiCad total") {
        std::swap(pair.intent.net_p, pair.intent.net_n);
        pair.refused(800, "total uncoupled length");
    }
    SECTION("Foreign copper blocks the outer arc only") {
        pair.rules.custom_rules.clear();
        // The outer arc passes through (14.4042, 10.9958). The obstacle
        // clears both original miters and the inner arc.
        KiCadEditSet obstacle;
        auto track = s.front();
        track.net_name = "BLOCK";
        track.start_um = {14400, 10990};
        track.end_um = {14430, 11020};
        track.width_um = 100;
        obstacle.add_segments.push_back(track);
        pair.pcb = read_kicad_pcb(pair.pcb.write_with_edits(obstacle));
        for (const auto& original : s)
            CHECK(dist_segment_segment(original.start_um, original.end_um, track.start_um, track.end_um) >
                  210 + (original.width_um + track.width_um) / 2);
        pair.refused(3200, "clearance");
    }
    SECTION("An existing arc blocks the new copper") {
        pair.rules.custom_rules.clear();
        KiCadArc arc;
        arc.layer = "F.Cu";
        arc.net_name = "OTHER";
        arc.start_um = {14300, 11000};
        arc.mid_um = {14400, 10900};
        arc.end_um = {14500, 11000};
        arc.width_um = 100;
        pair.edits.add_arcs.push_back(arc);
        pair.refused(3200, "clearance");
    }
    SECTION("A saved zone fill blocks the new copper") {
        auto text = pair.pcb.serialize();
        text.insert(text.rfind(')'), R"((zone (net "GND") (layer "F.Cu")
            (polygon (pts (xy 14.3 10.9) (xy 14.5 10.9) (xy 14.5 11.1) (xy 14.3 11.1)))
            (filled_polygon (layer "F.Cu")
                (pts (xy 14.3 10.9) (xy 14.5 10.9) (xy 14.5 11.1) (xy 14.3 11.1)))))");
        pair.pcb = read_kicad_pcb(text);
        pair.refused(3200, "clearance");
    }
    SECTION("A plan keepout blocks the new copper") {
        Board board;
        board.layers = {{"F.Cu"}, {"B.Cu"}};
        board.nets.resize(2);
        board.nets[0].name = "DP_P";
        board.nets[1].name = "DP_N";
        Keepout ko;
        ko.shape = Shape::circle({14400, -11000}, 50);
        board.keepouts.push_back(ko);
        DiffPairRouteOptions options;
        options.routing_board = &board;
        const auto original = pair.pcb.write_with_edits(pair.edits);
        const auto result = round_diff_pair_bends(pair.pcb, pair.intent, pair.rules, pair.edits, 3200, options);
        CHECK(result.refusal.find("clearance") != std::string::npos);
        CHECK(pair.pcb.write_with_edits(pair.edits) == original);
    }
}

TEST_CASE("KiCad checks the projected arcs and all track ends", "[concentric][item570][live]") {
    const auto cli = krtest::find_kicad_cli();
    if (cli.empty()) {
        REQUIRE_FALSE(krtest::require_live_kicad());
        SKIP("KiCad CLI unavailable");
    }
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() /
        ("kr-pair-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    REQUIRE(fs::create_directory(dir));
    const auto path = (dir / "pair.kicad_pcb").string();
    const auto output = (dir / "drc.json").string();
    std::ofstream(dir / "pair.kicad_dru") << dru;
    std::ofstream(dir / "pair.kicad_pro") << project;
    auto findings = [&](const std::string& text) {
        std::ofstream(path) << text;
        const auto cmd = "\"" + cli + "\" pcb drc --all-track-errors --severity-all --format json --output \"" +
                         output + "\" \"" + path + "\"";
        REQUIRE(krtest::run_cmd_quiet(cmd) == 0);
        std::ifstream input(output);
        const std::string data{std::istreambuf_iterator<char>(input), {}};
        detail::JsonValue report;
        std::string error;
        INFO(data);
        REQUIRE(detail::StrictJsonParser(data).parse(report, error));
        REQUIRE(report.obj_val.at("unconnected_items").arr_val.empty());
        std::multiset<std::string> types;
        for (const auto& issue : report.obj_val.at("violations").arr_val)
            types.insert(issue.obj_val.at("type").str_val);
        CHECK_FALSE(types.contains("track_dangling"));
        return types;
    };
    Pair pair;
    const std::string total = "diff_pair_uncoupled_length_too_long";
    const auto before = findings(pair.pcb.write_with_edits(pair.edits));
    const auto good = findings(pair.apply(600).serialize());
    CHECK_FALSE(good.contains(total));
    for (const auto& type : good) CHECK(type == "lib_footprint_issues");
    CHECK(std::includes(before.begin(), before.end(), good.begin(), good.end()));

    // Independent negative control with 0.3 and 0.7 mm radii. Confirm that
    // the live rule actually ran, even if the CLI returned success.
    for (std::size_t i = 0; i < 2; ++i) {
        auto& a = pair.edits.add_arcs[i];
        const double diagonal = (i == 0 ? 300. : 700.) / std::sqrt(2.);
        a.start_um.x = 14700;
        a.end_um.y = 10700;
        a.mid_um = {14700 + diagonal, 10700 - diagonal};
        pair.edits.add_segments[2 * i].end_um = a.start_um;
        pair.edits.add_segments[2 * i + 1].start_um = a.end_um;
    }
    const auto bad = pair.pcb.write_with_edits(pair.edits);
    CHECK(findings(bad).contains(total));
    const auto report = inspect_diff_pair(read_kicad_pcb(bad), pair.intent, &pair.rules);
    CHECK(report.uncoupled_totals.at(0).total_um == Approx(350 * std::numbers::pi).margin(0.01));
    fs::remove_all(dir);
}

}  // namespace
