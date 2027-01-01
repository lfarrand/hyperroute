// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "gui_app.hpp"
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <random>
#include "imgui_internal.h"
#include "gui_icon.hpp"
#include "kr/gui_schematic_themes.hpp"
#include <set>
#ifdef __APPLE__
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#endif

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
    io.AddMousePosEvent(center.x + 3, center.y + 2);
    key(ImGuiKey_F8);
    key(ImGuiKey_A);
    std::vector<ImVec2> green;
    for (const auto& v : canvas->DrawList->VtxBuffer)
        if (v.col == IM_COL32(0, 255, 0, 255)) green.push_back(v.pos);
    REQUIRE(green.size() == 8);
    // With an empty sheet the snap point is the nearest grid intersection.
    const auto& camera = view.editor().sheet().camera;
    const auto grid = view.editor().grid();
    const auto snapped = [&](double mouse, double mid, double world) {
        const auto q = world + (mouse - mid) / camera.scale;
        return std::floor(mid + (std::round(q / grid) * grid - world) * camera.scale);
    };
    CHECK(green[4].x == snapped(io.MousePos.x, (green[0].x + green[2].x) / 2, camera.center.x));
    CHECK(green[0].y == snapped(io.MousePos.y, (green[4].y + green[6].y) / 2, camera.center.y));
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

struct WorkspaceTemp {
    std::filesystem::path dir = std::filesystem::canonical(std::filesystem::temp_directory_path()) /
                                ("kr-workspace-" + std::to_string(std::random_device{}()));
    WorkspaceTemp() { REQUIRE(std::filesystem::create_directory(dir)); }
    ~WorkspaceTemp() { std::error_code ec; std::filesystem::remove_all(dir, ec); }
};

TEST_CASE_METHOD(Workspace, "All schematic palettes meet AA and reopen with the saved canvas modes", "[visual]") {
    using namespace kr;
    const WorkspaceTemp temp;
    const auto path = gui_path_text(temp.dir / "prefs.json");
    GuiUserPrefs prefs;
    std::string error;
    REQUIRE(parse_gui_user_prefs_json("{}", prefs, error));
    CHECK(prefs.canvas == CanvasVisualModes{});
    for (const auto* bad : {R"({"layer_mode":3})", R"({"layer_mode":1.5})", R"({"schematic_theme":8})",
                            R"({"crosshair":1})", R"({"transparent_2d":"no"})", R"({"copper_percent":14})"})
        CHECK_FALSE(parse_gui_user_prefs_json(bad, prefs, error));
    std::set<std::string> names, backgrounds;
    prefs.canvas.crosshair = prefs.canvas.transparent = true;
    prefs.canvas.copper_percent = 32;
    for (const auto& palette : schematic_themes()) {
        CAPTURE(palette.name);
        const auto t = palette.canvas();
        CHECK(names.insert(palette.name).second);
        CHECK(backgrounds.insert(t.canvas_bg.hex()).second);
        CHECK(t.canvas_bg.relative_luminance() < .05);
        for (auto ink : {t.status_ok_fg, t.accent_subtle_fg, t.accent_secondary_fg, t.text_primary,
                         t.accent_primary, t.focus_ring}) {
            CAPTURE(ink.hex());
            CHECK(ink.a == 1);
            CHECK(gui_contrast_ratio(ink, t.canvas_bg) >= 4.5);
            CHECK(gui_contrast_ratio(ink, t.card_elevated_bg) >= 4.5);
        }
        prefs.canvas.cycle();
        REQUIRE(save_gui_user_prefs(path, prefs, error));
        auto restarted = std::make_unique<GuiApp>();
        restarted->initialize({}, path, true);
        CHECK(restarted->canvas_modes() == prefs.canvas);
        ++prefs.canvas.schematic_theme;
    }
    CHECK(names.size() == 8);
}

