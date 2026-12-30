// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "gui_app.hpp"
#include "imgui_internal.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <stdexcept>
#include <thread>

namespace {

using namespace kr;

std::shared_ptr<const GuiSearchPage> wait_for_page(const GuiBoardSearch& search, std::uint64_t revision) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    while (std::chrono::steady_clock::now() < deadline) {
        if (auto page = search.page(revision)) return page;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    throw std::runtime_error("Search did not publish a page");
}

TEST_CASE("Invalid coordinate filters clear matches and identify the bad term", "[gui_board_search]") {
    GuiDocument doc;
    doc.open("native-front.kicad_pcb");
    GuiBoardSearch search;
    search.load(doc.snapshot());
    search.search({"x:abc..def"});
    auto page = wait_for_page(search, doc.revision());
    CHECK(page->result.hits.empty());
    CHECK(page->error.find("x:abc..def") != std::string::npos);
    search.search({"y:0..20mm"});
    CHECK(wait_for_page(search, doc.revision())->error.empty());
}

TEST_CASE("Live search cancels edits and rejects retained pages across reload", "[gui_board_search]") {
    GuiDocument doc;
    doc.open("native-front.kicad_pcb");
    GuiBoardSearch search;
    search.load(doc.snapshot());
    const auto first = doc.snapshot();
    const auto revision = doc.revision();
    const auto blank = wait_for_page(search, revision);
    REQUIRE(blank->error.empty());
    CHECK(blank->result.hits.empty());
    search.load(doc.snapshot());
    CHECK(search.page(revision) == blank);

    const std::string text = "cat:pin layer:F.Cu net:SENSE x:10mm..11mm y:350mil..360mil";
    for (std::size_t i = 0; i < text.size(); ++i) search.search({text.substr(0, i + 1)});
    const auto page = wait_for_page(search, revision);
    REQUIRE(page->error.empty());
    CHECK(page->index == blank->index);
    CHECK(page->result.query_generation == blank->result.query_generation + text.size());
    CHECK(page->result.hits == page->index->search_linear({text}).hits);
    REQUIRE(page->result.hits.size() == 1);
    const auto hit = search.select(*page, 0, revision);
    REQUIRE(hit);
    CHECK(hit->kind == BoardObjectKind::Pin);
    CHECK(hit->target.primary_index == 1);
    CHECK(hit->target.secondary_index == 0);
    CHECK_FALSE(search.select(*page, 1, revision));
    CHECK_FALSE(search.page(revision + 1));
    CHECK_FALSE(search.select(*page, 0, revision + 1));

    search.search({"nothing_with_this_name"});
    CHECK_FALSE(search.select(*page, 0, revision));
    CHECK(wait_for_page(search, revision)->result.hits.empty());
    search.search({text});
    doc.open("native-front.kicad_pcb");
    search.load(doc.snapshot());
    CHECK_FALSE(search.page(revision));
    CHECK_FALSE(search.select(*page, 0, revision));
    const auto reload = wait_for_page(search, doc.revision());
    search.load(first);
    CHECK(search.page(doc.revision()) == reload);
    REQUIRE(reload->index != page->index);
    REQUIRE(reload->result.hits.size() == 1);
    CHECK(reload->result.hits.front().revision_id == doc.revision());
    CHECK_FALSE(search.select(*page, 0, doc.revision()));
}

TEST_CASE("Live search resolves duplicate references by identity and recovers after invalid input",
          "[gui_board_search]") {
    GuiBoardSearch search;
    auto bad = std::make_shared<GuiDesign>();
    bad->board = "(kicad_pcb";
    search.load({1, bad});
    CHECK_FALSE(wait_for_page(search, 1)->error.empty());
    auto design = std::make_shared<GuiDesign>();
    design->board = R"((kicad_pcb (version 20260206)
        (layers (0 "F.Cu" signal) (2 "B.Cu" signal))
        (footprint "A" (layer "F.Cu") (at 5 7) (property "Reference" "J1"))
        (footprint "B" (layer "F.Cu") (at 5 7) (property "Reference" "J1"))))";
    search.load({2, design});
    search.search({"cat:reference J1"});
    const auto page = wait_for_page(search, 2);
    REQUIRE(page->error.empty());
    REQUIRE(page->result.hits.size() == 2);
    const auto a = search.select(*page, 0, 2);
    const auto b = search.select(*page, 1, 2);
    REQUIRE(a);
    REQUIRE(b);
    CHECK(a->object_key < b->object_key);
    CHECK(a->target.primary_index != b->target.primary_index);
}

