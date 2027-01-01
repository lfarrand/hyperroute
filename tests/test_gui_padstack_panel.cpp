// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "gui_padstack_editor.hpp"
#include "imgui_internal.h"
#include <catch2/catch_test_macros.hpp>
#include <fstream>
#include <chrono>
#include "gui_runner.hpp"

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

TEST_CASE("The native library audit reads local releases and clears a failed result", "[hrpad][gui][903]") {
    namespace fs = std::filesystem;
    const auto root =
        fs::temp_directory_path() /
        ("gui-lib-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    REQUIRE(fs::create_directory(root));
    struct Cleanup {
        fs::path dir;
        ~Cleanup() {
            std::error_code ec;
            fs::remove_all(dir, ec);
        }
    } clean{root};
    fs::create_directory(root / "project");
    fs::create_directory(root / "release");
    std::ofstream(root / "release" / "body.step") << "model";
    std::string clipboard;
    Window w;
    auto& platform = ImGui::GetPlatformIO();
    platform.Platform_ClipboardUserData = &clipboard;
    platform.Platform_SetClipboardTextFn = [](ImGuiContext* context, const char* text) {
        *static_cast<std::string*>(context->PlatformIO.Platform_ClipboardUserData) = text;
    };
    auto& panel = w.panel;
    panel.open = true;
    panel.release_directory = kr::gui_path_text(root / "release");
    panel.project_directories = kr::gui_path_text(root / "project");
    panel.model_index = "eac2f40a-4aaf-475b-9966-dcb310f6846f body.step";
    w.frame();
    w.activate("Central Library Governance");
    REQUIRE(panel.governance);
    for (int mode = 0; mode < 3; ++mode) {
        panel.report_format = mode;
        w.activate("Check project libraries");
        CHECK(panel.audit_result.find("missing") != std::string::npos);
        CHECK(panel.audit_result.find("body.step") != std::string::npos);
        w.activate("Copy report");
        CHECK(clipboard == panel.audit_result);
    }
    panel.model_index += "\n" + panel.model_index;
    w.activate("Check project libraries");
    CHECK(panel.audit_result.empty());
    CHECK(panel.message.find("UUID") != std::string::npos);
    w.activate("Central Library Governance");
    REQUIRE_FALSE(panel.governance);
    for (auto& layer : panel.form.layers) {
        layer.height_nm = 1400000;
        layer.chamfer_nm = 250000;
    }
    w.activate("Update section");
    w.activate("Copy KiCad binding and geometry");
    CHECK(panel.message.find("roundrect") != std::string::npos);
    CHECK(clipboard.find("(chamfer_ratio ") != std::string::npos);
}