// Keep the presentation context alive until the app releases its textures.
struct Desktop {
#ifdef __APPLE__
    GLFWwindow* window = nullptr;
    Desktop() {
        if (!GENERATE(false, true)) return;
        if (!glfwInit()) SKIP("No desktop display");
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
        glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
        glfwWindowHint(GLFW_OPENGL_FORWARD_COMPAT, GLFW_TRUE);
        window = glfwCreateWindow(100, 100, "Canvas", nullptr, nullptr);
        if (!window) {
            glfwTerminate();
            SKIP("No OpenGL window for Metal presentation");
        }
        glfwMakeContextCurrent(window);
        kr::gpu2d::desktop_context(window);
    }
    ~Desktop() {
        if (!window) return;
        kr::gpu2d::desktop_context(nullptr);
        glfwDestroyWindow(window);
        glfwTerminate();
    }
#endif
};
struct BoardWorkspace : Desktop, Workspace {};

TEST_CASE_METHOD(BoardWorkspace, "The PCB keyboard cycle leaves picks and the red violation ring intact", "[visual]") {
    using kr::LayerMode;
    REQUIRE(app.open_quick_board("native-front.kicad_pcb"));
    frame();
    click(60, 110);
    const auto& pcb = app.pcb();
    const auto origin = canvas_origin();
    const auto pad = pcb.camera().screen({10500, 9000});
    const auto x = origin.x + static_cast<float>(pad.x), y = origin.y + static_cast<float>(pad.y);
    click(x, y);
    REQUIRE(pcb.selected());
    REQUIRE(pcb.net_id(*pcb.selected()) > 0);
    app.set_drc_markers(pcb.revision(), {{10500, 9000}});
    app.set_drc_markers(pcb.revision() + 1, {});
    const auto geometry = pcb.geometry_key();
    const auto key = [&](ImGuiKey k, bool shift = false) {
        io.AddKeyEvent(ImGuiMod_Shift, shift);
        io.AddKeyEvent(k, true);
        frame();
        io.AddKeyEvent(k, false);
        io.AddKeyEvent(ImGuiMod_Shift, false);
        frame();
        frame();
    };
    const auto count = [&](const char* pane, ImU32 col) {
        int n = 0;
        for (const auto& v : find_pane(pane)->DrawList->VtxBuffer) if (v.col == col) ++n;
        return n;
    };
    key(ImGuiKey_F8);
    REQUIRE(app.canvas_modes().crosshair);
    for (const auto mode : {LayerMode::Dim, LayerMode::Hide, LayerMode::Normal, LayerMode::Dim}) {
        key(ImGuiKey_S, true);
        CHECK(app.canvas_modes().layers == mode);
        CHECK(count("##Board2D", IM_COL32(255, 82, 82, 255)) > 0);
        CHECK(count("##Board2D", IM_COL32(0, 255, 0, 255)) == 8);
        click(x, y);
        CHECK(pcb.geometry_key() == geometry);
        REQUIRE(pcb.selected());
        CHECK(pcb.selected()->kind == kr::GuiPcbKind::Pad);
    }
    key(ImGuiKey_Escape);
    CHECK(app.canvas_modes().layers == LayerMode::Normal);
    tap("##Board2D", "View##PCB");
    REQUIRE_FALSE(context->OpenPopupStack.empty());
    tap(context->OpenPopupStack.back().Window->Name, "Transparent 2D");
    CHECK(app.canvas_modes().transparent);
    click(x, y);
    click(x, y);
    REQUIRE(pcb.selected());
    CHECK(pcb.selected()->kind == kr::GuiPcbKind::Pad);
    app.set_app_mode(kr::GuiAppMode::QuickStart);
    app.set_quick_split_mode(kr::GuiQuickSplitMode::Only2D);
    for (int i = 0; i < 5; ++i) frame();
    const auto center = find_pane("##Quick2DPane")->InnerRect.GetCenter();
    click(center.x, center.y);
    key(ImGuiKey_S, true);
    CHECK(app.canvas_modes().layers == LayerMode::Dim);
    CHECK(count("##Quick2DPane", IM_COL32(255, 82, 82, 255)) > 0);
    CHECK(count("##Quick2DPane", IM_COL32(0, 255, 0, 255)) == 8);
    tap("##Quick2DPane", "View##PCB");
    REQUIRE_FALSE(context->OpenPopupStack.empty());
    tap(context->OpenPopupStack.back().Window->Name, "Active layer");
    REQUIRE(context->OpenPopupStack.Size == 2);
    tap(context->OpenPopupStack.back().Window->Name, "B.Cu");
    click(center.x, center.y);
    key(ImGuiKey_S, true);
    CHECK(app.canvas_modes().layers == LayerMode::Hide);
}

