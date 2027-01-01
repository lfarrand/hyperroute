// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "gui_app.hpp"
#include "assisted_fixture.hpp"
#include "kr/ai_remediation_loop.hpp"
#include "test_environment.hpp"
#include <future>
#include <iostream>
#include "kr/ai_command_bar_actions.hpp"
#include "gui_ai_engineering.hpp"
#include "gui_ai_worker.hpp"
#include "gui_pdf_fixture.hpp"
#include "kr/input_sha256.hpp"
#include "kr/ai_hrpack_bundle.hpp"
#include <algorithm>
#include "imgui_internal.h"
#include "kr/gui_telemetry_tokens.hpp"
#include "kr/ai_project_memory.hpp"

#include <atomic>
#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <random>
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

TEST_CASE("The copilot shortcut leaves a focused text field active", "[gui_local_ai_panel]") {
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
    CHECK(drawer->Active);
    CHECK(ctx->ActiveId == drawer->GetID("##Question"));
    ImGui::DestroyContext(ctx);
}

struct Workspace {
    static fs::path unique_root() {
        static std::atomic<std::uint64_t> seq{0};
        static const std::uint64_t nonce = [] {
            std::random_device rd;
            return (static_cast<std::uint64_t>(rd()) << 32) ^ static_cast<std::uint64_t>(rd());
        }();
        const auto id = seq.fetch_add(1, std::memory_order_relaxed);
        const auto ticks = static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
        return fs::canonical(fs::temp_directory_path()) /
            ("hr-panel-" + std::to_string(nonce) + "-" + std::to_string(ticks) + "-" + std::to_string(id));
    }
    fs::path root = unique_root();
    fs::path path = root / "example.kicad_pcb";
    Workspace() { REQUIRE(fs::create_directory(root)); }
    ~Workspace() { std::error_code ec; fs::remove_all(root, ec); }
};

TEST_CASE_METHOD(Workspace, "Hygiene preview stays private without DRC ERC and SI", "[gui_local_ai_panel]") {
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
    SECTION("A cleanup must go through the same review") {
        const auto sheet_path = root / "example.kicad_sch";
        std::ofstream(sheet_path) << kr::assisted_fixture::sheet(false);
        GuiSchematicEditor editor;
        editor.open(sheet_path);
        GuiEnclosureStudio studio;
        GuiGhostReview review(doc, editor, studio);
        panel.bind_review(review);
        bool ready = false;
        for (std::size_t i = 0; i < panel.findings() && !ready; ++i) ready = panel.preview(doc, view, i);
        REQUIRE(ready);
        CHECK_FALSE(panel.apply(doc));
        CHECK_FALSE(panel.undo(doc));
        CHECK(review.reject());
        CHECK_FALSE(doc.dirty());
    }
    SECTION("a DFM audit cannot authorize a copper edit") {
        CHECK(panel.status().find("DRC, ERC and SI unavailable") != std::string::npos);
        CHECK_FALSE(panel.apply(doc));
        CHECK_FALSE(panel.undo(doc));
        const auto restored = doc.snapshot();
        CHECK(restored.design->board == initial.design->board);
        CHECK(restored.design->project == initial.design->project);
        CHECK(restored.design->rules == initial.design->rules);
        CHECK_FALSE(doc.dirty());
        CHECK_FALSE(doc.can_undo());
    }
}

