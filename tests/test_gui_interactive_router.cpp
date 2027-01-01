// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/gui_interactive_router.hpp"
#include "kr/input_sha256.hpp"
#include "kr/stackup_dispersion.hpp"
#include "kicad_drc.hpp"
#include "route_checks.hpp"
#include "test_environment.hpp"
#include "trunk_fixture.hpp"

#include <algorithm>
#include <sstream>

#include <catch2/generators/catch_generators.hpp>
#include <catch2/catch_approx.hpp>
#include <catch2/matchers/catch_matchers.hpp>
#include <chrono>
#include <cmath>
#include <iostream>

namespace {
using namespace kr;
namespace fs = std::filesystem;
const RouteAnchor start{"SIG", {3000, 5000}};
constexpr Vec2 finish{18000, 5000};

struct Files {
    fs::path dir = krtest::create_test_directory(fs::temp_directory_path() / "kr-route866");
    fs::path file = dir / "test.kicad_pcb";
    GuiDocument doc;
    ~Files() { fs::remove_all(dir); }
    void open(const std::string& text) {
        std::ofstream(file, std::ios::binary) << text;
        doc.open(file);
    }
    void check(const std::string& original) {
        const auto text = doc.snapshot().design->board;
        const auto hash = input_sha256(text);
        REQUIRE(hash != input_sha256(original));
        doc.undo();
        CHECK_FALSE(doc.can_undo());
        CHECK(input_sha256(doc.snapshot().design->board) == input_sha256(original));
        doc.redo();
        CHECK(input_sha256(doc.snapshot().design->board) == hash);
        const auto m = make_native_board_for_routing(read_kicad_input(text, "result.kicad_pcb"));
        RouteResult routes;
        routes.nets.resize(m.board.nets.size());
        for (int n = 0; n < int(m.board.nets.size()); ++n) CHECK(krtest::copper_connected(m.board, routes, n, true));
        CHECK(verify_routes(m.board, routes, m.options()).empty());
        if (krtest::find_kicad_cli().empty()) {
            REQUIRE_FALSE(krtest::require_live_kicad());
            return;
        }
        doc.save();
        const auto output = dir / "report.json";
        const auto cmd = "\"" + krtest::find_kicad_cli() +
            "\" pcb drc --all-track-errors --severity-all --format json --output \"" +
            output.string() + "\" \"" + file.string() + "\"";
        REQUIRE(krtest::run_cmd_quiet(cmd) == 0);
        std::ifstream in(output);
        const std::string report{std::istreambuf_iterator<char>(in), {}};
        INFO(report);
        CHECK(report.find("\"violations\": []") != report.npos);
        CHECK(report.find("\"unconnected_items\": []") != report.npos);
    }
};

std::string fixture(const char* path = "interactive-866.kicad_pcb") {
    std::ifstream file(path);
    REQUIRE(file.good());
    return {std::istreambuf_iterator<char>(file), {}};
}

TEST_CASE_METHOD(Files, "Heal two or four copper layers and commit the route in one step", "[canvas866][heal878]") {
    auto text = fixture("interactive-878.kicad_pcb");
    const bool inner = GENERATE(false, true);
    if (inner) {
        text.insert(text.find("(2 \"B.Cu\""), "(4 \"In1.Cu\" signal) (6 \"In2.Cu\" signal) ");
        text.insert(text.find("\"B.Cu\"", text.find("(zone ")), "\"In1.Cu\" \"In2.Cu\" ");
    }
    open(text);
    GuiInteractiveRouter router(doc.snapshot(), start, false, 4);
    CHECK_FALSE(router.copper());
    CanvasRoute q;
    q.copper_rules.push_back({zone::InstanceRule::Kind::Zone, 0, 1000});
    CHECK_THROWS(router.preview("F.Cu", finish, q));
    CHECK_FALSE(router.copper());
    CHECK_THROWS(router.commit(doc));
    q.copper_rules[0].clearance_nm = 350000;
    router.preview("F.Cu", {12000, 4500}, q);
    REQUIRE(router.copper());
    const auto partial = router.copper()->fills();
    router.preview("F.Cu", finish, q);
    const auto& h = *router.copper();
    CHECK(h.fills() == zone::refill_zones(h.board()));
    REQUIRE(h.fills().size() == (inner ? 4 : 2));
    CHECK(partial[0] != h.fills()[0]);
    for (std::size_t i = 1; i < partial.size(); ++i) CHECK(partial[i].islands == h.fills()[i].islands);
    CHECK_FALSE(doc.can_undo());
    router.commit(doc);
    CHECK_FALSE(router.copper());
    const auto after = read_kicad_pcb(doc.snapshot().design->board);
    REQUIRE(after.zones.size() == 1);
    for (std::size_t i = 0; i < h.fills().size(); ++i) {
        const auto polys = after.filled_polygons_on_layer(h.board().zones[i].layer);
        REQUIRE(polys.size() == 1);
        REQUIRE(h.fills()[i].islands.size() == 1);
        const auto& pts = polys[0]->pts_um;
        std::int64_t twice_area = 0;
        auto a = pts.back();
        for (auto b : pts) {
            twice_area += std::llround(a.x * 1000) * std::llround(b.y * 1000) -
                          std::llround(a.y * 1000) * std::llround(b.x * 1000);
            a = b;
        }
        CHECK(static_cast<std::uint64_t>(twice_area) == h.fills()[i].islands[0].twice_area_nm2);
    }
    check(text);
    if (!krtest::find_kicad_cli().empty()) {
        const auto cmd = "\"" + krtest::find_kicad_cli() +
            "\" pcb drc --refill-zones --severity-all --exit-code-violations --output \"" +
            (dir / "refilled.rpt").string() + "\" \"" + file.string() + "\"";
        CHECK(krtest::run_cmd_quiet(cmd) == 0);
    }
}

TEST_CASE_METHOD(Files, "The canvas commits the run, Gloss and pruning in one step", "[canvas866]") {
    const auto before = fixture();
    const auto mode = GENERATE(PnsMode::Walkaround, PnsMode::HugAndPush, PnsMode::PushAndShove);
    CanvasRoute q;
    q.mode = mode;
    q.corners = {{5000, 3000}, {16000, 3000}};
    SECTION("Gloss removes the dogleg") {}
    SECTION("keep 45 degree corners") { q.gloss = false; }
    SECTION("arc") { q.arc = true; q.corners = {{10500, 3500}}; }
    open(before);
    std::string expected;
    for (int threads : {1, 4, 1}) {
        GuiInteractiveRouter router(doc.snapshot(), start, false, threads);
        REQUIRE_THROWS(router.preview("Edge.Cuts", finish, q));
        CHECK_FALSE(doc.can_undo());
        const auto& edit = router.preview("F.Cu", finish, q);
        CHECK(edit.remove_top_level_indices.size() == 3);
        CHECK(edit.add_segments.size() == (q.arc ? 0 : q.gloss ? 1 : 3));
        router.commit(doc);
        const auto hash = input_sha256(doc.snapshot().design->board);
        if (expected.empty()) expected = hash;
        CHECK(hash == expected);
        doc.undo();
        CHECK(doc.snapshot().design->board == before);
    }
    doc.redo();
    check(before);
}

TEST_CASE_METHOD(Files, "Reject stale copper and keep the document intact", "[canvas866]") {
    auto text = fixture();
    SECTION("KeepLoop") {
        text.insert(text.rfind(')'), "(property \"KeepLoop\" \"SIG\")");
        open(text);
        GuiInteractiveRouter router(doc.snapshot(), start);
        CHECK(router.preview("F.Cu", finish, {}).remove_top_level_indices.empty());
    }
    SECTION("lock") {
        text.insert(text.find("(segment") + 8, " (locked yes)");
        open(text);
        GuiInteractiveRouter router(doc.snapshot(), start);
        CHECK(router.preview("F.Cu", finish, {}).remove_top_level_indices.empty());
    }
    SECTION("KeepLoop on a single segment") {
        text.insert(text.find("(segment") + 8, " (property \"KeepLoop\" \"yes\")");
        open(text);
        GuiInteractiveRouter router(doc.snapshot(), start);
        CHECK(router.preview("F.Cu", finish, {}).remove_top_level_indices.empty());
    }
    SECTION("arc through the board edge") {
        open(text);
        GuiInteractiveRouter router(doc.snapshot(), start);
        CanvasRoute q;
        q.arc = true;
        q.corners = {{10500, -1000}};
        router.preview("F.Cu", finish, q);
        REQUIRE_THROWS(router.commit(doc));
    }
    SECTION("stale") {
        open(text);
        GuiInteractiveRouter router(doc.snapshot(), start);
        router.preview("F.Cu", finish, {});
        doc.open(file);
        CHECK_THROWS(router.commit(doc));
    }
    SECTION("invalid sample") {
        open(text);
        GuiInteractiveRouter router(doc.snapshot(), start);
        router.preview("F.Cu", finish, {});
        CHECK_THROWS(router.preview("B.Cu", finish, {}));
        CHECK_THROWS(router.commit(doc));
        router.preview("F.Cu", {10000, 5000}, {});
        CHECK_THROWS(router.commit(doc));
        CHECK_THROWS(GuiInteractiveRouter(doc.snapshot(), start, true));
    }
    CHECK_FALSE(doc.can_undo());
    CHECK_FALSE(doc.preview());
    CHECK(doc.snapshot().design->board == text);
}

TEST_CASE_METHOD(Files, "Push the adjacent track and remove the old path together", "[canvas866]") {
    auto text = fixture();
    text.insert(text.find("(net 1"), "(net 2 \"OTHER\")\n  ");
    text.insert(text.rfind(')'), R"(
      (footprint "Pin" (layer "F.Cu") (at 1 3.85)
        (property "Reference" "U1" (at 0 0) (layer "F.SilkS") (hide yes))
        (pad "1" smd circle (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 2 "OTHER")))
      (footprint "Pin" (layer "F.Cu") (at 21 3.85)
        (property "Reference" "U2" (at 0 0) (layer "F.SilkS") (hide yes))
        (pad "1" smd circle (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 2 "OTHER")))
      (segment (start 1 3.85) (end 21 3.85) (width 0.2) (layer "F.Cu") (net 2)))");
    CanvasRoute q;
    q.gloss = false;
    q.corners = {{8000, 4100}, {13000, 4100}};
    q.mode = GENERATE(PnsMode::HugAndPush, PnsMode::PushAndShove);
    SECTION("move the track") {
        open(text);
        GuiInteractiveRouter router(doc.snapshot(), start);
        const auto& edit = router.preview("F.Cu", finish, q);
        REQUIRE(edit.remove_top_level_indices.size() == 4);
        REQUIRE(edit.add_segments.size() > 4);
        router.commit(doc);
        check(text);
    }
    SECTION("a lock stops the whole transaction") {
        text.insert(text.rfind("(segment") + 8, " (locked yes)");
        open(text);
        GuiInteractiveRouter router(doc.snapshot(), start);
        CHECK_THROWS(router.preview("F.Cu", finish, q));
        CHECK_THROWS(router.commit(doc));
        CHECK_FALSE(doc.can_undo());
        CHECK(doc.snapshot().design->board == text);
    }
}

TEST_CASE_METHOD(Files, "An old arc has the same removal and lock rules as a track", "[canvas866]") {
    auto text = fixture();
    text.resize(text.find("(segment"));
    text += R"((arc (start 3 5) (mid 10.5 7) (end 18 5) (width 0.2) (layer "F.Cu") (net 1))))";
    open(text);
    GuiInteractiveRouter router(doc.snapshot(), start);
    REQUIRE(router.preview("F.Cu", finish, {}).remove_top_level_indices.size() == 1);
    router.commit(doc);
    CHECK(read_kicad_pcb(doc.snapshot().design->board).arcs.empty());
    check(text);
}

RoutingProfile profile(bool back) {
    RoutingProfile p;
    p.name = "line";
    p.net_class = "Default";
    p.layer = back ? "B.Cu" : "F.Cu";
    p.region = "main";
    p.frequency_hz = 2e9;
    p.stack.library.materials["core"] = {2116, 55, 4.05, 0.016, 1e9};
    auto& r = p.stack.regions[p.region];
    for (auto layer : {"F.Cu", "In1.Cu", "In2.Cu", "B.Cu"}) {
        auto& f = r.foils.emplace_back();
        f.layer = layer;
        f.reference_plane = f.layer.starts_with("In");
        f.thickness_um = 18;
        if (f.layer != "B.Cu") f.below.push_back({"core", PlyKind::Core, f.layer == "In2.Cu" ? 240. : 200.});
    }
    p.grid_um = 10;
    p.min_width_um = p.min_gap_um = 100;
    p.max_width_um = p.max_gap_um = 500;
    p.tolerance_ohm = 1;
    ImpedanceSynthesizer solver(p.stack);
    StackupTrace trace{p.region, p.layer, p.geometry, p.frequency_hz, back ? 240. : 200.};
    p.z0_ohm = solver.solve(trace).impedance_ohm;
    trace.differential = true;
    trace.spacing_um = back ? 360 : 300;
    p.zdiff_ohm = solver.solve(trace).impedance_ohm;
    return p;
}

TEST_CASE_METHOD(Files, "The same route changes width at a plated pad", "[canvas866]") {
    auto text = fixture();
    text.resize(text.find("(segment"));
    text.insert(text.find("(2 \"B.Cu\""), "(4 \"In1.Cu\" signal) (6 \"In2.Cu\" signal) ");
    const std::string pad = R"(smd circle (at 0 0) (size 0.5 0.5) (layers "F.Cu"))";
    while (text.find(pad) != text.npos)
        text.replace(text.find(pad), pad.size(), R"(thru_hole circle (at 0 0) (size 1 1) (drill 0.5) (layers "*.Cu"))");
    for (const auto& p : {profile(false), profile(true)})
        text += "(property \"RoutingProfile." + p.layer + "\" " + quote_kicad_string(p.to_json()) + ")";
    text += ")";
    SECTION("switch before commit") {
        open(text);
        GuiInteractiveRouter router(doc.snapshot(), start);
        CHECK(router.preview("F.Cu", finish, {}).add_segments.at(0).width_um == 200);
        const auto& edit = router.preview("B.Cu", finish, {});
        REQUIRE(edit.add_segments.at(0).width_um == 240);
        REQUIRE(edit.add_segments.at(0).layer == "B.Cu");
        router.commit(doc);
        check(text);
    }
    SECTION("do not choose between two profiles for the same layer") {
        text.insert(text.rfind(')'), "(property \"RoutingProfile.copy\" " + quote_kicad_string(profile(false).to_json()) + ")");
        open(text);
        CHECK_THROWS(GuiInteractiveRouter(doc.snapshot(), start));
    }
}

std::string pair_fixture() {
    const auto front = profile(false);
    const auto back = profile(true);
    auto text = front.stack.to_kicad_pcb(front.region);
    text.resize(text.rfind(')'));
    text += R"((net 1 "DATA_P") (net 2 "DATA_N")
        (footprint "Pin" (layer "F.Cu") (at 3 5) (property "Reference" "J1")
          (pad "1" smd rect (at 0 0) (size 0.2 0.2) (layers "F.Cu") (net 1 "DATA_P"))
          (pad "2" smd rect (at 0 0.5) (size 0.2 0.2) (layers "F.Cu") (net 2 "DATA_N")))
        (footprint "Pin" (layer "F.Cu") (at 18 5) (property "Reference" "J2")
          (pad "1" smd rect (at 0 0) (size 0.2 0.2) (layers "F.Cu") (net 1 "DATA_P"))
          (pad "2" smd rect (at 0 0.5) (size 0.2 0.2) (layers "F.Cu") (net 2 "DATA_N")))
        (gr_rect (start 0 0) (end 22 15) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts")))";
    for (const auto& p : {front, back})
        text += "(property \"RoutingProfile." + p.layer + "\" " + quote_kicad_string(p.to_json()) + ")";
    return text + ")";
}

TEST_CASE_METHOD(Files, "Switch the active profile before the last click", "[canvas866]") {
    const auto text = pair_fixture();
    open(text);
    for (bool paired : {false, true}) {
        GuiInteractiveRouter router(doc.snapshot(), {"DATA_P", start.point}, paired);
        const auto f = router.dimensions("F.Cu"), b = router.dimensions("B.Cu");
        CHECK(f.width_um == 200);
        CHECK(b.width_um == 240);
        CHECK_THROWS(router.dimensions("In1.Cu"));
        if (!paired) {
            CHECK_FALSE(f.gap_um);
            continue;
        }
        CHECK(f.gap_um == 300);
        CHECK(b.gap_um == 360);
        const auto& edit = router.preview("F.Cu", finish, {});
        REQUIRE(edit.add_segments.size() == 2);
        REQUIRE(router.timing().delay);
        CHECK(router.timing().delay->used > 0);
        CHECK(router.timing().delay->color == TimingColor::Unavailable);
        CHECK(edit.add_segments[1].start_um.y - edit.add_segments[0].start_um.y == 500);
        router.commit(doc);
        check(text);
    }
}
TEST_CASE_METHOD(Files, "Trunk preview and history preserve native board bytes", "[trunk][canvas883]") {
    const int count = GENERATE(8, 16);
    krtest::TrunkFixture f(count);
    open(f.text);
    const auto original = input_sha256(f.text);
    GuiTrunkRouter router;
    std::string expected;
    for (int threads : {1, 4, 1}) {
        std::reverse(f.starts.begin(), f.starts.end());
        router.preview(doc.snapshot(), "F.Cu", f.starts, f.stroke, threads);
        REQUIRE_FALSE(router.ghost().empty());
        CHECK_FALSE(doc.preview());
        CHECK_FALSE(doc.can_undo());
        CHECK(input_sha256(doc.snapshot().design->board) == original);
        router.reject();
        CHECK(router.ghost().empty());
        CHECK_THROWS(router.commit(doc));
        CHECK(input_sha256(doc.snapshot().design->board) == original);
        router.preview(doc.snapshot(), "F.Cu", f.starts, f.stroke, threads);
        const auto& ghost = router.ghost();
        REQUIRE(ghost.front().net_name == "D" + std::to_string(count));
        REQUIRE(ghost.back().net_name == "D1");
        const double edge = count == 8 ? 18600 : 17000;
        bool hugs = false;
        for (const auto& s : ghost) {
            if (s.net_name == "D1" && s.start_um.x < 21000 && s.end_um.x > 28000) {
                CHECK(s.start_um.y >= edge + 660);
                CHECK(s.start_um.y <= edge + 660.002);
                hugs = true;
            }
        }
        CHECK(hugs);
        router.commit(doc);
        CHECK(router.ghost().empty());
        const auto hash = input_sha256(doc.snapshot().design->board);
        if (expected.empty()) expected = hash;
        CHECK(hash == expected);
        doc.undo();
        CHECK_FALSE(doc.can_undo());
        CHECK(input_sha256(doc.snapshot().design->board) == original);
    }
    doc.redo();
    check(f.text);
}

TEST_CASE_METHOD(Files, "A bent stroke joins two rows of existing escape tracks", "[trunk][canvas883]") {
    krtest::TrunkFixture f(8);
    std::ostringstream ends;
    for (int i = 1; i <= 8; ++i) {
        auto& source = f.starts[i - 1];
        source.point.x = 5000;
        const double y = source.point.y / 1000;
        const double target = 20 + (i - 4.5) * 0.9;
        ends << "(segment (start 3 " << y << ") (end 5 " << y << ") (width 0.2) (layer \"F.Cu\") (net " << i
             << "))\n(segment (start 61 " << target << ") (end 63 " << target
             << ") (width 0.2) (layer \"F.Cu\") (net " << i << "))\n";
    }
    f.text.insert(f.text.rfind(')'), ends.str());
    open(f.text);
    GuiTrunkRouter router;
    const std::vector<Vec2> stroke{{5000, 20000}, {13000, 20000}, {20000, 20700}, {47000, 20700},
                                   {53000, 20000}, {61000, 20000}};
    router.preview(doc.snapshot(), "F.Cu", f.starts, stroke);
    REQUIRE_FALSE(router.ghost().empty());
    CHECK(router.ghost().front().start_um.x == 5000);
    CHECK(router.ghost().back().end_um.x == 61000);
    CHECK(std::ranges::any_of(router.ghost(), [](const auto& s) {
        return s.start_um.x > 10000 && s.end_um.x < 22000 && s.end_um.y - s.start_um.y > 500;
    }));
    router.commit(doc);
    check(f.text);
}

TEST_CASE_METHOD(Files, "An invalid stroke cannot commit an earlier trunk", "[trunk][canvas883]") {
    krtest::TrunkFixture f(8);
    GuiTrunkRouter router;
    SECTION("A keepout cuts the corridor") {
        f.text.insert(f.text.rfind(')'), R"((zone (net 0) (layer "F.Cu") (hatch edge 0.5)
          (keepout (tracks not_allowed) (vias not_allowed) (pads allowed) (copperpour allowed) (footprints allowed))
          (polygon (pts (xy 45 0) (xy 46 0) (xy 46 40) (xy 45 40)))))");
        open(f.text);
        CHECK_THROWS(router.preview(doc.snapshot(), "F.Cu", f.starts, f.stroke));
    }
    SECTION("A plane blocks the corridor") {
        f.text.insert(f.text.rfind(')'), R"((zone (net 90) (layer "F.Cu")
          (polygon (pts (xy 45 0) (xy 46 0) (xy 46 40) (xy 45 40)))))");
        open(f.text);
        CHECK_THROWS(router.preview(doc.snapshot(), "F.Cu", f.starts, f.stroke));
    }
    SECTION("Copper blocks the escape") {
        f.text.insert(f.text.rfind(')'), R"((segment (start 5 0) (end 5 40) (width 0.2) (layer "F.Cu") (net 90)))");
        open(f.text);
        CHECK_THROWS(router.preview(doc.snapshot(), "F.Cu", f.starts, f.stroke));
    }
    SECTION("The net has a third open pad") {
        f.text.insert(f.text.rfind(')'), R"((footprint "Pin" (layer "F.Cu") (at 2 3)
          (property "Reference" "J3" (at 0 0) (layer "F.SilkS") (hide yes))
          (pad "1" smd circle (at 0 0) (size 0.4 0.4) (layers "F.Cu") (net 1 "D1"))))");
        open(f.text);
        CHECK_THROWS_WITH(router.preview(doc.snapshot(), "F.Cu", f.starts, f.stroke), "disconnected D1");
    }
    SECTION("The same revision belongs to another board") {
        open(f.text);
        auto copy = std::make_shared<GuiDesign>(*doc.snapshot().design);
        copy->board += "\n";
        router.preview({doc.revision(), copy}, "F.Cu", f.starts, f.stroke);
    }
    SECTION("The file changes") {
        open(f.text);
        router.preview(doc.snapshot(), "F.Cu", f.starts, f.stroke);
        doc.open(file);
    }
    SECTION("Incompatible contacts or geometry") {
        open(f.text);
        router.preview(doc.snapshot(), "F.Cu", f.starts, f.stroke);
        std::string layer = "F.Cu";
        SECTION("no layer") { layer = "Edge.Cuts"; }
        SECTION("wrong layer") { layer = "B.Cu"; }
        SECTION("duplicate") { f.starts.push_back(f.starts.front()); }
        SECTION("no guide") { f.stroke.clear(); }
        SECTION("no target") { f.stroke.back() = f.stroke.front(); }
        SECTION("outside") { f.stroke[1].y = -30000; }
        CHECK_THROWS(router.preview(doc.snapshot(), layer, f.starts, f.stroke));
        CHECK(router.ghost().empty());
    }
    CHECK_THROWS(router.commit(doc));
    CHECK_FALSE(doc.can_undo());
    CHECK_FALSE(doc.preview());
    CHECK(doc.snapshot().design->board == f.text);
}

