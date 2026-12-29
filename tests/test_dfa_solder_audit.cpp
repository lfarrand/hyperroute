// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/dfa_solder_audit.hpp"
#include "strict_json.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace {
using namespace kr;
using namespace kr::dfa;
using Catch::Approx;

template<class T>
Sourced<T> spec(T value) { return {value, "Synthetic sheet <A> & \"B\"", "2024-02-29"}; }

Process process() {
    Process p;
    p.mask_reg_tol_um = spec(50.);
    p.min_web_um = spec(25.);
    p.min_area_ratio = spec(0.66);
    p.min_aspect_ratio = spec(2.);
    p.max_paste_fraction = spec(0.8);
    p.max_perimeter_delta_um = spec(50.);
    p.wave_side = spec(Face::Back);
    p.wave_direction_deg = spec(0.);
    p.shadow_angle_deg = spec(45.);
    return p;
}

Artwork pair_board(double gap = 80) {
    Artwork board{};
    board.face = Face::Back;
    board.lands["C1.1"] = {"C1", Shape::rect(0, 0, 400, 400), Shape::rect(-50, -50, 450, 450), {}};
    const double x = 450 + gap;
    board.lands["C1.2"] = {"C1", Shape::rect(x + 50, 0, x + 450, 400), Shape::rect(x, -50, x + 500, 450), {}};
    return board;
}

bool warns(const Row& r, const std::string& code) {
    return std::find(r.warnings.begin(), r.warnings.end(), code) != r.warnings.end();
}

bool warns(const Report& report, const std::string& code) {
    return std::any_of(report.rows.begin(), report.rows.end(), [&](const auto& r) { return warns(r, code); });
}

Row find(const Report& report, const std::string& check, const std::string& subject = "") {
    for (const auto& r : report.rows)
        if (r.check == check && r.subject == subject) return r;
    throw std::logic_error("Missing " + check + " for " + subject);
}

TEST_CASE("Solder mask keeps the limiting pair through collapse and slivers", "[dfa_solder]") {
    for (double gap : {80., 100., 115., 125., 200.}) {
        const auto report = audit_solder(pair_board(gap), process());
        const auto r = find(report, "mask_web", "C1.1");
        CHECK(r.related == "C1.2");
        CHECK(r.measurements.at("nominal_um") == gap);
        CHECK(r.measurements.at("surviving_um") == std::max(0., gap - 100));
        CHECK(warns(r, "dfm.mask_web_collapse") == (gap < 125));
        CHECK_FALSE(warns(report, "dfm.mask_encroachment"));
        CHECK_FALSE(warns(report, "dfm.mask_exposed_copper"));
    }
    auto p = process();
    p.min_web_um.reset();
    CHECK_FALSE(warns(audit_solder(pair_board(115), p), "dfm.mask_web_collapse"));
    auto board = pair_board(150);
    board.lands.at("C1.2").mask.reset();
    CHECK_FALSE(find(audit_solder(board, p), "mask", "C1.2").unassessed.empty());
    p.mask_reg_tol_um.reset();
    CHECK_FALSE(find(audit_solder(board, p), "mask").unassessed.empty());
}

