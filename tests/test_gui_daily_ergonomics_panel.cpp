// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "gui_app.hpp"
#include "imgui_internal.h"
#include "test_environment.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <fstream>

namespace {
namespace fs = std::filesystem;
using Catch::Approx;

struct Desktop {
    fs::path dir = krtest::create_test_directory(fs::temp_directory_path() / "hr-daily-panel");
    ImGuiContext* context = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    kr::GuiApp app;
    std::function<void()> draw = [this] { app.render_frame(); };
    Desktop() {
        io.IniFilename = nullptr;
        io.ConfigMacOSXBehaviors = false;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        io.DisplaySize = {1440, 920};
        io.Fonts->AddFontDefault();
        io.Fonts->Build();
        app.initialize({}, {}, false);
        app.set_app_mode(kr::GuiAppMode::AllOptions);
    }
    ~Desktop() {
        ImGui::DestroyContext(context);
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    void frame() {
        app.sync_theme();
        ImGui::NewFrame();
        draw();
        ImGui::Render();
    }
    void click(ImVec2 p) {
        io.AddMousePosEvent(p.x, p.y);
        frame();
        io.AddMouseButtonEvent(0, true);
        frame();
        io.AddMouseButtonEvent(0, false);
        frame();
        frame();
    }
    void key(ImGuiKey k, ImGuiKey mod = ImGuiKey_None) {
        if (mod) io.AddKeyEvent(mod, true);
        io.AddKeyEvent(k, true);
        frame();
        io.AddKeyEvent(k, false);
        if (mod) io.AddKeyEvent(mod, false);
        frame();
        frame();
    }
    void type(const char* value) {
        CAPTURE(value);
        frame();
        REQUIRE(io.WantTextInput);
        io.AddInputCharactersUTF8(value);
        frame();
        frame();
    }
    ImGuiWindow* window(std::string_view name) {
        for (auto* w : context->Windows)
            if (w->Active && std::string_view(w->Name).find(name) != name.npos) return w;
        return nullptr;
    }
    ImRect item(const char* pane, const char* label) {
        CAPTURE(pane, label);
        auto* w = window(pane);
        REQUIRE(w);
        context->NavWindow = w;
        context->NavId = w->GetID(label);
        frame();
        REQUIRE(context->NavIdIsAlive);
        return ImGui::WindowRectRelToAbs(w, w->NavRectRel[ImGuiNavLayer_Main]);
    }
    void tap(const char* pane, const char* label) { click(item(pane, label).GetCenter()); }
    void board(const std::string& extra = {}) {
        const auto file = dir / "daily.kicad_pcb";
        std::ofstream(file) << R"((kicad_pcb (version 20260206) (generator pcbnew)
          (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
          (net 1 "N")
          (gr_rect (start 0 0) (end 40 40) (stroke (width 0.05) (type default)) (layer "Edge.Cuts"))
          (footprint "R" (layer "F.Cu") (at 10.05 10)
            (property "Reference" "R1") (property "Value" "1k")
            (pad "1" smd rect (at 1 0 90) (size 0.6 0.4) (layers "F.Cu") (net "N")))
          (footprint "R" (layer "F.Cu") (at 30 10)
            (property "Reference" "R10") (property "Value" "10k")
            (pad "1" smd circle (at 0 0) (size 1 1) (layers "F.Cu") (net "N")))
          (footprint "R" (layer "F.Cu") (at 30 30)
            (property "Reference" "R2") (property "Value" "2k"))
          (segment (start 30 10) (end 11.05 10) (width 0.25) (layer "F.Cu") (net "N"))
        )" << extra << ")";
        std::ofstream(dir / "daily.kicad_pro") << R"({"board":{"design_settings":{"rules":{"min_clearance":0.1}}}})";
        std::ofstream(dir / "daily.kicad_dru") << "(version 1)";
        REQUIRE(app.open_quick_board(kr::gui_path_text(file)));
        frame();
        click({60, 110});
        REQUIRE(window("##Board2D"));
    }
    void select() {
        const auto fit = item("##Board2D", "Fit");
        const auto pad = app.pcb().camera().screen({11050, 10000});
        click({window("##Board2D")->WorkRect.Min.x + static_cast<float>(pad.x),
               fit.Max.y + ImGui::GetStyle().ItemSpacing.y + static_cast<float>(pad.y)});
        REQUIRE(app.pcb().selected());
    }
};

TEST_CASE_METHOD(Desktop, "Desktop Quick-Place uses the local footprint and rejects a collision", "[daily_panel]") {
    board();
    const auto library = dir / "Capacitor_SMD.pretty";
    fs::create_directory(library);
    std::ofstream(library / "C_0402_1005Metric.kicad_mod") << R"((footprint "C_0402_1005Metric"
        (layer "F.Cu") (attr smd)
        (property "Reference" "REF**" (at 0 -2) (layer "F.SilkS"))
        (property "Value" "old" (at 0 2) (layer "F.Fab"))
        (pad "1" smd rect (at -0.5 0) (size 0.3 0.4) (layers "F.Cu" "F.Mask"))
        (pad "2" smd rect (at 0.5 0) (size 0.3 0.4) (layers "F.Cu" "F.Mask"))))";
    key(ImGuiKey_P, ImGuiMod_Ctrl);
    REQUIRE(window("Quick-Place"));
    type("bad part");
    key(ImGuiKey_Enter);
    REQUIRE(window("Quick-Place"));
    CHECK(app.pcb().board().footprints.size() == 3);
    key(ImGuiKey_Escape);
    key(ImGuiKey_P, ImGuiMod_Ctrl);
    type("100nF 0402 50V");
    key(ImGuiKey_R, ImGuiMod_Ctrl);
    CHECK_FALSE(window("Rotate"));
    key(ImGuiKey_Enter);
    REQUIRE_FALSE(window("Quick-Place"));
    const auto& view = app.pcb().board();
    REQUIRE(view.footprints.size() == 4);
    const auto* added = view.find_footprint("C1");
    REQUIRE(added);
    CHECK(added->value == "100nF");
    CHECK(added->pads.size() == 2);
    CHECK(view.raw_text.find("50V") != std::string::npos);
    key(ImGuiKey_P, ImGuiMod_Ctrl);
    type("100nF 0402");
    key(ImGuiKey_Enter);
    REQUIRE(window("Quick-Place"));
    key(ImGuiKey_Escape);
    tap("##SidebarScroll", "Undo");
    CHECK(view.footprints.size() == 3);
}