const std::string power_board = R"((kicad_pcb (version 20260206) (generator "pcbnew")
 (general (thickness 1.6))
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (1 "F.Mask" user) (3 "B.Mask" user) (5 "F.SilkS" user) (35 "F.Fab" user) (25 "Edge.Cuts" user))
 (setup (pad_to_mask_clearance 0))
 (net 1 "VIN") (net 2 "SW") (net 3 "GND") (net 4 "OPEN")
 (footprint "Buck" (layer "F.Cu") (at 20 10)
   (property "Reference" "U1" (at 0 -2) (layer "F.SilkS") (hide yes))
   (property "Value" "BX4508" (at 0 -2) (layer "F.Fab") (hide yes))
   (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu" "F.Mask") (net "VIN"))
   (pad "2" smd rect (at 0 4) (size 1 1) (layers "F.Cu" "F.Mask") (net "GND"))
   (pad "4" smd rect (at 2 2) (size 1 1) (layers "F.Cu" "F.Mask") (net "SW")))
 (footprint "Bypass" (layer "F.Cu") (at 10 10)
   (property "Reference" "C1" (at 0 -2) (layer "F.SilkS") (hide yes))
   (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu" "F.Mask") (net "VIN"))
   (pad "2" smd rect (at 0 4) (size 1 1) (layers "F.Cu" "F.Mask") (net "GND")))
 (footprint "Choke" (layer "F.Cu") (at 28 12)
   (property "Reference" "L1" (at 0 -2) (layer "F.SilkS") (hide yes))
   (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu" "F.Mask") (net "SW")))
 (footprint "Header" (layer "F.Cu") (at 12 20)
   (property "Reference" "J1" (at 0 -2) (layer "F.SilkS") (hide yes))
   (pad "1" thru_hole circle (at 0 0) (size 1.5 1.5) (drill 0.8) (layers "*.Cu" "*.Mask") (net "OPEN"))
   (pad "2" thru_hole circle (at 8 0) (size 1.5 1.5) (drill 0.8) (layers "*.Cu" "*.Mask") (net "OPEN")))
 (segment (start 10 10) (end 20 10) (width 0.3) (layer "F.Cu") (net "VIN"))
 (segment (start 20 14) (end 10 14) (width 0.3) (layer "F.Cu") (net "GND"))
 (segment (start 22 12) (end 28 12) (width 0.3) (layer "F.Cu") (net "SW"))
 (gr_rect (start 4 4) (end 34 26) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
)
)";

struct Frame {
    ImGuiContext* ctx = ImGui::CreateContext();
    std::optional<BoardSearchHit> hit;
    Frame() {
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = {1440, 920};
        io.Fonts->AddFontDefault();
        io.Fonts->Build();
    }
    ~Frame() { ImGui::DestroyContext(ctx); }
    void render(GuiLocalAiPanel& panel, GuiDocument& doc, GuiPcb& view) {
        ImGui::NewFrame();
        panel.render(doc, view, hit, GuiThemeId::Dark, 50, true);
        ImGui::Render();
    }
};

TEST_CASE_METHOD(Workspace, "Copilot selection handles a missing zone outline or unindexed reference",
                 "[gui_local_ai_panel]") {
    auto board = power_board;
    board.insert(board.find("(gr_rect"), R"(
 (zone (net "GND") (layer "F.Cu") (name "Return")
   (connect_pads (clearance 0.3)) (min_thickness 0.2)
   (polygon (pts (xy 6 18) (xy 10 18) (xy 10 24) (xy 6 24))))
 )");
    std::ofstream(path, std::ios::binary) << board;
    GuiDocument doc;
    doc.open(path);
    GuiPcb view;
    view.load(doc.snapshot(), true);
    view.resize({800, 600});
    view.fit();
    GuiLocalAiPanel panel;
    panel.sync(doc, view);

    // Simulate incomplete canvas data after indexing. The normal loader skips
    // empty polygons. Only this test owns and modifies the non-const view.
    auto& canvas = const_cast<KiCadPcb&>(view.board());
    SECTION("A selected zone without an outline has no jump target") {
        view.pick(view.camera().screen({8000, 21000}));
        REQUIRE(view.selected());
        REQUIRE(view.selected()->kind == GuiPcbKind::Zone);
        auto& outline = canvas.zones.at(view.selected()->index).outline_um;
        REQUIRE_FALSE(outline.empty());
        outline.clear();
        REQUIRE_NOTHROW(panel.sync(doc, view));
        CHECK(panel.selection_facts().find("Net GND · Layer F.Cu") != std::string::npos);
        CHECK(panel.selection_facts().find("Location unavailable") != std::string::npos);
    }
    SECTION("An unindexed reference cannot supply a measurement scope") {
        view.pick(view.camera().screen(canvas.footprints.at(1).pads.at(1).position_um));
        REQUIRE(view.selected());
        REQUIRE(view.selected()->kind == GuiPcbKind::Pad);
        canvas.footprints.at(view.selected()->index).reference = "C404";
        REQUIRE_NOTHROW(panel.sync(doc, view));
        CHECK(panel.selection_facts().find("C404 (ambiguous)") != std::string::npos);
        panel.ask("inspect_pad_fanout");
        const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (panel.transcript()->state() == ai_copilot::TurnState::Streaming && std::chrono::steady_clock::now() < end) {
            panel.poll();
            std::this_thread::yield();
        }
        CHECK(panel.status().find("Select one component") != std::string::npos);
    }
}

TEST_CASE_METHOD(Workspace, "Instant facts follow the physical pad and expire before retry or close", "[gui_local_ai_panel]") {
    std::ofstream(path, std::ios::binary) << power_board;
    GuiDocument doc;
    doc.open(path);
    GuiPcb view;
    view.load(doc.snapshot(), true);
    view.resize({800, 600});
    view.fit();
    GuiLocalAiPanel panel;
    BoardSearchHit hit;
    hit.revision_id = hit.target.revision_id = doc.revision();
    hit.target.kind = BoardObjectKind::Pin;
    hit.target.primary_index = 0;
    hit.target.secondary_index = 0;
    panel.sync(doc, view, hit);
    CHECK(panel.selection_facts().find("U1 · Pin 1 · Net VIN") != std::string::npos);
    view.pick(view.camera().screen(view.board().footprints.at(1).pads.at(1).position_um));
    panel.sync(doc, view, hit);
    INFO(panel.selection_facts());
    CHECK(panel.selection_facts().find("C1 · Pin 2 · Net GND") != std::string::npos);
    CHECK(panel.selection_facts().find("U1.2") != std::string::npos);
    CHECK(panel.selection_facts().find("F.Cu") != std::string::npos);
    CHECK(panel.selection_facts().find("Rules") != std::string::npos);
    CHECK(panel.transcript()->state() == ai_copilot::TurnState::Idle);
    panel.ask("Which net is U1 pin 4 on?");
    REQUIRE(panel.transcript()->state() == ai_copilot::TurnState::Finished);
    CHECK(panel.transcript()->buffer() == "SW");
    panel.ask("Count vias on GND");
    CHECK(panel.transcript()->buffer() == "0");
    panel.ask("Which net is X1 pin 9 on?");
    CHECK(panel.transcript()->buffer() == "Pin not found.");
    panel.ask("inspect_pad_fanout");
    doc.open(path);
    REQUIRE_THROWS(panel.sync(doc, view));
    CHECK_FALSE(panel.transcript());
    CHECK(panel.selection_facts().empty());
    view.load(doc.snapshot(), true);
    panel.sync(doc, view, hit);
    REQUIRE(panel.transcript());
    CHECK(panel.selection_facts().starts_with("Select a pad"));
    panel.ask("U1");
    doc.close();
    panel.sync(doc, view);
    panel.poll();
    CHECK_FALSE(panel.transcript());
    CHECK(panel.selection_facts().empty());
    CHECK(panel.findings() == 0);
}

TEST_CASE_METHOD(Workspace, "Board facts stay scoped on large boards with repeated and unconnected pins", "[gui_local_ai_panel]") {
    auto board = power_board;
    std::string nets;
    for (int i = 5; i <= 5000; ++i)
        nets += "(net " + std::to_string(i) + " \"N" + std::to_string(i) + "\")\n";
    board.insert(board.find("(footprint"), nets);
    board.insert(board.find("(gr_rect"), R"(
 (via (at 30 20) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net "N4999"))
 )");
    board.insert(board.find("(pad \"4\""), R"(
   (pad "1" smd rect (at 0 2) (size 1 1) (layers "F.Cu" "F.Mask") (net "GND"))
   (pad "3" smd rect (at 0 6) (size 1 1) (layers "F.Cu" "F.Mask"))
   )");
    std::ofstream(path, std::ios::binary) << board;
    GuiDocument doc;
    doc.open(path);
    GuiPcb view;
    view.load(doc.snapshot(), true);
    GuiLocalAiPanel panel;
    const auto memory = root / ".hyperroute-memory.json";
    std::ofstream(memory) << "{";
    REQUIRE_THROWS(panel.sync(doc, view));
    CHECK_FALSE(panel.transcript());
    CHECK(panel.findings() == 0);
    CHECK(panel.selection_facts().empty());
    REQUIRE(fs::remove(memory));
    panel.sync(doc, view);
    REQUIRE(panel.transcript());
    panel.ask("Which net is U1 pin 1 on?");
    CHECK(panel.transcript()->buffer() == "Ambiguous pin. Select a physical pad.");
    panel.ask("Which net is U1 pin 3 on?");
    CHECK(panel.transcript()->buffer() == "Pin has no net.");
    panel.ask("Count vias on N5000");
    CHECK(panel.transcript()->buffer() == "0");
    panel.ask("Count vias on N5001");
    CHECK(panel.transcript()->buffer() == "Net not found.");
    view.resize({800, 600});
    view.fit();
    view.pick(view.camera().screen({30000, 20000}));
    panel.sync(doc, view);
    CHECK(panel.selection_facts().find("Net N4999 · Layer F.Cu · B.Cu") != std::string::npos);
    panel.ask("Count vias on N4999");
    CHECK(panel.transcript()->buffer() == "1");
    view.pick(view.camera().screen({15000, 10000}));
    panel.sync(doc, view);
    CHECK(panel.selection_facts().find("Net VIN · Layer F.Cu") != std::string::npos);
    panel.ask("impedance");
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (panel.transcript()->state() == ai_copilot::TurnState::Streaming && std::chrono::steady_clock::now() < end) {
        panel.poll();
        std::this_thread::yield();
    }
    CHECK(panel.transcript()->buffer().find("Z0 unavailable") != std::string::npos);
}

TEST_CASE_METHOD(Workspace, "Native sandbox worker streams and accepts Esc cancellation", "[gui_local_ai_panel]") {
    std::ofstream(path, std::ios::binary) << power_board;
    GuiDocument doc;
    doc.open(path);
    GuiPcb view;
    view.load(doc.snapshot(), true);
    GuiLocalAiHost host;
    host.worker_path = gui_path(KR_NATIVE_WORKER);
    host.fixture_mode = true;
    GuiLocalAiPanel panel(host);
    panel.initialize(root / "prefs");
    panel.sync(doc, view);
    REQUIRE_FALSE(panel.verified());
    CHECK(panel.active_pack().empty());  // Fixture capability is not a usable model.
    auto report = panel.self_test();
    REQUIRE(report.probes.size() == 3);
    REQUIRE(report.outcome == local_ai_manager::Outcome::Degraded);
    panel.ask("Which net is U1 pin 1 on?");
    REQUIRE(panel.transcript()->state() == ai_copilot::TurnState::Finished);
    CHECK(panel.transcript()->buffer() == "VIN");
    panel.ask("U1");
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (panel.transcript()->state() == ai_copilot::TurnState::Streaming && std::chrono::steady_clock::now() < end) {
        panel.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    INFO(panel.status());
    CHECK(panel.transcript()->buffer().find(input_sha256(power_board)) != std::string::npos);
    panel.ask("VIN");
    Frame frame;
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
    frame.render(panel, doc, view);
    CHECK(panel.transcript()->state() == ai_copilot::TurnState::Cancelled);
    panel.ask("GND");
    while (panel.transcript()->state() == ai_copilot::TurnState::Streaming && std::chrono::steady_clock::now() < end) {
        panel.poll();
        std::this_thread::yield();
    }
    REQUIRE(panel.transcript()->state() == ai_copilot::TurnState::Finished);
    CHECK(panel.transcript()->buffer() == "{\"board_sha256\":\"" + input_sha256(power_board) + "\"}");
    CHECK(panel.self_test().outcome == local_ai_manager::Outcome::Degraded);
    for (int i = 0; i < 12; ++i) {
        panel.ask("inspect_pad_fanout");
        panel.stop();
        CHECK(panel.self_test().outcome == local_ai_manager::Outcome::Degraded);
    }
}

TEST_CASE("A worker without inference cannot pass the production self-test", "[gui_cl]") {
    gui_ai::Worker worker(gui_path(KR_NATIVE_WORKER), false);
    if (!worker.caps.llamacpp && !worker.caps.onnxruntime) {
        const auto report = worker.test();
        REQUIRE(report.outcome != local_ai_manager::Outcome::Pass);
        REQUIRE_FALSE(report.probes.empty());
        CHECK(report.probes.front().reason.find("No inference runtime") != std::string::npos);
    }
}

TEST_CASE_METHOD(Workspace, "Quick Start citation fits before centering U4", "[gui_cl]") {
    auto board = power_board;
    board.replace(board.find("U1"), 2, "U4");
    std::ofstream(path) << board;
    GuiDocument doc;
    doc.open(path);
    GuiPcb view;
    view.load(doc.snapshot(), true);
    GuiLocalAiPanel panel;
    panel.sync(doc, view);
    panel.ask("U4");
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (panel.transcript()->state() == ai_copilot::TurnState::Streaming && std::chrono::steady_clock::now() < end) {
        panel.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    REQUIRE(panel.transcript()->buffer().find("[ref:U4]") != std::string::npos);
    std::optional<BoardSearchHit> hit;
    REQUIRE(panel.follow(0, doc, view, hit));
    REQUIRE(panel.wants_board());
    REQUIRE(hit);
    view.resize({800, 600});
    panel.focus_after_resize(view);
    CHECK(view.camera().scale > .001);
    CHECK(std::abs(view.camera().center.x - 20000) < .01);
    CHECK(std::abs(view.camera().center.y - 10000) < .01);
    CHECK_FALSE(view.draw_order().empty());
}

TEST_CASE_METHOD(Workspace, "Import verified binary HRPK0001 including multi-chunk weights", "[gui_cl]") {
    const auto source = root / "source", archive = root / "test.hrpack";
    fs::create_directory(source);
    std::size_t bytes = 0;
    SECTION("small") { bytes = 32; }
    SECTION("over two MiB") { bytes = (2u << 20) + 1; }
    std::ofstream(source / "model.gguf", std::ios::binary) << std::string(bytes, 'x');
    std::string pinned;
    ai_hrpack::create_hrpack(source, archive,
        {"Test", "1", "Fast4B", {"GGUF"}, "MIT", "test", true, true, 65536},
        [&](auto, auto data) { pinned = data; return std::string(64, '\xaa'); });
    GuiLocalAiHost host;
    host.verify = [&](auto id, auto data, auto hex) {
        return id == "test" && data == pinned && hex == std::string(128, 'a');
    };
    GuiLocalAiPanel panel(host);
    panel.initialize(root / "prefs", gui_path(KR_NATIVE_WORKER));
    const auto dest = root / "local-ai" / "bundles" / input_sha256(pinned) / "model.gguf";
    GuiLocalAiPanel untrusted;
    untrusted.initialize(root / "prefs", gui_path(KR_NATIVE_WORKER));
    CHECK_FALSE(untrusted.install(archive, true));
    CHECK_FALSE(fs::exists(dest));
    std::fstream patch(archive, std::ios::in | std::ios::out | std::ios::binary);
    patch.seekp(-1, std::ios::end);
    patch.put('y').flush();
    CHECK_FALSE(panel.install(archive));
    CHECK_FALSE(fs::exists(dest));
    patch.seekp(-1, std::ios::end);
    patch.put('x');
    patch.close();
    REQUIRE_FALSE(panel.install(archive));
    CHECK(panel.active_pack().empty());
    CHECK(fs::file_size(dest) == bytes);
    CHECK(panel.status().find("Ed25519 and SHA-256 verified") != std::string::npos);
    GuiLocalAiPanel reopened(host);
    reopened.initialize(root / "prefs", gui_path(KR_NATIVE_WORKER));
    REQUIRE_FALSE(reopened.install(archive));
    std::fstream(dest, std::ios::binary | std::ios::in | std::ios::out).put('z');
    CHECK_FALSE(reopened.install(archive));
    CHECK(reopened.status().find("SHA-256 mismatch") != std::string::npos);
}

TEST_CASE_METHOD(Workspace, "Compressed datasheet rows resolve to live PDF pages", "[gui_local_ai_panel]") {
    std::ofstream(path) << power_board;
    GuiDocument doc;
    doc.open(path);
    GuiPcb view;
    view.load(doc.snapshot(), true);
    Frame frame;
    GuiLocalAiPanel panel;
    frame.hit.emplace().target.primary_index = 0;
    frame.hit->revision_id = frame.hit->target.revision_id = doc.revision();
    auto file = root / "sheet.pdf";
    std::ofstream(file, std::ios::binary) << file_bytes(tree(compressed, "/Filter /FlateDecode"));
    panel.drop(file);
    const auto index_end = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    do {
        frame.render(panel, doc, view);
        if (panel.status().starts_with("Indexing")) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (panel.status().starts_with("Indexing") && std::chrono::steady_clock::now() < index_end);
    INFO(panel.status());
    REQUIRE(panel.status().starts_with("Indexed"));
    ai_memory::ProjectMemoryStore memory(root);
    memory.reload();
    for (auto text : {"BX4508", "1 VIN Power", "VIN -0.3 42 V", "theta_JA 36.5"})
        CHECK(memory.json().find(text) != std::string::npos);
    panel.ask("U1");
    const auto ask_end = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (panel.transcript()->state() == ai_copilot::TurnState::Streaming && std::chrono::steady_clock::now() < ask_end) {
        frame.render(panel, doc, view);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    const auto& cites = panel.transcript()->citations();
    INFO(panel.transcript()->buffer());
    auto found = std::ranges::find(cites, 2u, &ai_copilot::Citation::page);
    REQUIRE(found != cites.end());
    REQUIRE(panel.follow(static_cast<std::size_t>(found - cites.begin()), doc, view, frame.hit));
    frame.render(panel, doc, view);
    frame.render(panel, doc, view);
    CHECK_FALSE(frame.ctx->OpenPopupStack.empty());
    const auto rating = std::ranges::find(cites, 4u, &ai_copilot::Citation::page);
    REQUIRE(rating != cites.end());
    const auto index = static_cast<std::size_t>(rating - cites.begin());
    REQUIRE(panel.follow(index, doc, view, frame.hit));
    const auto digest = input_sha256(file_bytes(tree(compressed, "/Filter /FlateDecode")));
    std::ofstream(root / (digest + ".pdf"), std::ios::binary) << "changed";
    CHECK_FALSE(panel.follow(index, doc, view, frame.hit));
}

TEST_CASE_METHOD(Workspace, "Board tools and engineering workflows use the live revision", "[gui_local_ai_panel]") {
    std::ofstream(path, std::ios::binary) << power_board;
    GuiDocument doc;
    doc.open(path);
    gui_ai::Engineering e;
    e.reset(doc.snapshot(), read_kicad_pcb(power_board));
    REQUIRE_THROWS(e.run(2));
    REQUIRE_THROWS(e.run(3));
    e.select("C1", "GND", 0);
    e.run(2);
    CHECK(e.result.starts_with("C1"));
    REQUIRE_THROWS(e.run(1));
    e.select("U1", "GND", 0);
    e.reference.reference_net = "GND";
    e.reference.reference_layer = 1;
    REQUIRE_THROWS(e.run(1));
    e.select("U1", "VIN", 9);
    REQUIRE_THROWS(e.run(3));
    e.select("U1", "VIN", 0);
    e.reference.reference_net = "GND";
    e.reference.reference_layer = 9;
    REQUIRE_THROWS(e.run(1));
    CHECK_FALSE(e.verified);
    CHECK(e.result.empty());
    REQUIRE_THROWS(e.run(0));
    e.stage.input_cap = "C1";
    e.stage.inductor = "L1";
    e.stage.vin_net = "VIN";
    e.stage.sw_net = "SW";
    e.reference.reference_layer = 1;
    e.stage.gnd_net = e.reference.reference_net = "GND";
    e.run(0);
    INFO(e.result);
    REQUIRE(e.verified);
    CHECK(e.result.starts_with("40 mm"));
    e.run(1);
    REQUIRE(e.verified);
    CHECK(e.result.find("1 split") != std::string::npos);
    for (int i : {2, 3, 4}) {
        e.run(i);
        CHECK_FALSE(e.detail.empty());
    }
    gui_ai::Engineering shared;
    shared.reset(doc.snapshot(), read_kicad_pcb(power_board));
    shared.select("J1", "OPEN", -1);
    REQUIRE_THROWS(shared.red_team());
    shared.select("J1", "OPEN", -1, Vec2{20000, 20000});
    shared.red_team();
    REQUIRE(shared.review);
    REQUIRE_FALSE(shared.review->findings.empty());
    CHECK(shared.review->findings.front().evidence.at.x_um == 20000);
    shared.select("J1", "OPEN", -1, Vec2{20000, 21000});
    CHECK_FALSE(shared.review);
    CHECK(shared.checks.empty());
    REQUIRE_THROWS(shared.red_team());
    e.red_team();
    REQUIRE(e.review);
    CHECK(e.review->findings.size() == 8);
    using D = ai_workflows::Discipline;
    CHECK(e.checks.at(D::PowerTree).detail.starts_with("1 of 1"));
    CHECK(e.checks.at(D::DecouplingPlacement).detail.find("10 mm") != std::string::npos);
    CHECK(e.checks.at(D::BomAndObsolescence).detail.starts_with("4 of 4"));
    CHECK_FALSE(e.checks.contains(D::CrystalStartupMargin));
    auto clock = power_board;
    for (auto pos = clock.find("\"SW\""); pos != std::string::npos; pos = clock.find("\"SW\""))
        clock.replace(pos, 4, "\"CLK\"");
    clock.replace(clock.find("\"L1\""), 4, "\"J2\"");
    gui_ai::Engineering other;
    other.design.board = clock;
    REQUIRE_THROWS(other.red_team());
    other.select("U1", "VIN", 0);
    other.red_team();
    CHECK(other.checks.at(D::CrystalStartupMargin).detail.starts_with("1 of 1"));
    CHECK(other.checks.at(D::ConnectorAmpacity).detail.find(" A at ") != std::string::npos);
    CHECK(e.review->signoff_verdict == ai_workflows::Verdict::IncompleteUnassessed);
    e.insert.intent = ai_workflows::Intent::AddResetSupervisor;
    e.insert.output = "RESET";
    e.insert.ground = "GND";
    e.input_mv = 3300;
    e.insert.zone = "Near U1";
    e.insert.keepout = "No vias under U1";
    e.insert.width_um = 250;
    e.insert.clearance_um = 200;
    e.insert.references = {{"supervisor", "U2"}};
    e.parts["supervisor"] = {"RST42", "3.3 V", "Reset", "SOT23", "RST42.pdf", 2, 5500,
                             {{"VDD","1"}, {"GND","2"}, {"RESET","3"}}};
    e.preview_insert();
    INFO(e.plan->refusal);
    REQUIRE(e.plan->schematic.symbols.size() == 1);
    REQUIRE(e.plan->pcb.footprints.size() == 1);
    REQUIRE(e.stage_insert());
    CHECK_FALSE(e.stage_insert());
    REQUIRE(e.design.undo());
    CHECK(e.design.pending.empty());
    if (!e.cli.empty()) {
        e.unblock(doc.snapshot());
        INFO(e.note);
        REQUIRE(e.repairs);
        REQUIRE(e.repairs->ranked.size() == 1);
        CHECK(e.repairs->ranked.front().new_drc == 0);
        doc.stage(e.changes.at("OPEN"));
        REQUIRE(doc.preview());
        doc.accept();
        CHECK(doc.dirty());
        doc.undo();
        CHECK_FALSE(doc.dirty());
    }
}

#ifdef KR_AI_OPENSSL
TEST_CASE_METHOD(Workspace, "Signed payloads cannot activate through a fixture", "[gui_local_ai_panel]") {
    const std::string manifest = R"({"signature":"7c4013d85da4b95752286ef339574a8830b675e180d8f7bc2ffa56d68678efd876c6b421c0958716d6816aed40ee7af849dbda53649011df95c61de7a00c2609","backend":"CPU_ONLY","disk_bytes":3,"evaluation_item634_passed":true,"files":[{"bytes":3,"path":"model.onnx","sha256":"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"}],"key_id":"test","license_spdx":"Apache-2.0","min_ram_gb":2,"min_vram_gb":0,"pack_id":"micro","quantization":"ONNX_INT8","release_approved":true,"schema_version":1,"signature_algorithm":"Ed25519","tier":"Tier1_OnnxMicro","version":"1"})";
    const std::string trial = R"({"signature":"56078453d0fa4d13d383594ca6419a92870f5112921e217768df72bf9c9db21c9630b3de4b5ccdc26724234424a88c679cd96567bc8560cd9c0321add8c3ed05","backend":"CPU_ONLY","disk_bytes":3,"evaluation_item634_passed":true,"files":[{"bytes":3,"path":"model.onnx","sha256":"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"}],"key_id":"test","license_spdx":"Apache-2.0","min_ram_gb":2,"min_vram_gb":0,"pack_id":"micro","quantization":"ONNX_INT8","release_approved":false,"schema_version":1,"signature_algorithm":"Ed25519","tier":"Tier1_OnnxMicro","version":"1"})";
    auto file = root / "micro.hrpack";
    auto key = root / "test.pub";
    std::ofstream(key) << R"(-----BEGIN PUBLIC KEY-----
MCowBQYDK2VwAyEAaAuxPxUhXgPayS2XYCjwHrhbDnMDTOUtn9ordAON/ts=
-----END PUBLIC KEY-----
)";
    std::ofstream(file) << manifest;
    std::ofstream(root / "model.onnx") << "abc";
    GuiLocalAiHost host;
    host.worker_path = gui_path(KR_NATIVE_WORKER);
    host.fixture_mode = true;
    GuiLocalAiPanel untrusted(host);
    untrusted.initialize(root / "prefs");
    CHECK_FALSE(untrusted.install(file));
    CHECK_FALSE(untrusted.install(file, true));
    host.trusted_key = key;
    GuiLocalAiPanel panel(host);
    panel.initialize(root / "prefs");
    std::ofstream(file) << "{" + manifest.substr(manifest.find("\"backend\""));
    CHECK_FALSE(panel.install(file, true));
    std::ofstream(file) << trial;
    CHECK_FALSE(panel.install(file));
    GuiLocalAiPanel experimental(host);
    experimental.initialize(root / "experimental" / "prefs");
    const auto allowed = experimental.install(file, true);
    INFO(experimental.status());
    REQUIRE_FALSE(allowed);
    std::ofstream(file) << manifest;
    std::ofstream(root / "model.onnx") << "bad";
    CHECK_FALSE(panel.install(file));
    CHECK_FALSE(panel.install(file, true));
    std::ofstream(root / "model.onnx") << "abc";
    auto modified = manifest;
    modified.replace(modified.find("Apache-2.0"), 10, "MIT");
    std::ofstream(file) << modified;
    CHECK_FALSE(panel.install(file));
    CHECK_FALSE(fs::exists(root / "local-ai/active.json"));
    std::ofstream(file) << manifest;
    REQUIRE_FALSE(panel.install(file));
    CHECK_FALSE(fs::exists(root / "local-ai/active.json"));
}
#endif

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
    hit->revision_id = hit->target.revision_id = doc.revision();
    run("UNRELATED");
    INFO(panel.status());
    CHECK_FALSE(fs::exists(root / ".hyperroute-memory.json"));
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
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (panel.transcript()->state() == ai_copilot::TurnState::Streaming && std::chrono::steady_clock::now() < end) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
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

TEST_CASE("Tier budgets keep the viewport reserve and gate Q4 by parity", "[gui_cl]") {
    GuiPackPlan plan;
    const ai_moe::Hardware host{128, 16};
    for (int tier = 0; tier < 4; ++tier) {
        plan.tier = static_cast<ai_moe::Tier>(tier);
        plan.calculate(host, false);
        REQUIRE(plan.split.status == ai_moe::Status::Ok);
        CHECK(plan.cache.has_value() == (tier != 0));
    }
    CHECK(plan.split.n_cpu_moe == 35);
    CHECK(plan.split.gpu_vram_used == 7'960'000'000);
    CHECK(plan.split.system_ram_used == 11'200'000'000);
    plan.cpu_layers = 40;
    plan.calculate(host, false);
    CHECK(plan.split.n_cpu_moe == 40);
    CHECK(plan.split.gpu_vram_used == 6'360'000'000);
    CHECK(plan.split.system_ram_used == 12'800'000'000);
    using enum ai_kv_quant::KvQuantType;
    plan.flash = true;
    plan.precision = Q4_0;
    plan.calculate(host, false);
    CHECK(plan.precision == FP16);
    auto bytes = plan.cache->bytes;
    for (auto type : {Q8_0, Q4_0}) {
        plan.precision = type;
        plan.calculate(host, true);
        CHECK(plan.cache->bytes < bytes);
        bytes = plan.cache->bytes;
    }
    plan.flash = false;
    plan.calculate(host, true);
    CHECK(plan.precision == FP16);
}

TEST_CASE_METHOD(Workspace, "Board BOM scanner ingests matched project PDFs and regenerates grounded turns", "[gui_cl]") {
    std::ofstream(path, std::ios::binary) << std::string(power_board).replace(
        power_board.find("\"Bypass\"") + 8, 0, " (property \"Value\" \"BAD\")");
    fs::create_directory(root / "datasheets");
    std::ofstream(root / "datasheets" / "BAD.pdf", std::ios::binary) << "broken";
    std::ofstream(root / "BX4508.pdf", std::ios::binary)
        << file_bytes(tree(compressed, "/Filter /FlateDecode"));
    GuiDocument doc;
    doc.open(path);
    GuiPcb view;
    view.load(doc.snapshot(), true);
    Frame frame;
    GuiLocalAiPanel panel;
    panel.toggle();
    panel.sync(doc, view);
    CHECK_FALSE(panel.regenerate());
    panel.index_project(doc, view);
    const auto index_end = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (panel.status().empty() && std::chrono::steady_clock::now() < index_end) {
        frame.render(panel, doc, view);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    INFO(panel.status());
    REQUIRE(panel.status().starts_with("1 matched"));
    CHECK(panel.status().find("Skipped datasheets/BAD.pdf (unreadable or corrupt)") != std::string::npos);
    auto* drawer = ImGui::FindWindowByName("Local copilot");
    REQUIRE(drawer);
    const int first = 1;
    ImGui::ActivateItemByID(ImHashStr("Open page 2", 0, ImHashData(&first, sizeof(first), drawer->ID)));
    frame.render(panel, doc, view);
    frame.render(panel, doc, view);
    REQUIRE_FALSE(frame.ctx->OpenPopupStack.empty());
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, true);
    frame.render(panel, doc, view);
    ImGui::GetIO().AddKeyEvent(ImGuiKey_Escape, false);
    frame.render(panel, doc, view);
    CHECK(frame.ctx->OpenPopupStack.empty());
    CHECK(panel.open());
    ai_memory::ProjectMemoryStore store(root);
    store.reload();
    CHECK(store.json().find("BX4508") != std::string::npos);
    panel.ask("U1");
    CHECK_FALSE(panel.regenerate());
    panel.stop();
    REQUIRE(panel.regenerate());
    const auto regen_end = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (panel.transcript()->state() == ai_copilot::TurnState::Streaming && std::chrono::steady_clock::now() < regen_end) {
        frame.render(panel, doc, view);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(panel.transcript()->state() == ai_copilot::TurnState::Finished);
    CHECK_FALSE(panel.transcript()->citations().empty());
}

TEST_CASE_METHOD(Workspace, "Watch debounces the board and exports a verified review without overwriting", "[gui_cl]") {
    std::ofstream(path) << power_board;
    GuiDocument doc;
    doc.open(path);
    gui_ai::LiveWatch watch;
    watch.tick(doc, 0);
    watch.tick(doc, 249);
    REQUIRE_FALSE(watch.task.valid());
    watch.tick(doc, 250);
    REQUIRE(watch.task.valid());
    watch.task.wait();
    watch.tick(doc, 251);
    REQUIRE(watch.report.advisories.size() == 1);
    const auto row = watch.report.advisories.front();
    CHECK(row.evidence == WatchEvidence::SolverVerified);
    CHECK(row.object == "C1");
    watch.controller.mute(row.rule, row.object, 500);
    CHECK(watch.controller.report(499).advisories.empty());
    CHECK(watch.controller.report(500).advisories.size() == 1);
    watch.controller.mute(row.rule, row.object);
    CHECK(watch.controller.report(501).advisories.empty());
    DesignReviewInput input;
    input.watch = watch.report;
    input.board = "board <test>";
    input.revision_sha256 = input_sha256(doc.snapshot().design->board);
    auto dir = gui_ai::write_review(input, root);
    auto pack = export_design_review_pack(input);
    auto read = [&](const char* name) {
        std::ifstream in(dir / name, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    };
    CHECK(read("review.html") == pack.html);
    CHECK(read("review.json") == pack.json);
    CHECK(read("review.md") == pack.markdown);
    CHECK(read("manifest.json") == pack.manifest);
    CHECK(gui_ai::write_review(input, root).filename() == dir.filename().string() + "-rev2");
    CHECK(gui_ai::write_review(input, root).filename() == dir.filename().string() + "-rev3");
    CHECK(read("manifest.json") == pack.manifest);
}

TEST_CASE_METHOD(Workspace, "Ghost placement cannot enter generic board history before CPU review", "[gui_cl]") {
    std::ofstream(path, std::ios::binary) << power_board;
    GuiDocument doc;
    doc.open(path);
    gui_ai::PlacementCards cards;
    AiRoutingGuidance::PlacementProgress progress;
    progress.cancel = true;
    cards.suggest(doc.snapshot(), &progress);
    CHECK(progress.checked == 0);
    progress.cancel = false;
    progress.budget = 1;
    cards.suggest(doc.snapshot(), &progress);
    CHECK(progress.checked == 1);
    // The sample header violates the connector edge constraint.
    cards.suggest(doc.snapshot());
    CHECK(cards.moves.empty());
    auto unrouted = power_board;
    const auto header = unrouted.find(" (footprint \"Header\"");
    unrouted.erase(header, unrouted.find(" (gr_rect") - header);
    std::ofstream(path, std::ios::binary) << unrouted;
    doc.open(path);
    cards.suggest(doc.snapshot());
    REQUIRE_FALSE(cards.moves.empty());
    Frame ui;
    const auto sheet_path = root / "example.kicad_sch";
    std::ofstream(sheet_path) << kr::assisted_fixture::sheet(false);
    GuiSchematicEditor sheet_editor;
    sheet_editor.open(sheet_path);
    GuiEnclosureStudio studio;
    GuiGhostReview review(doc, sheet_editor, studio);
    auto draw = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize({520, 650});
        ImGui::Begin("Moves");
        cards.draw(doc, review);
        ImGui::End();
        ImGui::Render();
    };
    draw();
    const int index = 0;
    ImGui::ActivateItemByID(ImHashStr("Preview", 0, ImHashData(&index, sizeof(index), ImGui::FindWindowByName("Moves")->ID)));
    draw();
    REQUIRE(review.reject());
    const auto replacement = cards.preview(doc, 0);
    CHECK(replacement != unrouted);
    CHECK_FALSE(doc.preview());
    CHECK_FALSE(doc.dirty());
    CHECK_FALSE(doc.can_undo());
    CHECK(doc.snapshot().design->board == unrouted);
    doc.open(path);
    CHECK_THROWS(cards.preview(doc, 0));
}

TEST_CASE_METHOD(Workspace, "Coach verifies a live pin and prepares a private patch", "[gui_cl]") {
    SchematicProjectSpec spec;
    spec.project_name = "support";
    spec.root_sheet.file_name = "support.kicad_sch";
    auto lib = *builtin_schematic_lib_symbol("Device:R");
    lib.lib_id = "Test:Power";
    lib.pins[0].name = "VDD";
    spec.root_sheet.lib_symbols.push_back(lib);
    SchematicSymbol chip;
    chip.lib_id = lib.lib_id;
    chip.reference = "U1";
    chip.value = "Controller";
    chip.x_mm = chip.y_mm = 50.8;
    spec.root_sheet.symbols.push_back(chip);
    spec.root_sheet.global_labels.push_back({"+3V3", "passive", 50.8, 46.99, 0, 1.27, "left", {}});
    spec.root_sheet.global_labels.push_back({"GND", "passive", 50.8, 54.61, 0, 1.27, "left", {}});
    const auto file = root / spec.root_sheet.file_name;
    std::ofstream(file, std::ios::binary) << generate_schematic_project(spec).front().content;
    GuiSchematicEditor editor;
    editor.open(file);
    GuiSchematicCoach coach;
    coach.question = "Where is U1.1?";
    coach.update(editor, true);
    INFO(coach.error);
    INFO(coach.advice.to_json());
    REQUIRE(coach.advice.citations.size() == 1);
    REQUIRE_FALSE(coach.advice.findings.empty());
    REQUIRE(coach.advice.findings.front().patch);
    auto patch = *coach.advice.findings.front().patch;
    const auto base = editor.document().files();
    auto candidate = editor.prepare_coach(coach.intent, patch);
    Frame ui;
    std::string proposal;
    auto draw = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize({520, 650});
        ImGui::Begin("Coach");
        coach.draw(editor, [&](std::string bytes) { proposal = std::move(bytes); });
        ImGui::End();
        ImGui::Render();
    };
    draw();
    const int first = 1;
    ImGui::ActivateItemByID(ImHashStr("Preview", 0, ImHashData(&first, sizeof(first), ImGui::FindWindowByName("Coach")->ID)));
    draw();
    CHECK(proposal == candidate);
    CHECK(candidate != base.begin()->second);
    CHECK(editor.document().files() == base);
    CHECK_FALSE(editor.dirty());
    ++patch.revision;
    CHECK_THROWS(editor.prepare_coach(coach.intent, patch));
    coach.question = "U99";
    coach.update(editor, true);
    CHECK(coach.advice.citations.empty());
}

TEST_CASE_METHOD(Workspace, "Pack manager uses the host slot only after idle offload is enabled", "[gui_cl]") {
    namespace offload = ai_kv_offload;
    std::uint64_t allocated = 0;
    offload::Backend backend{
        [&](const auto&) { allocated = 4; return true; },
        [] { return offload::Snapshot{'t', 'e', 's', 't'}; },
        [&](auto bytes) { allocated = bytes.size(); return true; },
        [&] { allocated = 0; },
        [&] { return allocated; }
    };
    GuiLocalAiHost host;
    host.slot = std::make_shared<offload::Slot0Manager>(offload::Policy{128, 1, root}, backend);
    const auto hash = input_sha256("cache");
    const auto lease = host.slot->acquire_slot0({hash, hash, hash, hash, "FP16"}, offload::Consumer::CopilotDrawer, 1);
    REQUIRE(host.slot->release(lease, 2));
    GuiDocument doc;
    GuiPcb view;
    Frame frame;
    GuiLocalAiPanel panel(host);
    panel.initialize(root / "prefs");
    panel.toggle();
    // Let the drawer claim keyboard focus before activating another control.
    for (int i = 0; i < 3; ++i) frame.render(panel, doc, view);
    auto* drawer = ImGui::FindWindowByName("Local copilot");
    REQUIRE(drawer);
    ImGui::ActivateItemByID(drawer->GetID("Pack manager"));
    frame.render(panel, doc, view);
    frame.render(panel, doc, view);
    auto* setup = ImGui::FindWindowByName("Local AI setup & pack manager");
    REQUIRE(setup);
    CHECK(host.slot->telemetry().residency == offload::Residency::GpuResident);
    ImGui::ActivateItemByID(setup->GetID("Idle offload to RAM / NVMe"));
    frame.render(panel, doc, view);
    frame.render(panel, doc, view);
    CHECK(host.slot->telemetry().residency == offload::Residency::RamOffloaded);
    REQUIRE(host.slot->offload_to_disk());
    frame.render(panel, doc, view);
    CHECK(host.slot->telemetry().residency == offload::Residency::DiskOffloaded);
}

TEST_CASE_METHOD(Workspace, "Native worker binds KV/MoE plan, idle offload and XDNA2 NPU summary", "[gui_cl]") {
    ai_worker_proto::Response caps;
    CHECK(gui_ai::format_npu_summary(caps) == "NPU not present in worker probe");
    caps.npu.detected = true;
    caps.npu.vendor = "AMD XDNA2";
    caps.npu.ep = "VitisAIExecutionProvider";
    caps.npu.precision_mode = "INT8_QDQ";
    CHECK(gui_ai::format_npu_summary(caps) == "AMD XDNA2 · VitisAIExecutionProvider (INT8_QDQ)");
    caps.npu.ep.clear();
    caps.npu.fallback_reason = "vitisai_ep_not_found";
    CHECK(gui_ai::format_npu_summary(caps) == "AMD XDNA2 · fallback: vitisai_ep_not_found (INT8_QDQ)");

    gui_ai::Worker worker(fs::path(KR_NATIVE_WORKER), true);
    CHECK(worker.supports_kv_offload());
    CHECK_FALSE(worker.has_warm_prefix());
    const auto applied = worker.apply_plan("q8_0", true, 12);
    CHECK(applied.plan.kv_type == "q8_0");
    CHECK(applied.plan.flash_attn_mode == "on");
    CHECK(applied.plan.n_cpu_moe == 12);

    ai_copilot::InferenceRequest req;
    req.question = "check slot";
    req.context.board_prefix = "BOARD_PREFIX_TOKEN_ALPHA";
    req.context.selection_focus = "U1";
    req.cancelled = std::make_shared<std::atomic<bool>>(false);
    const auto board_hash = input_sha256("board-777a-777b");
    std::string reply;
    worker.stream(req, board_hash, [&](std::string tok) { reply += tok; });
    REQUIRE_FALSE(reply.empty());
    REQUIRE(worker.has_warm_prefix());
    CHECK_FALSE(worker.kv_evicted());

    const auto evicted = worker.evict_kv("ram");
    CHECK(evicted.kv_residency == "ram");
    CHECK(worker.kv_evicted());
    CHECK(worker.caps.kv_residency == "ram");

    const auto restored = worker.restore_kv();
    CHECK(restored.kv_residency == "resident");
    CHECK(restored.prewarmed);
    CHECK_FALSE(worker.kv_evicted());
    CHECK(worker.stream(req, board_hash, [](const auto&) {}));
    req.context.board_prefix.assign(9000, 'x');
    REQUIRE_THROWS(worker.stream(req, board_hash, [](const auto&) {}));
    CHECK_FALSE(worker.has_warm_prefix());
    req.context.board_prefix.clear();
    CHECK_FALSE(worker.stream(req, board_hash, [](const auto&) {}));
    req.context.board_prefix = "Changed project rules";
    CHECK(worker.stream(req, board_hash, [](const auto&) {}));
    CHECK(worker.stream(req, input_sha256("replacement"), [](const auto&) {}));
    REQUIRE_THROWS(worker.stream(req, board_hash, [](const auto&) { throw std::runtime_error("consumer lost"); }));
    CHECK_FALSE(worker.has_warm_prefix());
    REQUIRE_THROWS(worker.stream(req, board_hash, [](const auto&) {}));
}

namespace {
using namespace kr::assisted_fixture;
struct GhostWindow : Workspace {
    ImGuiContext* ctx = ImGui::CreateContext();
    GuiApp app;
    GuiGhostReview& review = app.ghost();
    GhostWindow() {
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = {1440, 920};
        io.Fonts->AddFontDefault();
        io.Fonts->Build();
        app.initialize({}, {}, false);
    }
    ~GhostWindow() { ImGui::DestroyContext(ctx); }
    void load(const GhostDesign& base) {
        std::ofstream(path, std::ios::binary) << base.pcb;
        std::ofstream(root / "example.kicad_pro") << project().project_json;
        std::ofstream(root / "example.kicad_sch", std::ios::binary) << base.schematic;
        const auto ok = app.open_quick_board(path.string());
        INFO(app.board_error());
        REQUIRE(ok);
        app.sheet().open(root / "example.kicad_sch");
        if (!base.enclosure.empty()) app.enclosure().edit(base.enclosure, app.pcb().board());
        REQUIRE(review.snapshot() == base);
    }
    void frame(bool dark, bool expect_geometry = false) {
        app.set_theme_mode(dark ? GuiThemeMode::Dark : GuiThemeMode::Light);
        app.sync_theme();
        ImGui::NewFrame();
        app.render_frame();
        ImGui::Render();
        if (!expect_geometry) return;
        const auto* window = ImGui::FindWindowByName("Review AI edit");
        REQUIRE(window);
        const auto palette = ghost_palette(dark);
        const auto color = review.preview()->can_accept() ? palette.after : palette.blocked;
        const auto wanted = IM_COL32(color[0], color[1], color[2], color[3]);
        int hits = 0;
        for (const auto& v : window->DrawList->VtxBuffer) if (v.col == wanted) ++hits;
        CHECK(hits > 2);
    }
};

TEST_CASE_METHOD(GhostWindow, "The desktop checks all native documents before publication", "[815][gui_local_ai_panel]") {
    auto base = design();
    auto edit = widen(base);
    SECTION("Capacitor move") {
        edit = {GhostDomain::Placement, base.sha256(), replace(base.pcb, "(at 38 9)", "(at 39 10)")};
    }
    SECTION("Trace and via") {
        edit.replacement = replace(edit.replacement, "(at 41 7)", "(at 42 7)");
    }
    SECTION("Pull-up") { edit = {GhostDomain::Schematic, base.sha256(), sheet(true)}; }
    SECTION("Protection diode") {
        SchematicProjectSpec spec;
        auto& diode = spec.root_sheet.symbols.emplace_back();
        diode.lib_id = "Device:D";
        diode.reference = "D1";
        diode.value = "TVS";
        diode.x_mm = diode.y_mm = 50.8;
        for (double x : {46.99, 54.61}) {
            const auto end = x < 50 ? 30.48 : 67.31;
            spec.root_sheet.wires.push_back({x, 50.8, end, 50.8, 0, "default", {}});
            spec.root_sheet.labels.push_back({x < 50 ? "RESET" : "GND", end, 50.8, 0, 1.27, "left bottom", {}});
        }
        auto bytes = generate_schematic_project(spec).front().content;
        bytes = replace(bytes, "(at 53.34 52.07", "(at 57.15 58.42");
        edit = {GhostDomain::Schematic, base.sha256(), bytes};
    }
    SECTION("Cutout") {
        base.enclosure = "box(0,0,0,50,65,2)";
        edit = {GhostDomain::Enclosure, base.sha256(), base.enclosure + "\nslot(8,8,-1,8,2,4)"};
    }
    load(base);
    const auto hashes = [](const GhostDesign& d) {
        return std::array{input_sha256(d.pcb), input_sha256(d.schematic), input_sha256(d.enclosure)};
    };
    const auto before = hashes(base);
    const auto after = AiRemediationLoop::stage_ghost(base, edit);
    auto limits = project();
    const auto solver = limits.models;
    int calls = 0;
    limits.models = [&](const GhostDesign& d) {
        CHECK(review.snapshot() == base);
        CHECK(d == (calls++ % 2 ? after : base));
        return solver(d);
    };
    review.request(edit.domain, edit.replacement);
    frame(true);
    CHECK_FALSE(review.accept());
    review.check(edit, limits, turn(base));
    const auto& d = review.preview()->delta();
    INFO(d.json());
    REQUIRE(review.preview()->can_accept());
    REQUIRE(d.complete);
    CHECK(d.drc_before == 0);
    CHECK(d.drc_after == 0);
    CHECK(d.erc_before == 0);
    CHECK(d.erc_after == 0);
    CHECK(d.spice_margin_delta == d.after.at("spice_margin_v") - d.before.at("spice_margin_v"));
    CHECK(d.thermal_delta_c == d.after.at("peak_c") - d.before.at("peak_c"));
    if (edit.domain == GhostDomain::Schematic) {
        CHECK(std::abs(d.spice_margin_delta - .5) < 1e-9);
        CHECK(d.thermal_delta_c > 0);
    }
    frame(false, true);
    frame(true, true);
    CHECK(hashes(review.snapshot()) == before);
    REQUIRE(review.reject());
    CHECK_FALSE(review.accept());
    CHECK(hashes(review.snapshot()) == before);
    review.check(edit, limits, turn(base));
    const bool accepted = review.accept();
    INFO(review.message());
    REQUIRE(accepted);
    CHECK(calls == 6);
    CHECK(hashes(review.snapshot()) == hashes(after));
    CHECK_FALSE(review.reject());
    frame(true);
    REQUIRE(review.undo());
    CHECK_FALSE(review.undo());
    CHECK(hashes(review.snapshot()) == before);
    CHECK_FALSE(app.sheet().dirty());
}

TEST_CASE_METHOD(GhostWindow, "The desktop refuses new faults and missing evidence", "[815][gui_local_ai_panel]") {
    auto base = design();
    base.enclosure = "box(0,0,0,50,65,2)";
    auto edit = widen(base);
    auto p = project();
    std::string reason;
    SECTION("Pad clearance") {
        edit = {GhostDomain::Placement, base.sha256(), replace(base.pcb, "(at 38 9)", "(at 18 10)")};
        reason = "DRC";
    }
    SECTION("ERC") {
        auto bytes = base.schematic;
        bytes.insert(bytes.rfind(')'), "(wire(pts(xy 25.4 25.4)(xy 50.8 25.4))(uuid w))");
        edit = {GhostDomain::Schematic, base.sha256(), bytes};
        reason = "ERC";
    }
    SECTION("Collision") {
        edit = {GhostDomain::Enclosure, base.sha256(), "box(0,0,0,50,65,10)"};
        reason = "touches";
    }
    SECTION("Unchanged collision") {
        base.enclosure = "box(0,0,0,50,65,10)";
        edit = {GhostDomain::Enclosure, base.sha256(), base.enclosure + "\nslot(8,8,-1,8,2,12)"};
        reason = "touches";
    }
    SECTION("Non-manifold") {
        edit = {GhostDomain::Enclosure, base.sha256(), base.enclosure + "\nbox(50,65,2,2,2,2)"};
        reason = "manifold";
    }
    SECTION("Thin") {
        edit = {GhostDomain::Enclosure, base.sha256(), "box(0,0,0,50,65,.25)"};
        reason = "thin";
    }
    SECTION("Deleted case") {
        edit = {GhostDomain::Enclosure, base.sha256(), {}};
        reason = "empty";
    }
    SECTION("No solver") { p.models = {}; reason = "solver"; }
    SECTION("Old proposal") {
        edit.base_sha256 = input_sha256("old");
        p.models = [](const GhostDesign&) -> GhostModels { FAIL("A stale proposal reached the solver"); return {}; };
        reason = "different design";
    }
    load(base);
    review.check(edit, p, turn(base));
    INFO(review.message());
    CHECK(review.message().find(reason) != std::string::npos);
    CHECK_FALSE(review.preview()->can_accept());
    CHECK_FALSE(review.accept());
    const auto& d = review.preview()->delta();
    if (reason == "DRC") CHECK(d.drc_after > d.drc_before);
    if (reason == "ERC") CHECK(d.erc_after > d.erc_before);
    if (!d.complete) CHECK(review.preview()->geometry().after.empty());
    frame(true);
    frame(false, d.complete && !review.preview()->geometry().after.empty());
    REQUIRE(review.reject());
    CHECK(review.snapshot().sha256() == base.sha256());
}

GhostDesign trace_design() {
    auto base = design();
    base.pcb = R"pcb(
(kicad_pcb (version 20260206) (generator "pcbnew")
 (general (thickness 1.6))
 (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
 (setup (stackup
    (layer "F.Cu" (type "copper")(thickness 0.035))
    (layer "dielectric 1" (type "core")(thickness 1.53)(epsilon_r 4.2))
    (layer "B.Cu" (type "copper")(thickness 0.035))))
 (gr_rect (start 10 10) (end 50 35) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
 (footprint "U3" (layer "F.Cu") (at 20 20)
  (property "Reference" "U3" (at 0 -2) (layer "F.SilkS") (hide yes))
  (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net "OUT"))
  (pad "2" smd rect (at 10 0) (size 1 1) (layers "F.Cu") (net "OUT")))
 (segment (start 20 20) (end 30 20) (width 0.21) (layer "F.Cu") (net "OUT"))
)
)pcb";
    return base;
}

TEST_CASE_METHOD(GhostWindow, "The panel widens real KiCad copper and invalidates old evidence", "[815]") {
    auto base = trace_design();
    load(base);
    app.copilot().toggle();
    frame(true);
    auto& panel = app.copilot();
    auto p = project();
    p.paths.clear();
    CHECK_FALSE(panel.widen(app.pcb(), 0, .1));
    CHECK_FALSE(panel.widen(app.pcb(), 1, .3));
    REQUIRE(panel.widen(app.pcb(), 0, .24));
    frame(false);
    CHECK(review.snapshot() == base);
    auto edit = widen(base);
    review.check(edit, p, turn(base));
    INFO(review.message());
    REQUIRE(review.preview()->can_accept());
    SECTION("Model change") {
        bool stale = false;
        p.models = [&](const auto& d) { return stale ? GhostModels{} : project().models(d); };
        review.check(edit, p, turn(base));
        stale = true;
        CHECK_FALSE(review.accept());
        CHECK(review.snapshot() == base);
    }
    SECTION("Edit during solve") {
        bool interrupt = false;
        p.models = [&](const auto& d) {
            if (interrupt) app.enclosure().edit("box(0,0,0,60,60,2)", app.pcb().board());
            return project().models(d);
        };
        review.check(edit, p, turn(base));
        interrupt = true;
        CHECK_FALSE(review.accept());
        CHECK(review.snapshot().pcb == base.pcb);
    }
    SECTION("Live case change") {
        app.enclosure().edit("box(0,0,0,60,60,2)", app.pcb().board());
        CHECK_FALSE(review.accept());
        CHECK_FALSE(review.undo());
        CHECK(review.snapshot().pcb == base.pcb);
    }
    SECTION("Export the accepted revision for the independent KiCad check") {
        REQUIRE(review.accept());
        const auto result = review.snapshot().pcb;
        REQUIRE(result == edit.replacement);
        if (const auto target = krtest::environment("KR_GHOST_DRC_DIR")) {
            std::ofstream out(fs::path(*target) / "accepted.kicad_pcb", std::ios::binary);
            REQUIRE(out << result);
        }
        REQUIRE(review.undo());
        CHECK(review.snapshot().sha256() == base.sha256());
    }
}
} // namespace

namespace {
TEST_CASE_METHOD(GhostWindow, "Use the panel controls to verify, accept and undo a trace", "[815]") {
    CHECK_THROWS(review.snapshot());
    const auto base = design();
    load(base);
    app.show_local_board();
    frame(true);
    auto& panel = app.copilot();
    REQUIRE(panel.widen(app.pcb(), 2, .24));
    auto& inputs = review.inputs();
    inputs.limits = project();
    inputs.limits.paths.clear();
    inputs.limits.models = {};
    const auto model = project().models(base);
    inputs.decks.fill(model.spice_deck);
    inputs.loads.fill("U3 0.1");
    frame(true);
    const auto press = [&](const char* button) {
        auto* window = ImGui::FindWindowByName("Review AI edit");
        REQUIRE(window);
        ImGui::ActivateItemByID(window->GetID(button));
        frame(true);
    };
    inputs.loads[0] += " U3 0.2";
    press("Check on CPU");
    REQUIRE_FALSE(review.preview());
    CHECK(review.message().find("once") != std::string::npos);
    inputs.loads[0] = inputs.loads[1];
    inputs.paths = "TX_P TX_N";
    press("Check on CPU");
    REQUIRE_FALSE(review.preview());
    CHECK(review.message().find("limits") != std::string::npos);
    inputs.paths += " 200 200 25 100 25 1.1 .16";
    press("Check on CPU");
    REQUIRE(review.preview());
    INFO(review.message());
    REQUIRE(review.preview()->can_accept());
    frame(true, true);
    CHECK(app.pcb().board().raw_text == base.pcb);
    press("Accept");
    REQUIRE(review.preview()->state() == GhostDiffPreview::State::Accepted);
    CHECK(app.pcb().board().segments.at(2).width_um == 240);
    CHECK(app.pcb().board().raw_text == review.snapshot().pcb);
    press("Undo");
    CHECK(app.pcb().board().raw_text == base.pcb);
    CHECK(review.snapshot().sha256() == base.sha256());
}

TEST_CASE("The ghost strokes keep contrast after alpha blending", "[815]") {
    for (bool dark : {true, false}) {
        const auto palette = ghost_palette(dark);
        const auto bg = dark ? GuiColor::from_rgba8(19, 26, 36) : GuiColor::from_rgba8(249, 251, 255);
        for (const auto c : {palette.before, palette.after, palette.blocked}) {
            const auto alpha = c[3] / 255.f;
            REQUIRE(alpha < 1);
            const auto mix = [&](int channel, float back) { return alpha * channel / 255.f + (1 - alpha) * back; };
            const GuiColor stroke{mix(c[0], bg.r), mix(c[1], bg.g), mix(c[2], bg.b), 1};
            CHECK(gui_contrast_ratio(stroke, bg) >= 3);
        }
    }
}

TEST_CASE("Three ghost replays match with one and four workers", "[815]") {
    const auto run = [] {
        auto live = design();
        live.enclosure = "box(0,0,0,50,65,2)";
        const auto base = live;
        auto p = project();
        ai_provenance::ReviewLedger ledger;
        std::string log;
        for (const auto& edit : {widen(base),
                GhostEdit{GhostDomain::Placement, base.sha256(), replace(base.pcb, "(at 38 9)", "(at 39 10)")},
                GhostEdit{GhostDomain::Schematic, base.sha256(), sheet(true)},
                GhostEdit{GhostDomain::Enclosure, base.sha256(), base.enclosure + "\nslot(8,8,-1,8,2,4)"}}) {
            GhostDiffPreview review(live, edit, p, turn(live), ledger);
            if (!review.accept(live, p, "Engineer")) throw std::runtime_error(review.refusal());
            log += live.sha256() + review.delta().json();
            if (!review.undo(live, "Engineer") || live != base) throw std::runtime_error("Undo failed");
        }
        return input_sha256(log + ledger.jsonl());
    };
    const auto serial = run();
    for (int round = 0; round < 3; ++round) {
        CHECK(run() == serial);
        std::vector<std::future<std::string>> jobs;
        for (int i = 0; i < 4; ++i) jobs.push_back(std::async(std::launch::async, run));
        for (auto& job : jobs) CHECK(job.get() == serial);
    }
}
} // namespace

namespace {
TEST_CASE_METHOD(Workspace, "The schematic modal keeps the review and its controls in the active canvas", "[815]") {
    Frame ui;
    const auto base = design();
    std::ofstream(path, std::ios::binary) << base.pcb;
    std::ofstream(root / "example.kicad_pro") << project().project_json;
    std::ofstream(root / "example.kicad_sch", std::ios::binary) << base.schematic;
    GuiDocument doc;
    doc.open(path);
    GuiSchematicView view;
    view.editor().open(root / "example.kicad_sch");
    GuiEnclosureStudio studio;
    GuiGhostReview review(doc, view.editor(), studio);
    view.review = &review;
    auto draw = [&](bool open) {
        ImGui::NewFrame();
        ImGui::Begin("Editor host");
        if (open) ImGui::OpenPopup("Schematic Editor");
        view.render(gui_theme_tokens(GuiThemeId::Light));
        ImGui::End();
        ImGui::Render();
    };
    draw(true);
    CHECK_FALSE(view.review_visible);
    review.check({GhostDomain::Schematic, base.sha256(), sheet(true)}, project(), turn(base));
    REQUIRE(review.preview()->can_accept());
    draw(false);
    CHECK(view.review_visible);
    CHECK(review.reject());
    CHECK(review.snapshot() == base);
}
} // namespace

namespace {
TEST_CASE_METHOD(Workspace, "Selected copper and Code Mode share a private input form", "[815]") {
    Frame ui;
    auto base = design();
    base.enclosure = "box(0,0,0,50,65,2)";
    std::ofstream(path, std::ios::binary) << base.pcb;
    std::ofstream(root / "example.kicad_sch", std::ios::binary) << base.schematic;
    GuiDocument doc;
    doc.open(path);
    GuiPcb view;
    view.load(doc.snapshot(), true);
    view.resize({1200, 900});
    view.fit();
    view.pick(view.camera().screen({20000, 6500}));
    REQUIRE(view.selected());
    REQUIRE(view.selected()->kind == GuiPcbKind::Segment);
    GuiSchematicEditor editor;
    editor.open(root / "example.kicad_sch");
    GuiEnclosureStudio studio;
    studio.edit(base.enclosure, view.board());
    GuiGhostReview review(doc, editor, studio);
    GuiLocalAiPanel panel;
    panel.bind_review(review);
    panel.toggle();
    for (int i = 0; i < 3; ++i) ui.render(panel, doc, view);
    auto* drawer = ImGui::FindWindowByName("Local copilot");
    REQUIRE(drawer);
    ImGui::ActivateItemByID(drawer->GetID("Preview wider trace"));
    ui.render(panel, doc, view);
    INFO(panel.status());
    CHECK(panel.status().find("increase") != std::string::npos);
    ImGui::ActivateItemByID(drawer->GetID("Preview Code Mode cutout"));
    ui.render(panel, doc, view);
    REQUIRE(review.reject());
    CHECK(review.snapshot() == base);
    CHECK_FALSE(doc.preview());
}
} // namespace

namespace {
ImGuiWindow* canvas_window(std::string_view id) {
    for (auto* window : ImGui::GetCurrentContext()->Windows)
        if (window->Active && std::string_view(window->Name).find(id) != std::string_view::npos) return window;
    throw std::runtime_error("Missing canvas");
}

void press_key(ImGuiKey key, const auto& frame, ImGuiKey modifier = ImGuiKey_None) {
    auto& io = ImGui::GetIO();
    if (modifier) io.AddKeyEvent(modifier, true);
    io.AddKeyEvent(key, true);
    frame();
    io.AddKeyEvent(key, false);
    if (modifier) io.AddKeyEvent(modifier, false);
    frame();
}

void right_click(ImVec2 at, const auto& frame) {
    auto& io = ImGui::GetIO();
    io.AddMousePosEvent(at.x, at.y);
    frame();
    io.AddMouseButtonEvent(1, true);
    frame();
    io.AddMouseButtonEvent(1, false);
    frame();
}

void check_overlay(ImGuiWindow* w, bool dark) {
    const auto& palette = dark ? ai_command_bar::dark : ai_command_bar::light;
    CHECK(palette.accessible());
    const auto color = ghost_palette(dark).after;
    const auto expected = IM_COL32(color[0], color[1], color[2], color[3]);
    const auto focus = IM_COL32((palette.focus >> 16)&255, (palette.focus >> 8)&255, palette.focus&255, 255);
    int ghost = 0, outline = 0;
    Box bounds;
    for (const auto& v : w->DrawList->VtxBuffer) {
        if (v.col == expected) ++ghost;
        if (v.col == focus) {
            ++outline;
            bounds.add(Vec2{v.pos.x, v.pos.y});
        }
    }
    CHECK(ghost > 2);
    REQUIRE(outline > 12);
    CHECK(bounds.x0 >= w->Pos.x-1);
    CHECK(bounds.y0 >= w->Pos.y-1);
    CHECK(bounds.x1 <= w->Pos.x+w->Size.x+1);
    CHECK(bounds.y1 <= w->Pos.y+w->Size.y+1);
}

TEST_CASE_METHOD(GhostWindow, "PCB commands preview real copper and publish one checked edit", "[838]") {
    const auto base = trace_design();
    load(base);
    app.show_local_board();
    auto& bar = app.commands();
    auto& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    auto& limits = review.inputs().limits;
    limits = project();
    limits.paths.clear();
    bool dark = true;
    const auto render = [&] { frame(dark); };
    const auto key = [&](ImGuiKey k) { press_key(k, render); };
    const auto original = base.sha256();
    render();
    render();
    SECTION("The two shortcuts and all wedges use the same snapshot") {
        for (float scale : {1.f, 2.f}) {
            io.DisplaySize = {1600*scale, 1000*scale};
            io.FontGlobalScale = scale;
            app.set_dpi_scale(scale);
            for (bool night : {true, false}) {
                dark = night;
                render();
                render();
                press_key(ImGuiKey_K, render, night ? ImGuiMod_Ctrl : ImGuiMod_Super);
                REQUIRE(bar.open());
                REQUIRE(bar.choices().size() == 3);
                REQUIRE(review.browsing());
                REQUIRE(review.preview()->can_accept());
                CHECK(bar.choices()[0].kind == GuiCommandBar::Kind::Width);
                auto* w = canvas_window("##Board2D");
                check_overlay(w, dark);
                key(ImGuiKey_Tab);
                CHECK(bar.index() == 1);
                key(ImGuiKey_DownArrow);
                CHECK(bar.index() == 2);
                key(ImGuiKey_UpArrow);
                CHECK(bar.index() == 1);
                key(ImGuiKey_1);
                CHECK(bar.index() == 0);
                key(ImGuiKey_Escape);
                CHECK_FALSE(bar.open());
                CHECK_FALSE(review.browsing());
                const auto at = w->Rect().GetCenter();
                right_click(at, render);
                REQUIRE(bar.open());
                REQUIRE(bar.radial());
                check_overlay(w, dark);
                key(ImGuiKey_LeftArrow);
                CHECK(bar.index() == 2);
                key(ImGuiKey_RightArrow);
                CHECK(bar.index() == 1);
                key(ImGuiKey_UpArrow);
                CHECK(bar.index() == 0);
                std::set<std::string> revisions;
                const float em = ctx->FontSize;
                for (auto pos : {ImVec2{0,-1.6f}, ImVec2{1.5f,.9f}, ImVec2{-1.5f,.9f}}) {
                    io.AddMousePosEvent(at.x+pos.x*em, at.y+pos.y*em);
                    render();
                    REQUIRE(review.preview()->can_accept());
                    revisions.insert(review.preview()->delta().after_sha256);
                    CHECK(review.snapshot().sha256() == original);
                }
                CHECK(revisions.size() == 3);
                key(ImGuiKey_Escape);
            }
        }
    }
    SECTION("Enter checks the private revision again") {
        int solves = 0;
        limits.models = [&](const GhostDesign& d) { ++solves; return project().models(d); };
        press_key(ImGuiKey_K, render, ImGuiMod_Ctrl);
        REQUIRE(review.browsing());
        const auto& d = review.preview()->delta();
        CHECK(d.before.at("hpwl_um") == 10000);
        CHECK(d.before.at("hpwl_um") == d.after.at("hpwl_um"));
        CHECK(d.thermal_delta_c == d.after.at("peak_c") - d.before.at("peak_c"));
        CHECK(d.drc_after == 0);
        CHECK(solves == 2);
        key(ImGuiKey_Enter);
        INFO(review.message());
        REQUIRE_FALSE(bar.open());
        CHECK(solves == 4);
        CHECK(review.snapshot().sha256() == d.after_sha256);
        CHECK(app.pcb().board().segments.at(0).width_um == 235);
        if (const auto target = krtest::environment("KR_GHOST_DRC_DIR")) {
            std::ofstream out(fs::path(*target) / "command.kicad_pcb", std::ios::binary);
            REQUIRE(out << review.snapshot().pcb);
        }
        REQUIRE(review.undo());
        CHECK(review.snapshot() == base);
    }
    SECTION("An incomplete solver has no authority") {
        limits = {};
        press_key(ImGuiKey_K, render, ImGuiMod_Ctrl);
        REQUIRE(review.browsing());
        CHECK_FALSE(review.preview()->can_accept());
        CHECK_FALSE(review.preview()->geometry().after.empty());
        key(ImGuiKey_Enter);
        CHECK_FALSE(review.browsing());
        CHECK_FALSE(review.preview());
        CHECK(review.reject());
    }
    SECTION("The engineer can approve fixed loads for this source") {
        limits = {};
        press_key(ImGuiKey_K, render, ImGuiMod_Ctrl);
        key(ImGuiKey_Enter);
        auto& inputs = review.inputs();
        inputs.limits = project();
        inputs.limits.paths.clear();
        inputs.limits.models = {};
        inputs.decks.fill(project().models(base).spice_deck);
        inputs.loads.fill("U3 0.1");
        const auto press = [&](const char* button) {
            auto* window = ImGui::FindWindowByName("Review AI edit");
            REQUIRE(window);
            ImGui::ActivateItemByID(window->GetID(button));
            render();
        };
        press("Use fixed loads for canvas commands on this revision");
        inputs.loads[1] = "U3 0.2";
        press("Check on CPU");
        CHECK_FALSE(review.preview());
        inputs.loads[1] = inputs.loads[0];
        press("Check on CPU");
        REQUIRE(review.preview());
        REQUIRE(review.preview()->can_accept());
        press("Reject");
        render();
        press_key(ImGuiKey_K, render, ImGuiMod_Ctrl);
        REQUIRE(review.browsing());
        CHECK(review.preview()->can_accept());
        key(ImGuiKey_Escape);
    }
    SECTION("A drag selects a region and a right drag only pans") {
        auto* window = canvas_window("##Board2D");
        const auto at = window->Rect().GetCenter();
        for (int button : {0, 1}) {
            io.AddMousePosEvent(at.x-50, at.y-40);
            render();
            io.AddMouseButtonEvent(button, true);
            render();
            io.AddMousePosEvent(at.x+50, at.y+40);
            render();
            io.AddMouseButtonEvent(button, false);
            render();
            CHECK_FALSE(bar.open());
        }
        press_key(ImGuiKey_K, render, ImGuiMod_Ctrl);
        CHECK(bar.open());
        io.AddMousePosEvent(window->Rect().Max.x-30,window->Rect().Max.y-30);
        render();
        io.AddMouseButtonEvent(0,true);
        render();
        CHECK_FALSE(bar.open());
    }
    SECTION("Text input and a separate modal keep the keyboard") {
        auto* search = canvas_window("##Board3D");
        ImGui::ActivateItemByID(search->GetID("##BoardSearch"));
        render();
        render();
        REQUIRE(ctx->ActiveId == search->GetID("##BoardSearch"));
        press_key(ImGuiKey_K, render, ImGuiMod_Ctrl);
        CHECK_FALSE(bar.open());
        CHECK(ctx->ActiveId == search->GetID("##BoardSearch"));
        key(ImGuiKey_Escape);
        auto modal = [&] {
            ImGui::NewFrame();
            ImGui::OpenPopup("External");
            if (ImGui::BeginPopupModal("External")) ImGui::EndPopup();
            app.render_frame();
            ImGui::Render();
        };
        press_key(ImGuiKey_K, modal, ImGuiMod_Super);
        CHECK_FALSE(bar.open());
    }
    CHECK(review.snapshot().sha256() == original);
}

TEST_CASE_METHOD(Workspace, "Sheet commands keep the original sheet until Enter", "[838]") {
    Frame ui;
    auto base = design();
    base.schematic = sheet(true);
    std::ofstream(path, std::ios::binary) << base.pcb;
    std::ofstream(root / "example.kicad_pro") << project().project_json;
    std::ofstream(root / "example.kicad_sch", std::ios::binary) << base.schematic;
    GuiDocument doc;
    doc.open(path);
    GuiSchematicView view;
    auto& editor = view.editor();
    editor.open(root / "example.kicad_sch");
    GuiEnclosureStudio studio;
    GuiGhostReview review(doc, editor, studio);
    view.review = &review;
    review.inputs().limits = project();
    auto& bar = view.commands;
    bool first = true, dark = false;
    const auto render = [&] {
        ImGui::NewFrame();
        ImGui::Begin("Editor host");
        if (first) ImGui::OpenPopup("Schematic Editor");
        first = false;
        view.render(gui_theme_tokens(dark ? GuiThemeId::Dark : GuiThemeId::Light));
        ImGui::End();
        ImGui::Render();
    };
    render();
    render();
    editor.activate(GuiSchematicEditor::Tool::Select);
    editor.click({50.8,50.8});
    for (float scale : {1.f, 2.f}) {
        auto& io = ImGui::GetIO();
        io.DisplaySize = {1600*scale, 1000*scale};
        io.FontGlobalScale = scale;
        for (bool night : {true, false}) {
            dark = night;
            render();
            editor.sheet().camera.scale = 0;
            render();
            auto* w = canvas_window("##EditSheet");
            press_key(ImGuiKey_K, render, night ? ImGuiMod_Ctrl : ImGuiMod_Super);
            REQUIRE(bar.open());
            REQUIRE(bar.choices().size() == 3);
            INFO(bar.choices().at(0).label << " " << review.message());
            REQUIRE(review.browsing());
            REQUIRE(review.preview()->delta().complete);
            check_overlay(w, dark);
            press_key(ImGuiKey_3, render);
            CHECK(bar.index() == 2);
            CHECK(review.snapshot().sha256() == base.sha256());
            press_key(ImGuiKey_Escape, render);
            CHECK_FALSE(bar.open());
            right_click(w->Rect().GetCenter(), render);
            REQUIRE(bar.open());
            CHECK(bar.radial());
            press_key(ImGuiKey_Tab, render);
            CHECK(review.snapshot().sha256() == base.sha256());
            press_key(ImGuiKey_Escape, render);
            editor.click({50.8,50.8});
        }
    }
    review.inputs().limits = {};
    press_key(ImGuiKey_K, render, ImGuiMod_Ctrl);
    REQUIRE(review.browsing());
    CHECK_FALSE(review.preview()->can_accept());
    CHECK_FALSE(review.preview()->geometry().after.empty());
    press_key(ImGuiKey_Escape, render);
    review.inputs().limits = project();
    // Moving the RESET label off its wire adds a dangling endpoint.
    editor.click({63.5,54.61});
    press_key(ImGuiKey_K, render, ImGuiMod_Ctrl);
    INFO(bar.choices().front().label);
    REQUIRE(review.browsing());
    INFO(review.message());
    REQUIRE(review.preview()->delta().erc_after > review.preview()->delta().erc_before);
    press_key(ImGuiKey_Enter, render);
    CHECK(bar.open());
    CHECK(review.snapshot() == base);
    press_key(ImGuiKey_Escape, render);
    editor.click({55.88,46.99});
    press_key(ImGuiKey_K, render, ImGuiMod_Ctrl);
    INFO(review.message());
    REQUIRE(bar.choices().at(0).kind == GuiCommandBar::Kind::Stroke);
    CHECK(bar.choices().at(0).label.starts_with("VCC"));
    REQUIRE(review.browsing());
    REQUIRE(review.preview()->can_accept());
    const auto hash = review.preview()->delta().after_sha256;
    press_key(ImGuiKey_Enter, render);
    CHECK(review.snapshot().sha256() == hash);
    REQUIRE(review.undo());
    CHECK(review.snapshot().sha256() == base.sha256());
    CHECK(review.snapshot() == base);
}
} // namespace

namespace {
TEST_CASE_METHOD(GhostWindow, "Enter cannot widen a track into another pad", "[838]") {
    auto base = trace_design();
    base.pcb.insert(base.pcb.rfind(')'), R"(
    (footprint "U4" (layer "F.Cu") (at 25 20.71)
      (property "Reference" "U4" (at 0 -2) (layer "F.SilkS") (hide yes))
      (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net "VDD")))
    )");
    load(base);
    app.show_local_board();
    review.inputs().limits = project();
    review.inputs().limits.paths.clear();
    const auto render = [&] { frame(false); };
    render();
    render();
    press_key(ImGuiKey_K, render, ImGuiMod_Super);
    REQUIRE(review.browsing());
    INFO(review.message());
    const auto& d = review.preview()->delta();
    CHECK(d.drc_before == 0);
    CHECK(d.drc_after > 0);
    press_key(ImGuiKey_Enter, render);
    CHECK(app.commands().open());
    CHECK(review.snapshot() == base);
    CHECK_FALSE(review.undo());
}

TEST_CASE_METHOD(GhostWindow, "Canvas commands follow native targets, nets, regions and markers", "[838]") {
    auto base = design();
    base.schematic = sheet(true);
    // Separate the via from the pad at the same point for the pick test.
    base.pcb = replace(base.pcb, "(via (at 41 7)", "(via (at 41 6)");
    load(base);
    auto pcb = app.pcb();
    pcb.resize({1600,1100});
    pcb.fit();
    using Kind = GuiCommandBar::Kind;
    const auto actions = [&](const BoardSearchHit* target = nullptr, const Box& box = {}) {
        auto a = GuiCommandBar::pcb_actions(pcb, target, {}, box);
        REQUIRE(a.size() == 3);
        return a.front();
    };
    pcb.pick(pcb.camera().screen({5000,5000}));
    REQUIRE(pcb.selected());
    CHECK(pcb.selected()->kind == GuiPcbKind::Pad);
    CHECK(actions().label.find("TX_P") != std::string::npos);
    pcb.pick(pcb.camera().screen({20000,6500}));
    CHECK(actions().index == 2);
    pcb.pick(pcb.camera().screen({41000,6000}));
    REQUIRE(pcb.selected());
    CHECK(pcb.selected()->kind == GuiPcbKind::Via);
    CHECK(actions().kind == Kind::Diameter);
    pcb.clear_selection();
    CHECK(actions(nullptr, Box{19500,6400,20500,6600}).index == 2);
    BoardSearchHit hit;
    auto& t = hit.target;
    t.kind = BoardObjectKind::Part;
    t.primary_index = 2;
    CHECK(actions(&hit).label.find("within 1.2 mm of C1") != std::string::npos);
    t.kind = BoardObjectKind::Pin;
    t.primary_index = 0;
    CHECK(actions(&hit).label.find("CLK") != std::string::npos);
    t.kind = BoardObjectKind::Net;
    const auto& nets = pcb.board().nets;
    const auto net = std::find_if(nets.begin(), nets.end(), [](const auto& a) { return a.name == "CLK"; });
    REQUIRE(net != nets.end());
    t.primary_index = static_cast<std::size_t>(net - nets.begin());
    CHECK(actions(&hit).label.find("CLK") != std::string::npos);
    t.kind = BoardObjectKind::AuditResult;
    t.has_position = true;
    t.position_um = {20000,6500};
    t.finding_number = 17;
    CHECK(actions(&hit).label.starts_with("DRC 17 / CLK"));
    auto& e = app.sheet();
    e.select_box({49,45}, {65,56});
    REQUIRE(e.selection().size() > 1);
    GuiSchematicCoach coach;
    CopilotFinding f;
    f.patch.emplace();
    f.patch->revision = e.document().revision();
    f.where.ref = "R1";
    f.code = "pull-up";
    coach.advice.findings.push_back(f);
    auto items = GuiCommandBar::sheet_actions(e, coach, {});
    CHECK(items.front().kind == Kind::Coach);
    CHECK(items.front().label.starts_with("pull-up"));
    CHECK(review.snapshot() == base);
    if (krtest::environment("KR_ITEM420_LIVE_DIR")) {
        e.new_schematic();
        e.choose("Device:R");
        e.click({50.8,50.8});
        e.run_erc();
        REQUIRE_FALSE(e.document().markers().empty());
        e.jump(0);
        const auto repairs = GuiCommandBar::sheet_actions(e, {}, {});
        REQUIRE(repairs.size() == 3);
        CHECK(repairs.front().label.starts_with("ERC "));
    }
}

TEST_CASE_METHOD(GhostWindow, "Replay canvas commands with one and four workers", "[838]") {
    auto base = design(true);
    base.schematic = sheet(true);
    load(base);
    const auto replay = [&] {
        std::string bytes;
        for (auto items : {GuiCommandBar::pcb_actions(app.pcb(), nullptr, {20000,6500}),
                           GuiCommandBar::sheet_actions(app.sheet(), {}, {50.8,50.8})}) {
            for (const auto& c : items)
                bytes += c.label + "/" + std::to_string(c.score) + "/" + std::to_string(c.index) + "\n";
        }
        return input_sha256(bytes);
    };
    const auto expected = replay();
    for (int run = 0; run < 3; ++run) {
        CHECK(replay() == expected);
        std::vector<std::future<std::string>> group;
        for (int i = 0; i < 4; ++i) group.push_back(std::async(std::launch::async, replay));
        for (auto& result : group) CHECK(result.get() == expected);
    }
    CHECK(review.snapshot().sha256() == base.sha256());
}

TEST_CASE_METHOD(GhostWindow, "Measure native canvas synthesis on the fixture boards", "[.][838_latency]") {
    auto base = design(true);
    base.schematic = sheet(true);
    load(base);
    const auto measure = [](const char* name, const auto& make) {
        using namespace std::chrono;
        REQUIRE(make().size() == 3);
        std::vector<double> ms;
        for (int i = 0; i < 100; ++i) {
            const auto start = steady_clock::now();
            auto choices = make();
            const auto end = steady_clock::now();
            REQUIRE(choices.size() == 3);
            ms.push_back(duration<double, std::milli>(end-start).count());
        }
        std::sort(ms.begin(), ms.end());
        std::cout << name << " ms min=" << ms.front() << " median=" << (ms[49]+ms[50])/2
                  << " p95=" << ms[94] << " max=" << ms.back() << '\n';
        CHECK(ms.back() < 50);
    };
    measure("PCB", [&] { return GuiCommandBar::pcb_actions(app.pcb(), nullptr, {20000,6500}); });
    measure("Schematic", [&] { return GuiCommandBar::sheet_actions(app.sheet(), {}, {50.8,50.8}); });
}
} // namespace

namespace {
TEST_CASE_METHOD(GhostWindow, "Right-click keeps the selected board marker and checks the exact candidate", "[838]") {
    const auto base = trace_design();
    load(base);
    auto pcb = app.pcb();
    GuiCommandBar bar;
    std::optional<BoardSearchHit> hit{std::in_place};
    hit->object_key = "clearance/14";
    hit->target.kind = BoardObjectKind::AuditResult;
    hit->target.finding_number = 14;
    hit->target.has_position = true;
    hit->target.position_um = {25000,20000};
    review.inputs().limits = project();
    review.inputs().limits.paths.clear();
    ImVec2 at;
    auto render = [&] {
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({10,10});
        ImGui::SetNextWindowSize({1300,850});
        ImGui::Begin("Board marker");
        const auto origin = ImGui::GetCursorScreenPos();
        const auto size = ImGui::GetContentRegionAvail();
        pcb.resize({size.x, size.y});
        ImGui::InvisibleButton("Canvas", size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
        const auto point = pcb.camera().screen({25000,20000});
        at = {origin.x+static_cast<float>(point.x), origin.y+static_cast<float>(point.y)};
        bar.pcb(review, pcb, hit, origin, GuiThemeId::Dark);
        ImGui::End();
        ImGui::Render();
    };
    render();
    right_click(at, render);
    REQUIRE(bar.open());
    CHECK(bar.choices().front().label.starts_with("DRC 14 / OUT"));
    auto& io = ImGui::GetIO();
    io.AddMousePosEvent(at.x+8*ctx->FontSize, at.y+2*ctx->FontSize);
    render();
    REQUIRE(bar.index() == 2);
    REQUIRE(review.preview()->can_accept());
    const auto after = review.preview()->delta().after_sha256;
    io.AddMouseButtonEvent(0,true);
    render();
    CHECK_FALSE(bar.open());
    CHECK(review.snapshot().sha256() == after);
    REQUIRE(review.undo());
    CHECK(review.snapshot() == base);
}
} // namespace
