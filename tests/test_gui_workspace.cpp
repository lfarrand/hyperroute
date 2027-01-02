// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "gui_app.hpp"
#include "tdr_fixture.hpp"
#include "hdi_template_fixture.hpp"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <random>
#include <thread>
#include "imgui_internal.h"
#include "gui_icon.hpp"
#include "gui_visual_lasso.hpp"
#include "test_environment.hpp"
#include "trunk_fixture.hpp"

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

    explicit Workspace(const std::string& prefs = {}) {
        io.IniFilename = nullptr;
        io.DisplaySize = {1440, 920};
        io.Fonts->AddFontDefault();
        io.Fonts->Build();
        app.initialize({}, prefs, !prefs.empty());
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
        auto rect = item(pane, label);
        if (auto* window = find_pane(pane); window->ScrollMax.y > 0 &&
            (rect.Min.y < window->InnerClipRect.Min.y || rect.Max.y > window->InnerClipRect.Max.y)) {
            const float target = window->Scroll.y + rect.GetCenter().y - window->InnerClipRect.GetCenter().y;
            window->Scroll.y = std::clamp(target, 0.0f, window->ScrollMax.y);
            frame();
            rect = item(pane, label);
        }
        const auto pos = rect.GetCenter();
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

struct Keyboard : Workspace {
    std::string clipboard;

    Keyboard() {
        io.UserData = this;
        ImGui::GetPlatformIO().Platform_SetClipboardTextFn = [](ImGuiContext* ctx, const char* text) {
            static_cast<Keyboard*>(ctx->IO.UserData)->clipboard = text;
        };
        ImGui::GetPlatformIO().Platform_GetClipboardTextFn = [](ImGuiContext* ctx) {
            return static_cast<Keyboard*>(ctx->IO.UserData)->clipboard.c_str();
        };
        frame();
    }
    void key(ImGuiKey k) {
        io.AddKeyEvent(k, true);
        frame();
        io.AddKeyEvent(k, false);
        frame();
    }
    std::uint64_t now() const { return static_cast<std::uint64_t>(ImGui::GetTime() * 1000); }
    void command(const std::string& id) {
        const auto& keys = app.keymap().bindings().at(id);
        for (const auto& stroke : keys) {
            const auto name = stroke.substr(stroke.rfind('+') + 1);
            const auto primary = io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
            io.AddKeyEvent(primary, stroke.starts_with("Ctrl+") || stroke.starts_with("Cmd+"));
            io.AddKeyEvent(ImGuiMod_Shift, stroke.find("Shift+") != std::string::npos);
            io.AddKeyEvent(ImGuiMod_Alt, stroke.find("Alt+") != std::string::npos);
            ImGuiKey k = ImGuiKey_Tab;
            while (k < ImGuiKey_Oem102 && ImGui::GetKeyName(k) != name) k = static_cast<ImGuiKey>(k + 1);
            REQUIRE(k != ImGuiKey_Oem102);
            key(k);
            io.AddKeyEvent(primary, false);
            io.AddKeyEvent(ImGuiMod_Shift, false);
            io.AddKeyEvent(ImGuiMod_Alt, false);
            frame();
        }
    }
};

TEST_CASE_METHOD(Keyboard, "Chord hints appear immediately and clear without another stroke", "[keymap][gui_workspace]") {
    app.keymap().select(kr::KeymapPreset::AltiumTwoKeyChords);
    io.AddKeyEvent(ImGuiKey_P, true);
    frame();
    CHECK(app.keymap().prefix(now()) == "P");
    CHECK(app.keymap().hints(now()).size() == 3);
    // Render has ended. The docking backend has no current window here.
    const int vertices = ImGui::GetForegroundDrawList(ImGui::GetMainViewport())->VtxBuffer.Size;
    CHECK(vertices > 0);
    io.AddKeyEvent(ImGuiKey_P, false);
    key(ImGuiKey_Escape);
    CHECK(app.keymap().hints(now()).empty());
    CHECK(ImGui::GetForegroundDrawList(ImGui::GetMainViewport())->VtxBuffer.Size < vertices);
    key(ImGuiKey_P);
    io.DeltaTime = 1.3f;
    frame();
    io.DeltaTime = 1.f / 60;
    CHECK(app.keymap().prefix(now()).empty());
    CHECK(ImGui::GetForegroundDrawList(ImGui::GetMainViewport())->VtxBuffer.Size < vertices);
    key(ImGuiKey_P);
    io.AddFocusEvent(false);
    frame();
    CHECK(app.keymap().prefix(now()).empty());
    io.AddFocusEvent(true);
    frame();
    io.AddKeyEvent(ImGuiKey_E, true);
    io.AddKeyEvent(ImGuiKey_M, true);
    frame();
    CHECK(app.fast_placement_open());
    CHECK(app.keymap().hints(now()).empty());
}

TEST_CASE_METHOD(Keyboard, "Search and modal text input retain every chord character", "[keymap][gui_workspace]") {
    app.keymap().select(kr::KeymapPreset::AltiumTwoKeyChords);
    key(ImGuiKey_P);
    REQUIRE(app.keymap().prefix(now()) == "P");
    SECTION("Search") {
        tap("##HeaderBar", "##GlobalSearch");
    }
    SECTION("Modal before and after focus") {
        tap("##HeaderBar", "Import CLI");
        key(ImGuiKey_P);
        CHECK(app.keymap().prefix(now()).empty());
        auto* modal = find_pane("Import CLI Command");
        click(modal->Pos.x + 80, modal->Pos.y + 95);
    }
    REQUIRE(context->InputTextState.ID != 0);
    REQUIRE(context->InputTextState.ID == context->ActiveId);
    CHECK(app.keymap().prefix(now()).empty());
    io.AddKeyEvent(io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl, true);
    key(ImGuiKey_A);
    io.AddKeyEvent(io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl, false);
    frame();
    for (char c : std::string("pptvemdroute")) {
        io.AddInputCharacter(c);
        key(static_cast<ImGuiKey>(ImGuiKey_A + (c - 'a')));
        CHECK(app.keymap().hints(now()).empty());
    }
    CHECK(std::string(context->InputTextState.TextA.Data) == "pptvemdroute");
    CHECK_FALSE(app.fast_placement_open());
}

TEST_CASE_METHOD(Keyboard, "Shortcut popup imports and exports only validated edits", "[keymap][gui_workspace]") {
    io.DisplaySize = {1600, 1500};
    frame();
    tap("##SidebarScroll", "Keyboard shortcuts...");
    clipboard = R"({"route":["V"]})";
    tap("##Popup_", "Import JSON from clipboard");
    CHECK(app.keymap().export_json() == "{}");
    clipboard = R"({"route":["f","t"]})";
    tap("##Popup_", "Import JSON from clipboard");
    tap("##Popup_", "Copy JSON");
    CHECK(clipboard == R"({"route":["F","T"]})");
    tap("##Popup_", "Timeout");
    CHECK(app.keymap().timeout() != 1200);
    tap("##Popup_", "Preset");
    auto* combo = find_pane("##Combo_");
    click(combo->Pos.x + 30, combo->WorkRect.Min.y + 1.5f * ImGui::GetTextLineHeightWithSpacing());
    CHECK(app.keymap().preset() == kr::KeymapPreset::KiCad10);
    CHECK(app.keymap().export_json() == "{}");
}

TEST_CASE_METHOD(Keyboard, "Custom prefixes take priority over search and zoom", "[keymap][gui_workspace]") {
    const auto primary = io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl;
    const std::string mod = io.ConfigMacOSXBehaviors ? "Cmd+" : "Ctrl+";
    app.set_ui_zoom(1.25f, false, false);
    app.keymap().import_json(R"({"fit":[],"via":[")" + mod + R"(0","V"],"move":[")" + mod + R"(F","M"]})");
    io.AddKeyEvent(primary, true);
    key(ImGuiKey_0);
    CHECK(app.ui_zoom() == 1.25f);
    CHECK(app.keymap().prefix(now()) == mod + "0");
    key(ImGuiKey_Escape);
    key(ImGuiKey_F);
    io.AddKeyEvent(primary, false);
    frame();
    CHECK(app.keymap().prefix(now()) == mod + "F");
    key(ImGuiKey_M);
    CHECK(app.fast_placement_open());
}

TEST_CASE_METHOD(Keyboard, "Unbound search and zoom shortcuts retain their desktop actions", "[keymap][gui_workspace]") {
    app.set_ui_zoom(1.25f, false, false);
    app.keymap().select(kr::KeymapPreset::KiCad10);
    io.AddKeyEvent(io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl, true);
    key(ImGuiKey_0);
    CHECK(app.ui_zoom() == 1.0f);
    key(ImGuiKey_F);
    frame();
    CHECK(context->ActiveId == find_pane("##HeaderBar")->GetID("##GlobalSearch"));
}

TEST_CASE_METHOD(Keyboard, "GUI shortcuts route one event to one tool", "[keymap][gui_workspace]") {
    command("copy-cli");
    CHECK(clipboard.find("hyperroute") != std::string::npos);
    CHECK_FALSE(ImGui::FindWindowByName("Local copilot"));
    command("export-gerber");
    for (const auto* id : {"route", "via", "rules", "drc", "ripup", "clear", "copy", "delete", "save", "save-as"})
        command(id);
    app.set_ui_zoom(1.25f, false, false);
    command("fit");
    CHECK(app.ui_zoom() == 1.0f);
    app.keymap().select(kr::KeymapPreset::KiCad10);
    command("grid");
    CHECK(app.app_mode() == kr::GuiAppMode::QuickStart);
    REQUIRE(app.open_quick_board("native-front.kicad_pcb"));
    command("fit");
    command("undo");
    command("redo");
    app.keymap().select(kr::KeymapPreset::EagleAliases);
    command("ratsnest");
    CHECK(app.app_mode() == kr::GuiAppMode::QuickStart);
    app.keymap().select(kr::KeymapPreset::AltiumTwoKeyChords);
    command("route");
    CHECK(app.app_mode() == kr::GuiAppMode::AllOptions);
    command("part");
    CHECK(app.fast_placement_open());
}

#ifndef _WIN32
TEST_CASE_METHOD(Workspace, "The rule overlay lasts until acceptance or cancellation", "[gui_workspace][live-826]") {
    if (!std::getenv("KR_LIVE_DRU_826")) SKIP("Set KR_LIVE_DRU_826 with KiCad CLI 10.0.9.");
    io.DisplaySize = {1600, 1250};
    frame();
    click(60, 110);
    tap("##SidebarScroll", "##BoardFile");
    io.AddInputCharactersUTF8("rule-lens.kicad_pcb");
    frame();
    tap("##SidebarScroll", "Open");
    REQUIRE(app.pcb().board().segments.size() == 3);
    tap("##Inspector", "##Rule");
    io.AddInputCharactersUTF8("0.3 mm track width for net USB+ on F.Cu");
    frame();
    const auto revision = app.pcb().revision();
    for (bool accept : {false, true}) {
        tap("##Inspector", "Check rule");
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        while (app.checking_rule() && std::chrono::steady_clock::now() < deadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            frame();
        }
        CAPTURE(accept, app.document_error(),app.checking_rule());
        REQUIRE(app.rule_preview());
        CHECK(app.rule_preview()->added().size() == 1);
        CHECK(app.pcb().revision() == revision);
        frame();
        const auto pos = app.pcb().camera().screen({10500, 2000});
        const auto origin = canvas_origin();
        io.AddMousePosEvent(origin.x + static_cast<float>(pos.x), origin.y + static_cast<float>(pos.y));
        frame();
        tap("##SidebarScroll", accept ? "Accept rules" : "Cancel rules");
        CHECK_FALSE(app.rule_preview());
        CHECK((app.pcb().revision() != revision) == accept);
    }
    tap("##SidebarScroll", "Undo");
    CHECK(app.pcb().revision() > revision + 1);
}
#endif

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
    check_group("##HeaderBar", {"Quick Start", "Import CLI", "Load", "Save", "Reset"});
    check_group("##HeaderBar", {"##GlobalSearch", "Clear##Search", "Basic", "Advanced", "Modified (0)##ModChip"});
    app.set_app_mode(kr::GuiAppMode::QuickStart);
    REQUIRE(app.open_quick_board("cross_format/dsn/hr_crossfmt_4l.dsn"));
    for (int i = 0; i < 5; ++i) frame();
    if (width >= 780 * zoom) {
        check_group("##QuickHeaderBar", {"Quick Start", "All Options", "Schematic Editor"});
        check_group("##QuickHeaderBar", {"Local AI: Setup", "Copilot", "Dark", "Light", "Auto"});
    } else {
        check_group("##QuickHeaderBar", {"All Options", "Theme", "View"});
    }
    check_group("##QuickBoardBar", {"2D + 3D", "2D Only", "3D Only", "X-Ray", "Layers", "Fit##All"});
    check_group("##Quick3DPane", {"Iso", "Top", "Bottom", "Fit##3D"});
}

