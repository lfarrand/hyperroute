// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "assisted_fixture.hpp"
#include "net_preview_fixture.hpp"
#include "test_environment.hpp"
#include "kr/gui_enclosure_studio.hpp"
#include "kr/gui_ghost_review.hpp"
#include "kr/gui_schematic_editor.hpp"
#include "imgui_internal.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace {
using namespace kr;
namespace fs = std::filesystem;
struct NetWindow {
    fs::path dir = krtest::create_test_directory(fs::temp_directory_path() / "kr-net-984");
    fs::path file = dir / "rail.kicad_pcb";
    GuiDocument doc;
    GuiSchematicEditor editor;
    GuiEnclosureStudio studio;
    GuiGhostReview review{doc, editor, studio};
    ImGuiContext* context = ImGui::CreateContext();
    NetWindow() {
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = {1440, 920};
        io.Fonts->AddFontDefault();
        io.Fonts->Build();
        std::ofstream(file, std::ios::binary) << net_fixture::board;
        std::ofstream(dir / "rail.kicad_pro", std::ios::binary) << net_fixture::project;
        std::ofstream(dir / "rail.kicad_sch", std::ios::binary) << assisted_fixture::sheet(false);
        doc.open(file);
        editor.open(dir / "rail.kicad_sch");
    }
    ~NetWindow() {
        ImGui::DestroyContext(context);
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    void frame(const char* window = nullptr, const char* command = nullptr) {
        if (window) {
            auto* panel = ImGui::FindWindowByName(window);
            REQUIRE(panel);
            ImGui::ActivateItemByID(panel->GetID(command));
        }
        ImGui::NewFrame();
        review.draw(GuiThemeId::Dark);
        ImGui::Render();
    }
    void check() {
        auto& inputs = review.inputs();
        const auto frozen = inputs.limits.net_preview;
        REQUIRE(frozen);
        inputs.limits = assisted_fixture::project();
        inputs.limits.net_preview = frozen;
        inputs.limits.paths.clear();
        inputs.decks.fill(inputs.limits.models(review.snapshot()).spice_deck);
        inputs.loads.fill("U3 0.1");
        frame("Review AI edit", "Check on CPU");
        INFO(review.message());
        REQUIRE(review.preview());
        REQUIRE(review.preview()->can_accept());
        CHECK(review.preview()->delta().before.at("dielectric_um") == 600);
        CHECK(review.preview()->delta().after.at("dielectric_um") == 620);
    }
};

TEST_CASE_METHOD(NetWindow, "Only reviewed net bytes can enter the document history", "[item984][gui]") {
    const auto original = review.snapshot();
    auto params = net_fixture::sweep();
    if (GENERATE(false, true)) params.neck_um = 180;
    review.open_net("VDD", params);
    frame();
    REQUIRE_FALSE(doc.dirty());
    SECTION("Cancel") {
        frame("Selected net", "Cancel");
        CHECK_FALSE(doc.can_undo());
    }
    SECTION("Reject") {
        frame("Selected net", "Review changes");
        check();
        frame("Review AI edit", "Reject");
        CHECK_FALSE(doc.can_undo());
    }
    SECTION("Reopen the same board") {
        frame("Selected net", "Review changes");
        check();
        doc.open(file);
        CHECK_FALSE(review.accept());
        CHECK_FALSE(doc.can_undo());
    }
    SECTION("Apply and undo") {
        frame("Selected net", "Review changes");
        check();
        frame("Review AI edit", "Apply");
        INFO(review.message());
        REQUIRE(doc.can_undo());
        REQUIRE(review.snapshot().pcb != original.pcb);
        CHECK(review.snapshot().sha256() == review.preview()->delta().after_sha256);
        if (krtest::environment("KR_NET_PREVIEW_KICAD") == "1") {
            const auto cwd = fs::current_path();
            std::ofstream(dir / "applied.kicad_pcb", std::ios::binary) << review.snapshot().pcb;
            fs::copy_file(dir / "rail.kicad_pro", dir / "applied.kicad_pro");
            fs::current_path(dir);
            const int status = std::system("kicad-cli pcb drc --severity-all --exit-code-violations "
                                           "--format json -o applied.json applied.kicad_pcb");
            fs::current_path(cwd);
            REQUIRE(status == 0);
            std::ifstream in(dir / "applied.json");
            const std::string report{std::istreambuf_iterator<char>(in), {}};
            CHECK(report.find("\"violations\": []") != std::string::npos);
            CHECK(report.find("\"unconnected_items\": []") != std::string::npos);
        }
        frame("Review AI edit", "Undo");
        CHECK_FALSE(doc.can_undo());
    }
    CHECK(review.snapshot().sha256() == original.sha256());
    CHECK(review.snapshot().pcb == original.pcb);
    CHECK_FALSE(doc.dirty());
}
} // namespace
