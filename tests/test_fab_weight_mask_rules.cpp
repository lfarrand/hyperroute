// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <limits>
#include <random>
#include <sstream>
#include <tuple>

#include "kr/audit_report.hpp"
#include "kr/cli.hpp"
#include "kr/fab_weight_mask_rules.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/ses_writer.hpp"
#include "fixtures.hpp"
#include "route_checks.hpp"

using namespace kr;

namespace {

constexpr auto jlc = "jlcpcb_2l_standard";

std::string stack(std::string thickness_mm, std::string color = "Green") {
    return "(stackup (layer \"F.Mask\" (type \"Top Solder Mask\") (color \"" + color +
           "\")) (layer \"F.Cu\" (type \"copper\") (thickness " + thickness_mm +
           ")) (layer \"B.Cu\" (type \"copper\") (thickness " + thickness_mm +
           ")) (layer \"B.Mask\" (type \"Bottom Solder Mask\") (color \"White\")))";
}

std::string board(std::string items, std::string stackup = "") {
    return R"((kicad_pcb (version 20241229) (generator "test") (general (thickness 1.6))
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (1 "F.Mask" user) (3 "B.Mask" user) (25 "Edge.Cuts" user))
 (setup (pad_to_mask_clearance 0) )" + stackup + R"()
 (net 0 "") (net 1 "A") (net 2 "B")
 (gr_rect (start 0 0) (end 20 20) (stroke (width 0.05) (type solid)) (fill none) (layer "Edge.Cuts"))
 )" + items + ")";
}

std::string hole(std::string diameter) {
    return R"((footprint "J" (layer "F.Cu") (at 10 10) (property "Reference" "J1" (at 0 0) (layer "F.SilkS"))
 (pad "1" thru_hole circle (at 0 0) (size )" + diameter + " " + diameter +
        R"() (drill 0.6) (layers "*.Cu" "*.Mask") (net 1 "A"))))";
}

constexpr auto trace = R"((segment (start 4 4) (end 8 4) (width 0.15) (layer "F.Cu") (net 1)))";

bool has(const FabProfileAuditReport& report, std::string_view code, double limit) {
    return std::any_of(report.hard_limit_findings.begin(), report.hard_limit_findings.end(),
                       [&](const auto& f) { return f.code == code && f.limit_um == limit; });
}

FabProfileAuditReport check(const std::string& text, std::optional<double> oz = {}) {
    const auto pcb = read_kicad_pcb(text);
    auto selected = select_fab_weight_mask_rules(pcb, jlc, {oz});
    return audit_weighted_fab_profile(pcb, *lookup_fab_capability_profile(jlc), selected);
}

}  // namespace

TEST_CASE("fab weight: BASIC standard uses the exact starting foil", "[item331][foil]") {
    const double weights[] = {0.5, 1, 2, 3};
    const double outside[] = {120, 180, 275, 390};
    const double inside[] = {100, 120, 180, 250};
    for (int i = 0; i < 4; ++i) {
        const auto row = fab_layer_rules("wuerth_basic", "B.Cu", weights[i]);
        CHECK(row.spacing.minimum_um == outside[i]);
        CHECK(row.date == "2023-04");
        CHECK(row.source.ends_with("basic-design-rules-0423-cbt-en.pdf"));
        CHECK(fab_layer_rules("wuerth_basic", "In1.Cu", weights[i]).spacing.minimum_um == inside[i]);
        CHECK_FALSE(row.mask_bridge.minimum_um);
    }
    for (const auto* id : {jlc, "wuerth_basic", "oshpark_4l", "unknown"}) {
        for (double oz : {1.5, 4.0, 1.00001, -1.0, std::numeric_limits<double>::infinity()}) {
            const auto r = fab_layer_rules(id, "F.Cu", oz, "green");
            CHECK(r.width.evaluate(500) == FabMargin::Unknown);
            CHECK_FALSE(r.spacing.minimum_um);
            CHECK_FALSE(r.mask_bridge.minimum_um);
        }
    }
}

