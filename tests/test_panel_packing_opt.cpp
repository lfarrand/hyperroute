// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

#include "kr/panel_packing_opt.hpp"
#include "strict_json.hpp"

using namespace kr;

namespace {

using Opt = PanelPackingOptimizer;

PackingDesign rectangle(double w, double h, int count = 1) {
    return {"FR4-4", {{0, 0}, {w, 0}, {w, h}, {0, h}}, {}, count};
}

PackingOrder job(double w, double h, PackingDesign board, PackingCut cut) {
    PackingOrder o;
    o.sheets = {{w, h, 30, {}, {}}};
    o.designs = {board};
    o.cut = cut;
    o.grid_mm = 10;
    return o;
}

PackingLayout best(const PackingOrder& o) {
    const auto r = Opt::optimize(o);
    REQUIRE_FALSE(r.pareto.empty());
    for (const auto& layout : r.pareto) REQUIRE(Opt::legal(o, layout));
    return r.pareto.front();
}

}  // namespace

TEST_CASE("Stock catalog, locked axes and quarter turns on 18 by 24", "[panel_packing]") {
    const auto sheets = Opt::catalog();
    REQUIRE(sheets.size() == 4);
    CHECK(sheets[0].width_mm == 457.2);
    CHECK(sheets[0].height_mm == 609.6);
    CHECK(sheets[1].width_mm == 406.4);
    CHECK(sheets[1].height_mm == 457.2);
    CHECK(sheets[2].width_mm == 533.4);
    CHECK(sheets[2].height_mm == 609.6);
    CHECK(sheets[3].width_mm == 400);
    CHECK(sheets[3].height_mm == 500);
    auto o = job(457.2, 609.6, rectangle(112, 70), PackingCut::Score);
    o.kits = 60;
    const auto r = Opt::optimize(o);
    REQUIRE(r.naive_grid);
    REQUIRE_FALSE(r.pareto.empty());
    CHECK(r.naive_grid->kits_per_sheet == 24);
    const auto& chosen = r.pareto.front();
    CHECK(chosen.kits_per_sheet == 30);
    CHECK(chosen.placements.front().rotation_deg == 90);
    auto reversed = chosen;
    reversed.placements[0].rotation_deg = 270;
    CHECK(Opt::legal(o, reversed));
    CHECK(chosen.unit_cost < r.naive_grid->unit_cost);
    CHECK(chosen.sheets_required == 2);
    CHECK(r.search_limited);
    CHECK(r.trials == o.trial_limit);
    o.designs[0].grain_lock = true;
    CHECK_FALSE(Opt::legal(o, chosen));
    CHECK(best(o).kits_per_sheet == 24);
}

TEST_CASE("Half-turned L shapes reclaim laminate in a routed array", "[panel_packing]") {
    auto o = job(457.2, 609.6, rectangle(80, 98), PackingCut::Tabs);
    o.designs[0].outline_mm = {{0, 0}, {80, 0}, {80, 30}, {30, 30}, {30, 98}, {0, 98}};
    o.designs[0].grain_lock = true;
    o.cutter_mm = 2.4;
    const auto r = Opt::optimize(o);
    REQUIRE(r.naive_grid);
    REQUIRE_FALSE(r.pareto.empty());
    const auto& l = r.pareto.front();
    CHECK(Opt::legal(o, l));
    CHECK(r.naive_grid->kits_per_sheet == 25);
    CHECK(l.kits_per_sheet == 40);
    CHECK(l.utilization_percent > 1.15 * r.naive_grid->utilization_percent);
    CHECK(l.utilization_percent > r.naive_grid->utilization_percent + 15);
    CHECK(std::abs(l.utilization_percent - 100. * l.kits_per_sheet * 4440 / (457.2 * 609.6)) < 1e-8);
    CHECK(l.placements[1].rotation_deg == 180);
    CHECK(std::abs(l.placements[1].origin_mm.x - l.placements[0].origin_mm.x) < 80);
    CHECK(std::abs(l.placements[1].origin_mm.y - l.placements[0].origin_mm.y) < 98);
    o.designs[0].pick_and_place_orientation_lock = true;
    CHECK_FALSE(Opt::legal(o, l));
    CHECK(best(o).kits_per_sheet == r.naive_grid->kits_per_sheet);
    o.cut = PackingCut::Score;
    CHECK(Opt::optimize(o).pareto.empty());
}