TEST_CASE("Mask checks actual diagonal edges, cutouts and zero tolerance", "[dfa_solder]") {
    auto board = pair_board(200);
    auto& pad = board.lands.at("C1.1");
    pad.mask = Shape::polygon({{-50, -50}, {450, -50}, {450, 410}, {410, 450}, {-50, 450}});
    board.other_copper["track"] = Shape::circle({480, 480}, 5);
    auto p = process();
    auto report = audit_solder(board, p);
    CHECK(warns(report, "dfm.mask_encroachment"));
    CHECK_FALSE(warns(report, "dfm.mask_exposed_copper"));
    board.other_copper["track"] = Shape::circle({460, 460}, 5);
    report = audit_solder(board, p);
    const auto r = find(report, "mask_exposure", "C1.1");
    CHECK(r.related == "track");
    CHECK(r.measurements.at("gap_um") == Approx(std::sqrt(1800.) - 5));
    CHECK(warns(r, "dfm.mask_exposed_copper"));
    pad.mask = Shape::rect(-100, -100, 500, 500);
    pad.mask->holes.push_back(Shape::rect(150, 150, 200, 200));
    CHECK(warns(audit_solder(board, p), "dfm.mask_encroachment"));
    p.mask_reg_tol_um = spec(0.);
    CHECK(warns(audit_solder(board, p), "dfm.mask_encroachment"));
    pad.mask->holes = {Shape::rect(-80, -80, -50, -50)};
    CHECK_FALSE(warns(audit_solder(board, p), "dfm.mask_encroachment"));
    pad.mask = Shape::polygon({{0, 0}, {400, 0}, {400, 400}, {210, 400}, {200, 380}, {190, 400}, {0, 400}});
    CHECK(warns(audit_solder(board, p), "dfm.mask_encroachment"));
    pad.mask = pad.copper;
    CHECK_FALSE(warns(audit_solder(board, p), "dfm.mask_encroachment"));
}

TEST_CASE("Straight wall ratios use local thickness for each actual window", "[dfa_solder]") {
    auto board = pair_board();
    board.lands.at("C1.1").windows["A"] = Shape::rect(0, 0, 400, 400);
    auto p = process();
    for (double t : {100., 200.}) {
        p.stencil["A"] = {spec(t), spec(Wall::Straight)};
        const auto report = audit_solder(board, p);
        const auto r = find(report, "stencil", "A");
        CHECK(r.measurements.at("area_ratio") == 100 / t);
        CHECK(r.measurements.at("aspect_ratio") == 400 / t);
        CHECK(warns(r, "dfa.stencil_area_ratio_low") == (t == 200));
        CHECK_FALSE(warns(r, "dfa.stencil_aspect_ratio_low"));
        CHECK(warns(report, "dfa.paste_overcoverage"));
    }
    p.stencil["A"].wall.reset();
    for (int i = 0; i < 4; ++i) {
        if (i == 1) p.stencil["A"].wall = spec(Wall::Other);
        if (i == 2) p.stencil["A"].thickness_um.reset();
        if (i == 3) p.stencil.clear();
        const auto r = find(audit_solder(board, p), "stencil", "A");
        CHECK_FALSE(r.unassessed.empty());
        CHECK_FALSE(r.measurements.contains("area_ratio"));
        CHECK_FALSE(r.measurements.contains("aspect_ratio"));
    }
}

TEST_CASE("A large thermal window cannot hide a failing small one", "[dfa_solder]") {
    Artwork board{};
    board.lands["U1.EP"] = {"U1", Shape::rect(0, 0, 1200, 1000), std::nullopt,
                            {{"large", Shape::rect(0, 0, 900, 900)}, {"small", Shape::rect(950, 0, 1050, 100)}}};
    auto p = process();
    p.stencil["large"] = p.stencil["small"] = {spec(100.), spec(Wall::Straight)};
    auto report = audit_solder(board, p);
    CHECK(find(report, "stencil", "large").warnings.empty());
    const auto small = find(report, "stencil", "small");
    CHECK(small.measurements.at("area_ratio") == 0.25);
    CHECK(warns(small, "dfa.stencil_area_ratio_low"));
    CHECK(warns(small, "dfa.stencil_aspect_ratio_low"));
    CHECK(find(report, "paste", "U1.EP").measurements.at("paste_fraction") == Approx(820000. / 1200000));
    CHECK_FALSE(warns(report, "dfa.paste_overcoverage"));
    p.stencil.at("large").thickness_um = spec(200.);
    CHECK(warns(audit_solder(board, p), "dfa.stencil_step_transition"));
    board.steps.push_back({Vec2{1000, -10}, Vec2{1000, 200}});
    report = audit_solder(board, p);
    CHECK(warns(find(report, "stencil", "small"), "dfa.stencil_step_transition"));
    CHECK_FALSE(find(report, "stencil", "small").measurements.contains("area_ratio"));
    CHECK(find(report, "stencil", "large").measurements.at("area_ratio") == 1.125);
}

