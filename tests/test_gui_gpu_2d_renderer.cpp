// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/gui_gpu_2d_renderer.hpp"
#include "kr/gui_pcb.hpp"
#include "kr/gui_quick_view.hpp"
#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstring>
#include <iostream>
#include "imgui.h"
#ifndef _WIN32
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#else
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>
#include <wrl/client.h>
#endif

namespace {
using namespace kr;
using namespace kr::gpu2d;

GuiQuickBoardScene dense() {
    GuiQuickBoardScene s;
    for (int i = 0; i < 10; ++i) s.copper_layers.push_back("L" + std::to_string(i));
    for (int i = 0; i < 20000; ++i) {
        const float x = float(i % 200), y = float(i / 200);
        s.tracks.push_back({x + .125f, y + .25f, x + .875f, y + .25f, .25f, i % 10, 1 + i % 311});
    }
    for (int i = 0; i < 4862; ++i) {
        GuiQuickPad p;
        p.x = float(i % 100) * 2 + .5f;
        p.y = float(i / 100) * 2 + .75f;
        p.sx = .75f;
        p.sy = .5f;
        p.shape = static_cast<GuiPadShape>(i % 4);
        if (p.shape == GuiPadShape::Circle) p.sx = p.sy;
        p.rot_deg = float(i % 7) * 15;
        p.layer_idx = i % 10;
        p.thru_hole = i % 5 == 0;
        p.drill_mm = p.thru_hole ? .25f : 0;
        p.net_id = 1 + i % 311;
        s.pads.push_back(p);
    }
    for (int i = 0; i < 3235; ++i)
        s.vias.push_back({float(i % 100) * 2 + 1.5f, float(i / 100) * 3 + .75f, .5f, .25f, 0, 9, 1 + i % 311});
    for (int i = 0; i < 125; ++i) {
        const float x = float(i % 25) * 8, y = float(i / 25) * 20;
        s.pours.push_back({i % 10, {x, y}, {x + 6, y}, {x + 6, y + 12}, 1 + i});
        s.pours.push_back({i % 10, {x, y}, {x, y + 12}, {x + 6, y + 12}, 1 + i});
    }
    return s;
}

Uniforms view(const GuiQuickBoardScene& scene) {
    GuiLayerFilter filter;
    filter.reset_for_scene(scene);
    return parameters(scene, filter, {100, 50, 8}, 1600, 900);
}

void parity(const Image& actual, const Image& expected) {
    REQUIRE(actual.size() == expected.size());
    std::size_t occupied = 0, missing = 0, different = 0;
    int worst = 0;
    for (std::size_t i = 0; i < actual.size(); ++i) {
        if (expected[i]) ++occupied;
        if (bool(expected[i]) != bool(actual[i])) ++missing;
        if (actual[i] != expected[i]) ++different;
        for (unsigned shift = 0; shift < 32; shift += 8) {
            const auto delta = std::abs(int((actual[i] >> shift) & 255) - int((expected[i] >> shift) & 255));
            worst = std::max(worst, delta);
        }
    }
    std::cout << "pixels " << actual.size() << " occupied " << occupied << " coverage mismatch " << missing
              << " non-identical " << different << " max channel error " << worst << '\n';
    CHECK(occupied > 0);
    CHECK(missing == 0);
    CHECK(worst <= 2);
}

TEST_CASE("The retained board keeps the same bytes and drag order on four workers", "[gpu2d]") {
    const auto s = dense();
    auto u = view(s);
    Batch a;
    a.build(s);
    REQUIRE(a.data().size() == 28347);
    auto d = a.start_drag({1.5, .75}, 2, u);
    REQUIRE(d.hit);
    CHECK(a.data()[*d.hit].kind == Via);
    CHECK(d.connected.size() > 60);
    CHECK(d.neighbors.size() < 100);
    const auto ref = reference(a, u);
    // Check one sample per object. Hide the other types so they cannot fill a gap.
    const auto check = [&](Kind kind, int count, int columns, int dx, int dy, int x, int y) {
        auto isolated = u;
        isolated.mask[2] = 1u << kind;
        const auto image = reference(a, isolated);
        for (int i = 0; i < count; ++i) {
            const auto row = std::size_t(i / columns * dy + y + 50);
            const auto col = std::size_t(i % columns * dx + x);
            REQUIRE(image[row * 1600 + col] != 0);
        }
    };
    check(Kind::Track, 20000, 200, 8, 8, 4, 2);
    check(Kind::Pad, 4862, 100, 16, 16, 5, 6);
    check(Kind::Via, 3235, 100, 16, 24, 13, 6);
    check(Kind::Zone, 125, 25, 64, 160, 24, 15);
    for (unsigned workers : {4u, 1u, 4u}) {
        Batch b;
        b.build(s, workers);
        REQUIRE(b.data().size() == a.data().size());
        CHECK(std::memcmp(b.data().data(), a.data().data(), a.data().size_bytes()) == 0);
        CHECK(b.start_drag({1.5, .75}, 2, u) == d);
        CHECK(reference(b, u) == ref);
    }
    Renderer software(true);
    CHECK_FALSE(software.accelerated());
    Image pixels;
    CHECK_FALSE(software.render(a, &pixels));
    CHECK_FALSE(software.update({}));
    REQUIRE(software.update(u));
    REQUIRE(software.render(a, &pixels));
    CHECK(pixels == ref);
    CHECK_FALSE(software.render(a, nullptr));
    CHECK_FALSE(software.update({}));
    CHECK_FALSE(software.render(a, &pixels));
    auto moved = a.data()[*d.hit];
    moved.x = -12;
    moved.net_id = 0;
    a.replace(*d.hit, moved);
    CHECK(a.start_drag({1.5, .75}, 2, u).hit != d.hit);
    CHECK(a.start_drag({-12, .75}, 1, u).connected == std::vector<std::size_t>{*d.hit});
    moved.net_id = 1;
    a.replace(*d.hit, moved);
    CHECK(a.start_drag({-12, .75}, 1, u).connected == d.connected);
}

TEST_CASE("Visibility, selection and alpha are independent of instance storage", "[gpu2d]") {
    GuiQuickBoardScene s;
    s.copper_layers.resize(64);
    s.tracks = {{0, 0, 2, 0, 1, 63, 42}, {0, 0, 2, 0, 1, 0, 1}};
    s.vias = {{2, 2, 1, .5f, 32, 63, 42}};
    Batch b;
    b.build(s);
    GuiLayerFilter f;
    f.show_pours = f.show_vias = f.show_pads = false;
    auto u = parameters(s, f, {1, 1, 8}, 32, 32);
    u.view[2] = 63;
    u.palette[63] = {1, 0, 0, 1};
    u.palette[0] = {0, 0, 1, 1};
    CHECK(b.start_drag({1, 0}, 1, u).hit == 0);
    CHECK_FALSE(b.start_drag({2, 2}, 1, u).hit);
    CHECK(reference(b, u)[8 * 32 + 16] == 0xff0000ffu);
    u.show(63, false);
    u.show(64, false);
    CHECK(b.start_drag({1, 0}, 1, u).hit == 1);
    CHECK(reference(b, u)[8 * 32 + 16] == 0xffff0000u);
    u.mask[3] = 1;
    u.camera[3] = .5f;
    auto grey = reference(b, u)[8 * 32 + 16];
    CHECK((grey >> 24) == 128);
    CHECK((grey & 255) == ((grey >> 16) & 255));
    u.view[3] = 42;
    CHECK((reference(b, u)[8 * 32 + 16] >> 24) == 32);
    u.view[3] = 1;
    CHECK((reference(b, u)[8 * 32 + 16] & 255) == 128);
    u.show(0, false);
    CHECK(reference(b, u) == Image(1024));
    CHECK(reference(b, {}).empty());
    Grid g;
    g.set(2, {-300, -300, 300, 300});
    CHECK(g.query({0, 0}, 1) == std::vector<std::size_t>{2});
    g.set(2, {});
    CHECK(g.query({0, 0}, 1000).empty());
    CHECK(g.query({0, 0}, -1).empty());
}

GuiPcb editor_board() {
    auto design = std::make_shared<GuiDesign>();
    design->board = R"((kicad_pcb (version 20240108) (generator "pcbnew")
      (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))
      (net 1 "IO")
      (gr_rect (start 0 0) (end 10 10) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))
      (footprint "X" (layer "F.Cu") (at 5 5) (property "Reference" "U1")
        (pad "1" thru_hole rect (at 1 1) (size 2 2) (drill 1) (layers "*.Cu") (net 1 "IO")))
      (segment (start 1 1) (end 6 6) (width 0.3) (layer "F.Cu") (net 1))
      (arc (start 1 2) (mid 2 1) (end 3 2) (width 0.3) (layer "B.Cu") (net 1))
      (via (at 2 2) (size 1) (drill 0.5) (layers "F.Cu" "B.Cu") (net 1))
      (zone (net 1) (layer "F.Cu")
        (polygon (pts (xy 5 1) (xy 9 1) (xy 9 4) (xy 5 4)))
        (filled_polygon (layer "F.Cu") (pts (xy 7 1) (xy 9 1) (xy 9 4) (xy 7 4)))
        (polygon (pts (xy 6 2) (xy 7 2) (xy 7 3) (xy 6 3))))))";
    design->object_keys.emplace(design->board.find("(footprint"), "U1");
    GuiPcb pcb;
    pcb.resize({320, 320});
    pcb.load({1, design}, true);
    pcb.load({2, design}, false);
    return pcb;
}

