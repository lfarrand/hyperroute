// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/gui_ghost_review.hpp"
#include "kr/gui_enclosure_studio.hpp"
#include "kr/gui_pcb.hpp"
#include "kr/gui_schematic_editor.hpp"
#include "optimizer_fixture.hpp"

#include "imgui_internal.h"
#include <catch2/catch_test_macros.hpp>
#include <fstream>
#include <random>

namespace {
using namespace kr;
namespace fs = std::filesystem;

struct ReplayWindow {
    fs::path dir = fs::temp_directory_path() / ("review-" + std::to_string(std::random_device{}()));
    GuiDocument document;
    GuiSchematicEditor sheet;
    GuiEnclosureStudio studio;
    GuiGhostReview review{document, sheet, studio};
    GuiPcb pcb;
    ImGuiContext* context = ImGui::CreateContext();
    ReplayWindow() {
        REQUIRE(fs::create_directory(dir));
        const auto base = optimizer_fixture::board();
        const auto project = optimizer_fixture::project();
        std::ofstream(dir / "board.kicad_pcb", std::ios::binary) << base.pcb;
        std::ofstream(dir / "board.kicad_sch", std::ios::binary) << base.schematic;
        std::ofstream(dir / "board.kicad_pro", std::ios::binary) << project.project_json;
        document.open(dir / "board.kicad_pcb");
        sheet.open(dir / "board.kicad_sch");
        pcb.load(document.snapshot(), true);
        pcb.resize({900, 700});
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = {1440, 1000};
        io.Fonts->AddFontDefault();
        io.Fonts->Build();
        review.request_optimization(optimizer_fixture::options(pareto::Goal::CloseRemainingOpens));
        auto& inputs = review.inputs();
        inputs.limits = project;
        inputs.decks[0] = project.models(base).spice_deck;
        inputs.loads[0] = "U1 0.4 U2 0.3";
    }
    ~ReplayWindow() {
        ImGui::DestroyContext(context);
        fs::remove_all(dir);
    }
    void frame(const std::string& button = {}) {
        if (!button.empty()) {
            auto* window = ImGui::FindWindowByName("Review AI edit");
            REQUIRE(window);
            ImGui::ActivateItemByID(window->GetID(button.c_str()));
        }
        ImGui::NewFrame();
        review.draw(GuiThemeId::Dark);
        ImGui::Begin("PCB");
        review.overlay(pcb, {}, GuiThemeId::Dark);
        ImGui::End();
        ImGui::Render();
    }
};

TEST_CASE_METHOD(ReplayWindow, "912 inspect and revise an optimizer path on the canvas", "[912][gui]") {
    const auto original = review.snapshot();
    const auto digest = original.sha256();
    frame();
    frame("Compare copies");
    REQUIRE(review.gallery());
    CAPTURE(review.gallery()->refusals);
    REQUIRE_FALSE(review.gallery()->front.empty());
    const auto c = review.gallery()->front.front();
    frame();
    frame("Preview path " + std::to_string(c.path + 1));
    REQUIRE(review.replay());
    frame();
    frame("Previous");
    CHECK_FALSE(review.accept());
    frame("Previous");
    CHECK_FALSE(review.accept());
    frame("Next");
    frame("Revise this decision");
    CHECK(review.snapshot().sha256() == digest);
    auto part = c.replay->scrub(1)->callout->records.front().replacement;
    const auto item = parse_kicad_sexpr(part);
    const auto* at = item.find("at");
    REQUIRE(at);
    auto moved = [&](const std::string& pos) {
        return std::string(part).replace(at->byte_start, at->byte_end - at->byte_start, pos);
    };
    CHECK_FALSE(review.revise({moved("(at 25 25)")}));
    REQUIRE_FALSE(review.replay()->conflicts().empty());
    CHECK(review.replay()->conflicts().front().step_index == 2);
    frame();
    CHECK_FALSE(review.accept());
    CHECK(review.snapshot().sha256() == digest);
    const auto& x = at->items[1];
    part.replace(x.byte_start, x.byte_end - x.byte_start, std::to_string(at->number_at(1) + .05));
    REQUIRE(review.revise({part}));
    const auto final = review.replay()->scrub(2)->pcb;
    REQUIRE(final != c.edit.replacement);
    frame();
    CHECK(review.snapshot().sha256() == digest);
    SECTION("Commit and undo one revision") {
        frame("Accept");
        CHECK(review.snapshot().pcb == final);
        frame("Undo");
        CHECK(review.snapshot() == original);
        CHECK(review.snapshot().sha256() == digest);
        CHECK_FALSE(document.can_undo());
    }
    SECTION("Preserve an unrelated board change") {
        auto user = assisted_fixture::replace(original.pcb, "Output", "Connector");
        document.apply_placement(read_kicad_pcb(user), document.revision());
        CHECK_FALSE(review.accept());
        frame();
        frame("Check with current board");
        frame();
        REQUIRE(review.accept());
        CHECK(review.snapshot().pcb == assisted_fixture::replace(final, "Output", "Connector"));
        REQUIRE(review.undo());
        CHECK(review.snapshot().pcb == user);
    }
    SECTION("Reject") {
        frame("Reject");
        CHECK_FALSE(review.replay());
        CHECK(review.snapshot() == original);
    }
}
} // namespace
