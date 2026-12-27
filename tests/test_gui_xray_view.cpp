// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_xray_view.hpp"
#ifdef KR_TEST_XRAY_CANVAS
#include "gui_xray_canvas.hpp"
#endif

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <limits>

namespace {
using namespace kr;

std::string board(int count, const std::string& body = {}) {
    std::string result = R"((kicad_pcb (version 20240108) (layers (0 "F.Cu" signal))";
    for (int i = 1; i <= count - 2; ++i)
        result += std::string("(") + std::to_string(i) + " \"In" + std::to_string(i) + ".Cu\" signal)";
    return result + R"((31 "B.Cu" signal)))" + body + ")";
}

constexpr auto signals = R"pcb(
(net 1 "D_P") (net 2 "D_N") (net 3 "GND") (net 4 "CLK+") (net 5 "CLK-")
(segment (start 1 1) (end 11 1) (width 0.3) (layer "B.Cu") (net 1))
(segment (start 1 2) (end 11 2) (width 0.3) (layer "In1.Cu") (net 2))
(segment (start 6 0) (end 6 4) (width 0.3) (layer "F.Cu") (net 3))
(arc (start 20 0) (mid 21 1) (end 22 0) (width 0.3) (layer "F.Cu") (net 5))
(via (at 11 1) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net 1))
(via blind (at 6 4) (size 0.8) (drill 0.4) (layers "F.Cu" "In1.Cu") (net 3))
(zone (net 3) (net_name "GND") (layer "B.Cu")
 (filled_polygon (layer "B.Cu") (pts (xy 0 0) (xy 8 0) (xy 8 1) (xy 2 1) (xy 2 6) (xy 0 6))))
)pcb";

TEST_CASE("X-Ray loads the board stack and discards partial loads", "[gui_xray_view]") {
    XrayView view;
    auto& b = view.before;
    std::string err;
    for (const int n : {2, 4, 6, 8}) {
        REQUIRE(b.load_text(board(n), err));
        REQUIRE(b.layers.size() == static_cast<std::size_t>(n));
        CHECK(b.layers.front().name == "F.Cu");
        CHECK(b.layers.back().name == "B.Cu");
        CHECK(view.composite(b).empty());
        view.fit(600, 400);
        CHECK(view.camera.px_per_mm > 0);
    }
    for (const auto& bad : {std::string("garbage"), board(2, "(segment)"), board(2, "(via)"),
                             board(2, "(segment (start 0 0) (end 1 1) (layer F.Cu) (width -1))"),
                             board(2, "(footprint \"X\" (pad))"), board(2, "(footprint \"X\" (pad 1 smd rect))")}) {
        REQUIRE_FALSE(b.load_text(bad, err));
        CHECK_FALSE(err.empty());
        CHECK(b.layers.empty());
        CHECK(b.nets.empty());
        CHECK(b.bounds.empty());
        REQUIRE(b.load_text(board(4, signals), err));
        CHECK(err.empty());
    }
    REQUIRE(b.layers[3].copper.size() == 2);
    CHECK_FALSE(b.layers[3].copper[0].triangles.empty());
    CHECK(view.pick(b, {21000, 1000}, 10) == "CLK-");
}