TEST_CASE("The editor retains arcs, zone edges, polygon pads and holes", "[gpu2d]") {
    auto pcb = editor_board();
    REQUIRE(pcb.has_visible_objects());
    CHECK(pcb.selection_shapes().empty());
    CHECK_FALSE(pcb.draw_order().empty());
    pcb.pick(pcb.camera().screen({2000, 1000}));
    CHECK(pcb.selection_shapes().size() > 1);
    pcb.pick(pcb.camera().screen({6000, 6000}));
    REQUIRE(pcb.selected());
    CHECK(pcb.selected()->kind == GuiPcbKind::Pad);
    Batch b;
    REQUIRE(b.build(pcb));
    Uniforms u;
    u.view = {320, 320, 0, 1};
    u.camera = {5, 5, 28, 1};
    u.palette.fill({1, 0, 0, 1});
    CHECK(reference(b, u)[188 * 320 + 188] == 0xff1a140fu);
    for (unsigned i = 0; i < pcb.layers().size(); ++i) pcb.show(i, false);
    CHECK_FALSE(pcb.has_visible_objects());
    CHECK(pcb.draw_order().empty());
    CHECK_FALSE(pcb.selected());
}

TEST_CASE("Dim keeps the selected net on top, hide filters picks and transparency blends copper", "[gpu2d][visual]") {
    GuiQuickBoardScene s;
    s.copper_layers = {"F.Cu", "In1.Cu", "B.Cu"};
    s.tracks = {{1, 1, 7, 1, 1, 0, 1}, {3, 0, 3, 3, 1, 2, 42}, {1, 3, 2, 3, 1, 1, 3}};
    s.vias = {{5, 3, 1, .25f, 1, 2, 42}};
    GuiQuickPad pad;
    pad.x = 7;
    pad.y = 3;
    pad.layer_idx = 2;
    pad.net_id = 42;
    s.pads.push_back(pad);
    s.pours.push_back({1, {5, 0}, {7, 0}, {7, 2}, 3});
    GuiLayerFilter filter;
    filter.reset_for_scene(s);
    auto u = parameters(s, filter, {4, 2, 16}, 128, 64);
    u.palette[0] = {1, 0, 0, 1};
    u.palette[1] = {0, 1, 0, 1};
    u.palette[2] = {0, 0, 1, 1};
    u.view[2] = 0;
    u.highlight = {1, 1, 0, 1};
    Batch b;
    b.build(s);
    Batch parallel;
    parallel.build(s, 4);
    const auto rev = b.revision();
    Renderer r;
    CanvasVisualModes modes;
    const auto frame = [&] {
        u.apply(modes);
        const auto cpu = reference(b, u);
        CHECK(reference(parallel, u) == cpu);
        Image image;
        REQUIRE(r.update(u));
        REQUIRE(r.render(b, &image));
        parity(image, cpu);
#ifdef __APPLE__
        if (metal_available()) REQUIRE(r.accelerated());
#endif
        CHECK(b.revision() == rev);
        return cpu;
    };
    const auto normal = frame();
    const auto uploads = r.buffer_rebuilds();
    const auto hit = b.start_drag({3, 1}, 1, u);
    REQUIRE(hit.hit);
    CHECK(b.data()[*hit.hit].net_id == 1);
    const auto crossing = 16 * 128 + 48;
    CHECK(normal[crossing] == 0xff0000ff);
    u.view[3] = 42;
    modes.cycle();
    const auto dim = frame();
    CHECK(dim[crossing] == 0xff00ffff);          // back track above active red
    CHECK(dim[16 * 128 + 24] == 0xff0000ff);    // active track stays bright
    CHECK(dim[48 * 128 + 85] == 0xff00ffff);    // blind via annulus
    CHECK(dim[48 * 128 + 112] == 0xff00ffff);   // pad
    const auto grey = dim[48 * 128 + 24];
    CHECK((grey & 255) > 0);
    CHECK((grey & 255) == ((grey >> 8) & 255));
    CHECK((grey & 255) == ((grey >> 16) & 255));
    modes.cycle();
    const auto hidden = frame();
    CHECK(hidden[crossing] == normal[crossing]);
    CHECK(hidden[48 * 128 + 112] == 0);
    CHECK_FALSE(b.start_drag({7, 3}, 1, u).hit);
    modes.cycle();
    CHECK(modes.layers == LayerMode::Normal);
    u.view[3] = 0;
    modes.transparent = true;
    CHECK(modes.alpha() == .55f);
    for (const int opacity : {15, 55, 100}) {
        modes.copper_percent = opacity;
        const auto blended = frame();
        CHECK(b.start_drag({3, 1}, 1, u) == hit);
        CHECK((blended[crossing] & 255) == static_cast<unsigned>(255 * modes.alpha() + .5f));
        CHECK((((blended[crossing] >> 16) & 255) > 0) == (opacity < 100));
        CHECK(((blended[16 * 128 + 105] & 0xff00) > 0) == (opacity < 100)); // pour behind track
    }
    CHECK(r.buffer_rebuilds() == uploads);
}