TEST_CASE("Stencil width follows rotated edges and circular walls with no default limits", "[dfa_solder]") {
    auto board = pair_board();
    board.lands.at("C1.1").windows = {
        {"d", Shape::polygon({{0, 100}, {100, 200}, {200, 100}, {100, 0}})},
        {"c", Shape::circle({300, 100}, 40)}, {"s", Shape::capsule({50, 300}, {250, 300}, 25)}};
    Process p;
    for (auto name : {"d", "c", "s"}) p.stencil[name] = {spec(100.), spec(Wall::Straight)};
    const auto report = audit_solder(board, p);
    CHECK(find(report, "stencil", "d").measurements.at("min_width_um") == Approx(std::sqrt(20000.)));
    CHECK(find(report, "stencil", "c").measurements.at("area_ratio") == Approx(0.2));
    CHECK(find(report, "stencil", "s").measurements.at("aspect_ratio") == 0.5);
    CHECK_FALSE(find(report, "stencil", "s").unassessed.empty());
    CHECK_FALSE(find(report, "paste", "C1.1").unassessed.empty());
    CHECK_FALSE(warns(report, "dfa.stencil_area_ratio_low"));
}

TEST_CASE("0402 plane and 150 um trace imbalance is a risk, not a prediction", "[dfa_solder]") {
    auto board = pair_board(200);
    auto& part = board.passives["C1"];
    part.package = "0402";
    auto& [a, b] = part.terminals;
    a.land = "C1.1";
    b.land = "C1.2";
    a.planes.push_back(Shape::rect(-100, -100, 500, 500));
    b.traces.push_back(Shape::capsule({900, 200}, {1400, 200}, 75));
    auto p = process();
    auto report = audit_solder(board, p);
    CHECK(find(report, "thermal_contact", a.land).measurements.at("plane_um") == 1600);
    CHECK(find(report, "thermal_contact", b.land).measurements.at("connected_um") == Approx(150));
    CHECK(find(report, "passive_thermal", "C1").measurements.at("perimeter_delta_um") == Approx(1450));
    CHECK(warns(report, "dfa.passive_thermal_asymmetry"));

    a.planes.clear();
    a.traces = {Shape::rect(-200, 125, 200, 275), Shape::rect(-100, 150, 100, 250)};
    a.via_centres = {{-10, 200}};
    for (auto package : {"0201", "0402", "0603"}) {
        part.package = package;
        report = audit_solder(board, p);
        CHECK(find(report, "thermal_contact", a.land).measurements.at("connected_um") == Approx(150));
        CHECK_FALSE(warns(report, "dfa.passive_thermal_asymmetry"));
    }
    a.via_centres.push_back({200, 200});
    CHECK(warns(audit_solder(board, p), "dfa.passive_thermal_asymmetry"));
    a.via_centres.clear();
    a.spokes = a.traces;
    report = audit_solder(board, p);
    CHECK(find(report, "thermal_contact", a.land).measurements.at("spoke_um") == Approx(150));
    CHECK(warns(report, "dfa.passive_thermal_asymmetry"));
    a.spokes.clear();
    a.traces = {Shape::rect(-100, 0, 100, 400)};
    a.traces.front().holes.push_back(Shape::rect(-10, 150, 10, 250));
    report = audit_solder(board, p);
    CHECK(find(report, "thermal_contact", a.land).measurements.at("connected_um") == Approx(300));
    CHECK(warns(report, "dfa.passive_thermal_asymmetry"));
    p.max_perimeter_delta_um.reset();
    CHECK_FALSE(find(audit_solder(board, p), "passive_thermal", "C1").unassessed.empty());
    part.package = "0805";
    CHECK_FALSE(warns(audit_solder(board, p), "dfa.passive_thermal_asymmetry"));
}

