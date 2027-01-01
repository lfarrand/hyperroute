// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "gui_hazard_explorer_panel.hpp"
#include "kr/input_sha256.hpp"
#include "test_environment.hpp"
#include "imgui_internal.h"
#include <catch2/catch_test_macros.hpp>
#include <fstream>

namespace {
namespace fs = std::filesystem;
using namespace kr;
using namespace kr::hazard;

struct Dock {
    ImGuiContext* context = ImGui::CreateContext();
    fs::path dir = krtest::create_test_directory(fs::temp_directory_path() /
        ("kr-hazards-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())));
    fs::path path = dir / "board.kicad_pcb";
    GuiDocument doc;
    GuiHazardExplorerPanel panel;

    Dock() {
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = {1500, 1100};
        io.Fonts->AddFontDefault();
        io.Fonts->Build();
        std::ofstream(path) << R"((kicad_pcb (version 20260206) (generator "pcbnew")
           (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
           (net "CLK")
           (segment (start 1 2) (end 2 2) (width 0.05) (layer "F.Cu") (net "CLK"))))";
        doc.open(path);
    }

    ~Dock() {
        ImGui::DestroyContext(context);
        std::error_code ec;
        fs::remove_all(dir, ec);
    }

    void frame() {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize({1450, 1050});
        ImGui::Begin("Board");
        panel.draw(doc, 1400, 1000);
        ImGui::End();
        ImGui::Render();
    }

    void activate(const char* child, const char* action, const char* scope = nullptr) {
        CAPTURE(child, action);
        for (auto* window : context->Windows) {
            if (!window->Active || std::string_view(window->Name).find(child) == std::string_view::npos) continue;
            if (scope) window->IDStack.push_back(window->GetID(scope));
            ImGui::ActivateItemByID(window->GetID(action));
            if (scope) window->IDStack.pop_back();
            frame();
            return;
        }
        FAIL("Dock control unavailable");
    }

    void finish() {
        REQUIRE(panel.pending.valid());
        panel.pending.wait();
        frame();
        INFO(panel.error);
        REQUIRE(panel.error.empty());
    }
};

TEST_CASE_METHOD(Dock, "The dock refreshes snapshots and gates stale or missing reports", "[hazard][897][gui]") {
    frame();
    activate("##HazardExplorer", "Inspect board");
    finish();
    REQUIRE(panel.loaded == doc.revision());
    REQUIRE_FALSE(panel.selected.empty());
    doc.open(path);
    frame();
    CHECK(panel.loaded != doc.revision());
    ImGui::SetClipboardText("invalid");
    activate("##HazardExplorer", "Inspect + clipboard report");
    REQUIRE(panel.pending.valid());
    panel.pending.wait();
    frame();
    CHECK_FALSE(panel.error.empty());
    const auto report = "{\"board_sha256\":\"" + input_sha256(doc.snapshot().design->board) + "\",\"findings\":[]}";
    ImGui::SetClipboardText(report.c_str());
    activate("##HazardExplorer", "Inspect + clipboard report");
    finish();
    CHECK(panel.supplemented);
    CHECK(panel.loaded == doc.revision());
}

TEST_CASE_METHOD(Dock, "Review actions use the live panel and keep replies on their own row", "[hazard][897][gui]") {
    Revision r;
    r.name = "A";
    r.rules["gap"] = {"gap >= 40", {}};
    r.copper["pad"] = {"CLK", "F.Cu", Shape::circle({0, 0}, 30)};
    r.copper["pour"] = {"CLK", "B.Cu", Shape::rect(10, 10, 50, 50)};
    r.copper["wire"] = {"CLK", "F.Cu", Shape::capsule({50, 50}, {80, 80}, 3)};
    r.findings.push_back({"a", Domain::DRC, Severity::Error, "CLK", "R1", "F.Cu", "gap",
                          {-10, -10, 110, 110}, {0, 0}, {100, 100}, 30, 40, "um"});
    r.findings.push_back(r.findings.front());
    r.findings.back().id = "b";
    panel.model.load(r);
    panel.loaded = doc.revision();
    frame();
    REQUIRE(panel.selected == "a");
    activate("##Triage", "Group and filter");
    panel.author = "Sam";
    panel.note = "look";
    activate("##Witness", "Post comment");
    auto& review = panel.model.review();
    REQUIRE(review.at("a").review.comments.size() == 1);
    activate("##Witness", "Reply", "1");
    REQUIRE(panel.parent == "1");
    panel.note = "reply";
    activate("##Witness", "Post comment");
    REQUIRE(review.at("a").review.comments.back().parent == "1");
    activate("##Witness", "Flag for review");
    CHECK(review.at("a").review.flagged);
    panel.flagged_only = true;
    panel.note = "screen";
    activate("##Triage", "Waive all matches");
    REQUIRE(review.at("a").review.status == Status::Waived);
    CHECK(review.at("b").review.status == Status::Open);
    activate("##Triage", "Undo review");
    CHECK(review.at("a").review.status == Status::Open);
    activate("##Triage", "Redo review");
    CHECK(review.at("a").review.status == Status::Waived);
    activate("##Triage", "Copy audit JSON");
    CHECK(std::string(ImGui::GetClipboardText()) == review.audit_json());
    panel.flagged_only = false;
    panel.filters[5] = "Open";
    frame();
    CHECK(panel.selected == "b");
    r.findings.erase(r.findings.begin());
    r.findings.front().located = false;
    panel.model.load(std::move(r));
    frame();
    CHECK(panel.model.fixed().contains("a"));
}
} // namespace