TEST_CASE("Arc chords keep their net in dim mode and actual zone fills use copper opacity", "[gpu2d][visual]") {
    auto pcb = editor_board();
    const auto arc = pcb.camera().screen({2000, 1000});
    pcb.pick(arc);
    REQUIRE(pcb.selected());
    CHECK(pcb.selected()->kind == GuiPcbKind::Arc);
    CHECK(pcb.net_id(*pcb.selected()) == 1);
    pcb.pick(arc, true);
    CHECK_FALSE(pcb.selected());
    Batch b;
    REQUIRE(b.build(pcb));
    Uniforms u;
    u.view = {320, 320, 0, 1};
    u.camera = {5, 5, 28, 1};
    u.palette.fill({1, 0, 0, 1});
    u.highlight = {0, 1, 0, 1};
    CanvasVisualModes modes;
    modes.cycle();
    u.apply(modes);
    const auto pixels = reference(b, u);
    CHECK(pixels[48 * 320 + 76] == 0xff00ff00);
    CHECK((pixels[76 * 320 + 244] >> 24) == 96);
    modes.transparent = true;
    u.apply(modes);
    CHECK((reference(b, u)[76 * 320 + 244] >> 24) == 53);
}

#ifndef _WIN32
using Clock = std::chrono::steady_clock;
template <class Action> double ms(Action action) {
    const auto start = Clock::now();
    action();
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}
void stats(const char* name, std::vector<double> values) {
    std::sort(values.begin(), values.end());
    std::cout << name << " ms n=" << values.size() << " min " << values.front() << " median "
              << values[values.size() / 2] << " max " << values.back() << '\n';
}