TEST_CASE("fab weight: service and mask are independent conditions", "[item331][foil]") {
    for (const auto* color : {"Green", "RED", "yellow", "blue", "Purple"}) {
        CHECK(fab_layer_rules(jlc, "F.Cu", 1, color).mask_bridge.evaluate(110) == FabMargin::Pass);
        CHECK(fab_layer_rules(jlc, "F.Cu", 2, color).mask_bridge.minimum_um == 200);
    }
    for (const auto* color : {"Black", "White"}) {
        auto bridge = fab_layer_rules(jlc, "B.Cu", 1, color).mask_bridge;
        CHECK(bridge.evaluate(110) == FabMargin::Fail);
        CHECK(bridge.evaluate(130) == FabMargin::Pass);
        bridge = fab_layer_rules(jlc, "B.Cu", 2, color).mask_bridge;
        CHECK(bridge.evaluate(199) == FabMargin::Fail);
        CHECK(bridge.evaluate(200) == FabMargin::Pass);
    }
    CHECK_FALSE(fab_layer_rules(jlc, "F.Cu", 2, "orange").mask_bridge.minimum_um);
    CHECK_FALSE(fab_layer_rules("jlcpcb_2l_2oz", "F.Cu", 1).width.minimum_um);
    CHECK_FALSE(fab_layer_rules("jlcpcb_8l_hdi", "F.Cu", 1).width.minimum_um);
    CHECK(fab_layer_rules("oshpark_2l", "B.Cu", 1).width.minimum_um == 152.4);
    CHECK(fab_layer_rules("oshpark_4l", "In1.Cu", 0.5).width.minimum_um == 127);
    CHECK(fab_layer_rules("2026-standard-multilayer", "F.Cu", 2).pth_ring.minimum_um == 254);
    CHECK(fab_layer_rules("jlcpcb_6l_standard", "In1.Cu", 2).spacing.minimum_um == 150);
    CHECK(fab_layer_rules("jlcpcb_4l_standard", "F.Cu", 1).pth_ring.recommended_um == 200);
}

TEST_CASE("fab weight: stackup preserves side, inner foil and explicit thickness", "[item331][foil]") {
    auto text = board("", stack("0.07", "Black"));
    text.insert(text.find("(2 \"B.Cu\""), "(4 \"In1.Cu\" signal) ");
    text.insert(text.find("(layer \"B.Cu\""), "(layer \"In1.Cu\" (type \"copper\") (thickness 0.0175)) ");
    const auto pcb = read_kicad_pcb(text);
    auto rows = select_fab_weight_mask_rules(pcb, "wuerth_basic", {1.0});
    REQUIRE(rows.layers.size() == 3);
    REQUIRE(rows.find("In1.Cu"));
    CHECK(rows.find("In1.Cu")->spacing.minimum_um == 100);
    CHECK(rows.find("F.Cu")->copper_weight_oz == 2);
    CHECK_FALSE(rows.find("F.Cu")->supplied);
    CHECK(rows.find("F.Cu")->mask_color == "black");
    CHECK(rows.find("B.Cu")->mask_color == "white");
    CHECK_FALSE(rows.find("In2.Cu"));
    CHECK_FALSE(check(board(trace, stack("0.0525")), 1).hard_limits_passed());
    auto osh = select_fab_weight_mask_rules(read_kicad_pcb(board("", stack("0.0356"))), "oshpark_2l");
    CHECK(osh.find("F.Cu")->width.minimum_um == 152.4);
}

TEST_CASE("fab weight: 150 um width, spacing and a 200 um ring on the same board", "[item331][foil]") {
    const auto items = hole("1.0") + trace +
        R"((segment (start 4 4.30) (end 8 4.30) (width 0.15) (layer "F.Cu") (net 2)))";
    CHECK(check(board(items, stack("0.035"))).hard_limits_passed());
    auto heavy = check(board(items, stack("0.07")), 1);
    CHECK(heavy.profile.id == "jlcpcb_2l_2oz");
    CHECK(has(heavy, "below_min_track_width", 160));
    CHECK(has(heavy, "copper_spacing_violation", 160));
    CHECK(has(heavy, "below_min_pth_annular_ring", 254));
    CHECK(heavy.board_limit_failures() == 4);
    CHECK(check(board(R"((segment (start 4 4) (end 8 4) (width 0.16) (layer "F.Cu") (net 1)))"), 2)
              .hard_limits_passed());
    const auto unknown = check(board(trace));
    CHECK_FALSE(unknown.hard_limits_passed());
    CHECK(unknown.unverified_board_limits == std::vector<std::string>{"copper_weight"});
    CHECK(check(board(trace), 1).hard_limits_passed());
    CHECK(has(check(board(trace), 2), "below_min_track_width", 160));
}

