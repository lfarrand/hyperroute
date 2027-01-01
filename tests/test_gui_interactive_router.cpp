// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/gui_interactive_router.hpp"
#include "kr/input_sha256.hpp"
#include "kr/stackup_dispersion.hpp"
#include "kicad_drc.hpp"
#include "route_checks.hpp"
#include "test_environment.hpp"

#include <catch2/generators/catch_generators.hpp>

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

std::string fixture() {
    std::ifstream file("interactive-866.kicad_pcb");
    REQUIRE(file.good());
    return {std::istreambuf_iterator<char>(file), {}};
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
