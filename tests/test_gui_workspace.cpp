// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "gui_app.hpp"
#include "imgui_internal.h"
#include "gui_icon.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

namespace {

TEST_CASE("Window icon keeps its drilled pads and separate traces", "[gui_workspace][brand]") {
    CHECK(kr::gui_render_app_icon_rgba(0).pixels.empty());
    const auto icon = kr::gui_render_app_icon_rgba(16);
    REQUIRE(icon.pixels.size() == 16 * 16 * 4);
    CHECK(icon.pixels[3] == 0);
    const auto pixel = [&](int x, int y) { return &icon.pixels[4 * (16 * y + x)]; };
    CHECK(pixel(4, 5)[1] > 180);
    CHECK(pixel(11, 10)[0] > 200);
    for (int x : {4, 7, 8, 11}) {
        const auto* p = pixel(x, 15 - x);
        CHECK(p[3] == 255);
        CHECK(p[0] < 100);
        CHECK(p[1] < 100);
        CHECK(p[2] < 100);
    }
}

// Exercise the real child windows and input queue with the built-in font, without a display.
struct Workspace {
    ImGuiContext* context = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    kr::GuiApp app;

    Workspace() {
        io.IniFilename = nullptr;
        io.DisplaySize = {1440, 920};
        io.Fonts->AddFontDefault();
        io.Fonts->Build();
        app.initialize({}, {}, false);
        app.set_app_mode(kr::GuiAppMode::AllOptions);
    }
    ~Workspace() { ImGui::DestroyContext(context); }