TEST_CASE("fab weight: multilayer limits require a consistent process", "[item331][foil]") {
    auto text = board(hole("1.0"), stack("0.07"));
    text.insert(text.find("(2 \"B.Cu\""), "(4 \"In1.Cu\" signal) (6 \"In2.Cu\" signal) ");
    const auto pcb = read_kicad_pcb(text);
    const auto four = lookup_fab_capability_profile("jlcpcb_4l_standard").value();
    auto mixed = select_fab_weight_mask_rules(pcb, four.id, {1});
    CHECK_FALSE(audit_weighted_fab_profile(pcb, four, mixed).hard_limits_passed());
    auto uniform = select_fab_weight_mask_rules(pcb, four.id, {2});
    const auto report = audit_weighted_fab_profile(pcb, four, uniform);
    CHECK(has(report, "below_min_pth_annular_ring", 254));
    CHECK(report.profile.min_track_width_um == 150);
    CHECK(report.profile.sources.front().conditions.find("2 oz") != std::string::npos);
    CHECK(audit_weighted_fab_profile(pcb, *lookup_fab_capability_profile(jlc), uniform).layer_mismatch);

    const auto osh = lookup_fab_capability_profile("oshpark_2l").value();
    const auto two = read_kicad_pcb(board(hole("1.0")));
    auto rows = select_fab_weight_mask_rules(two, osh.id, {1});
    const auto unverified = audit_weighted_fab_profile(two, osh, rows);
    CHECK_FALSE(unverified.hard_limits_passed());
    CHECK(unverified.unverified_board_limits == std::vector<std::string>{"min_pth_annular_ring"});
}

TEST_CASE("fab weight: only a minimum breach changes the ring verdict", "[item331][foil]") {
    for (const auto* diameter : {"0.94", "0.96", "1.0", "1.10", "1.12"}) {
        CAPTURE(diameter);
        const auto pcb = read_kicad_pcb(board(hole(diameter), stack("0.035")));
        auto selected = select_fab_weight_mask_rules(pcb, jlc);
        const auto report = audit_weighted_fab_profile(pcb, *lookup_fab_capability_profile(jlc), selected);
        const std::string d = diameter;
        CHECK(report.hard_limits_passed() == (d != "0.94"));
        CHECK(has(report, "below_min_pth_annular_ring", 180) == (d == "0.94"));
        const bool advisory = d == "0.96" || d == "1.0";
        REQUIRE(selected.warnings.size() == (advisory ? 1 : 0));
        if (advisory) {
            CHECK(selected.warnings[0].category == "warning");
            CHECK(selected.warnings[0].limit_um == 250);
            CHECK(selected.warnings[0].subject == "J1-1");
        }
    }
}

TEST_CASE("fab weight: generated openings use the selected face and mask expansion", "[item331]") {
    const std::string pads = R"((footprint "J" (layer "F.Cu") (at 10 10) (solder_mask_margin 0.05)
      (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu" "F.Mask") (net 1 "A"))
      (pad "2" smd rect (at 1.21 0) (size 1 1) (layers "F.Cu" "F.Mask") (net 2 "B"))))";
    BoardAuditOptions opt;
    opt.fab_weight_mask.emplace();
    opt.verdict_input.emplace();
    for (const auto* color : {"Green", "Black", "White", "Orange"}) {
        const auto report = audit_board(read_kicad_pcb(board(pads, stack("0.035", color))), nullptr, opt);
        const std::string c = color;
        const bool fail = c == "Black" || c == "White";
        CHECK(has(report.fab_profile, "below_min_mask_bridge", 130) == fail);
        CHECK(report.fab_profile.hard_limits_passed() == (c == "Green"));
        CHECK(format_board_audit_json(report).find("\"fab_weight_mask\"") != std::string::npos);
    }
    const auto heavy = audit_board(read_kicad_pcb(board(pads, stack("0.07"))), nullptr, opt);
    CHECK(has(heavy.fab_profile, "below_min_mask_bridge", 200));
}