TEST_CASE_METHOD(Workspace, "Quick Start arms both board panes and returns to the orbit camera", "[gui_workspace][lasso]") {
    app.set_app_mode(kr::GuiAppMode::QuickStart);
    REQUIRE(app.open_quick_board("native-front.kicad_pcb"));
    for (auto mode : {kr::GuiQuickSplitMode::Split2D3D, kr::GuiQuickSplitMode::Only2D, kr::GuiQuickSplitMode::Only3D}) {
        app.set_quick_split_mode(mode);
        frame();
        frame();
        tap("##QuickBoardBar", "Lasso");
        const auto* pane = find_pane(mode == kr::GuiQuickSplitMode::Only2D ? "##Quick2DPane" : "##Quick3DPane");
        const auto centre = pane->InnerRect.GetCenter();
        io.AddMousePosEvent(centre.x - 60, centre.y - 40);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMousePosEvent(centre.x + 60, centre.y + 40);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
        io.AddKeyEvent(ImGuiKey_Escape, true);
        frame();
        io.AddKeyEvent(ImGuiKey_Escape, false);
        frame();
        CHECK(ImGui::GetDrawData()->TotalVtxCount > 0);
    }
}

TEST_CASE_METHOD(Workspace, "The schematic workspace places, selects and undoes from the canvas", "[gui_workspace]") {
    kr::GuiSchematicView view;
    kr::gui_ai::VisualLasso lasso;
    view.lasso = &lasso;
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
    lasso.arm();
    tap(center);
    CHECK_FALSE(view.dirty());
    CHECK(lasso.active());
    lasso.clear();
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

struct WorkspaceTemp {
    std::filesystem::path dir = std::filesystem::canonical(std::filesystem::temp_directory_path()) /
                                ("kr-workspace-" + std::to_string(std::random_device{}()));
    WorkspaceTemp() { REQUIRE(std::filesystem::create_directory(dir)); }
    ~WorkspaceTemp() { std::error_code ec; std::filesystem::remove_all(dir, ec); }
};

struct Desktop : Workspace {
    explicit Desktop(const std::string& prefs = {}) : Workspace(prefs) {
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
        app.suppress_setup();
        app.enable_desktop();
        settle();
    }
    void settle() { frame(); frame(); frame(); }
    ImGuiWindow* pane(const char* name) {
        auto* window = ImGui::FindWindowByName(name);
        REQUIRE(window);
        return window;
    }
};

TEST_CASE_METHOD(Desktop, "Desktop tabs split, detach, dock again and reset", "[gui_workspace][item1048]") {
    auto* pcb = pane("2D PCB");
    auto* sheet = pane("Schematic");
    auto* studio = pane("3D");
    REQUIRE(pcb->DockId != 0);
    CHECK(sheet->DockId == pcb->DockId);
    CHECK(studio->DockId == pcb->DockId);
    CHECK(pane("Explorer")->Pos.x < pcb->Pos.x);
    CHECK(pane("Inspector")->Pos.x > pcb->Pos.x);
    app.desktop().focus = "3D";
    settle();
    CHECK(studio->DockTabIsVisible);
    app.desktop().focus = "Schematic";
    settle();
    CHECK(app.desktop().sheet_properties);
    CHECK(find_pane("Sheet properties"));
    app.desktop().layout = kr::GuiDesktop::Layout::Split;
    settle();
    CHECK(sheet->DockId != pcb->DockId);
    CHECK(sheet->DockTabIsVisible);
    CHECK(pcb->DockTabIsVisible);
    CHECK_FALSE(app.desktop().sheet_properties);
    auto* tools = find_pane("##BoardTools");
    CHECK(tools->ScrollMax.x > 0);
    CHECK(tools->Size.y < pcb->Size.y / 2);
    CHECK(tools->ScrollMax.y == 0);
    auto* explorer = pane("Explorer");
    ImGui::DockContextQueueUndockWindow(context, explorer);
    settle();
    CHECK(explorer->DockId == 0);
    ImGui::DockContextQueueDock(context, pcb, nullptr, explorer, ImGuiDir_None, .5f, false);
    settle();
    CHECK(explorer->DockId == pcb->DockId);
    app.desktop().layout = kr::GuiDesktop::Layout::Tabs;
    settle();
    CHECK(sheet->DockId == pcb->DockId);
    CHECK(explorer->DockId != pcb->DockId);
    CHECK(explorer->DockId != 0);
}

TEST_CASE("Desktop restores only its layout and preset in a new context", "[gui_workspace][item1048]") {
    const WorkspaceTemp temp;
    const auto prefs = kr::gui_path_text(temp.dir / "prefs.json");
    {
        Desktop first(prefs);
        first.app.desktop().layout = kr::GuiDesktop::Layout::Split;
        first.app.desktop().query = "private-board";
        first.app.keymap().select(kr::KeymapPreset::KiCad10);
        first.settle();
        first.app.save_desktop();
    }
    {
        Desktop next(prefs);
        CHECK(next.pane("Schematic")->DockId != next.pane("2D PCB")->DockId);
        CHECK(next.app.keymap().preset() == kr::KeymapPreset::KiCad10);
        CHECK(next.app.desktop().query.empty());
        next.app.desktop().layout = kr::GuiDesktop::Layout::Tabs;
        next.settle();
        next.app.save_desktop();
    }
    Desktop reset(prefs);
    CHECK(reset.pane("Schematic")->DockId == reset.pane("2D PCB")->DockId);
    CHECK(kr::GuiDesktop::layout_settings("[Window][private-board]\nPos=1,2\n").empty());
}

TEST_CASE_METHOD(Desktop, "Desktop changes command keys and layer colors together", "[gui_workspace][item1048]") {
    using Preset = kr::KeymapPreset;
    using kr::GuiDesktop;
    std::string menus;
    for (auto name : GuiDesktop::menus) menus += std::string(name) + "|";
    CHECK(menus == "File|Edit|View|Place|Route|Inspect|Tools|Preferences|Help|");
    auto& keys = app.keymap();
    REQUIRE(keys.preset() == Preset::AltiumTwoKeyChords);
    CHECK(keys.press("P", 1).consumed);
    CHECK(keys.press("T", 2).command_id == "route");
    const auto front = GuiDesktop::color(keys.preset(), "F.Cu", 0, 1);
    CHECK(front == IM_COL32(255, 49, 58, 255));
    CHECK(GuiDesktop::color(keys.preset(), "B.Cu", 1, 1) != front);
    keys.press("P", 3);
    keys.select(Preset::KiCad10);
    CHECK(keys.prefix(4).empty());
    CHECK(keys.press("X", 5).command_id == "route");
    CHECK(GuiDesktop::color(keys.preset(), "F.Cu", 0, 1) != front);
    keys.select(Preset::HyperRouteDefault);
    CHECK(keys.press("R", 6).command_id == "route");
    CHECK(GuiDesktop::color(keys.preset(), "F.Cu", 0, 1) == 1);
    keys.select(Preset::EagleAliases);
    CHECK(keys.prefix(7).empty());
}

TEST_CASE_METHOD(Desktop, "Desktop filters project files and keeps the saved design intact", "[gui_workspace][item1048]") {
    namespace fs = std::filesystem;
    const WorkspaceTemp temp;
    const auto first = temp.dir / "First";
    const auto second = temp.dir / "Second";
    for (const auto& folder : {first, second}) {
        REQUIRE(fs::create_directory(folder));
        REQUIRE(std::ofstream(folder / "demo.kicad_pro") << "{}");
        REQUIRE(std::ofstream(folder / "demo.kicad_dru") << "(version 1)");
        fs::copy_file("native-front.kicad_pcb", folder / "demo.kicad_pcb");
        fs::copy_file("lan-894.kicad_sch", folder / "circuit.kicad_sch");
        app.open_desktop_file(folder / "demo.kicad_pro");
    }
    auto& desktop = app.desktop();
    app.open_desktop_file(first / "demo.kicad_pro");
    REQUIRE(desktop.projects.size() == 2);
    const auto& project = desktop.projects.front();
    CHECK(project.files.size() == 3);
    CHECK(project.matches("DEMO"));
    CHECK(project.matches("circuit"));
    CHECK_FALSE(project.matches("missing"));
    for (const auto& entry : project.files)
        CHECK(project.matches("SCH", &entry) == (entry.kind == kr::ProjectFileKind::Schematic));
    const auto bytes = [](const fs::path& path) {
        std::ifstream file(path, std::ios::binary);
        REQUIRE(file);
        return std::string(std::istreambuf_iterator<char>(file), {});
    };
    std::map<fs::path, std::string> original;
    for (const auto& entry : fs::recursive_directory_iterator(temp.dir))
        if (entry.is_regular_file()) original.emplace(entry.path(), bytes(entry.path()));
    app.open_desktop_file(first / "circuit.kicad_sch");
    REQUIRE(desktop.message.empty());
    REQUIRE(app.sheet().path() == first / "circuit.kicad_sch");
    app.open_desktop_file(first / "demo.kicad_pcb");
    REQUIRE(desktop.message.empty());
    app.open_desktop_file(first / "demo.kicad_dru");
    CHECK(desktop.rules.find("(version 1)") != std::string::npos);
    desktop.layout = kr::GuiDesktop::Layout::Split;
    desktop.focus = "2D PCB";
    settle();
    const auto& pcb = app.pcb();
    const auto info = kr::GuiDesktop::information(pcb);
    CHECK(info.layers == pcb.layers().size());
    CHECK(info.nets == pcb.board().nets.size());
    CHECK(info.components == 2);
    CHECK(info.pads == 4);
    CHECK(info.tracks == 1);
    CHECK(info.vias == 0);
    CHECK(info.polygons == 0);
    desktop.focus = "3D";
    settle();
    CHECK(pane("3D")->DockTabIsVisible);
    REQUIRE(find_pane("##Quick3DPane"));
    desktop.focus = "2D PCB";
    settle();
    const auto pixel = pcb.camera().screen({5000, 7000});
    const auto pad = 1u << static_cast<unsigned>(kr::GuiPcbKind::Pad);
    const auto part = 1u << static_cast<unsigned>(kr::GuiPcbKind::Part);
    const auto hit = pcb.hover(pixel, pad);
    REQUIRE(hit);
    CHECK(pcb.object(*hit).kind == kr::GuiPcbKind::Pad);
    const auto behind = pcb.hover(pixel, part);
    REQUIRE(behind);
    CHECK(pcb.object(*behind).kind == kr::GuiPcbKind::Part);
    CHECK_FALSE(pcb.hover(pixel, 0));
    app.show_options();
    settle();
    app.show_local_board();
    settle();
    CHECK(pane("Schematic")->DockId != pane("2D PCB")->DockId);
    app.sheet().activate(kr::GuiSchematicEditor::Tool::Junction);
    app.sheet().click({90, 90});
    REQUIRE(app.sheet().dirty());
    app.open_desktop_file(second / "demo.kicad_pcb");
    CHECK_FALSE(desktop.message.empty());
    CHECK(app.board_document().path() == first / "demo.kicad_pcb");
    app.open_desktop_file(second / "circuit.kicad_sch");
    CHECK_FALSE(desktop.message.empty());
    CHECK(app.sheet().path() == first / "circuit.kicad_sch");
    app.sheet().undo();
    REQUIRE_FALSE(app.sheet().dirty());
    app.open_desktop_file(second / "demo.kicad_pcb");
    REQUIRE(app.board_document().path() == second / "demo.kicad_pcb");
    app.open_desktop_file(first / "missing.kicad_pcb");
    CHECK_FALSE(desktop.message.empty());
    CHECK(app.board_document().path() == second / "demo.kicad_pcb");
    for (const auto& [path, data] : original) CHECK(bytes(path) == data);
}

TEST_CASE_METHOD(Workspace, "Quick Start draws the DSN triangle and picks only its copper", "[gui_workspace][item1045]") {
    const WorkspaceTemp temp;
    const auto path = temp.dir / "triangle.dsn";
    std::ofstream(path) << R"dsn((pcb triangle.dsn (resolution um 1) (unit um)
      (structure (layer F.Cu (type signal)) (layer B.Cu (type signal))
        (boundary (path pcb 0 0 0 20000 0 20000 20000 0 20000 0 0)))
      (placement (component P (place U1 5000 5000 front 0)))
      (library (image P (pin T 1 0 0))
        (padstack T (shape (polygon F.Cu 0 0 0 10000 0 0 10000 0 0))))
      (network (net SIG (pins U1-1)))))dsn";
    app.set_app_mode(kr::GuiAppMode::QuickStart);
    REQUIRE(app.open_quick_board(path.string()));
    app.set_quick_split_mode(kr::GuiQuickSplitMode::Only2D);
    frame();
    frame();
    auto* pane = find_pane("##Quick2DPane");
    const auto color = kr::gui_copper_layer_color("F.Cu", 0);
    ImRect bounds(FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX);
    int vertices = 0;
    for (const auto& vertex : pane->DrawList->VtxBuffer) {
        if (vertex.col != IM_COL32(color.r, color.g, color.b, color.a)) continue;
        bounds.Add(vertex.pos);
        ++vertices;
    }
    REQUIRE(vertices == 3);
    const auto tooltip = [&](float fraction) {
        io.AddMousePosEvent(bounds.Min.x + bounds.GetWidth() * fraction,
                            bounds.Max.y - bounds.GetHeight() * fraction);
        frame();
        for (auto* window : context->Windows)
            if (window->Active && (window->Flags & ImGuiWindowFlags_Tooltip)) return true;
        return false;
    };
    CHECK_FALSE(tooltip(0.8f));
    CHECK(tooltip(0.2f));
}