TEST_CASE("X-Ray picks the visible copper in paint order", "[gui_xray_view]") {
    XrayView v;
    std::string err;
    auto& b = v.before;
    REQUIRE(b.load_text(board(4, signals), err));
    CHECK(v.opacity() == 45);
    auto stack = v.composite(b);
    REQUIRE_FALSE(stack.empty());
    CHECK(*stack.front().layer == "B.Cu");
    CHECK(stack.front().alpha == Catch::Approx(0.09));
    CHECK(stack.back().item->kind == XrayKind::Via);
    CHECK(v.pick(b, {6000, 1000}, 0) == "GND");
    CHECK(v.pick(b, {3000, 1170}, 50) == "D_P");
    CHECK(v.pick(b, {11000, 1320}, 0) == "D_P");
    CHECK(v.pick(b, {1000, 5000}, 1).empty());
    REQUIRE(v.spotlight("D_P"));
    CHECK(v.opacity() == 28);
    CHECK(v.pick(b, {6000, 1000}, 0) == "D_P");
    auto order = v.composite(b);
    REQUIRE(order.size() >= 4);
    CHECK(order[order.size() - 3].item->net == "D_P");
    CHECK(order[order.size() - 3].alpha == 1);
    CHECK(order[order.size() - 2].item->net == "GND");
    CHECK(order.back().item->kind == XrayKind::Via);
    CHECK(order.back().focused);
    CHECK(order.back().alpha == 1);
    REQUIRE(v.spotlight("D_N", true));
    CHECK(v.sibling == "D_P");
    REQUIRE(v.spotlight("D_P", true));
    CHECK(v.sibling == "D_N");
    for (const auto& d : v.composite(b)) CHECK(d.focused == d.item->net.starts_with("D_"));
    CHECK_FALSE(v.spotlight("GND", true));
    CHECK_FALSE(v.spotlight("no such net"));
    CHECK(v.net == "D_P");
    CHECK(v.spotlight("CLK+", true));
    CHECK(v.sibling == "CLK-");
    CHECK(v.spotlight("CLK-", true));
    CHECK(v.sibling == "CLK+");
    v.set_opacity(99);
    CHECK(v.opacity() == 85);
    REQUIRE(v.spotlight({}));
    CHECK(v.opacity() == 45);
    CHECK(v.sibling.empty());
    v.set_opacity(-1);
    CHECK(v.opacity() == 10);
    v.hidden = {"F.Cu", "In1.Cu"};
    CHECK(v.pick(b, {6000, 4000}, 0).empty());
    CHECK(v.pick(b, {6000, 1000}, 0) == "D_P");
    v.hidden.insert("B.Cu");
    CHECK(v.pick(b, {11000, 1320}, 0) == "D_P");
    v.hidden.insert("In2.Cu");
    CHECK(v.composite(b).empty());
}