TEST_CASE("fab weight: CLI no-stackup override, unknown and legacy report", "[item331]") {
    const auto file = std::filesystem::temp_directory_path() /
        ("kr-item331-" + std::to_string(std::random_device{}()) + ".kicad_pcb");
    REQUIRE((std::ofstream(file) << board(trace)).good());
    auto run = [&](std::vector<std::string> args, int expected, std::string_view message) {
        std::ostringstream out, err;
        const int rc = run_cli(args, out, err);
        CAPTURE(args, out.str(), err.str());
        CHECK(rc == expected);
        CHECK((out.str() + err.str()).find(message) != std::string::npos);
    };
    run({"--pcb-in", file.string(), "--audit-board"}, kExitOk, "verdict=complete-clean");
    run({"--pcb-in", file.string(), "--copper-weight", "auto"}, kExitPartial, "fab_unverified_limit=copper_weight");
    run({"--pcb-in", file.string(), "--copper-weight", "1"}, kExitOk, "fab_warnings=0");
    run({"--pcb-in", file.string(), "--copper-weight", "2"}, kExitDrcFailed, "verdict=drc-failed");
    run({"--pcb-in", file.string(), "--copper-weight", "1.5"}, kExitPartial, "verdict=incomplete");
    run({"--copper-weight", "0"}, kExitUsage, "positive weight");
    run({"--copper-weight", "2"}, kExitUsage, "read-only");
    CHECK(std::filesystem::remove(file));

    UnifiedAuditOptions opt;
    const auto pcb = read_kicad_pcb(board(hole("1.0"), stack("0.035")));
    const auto old = run_unified_board_audit(pcb, nullptr, opt);
    CHECK(format_unified_audit_json(old).find("\"fab_weight_mask\"") == std::string::npos);
    opt.board_audit.fab_weight_mask.emplace();
    const auto result = run_unified_board_audit(pcb, nullptr, opt);
    CHECK(result.verdict.exit_code == old.verdict.exit_code);
    CHECK(result.verdict.exit_code == kExitOk);
    CHECK(format_unified_audit_json(result).find("below_recommended_pth_annular_ring") != std::string::npos);
    const auto missing = run_unified_board_audit(read_kicad_pcb(board(trace)), nullptr, opt);
    CHECK(format_unified_audit_json(missing).find("\"copper_status\":\"unknown\"") != std::string::npos);
}

TEST_CASE("fab weight: exact width and gap thresholds on both sides of 160 um", "[item331][foil]") {
    for (const auto* foil : {"0.035", "0.07"}) {
        for (int width : {159, 160, 161}) {
            for (int gap : {159, 160, 161}) {
                CAPTURE(foil, width, gap);
                std::ostringstream lines;
                for (int i = 0; i < 2; ++i)
                    lines << "(segment (start 4 " << 4 + i * (width + gap) * 0.001 << ") (end 8 "
                          << 4 + i * (width + gap) * 0.001 << ") (width " << width * 0.001
                          << ") (layer \"B.Cu\") (net " << i + 1 << "))";
                const auto report = check(board(lines.str(), stack(foil)));
                const bool heavy = std::string_view(foil) == "0.07";
                CHECK(has(report, "below_min_track_width", 160) == (heavy && width < 160));
                CHECK(has(report, "copper_spacing_violation", 160) == (heavy && gap < 160));
                CHECK(report.hard_limits_passed() == (!heavy || (width >= 160 && gap >= 160)));
            }
        }
    }
}

TEST_CASE("fab margins: outer component hole and via ring warnings keep the minimum verdict", "[item331]") {
    const auto profile = lookup_fab_capability_profile(jlc).value();
    const auto items = [](std::string y, std::string via) {
        return hole("0.96") + "(segment (start 8 " + y + ") (end 12 " + y +
            ") (width 0.1) (layer \"B.Cu\") (net 2)) (via (at 3 3) (size " + via +
            ") (drill 0.20) (layers \"F.Cu\" \"B.Cu\") (net 1))";
    };
    for (const auto& [y, size, fail, warn] :
         {std::tuple{"10.629", "0.298", true, false}, {"10.63", "0.3", false, true},
          {"10.67", "0.32", false, true}, {"10.7", "0.35", false, false}}) {
        CAPTURE(y, size);
        auto pcb = read_kicad_pcb(board(items(y, size), stack("0.035")));
        auto rows = select_fab_weight_mask_rules(pcb, profile.id);
        const auto report = audit_weighted_fab_profile(pcb, profile, rows);
        CHECK(has(report, "pth_to_copper_outer", 280) == fail);
        CHECK(has(report, "below_min_via_annular_ring", 50) == fail);
        CHECK(report.hard_limits_passed() == !fail);
        CHECK(report.profile.pth_to_copper_outer_um == 280);
        CHECK(report.profile.min_via_annular_ring_um == 50);
        const auto warning = [&](std::string_view code, double limit) {
            return std::any_of(rows.warnings.begin(), rows.warnings.end(), [&](const auto& f) {
                return f.category == "warning" && f.code == code && f.limit_um == limit;
            });
        };
        CHECK(warning("below_recommended_pth_to_copper_outer", 350) == warn);
        CHECK(warning("below_recommended_via_annular_ring", 75) == warn);
        CHECK(warning("below_recommended_pth_annular_ring", 250));
        BoardAuditOptions options;
        options.fab_weight_mask.emplace();
        const auto json = format_board_audit_json(audit_board(pcb, nullptr, options));
        CHECK(json == format_board_audit_json(audit_board(pcb, nullptr, options)));
        CHECK(json.find("\"recommended_via_ring_um\":75") != std::string::npos);
    }
}