TEST_CASE("IPC registration resolves bare commands and installs the standard plugin binary", "[onboarding]") {
    namespace fs = std::filesystem;
    using Status = kr::GuiOnboardingWizard::Status;
    const WorkspaceTemp temp;
    const auto command = temp.dir.filename();
#ifdef _WIN32
    const auto router = temp.dir / (command.string() + ".exe");
    wchar_t* original = nullptr;
    REQUIRE(_wdupenv_s(&original, nullptr, L"PATH") == 0);
    struct RestorePath {
        wchar_t* value;
        ~RestorePath() {
            _wputenv_s(L"PATH", value ? value : L"");
            std::free(value);
        }
    } restore{original};
    REQUIRE(_wputenv_s(L"PATH", temp.dir.c_str()) == 0);
#else
    const auto router = temp.dir / command;
    const auto* original = std::getenv("PATH");
    REQUIRE(original);
    struct RestorePath {
        std::string value;
        ~RestorePath() { ::setenv("PATH", value.c_str(), 1); }
    } restore{original};
    REQUIRE(::setenv("PATH", temp.dir.c_str(), 1) == 0);
#endif
    REQUIRE(std::ofstream(router) << "router");
    fs::permissions(router, fs::perms::owner_exec, fs::perm_options::add);
    REQUIRE(fs::equivalent(kr::gui_resolve_command(command), router));
    const auto dest = temp.dir / "installed";
    const auto resources = kr::gui_path(KR_SOURCE_DIR);
    REQUIRE(kr::detail::ipc_check(true, resources, command, dest).status == Status::Ready);
    CHECK(fs::file_size(dest / "bin" / kr::gui_sibling_binary(command).filename()) == fs::file_size(router));
    CHECK(fs::is_regular_file(dest / "drc_physical_compare.py"));
    CHECK(kr::detail::ipc_check(false, resources, "hyperroute", dest).status == Status::Ready);
    // A partially installed plugin must never be replaced by a second install.
    fs::remove(dest / "plugin.json");
    CHECK_THROWS_AS(kr::detail::ipc_check(true, resources, command, dest), std::runtime_error);
    CHECK_FALSE(fs::exists(dest / "plugin.json"));
}

TEST_CASE("IPC staging preserves the original copy failure during rollback", "[onboarding]") {
    namespace fs = std::filesystem;
    const WorkspaceTemp temp;
    const auto plugin = temp.dir / "kicad_plugin" / "hyperroute_ipc";
    REQUIRE(fs::create_directories(plugin));
    const auto manifest = plugin / "plugin.json";
    REQUIRE(std::ofstream(manifest) << "{}");
    const auto asset = plugin / "asset.py";
    REQUIRE(std::ofstream(asset) << "asset");
#ifdef _WIN32
    // A copied read-only file can prevent removal of the staging directory.
    fs::permissions(asset, fs::perms::owner_write, fs::perm_options::remove);
#endif
    const auto dest = temp.dir / "installed";
    try {
        kr::detail::ipc_check(true, temp.dir, manifest, dest);
        FAIL("Registration must reject missing scripts");
    } catch (const fs::filesystem_error& error) {
        // libc++ copy_file reports (&to, &from), whereas libstdc++ and MSVC report (&from, &to).
        const auto missing = temp.dir / "tools" / "kicad_roundtrip.py";
        CHECK(error.code() == std::errc::no_such_file_or_directory);
        CHECK((error.path1() == missing || error.path2() == missing));
    }
    CHECK_FALSE(fs::exists(dest));
#ifdef _WIN32
    fs::permissions(asset, fs::perms::owner_write, fs::perm_options::add);
    const auto staged = temp.dir / ".hyperroute_ipc.setup" / asset.filename();
    if (fs::exists(staged)) fs::permissions(staged, fs::perms::owner_write, fs::perm_options::add);
#else
    CHECK_FALSE(fs::exists(temp.dir / ".hyperroute_ipc.setup"));
#endif
}