TEST_CASE_METHOD(Files, "Unpack and weave two pin banks in one document edit", "[trunk][sketch890]") {
    const int count = GENERATE(16, 32);
    krtest::SketchFixture f(count, true);
    // Change layer twice on the upper branch. Keep both via rows
    // outside the opening between the two fences.
    const double y = 27000. - count * 250;
    f.trunks[1].guide.back().x = 78000;
    f.trunks[2].guide.back().x = 112000;
    f.trunks.push_back({1, "F.Cu", {{97000, y}, {102000, y}}, 16000000});
    f.trunks.push_back({3, "B.Cu", {{102000, y}, {108000, y}}, 16000000});
    f.trunks.push_back({4, "F.Cu", {{108000, y}, {112000, y}}, 16000000});
    open(f.text);
    const auto source = input_sha256(f.text);
    GuiTrunkRouter router;
    std::string expected;
    for (int threads : {1, 4, 1}) {
        std::reverse(f.starts.begin(), f.starts.end());
        router.preview_sketch(doc.snapshot(), f.starts, f.trunks, threads);
        REQUIRE(router.ghost_vias().size() >= std::size_t(count + 2));
        for (double x : {102000., 108000.})
            CHECK(std::count_if(router.ghost_vias().begin(), router.ghost_vias().end(),
                                [&](const auto& via) { return via.position_um.x == x; }) == count / 2);
        CHECK_FALSE(doc.preview());
        CHECK(input_sha256(doc.snapshot().design->board) == source);
        router.reject();
        CHECK(router.ghost_vias().empty());
        CHECK_THROWS(router.commit(doc));
        CHECK(input_sha256(doc.snapshot().design->board) == source);
        router.preview_sketch(doc.snapshot(), f.starts, f.trunks, threads);
        router.commit(doc);
        const auto hash = input_sha256(doc.snapshot().design->board);
        if (expected.empty()) expected = hash;
        CHECK(hash == expected);
        doc.undo();
        CHECK_FALSE(doc.can_undo());
        CHECK(input_sha256(doc.snapshot().design->board) == source);
    }
    doc.redo();
    CHECK(input_sha256(doc.snapshot().design->board) == expected);
    check(f.text);
}