TEST_CASE_METHOD(Desktop, "Desktop value drafts step in natural order in both directions", "[daily_panel]") {
    board();
    const auto& view = app.pcb().board();
    const auto original = view.raw_text;
    key(ImGuiKey_E, ImGuiMod_Ctrl);
    tap("Edit values", "Select all");
    key(ImGuiKey_Enter);
    type("A");
    key(ImGuiKey_Tab);
    type("B");
    key(ImGuiKey_Tab);
    type("C");
    key(ImGuiKey_Tab, ImGuiMod_Shift);
    type("BB");
    key(ImGuiKey_Tab);
    CHECK(view.raw_text == original);
    key(ImGuiKey_Enter);
    REQUIRE_FALSE(window("Edit values"));
    CHECK(view.find_footprint("R1")->value == "A");
    CHECK(view.find_footprint("R2")->value == "BB");
    CHECK(view.find_footprint("R10")->value == "C");
    const auto edited = view.raw_text;
    tap("##SidebarScroll", "Undo");
    CHECK(view.raw_text == original);
    tap("##SidebarScroll", "Redo");
    CHECK(view.raw_text == edited);
    select();
    key(ImGuiKey_E, ImGuiMod_Ctrl);
    key(ImGuiKey_Enter);
    type("discard");
    key(ImGuiKey_Escape);
    CHECK(view.raw_text == edited);
}

TEST_CASE_METHOD(Desktop, "Desktop rotation previews the pad and trace and cancels or commits once", "[daily_panel]") {
    board();
    const auto& view = app.pcb().board();
    const auto original = view.raw_text;
    key(ImGuiKey_R, ImGuiMod_Ctrl);
    key(ImGuiKey_Escape);
    select();
    key(ImGuiKey_R, ImGuiMod_Ctrl);
    type("37.5");
    REQUIRE(view.footprints.front().rotation_deg == Approx(37.5));
    key(ImGuiKey_Tab);
    REQUIRE_FALSE(io.WantTextInput);
    key(ImGuiKey_RightArrow);
    key(ImGuiKey_DownArrow);
    CHECK(view.footprints.front().position_um.x == Approx(10100));
    CHECK(view.footprints.front().position_um.y == Approx(10100));
    CHECK(view.segments.front().end_um.x == Approx(view.footprints.front().pads.front().position_um.x).margin(.001));
    key(ImGuiKey_Escape);
    CHECK(view.raw_text == original);
    key(ImGuiKey_R, ImGuiMod_Ctrl);
    type("4x#");
    key(ImGuiKey_Enter);
    REQUIRE(window("Rotate"));
    key(ImGuiKey_Escape);
    key(ImGuiKey_R, ImGuiMod_Ctrl);
    type("-22.5deg");
    key(ImGuiKey_Enter);
    REQUIRE_FALSE(window("Rotate"));
    CHECK(view.footprints.front().rotation_deg == Approx(-22.5));
    tap("##SidebarScroll", "Undo");
    CHECK(view.raw_text == original);
}