TEST_CASE("fab margins: optional width, spacing and mask recommendations are independent", "[item331]") {
    const auto pcb = read_kicad_pcb(board(std::string(trace) +
        R"((segment (start 4 4.30) (end 8 4.30) (width 0.15) (layer "F.Cu") (net 2)))", stack("0.035")));
    auto selected = select_fab_weight_mask_rules(pcb, jlc);
    for (auto& row : selected.layers) {
        row.width.recommended_um = 160;
        row.spacing.recommended_um = 170;
    }
    selected.find("F.Cu")->mask_bridge.recommended_um = 120;
    auto& mask = selected.mask_findings.emplace_back();
    mask.code = "below_min_mask_bridge";
    mask.layer = "F.Mask";
    mask.limit_um = 120;
    mask.measured_um = 110;
    const auto profile = lookup_fab_capability_profile(jlc).value();
    for (int pass = 0; pass < 2; ++pass) {
        const auto report = audit_weighted_fab_profile(pcb, profile, selected);
        CHECK(report.hard_limits_passed());
        CHECK(report.profile.min_copper_spacing_um == 100);
        CHECK(report.profile.min_track_width_um == 100);
        REQUIRE(selected.warnings.size() == 4);
        CHECK(selected.warnings.back().code == "below_recommended_mask_bridge");
    }
    mask.measured_um = 120 - 0.00005;
    CHECK(audit_weighted_fab_profile(pcb, profile, selected).hard_limits_passed());
    CHECK(selected.warnings.size() == 3);
    mask.measured_um = 99;
    CHECK(has(audit_weighted_fab_profile(pcb, profile, selected), "below_min_mask_bridge", 100));
    CHECK(selected.warnings.size() == 3);
}