#endif
#ifdef __APPLE__
TEST_CASE("Metal draws the dense board and changes only uniforms", "[gpu2d][metal]") {
    const auto s = dense();
    Batch b;
    b.build(s);
    auto u = view(s);
    Renderer r;
    if (!metal_available()) SKIP("No Metal device");
    REQUIRE(r.accelerated());
    REQUIRE(r.update(u));
    Image pixels;
    REQUIRE(r.render(b, &pixels));
    REQUIRE(r.accelerated());
    parity(pixels, reference(b, u));
    REQUIRE(b.start_drag({1.5, .75}, 2, u).hit);
    const auto before = r.buffer_rebuilds();
    REQUIRE(before == 1);
    std::vector<double> frames, switches, drags, readbacks;
    for (unsigned i = 0; i < 121; ++i) {
        u.view[2] = i % 10;
        u.mask[3] = i % 3;
        u.view[3] = 1 + i % 311;
        u.show((i + 1) % 10, false);
        bool ok = false;
        switches.push_back(ms([&] { ok = r.update(u); }));
        REQUIRE(ok);
        REQUIRE(r.render(b, nullptr));
        u.show((i + 1) % 10, true);
        Drag d;
        drags.push_back(ms([&] { d = b.start_drag({1.5, .75}, 2, u); }));
        REQUIRE(d.hit);
        REQUIRE(d.connected.size() > 60);
    }
    CHECK(r.buffer_rebuilds() == before);
    u = view(s);
    u.mask[3] = 1;
    u.view[2] = 5;
    u.view[3] = 2;
    u.camera[3] = .75f;
    u.show(2, false);
    REQUIRE(r.update(u));
    REQUIRE(r.render(b, &pixels));
    parity(pixels, reference(b, u));
    u = view(s);
    for (int i = 0; i < 31; ++i) {
        u.camera[0] = 99.f + float(i) * .07f;
        u.camera[2] = 7.8f + float(i) * .01f;
        bool ok = false;
        frames.push_back(ms([&] { ok = r.update(u) && r.render(b, nullptr); }));
        REQUIRE(ok);
        readbacks.push_back(ms([&] { ok = r.update(u) && r.render(b, &pixels); }));
        REQUIRE(ok);
        REQUIRE(std::count_if(pixels.begin(), pixels.end(), [](auto p) { return p != 0; }) > 300000);
    }
    REQUIRE(r.accelerated());
    CHECK(r.buffer_rebuilds() == before);
    std::cout << "geometry uploads during switches " << r.buffer_rebuilds() - before << '\n';
    stats("Frame", frames);
    stats("Frame and readback", readbacks);
    stats("Update", switches);
    stats("Drag", drags);
    auto p = b.data().back();
    p.x += .5f;
    b.replace(b.data().size() - 1, p);
    REQUIRE(r.render(b, &pixels));
    CHECK(r.buffer_rebuilds() == before + 1);
    GuiQuickBoardScene small;
    small.copper_layers.resize(64);
    small.tracks = {{0, 0, 1, 0, .01f, 63, 1}, {0, 2, 1, 3, .5f, 0, 2}};
    small.vias = {{3, 3, 1, .5f, 32, 63, 1}};
    b.build(small);
    u = parameters(small, {}, {2, 2, 8}, 48, 48);
    u.view[2] = 63;
    u.show(0, false);
    REQUIRE(r.update(u));
    REQUIRE(r.render(b, &pixels));
    parity(pixels, reference(b, u));
    u.mask[1] = 0;
    REQUIRE(r.update(u));
    REQUIRE(r.render(b, &pixels));
    CHECK(pixels == Image(48 * 48));
    b.build(GuiQuickBoardScene{});
    REQUIRE(r.render(b, &pixels));
    CHECK(pixels == Image(48 * 48));
    REQUIRE(r.accelerated());
}
#endif
} // namespace