TEST_CASE_METHOD(Desktop, "A schematic shortcut places the specified local symbol with its ratings", "[daily_panel]") {
    kr::GuiSchematicView view;
    draw = [&] {
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("Editor");
        view.render(app.tokens());
        ImGui::End();
    };
    frame();
    tap("Editor", "Schematic Editor");
    key(ImGuiKey_P, ImGuiMod_Ctrl);
    type("4.7uH 4020 10%");
    key(ImGuiKey_Enter);
    auto* canvas = window("##EditSheet");
    REQUIRE(canvas);
    click(canvas->InnerRect.GetCenter());
    const auto& objects = view.editor().objects();
    REQUIRE(objects.size() == 1);
    CHECK(objects.front().reference == "L1");
    CHECK(objects.front().value == "4.7uH");
    CHECK(objects.front().footprint == "Inductor_SMD:L_Coilcraft_XAL4020-XXX");
    CHECK(view.editor().document().files().begin()->second.find("10%") != std::string::npos);
}

TEST_CASE_METHOD(Desktop, "Measurement fields never submit partial input", "[daily_panel]") {
    kr::MeasurementFields fields;
    double value = 8;
    draw = [&] {
        ImGui::SetNextWindowSize({500, 250});
        ImGui::Begin("Guard");
        fields.input("Length", value, "mm");
        ImGui::End();
    };
    frame();
    for (auto bad : {"4x#", "12mm extra", "35ps", "NaN", "Inf", ""}) {
        CAPTURE(bad);
        tap("Guard", "Length");
        key(ImGuiKey_A, ImGuiMod_Ctrl);
        if (*bad) type(bad);
        else key(ImGuiKey_Backspace);
        key(ImGuiKey_Enter);
        CHECK_FALSE(fields.valid());
        CHECK(value == 8);
    }
    tap("Guard", "Length");
    key(ImGuiKey_A, ImGuiMod_Ctrl);
    type("1250um");
    key(ImGuiKey_Enter);
    CHECK(fields.valid());
    CHECK(value == 1.25);
}
TEST_CASE_METHOD(Desktop, "The rotation card blocks a move into a keepout", "[daily_panel]") {
    board(R"((zone (layer "F.Cu") (keepout (tracks not_allowed) (pads not_allowed))
              (polygon (pts (xy 9.5 8.5) (xy 10.6 8.5) (xy 10.6 9.5) (xy 9.5 9.5)))))");
    select();
    const auto& view = app.pcb().board();
    const auto original = view.raw_text;
    key(ImGuiKey_R, ImGuiMod_Ctrl);
    type("90");
    key(ImGuiKey_Enter);
    CHECK(window("Rotate"));
    CHECK(view.raw_text == original);
    key(ImGuiKey_Escape);
    CHECK(view.raw_text == original);
}

TEST_CASE_METHOD(Desktop, "A focused board search owns the editing shortcuts", "[daily_panel]") {
    board();
    tap("##Board3D", "##BoardSearch");
    type("R1");
    for (auto k : {ImGuiKey_P, ImGuiKey_E, ImGuiKey_R}) {
        key(k, ImGuiMod_Ctrl);
        CHECK(io.WantTextInput);
        CHECK_FALSE(window("Quick-Place"));
        CHECK_FALSE(window("Edit values"));
        CHECK_FALSE(window("Rotate"));
    }
}

TEST_CASE_METHOD(Desktop, "Option steppers keep invalid drafts separate from the number", "[daily_panel]") {
    kr::MeasurementFields fields;
    kr::GuiOptionSpec spec;
    spec.unit = "um";
    spec.id = "grid_um";
    double value = 100;
    ImVec2 plus;
    draw = [&] {
        ImGui::SetNextWindowSize({500, 250});
        ImGui::Begin("Option");
        ImGui::SetNextItemWidth(320);
        fields.option(spec, value);
        plus = ImGui::GetItemRectMin();
        plus.x += 4;
        plus.y += 4;
        ImGui::End();
    };
    frame();
    click(plus);
    CHECK(value == 110);
    tap("Option", "##Dbl");
    type("4x#");
    key(ImGuiKey_Enter);
    REQUIRE_FALSE(fields.valid());
    CHECK(value == 110);
    tap("Option", "##Dbl");
    key(ImGuiKey_A, ImGuiMod_Ctrl);
    type("0.5mm");
    key(ImGuiKey_Enter);
    CHECK(value == 500);
    CHECK(fields.valid());
}
TEST_CASE_METHOD(Desktop, "Integer measurements reject fractions and overflow before conversion", "[daily_panel]") {
    kr::MeasurementFields fields;
    int voltage = 1200;
    draw = [&] {
        ImGui::SetNextWindowSize({500, 250});
        ImGui::Begin("Voltage");
        fields.integer("Supply", voltage, "mV");
        ImGui::End();
    };
    frame();
    for (auto text : {"20.5", "2147483648", "-2147483649", "15mV extra", "5V"}) {
        tap("Voltage", "Supply");
        key(ImGuiKey_A, ImGuiMod_Ctrl);
        type(text);
        key(ImGuiKey_Enter);
        if (fields.valid()) break;
        CHECK(voltage == 1200);
    }
    CHECK(voltage == 5000);
}
}  // namespace