struct SearchWorkspace {
    ImGuiContext* context = ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    GuiApp app;

    SearchWorkspace() {
        io.IniFilename = nullptr;
        io.DisplaySize = {1440, 920};
        io.Fonts->AddFontDefault();
        io.Fonts->Build();
        app.initialize({}, {}, false);
        app.set_app_mode(GuiAppMode::AllOptions);
    }

    ~SearchWorkspace() { ImGui::DestroyContext(context); }

    void frame() {
        app.sync_theme();
        ImGui::NewFrame();
        app.render_frame();
        ImGui::Render();
    }

    ImGuiWindow* find_pane(const char* pane) {
        for (auto* child : context->Windows)
            if (child->Active && std::string_view(child->Name).find(pane) != std::string_view::npos)
                return child;
        return nullptr;
    }

    ImRect item(const char* pane, const char* label) {
        CAPTURE(pane, label);
        auto* window = find_pane(pane);
        REQUIRE(window);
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

    void open(const char* file) {
        frame();
        click(60, 110);                         // Local board
        tap("##SidebarScroll", "##BoardFile");  // File name
        io.AddInputCharactersUTF8(file);
        frame();
        tap("##SidebarScroll", "Open");
        REQUIRE_FALSE(app.pcb().layers().empty());
    }

    void select_first(const char* query) {
        tap("##Board3D", "##BoardSearch");
        io.AddInputCharactersUTF8(query);
        frame();
        // Allow the worker to publish, without a performance assertion.
        for (int attempt = 0; attempt < 100 && !app.board_hit(); ++attempt) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            frame();
            if (auto* matches = find_pane("##BoardMatches")) {
                click(matches->WorkRect.Min.x + 24.0f, matches->WorkRect.Min.y + 8.0f);
            }
        }
        REQUIRE(app.board_hit());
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
};

TEST_CASE_METHOD(SearchWorkspace, "A live result focuses the pad and reload clears the inspector",
                 "[gui_board_search]") {
    open("native-front.kicad_pcb");
    select_first("cat:pin net:SENSE x:10..11");
    CHECK(app.board_hit()->kind == BoardObjectKind::Pin);
    CHECK(app.board_hit()->target.primary_index == 1);
    CHECK(app.board_hit()->target.secondary_index == 0);
    CHECK(app.pcb().camera().center.x == 10500);
    CHECK(app.pcb().camera().center.y == 9000);
    tap("##SidebarScroll", "Reload");
    CHECK_FALSE(app.board_hit());
}

TEST_CASE_METHOD(SearchWorkspace, "Search distinguishes a part, a net and a keepout in the canvas",
                 "[gui_board_search]") {
    open("native-stackup-vias-zones.kicad_pcb");
    SECTION("Back layer part") {
        select_first("cat:part U1");
        CHECK(app.board_hit()->kind == BoardObjectKind::Part);
        CHECK(app.board_hit()->target.primary_index == 1);
        CHECK(app.pcb().layers()[app.pcb().active()] == "B.Cu");
    }
    SECTION("Net across layers") {
        select_first("cat:net SIG");
        CHECK(app.board_hit()->kind == BoardObjectKind::Net);
        CHECK(app.board_hit()->label == "SIG");
    }
    SECTION("Keepout") {
        select_first("cat:rule keepout");
        CHECK(app.board_hit()->kind == BoardObjectKind::Rule);
        CHECK(app.board_hit()->target.primary_index == 1);
        CHECK(app.pcb().camera().center.x == 16500);
    }
    click(700, 450);
    CHECK_FALSE(app.board_hit());
}

}  // namespace