TEST_CASE("Only copper that extends outside a land carries heat across its edge", "[dfa_solder]") {
    auto board = pair_board(200);
    auto& part = board.passives["C1"];
    part.package = "0402";
    auto& [a, b] = part.terminals;
    a.land = "C1.1";
    b.land = "C1.2";
    a.planes.push_back(Shape::rect(0, 100, 200, 300));  // Ends on the inside.
    a.spokes.push_back(Shape::rect(400, 100, 500, 300));  // Starts on the outside.
    for (int winding = 0; winding < 2; ++winding) {
        const auto r = find(audit_solder(board, process()), "thermal_contact", a.land);
        CHECK(r.measurements.at("connected_um") == Approx(200));
        CHECK(r.measurements.at("plane_um") == 0);
        CHECK(r.measurements.at("spoke_um") == Approx(200));
        auto& pts = board.lands.at(a.land).copper.pts;
        std::reverse(pts.begin(), pts.end());
    }
}

TEST_CASE("Wave shadow follows the declared face, direction and elevation", "[dfa_solder]") {
    Artwork board{};
    board.face = Face::Back;
    board.bodies["J1"] = {Shape::rect(0, 0, 1000, 1000), 5000};
    board.lands["R1.1"] = {"R1", Shape::rect(5900, 100, 6100, 400), std::nullopt, {}};
    board.lands["R1.2"] = {"R1", Shape::rect(6200, 100, 6400, 400), std::nullopt, {}};
    board.lands["J1.1"] = {"J1", Shape::rect(500, 100, 700, 400), std::nullopt, {}};
    auto p = process();
    auto report = audit_solder(board, p);
    const auto r = find(report, "wave", "R1.1");
    CHECK(r.related == "J1");
    CHECK(r.measurements.at("reach_um") == Approx(5000));
    CHECK(warns(r, "dfa.wave_solder_shadow"));
    CHECK(std::count_if(report.rows.begin(), report.rows.end(), [](auto& entry) { return entry.check == "wave"; }) == 1);
    p.wave_direction_deg = spec(180.);
    CHECK_FALSE(warns(audit_solder(board, p), "dfa.wave_solder_shadow"));
    p.wave_direction_deg = spec(0.);
    p.shadow_angle_deg = spec(60.);
    CHECK_FALSE(warns(audit_solder(board, p), "dfa.wave_solder_shadow"));
    p = process();
    board.face = Face::Front;
    CHECK_FALSE(warns(audit_solder(board, p), "dfa.wave_solder_shadow"));
    board.face = Face::Back;
    p.wave_direction_deg.reset();
    CHECK_FALSE(find(audit_solder(board, p), "wave").unassessed.empty());
    p = process();
    p.shadow_angle_deg.reset();
    CHECK_FALSE(find(audit_solder(board, p), "wave").unassessed.empty());
    p = process();
    board.bodies["J1"].outline = Shape::polygon({{0, 0}, {1000, 0}, {1000, 50}, {100, 50},
                                                {100, 500}, {1000, 500}, {1000, 1000}, {0, 1000}});
    CHECK_FALSE(warns(audit_solder(board, p), "dfa.wave_solder_shadow"));
}

TEST_CASE("Solder profile rejects invalid evidence and limits even when unused", "[dfa_solder]") {
    Artwork board{};
    auto p = process();
    SECTION("blank source") { p.min_web_um->source = "  \t"; }
    SECTION("missing local date") { p.stencil["W"].thickness_um = Sourced<double>{50, "sheet", ""}; }
    SECTION("bad day") { p.wave_direction_deg->date = "2025-02-29"; }
    SECTION("bad month") { p.wave_side->date = "2025-0x-01"; }
    SECTION("wall source") { p.stencil["W"].wall = Sourced<Wall>{Wall::Straight, "", "2025-01-01"}; }
    SECTION("bad thickness") { p.stencil["W"].thickness_um = spec(0.); }
    SECTION("negative tolerance") { p.mask_reg_tol_um = spec(-1.); }
    SECTION("vertical shadow") { p.shadow_angle_deg = spec(90.); }
    SECTION("horizontal shadow") { p.shadow_angle_deg = spec(0.); }
    SECTION("nonfinite") { p.min_area_ratio = spec(std::numeric_limits<double>::infinity()); }
    CHECK_THROWS_AS(audit_solder(board, p), std::invalid_argument);
}