TEST_CASE("A T junction would score the main board, fall back to pure routing", "[panel_packing]") {
    auto o = job(86, 65, rectangle(40, 40), PackingCut::Score);
    o.designs.push_back(rectangle(20, 20, 2));
    o.grid_mm = 5;
    CHECK(Opt::optimize(o).pareto.empty());
    o.cut = PackingCut::Either;
    auto l = best(o);
    REQUIRE(l.cut == PackingCut::Tabs);
    CHECK(l.scores_x_mm.empty());
    CHECK(l.scores_y_mm.empty());
    CHECK_FALSE(l.tabs_mm.empty());
    CHECK(l.placements.size() == 3);
    REQUIRE(l.copies.size() == 2);
    CHECK(l.copies[1].usable == 2);
    CHECK(std::ranges::count(l.placements, 1u, &PackingPlacement::design) == 2);
    auto corrupt = l;
    corrupt.tabs_mm.front().x += 0.01;
    CHECK_FALSE(Opt::legal(o, corrupt));
    l.cut = PackingCut::Score;
    l.tabs_mm.clear();
    CHECK_FALSE(Opt::legal(o, l));
}

TEST_CASE("Full cuts, tooling, transforms and balance are rechecked", "[panel_packing]") {
    auto o = job(56, 36, rectangle(20, 10), PackingCut::Score);
    o.sheets.front().fiducials_mm = {{1, 1, 3, 3}};
    o.sheets.front().tooling_holes_mm = {{51, 1, 55, 4}};
    const auto l = best(o);
    REQUIRE(l.scores_x_mm == std::vector<double>{8, 28, 48});
    REQUIRE(l.scores_y_mm == std::vector<double>{8, 18, 28});
    CHECK(Opt::json(Opt::optimize(o)).find("\"scores_x_mm\":[8,28,48]") != std::string::npos);
    CHECK(Opt::svg(o, l).find("M28 0V36") != std::string::npos);
    auto bad = l;
    bad.scores_x_mm.pop_back();
    CHECK_FALSE(Opt::legal(o, bad));
    CHECK_THROWS_AS(Opt::svg(o, bad), std::invalid_argument);
    bad = l;
    bad.placements[1] = bad.placements[0];
    CHECK_FALSE(Opt::legal(o, bad));
    bad = l;
    bad.placements[0].origin_mm.x = std::numeric_limits<double>::quiet_NaN();
    CHECK_FALSE(Opt::legal(o, bad));
    bad.placements[0].design = 10;
    CHECK_FALSE(Opt::legal(o, bad));
    bad.sheet = 12;
    CHECK_FALSE(Opt::legal(o, bad));
    bad = l;
    bad.placements[0].rotation_deg = 45;
    CHECK_FALSE(Opt::legal(o, bad));
    bad = l;
    bad.placements.resize(2);
    bad.scores_y_mm.pop_back();
    o.balance_limit = 0.1;
    CHECK_FALSE(Opt::legal(o, bad));
    o.balance_limit = 0.5;
    CHECK(Opt::legal(o, bad));
    o.sheets.front().tooling_holes_mm = {{27, 1, 29, 4}};
    CHECK_FALSE(Opt::legal(o, l));
    o.sheets.front().tooling_holes_mm = {{12, 11, 15, 14}};
    CHECK_FALSE(Opt::legal(o, l));
    o.cut = PackingCut::Tabs;
    CHECK_FALSE(Opt::legal(o, l));
}