    void frame() {
        app.sync_theme();
        ImGui::NewFrame();
        app.render_frame();
        ImGui::Render();
    }
    void click(float x, float y) {
        io.AddMousePosEvent(x, y);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
        frame();
    }
    ImGuiWindow* find_pane(const char* pane) {
        CAPTURE(pane);
        ImGuiWindow* window = nullptr;
        for (auto* child : context->Windows)
            if (child->Active && std::string_view(child->Name).find(pane) != std::string_view::npos) {
                window = child;
                break;
            }
        REQUIRE(window);
        return window;
    }
    // ImGui updates the focused item rectangle even when a toolbar wraps.
    ImRect item(const char* pane, const char* label) {
        CAPTURE(pane, label);
        auto* window = find_pane(pane);
        context->NavWindow = window;
        context->NavId = window->GetID(label);
        frame();
        REQUIRE(context->NavIdIsAlive);
        return ImGui::WindowRectRelToAbs(window, window->NavRectRel[ImGuiNavLayer_Main]);
    }
    void tap(const char* pane, const char* label) {
        const auto pos = item(pane, label).GetCenter();
        click(pos.x, pos.y);
    }
    void front_layer() {
        const auto start = find_pane("##LayerRows")->WorkRect.Min;
        click(start.x + 10, start.y + 10);
    }
    ImVec2 canvas_origin() {
        const auto fit = item("##Board2D", "Fit");
        return {find_pane("##Board2D")->WorkRect.Min.x, fit.Max.y + ImGui::GetStyle().ItemSpacing.y};
    }
    void wheel(float x, float y, float amount) {
        io.AddMousePosEvent(x, y);
        frame();
        io.AddMouseWheelEvent(0, amount);
        frame();
        frame();
    }
};

TEST_CASE_METHOD(Workspace, "Scaled button groups keep their gaps and stay inside the toolbar", "[gui_workspace]") {
    const float zoom = GENERATE(1.0f, 1.5f, 2.0f);
    const float width = GENERATE(1024.0f, 1440.0f, 1920.0f);
    CAPTURE(zoom, width);
    io.DisplaySize = {width, width == 1024 ? 680.0f : width == 1440 ? 920.0f : 1080.0f};
    io.FontGlobalScale = zoom;
    app.set_ui_zoom(zoom, false, false);
    app.set_search_query("via");
    frame();
    frame();
    const auto check_group = [&](const char* pane, std::initializer_list<const char*> labels) {
        ImRect prev = {0, 0, -1, -1};
        for (const auto* label : labels) {
            CAPTURE(pane, label);
            const auto rect = item(pane, label);
            CHECK(rect.Min.x >= context->NavWindow->InnerRect.Min.x);
            CHECK(rect.Max.x <= context->NavWindow->InnerRect.Max.x);
            CHECK(rect.Min.y >= context->NavWindow->InnerRect.Min.y);
            CHECK(rect.Max.y <= context->NavWindow->InnerRect.Max.y);
            if (!prev.IsInverted()) {
                const float gap = std::max(rect.Min.x - prev.Max.x, rect.Min.y - prev.Max.y);
                CHECK(gap >= 6 * zoom);
            }
            prev = rect;
        }
    };
    check_group("##HeaderBar", {"Quick Start", "View", "Import CLI", "Load", "Save", "Reset"});
    check_group("##HeaderBar", {"##GlobalSearch", "Clear##Search", "Basic", "Advanced", "Modified (0)##ModChip"});
    app.set_app_mode(kr::GuiAppMode::QuickStart);
    REQUIRE(app.open_quick_board("cross_format/dsn/hr_crossfmt_4l.dsn"));
    for (int i = 0; i < 5; ++i) frame();
    if (width >= 780 * zoom) {
        check_group("##QuickHeaderBar", {"Quick Start", "All Options", "Schematic Editor"});
        check_group("##QuickHeaderBar", {"Local AI: Setup", "Copilot", "View", "Dark", "Light", "Auto"});
    } else {
        check_group("##QuickHeaderBar", {"All Options", "Theme", "View"});
    }
    check_group("##QuickBoardBar", {"2D + 3D", "2D Only", "3D Only", "X-Ray", "Layers", "Fit##All"});
    check_group("##Quick3DPane", {"Iso", "Top", "Bottom", "Fit##3D"});
}

TEST_CASE_METHOD(Workspace, "The schematic workspace places, selects and undoes from the canvas", "[gui_workspace]") {
    kr::GuiSchematicView view;
    const auto theme = kr::gui_theme_tokens(GENERATE(kr::GuiThemeId::Light, kr::GuiThemeId::Dark));
    const auto render = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("Editor test");
        view.render(theme);
        ImGui::End();
        ImGui::Render();
    };
    const auto tap = [&](ImVec2 pos) {
        io.AddMousePosEvent(pos.x, pos.y);
        render();
        io.AddMouseButtonEvent(0, true);
        render();
        io.AddMouseButtonEvent(0, false);
        render();
        render();
    };
    const auto key = [&](ImGuiKey k) {
        io.AddKeyEvent(k, true);
        render();
        io.AddKeyEvent(k, false);
        render();
    };
    render();
    tap({55, 37});
    ImGuiWindow* canvas = nullptr;
    for (auto* child : context->Windows)
        if (child->Active && std::string_view(child->Name).find("##EditSheet") != std::string_view::npos)
            canvas = child;
    REQUIRE(canvas);
    CHECK(view.editor().objects().empty());
    const auto center = canvas->InnerRect.GetCenter();
    key(ImGuiKey_A);
    REQUIRE(view.editor().tool() == kr::GuiSchematicEditor::Tool::Component);
    key(ImGuiKey_R);
    tap(center);
    REQUIRE(view.dirty());
    REQUIRE(view.editor().objects().size() == 1);
    CHECK(view.editor().objects()[0].angle == 90);
    key(ImGuiKey_Escape);
    tap(center);
    REQUIRE(view.editor().selected());
    CHECK(view.editor().selected()->reference == "R1");
    key(ImGuiKey_Delete);
    CHECK(view.editor().objects().empty());
    const auto undo_mod = io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
    io.AddKeyEvent(undo_mod, true);
    key(ImGuiKey_Z);
    REQUIRE(view.editor().objects().size() == 1);
    key(ImGuiKey_Z);
    io.AddKeyEvent(undo_mod, false);
    CHECK_FALSE(view.dirty());
}