TEST_CASE("Solder audit rejects malformed shapes and references", "[dfa_solder]") {
    auto board = pair_board();
    auto& pad = board.lands.at("C1.1");
    SECTION("missing owner") { pad.component.clear(); }
    SECTION("empty polygon") { pad.mask = Shape::polygon({}); }
    SECTION("edge") { pad.copper.pts.push_back({0, 0}); }
    SECTION("crossed") { pad.copper = Shape::polygon({{0, 0}, {100, 200}, {100, 0}, {0, 100}}); }
    SECTION("bad window") { pad.windows["A"] = Shape::circle({}, -1); }
    SECTION("window hole") {
        pad.windows["A"] = pad.copper;
        pad.windows["A"].holes.push_back(Shape::circle({200, 200}, 40));
    }
    SECTION("overlapping windows") {
        pad.windows["A"] = Shape::rect(0, 0, 200, 200);
        pad.windows["B"] = Shape::rect(100, 100, 300, 300);
    }
    SECTION("duplicate windows") {
        pad.windows["A"] = pad.copper;
        board.lands.at("C1.2").windows["A"] = Shape::rect(700, 50, 900, 100);
    }
    SECTION("step") { board.steps.push_back({}); }
    SECTION("height") { board.bodies["J1"] = {pad.copper, -1}; }
    SECTION("passive") {
        auto& part = board.passives["C1"];
        part.package = "0201";
        part.terminals[0].land = "C1.1";
        SECTION("reused") { part.terminals[1].land = "C1.1"; }
        SECTION("missing") { part.terminals[1].land = "other"; }
        SECTION("via") {
            part.terminals[1].land = "C1.2";
            part.terminals[0].via_centres.push_back({0, std::numeric_limits<double>::quiet_NaN()});
        }
    }
    CHECK_THROWS_AS(audit_solder(board, process()), std::invalid_argument);
}

TEST_CASE("Offline solder reports preserve evidence, escape text and repeat byte for byte", "[dfa_solder]") {
    auto board = pair_board();
    auto& pad = board.lands.at("C1.1");
    pad.windows["W<1>"] = Shape::rect(10, 0, 110, 100);
    pad.windows["W2"] = Shape::rect(200, 0, 300, 100);
    auto p = process();
    p.stencil["W<1>"] = {spec(100.), spec(Wall::Straight)};
    p.stencil["W2"] = {spec(100.), spec(Wall::Other)};
    const auto report = audit_solder(board, p);
    const auto json = solder_json(report);
    const auto html = solder_html(report);
    CHECK(json == solder_json(audit_solder(board, p)));
    CHECK(html == solder_html(audit_solder(board, p)));
    detail::JsonValue parsed;
    std::string error;
    REQUIRE(detail::StrictJsonParser(json).parse(parsed, error));
    CHECK(parsed.obj_val.at("rows").arr_val.size() == report.rows.size());
    CHECK(parsed.obj_val.at("process").arr_val.size() == 13);
    CHECK(html.find("W&lt;1&gt;") != std::string::npos);
    CHECK(html.find("W<1>") == std::string::npos);
    for (auto text : {"dfa.stencil_area_ratio_low", "dfa.stencil_aspect_ratio_low", "unassessed",
                      "2024-02-29", "Synthetic sheet", "dfm.mask_web_collapse", "straight", "other"}) {
        CHECK(json.find(text) != std::string::npos);
        CHECK(html.find(text) != std::string::npos);
    }
}
}  // namespace