TEST_CASE("fab margins: preserve the first tree while a smaller via ring connects its last pad", "[item331]") {
    krtest::BoardSpec spec;
    spec.comps = {{"SMD1", "A", 2000, 5000}, {"SMD1", "B", 6000, 5000}, {"SMD1", "C", 17000, 5000, "back"}};
    spec.nets = {{"T", {"A-1", "B-1", "C-1"}}};
    auto b = read_dsn(krtest::make_dsn(spec));
    const auto pcb = read_kicad_pcb(board("", stack("0.035")));
    const auto profile = lookup_fab_capability_profile(jlc).value();
    const int net = b.net_index("T");
    REQUIRE(net >= 0);
    REQUIRE(b.nets[net].via >= 0);
    auto& via = b.vias[b.nets[net].via];
    via.drill = 300;
    via.diameter = 420;
    RouterOptions options;
    options.grid_um = 100;
    options.threads = 1;
    auto session = [&](const RouteResult& routes) {
        std::ostringstream text;
        write_ses(text, b, routes, "test", "test.dsn");
        return text.str();
    };
    const auto baseline = session(route_board(b, options));
    auto no_via = b;
    no_via.nets[net].via = -1;
    const auto first = route_board(no_via, options);
    REQUIRE(first.connections_routed == 1);
    REQUIRE_FALSE(first.nets[net].wires.empty());
    const auto result = route_with_fab_margins(b, pcb, options, profile);
    REQUIRE(result.connections_routed == 2);
    CHECK(result.connections_existing == 0);
    CHECK(result.nets_complete == 1);
    CHECK(verify_routes(b, result, options).empty());
    CHECK(krtest::copper_connected(b, result, net));
    REQUIRE_FALSE(result.nets[net].vias.empty());
    REQUIRE(result.nets[net].wires.size() >= first.nets[net].wires.size());
    for (std::size_t i = 0; i < first.nets[net].wires.size(); ++i) {
        const auto& kept = result.nets[net].wires[i];
        const auto& original = first.nets[net].wires[i];
        CHECK(kept.layer == original.layer);
        CHECK(kept.width == original.width);
        REQUIRE(kept.pts.size() == original.pts.size());
        for (std::size_t j = 0; j < kept.pts.size(); ++j) CHECK(norm(kept.pts[j] - original.pts[j]) == 0);
    }
    CHECK(session(route_board(b, options)) == baseline);
    options.threads = 2;
    CHECK(session(route_with_fab_margins(b, pcb, options, profile)) == session(result));
    via.diameter = 398;
    const auto below = route_with_fab_margins(b, pcb, options, profile);
    CHECK(below.connections_routed == 1);
    CHECK(below.nets[net].vias.empty());
    CHECK_FALSE(krtest::copper_connected(b, below, net));
    via.diameter = 450;
    CHECK(session(route_with_fab_margins(b, pcb, options, profile)) == session(route_board(b, options)));
    auto different = b;
    different.layers.push_back({"In1.Cu"});
    different.layers.push_back({"In2.Cu"});
    CHECK_THROWS_AS(route_with_fab_margins(different, pcb, options, *lookup_fab_capability_profile("jlcpcb_4l_standard")),
                    std::invalid_argument);
    CHECK_THROWS_AS(route_with_fab_margins(b, pcb, options, *lookup_fab_capability_profile("oshpark_2l")),
                    std::invalid_argument);
    CHECK_THROWS_AS(route_with_fab_margins(b, pcb, options, *lookup_fab_capability_profile("jlcpcb_4l_standard")),
                    std::invalid_argument);
}

TEST_CASE("fab margins: preferred clearance is from the component hole wall", "[item331]") {
    krtest::BoardSpec spec;
    spec.with_via = false;
    spec.clearance = 100;
    spec.width = 100;
    spec.comps = {{"SMD1", "T1", 3000, 5000}, {"SMD1", "T2", 17000, 5000}};
    spec.nets = {{"T", {"T1-1", "T2-1"}}};
    auto b = read_dsn(krtest::make_dsn(spec));
    const int net = b.net_index("T");
    REQUIRE(net >= 0);
    const Vec2 center{10000, 5000};
    b.pads.push_back({"J1", "1", -1, center, {{-1, Shape::circle(center, 480)}}});
    auto pcb = read_kicad_pcb(board(hole("0.96"), stack("0.035")));
    pcb.footprints.front().pads.front().position_um = {10000, -5000};
    const auto profile = lookup_fab_capability_profile(jlc).value();
    RouterOptions options;
    options.grid_um = 25;
    options.hole_clearance_um = 250;
    auto gap = [&](const RouteResult& route) {
        REQUIRE(krtest::copper_connected(b, route, net));
        CHECK(verify_routes(b, route, options).empty());
        double distance = 1e6;
        for (const auto& w : route.nets[net].wires) {
            for (std::size_t i = 1; i < w.pts.size(); ++i)
                distance = std::min(distance, dist_point_segment(center, w.pts[i - 1], w.pts[i]) - 300 - w.width / 2);
        }
        return distance;
    };
    CHECK(gap(route_board(b, options)) < 350);
    CHECK(gap(route_with_fab_margins(b, pcb, options, profile)) >= 350);
    options.hole_clearance_um = 400;
    b.pad_clearances.push_back({"hole", -1, 400, {}, {Shape::circle(center, 300)}});
    CHECK(gap(route_with_fab_margins(b, pcb, options, profile)) >= 400);
}