TEST_CASE_METHOD(Workspace, "Compact Quick Start keeps dirty schematic close confirmation", "[gui_workspace]") {
    app.set_app_mode(kr::GuiAppMode::QuickStart);
    frame();
    frame();
    click(795, 26);
    const auto active = [&](std::string_view name) -> ImGuiWindow* {
        for (auto* window : context->Windows)
            if (window->Active && std::string_view(window->Name).find(name) != std::string_view::npos)
                return window;
        return nullptr;
    };
    auto* canvas = active("##EditSheet");
    REQUIRE(canvas);
    const auto center = canvas->InnerRect.GetCenter();
    io.AddKeyEvent(ImGuiKey_A, true);
    frame();
    io.AddKeyEvent(ImGuiKey_A, false);
    frame();
    click(center.x, center.y);
    io.DisplaySize = {1024, 680};
    app.set_ui_zoom(2.0f, false, false);
    frame();
    REQUIRE(active("##EditSheet"));
    REQUIRE_FALSE(app.confirm_close());
    frame();
    frame();
    REQUIRE(active("Unsaved schematic"));
}

TEST_CASE_METHOD(Workspace, "Zoomed previews keep load errors and the selected X-Ray theme", "[gui_workspace]") {
    const float zoom = GENERATE(2.0f, 2.5f);
    io.DisplaySize = {1024, 700};
    io.FontGlobalScale = zoom;
    app.set_ui_zoom(zoom, false, false);
    app.set_theme_mode(kr::GuiThemeMode::Dark);
    frame();
    app.set_app_mode(kr::GuiAppMode::QuickStart);
    CHECK_FALSE(app.open_quick_board("missing.kicad_pcb"));
    CHECK_FALSE(app.board_error().empty());
    frame();
    REQUIRE(app.open_quick_board("cross_format/dsn/hr_crossfmt_4l.dsn"));
    CHECK(app.board_error().empty());
    CHECK(app.layer_error().empty());
    REQUIRE(app.show_xray("SIG_LOCKED"));
    frame();
    CHECK(app.xray().view.dark);
    CHECK_FALSE(app.show_xray("not-on-board"));
    CHECK(app.xray().error.find("not-on-board") != std::string::npos);
    app.set_theme_mode(kr::GuiThemeMode::Light);
    frame();
    CHECK_FALSE(app.xray().view.dark);
    app.set_quick_split_mode(kr::GuiQuickSplitMode::Layers);
    frame();
    app.set_quick_split_mode(kr::GuiQuickSplitMode::Split2D3D);
    frame();
    CHECK(ImGui::GetDrawData()->TotalVtxCount > 0);
}

TEST_CASE_METHOD(Workspace, "Keyboard activation reaches a boolean in compact search", "[gui_workspace]") {
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.DisplaySize = {1024, 680};
    io.FontGlobalScale = 2;
    app.set_ui_zoom(2, false, false);
    app.set_search_query("--verbose");
    frame();
    frame();
    ImGuiWindow* card = nullptr;
    for (auto* child : context->Windows)
        if (child->Active && std::string_view(child->Name).find("##SearchResultsCard") != std::string_view::npos)
            card = child;
    REQUIRE(card);
    REQUIRE(card->InnerRect.GetWidth() > 0);
    const auto id = ImHashStr("##Toggle", 0, ImHashStr("verbose", 0, card->ID));
    ImGui::SetNavWindow(card);
    ImGui::SetNavCursorVisible(true);
    ImGui::SetNavID(id, ImGuiNavLayer_Main, card->NavRootFocusScopeId, ImRect());
    frame();
    REQUIRE(context->NavId == id);
    REQUIRE(context->NavIdIsAlive);
    REQUIRE(context->NavCursorVisible);
    for (auto key : {ImGuiKey_Space, ImGuiKey_Enter}) {
        const bool before = app.state().value("verbose").bool_val;
        io.AddKeyEvent(key, true);
        frame();
        io.AddKeyEvent(key, false);
        frame();
        CHECK(app.state().value("verbose").bool_val != before);
    }
}

