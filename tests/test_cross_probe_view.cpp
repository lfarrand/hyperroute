// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "cross_probe_files.hpp"
#include "gui_schematic_view.hpp"
#include "imgui_internal.h"

namespace {
struct Canvas : probe_test::Files {
    ImGuiContext* context = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    kr::GuiThemeTokens theme = kr::gui_theme_tokens(kr::GuiThemeId::Dark);

    kr::CanvasVisualModes modes;

    Canvas() {
        io.IniFilename = nullptr;
        io.DisplaySize = {1440, 900};
        io.Fonts->AddFontDefault();
        io.Fonts->Build();
    }
    ~Canvas() { ImGui::DestroyContext(context); }

    void frame() {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::Begin("Radio");
        kr::draw_cross_probe(probe, theme, modes);
        ImGui::End();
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

    // Locate the board from its actual child window after layout.
    void click_board(kr::Vec2 position) {
        const auto& camera = probe.pcb().camera();
        const auto pixel = camera.screen(position);
        for (auto* child : context->Windows) {
            if (!child->Active || std::string_view(child->Name).find("##PCB") == std::string_view::npos) continue;
            const auto corner = child->DC.CursorMaxPos;
            click(corner.x + static_cast<float>(pixel.x - camera.size.x),
                  corner.y + static_cast<float>(pixel.y - camera.size.y));
            return;
        }
        FAIL("The PCB pane is absent.");
    }

    void click_pin() {
        auto& sheet = probe.viewer().current();
        sheet.camera = {sheet.pins.at(0).contact, 8};
        frame();
        for (auto* child : context->Windows) {
            if (!child->Active || std::string_view(child->Name).find("##Sheet_") == std::string_view::npos) continue;
            click(child->InnerRect.GetCenter().x, child->DC.CursorMaxPos.y - child->DC.PrevLineSize.y * 0.5f);
            return;
        }
        FAIL("The schematic pane is absent.");
    }

    int vertices(kr::GuiCrossProbe::Color rgb, int alpha) const {
        const auto col = IM_COL32((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, alpha);
        int count = 0;
        for (const auto* list : ImGui::GetDrawData()->CmdLists)
            for (const auto& vertex : list->VtxBuffer)
                if (vertex.col == col) ++count;
        return count;
    }
};

TEST_CASE_METHOD(Canvas, "Cross probe draws the peer in the next frame and clears on reload", "[cross_probe]") {
    frame();
    frame();
    modes.layers = kr::LayerMode::Hide;
    click_board({32000, 10000});
    CHECK_FALSE(probe.focus());
    modes.layers = kr::LayerMode::Dim;
    click_board({32000, 10000});
    REQUIRE(probe.focus());
    modes.layers = kr::LayerMode::Normal;
    frame();
    CHECK(probe.sheet() == 2);
    CHECK(probe.focus()->net == "/Right/SIG");
    const auto rgb = probe.nets().at("/Right/SIG");
    CHECK(vertices(rgb, 255) > 0);
    const auto base = ImGui::ColorConvertFloat4ToU32({theme.accent_secondary_fg.r, theme.accent_secondary_fg.g,
                                                      theme.accent_secondary_fg.b, 1});
    const auto muted = ((base & 255) << 16) | (base & 0xff00) | ((base >> 16) & 255);
    CHECK(vertices(muted, 60) > 0);
    probe.dim = false;
    frame();
    CHECK(vertices(muted, 60) == 0);
    probe.viewer().visit(1);
    click_pin();
    REQUIRE(probe.focus());
    CHECK(probe.focus()->pad == kr::GuiCrossProbe::Pad{0, 0});
    probe.from_pin({2, 0}, true);
    frame();
    CHECK(probe.nets().size() == 2);
    probe.from_pin({2, 1});
    frame();
    CHECK(probe.status() == kr::GuiCrossProbe::Status::Absent);
    probe.from_pin({1, 0});
    frame();
    probe.open(root);
    frame();
    CHECK_FALSE(probe.focus());
    CHECK(vertices(rgb, 255) == 0);
    write(root, "(kicad_sch (uuid blank))");
    probe.open(root);
    frame();
    click_board({32000, 10000});
    CHECK(probe.status() == kr::GuiCrossProbe::Status::Absent);
}
}  // namespace