TEST_CASE("fab margins: direct CLI route accepts the option and rejects missing board data", "[item331][cli]") {
    const auto dir = std::filesystem::temp_directory_path() /
        ("kr-331-route-" + std::to_string(std::random_device{}()));
    REQUIRE(std::filesystem::create_directory(dir));
    krtest::BoardSpec spec;
    spec.comps = {{"SMD1", "T1", 3000, 5000}, {"SMD1", "T2", 17000, 5000}};
    spec.nets = {{"T", {"T1-1", "T2-1"}}};
    const auto pcb = dir / "input.kicad_pcb";
    const auto dsn = dir / "input.dsn";
    const auto ses = dir / "output.ses";
    REQUIRE((std::ofstream(pcb) << board("", stack("0.035"))).good());
    REQUIRE((std::ofstream(dsn) << krtest::make_dsn(spec)).good());
    const auto run = [&](std::vector<std::string> args, int code) {
        std::ostringstream out, err;
        const int status = run_cli(args, out, err);
        CAPTURE(args, out.str(), err.str());
        CHECK(status == code);
    };
    std::vector<std::string> args{"--input", dsn.string(), "--output", ses.string(), "--fab-recommended"};
    run(args, kExitUsage);
    args.insert(args.end(), {"--pcb-in", pcb.string()});
    run(args, kExitOk);
    CHECK(std::filesystem::exists(ses));
    args.insert(args.end(), {"--fab-tier", "standard"});
    run(args, kExitUsage);
    std::filesystem::remove_all(dir);
}

TEST_CASE("fab margins: an independent drill failure survives a via ring warning", "[item331]") {
    const auto pcb = read_kicad_pcb(board(
        R"((via (at 3 3) (size 0.26) (drill 0.14) (layers "F.Cu" "B.Cu") (net 1)))", stack("0.035")));
    auto selected = select_fab_weight_mask_rules(pcb, jlc);
    const auto report = audit_weighted_fab_profile(pcb, *lookup_fab_capability_profile(jlc), selected);
    CHECK(has(report, "below_min_via_drill", 150));
    CHECK_FALSE(report.hard_limits_passed());
    REQUIRE(selected.warnings.size() == 1);
    CHECK(selected.warnings.front().code == "below_recommended_via_annular_ring");
}

TEST_CASE("fab margins: keep the preferred via and share the expansion budget", "[item331]") {
    krtest::BoardSpec spec;
    spec.comps = {{"SMD1", "J1", 2000, 2500}, {"SMD1", "J2", 16000, 2500, "back"},
                  {"SMD1", "J3", 2000, 7500}, {"SMD1", "J4", 16000, 7500, "back"}};
    spec.nets = {{"A", {"J1-1", "J2-1"}}, {"B", {"J3-1", "J4-1"}}};
    auto b = read_dsn(krtest::make_dsn(spec));
    const int a = b.net_index("A");
    const int other = b.net_index("B");
    b.nets[other].via = static_cast<int>(b.vias.size());
    b.vias.push_back({"Via[0-1]_400:300_um", 400, 300});
    const auto pcb = read_kicad_pcb(board("", stack("0.035")));
    const auto profile = lookup_fab_capability_profile(jlc).value();
    RouterOptions options;
    options.grid_um = 100;
    options.threads = 1;
    options.max_expansions = 10000000;
    auto preferred = b;
    preferred.nets[other].via = -1;
    const auto first = route_board(preferred, options);
    REQUIRE(first.connections_routed == 1);
    REQUIRE(first.nets[a].vias.size() == 1);
    const auto result = route_with_fab_margins(b, pcb, options, profile);
    REQUIRE(result.connections_routed == 2);
    CHECK(result.connections_existing == 0);
    REQUIRE(result.nets[a].vias.size() == 1);
    CHECK(result.nets[a].vias.front().padstack == first.nets[a].vias.front().padstack);
    CHECK(norm(result.nets[a].vias.front().pos - first.nets[a].vias.front().pos) == 0);
    REQUIRE(result.nets[other].vias.size() == 1);
    CHECK(result.nets[other].vias.front().padstack == b.nets[other].via);
    CHECK(verify_routes(b, result, options).empty());
    CHECK(krtest::copper_connected(b, result, a));
    CHECK(krtest::copper_connected(b, result, other));
    CHECK(result.expansions > first.expansions);
    options.max_expansions = first.expansions + 1;
    const auto limited = route_with_fab_margins(b, pcb, options, profile);
    CHECK(limited.stopped_early);
    // The router finishes the search in progress before it checks the budget.
    CHECK(limited.connections_routed >= first.connections_routed);
    CHECK(limited.nets[other].complete() == krtest::copper_connected(b, limited, other));
    CHECK(krtest::copper_connected(b, limited, a));
    CHECK(verify_routes(b, limited, options).empty());
}