TEST_CASE_METHOD(Workspace, "First launch shows setup and Skip survives a restart", "[gui_workspace][onboarding]") {
    namespace fs = std::filesystem;
    const WorkspaceTemp temp;
    const auto& dir = temp.dir;
    const auto prefs = kr::gui_path_text(dir / "gui_prefs.json");
    CHECK_FALSE(app.setup_wizard_open());  // The headless workspace suppresses setup.
    {
        auto fresh = std::make_unique<kr::GuiApp>();
        fresh->initialize({}, prefs, true);
        REQUIRE(fresh->setup_wizard_open());
        fresh->sync_theme();
        for (const bool escape : {false, true, false}) {
            io.AddKeyEvent(ImGuiKey_Escape, escape);
            ImGui::NewFrame();
            fresh->render_frame();
            ImGui::Render();
        }
        REQUIRE_FALSE(fresh->setup_wizard_open());
    }
    REQUIRE(fs::is_regular_file(dir / "gui_prefs.json"));
    auto restarted = std::make_unique<kr::GuiApp>();
    restarted->initialize({}, prefs, true);
    CHECK_FALSE(restarted->setup_wizard_open());
    restarted->open_setup_wizard();
    CHECK(restarted->setup_wizard_open());
}

TEST_CASE_METHOD(Workspace, "CF-009 Resume Step 3 with a private workspace", "[onboarding][CF-009]") {
    const WorkspaceTemp temp;
    const auto path = kr::gui_path_text(temp.dir / "gui_prefs.json");
    kr::GuiUserPrefs prefs;
    kr::GuiOnboardingWizard setup;
    setup.next();
    setup.next();
    prefs.onboarding = setup.save_state_json();
    std::string error;
    REQUIRE(kr::save_gui_user_prefs(path, prefs, error));
    app.initialize({}, path, true);
    REQUIRE(app.setup_wizard_open());
    frame();
    frame();
    CHECK(std::filesystem::is_directory(temp.dir / "projects"));
    CHECK(std::filesystem::is_empty(temp.dir / "projects"));
}

TEST_CASE_METHOD(Workspace, "Double click enters an empty new child and finishes its first frame", "[subsheet][gui_workspace]") {
    const WorkspaceTemp temp;
    const auto& dir = temp.dir;
    kr::GuiSchematicView view;
    auto& editor = view.editor();
    const auto root = dir / "root.kicad_sch";
    editor.save_as(root);
    const auto cmd = kr::schematic::create_subsheet_block(editor,
        {"Child", "child.kicad_sch", {90, 65}, {25, 20}, {}});
    for (const auto& [name, bytes] : cmd.apply(editor.document().files()))
        REQUIRE(std::ofstream(dir / name, std::ios::binary) << bytes);
    editor.open(root);
    editor.sheet().camera = {{101.6, 76.2}, 9};
    const auto draw = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("Editor test");
        view.render(kr::gui_theme_tokens(kr::GuiThemeId::Dark));
        ImGui::End();
        ImGui::Render();
    };
    const auto press = [&](float x, float y) {
        io.AddMousePosEvent(x, y);
        draw();
        io.AddMouseButtonEvent(0, true);
        draw();
        io.AddMouseButtonEvent(0, false);
        draw();
    };
    draw();
    press(55, 37);
    draw();
    const auto center = find_pane("##EditSheet")->InnerRect.GetCenter();
    press(center.x, center.y);
    REQUIRE(editor.sheet().name != "Child");
    const auto start = std::chrono::steady_clock::now();
    press(center.x, center.y);
    CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(5));
    REQUIRE(editor.sheet().name == "Child");
    REQUIRE(editor.sheet().camera.scale > 0);
    draw();
    CHECK(ImGui::GetDrawData()->TotalVtxCount > 0);
}

TEST_CASE_METHOD(Workspace, "Empty enclosure gives the board path before it checks the outline", "[gui_workspace][AG-017]") {
    app.open_enclosure_studio();
    frame();
    ImGui::NewFrame();
    ImGui::LogToBuffer();
    app.render_frame();
    const std::string text = context->LogBuffer.c_str();
    ImGui::LogFinish();
    ImGui::Render();
    CHECK(text.find("Open a KiCad or .hr board") != text.npos);
    CHECK(text.find("Expected a closed board outline") == text.npos);
}

TEST_CASE_METHOD(Workspace, "Quick Start publishes the working board to the studios", "[gui_workspace]") {
    REQUIRE(app.open_quick_board("native-front.kicad_pcb"));
    CHECK_FALSE(app.pcb().layers().empty());
    kr::GuiCrossProbe split;
    kr::GuiSchematicView view;
    kr::GuiDocument board;
    board.open("native-front.kicad_pcb");
    split.open(view.editor().viewer(), board);
    CHECK_FALSE(split.pcb().layers().empty());
    app.open_fast_placement();
    app.open_enclosure_studio();
    app.open_order_check();
    app.open_systems_page();
    frame();
    const char* titles[] = {"Order File Check & Approval Gate", "Multi-Board Systems",
                            "Fast Placement", "Enclosure CAD Studio"};
    // Mimic a user move and resize between frames. The resulting rectangle
    // fits the original viewport and overflows both axes after it shrinks.
    for (const auto* title : titles) {
        ImGui::SetWindowPos(title, {650, 340});
        ImGui::SetWindowSize(title, {720, 520});
    }
    frame();
    frame();
    for (const auto* title : titles) {
        const auto* window = find_pane(title);
        CHECK(window->Pos.x == 650);
        CHECK(window->Pos.y == 340);
        CHECK(window->Size.x == 720);
        CHECK(window->Size.y == 520);
    }
    const auto resize = [&](ImVec2 viewport) {
        io.DisplaySize = viewport;
        frame();
        frame();
        for (const auto* title : titles) {
            const auto* window = find_pane(title);
            CHECK(window->Pos.x >= 0);
            CHECK(window->Pos.y >= 0);
            CHECK(window->Rect().Max.x <= io.DisplaySize.x);
            CHECK(window->Rect().Max.y <= io.DisplaySize.y);
        }
    };
    resize({1024, 700});
    const auto* controls = find_pane("##EnclosureControls");
    CHECK(controls->Size.x < 0.55f * io.DisplaySize.x);
    resize({640, 480});
}

TEST_CASE_METHOD(Workspace, "Board matches and the footer fit both themes at 96 and 192 DPI", "[gui_workspace][CF-004][AG-006]") {
    const auto dpi = GENERATE(1.0f, 2.0f);
    const auto theme = GENERATE(kr::GuiThemeMode::Dark, kr::GuiThemeMode::Light);
    app.set_theme_mode(theme);
    REQUIRE(app.open_quick_board("native-front.kicad_pcb"));
    frame();
    click(60, 110);
    io.DisplaySize = {1024 * dpi, 700 * dpi};
    io.FontGlobalScale = dpi;
    app.set_dpi_scale(dpi);
    frame();
    frame();
    const auto field = item("##Board3D", "##BoardSearch");
    const auto panel = find_pane("##Board3D")->InnerRect;
    CHECK(panel.Max.y - field.Max.y >= 2 * field.GetHeight() / 3);
    const auto* sidebar = find_pane("##Sidebar");
    CHECK(sidebar->ScrollMax.y == 0);
    const auto expected = theme == kr::GuiThemeMode::Light ? kr::GuiThemeId::Light : kr::GuiThemeId::Dark;
    REQUIRE(app.active_theme_id() == expected);
    const auto tokens = kr::gui_theme_tokens(expected);
    CHECK(kr::gui_contrast_ratio(tokens.text_primary, tokens.canvas_bg) >= 4.5);
    CHECK(sidebar->DrawList->VtxBuffer.Size > 0);
}

TEST_CASE_METHOD(Workspace, "CF-011 One click changes the guidance weight from 0.35 to 0.40", "[gui_workspace][CF-011]") {
    kr::MeasurementFields fields;
    const auto* spec = kr::gui_find_option("ai_guide_alpha");
    REQUIRE(spec);
    double value = 0.35;
    auto draw = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize({540, 180});
        ImGui::Begin("Guidance");
        fields.option(*spec, value);
        const auto center = ImGui::GetItemRectMin();
        ImGui::End();
        ImGui::Render();
        return center;
    };
    draw();
    const auto plus = draw();
    io.AddMousePosEvent(plus.x + 5, plus.y + 5);
    draw();
    io.AddMouseButtonEvent(0, true);
    draw();
    io.AddMouseButtonEvent(0, false);
    draw();
    CHECK(std::abs(value - 0.40) < 1e-10);
}