TEST_CASE("Enumerated 2 to 1 kits with a grain axis and obstructing marks", "[panel_packing]") {
    // Independent exhaustive oracle for a 4 x 2 lattice. A 20 x 10 board
    // reserves its two columns for that same width on every row. Each other
    // free site can take a 10 x 10 sensor. A mark removes one site.
    auto o = job(56, 36, rectangle(20, 10), PackingCut::Score);
    o.designs.push_back(rectangle(10, 10, 2));
    o.designs[1].pick_and_place_orientation_lock = true;
    o.designs[0].grain_lock = true;
    o.balance_limit = 0.5;
    o.trial_limit = 1000000;
    for (int mark : {-1, 0, 1, 2, 3}) {
        o.sheets[0].fiducials_mm.clear();
        if (mark >= 0) o.sheets[0].fiducials_mm.push_back({12. + 10 * mark, 12, 14. + 10 * mark, 14});
        int oracle = 0;
        for (int column = 0; column < 3; ++column) {
            const bool wide = mark == column || mark == column + 1;
            const int mains = 2 - int(wide);
            const int sensors = 4 - int(mark >= 0 && !wide);
            oracle = std::max(oracle, std::min(mains, sensors / 2));
        }
        const auto r = Opt::optimize(o);
        CHECK_FALSE(r.search_limited);
        REQUIRE_FALSE(r.pareto.empty());
        CHECK(r.pareto.front().kits_per_sheet == oracle);
        CHECK(Opt::legal(o, r.pareto.front()));
    }
}

TEST_CASE("Overhang clearance, slot web and tab spacing constrain usable copies", "[panel_packing]") {
    auto o = job(65, 40, rectangle(20, 20), PackingCut::Tabs);
    o.designs[0].pick_and_place_orientation_lock = true;
    o.trial_limit = 0;
    auto pair = best(o);
    REQUIRE(pair.kits_per_sheet == 2);
    o.minimum_web_mm = 1.1;
    CHECK_FALSE(Opt::legal(o, pair));
    CHECK(best(o).kits_per_sheet == 1);
    o.minimum_web_mm = 1;
    o.designs[0].overhangs_mm = {{19, 7, 26, 13}};
    CHECK_FALSE(Opt::legal(o, pair));
    const auto one = best(o);
    CHECK(one.kits_per_sheet == 1);
    CHECK(Opt::svg(o, one).find("#f96") != std::string::npos);
    o.max_tab_pitch_mm = 15;
    CHECK(Opt::optimize(o).pareto.empty());
    o.max_tab_pitch_mm = 4;
    CHECK(Opt::optimize(o).pareto.empty());
    o.max_tab_pitch_mm = 50;
    o.sheets[0].fiducials_mm.push_back({31, 19, 33, 21});
    CHECK_FALSE(Opt::legal(o, one));
}

TEST_CASE("Component pairs can collide across a clear routed slot", "[panel_packing]") {
    auto o = job(74, 40, rectangle(20, 20), PackingCut::Tabs);
    o.trial_limit = 0;
    o.balance_limit = 0.5;
    o.designs.push_back(rectangle(20, 20));
    o.designs[0].overhangs_mm = {{19, 1, 24, 3}};
    o.designs[1].overhangs_mm = {{-4, 1, 1, 3}};
    auto layout = best(o);
    REQUIRE(layout.kits_per_sheet == 1);
    REQUIRE(layout.placements[1].origin_mm.x - layout.placements[0].origin_mm.x == 33);
    // Grow only the components. The bridge centres and boards do not move.
    o.designs[1].overhangs_mm[0].x0 = -5;
    CHECK_FALSE(Opt::legal(o, layout));
    o.designs[1].overhangs_mm[0] = {-5, 17, 1, 19};
    CHECK(Opt::legal(o, layout));
    o.designs[1].overhangs_mm[0].x0 = -9;
    CHECK_FALSE(Opt::legal(o, layout));
    o.designs[0].overhangs_mm[0].x1 = 30;
    CHECK_FALSE(Opt::legal(o, layout));
}

TEST_CASE("Ten degree weave uses the actual rotated polygon, with stable reports", "[panel_packing]") {
    auto o = job(90, 64, rectangle(30, 17), PackingCut::Either);
    o.weave_angle_deg = 10;
    o.routing_cost_per_mm = 0.01;
    const auto a = Opt::optimize(o), b = Opt::optimize(o);
    REQUIRE_FALSE(a.pareto.empty());
    const auto& l = a.pareto.front();
    CHECK(l.cut == PackingCut::Tabs);
    CHECK(l.processing_cost > 0);
    CHECK(l.placements[0].rotation_deg % 90 == 10);
    const auto json = Opt::json(a);
    CHECK(json == Opt::json(b));
    kr::detail::JsonValue root;
    std::string error;
    REQUIRE(kr::detail::StrictJsonParser(json).parse(root, error));
    CHECK(root.obj_val.at("pareto").arr_val.size() == a.pareto.size());
    const auto svg = Opt::svg(o, l);
    CHECK(svg == Opt::svg(o, b.pareto.front()));
    CHECK(svg.starts_with("<svg "));
    CHECK(svg.ends_with("</svg>\n"));
    CHECK(svg.find("<circle") != std::string::npos);
}