TEST_CASE_METHOD(Workspace, "The PCB wheel acts on only the pane under the pointer", "[gui_workspace][item416]") {
    app.set_theme_mode(GENERATE(kr::GuiThemeMode::Dark, kr::GuiThemeMode::Light));
    frame();
    click(60, 110);  // Local board
    const auto& view = app.pcb();
    wheel(1300, 150, -1);
    CHECK(view.layers().empty());
    tap("##SidebarScroll", "##BoardFile");
    io.AddInputCharactersUTF8("native-front.kicad_pcb");
    frame();
    tap("##SidebarScroll", "Open");
    REQUIRE(view.layers().size() == 3);
    const auto scale = view.camera().scale;
    const auto pad = view.camera().screen({10500, 9000});
    const auto origin = canvas_origin();
    click(origin.x + static_cast<float>(pad.x), origin.y + static_cast<float>(pad.y));
    REQUIRE(view.selected());
    CHECK(view.selected()->kind == kr::GuiPcbKind::Pad);
    CHECK(view.selected()->index == 1);
    wheel(1300, 150, -1);  // Layer rows
    CHECK(view.active() == 1);
    CHECK(view.camera().scale == scale);
    wheel(1300, 70, -1);  // Layer header
    CHECK(view.active() == 2);
    wheel(700, 100, 1);   // Reserved 3D pane
    wheel(1300, 500, 1);  // Inspector
    wheel(100, 500, 1);   // Tools
    CHECK(view.active() == 2);
    CHECK(view.camera().scale == scale);
    wheel(700, 450, 1);   // 2D
    CHECK(view.active() == 2);
    CHECK(view.camera().scale > scale);
    for (const auto button : {ImGuiMouseButton_Right, ImGuiMouseButton_Left}) {
        const auto before = view.camera().center;
        if (button == ImGuiMouseButton_Left) io.AddKeyEvent(ImGuiKey_Space, true);
        io.AddMouseButtonEvent(button, true);
        frame();
        io.AddMousePosEvent(750, 470);
        frame();
        io.AddMouseButtonEvent(button, false);
        io.AddKeyEvent(ImGuiKey_Space, false);
        frame();
        CHECK(view.camera().center.x < before.x);
        CHECK(view.selected());
        io.AddMousePosEvent(700, 450);
        frame();
    }
    front_layer();
    CHECK_FALSE(view.visible(0));
    CHECK_FALSE(view.selected());
    CHECK(view.active() == 2);
}

TEST_CASE_METHOD(Workspace, "The PCB inspector cancels on hide and shares Undo and Redo", "[gui_workspace][item416]") {
    frame();
    click(60, 110);  // Local board
    tap("##SidebarScroll", "##BoardFile");
    io.AddInputCharactersUTF8("position.kicad_pcb");
    frame();
    tap("##SidebarScroll", "Open");
    const auto& view = app.pcb();
    REQUIRE(view.board().footprints.size() == 2);
    const auto preview = [&] {
        const auto pad = view.camera().screen({15345.67, 9115});
        const auto origin = canvas_origin();
        click(origin.x + static_cast<float>(pad.x), origin.y + static_cast<float>(pad.y));
        REQUIRE(view.selected());
        REQUIRE(view.selected()->kind == kr::GuiPcbKind::Pad);
        tap("##Inspector", "##NewPartValue");
        io.AddInputCharactersUTF8("A");
        frame();
        tap("##Inspector", "Preview value");
        REQUIRE(view.value_pending());
        CHECK(view.board().footprints.front().value == "10k");
    };
    preview();
    front_layer();
    CHECK_FALSE(view.value_pending());
    CHECK_FALSE(view.selected());
    front_layer();
    preview();
    tap("##Inspector", "Accept");
    REQUIRE_FALSE(view.value_pending());
    REQUIRE(view.board().footprints.front().value == "10kA");
    tap("##SidebarScroll", "Undo");
    CHECK(view.board().footprints.front().value == "10k");
    tap("##SidebarScroll", "Redo");
    CHECK(view.board().footprints.front().value == "10kA");
    tap("##SidebarScroll", "Discard edits and reload");
    CHECK_FALSE(view.selected());
    CHECK(view.board().footprints.front().value == "10k");
}

}  // namespace
