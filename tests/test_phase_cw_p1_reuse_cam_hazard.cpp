// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/adaptive_block_reuse.hpp"
#include "kr/copper_connected.hpp"
#include "kr/native_board_model.hpp"
#include "kr/cam_compare_aoi_audit.hpp"
#include "kr/gui_hazard_explorer.hpp"
#include "strict_json.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <tuple>

namespace {
using namespace kr;
using Catch::Approx;

reuse::Block circuit() {
    reuse::Block block;
    block.links.push_back({{"P", "J.1", "U.1"}, reuse::Net{"N", "J.2", "U.2"}});
    block.links.push_back({{"CLK", "J.3", "U.3"}, std::nullopt});
    block.links.push_back({{"POWER", "J.5", "U.5"}, std::nullopt});
    block.links.back().single_ohm = 40;
    block.links.back().min_width_um = 350;
    block.reference = reuse::Net{"RETURN", "J.4", "U.4"};
    return block;
}

reuse::Layout carrier(std::string name, int layers, double height, bool notch = false) {
    reuse::Layout l;
    l.name = name;
    l.region = "board";
    l.layer = "F.Cu";
    l.movable_mates = true;
    l.min_width_um = 125;
    if (layers == 6) l.min_edge_um = 900;
    l.keepouts.push_back({{4000, 5000}, {4000, 5500}, {5000, 5500}, {5000, 5000}});
    l.stackup.library.materials["core"] = {2116, 55, 4, 0.015, 1e9};
    for (int i = 0; i < layers; ++i) {
        auto& foil = l.stackup.regions["board"].foils.emplace_back();
        foil.layer = i == 0 ? "F.Cu" : i == layers - 1 ? "B.Cu" : "In" + std::to_string(i) + ".Cu";
        foil.thickness_um = 18;
        foil.reference_plane = i == 1;
        if (i + 1 < layers) foil.below.push_back({"core", PlyKind::Core, height});
    }
    const double right = layers == 4 ? 20000 : 26000;
    l.outline = {{0, 0}, {right, 0}, {right, 13000}, {0, 13000}};
    if (notch) {
        l.outline.insert(l.outline.end(), {{0, 8000}, {1500, 8000}, {1500, 5000}, {0, 5000}});
        l.cutouts.push_back({{7000, 6000}, {7000, 7000}, {9000, 7000}, {9000, 6000}});
    }
    for (auto [key, number, y] : {std::tuple{"P", "1", 3000.}, {"N", "2", 4000.}, {"CLK", "3", 10000.},
                                 {"RETURN", "4", 1500.}, {"POWER", "5", 8500.}}) {
        auto& r = l.routes[key];
        r.net = name + "_" + key;
        r.path = {{3000, y}, {right - 3000, y}};
        for (int i = 0; i < 2; ++i) {
            const std::string ref = i ? "U" : "J";
            r.pads[i] = {ref + "." + number, ref + "1", number, name + "_land", layers == 4 ? 300. : 400.};
            if (r.net == name + "_RETURN") {
                r.pads[i].diameter_um = 800;
                r.pads[i].drill_um = 400;
            }
        }
    }
    return l;
}

TEST_CASE("One logical block adapts to distinct carriers in a stable order", "[reuse]") {
    std::vector layouts{carrier("compact", 4, 160), carrier("standard", 6, 200),
                        carrier("notched", 4, 180, true), carrier("offset", 4, 160), carrier("missing", 4, 180)};
    layouts.at(3).routes.at("N").path.front().x += 500;
    layouts.back().routes.erase("CLK");
    const auto single = reuse::qualify(circuit(), layouts);
    std::reverse(layouts.begin(), layouts.end());
    const auto parallel = reuse::qualify(circuit(), layouts, 4);
    const auto replay = reuse::qualify(circuit(), layouts, 4);
    REQUIRE(single.size() == 5);
    const auto table = reuse::format_matrix(single);
    CHECK(table == reuse::format_matrix(parallel));
    CHECK(table == reuse::format_matrix(replay));
    CHECK(table.find("compact\tPASS\t4\tP\tcompact_P") != std::string::npos);
    CHECK(table.find("missing\tFAIL") != std::string::npos);
    CHECK(table.find("net count: missing CLK") != std::string::npos);
    if (const auto* dir = std::getenv("KR_REUSE_BOARDS")) {
        std::ofstream file(std::filesystem::path(dir) / "matrix.tsv", std::ios::binary);
        file << table;
        file.close();
        REQUIRE(file.good());
    }
    CHECK_FALSE(single.at("missing").pass());
    for (const auto& l : layouts) {
        const auto& row = single.at(l.name);
        CHECK(row.failures == parallel.at(l.name).failures);
        if (l.name == "missing") continue;
        CAPTURE(l.name, row.failures);
        REQUIRE(row.pass());
        CHECK(row.layers == (l.name == "standard" ? 6 : 4));
        const auto& p = row.nets.at("P");
        CHECK(std::abs(p.pair_delta_ohm) < 0.01);
        CHECK(std::abs(p.single_delta_ohm) < 0.01);
        CHECK(p.delay_ps > 0);
        CHECK(row.nets.at("RETURN").width_um == 200);
        CHECK(row.nets.at("POWER").width_um >= 350);
        CHECK(row.board_text == replay.at(l.name).board_text);
        CHECK(row.project_text == parallel.at(l.name).project_text);
        CHECK(row.project_text == replay.at(l.name).project_text);
        const auto rules = parse_kicad_project_rules(row.project_text).board_rules;
        CHECK(rules.min_track_width_um == 200);
        CHECK(rules.min_clearance_um == 200);
        CHECK(rules.min_copper_edge_clearance_um == (row.layers == 6 ? 900 : 500));

        // Solve the Item 741 class profile independently of the reuse pipeline.
        RoutingProfile profile;
        profile.name = profile.net_class = "HighSpeed";
        profile.stack = l.stackup;
        profile.layer = l.layer;
        profile.region = l.region;
        profile.frequency_hz = 1e9;
        profile.z0_ohm = 50;
        profile.zdiff_ohm = 90;
        profile.tolerance_ohm = 2;
        profile.grid_um = 0.001;
        profile.min_width_um = profile.min_gap_um = 200;
        profile.max_width_um = l.max_width_um;
        profile.max_gap_um = l.max_gap_um;
        const auto expected = solve_routing_profile(profile);
        CHECK(p.width_um == expected.width_um);
        CHECK(p.gap_um == Approx(expected.gap_um));
        CHECK(p.single_ps_per_mm == Approx(expected.single.delay.ps_per_mm));
        CHECK(p.pair_ps_per_mm == Approx(expected.pair.delay.ps_per_mm));
        CHECK(p.single_margin_ohm == Approx(2 - std::abs(expected.single.impedance_ohm - 50)));
        CHECK(p.pair_margin_ohm == Approx(2 - std::abs(expected.pair.impedance_ohm - 90)));
        for (const auto& [name, a] : row.nets) {
            const auto& b = parallel.at(l.name).nets.at(name);
            CHECK(a.width_um == b.width_um);
            CHECK(a.gap_um == b.gap_um);
            CHECK(a.single_delta_ohm == b.single_delta_ohm);
            CHECK(a.pair_delta_ohm == b.pair_delta_ohm);
            CHECK(a.delay_ps == b.delay_ps);
            CHECK(a.delay_margin_ps == b.delay_margin_ps);
            CHECK(a.skew_margin_ps == b.skew_margin_ps);
        }
        const auto& text = row.board_text;
        CHECK(text == parallel.at(l.name).board_text);
        auto model = make_native_board_for_routing(read_kicad_input(text, "block.kicad_pcb"));
        REQUIRE(model.pcb.footprints.size() == 2);
        REQUIRE(model.pcb.zones.size() == 2);
        CHECK(model.pcb.zones.front().is_keepout);
        CHECK(model.pcb.zones.back().net_name == l.name + "_RETURN");
        const auto& pcb = model.pcb;
        const auto plus = pcb.segments_on_net(l.name + "_P");
        const auto minus = pcb.segments_on_net(l.name + "_N");
        REQUIRE(plus.size() == 1);
        REQUIRE(minus.size() == 1);
        CHECK(plus.front()->width_um == Approx(expected.width_um));
        CHECK(minus.front()->width_um == Approx(expected.width_um));
        CHECK(minus.front()->start_um.y - plus.front()->start_um.y ==
              Approx(expected.gap_um + expected.width_um));
        const auto length = minus.front()->length_um() / 1000;
        CHECK(row.nets.at("N").delay_ps == Approx(length * expected.pair.delay.ps_per_mm));
        RouteResult routed;
        routed.nets.resize(model.board.nets.size());
        for (const auto& [name, route] : l.routes) {
            const auto ni = model.board.net_index(route.net);
            REQUIRE(ni >= 0);
            CHECK(model.pcb.pads_on_net(route.net).size() == 2);
            CHECK(copper_connected(model.board, routed, ni, true));
        }
        if (const auto* dir = std::getenv("KR_REUSE_BOARDS")) {
            std::ofstream file(std::filesystem::path(dir) / (l.name + ".kicad_pcb"), std::ios::binary);
            std::ofstream project(std::filesystem::path(dir) / (l.name + ".kicad_pro"), std::ios::binary);
            project << row.project_text;
            project.close();
            REQUIRE(project.good());
            file << text;
            file.close();
            REQUIRE(file.good());
        }
    }
    CHECK(single.at("compact").nets.at("P").width_um < single.at("standard").nets.at("P").width_um);
    CHECK(single.at("compact").nets.at("P").gap_um < single.at("standard").nets.at("P").gap_um);
}

TEST_CASE("Process floors and fixed lands survive qualification", "[reuse]") {
    auto l = carrier("fixed", 4, 160);
    auto block = circuit();
    l.grid_um = 5;
    l.min_width_um = 210;
    const auto adapted = reuse::qualify(block, {l}).at("fixed");
    REQUIRE(adapted.pass());
    const auto& p = adapted.nets.at("P");
    CHECK(p.width_um == 310);
    CHECK(p.gap_um == Approx(200));
    CHECK(adapted.nets.at("RETURN").width_um == 210);
    l.movable_mates = false;
    l.routes.at("N") = adapted.nets.at("N").adapted;
    REQUIRE(reuse::qualify(block, {l}).at("fixed").pass());

    SECTION("a tighter physical clearance wins") { l.min_clearance_um = 201; }
    SECTION("a tighter logical clearance wins") { block.clearance_um = 201; }
    SECTION("gap above the process maximum") { l.max_gap_um = 199; }
    SECTION("edge floor") { l.min_edge_um = 1101; }
    SECTION("power floor") { block.links.back().min_width_um = 800; }
    SECTION("incompatible process pitch") { l.grid_um = 0.0015; }
    SECTION("pad below minimum drill") { l.routes.at("RETURN").pads[0].drill_um = 250; }
    SECTION("unplated return") { l.routes.at("RETURN").pads[1].drill_um = 0; }
    SECTION("invalid limit") { l.min_clearance_um = std::numeric_limits<double>::quiet_NaN(); }
    SECTION("missing return plane") { l.stackup.regions.at("board").foils[1].reference_plane = false; }
    SECTION("sub-nanometre coordinate") { l.routes.at("CLK").path[0].x += 0.0004; }
    SECTION("undeclared terminal") { l.routes.at("POWER").pads[0].pin = "J.6"; }
    SECTION("unrelated net with the same cardinality") {
        auto old = l.routes.extract("CLK");
        old.key() = "spare";
        l.routes.insert(std::move(old));
    }
    SECTION("extra physical route") { l.routes["extra"] = l.routes.at("P"); }
    SECTION("fractional project floor") { l.min_edge_um = 601.0004; }
    SECTION("unrepresentable foil") { l.stackup.regions.at("board").foils[0].thickness_um = 18.0004; }
    SECTION("same-net drill spacing") { l.routes.at("RETURN").path.back().x = 3649; }
    SECTION("invalid material") { l.stackup.library.materials.clear(); }
    SECTION("missing electrical data") {
        block.links.front().single_ohm = 0;
        CHECK_THROWS_AS(reuse::qualify(block, {l}), std::invalid_argument);
        CHECK_THROWS_AS(reuse::qualify({}, {l}), std::invalid_argument);
        return;
    }
    const auto row = reuse::qualify(block, {l}).at("fixed");
    CHECK_FALSE(row.pass());
    CHECK(row.board_text.empty());
    CHECK(row.project_text.empty());
    if (l.min_clearance_um == 201 || block.clearance_um == 201) {
        CHECK(row.margins_um.at("P minimum gap") == Approx(-1));
        CHECK(row.margins_um.at("P clearance N") == Approx(-1));
    }
    if (l.min_edge_um == 1101) CHECK(row.margins_um.at("RETURN outline") == Approx(-1));
    if (l.max_gap_um == 199) CHECK(row.margins_um.at("P maximum gap") == Approx(-1));
}

TEST_CASE("An exact gap limit survives quantisation at the board offset", "[reuse]") {
    auto l = carrier("limit", 4, 160);
    l.min_clearance_um = l.max_gap_um = 204.843;
    const auto row = reuse::qualify(circuit(), {l}).at(l.name);
    CAPTURE(row.failures);
    REQUIRE(row.pass());
    CHECK(row.margins_um.at("P minimum gap") == 0);
    CHECK(row.margins_um.at("P maximum gap") == 0);
}

TEST_CASE("Report simultaneous failures without leaking an invalid board", "[reuse]") {
    auto block = circuit();
    auto l = carrier("bad", 4, 160);
    l.movable_mates = false;
    l.routes.at("N").path.back().x -= 2500;
    l.cutouts.push_back({{5000, 2500}, {5000, 3500}, {6000, 3000}});
    l.keepouts.push_back({{5000, 9600}, {5000, 10400}, {6000, 10000}});
    block.links.front().max_delay_ps = 1;
    const auto matrix = reuse::qualify(block, {l});
    const auto& row = matrix.at("bad");
    REQUIRE_FALSE(row.pass());
    CHECK(row.board_text.empty());
    CHECK(row.project_text.empty());
    const auto& p = row.nets.at("P");
    CHECK(p.pair_margin_ohm == Approx(2 - std::abs(p.pair_delta_ohm)));
    CHECK(p.pair_margin_ohm < 0);
    CHECK(p.delay_margin_ps == Approx(1 - p.delay_ps));
    CHECK(p.delay_margin_ps < 0);
    CHECK(p.skew_margin_ps < 0);
    CHECK(row.margins_um.at("P cutout 0") == Approx(-500 - p.width_um / 2));
    CHECK(row.margins_um.at("CLK keepout 1") == Approx(-200 - row.nets.at("CLK").width_um / 2));
    const auto report = reuse::format_matrix(matrix);
    for (auto issue : {"bad_P pair impedance", "bad_P delay", "P skew", "P cutout 0", "CLK keepout 1"})
        CHECK(report.find(issue) != std::string::npos);
}

TEST_CASE("Staggered pair launches use single-ended delay outside the coupled span", "[reuse]") {
    auto layout = carrier("offset", 4, 160);
    layout.routes.at("N").path.front().x += 500;
    const auto row = reuse::qualify(circuit(), {layout}).at(layout.name);
    REQUIRE(row.pass());
    const auto& p = row.nets.at("P");
    const auto& n = row.nets.at("N");
    const auto single = row.nets.at("CLK").delay_ps;
    CHECK(p.delay_ps - n.delay_ps == Approx(single * 500 / 14000));
    CHECK(p.skew_margin_ps == Approx(5 - single * 500 / 14000));
}

TEST_CASE("Bad mappings, infeasible geometry and electrical excursions fail closed", "[reuse]") {
    auto block = circuit();
    auto l = carrier("test", 4, 160, true);
    auto& n = l.routes.at("N");
    SECTION("shorted mapping") { n.net = l.routes.at("P").net; }
    SECTION("wrong terminal") { n.pads[0].pin = "U.1"; }
    SECTION("aliased pad") { n.pads[0].number = "1"; }
    SECTION("fixed pitch exceeds impedance tolerance") { l.movable_mates = false; }
    SECTION("shorted lands") { n.pads[0].diameter_um = 1200; }
    SECTION("cutout crosses a trace") { l.cutouts.push_back({{5000, 2500}, {5000, 3500}, {6000, 3000}}); }
    SECTION("notch crosses a trace") { l.outline[5].x = l.outline[6].x = 9000; l.outline[6].y = 2000; l.cutouts.clear(); }
    SECTION("keepout hits only the land") {
        l.routes.at("CLK").pads[0].diameter_um = 1200;
        l.keepouts.push_back({{2400, 9800}, {2400, 10200}, {2600, 10000}});
    }
    SECTION("impossible synthesis") { block.links.front().single_ohm = 1000; }
    SECTION("delay") { block.links.front().max_delay_ps = 1; }
    SECTION("skew") { n.path.back().x -= 2500; }
    SECTION("nonparallel") { n.path.back().y += 200; }
    SECTION("folded path") { l.routes.at("CLK").path.insert(l.routes.at("CLK").path.begin() + 1, {18000, 10000}); }
    SECTION("unsupported topology") { l.geometry = LineGeometry::Broadside; }
    SECTION("degenerate") { l.outline[1] = l.outline[0]; }
    SECTION("malformed polygon") { std::swap(l.outline[0], l.outline[1]); }
    SECTION("unknown stackup") { l.region = "missing"; }
    SECTION("escaped failed layout") {
        l.name = "name\twith\ncontrols\r\\";
        l.routes.clear();
        CHECK(reuse::format_matrix(reuse::qualify(block, {l})).find("name\\twith\\ncontrols\\r\\\\") != std::string::npos);
        return;
    }
    SECTION("contract errors") {
        CHECK_THROWS(reuse::qualify(block, {l, l}));
        CHECK_THROWS(reuse::qualify(block, {l}, 0));
        block.links[0].mate->sink = "J.3";
        CHECK_THROWS(reuse::qualify(block, {l}));
        return;
    }
    const auto row = reuse::qualify(block, {l}).at("test");
    REQUIRE_FALSE(row.pass());
    CHECK(row.board_text.empty());
    CHECK(row.project_text.empty());
    if (!l.movable_mates) CHECK(std::abs(row.nets.at("N").pair_delta_ohm) > 2);
    if (n.path.back().x == 14500) CHECK(row.nets.at("N").skew_margin_ps < 0);
}
} // namespace

