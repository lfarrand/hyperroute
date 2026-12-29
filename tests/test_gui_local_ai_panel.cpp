// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "gui_app.hpp"
#include "imgui_internal.h"
#include "kr/gui_telemetry_tokens.hpp"
#include "kr/ai_project_memory.hpp"

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <thread>

namespace {
using namespace kr;
namespace fs = std::filesystem;

TEST_CASE("Local AI controls have visible text and boundaries", "[gui_local_ai_panel]") {
    for (auto theme : {GuiThemeId::Light, GuiThemeId::Dark}) {
        GuiAppearancePrefs prefs;
        if (theme == GuiThemeId::Light) prefs.builtin_preset = GuiThemePresetId::Light;
        for (bool contrast : {false, true}) {
            const auto t = gui_telemetry::resolve_tokens(prefs, theme, {contrast, true});
            CHECK(t.text_px >= 12);
            CHECK(gui_telemetry::contrast_ratio(t.text, t.hud_solid) >= 4.5);
            CHECK(gui_telemetry::contrast_ratio(t.parameter, t.hud_solid) >= 3);
        }
    }
}

TEST_CASE("The copilot shortcut toggles through a focused text field", "[gui_local_ai_panel]") {
    auto* ctx = ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {1440, 920};
    io.Fonts->AddFontDefault();
    io.Fonts->Build();
    GuiApp app;
    app.initialize({}, {}, false);
    auto frame = [&] {
        app.sync_theme();
        ImGui::NewFrame();
        app.render_frame();
        ImGui::Render();
    };
    frame();
    io.AddKeyEvent(ImGuiMod_Ctrl, true);
    io.AddKeyEvent(ImGuiKey_K, true);
    frame();
    frame();
    auto* drawer = ImGui::FindWindowByName("Local copilot");
    REQUIRE(drawer);
    CHECK(drawer->Active);
    io.AddKeyEvent(ImGuiKey_K, false);
    io.AddKeyEvent(ImGuiMod_Ctrl, false);
    frame();
    CHECK(ctx->ActiveId == drawer->GetID("##Question"));
    io.AddKeyEvent(ImGuiMod_Ctrl, true);
    frame();
    io.AddKeyEvent(ImGuiKey_K, true);
    frame();
    frame();
    CHECK_FALSE(drawer->Active);
    ImGui::DestroyContext(ctx);
}

struct Workspace {
    fs::path root = fs::temp_directory_path() /
        ("hr-panel-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::path path = root / "example.kicad_pcb";
    Workspace() { REQUIRE(fs::create_directory(root)); }
    ~Workspace() { std::error_code ec; fs::remove_all(root, ec); }
};

TEST_CASE_METHOD(Workspace, "Hygiene preview is private, stale-safe and one document edit", "[gui_local_ai_panel]") {
    std::ofstream(path) << R"((kicad_pcb (version 20240108) (generator "test")
      (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
      (net 1 "DATA")
      (footprint "pkg" (layer "F.Cu") (at 10 10) (property "Reference" "U1") (property "Value" "A")
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "DATA")))
      (footprint "pkg" (layer "F.Cu") (at 20 10) (property "Reference" "U2") (property "Value" "B")
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "DATA")))
      (segment (start 10 10) (end 20 10) (width 0.25) (layer "F.Cu") (net 1))
      (via (at 20 10) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))))";
    GuiDocument doc;
    doc.open(path);
    GuiPcb view;
    view.load(doc.snapshot(), true);
    GuiLocalAiPanel panel;
    panel.sync(doc, view);
    CHECK_FALSE(panel.apply(doc));
    CHECK_FALSE(panel.undo(doc));
    CHECK_FALSE(panel.preview(doc, view, panel.findings()));
    const auto initial = doc.snapshot();
    bool ok = false;
    for (std::size_t i = 0; i < panel.findings() && !ok; ++i) ok = panel.preview(doc, view, i);
    INFO(panel.status());
    REQUIRE(ok);
    REQUIRE_FALSE(doc.preview());
    REQUIRE_FALSE(doc.dirty());
    SECTION("revision changed even though bytes are identical") {
        doc.open(path);
        CHECK_FALSE(panel.apply(doc));
        CHECK_FALSE(doc.dirty());
    }
    SECTION("undo restores the exact saved design") {
        REQUIRE(panel.apply(doc));
        CHECK(doc.dirty());
        CHECK(read_kicad_pcb(doc.snapshot().design->board).vias.empty());
        CHECK_FALSE(panel.apply(doc));
        REQUIRE(panel.undo(doc));
        const auto restored = doc.snapshot();
        CHECK(restored.design->board == initial.design->board);
        CHECK(restored.design->project == initial.design->project);
        CHECK(restored.design->rules == initial.design->rules);
        CHECK_FALSE(doc.dirty());
        CHECK_FALSE(doc.can_undo());
    }
}