TEST_CASE_METHOD(Workspace, "The schematic toolbar changes only the sheet palette and saves it", "[visual]") {
    const WorkspaceTemp temp;
    const auto path = kr::gui_path_text(temp.dir / "prefs.json");
    app.initialize({}, path, true);
    app.suppress_setup();
    REQUIRE(app.open_quick_board("native-front.kicad_pcb"));
    app.set_app_mode(kr::GuiAppMode::QuickStart);
    frame();
    frame();
    const auto chrome = app.tokens().canvas_bg.hex();
    tap("##QuickHeaderBar", "Schematic Editor");
    tap("Schematic Editor", "##SheetTheme");
    REQUIRE(context->OpenPopupStack.Size >= 2);
    tap(context->OpenPopupStack.back().Window->Name, "Tokyo Night");
    CHECK(app.canvas_modes().schematic_theme == 4);
    CHECK(app.tokens().canvas_bg.hex() == chrome);
    tap("Schematic Editor", "Crosshair (F8)");
    CHECK(app.canvas_modes().crosshair);
    auto restarted = std::make_unique<kr::GuiApp>();
    restarted->initialize({}, path, true);
    CHECK(restarted->canvas_modes() == app.canvas_modes());
    tap("Schematic Editor", "Split PCB Cross-Probe");
    tap("Schematic Editor", "PCB view");
    REQUIRE(context->OpenPopupStack.Size >= 2);
    tap(context->OpenPopupStack.back().Window->Name, "Transparent 2D");
    CHECK(app.canvas_modes().transparent);
}

TEST_CASE_METHOD(Workspace, "Crosshair spans the viewport on physical pixels and creates no item", "[visual]") {
    io.DisplayFramebufferScale = {2, 2};
    ImGui::NewFrame();
    auto& list = *ImGui::GetBackgroundDrawList();
    const auto last = context->LastItemData.ID;
    kr::draw_crosshair(list, {20, 40}, {330, 490}, {123.74f, 88.28f});
    CHECK(context->LastItemData.ID == last);
    REQUIRE(list.VtxBuffer.Size == 8);
    for (const auto& v : list.VtxBuffer) CHECK(v.col == IM_COL32(0, 255, 0, 255));
    CHECK(list.VtxBuffer[0].pos.x == 20);
    CHECK(list.VtxBuffer[0].pos.y == 88);
    CHECK(list.VtxBuffer[2].pos.x == 330);
    CHECK(list.VtxBuffer[2].pos.y == 88.5f);
    CHECK(list.VtxBuffer[4].pos.x == 123.5f);
    CHECK(list.VtxBuffer[4].pos.y == 40);
    CHECK(list.VtxBuffer[6].pos.x == 124);
    CHECK(list.VtxBuffer[6].pos.y == 490);
    ImGui::Render();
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

TEST_CASE_METHOD(Workspace, "At 192 DPI board matches have space below the search field", "[gui_workspace]") {
    REQUIRE(app.open_quick_board("native-front.kicad_pcb"));
    frame();
    click(60, 110);
    io.DisplaySize = {2048, 1400};
    io.FontGlobalScale = 2;
    app.set_dpi_scale(2);
    frame();
    frame();
    const auto field = item("##Board3D", "##BoardSearch");
    const auto panel = find_pane("##Board3D")->InnerRect;
    CHECK(panel.Max.y - field.Max.y >= 2 * field.GetHeight() / 3);
    CHECK(find_pane("##Sidebar")->ScrollMax.y == 0);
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