TEST_CASE("X-Ray uses the rotated pad outline and all four footprint corners", "[gui_xray_view]") {
    XrayView v;
    auto& b = v.before;
    std::string err;
    REQUIRE(b.load_text(board(2, R"pcb(
(net 1 "PAD")
(footprint "Shapes" (at 20 20 90) (layer "F.Cu")
 (fp_rect (start 4 -2) (end 10 2) (fill yes) (layer "F.Cu"))
 (fp_rect (start 4 -2) (end 10 2) (fill yes) (layer "F.Fab"))
 (pad 1 smd rect (at 0 0 90) (size 6 2) (layers "F.Cu") (net 1 "PAD"))
 (pad 2 smd oval (at 0 10 90) (size 6 2) (layers "F.Cu") (net 1 "PAD"))
 (pad 3 smd roundrect (at 0 20 90) (size 6 2) (roundrect_rratio 0.4) (layers "F.Cu") (net 1 "PAD"))
 (pad 4 smd trapezoid (at 0 30) (size 6 2) (rect_delta 1 0) (layers "F.Cu") (net 1 "PAD"))
 (pad 5 thru_hole circle (at 0 40) (size 2 2) (drill 1) (layers "*.Cu") (net 1 "PAD"))
 (pad 6 np_thru_hole circle (at 0 50) (size 2 2) (drill 2) (layers "*.Cu")))
)pcb"), err));
    REQUIRE(b.layers[0].copper.size() == 6);
    auto box = b.layers[0].copper.front().shape.bbox();
    CHECK(box.x0 == 18000);
    CHECK(box.x1 == 22000);
    CHECK(box.y0 == 10000);
    CHECK(box.y1 == 16000);
    auto hit = [&](double x, double y) { return v.pick(b, {x, y}, 0) == "PAD"; };
    CHECK(hit(20950, 22950));
    CHECK_FALSE(hit(22000, 20000));
    CHECK(hit(30000, 22950));
    CHECK_FALSE(hit(30950, 22950));
    CHECK(hit(40000, 22950));
    CHECK_FALSE(hit(40950, 22950));
    CHECK(hit(47200, 21200));
    CHECK_FALSE(hit(52800, 21200));
    v.hidden.insert("F.Cu");
    CHECK(hit(60000, 20000));
    CHECK(hit(60500, 20500));
    CHECK_FALSE(hit(60900, 20900));
}

TEST_CASE("X-Ray triangulation conserves area for recesses and bridged holes", "[gui_xray_view]") {
    auto check = [](std::vector<Vec2> ring, double area) {
        for (int i = 0; i < 2; ++i) {
            double sum = 0;
            for (auto t : xray_triangulate(ring)) {
                const double a = cross(t[1] - t[0], t[2] - t[0]) / 2;
                CHECK(a > 0);
                CHECK(point_in_polygon((t[0] + t[1] + t[2]) * (1.0 / 3.0), ring));
                sum += a;
            }
            CHECK(sum == area);
            std::reverse(ring.begin(), ring.end());
        }
    };
    check({{0,0},{5,0},{5,1},{2,1},{2,4},{0,4}}, 11);
    check({{0,0},{5,0},{5,5},{4,5},{4,1},{1,1},{1,5},{0,5}}, 13);
    check({{0,0},{6,0},{6,6},{0,6},{0,0},{1,1},{1,4},{4,4},{4,1},{1,1},{0,0}}, 27);
    check({{0,0},{2,2},{3,3}}, 0);
    CHECK(xray_triangulate({}).empty());
    CHECK(xray_triangulate({{0,0},{1,0},{0,std::numeric_limits<double>::infinity()}}).empty());
}

TEST_CASE("Comparison shares the viewport, layer visibility and net names", "[gui_xray_view]") {
    XrayView v;
    std::string err;
    REQUIRE(v.before.load_text(board(4, signals), err));
    const auto path = std::filesystem::temp_directory_path() /
        ("kr-xray-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".kicad_pcb");
    std::ofstream(path) << board(2, R"((net 9 "D_P") (net 10 "NEW")
(segment (start 25 3) (end 50 3) (width 1) (layer "F.Cu") (net 9)))");
    REQUIRE(v.load_comparison(path.string(), err));
    std::filesystem::remove(path);
    CHECK(v.compare);
    CHECK(v.nets().contains("NEW"));
    REQUIRE(v.spotlight("D_P"));
    auto second = v.composite(v.after);
    REQUIRE(second.size() == 1);
    CHECK(second[0].focused);
    v.fit(400, 300);
    CHECK_FALSE(v.needs_fit);
    auto& cam = v.camera;
    const auto fit = cam.px_per_mm;
    CHECK(cam.world_to_screen(50, 3, 0, 0, 400, 300).x < 400);
    auto anchor = cam.screen_to_world(150, 110, 0, 0, 400, 300);
    cam.zoom_at_screen(2, 550, 110, 400, 0, 400, 300);
    auto projected = cam.world_to_screen(anchor.x, anchor.y, 0, 0, 400, 300);
    CHECK(projected.x == Catch::Approx(150));
    CHECK(projected.y == Catch::Approx(110));
    cam.pan_pixels(7, -3);
    CHECK(cam.world_to_screen(anchor.x, anchor.y, 400, 0, 400, 300).x == Catch::Approx(557));
    v.fit(400, 300);
    CHECK(cam.px_per_mm == fit);
    CHECK_FALSE(v.load_comparison(path.string(), err));
    CHECK_FALSE(v.compare);
    CHECK(v.after.layers.empty());
    CHECK_FALSE(v.nets().contains("NEW"));
    CHECK_FALSE(err.empty());
}
#ifdef KR_TEST_XRAY_CANVAS
TEST_CASE("X-Ray renders both panes and picks with a real ImGui camera", "[gui_xray_view]") {
    struct Context {
        Context() { ImGui::CreateContext(); }
        ~Context() { ImGui::DestroyContext(); }
    } context;
    auto& io = ImGui::GetIO();
    io.DisplaySize = {800, 600};
    io.IniFilename = nullptr;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
    unsigned char* pixels = nullptr;
    int w = 0, h = 0;
    io.Fonts->GetTexDataAsAlpha8(&pixels, &w, &h);

    XrayCanvas canvas;
    auto& v = canvas.view;
    const std::string data = board(8, signals + std::string(R"pcb(
(footprint "J" (at 2 3) (layer "F.Cu")
 (pad 1 smd rect (at 0 0) (size 2 1) (layers "F.Cu"))
 (pad 2 smd oval (at 3 0) (size 2 1) (layers "F.Cu"))
 (pad 3 thru_hole circle (at 6 0) (size 1 1) (drill oval 0.6 0.3) (layers "*.Cu")))
)pcb"));
    REQUIRE(v.before.load_text(data, canvas.error));
    REQUIRE(v.after.load_text(board(4, signals), canvas.error));
    v.compare = true;
    v.dark = true;
    ImVec2 pos, last_chip;
    auto frame = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("Test");
        canvas.controls(1);
        last_chip = ImGui::GetItemRectMin();
        CHECK(ImGui::GetItemRectMax().x <= io.DisplaySize.x);
        canvas.draw(780, 350);
        pos = ImGui::GetItemRectMin();
        ImGui::End();
        ImGui::Render();
        CHECK(ImGui::GetDrawData()->TotalVtxCount > 0);
    };
    frame();
    const auto via = v.camera.world_to_screen(11, 1, pos.x + 392, pos.y, 388, canvas.last_size.y);
    io.AddMousePosEvent(via.x, via.y);
    frame();
    io.AddMouseButtonEvent(0, true);
    frame();
    io.AddMouseButtonEvent(0, false);
    frame();
    CHECK(v.net == "D_P");
    const float scale = v.camera.px_per_mm;
    io.AddMouseWheelEvent(0, 1);
    frame();
    CHECK(v.camera.px_per_mm > scale);
    io.AddKeyEvent(ImGuiMod_Ctrl, true);
    frame();
    const float zoom = v.camera.px_per_mm;
    io.AddMouseWheelEvent(0, 1);
    frame();
    CHECK(v.camera.px_per_mm == zoom);
    io.AddKeyEvent(ImGuiMod_Ctrl, false);
    io.AddMousePosEvent(100, pos.y + 100);
    frame();
    const auto center = v.camera.center_x_mm;
    io.AddMouseButtonEvent(0, true);
    frame();
    io.AddMousePosEvent(125, pos.y + 100);
    frame();
    CHECK(v.camera.center_x_mm < center);
    io.AddMouseButtonEvent(0, false);
    frame();
    CHECK(v.net == "D_P");
    auto click = [&](ImVec2 p) {
        io.AddMousePosEvent(p.x, p.y);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
    };
    click({last_chip.x + 3, last_chip.y + 3});
    CHECK(v.hidden.contains("B.Cu"));
    click({last_chip.x + 3, last_chip.y + 3});
    CHECK(v.hidden.empty());
    v.compare = false;
    v.dark = false;
    frame();
    io.AddMousePosEvent(30, 34);
    frame();
    io.AddMouseButtonEvent(0, true);
    frame();
    io.AddMouseButtonEvent(0, false);
    frame();
    frame();
    CHECK(ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup));
    canvas.sync({}, "new.kicad_pcb");
    CHECK(canvas.view.before.layers.empty());
    CHECK(canvas.output == "new.kicad_pcb");
    CHECK(canvas.view.net.empty());
}
#endif
}  // namespace