TEST_CASE("Integer yield, X-out losses and the cost frontier", "[panel_packing]") {
    auto o = job(56, 36, rectangle(20, 10), PackingCut::Score);
    o.designs[0].grain_lock = true;
    o.sheets.push_back({36, 36, 3, {}, {}});
    o.sheets.push_back({36, 36, 4, {}, {}});
    o.setup_cost = 12;
    o.score_cost_per_mm = 0.01;
    o.kits = 10;
    o.yield_per_mille = 900;
    o.x_outs_per_sheet = 1;
    auto r = Opt::optimize(o);
    REQUIRE(r.pareto.size() >= 2);
    const auto& first = r.pareto.front();
    CHECK(first.sheet == 0);
    CHECK(first.sheets_required == 4);
    CHECK(first.usable_kits == 10);
    CHECK(first.surplus_kits == 0);
    CHECK(first.material_cost == 120);
    CHECK(first.scrap_mm2_per_sheet == 56 * 36 - 4 * 200);
    CHECK(std::abs(first.unit_cost - (120 + 12 + 4 * 0.01 * (3 * 56 + 3 * 36)) / 10) < 1e-8);
    CHECK(r.pareto.back().sheet == 1);
    CHECK(r.pareto.back().sheets_required == 12);
    CHECK(r.pareto.back().unit_cost < first.unit_cost);
    o.kits = 8;
    o.yield_per_mille = 1000;
    CHECK(best(o).surplus_kits == 1);
    o.x_outs_per_sheet = 4;
    CHECK(Opt::json(Opt::optimize(o)).find("\"naive_grid\":null") != std::string::npos);
}

TEST_CASE("A narrow return cannot retain the web between cutter passes", "[panel_packing]") {
    auto o = job(80, 80, rectangle(40, 40), PackingCut::Tabs);
    o.designs[0].outline_mm = {{0, 0}, {40, 0}, {40, 40}, {22, 40}, {22, 10}, {18, 10}, {18, 40}, {0, 40}};
    o.tab_width_mm = 2;
    CHECK(Opt::optimize(o).pareto.empty());
    o.designs[0].outline_mm[3].x = o.designs[0].outline_mm[4].x = 23;
    CHECK(best(o).kits_per_sheet == 1);
}

TEST_CASE("The search records truncation, including an oversized kit", "[panel_packing]") {
    auto o = job(346, 26, rectangle(10, 10, 33), PackingCut::Score);
    o.designs[0].pick_and_place_orientation_lock = true;
    const auto r = Opt::optimize(o);
    CHECK(r.search_limited);
    CHECK(r.trials == 0);
    REQUIRE(r.naive_grid);
    REQUIRE(r.naive_grid->placements.size() == 33);
    auto incomplete = *r.naive_grid;
    incomplete.placements.pop_back();
    incomplete.scores_x_mm.pop_back();
    CHECK_FALSE(Opt::legal(o, incomplete));
}

TEST_CASE("Invalid geometry and incompatible processes fail closed", "[panel_packing]") {
    auto o = job(100, 100, rectangle(10, 10), PackingCut::Either);
    SECTION("thin rail") { o.rail_width_mm = 4; }
    SECTION("bad yield") { o.yield_per_mille = 0; }
    SECTION("bad stock") { o.sheets.front().width_mm = -1; }
    SECTION("no vertices") { o.designs[0].outline_mm.clear(); }
    SECTION("self crossing") { std::swap(o.designs[0].outline_mm[0], o.designs[0].outline_mm[1]); }
    SECTION("duplicate vertex") { o.designs[0].outline_mm[0] = {10, 0}; }
    SECTION("collapsed triangle") { o.designs[0].outline_mm = {{0, 0}, {1, 0}, {2, 0.0000000001}}; }
    SECTION("mixed stacks") {
        o.designs.push_back(rectangle(10, 10));
        o.designs[1].stack = "RF-6";
    }
    CHECK_THROWS_AS(Opt::optimize(o), std::invalid_argument);
}