TEST_CASE_METHOD(Files, "An invalid sketch replaces the complete draft", "[trunk][sketch890]") {
    krtest::SketchFixture f(16);
    open(f.text);
    GuiTrunkRouter router;
    router.preview_sketch(doc.snapshot(), f.starts, f.trunks);
    SECTION("Invalid ancestry") { f.trunks[1].parent = 2; }
    SECTION("Ambiguous targets") { f.trunks[1].guide = f.trunks[2].guide; }
    SECTION("No room in one branch") { f.trunks[1].width_nm = 3000000; }
    SECTION("No targets on the selected layer") { f.trunks[1].layer = "B.Cu"; }
    CHECK_THROWS(router.preview_sketch(doc.snapshot(), f.starts, f.trunks));
    CHECK(router.ghost().empty());
    CHECK(router.ghost_vias().empty());
    CHECK_THROWS(router.commit(doc));
    CHECK_FALSE(doc.can_undo());
    CHECK(doc.snapshot().design->board == f.text);
}

std::string timed_pair(double package) {
    auto text = pair_fixture();
    auto add = [&](const KiCadBoardProperty& prop) {
        text.insert(text.rfind(')'), "(property " + quote_kicad_string(prop.key) + " " +
                                      quote_kicad_string(prop.value) + ")");
    };
    PairDelayCalibration cal;
    cal.layers = {{"F.Cu", 5, 0, "coupon"}};
    add(encode_layer_delay_calibration_property(cal));
    add({"hyperroute.phase_window_um.DATA_P", "2500"});
    DiffPairIntent pair;
    pair.name = "DATA";
    pair.net_p = "DATA_P";
    pair.net_n = "DATA_N";
    add(encode_pair_intent_property(pair));
    XSignalGroupSpec group;
    group.name = "bus";
    group.xsignal_names = {"P", "N"};
    group.target_delay_ps = 50;
    group.tolerance_ps = 12;
    group.intra_pair_skew_ps = 5;
    group.time_matching = true;
    add(encode_xsignal_group_property(group));
    for (bool pos : {false, true}) {
        XSignalSpec leg;
        leg.name = pos ? "P" : "N";
        leg.start_pin = pos ? "J1-1" : "J1-2";
        leg.end_pin = pos ? "J2-1" : "J2-2";
        leg.polarity = pos ? XSignalPolarity::Positive : XSignalPolarity::Negative;
        leg.diff_pair_name = pair.name;
        leg.group_name = group.name;
        leg.start_package_delay_ps = pos ? package : 0;
        leg.end_package_delay_ps = 0;
        leg.budget.max_delay_ps = 70;
        add(encode_xsignal_property(leg));
    }
    return text;
}