// A one-page text PDF, with offsets calculated from the actual byte stream.
std::string page(const std::string& part) {
    std::ostringstream pdf, offsets;
    pdf << "%PDF-1.4\n";
    int number = 0;
    auto add = [&](const std::string& body) {
        offsets << std::setfill('0') << std::setw(10) << pdf.tellp() << " 00000 n \n";
        pdf << ++number << " 0 obj\n" << body << "\nendobj\n";
    };
    add("<< /Type /Catalog /Pages 2 0 R >>");
    add("<< /Type /Pages /Count 1 /Kids [3 0 R] >>");
    add("<< /Type /Page /Parent 2 0 R /Resources << /Font << /F1 4 0 R >> >> "
        "/MediaBox [0 0 220 220] /Contents 5 0 R >>");
    add("<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>");
    const auto text = "BT /F1 12 Tf 12 20 Td (" + part + " pin table) Tj ET";
    add("<< /Length " + std::to_string(text.size()) + " >>\nstream\n" + text + "\nendstream");
    auto start = pdf.tellp();
    pdf << "xref\n0 6\n0000000000 65535 f \n" << offsets.str()
        << "trailer\n<< /Size 6 /Root 1 0 R >>\nstartxref\n" << start << "\n%%EOF\n";
    return pdf.str();
}

TEST_CASE_METHOD(Workspace, "PDF drops require a matching selected part and reloadable evidence", "[gui_local_ai_panel]") {
    std::ifstream input("native-front.kicad_pcb");
    std::string board{std::istreambuf_iterator<char>(input), {}};
    board.insert(board.find("(property \"Reference\" \"U1\""), "(property \"Value\" \"AMP42\") ");
    std::ofstream(path) << board;
    GuiDocument doc;
    doc.open(path);
    GuiPcb view;
    view.load(doc.snapshot(), true);
    auto* ctx = ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {1440, 920};
    io.Fonts->AddFontDefault();
    io.Fonts->Build();
    GuiLocalAiPanel panel;
    std::optional<BoardSearchHit> hit;
    auto frame = [&] {
        ImGui::NewFrame();
        panel.render(doc, view, hit, GuiThemeId::Dark, 50, true);
        ImGui::Render();
    };
    auto run = [&](const std::string& part) {
        auto file = root / "test sheet.PDF";
        std::ofstream(file, std::ios::binary) << page(part);
        panel.drop(file);
        frame();
        auto end = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        while (panel.status().starts_with("Indexing") && std::chrono::steady_clock::now() < end) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            frame();
        }
    };
    run("AMP42");
    CHECK(panel.status().starts_with("Select one fitted IC"));
    hit.emplace().target.primary_index = 1;
    run("UNRELATED");
    INFO(panel.status());
    CHECK_FALSE(fs::exists(root / ".hyperroute-memory.json"));
    if (panel.status().find("No module named 'pypdf'") != std::string::npos ||
        panel.status().starts_with("This build has no local Python")) {
        ImGui::DestroyContext(ctx);
        SKIP("Optional PDF reader unavailable");
    }
    REQUIRE(panel.status().starts_with("PDF text does not identify"));
    run("AMP42");
    INFO(panel.status());
    REQUIRE(panel.status() == "Indexed test sheet.PDF -> bound to U1");
    ai_memory::ProjectMemoryStore memory(root);
    memory.reload();
    CHECK(memory.json().find("AMP42 pin table") != std::string::npos);
    panel.toggle();
    frame();
    panel.toggle();
    frame();
    frame();
    io.AddInputCharactersUTF8("U1");
    frame();
    io.AddKeyEvent(ImGuiKey_Enter, true);
    frame();
    io.AddKeyEvent(ImGuiKey_Enter, false);
    frame();
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (panel.transcript()->state() == ai_copilot::TurnState::Streaming && std::chrono::steady_clock::now() < end) {
        std::this_thread::yield();
        frame();
    }
    const auto& transcript = *panel.transcript();
    INFO(transcript.buffer());
    REQUIRE(transcript.state() == ai_copilot::TurnState::Finished);
    REQUIRE(transcript.buffer().find("[datasheet:AMP42#p1]") != std::string::npos);
    bool saw_net = false, saw_page = false;
    for (std::size_t i = 0; i < transcript.citations().size(); ++i) {
        REQUIRE(panel.follow(i, doc, view, hit));
        REQUIRE(hit);
        if (transcript.citations()[i].id == "RETURN") {
            saw_net = true;
            CHECK(hit->kind == BoardObjectKind::Net);
            CHECK(hit->target.position_um.y == 10000);
        }
        if (transcript.citations()[i].page == 1) {
            saw_page = true;
            CHECK(hit->label == "U1");
        }
    }
    CHECK(saw_net);
    CHECK(saw_page);
    doc.open(path);
    CHECK_FALSE(panel.follow(0, doc, view, hit));
    CHECK_FALSE(doc.dirty());
    ImGui::DestroyContext(ctx);
}
} // namespace
