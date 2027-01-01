// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/gui_interactive_router.hpp"
#include "kr/input_sha256.hpp"
#include "kr/stackup_dispersion.hpp"
#include "kicad_drc.hpp"
#include "route_checks.hpp"
#include "test_environment.hpp"

#include <catch2/generators/catch_generators.hpp>
#include <cmath>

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

TEST_CASE_METHOD(Files, "Switch the active profile before the last click", "[canvas866]") {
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
    text += ")";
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
        CHECK(edit.add_segments[1].start_um.y - edit.add_segments[0].start_um.y == 500);
        router.commit(doc);
        check(text);
    }
}
}  // namespace