TEST_CASE_METHOD(Files, "Live delay and skew bars follow the active pair and clear on refusal", "[item876]") {
    for (double package : {0., 4., 6.}) {
        open(timed_pair(package));
        GuiInteractiveRouter router(doc.snapshot(), {"DATA_P", start.point}, true);
        for (double x : {13000., 15000., 18000.}) {
            router.preview("F.Cu", {x, 5000}, {});
            const auto& hud = router.timing();
            INFO(hud.phase.reason);
            REQUIRE(hud.delay);
            REQUIRE(hud.relative);
            REQUIRE(hud.static_phase);
            REQUIRE(hud.dynamic_phase);
            CHECK(hud.delay->used == Catch::Approx((x - 3000) * 0.005 + package));
            CHECK(hud.phase.worst_time.end_um == Catch::Approx(2500));
            const auto light = package == 0 ? TimingColor::Green : package == 4 ? TimingColor::Yellow : TimingColor::Red;
            CHECK(hud.static_phase->color == light);
            CHECK(hud.dynamic_phase->color == light);
            if (package == 0) {
                const auto motion = x == 13000 ? TimingColor::Green : x == 15000 ? TimingColor::Yellow : TimingColor::Red;
                CHECK(hud.delay->color == motion);
                CHECK(hud.relative->color == motion);
            }
        }
        CHECK_THROWS(router.preview("In1.Cu", finish, {}));
        CHECK_FALSE(router.timing().delay);
        CHECK_FALSE(doc.can_undo());
    }
}