namespace {
using namespace kr::factory;
using D = DeltaKind;

bool found(const Comparison& c, D kind) {
    return std::any_of(c.deltas.begin(), c.deltas.end(), [&](const auto& d) { return d.kind == kind; });
}

TEST_CASE("Returned copper retains connectivity and independent fab floors", "[cam]") {
    Artwork design;
    design["pad"] = {"A", "F", Shape::circle({0, 0}, 300), 300, {}, "V", {}};
    design["via"] = design.at("pad");
    design.at("via").layer = "B";
    design["land"] = {"A", "F", Shape::circle({2000, 0}, 250), 0, {}, {}, {}};
    design["a"] = {"A", "F", Shape::capsule({0, 0}, {2000, 0}, 50), 0, {}, {}, 20};
    design["b"] = {"B", "F", Shape::capsule({0, 800}, {2000, 800}, 50), 0, {}, {}, 20};
    design["c"] = {"A", "B", Shape::capsule({0, 0}, {2000, 0}, 50), 0, {}, {}, {}};
    design["plane"] = {"G", "F", Shape::rect(900, 200, 1100, 500), 0, {}, {}, {}};
    Process process{25, 80, 0.1, 120, 75};
    auto cam = design;
    for (auto& [_, f] : cam) {
        if (f.copper.kind == Shape::Kind::Capsule) f.copper.r += 7.5;
        if (f.drill_um) f.drill_um += 40;
    }
    std::reverse(cam["plane"].copper.pts.begin(), cam["plane"].copper.pts.end());
    SECTION("uniform etch and plating, reversed artwork order") {
        std::swap(cam["a"].copper.a, cam["a"].copper.b);
        const auto c = compare_cam(design, cam, process);
        CHECK(c.pass());
        CHECK(c.etch_um == 15);
        CHECK(c.drill_resize_um == 40);
        CHECK(c.deltas.size() == 5);
        CHECK(found(c, D::Etch));
        CHECK(found(c, D::Plating));
        CHECK(compare_cam(design, design, process).deltas.empty());
    }
    SECTION("controlled width within process but outside electrical limit") {
        design.at("a").max_width_shift_um = 10;
        const auto c = compare_cam(design, cam, process);
        CHECK_FALSE(c.pass());
        CHECK(found(c, D::ImpedanceWidth));
        CHECK_FALSE(found(c, D::UnexpectedWidth));
    }
    SECTION("outlier width generates a short to plane") {
        cam["a"].copper.r = 210;
        const auto c = compare_cam(design, cam, process);
        CHECK(found(c, D::Short));
        CHECK(found(c, D::UnexpectedWidth));
        CHECK(found(c, D::ImpedanceWidth));
    }
    SECTION("changed Gerber region intrudes into another net") {
        cam["plane"].copper.pts.back().y = 0;
        const auto c = compare_cam(design, cam, process);
        CHECK(found(c, D::Geometry));
        CHECK(found(c, D::Short));
    }
    SECTION("new bridge across two nets") {
        cam["bridge"] = {"A", "F", Shape::capsule({500, 0}, {500, 800}, 20), 0, {}, {}, {}};
        const auto c = compare_cam(design, cam, process);
        CHECK(found(c, D::Added));
        CHECK(found(c, D::Short));
    }
    SECTION("severed trace and barrel reassignment") {
        cam["a"].copper.a.x = 500;
        cam["via"].barrel = "V2";
        const auto c = compare_cam(design, cam, process);
        CHECK(found(c, D::Open));
        CHECK(found(c, D::Geometry));
        CHECK(found(c, D::Reassigned));
    }
    SECTION("missing link") {
        cam.erase("a");
        const auto c = compare_cam(design, cam, process);
        CHECK(found(c, D::Removed));
        CHECK(found(c, D::Open));
    }
    SECTION("eccentric and oversized drill") {
        for (auto id : {"pad", "via"}) {
            cam[id].drill_um = 390;
            cam[id].drill_offset.x = 40;
        }
        const auto c = compare_cam(design, cam, process);
        CHECK(found(c, D::Ring));
        CHECK(found(c, D::UnexpectedDrill));
        CHECK(found(c, D::Geometry));
    }
    SECTION("added hole") {
        cam["land"].drill_um = 40;
        CHECK(found(compare_cam(design, cam, process), D::UnexpectedDrill));
    }
    SECTION("barrel shorts to different copper on another layer") {
        cam["via"].net = "B";
        const auto c = compare_cam(design, cam, process);
        CHECK(found(c, D::Reassigned));
        CHECK(found(c, D::Short));
    }
    SECTION("malformed") {
        cam["pad"].drill_um = -1;
        CHECK_THROWS(compare_cam(design, cam, process));
        CHECK_THROWS(compare_cam({}, {}, process));
    }
}

TEST_CASE("Oblique and nadir rays resolve the first opaque body per fillet", "[aoi]") {
    std::vector<Fillet> fillets{{"R1", "1", Mount::Surface, {0, 0}, 0},
                                 {"J1", "2", Mount::ThroughHole, {0, 1200}, 100}};
    std::vector<Body> parts{{"C1", {2000, -500, 2500, 500}, 0, 3500, false},
                            {"J2", {1000, -500, 1500, 500}, 0, 2000, false},
                            {"U1", {-200, 900, 200, 1400}, 500, 1000, true}};
    Station side{"side", Modality::Optical, 0, 45};
    Station top{"top", Modality::Optical};
    Station xray{"xray", Modality::Xray, 0, 45};
    auto rows = inspect(fillets, parts, {top, side, xray});
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].visibility == Approx(2. / 3));
    REQUIRE(rows[0].blocked.size() == 1);
    auto hit = rows[0].blocked.front();
    CHECK(hit.blocker == "J2");
    CHECK(hit.station == "side");
    CHECK(hit.elevation_deg == Approx(45));
    CHECK(hit.horizon_deg == Approx(63.4349488));
    CHECK(hit.distance_um == Approx(std::sqrt(2.) * 1000));
    REQUIRE(rows[1].blocked.size() == 1);
    CHECK(rows[1].blocked[0].station == "top");
    CHECK(rows[1].blocked[0].blocker == "U1");
    CHECK(rows[1].blocked[0].horizon_deg == Approx(90));
    std::reverse(parts.begin(), parts.end());
    CHECK(inspect(fillets, parts, {side}).front().visibility == 0);
    CHECK(inspect(fillets, parts, {top}).front().visibility == 1);
    side.half_angle_deg = 30;
    side.rim_rays = 4;
    auto partial = inspect(fillets, parts, {side}).front();
    CHECK(partial.visibility > 0);
    CHECK(partial.visibility < 1);
    side.azimuth_deg = 180;
    CHECK(inspect(fillets, parts, {side}).front().visibility == 1);
    CHECK_THROWS(inspect(fillets, parts, {}));
    CHECK_THROWS(inspect(fillets, parts, {side, side}));
    side.half_angle_deg = 60;
    CHECK_THROWS(inspect(fillets, parts, {side}));
}
} // namespace

