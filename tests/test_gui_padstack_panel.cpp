// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "gui_padstack_editor.hpp"
#include "imgui_internal.h"
#include <catch2/catch_test_macros.hpp>

namespace {
struct Window {
    ImGuiContext* previous = ImGui::GetCurrentContext();
    ImGuiContext* context = ImGui::CreateContext();
    kr::PadstackPanel panel;

    Window() {
        ImGui::SetCurrentContext(context);
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = {1200, 2500};
        io.Fonts->AddFontDefault();
        io.Fonts->Build();
    }
    ~Window() {
        ImGui::DestroyContext(context);
        ImGui::SetCurrentContext(previous);
    }
    void frame() {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize({1100, 2400});
        panel.draw();
        ImGui::Render();
    }
    void activate(const char* label) {
        CAPTURE(label);
        auto* window = ImGui::FindWindowByName("Padstack editor");
        REQUIRE(window);
        ImGui::ActivateItemByID(window->GetID(label));
        frame();
        frame();
    }
};
} // namespace

TEST_CASE("Native padstack window requires review and explicit approval to update", "[hrpad][gui]") {
    Window w;
    auto& panel = w.panel;
    panel.draw();
    const auto original = panel.form;
    auto board = std::string(R"((kicad_pcb (version 20260206) (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
        (footprint "post" (layer "F.Cu") (at 5 7) (property "Reference" "J1") )") +
                 kr::hrpad_property(original, "1") + R"( (pad "1" thru_hole circle (at 0 0) )" +
                 kr::hrpad_geometry(original) + ")))";
    panel.model = kr::GuiPadstackEditor(original, {{"board", board}});
    panel.open = true;
    ++panel.form.revision;
    panel.form.layers.front().paste_ppm = 500000;
    w.frame();
    CHECK(ImGui::GetDrawData()->TotalVtxCount > 0);
    w.activate("Verify current boards");
    CHECK(panel.message.starts_with("No padstack violations"));
    w.activate("Update section");
    CHECK(panel.model.draft().revision == 2);
    w.activate("Undo edit");
    CHECK(panel.form == original);
    w.activate("Redo edit");
    CHECK(panel.form.revision == 2);
    w.activate("Preview all changes");
    REQUIRE(panel.model.review());
    CHECK(panel.model.library().boards().at("board") == board);
    w.activate("Approve this diff");
    CHECK(panel.model.library().boards().at("board") != board);
    w.activate("Roll back update");
    CHECK(panel.model.library().boards().at("board") == board);
    w.activate("Load inputs and limits");
    CHECK_FALSE(panel.message.empty());
    w.activate("New library");
    CHECK(panel.model.library().boards().empty());
}