TEST_CASE_METHOD(Workspace, "CF-013 A successful process does not certify a clean board", "[gui_workspace][CF-013]") {
    kr::GuiQuickViewState view;
    std::string error;
    REQUIRE(kr::gui_load_quick_board_file("native-front.kicad_pcb", view.scene, error));
    kr::GuiRunSnapshot result;
    result.route_input = view.scene.file_path;
    result.status = kr::GuiRunStatus::Finished;
    result.lines = {"2 unresolved findings"};
    const auto theme = kr::gui_theme_tokens(kr::GuiThemeId::Dark);
    for (int i = 0; i < 2; ++i) {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize({1280, 800});
        ImGui::Begin("Results");
        ImGui::LogToBuffer();
        kr::gui_render_quick_start_body(view, theme, {}, 1, 1200, 720, {}, result, {});
        const std::string text = context->LogBuffer.c_str();
        ImGui::LogFinish();
        ImGui::End();
        ImGui::Render();
        if (i) {
            CHECK(text.find("Process finished") != text.npos);
            CHECK(text.find("CLEAN") == text.npos);
        }
    }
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

TEST_CASE_METHOD(Workspace, "802 TDR plot selects a calibrated echo and clears failed reloads", "[802][gui_workspace]") {
    krtest::TdrFiles files;
    REQUIRE(app.open_quick_board(files.board.string()));
    frame();
    click(60, 110);
    tap("##Inspector", "TDR");
    app.state().set_string("tdr_net", files.request.string());
    app.state().set_string("xsignals", files.paths.string());
    frame();
    tap("##Inspector", "Load TDR");
    const auto plot = item("##Inspector", "##TDRPlot");
    click(plot.Min.x + plot.GetWidth() * .25f, plot.GetCenter().y);
    tap("##Inspector", "Center on echo");
    CHECK(std::abs(app.pcb().camera().center.x - 10140) < 220);
    CHECK(std::abs(app.pcb().camera().center.y - 5000) < 100);
    std::ofstream(files.request) << "{}";
    tap("##Inspector", "Load TDR");
    auto* pane = find_pane("##Inspector");
    context->NavWindow = pane;
    context->NavId = pane->GetID("Center on echo");
    frame();
    CHECK_FALSE(context->NavIdIsAlive);
}

TEST_CASE_METHOD(Workspace, "907 Local Board locks across reload and resets the view with 0", "[907][gui_workspace]") {
    namespace fs = std::filesystem;
    const auto folder = fs::temp_directory_path() / ("kr-view-" + std::to_string(std::random_device{}()));
    REQUIRE(fs::create_directory(folder));
    const auto board = folder / "view.kicad_pcb";
    fs::copy_file("native-front.kicad_pcb", board);
    REQUIRE(app.open_quick_board(kr::gui_path_text(board)));
    frame();
    click(60, 110);
    tap("##SidebarScroll", "View Only");
    REQUIRE(fs::is_directory(folder / ".hr-view-only"));
    tap("##SidebarScroll", "Reload");
    tap("##SidebarScroll", "Save board");
    CHECK(fs::is_directory(folder / ".hr-view-only"));
    app.state().set_string("pcb_out", kr::gui_path_text(folder / "out.kicad_pcb"));
    CHECK_FALSE(app.trigger_run());
    CHECK_FALSE(fs::exists(folder / "out.kicad_pcb"));
    tap("##Board2D", "deg");
    io.AddInputCharactersUTF8("37.5");
    frame();
    io.AddKeyEvent(ImGuiKey_Enter, true);
    frame();
    io.AddKeyEvent(ImGuiKey_Enter, false);
    frame();
    REQUIRE(app.pcb().camera().theta_deg == 37.5);
    const auto copilot = [&] {
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        io.AddKeyEvent(ImGuiKey_K, true);
        frame();
        io.AddKeyEvent(ImGuiKey_K, false);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        frame();
    };
    copilot();
    frame();
    REQUIRE(find_pane("Local copilot")->Active);
    tap("##HeaderBar", "Copilot");
    const auto pos = find_pane("##Board2D")->InnerRect.GetCenter();
    click(pos.x, pos.y);
    io.AddKeyEvent(ImGuiMod_Shift, true);
    io.AddMouseButtonEvent(0, true);
    frame();
    io.AddMousePosEvent(pos.x + 60, pos.y + 80);
    frame();
    io.AddMouseButtonEvent(0, false);
    io.AddKeyEvent(ImGuiMod_Shift, false);
    frame();
    io.AddKeyEvent(ImGuiKey_0, true);
    frame();
    io.AddKeyEvent(ImGuiKey_0, false);
    frame();
    CHECK(app.pcb().camera().theta_deg == 0);
    app.set_app_mode(kr::GuiAppMode::QuickStart);
    frame();
    frame();
    tap("##QuickBoardBar", "Route Board");
    const auto quick = find_pane("##Quick2DPane")->InnerRect.GetCenter();
    io.AddMousePosEvent(quick.x, quick.y);
    frame();
    io.AddKeyEvent(ImGuiKey_0, true);
    frame();
    io.AddKeyEvent(ImGuiKey_0, false);
    frame();
    CHECK_FALSE(app.runner().is_running());
    app.set_quick_split_mode(kr::GuiQuickSplitMode::Layers);
    frame();
    frame();
    tap("##LayerGridToolbar", "Export PNG...");
    CHECK(app.take_pending_export_png().empty());
    app.set_quick_split_mode(kr::GuiQuickSplitMode::Xray);
    frame();
    frame();
    tap("##QuickBoardBar", "Export PNG...");
    CHECK(app.xray().error.find("View Only") != std::string::npos);
    CHECK(app.xray().export_path.empty());
    app.set_app_mode(kr::GuiAppMode::AllOptions);
    frame();
    frame();
    tap("##SidebarScroll", "View Only");
    CHECK_FALSE(fs::exists(folder / ".hr-view-only"));
    fs::remove(board);
    fs::remove(folder);
}

TEST_CASE_METHOD(Workspace, "885 PCB and TDR select the same copper and focus its EM box", "[885][gui_workspace]") {
    krtest::TdrFiles files;
    REQUIRE(app.open_quick_board(files.board.string()));
    app.state().set_string("tdr_net", files.request.string());
    app.state().set_string("xsignals", files.paths.string());
    frame();
    click(60, 110);
    tap("##Inspector", "TDR");
    tap("##Inspector", "Load TDR");
    tap("##Board2D", "SI/PI");
    const auto& tdr = app.tdr();
    if (tdr.worker.valid()) tdr.worker.wait();
    frame();
    INFO(tdr.overlay_error);
    REQUIRE(tdr.si.map.revision());
    const auto canvas = find_pane("##Board2D")->WorkRect.Max;
    const auto size = app.pcb().camera().size;
    const auto pos = app.pcb().camera().screen({15000,5000});
    click(canvas.x + static_cast<float>(pos.x - size.x), canvas.y + static_cast<float>(pos.y - size.y));
    REQUIRE(tdr.si.focus);
    CHECK(tdr.si.focus->point.object_uuid == "track");
    CHECK(std::abs(tdr.si.focus->point.x_mm - 15) < .1);
    CHECK(tdr.si.map.strokes()[tdr.si.focus->stroke].gap());
    CHECK(tdr.cursor > 100);
    CHECK(std::abs(tdr.si.camera.target_x_mm - tdr.si.focus->point.x_mm) < .001);
    CHECK(tdr.si.camera.target_y_mm == 5);
    const auto em = find_pane("##Board3D")->WorkRect.GetCenter();
    click(em.x, em.y);
    const auto plot = item("##Inspector", "##TDRPlot");
    click(plot.Min.x + plot.GetWidth() * .25f, plot.GetCenter().y);
    REQUIRE(tdr.si.focus);
    CHECK(std::abs(tdr.si.focus->point.x_mm - 10.14) < .22);
    CHECK(tdr.si.focus->echo_ps == tdr.view->profile.samples.at(tdr.cursor).time_ps);
    tap("##Board2D", "Model");
    frame();
    io.AddKeyEvent(ImGuiKey_Escape, true);
    frame();
    io.AddKeyEvent(ImGuiKey_Escape, false);
    frame();
    tap("##Board2D", "SI/PI");
    CHECK_FALSE(tdr.si.focus);
}

TEST_CASE_METHOD(Workspace, "885 stale workers cannot publish geometry across edits", "[885][gui_workspace]") {
    krtest::TdrFiles files;
    REQUIRE(app.open_quick_board(files.board.string()));
    kr::GuiTdr tdr;
    auto sync = [&](unsigned revision) {
        tdr.sync(app.pcb(), revision, files.request.string(), files.paths.string());
    };
    sync(1);
    tdr.si.enabled = true;
    tdr.view = kr::inspect_tdr(app.pcb().board(), files.request, files.paths);
    sync(1);
    REQUIRE(tdr.worker.valid());
    tdr.worker.wait();
    sync(2);
    REQUIRE_FALSE(tdr.si.map.revision());
    REQUIRE_FALSE(tdr.view);
    REQUIRE(tdr.worker.valid());
    tdr.worker.wait();
    sync(3);
    REQUIRE_FALSE(tdr.si.map.revision());
    REQUIRE(tdr.worker.valid());
    tdr.worker.wait();
    sync(3);
    REQUIRE(tdr.si.map.revision());
    CHECK(tdr.si.map.revision()->board == 3);
    std::ofstream(files.request) << "{}";
    sync(4);
    REQUIRE_FALSE(tdr.si.map.revision());
    REQUIRE(tdr.worker.valid());
    tdr.worker.wait();
    sync(4);
    CHECK_FALSE(tdr.si.map.revision());
    CHECK_FALSE(tdr.overlay_error.empty());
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

TEST_CASE_METHOD(Workspace, "Both editors share matrix revisions and canvas previews", "[gui_workspace][matrix]") {
    io.DisplaySize = {1650, 1250};
    frame();
    click(60, 110);
    tap("##SidebarScroll", "##BoardFile");
    io.AddInputCharactersUTF8("rule-lens.kicad_pcb");
    frame();
    tap("##SidebarScroll", "Open");
    REQUIRE(app.pcb().board().segments.size() == 3);
    const auto revision = app.pcb().revision();
    constexpr auto title = "Constraint Matrix";
    const auto &panel = app.matrix();
    auto settle = [&] {
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        do {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            frame();
        } while (panel.busy() && std::chrono::steady_clock::now() < end);
        CAPTURE(panel.result().error);
        REQUIRE_FALSE(panel.busy());
        REQUIRE(panel.result().base);
    };
    tap("##SidebarScroll", title);
    settle();
    ImGui::SetWindowPos(title, {820, 300});
    ImGui::SetWindowSize(title, {770, 910});
    frame();
    CHECK_FALSE(find_pane(title)->Flags & ImGuiWindowFlags_Modal);
    const auto choose = [&](const char *combo, const char *option) {
        tap(title, combo);
        tap("##Combo_", option);
        settle();
    };
    choose("Layer", "F.Cu");
    auto *table = find_pane("##Matrix");
    const auto pos = table->InnerRect.Min;
    click(pos.x + 130, pos.y + 1.5f * ImGui::GetTextLineHeightWithSpacing());
    settle();
    tap(title, "Limit");
    io.AddInputCharactersUTF8("0.2mm");
    settle();
    REQUIRE(panel.result().next);
    CHECK(panel.result().next->cell({"Default", "clearance", "Default", "F.Cu"}) == "0.2mm");
    choose("Layer", "All copper");
    tap(title, "Copy CSV");
    CHECK(std::string(ImGui::GetClipboardText()).starts_with("clearance,"));
    tap(title, "Physical and pairs");
    tap(title, "Copy TSV");
    CHECK(std::string(ImGui::GetClipboardText()).starts_with("class\t"));
    for (const auto *data : {"class,width\nDefault,1ns", "class\tmin_width\nDefault\t0.25mm"}) {
        ImGui::SetClipboardText(data);
        tap(title, "Paste table");
        settle();
        CHECK(app.pcb().revision() == revision);
        if (std::string_view(data).ends_with("ns")) CHECK_FALSE(panel.result().error.empty());
    }
    REQUIRE(panel.result().next);
    CHECK(panel.result().change.introduced.size() == 3);
    tap(title, "Changes");
    tap(title, "Changes");
    tap(title, "Apply");
    settle();
    const auto committed = panel.result().base;
    CHECK(committed->last_editor() == kr::MatrixView::PCB);
    REQUIRE(committed->violations().size() == 3);
    CHECK(app.pcb().revision() == revision + 1);
    tap(title, "Undo");
    settle();
    CHECK(panel.result().base->violations().empty());
    tap(title, "Redo");
    settle();
    CHECK(panel.result().base == committed);
    tap("##SidebarScroll", "Schematic Editor");
    tap("Schematic Editor", title);
    settle();
    tap(title, "Custom Query Expression");
    settle();
    CAPTURE(panel.result().error);
    REQUIRE(panel.result().next);
    CHECK(panel.result().matches.ids.size() == 5);
    CHECK(panel.highlights("U1", "1"));
    choose("Field", "width");
    choose("Match", "00000000-0000-4000-8000-000000000002 F.Cu");
    tap(title, "Custom  winner");
    tap(title, "Copy rule file");
    CHECK(std::string(ImGui::GetClipboardText()).find("track_width") != std::string::npos);
    tap(title, "Apply");
    settle();
    CHECK(panel.result().base->last_editor() == kr::MatrixView::Schematic);
    CHECK(panel.result().base->violations().size() == 6);
    choose("Saved rules", "Custom");
    tap(title, "Expression");
    io.AddInputCharactersUTF8("?");
    settle();
    CHECK_FALSE(panel.result().error.empty());
    CHECK_FALSE(panel.result().next);
    CHECK(panel.result().matches.ids.empty());
    choose("Saved rules", "Custom");
    tap(title, "Preview removal");
    settle();
    REQUIRE(panel.result().change.resolved.size() == 3);
    tap(title, "Apply");
    settle();
    CHECK(panel.result().base->rules().empty());
    CHECK(panel.result().base->violations().size() == 3);
    tap(title, "Undo");
    settle();
    CHECK(panel.result().base->rules().size() == 1);
    tap(title, "Constraint Sets");
    settle();
    tap(title, "Start with a class");
    settle();
    REQUIRE(panel.result().next);
    tap(title, "Copy sets");
    auto doc = kr::CSetDocument::from_json(ImGui::GetClipboardText());
    doc.bindings.begin()->second.local[kr::CSetField::MinWidthUm] = 300.;
    ImGui::SetClipboardText(doc.to_json().c_str());
    tap(title, "Paste sets");
    settle();
    REQUIRE(panel.result().next);
    tap(title, "Apply");
    settle();
    const auto saved = panel.result().base->deck();
    auto *diff = find_pane("##SetDiff");
    context->NavWindow = diff;
    context->NavId = ImHashStr("Reset to template", 0, diff->GetID(0));
    frame();
    REQUIRE(context->NavIdIsAlive);
    const auto button = ImGui::WindowRectRelToAbs(diff, diff->NavRectRel[ImGuiNavLayer_Main]).GetCenter();
    click(button.x, button.y);
    settle();
    const auto reset = panel.result().base->deck();
    CHECK(reset != saved);
    CHECK(panel.result().base->workbook().sets().document().bindings.begin()->second.local.empty());
    tap(title, "Undo");
    settle();
    CHECK(panel.result().base->deck() == saved);
    tap(title, "Redo");
    settle();
    CHECK(panel.result().base->deck() == reset);
}

TEST_CASE_METHOD(Workspace, "The Properties dock follows canvas tools and selection", "[889][gui_workspace]") {
    const auto zoom = GENERATE(1.f, 2.f);
    const auto mode = GENERATE(kr::GuiThemeMode::Light, kr::GuiThemeMode::Dark);
    io.DisplaySize = {1720 * zoom, 1240 * zoom};
    io.FontGlobalScale = zoom;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    app.set_dpi_scale(zoom);
    app.set_theme_mode(mode);
    REQUIRE(app.open_quick_board("native-front.kicad_pcb"));
    app.show_local_board();
    frame();
    frame();
    const auto& doc = app.board_document();
    const auto key = [&](ImGuiKey k) {
        io.AddKeyEvent(k, true);
        frame();
        io.AddKeyEvent(k, false);
        frame();
    };
    const auto menu = [&] {
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        key(ImGuiKey_K);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        frame();
        REQUIRE(app.commands().open());
    };
    const auto tool = [&](kr::GuiPcbTool choice) {
        tap("##Board2D", "##PcbTool");
        auto* popup = find_pane("##Combo_");
        const auto pos = popup->WorkRect.Min;
        click(pos.x + 10, pos.y + ImGui::GetTextLineHeightWithSpacing() * (static_cast<int>(choice) + .5f));
        REQUIRE(doc.tool() == choice);
        const auto at = find_pane("##Board2D")->Rect().GetCenter();
        io.AddMousePosEvent(at.x, at.y);
        frame();
    };
    auto* dock = find_pane("##Inspector");
    CHECK(dock->InnerRect.GetWidth() > 150 * zoom);
    CHECK(dock->OuterRectClipped.Max.x <= io.DisplaySize.x);
    CHECK(dock->DrawList->VtxBuffer.Size > 0);
    menu();
    key(ImGuiKey_P);
    CHECK_FALSE(app.commands().properties);
    menu();
    key(ImGuiKey_I);
    REQUIRE(app.commands().properties);
    frame();
    CHECK(context->NavWindow == dock);
    const auto focus_field = [&](const char* field) {
        auto id = std::to_string(static_cast<int>(doc.tool()));
        for (auto index : doc.selection()) id += "/" + std::to_string(index);
        id += ":" + std::to_string(doc.revision());
        context->NavWindow = dock;
        context->NavId = ImHashStr(field, 0, ImHashStr(id.c_str(), 0, dock->ID));
        frame();
        REQUIRE(context->NavIdIsAlive);
        const auto rect = ImGui::WindowRectRelToAbs(dock, dock->NavRectRel[ImGuiNavLayer_Main]);
        REQUIRE(dock->InnerRect.Contains(rect.GetCenter()));
        click(rect.GetCenter().x, rect.GetCenter().y);
    };
    tool(kr::GuiPcbTool::Pair);
    focus_field("##Angle");
    const auto options = find_pane("##Combo_")->WorkRect.Min;
    click(options.x + 10, options.y + 1.5f * ImGui::GetTextLineHeightWithSpacing());
    CHECK(doc.settings().angle == "90");
    tool(kr::GuiPcbTool::Via);
    tool(kr::GuiPcbTool::Place);
    const auto set = [&](const char* field, const char* value) {
        focus_field(field);
        io.AddInputCharactersUTF8(value);
        frame();
        key(ImGuiKey_Enter);
    };
    const auto revision = doc.revision();
    set("##Grid", "-1mm");
    CHECK(doc.revision() == revision);
    set("##Grid", "0.5 mm");
    CHECK(doc.settings().grid_nm == 500000);
    set("##Layer", "B.Cu");
    CHECK(app.pcb().active() == 1);
    tap("##SidebarScroll", "Undo");
    CHECK(app.pcb().active() == 0);
    tap("##SidebarScroll", "Redo");
    CHECK(app.pcb().active() == 1);
    tool(kr::GuiPcbTool::Select);
    const auto pick = [&](kr::Vec2 p) {
        const auto start = canvas_origin();
        const auto pixel = app.pcb().camera().screen(p);
        click(start.x + static_cast<float>(pixel.x), start.y + static_cast<float>(pixel.y));
    };
    pick({10500, 9000});
    REQUIRE(doc.selection().size() == 1);
    io.AddKeyEvent(ImGuiMod_Shift, true);
    pick({6000, 7000});
    io.AddKeyEvent(ImGuiMod_Shift, false);
    frame();
    REQUIRE(doc.selection().size() == 2);
    set("##Footprint", "Lib:Edited");
    CHECK(app.pcb().board().footprints.at(1).library_id == "Lib:Edited");
    CHECK(app.pcb().board().footprints.at(0).library_id == "Header");
    tap("##SidebarScroll", "Undo");
    CHECK(app.pcb().board().footprints.at(1).library_id == "Sensor");
    CHECK(doc.selection().size() == 2);
    tap("##Inspector", "##Objects");
    auto* popup = find_pane("##Combo_");
    const auto top = popup->WorkRect.Min;
    click(top.x + 10, top.y + 5);
    CHECK(doc.selection().empty());
    tap("##Inspector", "##Objects");
    const auto start = find_pane("##Combo_")->WorkRect.Min;
    click(start.x + 10, start.y + 1.5f * ImGui::GetTextLineHeightWithSpacing());
    CHECK(doc.selection().size() == 1);
    key(ImGuiKey_Escape);
}

TEST_CASE_METHOD(Workspace, "Route from the local board canvas and undo once", "[gui_workspace][canvas866]") {
    frame();
    click(60, 110);
    tap("##SidebarScroll", "##BoardFile");
    const bool planes = GENERATE(false, true);
    io.AddInputCharactersUTF8(planes ? "interactive-878.kicad_pcb" : "interactive-866.kicad_pcb");
    frame();
    tap("##SidebarScroll", "Open");
    const auto& view = app.pcb();
    const auto original = view.board().raw_text;
    REQUIRE(view.board().segments.size() == 3);
    tap("##Board2D", "Route");
    const int shape = GENERATE(0, 1, 2);
    if (shape == 1) tap("##Board2D", "Arc");
    if (shape == 2) tap("##Board2D", "Gloss");
    auto route_click = [&](kr::Vec2 p) {
        const auto canvas = find_pane("##Board2D")->WorkRect;
        const auto pixel = view.camera().screen(p);
        click(canvas.Min.x + float(pixel.x), canvas.Max.y + float(pixel.y - view.camera().size.y));
    };
    route_click({3000, 5000});
    if (shape) route_click({10500, 3500});
    route_click({18000, 5000});
    REQUIRE(view.board().segments.size() == (shape == 0 ? 1 : shape == 1 ? 0 : 2));
    REQUIRE(view.board().arcs.size() == (shape == 1 ? 1 : 0));
    if (planes) {
        REQUIRE(view.board().zones.size() == 1);
        CHECK(view.board().zones[0].filled_polygons.size() == 2);
    }
    const auto edited = view.board().raw_text;
    tap("##SidebarScroll", "Undo");
    CHECK(view.board().raw_text == original);
    tap("##SidebarScroll", "Redo");
    CHECK(view.board().raw_text == edited);
}

TEST_CASE_METHOD(Workspace, "Draw, reject and apply a bus in the 2D view", "[gui_workspace][canvas883]") {
    const int count = GENERATE(8, 16, 32);
    const bool sketch = count == 32;
    krtest::TrunkFixture f(count);
    krtest::SketchFixture branches(count);
    if (sketch) {
        f.text = branches.text;
        f.starts = branches.starts;
    }
    const auto dir = krtest::create_test_directory(std::filesystem::temp_directory_path() / "kr-canvas883");
    const auto file = dir / "bus.kicad_pcb";
    std::ofstream(file, std::ios::binary) << f.text;
    frame();
    click(60, 110);
    tap("##SidebarScroll", "##BoardFile");
    io.AddInputCharactersUTF8(file.string().c_str());
    frame();
    tap("##SidebarScroll", "Open");
    const auto& view = app.pcb();
    REQUIRE(view.board().raw_text == f.text);
    tap("##Board2D", "Trunk");
    auto pixel = [&](kr::Vec2 p) {
        const auto canvas = find_pane("##Board2D")->WorkRect;
        const auto xy = view.camera().screen(p);
        // Round to the nearest pixel because ImGui floors io.MousePos on NewFrame.
        return ImVec2(std::round(canvas.Min.x + float(xy.x)),
                      std::round(canvas.Max.y + float(xy.y - view.camera().size.y)));
    };
    auto select = [&](const kr::RouteAnchor& anchor) {
        const auto pos = pixel(anchor.point);
        click(pos.x, pos.y);
    };
    auto draw = [&](const std::vector<kr::Vec2>& path) {
        const auto start = pixel(path.front());
        io.AddMousePosEvent(start.x, start.y);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        for (auto p : path) {
            const auto pos = pixel(p);
            io.AddMousePosEvent(pos.x, pos.y);
            frame();
        }
        io.AddMouseButtonEvent(0, false);
        frame();
        frame();
        CHECK(view.board().raw_text == f.text);
    };
    if (sketch) {
        // Leave pixel-rounding margin when drawing SketchFixture's 48 nm-tight branches through ImGui mouse input.
        for (auto& p : branches.trunks[1].guide) p.y -= 500;
        for (auto& p : branches.trunks[2].guide) p.y += 500;
        tap("##Board2D", "Sketch");
        draw(branches.trunks.front().guide);
        tap("##Board2D", "Preview sketch");
        tap("##Board2D", "Remove last");
    } else {
        select(f.starts.front());
        draw(f.stroke);
        select(f.starts.front());
    }
    for (const auto& a : f.starts) select(a);
    if (sketch) {
        for (const auto& t : branches.trunks) draw(t.guide);
        tap("##Board2D", "Preview sketch");
    } else draw(f.stroke);
    tap("##Board2D", "Reject");
    CHECK(view.board().raw_text == f.text);
    if (sketch) tap("##Board2D", "Preview sketch");
    else draw(f.stroke);
    tap("##Board2D", "Apply trunk");
    REQUIRE(view.board().segments.size() > f.starts.size());
    if (sketch) CHECK(view.board().vias.size() >= 12);
    const auto after = view.board().raw_text;
    tap("##SidebarScroll", "Undo");
    CHECK(view.board().raw_text == f.text);
    tap("##SidebarScroll", "Redo");
    CHECK(view.board().raw_text == after);
    std::filesystem::remove_all(dir);
}

#ifdef KR_HAS_CONCURRENT_LAN
TEST_CASE_METHOD(Workspace, "Share the matrix and sheet on the board canvas", "[gui_workspace][lan894]") {
    frame();
    click(60, 110);
    tap("##SidebarScroll", "##BoardFile");
    io.AddInputCharactersUTF8("lan-894.kicad_pcb");
    frame();
    tap("##SidebarScroll", "Open");
    const auto original = app.pcb().board().raw_text;
    REQUIRE(!original.empty());
    tap("##Board2D", "LAN");
    auto* panel = find_pane("Co-routing");
    ImGui::SetWindowPos(panel, {5, 100});
    ImGui::SetWindowSize(panel, {520, 750});
    frame();
    tap("Co-routing", "Share sheets and rules");
    tap("Co-routing", "Host");
    tap("Co-routing", "Edit");
    tap("##Combo_", "Symbol value");
    tap("Co-routing", "Object");
    io.AddInputCharactersUTF8("R1");
    frame();
    tap("Co-routing", "New value");
    io.AddInputCharactersUTF8("22k");
    frame();
    tap("Co-routing", "Lock for 60 s");
    tap("Co-routing", "Submit edit");
    CHECK(app.pcb().board().raw_text.find("22k") != std::string::npos);
    tap("Co-routing", "View shared project");
    frame();
    ImGui::SetWindowPos(find_pane("Shared project"), {560, 100});
    frame();
    tap("Shared project", "Constraint Matrix");
    tap("Co-routing", "View shared project");
    tap("Co-routing", "Undo my edit");
    CHECK(app.pcb().board().raw_text == original);
    tap("Co-routing", "Release");
    tap("Co-routing", "Edit");
    tap("##Combo_", "Matrix");
    tap("Co-routing", "Field");
    io.AddInputCharactersUTF8("clearance");
    frame();
    tap("Co-routing", "Lock for 60 s");
    const auto before = app.pcb().revision();
    tap("Co-routing", "Submit edit");
    CHECK(app.pcb().revision() == before + 1);
    tap("Co-routing", "Release");
    tap("Co-routing", "Leave");
}

TEST_CASE_METHOD(Workspace, "Host, lock, route and undo on the live canvas", "[gui_workspace][lan887]") {
    frame();
    click(60, 110);
    tap("##SidebarScroll", "##BoardFile");
    io.AddInputCharactersUTF8("lan-887.kicad_pcb");
    frame();
    tap("##SidebarScroll", "Open");
    const auto& view = app.pcb();
    const auto original = view.board().raw_text;
    REQUIRE(!original.empty());
    tap("##Board2D", "LAN");
    auto* panel = find_pane("Co-routing");
    ImGui::SetWindowPos(panel, {5, 440});
    frame();
    tap("Co-routing", "Host");
    tap("Co-routing", "Engineer");
    io.AddInputCharactersUTF8("Peer");
    frame();
    tap("Co-routing", "Create token");
    tap("Co-routing", "Net");
    io.AddInputCharactersUTF8("S0");
    frame();
    tap("Co-routing", "Lock for 60 s");
    tap("##Board2D", "Route");
    auto select = [&](kr::Vec2 p) {
        const auto canvas = find_pane("##Board2D")->WorkRect;
        const auto xy = view.camera().screen(p);
        click(canvas.Min.x + float(xy.x), canvas.Max.y + float(xy.y - view.camera().size.y));
    };
    select({3000, 3000});
    select({18000, 3000});
    REQUIRE(view.board().segments.size() == 1);
    CHECK(view.board().zones.at(0).filled_polygons.size() == 2);
    tap("Co-routing", "Undo my route");
    CHECK(view.board().raw_text == original);
    tap("Co-routing", "Release");
    tap("Co-routing", "Leave");
    CHECK(view.board().raw_text == original);
}

TEST_CASE_METHOD(Workspace, "Join a live host and replay its routes in the GUI", "[gui_workspace][lan887]") {
    using namespace std::chrono_literals;
    kr::GuiDocument source;
    source.open("lan-887.kicad_pcb");
    kr::lan::Host host(source.snapshot());
    const auto port = host.listen();
    kr::lan::Peer remote(source.snapshot(), host.invite("a", 1h), port);
    REQUIRE(remote.acquire({"S0", {}, {}}, 1min));
    REQUIRE(remote.submit(0, {"S0", "F.Cu", {{3000000, 3000000}, {18000000, 3000000}}}));
    std::string token;
    for (auto byte : host.invite("b", 1h)) {
        constexpr char digits[] = "0123456789abcdef";
        token += digits[byte >> 4];
        token += digits[byte & 15];
    }
    frame();
    click(60, 110);
    tap("##SidebarScroll", "##BoardFile");
    io.AddInputCharactersUTF8("lan-887.kicad_pcb");
    frame();
    tap("##SidebarScroll", "Open");
    tap("##Board2D", "LAN");
    tap("Co-routing", "Port");
    io.AddInputCharactersUTF8(std::to_string(port).c_str());
    frame();
    tap("Co-routing", "Token");
    io.AddInputCharactersUTF8(token.c_str());
    frame();
    tap("Co-routing", "Join");
    CHECK(app.pcb().board().raw_text == host.view().board);
    REQUIRE(remote.undo(1, 1));
    for (int i = 0; i < 15; ++i) frame();
    CHECK(app.pcb().board().raw_text == host.view().board);
}
#endif

TEST_CASE_METHOD(Workspace, "Place one HDI structure from the canvas and switch layers", "[gui_workspace][hdi882]") {
    const WorkspaceTemp temp;
    const auto file = temp.dir / "template.kicad_pcb";
    const bool pair = GENERATE(false, true);
    const auto kind = pair ? krtest::HdiKind::DifferentialWithReturnVias : krtest::HdiKind::StaggeredMicrovia;
    const auto original = krtest::hdi_fixture(8, kind);
    REQUIRE(std::ofstream(file, std::ios::binary) << original);
    frame();
    click(60, 110);
    tap("##SidebarScroll", "##BoardFile");
    const auto path = file.u8string();
    io.AddInputCharactersUTF8(reinterpret_cast<const char*>(path.c_str()));
    frame();
    tap("##SidebarScroll", "Open");
    const auto& view = app.pcb();
    REQUIRE(view.board().raw_text == original);
    tap("##Board2D", "Route");
    tap("##Board2D", "##RouteTool");
    const auto list = find_pane("##Combo_00")->WorkRect;
    const float row = ImGui::GetTextLineHeightWithSpacing();
    click(list.Min.x + 10, list.Min.y + (pair ? 5.5f : 1.5f) * row);
    tap("##Board2D", "To layer");
    tap("##Combo_00", "In2.Cu");
    const auto canvas = find_pane("##Board2D")->WorkRect;
    const auto pixel = view.camera().screen({8000, 5000});
    const float x = canvas.Min.x + float(pixel.x), y = canvas.Max.y + float(pixel.y - view.camera().size.y);
    io.AddMousePosEvent(x, y);
    frame();
    CHECK(view.board().raw_text == original);
    click(x, y);
    REQUIRE(view.board().vias.size() == (pair ? 8 : 2));
    CHECK(view.active() == 2);
    const auto edited = view.board().raw_text;
    tap("##SidebarScroll", "Undo");
    CHECK(view.board().raw_text == original);
    tap("##SidebarScroll", "Redo");
    CHECK(view.board().raw_text == edited);
}
}  // namespace

TEST_CASE_METHOD(Workspace, "Studio dock shows only the latest revision and cancels a still", "[873][gui_workspace]") {
    auto& dock = app.studio();
    dock.shot.width = 80;
    dock.shot.height = 45;
    dock.shot.spp = 16;
    dock.shot.accelerate = false;
    dock.shot.threads = 2;
    unsigned uploads = 0;
    dock.upload = [&](unsigned w, unsigned h, const unsigned char* rgba) -> ImTextureID {
        CHECK(w == 80);
        CHECK(h == 45);
        CHECK(rgba[3] == 255);
        ++uploads;
        return 42;
    };
    app.open_studio();
    frame();
    CHECK(dock.status().starts_with("Open a board"));
    REQUIRE(app.open_quick_board("native-front.kicad_pcb"));
    auto wait = [&] {
        auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(45);
        do {
            frame();
            std::this_thread::yield();
        } while (dock.samples() != dock.shot.spp && std::chrono::steady_clock::now() < limit);
        INFO(dock.status());
        REQUIRE(dock.samples() == dock.shot.spp);
    };
    wait();
    REQUIRE(uploads > 0);
    auto* win = find_pane("Studio Render");
    auto start = win->WorkRect.Min;
    auto right = win->WorkRect.Max.x;
    float panel = 19 * ImGui::GetFontSize();
    click((start.x + panel + right) / 2, start.y + (right - start.x - panel) * .28125f);
    wait();
    REQUIRE(dock.shot.focus_um > 0);
    tap("Studio Render", "Reset focus");
    CHECK(dock.shot.focus_um == 0);
    tap("Studio Render", "Corner emblem");
    CHECK(dock.shot.emblem);
    tap("Studio Render", "16-bit PNG");
    CHECK(dock.shot.bits == 8);
    tap("Studio Render", "Cancel");
    CHECK(dock.status() == "Cancelled");
    tap("Studio Render", "Restart preview");
    wait();
    auto file = std::filesystem::temp_directory_path() /
                ("studio-cancel-" + std::to_string(std::random_device{}()) + ".png");
    dock.save(true, file);
    frame();
    CHECK(dock.status().starts_with("Rendering still"));
    dock.shot.finish = kr::studio::Finish::ImmersionSilver;
    dock.restart();
    CHECK(dock.samples() == 0);
    wait();
    CHECK_FALSE(std::filesystem::exists(file));
}

TEST_CASE_METHOD(Workspace, "The canvas draws four timing bars with status labels", "[gui_workspace][item876]") {
    app.sync_theme();
    ImGui::NewFrame();
    auto& draw = *ImGui::GetForegroundDrawList();
    kr::detail::draw_route_timing(draw, {}, app.tokens(), {});
    const int empty = draw.VtxBuffer.Size;
    REQUIRE(empty > 0);
    kr::RouteTimingHud hud;
    hud.delay = kr::TimingMeter{10, 15, kr::TimingColor::Green};
    hud.relative = kr::TimingMeter{9, 10, kr::TimingColor::Yellow};
    hud.static_phase = kr::TimingMeter{3, 2, kr::TimingColor::Red, kr::TimingUnit::Micrometres};
    hud.dynamic_phase = kr::TimingMeter{0, 0, kr::TimingColor::Green};
    kr::detail::draw_route_timing(draw, {0, 200}, app.tokens(), hud);
    REQUIRE(draw.VtxBuffer.Size > empty);
    for (const auto& token : {app.tokens().status_ok_fg, app.tokens().status_warn_fg, app.tokens().status_error_fg}) {
        const auto color = ImGui::ColorConvertFloat4ToU32({token.r, token.g, token.b, token.a});
        CHECK(std::any_of(draw.VtxBuffer.begin() + empty, draw.VtxBuffer.end(),
                          [&](const ImDrawVert& v) { return v.col == color; }));
    }
    ImGui::Render();
}

TEST_CASE_METHOD(Desktop, "Desktop hosts the synchronized Thermal Figure hotspot inspector pane",
                 "[gui_workspace][item1125]") {
    namespace fs = std::filesystem;
    const WorkspaceTemp temp;
    const auto board_path = temp.dir / "thermal_bms.kicad_pcb";
    {
        std::ofstream out(board_path, std::ios::binary);
        out << "(kicad_pcb (version 20241229) (generator \"test\") (generator_version \"1.0\")\n"
            << "  (general (thickness 1.6))\n"
            << "  (layers (0 \"F.Cu\" signal) (2 \"B.Cu\" signal) (5 \"F.SilkS\" user) (25 \"Edge.Cuts\" user))\n"
            << "  (setup (stackup (layer \"F.Cu\" (type \"copper\") (thickness 0.07))\n"
            << "    (layer \"dielectric 1\" (type \"core\") (thickness 1.5) (material \"FR4\") (epsilon_r 4.5))\n"
            << "    (layer \"B.Cu\" (type \"copper\") (thickness 0.07))))\n"
            << "  (net 0 \"\") (net 1 \"BAT+\")\n"
            << "  (gr_rect (start 0 0) (end 40 30) (stroke (width 0.15)) (layer \"Edge.Cuts\"))\n"
            << "  (segment (start 10 15) (end 30 15) (width 2.0) (layer \"F.Cu\") (net 1))\n"
            << "  (footprint \"Test:FET\" (layer \"F.Cu\") (at 20 15)\n"
            << "    (property \"Reference\" \"Q8\" (at 0 -3 0) (layer \"F.SilkS\"))\n"
            << "    (property \"Value\" \"MOSFET\" (at 0 3 0) (layer \"F.Fab\"))\n"
            << "    (property \"PowerDissipation\" \"2.5W\" (at 0 0 0) (layer \"F.Fab\") (hide yes))\n"
            << "    (pad \"1\" smd rect (at 0 0) (size 3.0 3.0) (layers \"F.Cu\") (net 1 \"BAT+\"))))\n";
    }
    app.open_desktop_file(board_path);
    REQUIRE(app.desktop().message.empty());
    app.desktop().focus = "Thermal Figure";
    settle();

    auto* fig_win = pane("Thermal Figure");
    REQUIRE(fig_win != nullptr);
    CHECK(fig_win->DockId == pane("2D PCB")->DockId);
    CHECK(fig_win->DockTabIsVisible);

    REQUIRE(app.thermal_figure().solve_from_pcb(app.pcb().board(), app.pcb().board_hash(), "BMS C1"));
    REQUIRE(app.thermal_figure().composer().ready());
    settle();

    const auto out_png = temp.dir / "desktop_thermal.png";
    std::string err;
    REQUIRE(app.thermal_figure().composer().export_png(kr::gui_path_text(out_png), err, 1024, 680));
    CHECK(fs::is_regular_file(out_png));
}