TEST_CASE_METHOD(Files, "Replay the pair cursor trace at one and four threads", "[item876][cursor876]") {
    using Clock = std::chrono::steady_clock;
    const auto original = timed_pair(4);
    std::string reference;
    auto worst = Clock::duration::zero();
    for (int workers : {1, 4}) {
        open(original);
        GuiInteractiveRouter router(doc.snapshot(), {"DATA_P", start.point}, true, workers);
        std::ostringstream trace;
        trace << std::hexfloat;
        router.preview("F.Cu", {5000, 5000}, {});
        for (int i = 0; i <= 128; ++i) {
            const double x = 5200 + 100 * i;
            const auto before = Clock::now();
            const auto& edit = router.preview("F.Cu", {x, 5000}, {});
            const auto& hud = router.timing();
            worst = std::max(worst, Clock::now() - before);
            REQUIRE(edit.add_segments.size() == 2);
            for (const auto& m : {hud.delay, hud.relative, hud.static_phase, hud.dynamic_phase}) {
                REQUIRE(m);
                trace << m->used << ' ' << m->limit << ' ' << int(m->color) << '\n';
            }
            const auto& window = hud.phase.worst_time;
            trace << window.start_um << ' ' << window.end_um << ' ' << window.delta_ps << ' ' << window.delta_um << '\n';
        }
        router.commit(doc);
        trace << doc.snapshot().design->board;
        if (reference.empty()) reference = trace.str();
        REQUIRE(trace.str() == reference);
        if (workers == 4) check(original);
    }
    if (std::getenv("KR_TIMING_BENCH")) {
        std::cout << "258 previews, max us " << std::chrono::duration<double, std::micro>(worst).count()
                  << ", replay " << input_sha256(reference) << '\n';
        CHECK(worst < std::chrono::milliseconds(2));
    }
}
}  // namespace

