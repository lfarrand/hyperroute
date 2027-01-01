// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "detour_fixture.hpp"
#include "kr/detour_via_explain.hpp"
#include "kr/gui_enclosure_studio.hpp"
#include "kr/gui_ghost_review.hpp"
#include "kr/gui_schematic_editor.hpp"
#include "test_environment.hpp"

#include "imgui_internal.h"
#include <catch2/catch_test_macros.hpp>

#include <fstream>
#include <thread>

namespace {
using namespace kr;
namespace fs = std::filesystem;

struct SpanPanel {
    fs::path dir = krtest::create_test_directory(fs::temp_directory_path() / "kr-span-panel");
    ImGuiContext* ctx = ImGui::CreateContext();
    GuiDocument board;
    GuiSchematicEditor sheet;
    GuiEnclosureStudio studio;
    GuiGhostReview review{board, sheet, studio};

    SpanPanel() {
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = {1440, 920};
        io.Fonts->AddFontDefault();
        io.Fonts->Build();
        detour_fixture::Sample sample;
        sample.detour();
        sample.loop("B", 9);
        const auto doc = sample.get();
        std::ofstream(dir / "a.kicad_pcb", std::ios::binary) << doc.board;
        std::ofstream(dir / "a.kicad_pro") << *doc.project;
        std::ofstream(dir / "a.kicad_sch", std::ios::binary) << assisted_fixture::sheet(false);
        board.open(dir / "a.kicad_pcb");
        sheet.open(dir / "a.kicad_sch");
    }

    ~SpanPanel() {
        ImGui::DestroyContext(ctx);
        std::error_code ec;
        fs::remove_all(dir, ec);
    }

    void frame() {
        ImGui::NewFrame();
        review.draw(GuiThemeId::Dark);
        ImGui::Render();
    }
};

TEST_CASE_METHOD(SpanPanel, "The route inspector sends only a current swap to Ghost Diff", "[982][gui]") {
    const auto before = review.snapshot();
    review.explain(false, 0, board.revision() + 1);
    frame();
    CHECK_FALSE(ImGui::FindWindowByName("Route explanation"));
    review.explain(false, 0, board.revision());
    do {
        frame();
        std::this_thread::yield();
    } while (!review.explanation());
    const auto& witness = *review.explanation();
    INFO(witness.summary());
    CHECK(witness.net == "A");
    CHECK(review.snapshot() == before);
    auto* window = ImGui::FindWindowByName("Route explanation");
    REQUIRE(window);
    if (witness.replacement) {
        ImGui::ActivateItemByID(window->GetID("Review copper swap"));
        frame();
        CHECK(review.reject());
    }
    CHECK(review.snapshot() == before);
    board.close();
    frame();
    CHECK_FALSE(review.explanation());
}
}  // namespace