#ifndef _WIN32
namespace {
struct Window {
    GLFWwindow* handle = nullptr;
    ~Window() {
        desktop_context(nullptr);
        if (handle) glfwDestroyWindow(handle);
        glfwTerminate();
    }
};
TEST_CASE("The OpenGL target and the desktop copy keep the board in the correct orientation", "[gpu2d][gl]") {
    if (!glfwInit()) SKIP("No desktop display");
    Window window;
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
    window.handle = glfwCreateWindow(100, 100, "Board", nullptr, nullptr);
    if (!window.handle) SKIP("No OpenGL 3.3 context");
    glfwMakeContextCurrent(window.handle);
    desktop_context(window.handle);
    auto gpu = gl_device();
    REQUIRE(gpu);
    auto scene = dense();
    Batch b;
    b.build(scene);
    auto u = view(scene);
    REQUIRE(gpu->upload(b.data()));
    REQUIRE(gpu->update(u));
    Image frame;
    REQUIRE(gpu->draw(&frame));
    REQUIRE(gpu->texture());
    parity(frame, reference(b, u));
    u.view[2] = 2;
    u.view[3] = 1;
    u.mask[3] = 1;
    REQUIRE(gpu->update(u));
    REQUIRE(gpu->draw(&frame));
    parity(frame, reference(b, u));
    GuiLayerFilter f;
    f.reset_for_scene(scene);
    Renderer renderer;
    GuiCamera2D cam{100, 50, 8};
    REQUIRE(renderer.quick(scene, f, cam, 1600, 900, Vec2{1.5, .75}));
    std::vector<double> bridge;
    for (int i = 0; i < 15; ++i) {
        cam.center_x_mm += .1f;
        std::uintptr_t texture = 0;
        bridge.push_back(ms([&] { texture = renderer.quick(scene, f, cam, 1600, 900, {}); }));
        REQUIRE(texture);
    }
    stats("Desktop texture", bridge);
    if (renderer.accelerated()) CHECK(renderer.buffer_rebuilds() == 1);
    auto pcb = editor_board();
    const auto texture = renderer.editor(pcb, {1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 0, 1});
    REQUIRE(texture);
    pcb.activate(1);
    REQUIRE(renderer.editor(pcb, {1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 0, 1}));
    Renderer fallback(true);
    REQUIRE(fallback.quick(scene, f, cam, 400, 200, {}));
    ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {300, 200};
    io.Fonts->Build();
    ImGui::NewFrame();
    auto* list = ImGui::GetBackgroundDrawList();
    paint(list, texture, 0, 0, 300, 200);
    for (const auto& cmd : list->CmdBuffer)
        if (cmd.UserCallback && cmd.UserCallback != ImDrawCallback_ResetRenderState) cmd.UserCallback(list, &cmd);
    ImGui::Render();
    ImGui::DestroyContext();
}
} // namespace
#endif

#ifdef _WIN32
TEST_CASE("Direct3D 11 draws the retained board with WARP", "[gpu2d][dx11]") {
    Microsoft::WRL::ComPtr<ID3D11Device> device;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device,
                                 nullptr, nullptr)) ||
        device->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0)
        SKIP("No Direct3D 11 WARP device");
    struct Reset {
        ~Reset() { desktop_context(nullptr); }
    } reset;
    desktop_context(device.Get());
    Renderer renderer;
    REQUIRE(renderer.accelerated());
    const auto scene = dense();
    Batch batch;
    batch.build(scene);
    auto u = view(scene);
    Image image;
    REQUIRE(renderer.update(u));
    REQUIRE(renderer.render(batch, &image));
    REQUIRE(renderer.accelerated());
    parity(image, reference(batch, u));
}
#endif