TEST_CASE_METHOD(Files, "The reverse route keeps the package and the independent window limit", "[item876]") {
    auto text = timed_pair(4);
    text.insert(text.rfind(')'), R"((property "hyperroute.phase_limit_ps.DATA_P" "3")
                                  (property "hyperroute.phase_limit_um.DATA_P" "10"))");
    open(text);
    GuiInteractiveRouter router(doc.snapshot(), {"DATA_P", finish}, true);
    router.preview("F.Cu", start.point, {});
    const auto& hud = router.timing();
    REQUIRE(hud.static_phase);
    REQUIRE(hud.dynamic_phase);
    CHECK(hud.static_phase->color == TimingColor::Yellow);
    CHECK(hud.dynamic_phase->color == TimingColor::Red);
    CHECK(hud.phase.delay_p_ps == Catch::Approx(79));
    CHECK(hud.phase.worst_time.start_p.x == Catch::Approx(3000));
}

TEST_CASE_METHOD(Files, "An invalid phase setting does not change the copper preview", "[item876]") {
    auto text = pair_fixture();
    text.insert(text.rfind(')'), R"((property "hyperroute.phase_window_um.DATA_P" "30mm"))");
    open(text);
    GuiInteractiveRouter router(doc.snapshot(), {"DATA_P", start.point}, true);
    REQUIRE(router.preview("F.Cu", finish, {}).add_segments.size() == 2);
    CHECK_FALSE(router.timing().delay);
    CHECK(router.timing().phase.status == CheckStatus::Unavailable);
    CHECK_FALSE(router.timing().phase.reason.empty());
}