namespace {
namespace hz = kr::hazard;

hz::Revision snapshot() {
    hz::Revision r;
    r.name = "A";
    r.rules["floor"] = {"gap>=100", {}};
    r.rules["local"] = {"edge>=250", Box{250, 100, 800, 200}};
    r.copper["trace"] = {"A", "F.Cu", Shape::capsule({0, 0}, {100, 100}, 20)};
    r.copper["pad"] = {"A", "F.Cu", Shape::circle({120, 100}, 40)};
    auto plane = Shape::rect(-50, -50, 400, 400);
    plane.holes.push_back(Shape::circle({350, 300}, 10));
    r.copper["plane"] = {"G", "In1.Cu", plane};
    r.placements["ic"] = {"U1", "so8", "front", {0, 0, 100, 100}, 0, 1500};
    for (auto domain : {hz::Domain::DRC, hz::Domain::LiveDFx, hz::Domain::IPC4761, hz::Domain::DFSC,
                        hz::Domain::Electrical, hz::Domain::Clearance3D, hz::Domain::SI, hz::Domain::PI}) {
        const auto i = r.findings.size();
        const double x = i * 1000.;
        r.findings.push_back({"h" + std::to_string(i), domain, i ? hz::Severity::Warning : hz::Severity::Error,
                              i ? "B" : "A", i ? "J2" : "U1", i ? "B.Cu" : "F.Cu", "floor",
                              {x, 0, x + 250, 200}, {x + 20, 50}, {x + 95, 50}, 75, 100, "um"});
    }
    return r;
}

TEST_CASE("Explorer filters, diagrams and atomic, threaded review history", "[hazard]") {
    using Dim = hz::Dimension;
    using State = hz::Status;
    hz::Explorer e;
    auto r = snapshot();
    const auto first = e.refresh(r);
    REQUIRE(first.size() == 8);
    CHECK(first.at("h0") == hz::Change::New);
    CHECK(e.group({Dim::Domain}).size() == 8);
    CHECK(e.group({Dim::Severity, Dim::Net}).size() == 2);
    auto diagram = e.at("h0").diagram(20);
    CHECK(diagram.zoom.x0 == -20);
    CHECK(diagram.zoom.y1 == 220);
    CHECK(diagram.from.x == 20);
    CHECK(diagram.to.x == 95);
    CHECK(diagram.label == "75 um measured, 100 um required");
    CHECK_THROWS(e.at("h0").diagram(-1));
    CHECK_FALSE(e.undo());
    CHECK_FALSE(e.redo());
    e.comment("h0", {"c1", "", "Al", "Check \"gap\"\n\\again"});
    CHECK_THROWS(e.comment("h0", {"c1", "", "Bob", "duplicate"}));
    CHECK_THROWS(e.comment("h0", {"c2", "c3", "Bob", "orphan"}));
    e.comment("h0", {"c2", "c1", "Bob", "confirmed"});
    CHECK(e.at("h0").review.comments.back().parent == "c1");
    CHECK_THROWS(e.waive({"h0", "missing"}, "Al", "partial"));
    CHECK(e.at("h0").review.status == State::Open);
    e.waive({"h1", "h0"}, "Al", "local exception");
    CHECK(e.at("h0").review.waiver->fingerprint.size() == 64);
    CHECK(e.at("h0").review.waiver->fingerprint == e.at("h0").fingerprint);
    hz::Filter filter{{hz::Domain::DRC}, {hz::Severity::Error}, {"A"}, {"U1"}, {"F.Cu"}, {State::Waived}};
    auto groups = e.group({Dim::Domain, Dim::Severity, Dim::Net, Dim::Component, Dim::Layer, Dim::Status}, filter);
    REQUIRE(groups.size() == 1);
    CHECK(groups.at({"DRC", "Error", "A", "U1", "F.Cu", "Waived"}) == std::vector<std::string>{"h0"});
    CHECK(e.undo());
    CHECK(e.at("h0").review.status == State::Open);
    CHECK(e.at("h1").review.status == State::Open);
    CHECK(e.group({}, filter).empty());
    CHECK(e.redo());
    CHECK(e.at("h1").review.status == State::Waived);
    CHECK(e.undo());
    CHECK(e.undo());
    CHECK(e.at("h0").review.comments.size() == 1);
    e.comment("h0", {"c3", "c1", "Cal", "new reply"});
    CHECK_FALSE(e.redo());
    detail::JsonValue json;
    std::string error;
    const auto audit = e.audit_json();
    REQUIRE(detail::StrictJsonParser(audit).parse(json, error));
    const auto& events = json.obj_val.at("events").arr_val;
    REQUIRE(events.size() == 9);
    CHECK(events.at(1).obj_val.at("text").str_val == "Check \"gap\"\n\\again");
    CHECK(events.at(3).obj_val.at("items").arr_val.size() == 2);
    CHECK(events.at(4).obj_val.at("event").int_val == 3);
}

TEST_CASE("Waivers depend on local copper, footprints and rules, never the revision name", "[hazard]") {
    using hz::Change;
    auto r = snapshot();
    hz::Explorer e, other;
    e.refresh(r);
    std::reverse(r.findings.begin(), r.findings.end());
    other.refresh(r);
    CHECK(other.audit_json() == e.audit_json());
    e.comment("h0", {"c", "", "Al", "checked"});
    e.waive({"h0", "h1"}, "Al", "prototype");
    r.name = "B";
    r.copper["far"] = {"N", "B.Cu", Shape::circle({10000, 0}, 50)};
    r.placements["far"] = {"C4", "chip", "back", {9000, 100, 9200, 200}, 0, 10};
    r.findings.front().id = "other";
    const auto unchanged = e.refresh(r);
    CHECK(unchanged.at("h0") == Change::Persisting);
    CHECK(unchanged.at("other") == Change::New);
    CHECK(unchanged.at("h7") == Change::Fixed);
    CHECK(e.at("h0").review.status == hz::Status::Waived);
    CHECK_FALSE(e.undo());
    const auto saved = r;
    r.name = "C";
    SECTION("width") { r.copper.at("trace").shape.r += 0.001; }
    SECTION("endpoint") { r.copper.at("trace").shape.b.y -= 1; }
    SECTION("removed") { r.copper.erase("trace"); }
    SECTION("added") { r.copper.at("far").shape.a = {300, 0}; }
    SECTION("region contour") { r.copper.at("plane").shape.holes.front().r += 2; }
    SECTION("same envelope, new orientation") { r.placements.at("ic").angle_deg = 180; }
    SECTION("placement") { r.placements.at("ic").bounds.x0 = 1; }
    SECTION("touching rule") { r.rules.at("local").definition = "edge>=260"; }
    SECTION("global rule") { r.rules.at("floor").definition = "gap>=101"; }
    SECTION("limit") { r.findings.back().required += 1; }
    SECTION("bad refresh is atomic") {
        const auto log = e.audit_json();
        r.findings.push_back(r.findings.back());
        CHECK_THROWS(e.refresh(r));
        r.rules.clear();
        CHECK_THROWS(e.refresh(r));
        CHECK(e.audit_json() == log);
        return;
    }
    const auto diff = e.refresh(r);
    CHECK(diff.at("h0") == Change::WaiverInvalidated);
    CHECK(diff.at("h1") == (r.rules.at("floor").definition == "gap>=101" ? Change::WaiverInvalidated
                                                                        : Change::Persisting));
    const auto& row = e.at("h0");
    CHECK(row.review.status == hz::Status::Invalidated);
    CHECK(row.review.waiver->fingerprint != row.fingerprint);
    CHECK(row.review.comments.front().text == "checked");
    CHECK(e.audit_json().find("WaiverInvalidated") != std::string::npos);
    e.refresh(saved);
    CHECK(e.at("h0").review.status == hz::Status::Invalidated);
    e.waive({"h0"}, "Bo", "reviewed again");
    CHECK(e.at("h0").review.status == hz::Status::Waived);
}
} // namespace
