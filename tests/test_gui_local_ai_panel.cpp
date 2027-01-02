// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "gui_app.hpp"
#include "gui_ai_engineering.hpp"
#include "gui_ai_worker.hpp"
#include "gui_pdf_fixture.hpp"
#include "kr/input_sha256.hpp"
#include "kr/ai_hrpack_bundle.hpp"
#include <algorithm>
#include "imgui_internal.h"
#include "kr/gui_telemetry_tokens.hpp"
#include "kr/ai_house_style_learner.hpp"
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

TEST_CASE_METHOD(Workspace, "Hygiene preview is private, stale-safe and one document edit", "[gui_local_ai_panel]") {
    std::ofstream(path) << R"((kicad_pcb (version 20240108) (generator "test")
      (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
      (net 1 "DATA")
      (footprint "pkg" (layer "F.Cu") (at 10 10) (property "Reference" "U1") (property "Value" "A")
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "DATA")))
      (footprint "pkg" (layer "F.Cu") (at 20 10) (property "Reference" "U2") (property "Value" "B")
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "DATA")))
      (segment (start 10 10) (end 20 10) (width 0.25) (layer "F.Cu") (net 1))
      (via (at 20 10) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))
      (gr_rect (start 2 2) (end 28 18) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))))";
    GuiDocument doc;
    doc.open(path);
    GuiPcb view;
    view.load(doc.snapshot(), true);
    GuiLocalAiHost host;
    host.drc_verify = [](const GuiDesign& design, const std::string&) {
        ai_workflows::RoutingState st;
        st.board_sha256 = input_sha256(design.board);
        st.drc.rules_revision = gui_ai::design_rules_sha256(design);
        st.drc.refilled_and_reloaded = true;
        st.drc.applicable_checks_passed = true;
        st.drc.locks_preserved = true;
        return st;
    };
    GuiLocalAiPanel panel(host);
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
    REQUIRE(panel.verified());
    CHECK(panel.active_pack().empty());  // Fixture capability is not a usable model.
    auto report = panel.self_test();
    REQUIRE(report.probes.size() == 3);
    REQUIRE(report.outcome == local_ai_manager::Outcome::Degraded);
    CHECK_FALSE(panel.readiness().chat_ready);
    CHECK(panel.readiness().fixture_only);
    CHECK_FALSE(panel.readiness().installed_host_evidence);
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
    GuiLocalAiHost host;
    host.drc_verify = [](const GuiDesign& design, const std::string&) {
        ai_workflows::RoutingState st;
        st.board_sha256 = input_sha256(design.board);
        st.drc.rules_revision = gui_ai::design_rules_sha256(design);
        st.drc.refilled_and_reloaded = true;
        st.drc.applicable_checks_passed = true;
        st.drc.locks_preserved = true;
        return st;
    };
    GuiLocalAiPanel panel(host);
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
    // Without a compiled chat runtime, extraction verifies Ed25519 + SHA-256
    // cleanly while install() refuses false activation success.
    CHECK_FALSE(panel.install(archive));
    CHECK(fs::file_size(dest) == bytes);
    CHECK(panel.status().find("Ed25519 and SHA-256 verified") != std::string::npos);
    CHECK(panel.active_pack().empty());
    CHECK_FALSE(panel.readiness().chat_ready);
    GuiLocalAiPanel reopened(host);
    reopened.initialize(root / "prefs", gui_path(KR_NATIVE_WORKER));
    CHECK_FALSE(reopened.install(archive));
    CHECK(reopened.status().find("Ed25519 and SHA-256 verified") != std::string::npos);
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
TEST_CASE_METHOD(Workspace, "Only trusted signed payloads activate", "[gui_local_ai_panel]") {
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
    // Fixture mode must never falsely activate a pack or write active.json.
    CHECK_FALSE(experimental.install(file, true));
    CHECK_FALSE(experimental.readiness().chat_ready);
    CHECK(experimental.readiness().fixture_only);
    CHECK_FALSE(fs::exists(root / "experimental" / "local-ai/active.json"));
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
    // Fixture worker cannot pass installed-host self-test to activate a pack.
    CHECK_FALSE(panel.install(file));
    CHECK_FALSE(panel.readiness().chat_ready);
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

TEST_CASE_METHOD(Workspace, "Ghost placement is revision bound with private preview and one undo", "[gui_cl]") {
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
    cards.preview(doc, 0);
    REQUIRE(doc.preview());
    CHECK(doc.preview()->board != unrouted);
    CHECK_FALSE(doc.dirty());
    REQUIRE(cards.apply(doc));
    CHECK(doc.dirty());
    REQUIRE(cards.undo(doc));
    CHECK(doc.snapshot().design->board == unrouted);
    CHECK_THROWS(cards.preview(doc, 0));
    CHECK_FALSE(cards.undo(doc));
}

TEST_CASE_METHOD(Workspace, "Coach verifies a live pin and applies a single reversible patch", "[gui_cl]") {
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
    REQUIRE(editor.apply_coach(coach.intent, patch));
    CHECK(editor.dirty());
    CHECK_FALSE(editor.apply_coach(coach.intent, patch));
    editor.undo();
    CHECK_FALSE(editor.dirty());
    CHECK_FALSE(editor.apply_coach(coach.intent, patch));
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
}

#ifndef _WIN32
namespace {
// Build a tiny POSIX executable worker script for deterministic readiness tests
// covering scorer-only, missing runtime, corrupt load, and qualified chat probes.
fs::path write_fake_worker(const fs::path& dir, const std::string& name, const std::string& body) {
    const auto script = dir / name;
    {
        std::ofstream out(script, std::ios::binary);
        out << "#!/usr/bin/env python3\n" << body;
    }
    fs::permissions(script, fs::perms::owner_all | fs::perms::group_read | fs::perms::group_exec);
    return script;
}

std::string make_worker_script(const std::string& caps_json, const std::string& st_json,
                               const std::string& load_error = {}, bool allow_score = false) {
    std::ostringstream py;
    py << "import json, sys\n"
       << "CAPS = " << caps_json << "\n"
       << "ST = " << st_json << "\n"
       << "LOAD_ERR = " << (load_error.empty() ? "None" : ("\"" + load_error + "\"")) << "\n"
       << "ALLOW_SCORE = " << (allow_score ? "True" : "False") << "\n"
       << "loaded = False\n"
       << "for line in sys.stdin:\n"
       << "    req = json.loads(line)\n"
       << "    op, key = req['op'], req['id']\n"
       << "    def emit(event, **kw):\n"
       << "        print(json.dumps(dict(protocol_version=1, id=key, event=event, **kw)), flush=True)\n"
       << "    if op == 'probe_capabilities':\n"
       << "        emit('capabilities', **CAPS)\n"
       << "    elif op == 'load_model':\n"
       << "        if LOAD_ERR:\n"
       << "            emit('error', error=LOAD_ERR)\n"
       << "        else:\n"
       << "            loaded = True\n"
       << "            emit('loaded', backend='cpu')\n"
       << "    elif op == 'onnx_score':\n"
       << "        if ALLOW_SCORE:\n"
       << "            emit('score', score=0.5)\n"
       << "        else:\n"
       << "            emit('error', error='backend_unavailable')\n"
       << "    elif op == 'self_test':\n"
       << "        p = dict(ST)\n"
       << "        if 'model_loaded' not in p:\n"
       << "            p['model_loaded'] = loaded\n"
       << "        emit('self_test', **p)\n"
       << "    elif op == 'shutdown':\n"
       << "        emit('shutdown')\n"
       << "        break\n";
    return py.str();
}
} // namespace

TEST_CASE_METHOD(Workspace, "Item 1021: separate readiness probes, independent roles, and no false Ready",
                 "[gui_local_ai_panel][local_ai][item1021]") {
    // 1. Trusted worker resolution rejects missing, relative, UNC, and symlinks.
    CHECK_THROWS(gui_ai::resolve_trusted_worker(root / "missing-worker"));
    CHECK_THROWS(gui_ai::resolve_trusted_worker("relative/hyperroute-ai-worker"));
    CHECK_THROWS(gui_ai::resolve_trusted_worker("//server/share/hyperroute-ai-worker"));
    const auto bin_dir = root / "install-dir" / "bin";
    fs::create_directories(bin_dir);
    const auto installed_bin = bin_dir / "hyperroute-ai-worker";
    std::ofstream(installed_bin) << "x";
    CHECK(gui_ai::resolve_trusted_worker({}, root / "install-dir") == installed_bin);
    const auto link_path = root / "symlink-worker";
    fs::create_symlink(installed_bin, link_path);
    CHECK_THROWS(gui_ai::resolve_trusted_worker(link_path));

    // 2. Missing worker -> isolation fails, chat_ready=false, Item 1025 gaps accounted for.
    {
        GuiLocalAiHost host;
        host.worker_path = root / "nonexistent-worker";
        GuiLocalAiPanel panel(host);
        panel.initialize(root / "prefs-missing");
        const auto r = panel.readiness();
        CHECK(r.installed_host_evidence);
        CHECK_FALSE(r.fixture_only);
        CHECK_FALSE(r.chat_ready);
        CHECK_FALSE(r.scorer_ready);
        CHECK_FALSE(r.vision_ready);
        CHECK(r.isolation.status == "fail");
        CHECK(r.runtime.status == "unavailable");
        CHECK(r.pack_load.status == "not_run");
        CHECK(r.known_answer.status == "not_run");
        CHECK(r.missing_fact_refusal.status == "not_run");
        REQUIRE(r.unavailable_features.size() == 3);
        CHECK(r.unavailable_features[0].find("ai_glassbox_feedback") != std::string::npos);
        CHECK(r.unavailable_features[1].find("ai_hrvault_memory") != std::string::npos);
        CHECK(r.unavailable_features[2].find("ai_pdf_citation_thumbs") != std::string::npos);
    }

    // 3. Fixture worker -> fixture_only=true, installed_host_evidence=false, never chat ready.
    {
        GuiLocalAiHost host;
        host.worker_path = gui_path(KR_NATIVE_WORKER);
        host.fixture_mode = true;
        GuiLocalAiPanel panel(host);
        panel.initialize(root / "prefs-fixture");
        const auto st = panel.self_test();
        CHECK(st.outcome == local_ai_manager::Outcome::Degraded);
        const auto r = panel.readiness();
        CHECK(r.fixture_only);
        CHECK_FALSE(r.installed_host_evidence);
        CHECK_FALSE(r.chat_ready);
        CHECK_FALSE(r.scorer_ready);
        CHECK_FALSE(r.vision_ready);
        CHECK(r.isolation.status == "pass");
        CHECK(r.runtime.status == "fixture_only");
        CHECK(r.pack_load.status == "fixture_only");
        CHECK(r.known_answer.status == "fixture_only");
        CHECK(r.missing_fact_refusal.status == "fixture_only");
    }

    // 4. Missing runtime on real native worker -> runtime unavailable, chat_ready=false.
    {
        GuiLocalAiHost host;
        host.worker_path = gui_path(KR_NATIVE_WORKER);
        GuiLocalAiPanel panel(host);
        panel.initialize(root / "prefs-nort");
        const auto st = panel.self_test();
        CHECK(st.outcome != local_ai_manager::Outcome::Pass);
        const auto r = panel.readiness();
        CHECK(r.installed_host_evidence);
        CHECK_FALSE(r.chat_ready);
        CHECK(r.isolation.status == "pass");
        CHECK(r.runtime.status == "unavailable");
    }

    // Helper to build a signed HRPK0001 bundle for load tests.
    auto make_bundle = [&](const std::string& tier, const std::string& filename, const std::string& payload,
                           const std::string& archive_name, std::string& pinned) {
        const auto src = root / ("src-" + archive_name);
        fs::create_directories(src);
        std::ofstream(src / filename, std::ios::binary) << payload;
        const auto archive = root / archive_name;
        ai_hrpack::create_hrpack(src, archive,
            {"Pack", "1.0", tier, {tier == "MicroOnnx" ? "ONNX" : "GGUF"}, "MIT", "test", true, true, 65536},
            [&](auto, auto data) { pinned = data; return std::string(64, '\xbb'); });
        return archive;
    };

    // 5. Scorer-only setup: scorer_ready=true, chat_ready=false, raw scorer input removed from primary controls.
    {
        const auto script = write_fake_worker(
            root, "worker_scorer",
            make_worker_script(
                R"({"sandbox_enforced":True,"fixture":False,"locality":"100% LOCAL · ZERO NETWORK","llamacpp":False,"mtmd":False,"onnxruntime":True,"scorer_ready":True,"vision_ready":False,"devices":["cpu"]})",
                R"({"sandbox_enforced":True,"fixture":False,"locality":"100% LOCAL · ZERO NETWORK","runtime_ok":True,"model_loaded":False,"scorer_ready":True,"vision_ready":False,"grounded_json":False,"missing_input_refused":False})",
                {}, true));
        std::string pinned;
        const auto archive = make_bundle("MicroOnnx", "model.onnx", "onnxbytes", "scorer.hrpack", pinned);
        GuiLocalAiHost host;
        host.worker_path = script;
        host.verify = [&](auto id, auto data, auto hex) {
            return id == "test" && data == pinned && hex == std::string(128, 'b');
        };
        GuiLocalAiPanel panel(host);
        panel.initialize(root / "prefs-scorer");
        CHECK_FALSE(panel.install(archive));
        const auto r = panel.readiness();
        CHECK(r.installed_host_evidence);
        CHECK(r.scorer_ready);
        CHECK_FALSE(r.chat_ready);
        CHECK_FALSE(r.vision_ready);
        CHECK(r.runtime.status == "unavailable");
        // Direct scorer worker stream refuses raw FP32 chat input.
        gui_ai::Worker w(script, false);
        local_ai_manager::Manifest m;
        m.tier = local_ai_manager::Tier::Tier1_OnnxMicro;
        m.release_approved = m.evaluation_item634_passed = true;
        m.files.push_back({"model.onnx", input_sha256("onnxbytes"), 9});
        w.load(root / "src-scorer.hrpack", m);
        CHECK(w.score_only());
        CHECK(w.scorer_ready());
        CHECK_FALSE(w.chat_ready());
        ai_copilot::InferenceRequest req;
        req.question = "1.0 2.0";
        req.cancelled = std::make_shared<std::atomic<bool>>(false);
        bool refused_scorer_chat = false;
        try {
            w.stream(req, std::string(64, 'a'), [](std::string) {});
        } catch (const std::exception& e) {
            refused_scorer_chat = std::string(e.what()).find("Scorer-only") != std::string::npos;
        }
        CHECK(refused_scorer_chat);
    }

    // 6. Corrupt pack / failed load -> pack_load=fail, chat_ready=false, install=false.
    {
        const auto script = write_fake_worker(
            root, "worker_corrupt",
            make_worker_script(
                R"({"sandbox_enforced":True,"fixture":False,"locality":"100% LOCAL · ZERO NETWORK","llamacpp":True,"mtmd":False,"onnxruntime":False,"scorer_ready":False,"vision_ready":False,"devices":["cpu"]})",
                R"({"sandbox_enforced":True,"fixture":False,"locality":"100% LOCAL · ZERO NETWORK","runtime_ok":True,"model_loaded":False,"scorer_ready":False,"vision_ready":False,"grounded_json":False,"missing_input_refused":False})",
                "corrupt_gguf"));
        std::string pinned;
        const auto archive = make_bundle("Fast4B", "model.gguf", "corrupt", "corrupt.hrpack", pinned);
        GuiLocalAiHost host;
        host.worker_path = script;
        host.verify = [&](auto id, auto data, auto hex) {
            return id == "test" && data == pinned && hex == std::string(128, 'b');
        };
        GuiLocalAiPanel panel(host);
        panel.initialize(root / "prefs-corrupt");
        CHECK_FALSE(panel.install(archive));
        const auto r = panel.readiness();
        CHECK_FALSE(r.chat_ready);
        CHECK(r.pack_load.status == "fail");
        CHECK(r.pack_load.detail.find("corrupt_gguf") != std::string::npos);
    }

    // 7. Qualified model that passes ALL 5 probes -> chat_ready=true, vision checked independently.
    {
        const auto script = write_fake_worker(
            root, "worker_qualified",
            make_worker_script(
                R"({"sandbox_enforced":True,"fixture":False,"locality":"100% LOCAL · ZERO NETWORK","llamacpp":True,"mtmd":True,"onnxruntime":False,"scorer_ready":False,"vision_ready":True,"devices":["cpu"]})",
                R"({"sandbox_enforced":True,"fixture":False,"locality":"100% LOCAL · ZERO NETWORK","runtime_ok":True,"scorer_ready":False,"vision_ready":True,"grounded_json":True,"missing_input_refused":True})"));
        std::string pinned;
        const auto archive = make_bundle("Fast4B", "model.gguf", "validgguf", "good.hrpack", pinned);
        GuiLocalAiHost host;
        host.worker_path = script;
        host.verify = [&](auto id, auto data, auto hex) {
            return id == "test" && data == pinned && hex == std::string(128, 'b');
        };
        GuiLocalAiPanel panel(host);
        panel.initialize(root / "prefs-good");
        REQUIRE(panel.install(archive));
        const auto r = panel.readiness();
        CHECK(r.installed_host_evidence);
        CHECK_FALSE(r.fixture_only);
        CHECK(r.chat_ready);
        CHECK(r.chat_role.status == "chat ready");
        CHECK(r.vision_ready);
        CHECK_FALSE(r.scorer_ready);
        CHECK(r.isolation.status == "pass");
        CHECK(r.runtime.status == "pass");
        CHECK(r.pack_load.status == "pass");
        CHECK(r.known_answer.status == "pass");
        CHECK(r.missing_fact_refusal.status == "pass");
        CHECK(panel.active_pack() == "Pack 1.0");
    }

    // 8. Isolation failure (sandbox_enforced=False) -> isolation=fail, chat_ready=false.
    {
        const auto script = write_fake_worker(
            root, "worker_nosandbox",
            make_worker_script(
                R"({"sandbox_enforced":False,"fixture":False,"locality":"100% LOCAL · ZERO NETWORK","llamacpp":True,"mtmd":False,"onnxruntime":False,"scorer_ready":False,"vision_ready":False,"devices":["cpu"]})",
                R"({"sandbox_enforced":False,"fixture":False,"locality":"100% LOCAL · ZERO NETWORK","runtime_ok":True,"scorer_ready":False,"vision_ready":False,"grounded_json":True,"missing_input_refused":True})"));
        GuiLocalAiHost host;
        host.worker_path = script;
        GuiLocalAiPanel panel(host);
        panel.initialize(root / "prefs-nosandbox");
        const auto r = panel.readiness();
        CHECK(r.isolation.status == "fail");
        CHECK_FALSE(r.chat_ready);
    }

    // 9. Qualified model passes known_answer but FAILS missing_fact_refusal -> chat_ready=false!
    {
        const auto script = write_fake_worker(
            root, "worker_norefuse",
            make_worker_script(
                R"({"sandbox_enforced":True,"fixture":False,"locality":"100% LOCAL · ZERO NETWORK","llamacpp":True,"mtmd":False,"onnxruntime":False,"scorer_ready":False,"vision_ready":False,"devices":["cpu"]})",
                R"({"sandbox_enforced":True,"fixture":False,"locality":"100% LOCAL · ZERO NETWORK","runtime_ok":True,"scorer_ready":False,"vision_ready":False,"grounded_json":True,"missing_input_refused":False})"));
        std::string pinned;
        const auto archive = make_bundle("Fast4B", "model.gguf", "validgguf2", "norefuse.hrpack", pinned);
        GuiLocalAiHost host;
        host.worker_path = script;
        host.verify = [&](auto id, auto data, auto hex) {
            return id == "test" && data == pinned && hex == std::string(128, 'b');
        };
        GuiLocalAiPanel panel(host);
        panel.initialize(root / "prefs-norefuse");
        CHECK_FALSE(panel.install(archive));
        const auto r = panel.readiness();
        CHECK_FALSE(r.chat_ready);
        CHECK(r.pack_load.status == "fail");
        CHECK(r.pack_load.detail.find("chat readiness probes") != std::string::npos);
    }

    // 10. Experimental (unapproved) pack cannot report chat ready even with allow=true.
    {
        const auto script = write_fake_worker(
            root, "worker_exp",
            make_worker_script(
                R"({"sandbox_enforced":True,"fixture":False,"locality":"100% LOCAL · ZERO NETWORK","llamacpp":True,"mtmd":False,"onnxruntime":False,"scorer_ready":False,"vision_ready":False,"devices":["cpu"]})",
                R"({"sandbox_enforced":True,"fixture":False,"locality":"100% LOCAL · ZERO NETWORK","runtime_ok":True,"scorer_ready":False,"vision_ready":False,"grounded_json":True,"missing_input_refused":True})"));
        const auto src = root / "src-exp";
        fs::create_directories(src);
        std::ofstream(src / "model.gguf", std::ios::binary) << "expgguf";
        const auto archive = root / "exp.hrpack";
        std::string pinned;
        ai_hrpack::create_hrpack(src, archive,
            {"ExpPack", "0.1", "Fast4B", {"GGUF"}, "MIT", "test", false, false, 65536},
            [&](auto, auto data) { pinned = data; return std::string(64, '\xcc'); });
        GuiLocalAiHost host;
        host.worker_path = script;
        host.verify = [&](auto id, auto data, auto hex) {
            return id == "test" && data == pinned && hex == std::string(128, 'c');
        };
        GuiLocalAiPanel panel(host);
        panel.initialize(root / "prefs-exp");
        CHECK_FALSE(panel.install(archive, true));
        const auto r = panel.readiness();
        CHECK_FALSE(r.chat_ready);
    }
}
#endif

TEST_CASE_METHOD(Workspace, "Item 1021: stale evidence invalidation, delayed capture retry, and mid-reply switch",
                 "[gui_local_ai_panel][local_ai][item1021]") {
    const auto board_a = root / "board_a.kicad_pcb";
    const auto board_b = root / "board_b.kicad_pcb";
    std::ofstream(board_a, std::ios::binary) << power_board;
    auto other_board = power_board;
    other_board.replace(other_board.find("BX4508"), 6, "OTHER9");
    std::ofstream(board_b, std::ios::binary) << other_board;

    GuiDocument doc;
    doc.open(board_a);
    GuiPcb view;
    view.load(doc.snapshot(), true);

    std::atomic<bool> started{false}, release{false};
    GuiLocalAiHost host;
    host.worker_path = gui_path(KR_NATIVE_WORKER);
    host.fixture_mode = true;
    host.stream = [&](const ai_copilot::InferenceRequest& req, const std::function<void(std::string)>& emit) {
        started = true;
        while (!release && !*req.cancelled) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (!*req.cancelled) emit("STALE_BOARD_A_ANSWER");
        return ai_copilot::KvState{};
    };
    GuiLocalAiPanel panel(host);
    panel.initialize(root / "prefs-switch");
    panel.sync(doc, view);
    REQUIRE(panel.transcript() != nullptr);

    // 1. Switch board mid-reply -> cancels turn and leaves zero stale evidence.
    panel.ask("U1");
    const auto wait_start = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!started && std::chrono::steady_clock::now() < wait_start)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    REQUIRE(started);

    doc.open(board_b);
    // Delayed capture retry at the same revision: view still holds board_a -> sync throws without poisoning revision!
    REQUIRE_THROWS(panel.sync(doc, view));
    CHECK(panel.transcript() == nullptr);
    release = true;

    // Now canvas catches up at the SAME doc.revision() -> retry MUST succeed!
    view.load(doc.snapshot(), true);
    REQUIRE_NOTHROW(panel.sync(doc, view));
    REQUIRE(panel.transcript() != nullptr);
    panel.poll();
    CHECK(panel.transcript()->buffer().find("STALE_BOARD_A_ANSWER") == std::string::npos);

    // 2. Closing the board invalidates all evidence.
    doc.close();
    panel.sync(doc, view);
    CHECK(panel.transcript() == nullptr);
    CHECK(panel.findings() == 0);
}

TEST_CASE_METHOD(Workspace, "Item 1021: live non-first net selection, rule source, and ambiguous scope prompt",
                 "[gui_local_ai_panel][local_ai][item1021]") {
    const std::string multi_net_board = R"((kicad_pcb (version 20260206) (generator "pcbnew")
      (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
      (net 1 "FIRST_NET") (net 2 "SECOND_NET") (net 3 "GND") (net 4 "VCC")
      (footprint "Pkg" (layer "F.Cu") (at 10 10)
        (property "Reference" "U1") (property "Value" "MCU")
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "FIRST_NET"))
        (pad "2" smd rect (at 0 4) (size 1 1) (layers "F.Cu") (net 2 "SECOND_NET")))
      (footprint "Pkg" (layer "F.Cu") (at 30 10)
        (property "Reference" "U2") (property "Value" "LOAD")
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "FIRST_NET"))
        (pad "2" smd rect (at 0 4) (size 1 1) (layers "F.Cu") (net 2 "SECOND_NET")))
      (segment (start 10 10) (end 30 10) (width 0.25) (layer "F.Cu") (net 1))
      (segment (start 10 14) (end 30 14) (width 0.25) (layer "F.Cu") (net 2))
      (zone (net 3) (net_name "GND") (layer "B.Cu") (polygon (pts (xy 0 0) (xy 40 0) (xy 40 20) (xy 0 20))))
      (zone (net 4) (net_name "VCC") (layer "B.Cu") (polygon (pts (xy 0 22) (xy 40 22) (xy 40 30) (xy 0 30))))
      (gr_rect (start 0 0) (end 40 32) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))))";
    std::ofstream(path, std::ios::binary) << multi_net_board;
    std::ofstream(fs::path(path).replace_extension(".kicad_dru"), std::ios::binary) << "(version 1)\n";

    GuiDocument doc;
    doc.open(path);
    GuiPcb view;
    view.load(doc.snapshot(), true);
    GuiLocalAiPanel panel;
    panel.sync(doc, view);

    // Select a non-first net (SECOND_NET, not FIRST_NET).
    BoardSearchHit net_hit;
    net_hit.target.kind = BoardObjectKind::Net;
    const auto& nets = view.board().nets;
    auto it = std::ranges::find(nets, "SECOND_NET", &KiCadNet::name);
    REQUIRE(it != nets.end());
    net_hit.target.primary_index = static_cast<std::size_t>(it - nets.begin());

    // Two candidate planes (GND and VCC) without explicit choice -> asks about ambiguous scope!
    CHECK_FALSE(panel.run_engineering_tool(1, doc, view, net_hit));
    CHECK(panel.engineering_ambiguous());
    CHECK(panel.engineering_prompt().find("GND") != std::string::npos);
    CHECK(panel.engineering_prompt().find("VCC") != std::string::npos);

    // Explicit reference plane resolves ambiguity and measures SECOND_NET (NOT FIRST_NET) with layer, endpoints, and rule source!
    REQUIRE(panel.run_engineering_tool(1, doc, view, net_hit, "GND"));
    CHECK_FALSE(panel.engineering_ambiguous());
    const auto res = panel.engineering_result();
    INFO(res);
    CHECK(res.find("SECOND_NET") != std::string::npos);
    CHECK(res.find("FIRST_NET") == std::string::npos);
    CHECK(res.find("F.Cu") != std::string::npos);
    CHECK(res.find("B.Cu") != std::string::npos);
    CHECK(res.find(".kicad_dru") != std::string::npos);
}

TEST_CASE_METHOD(Workspace, "Item 1021: action scope, board-wide consent, fail-closed Apply, and exact Undo",
                 "[gui_local_ai_panel][local_ai][item1021]") {
    const std::string two_via_board = R"((kicad_pcb (version 20240108) (generator "test")
      (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
      (net 1 "DATA") (net 2 "CLK")
      (footprint "pkg" (layer "F.Cu") (at 10 10) (property "Reference" "U1") (property "Value" "A")
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "DATA"))
        (pad "2" smd rect (at 0 5) (size 1 1) (layers "F.Cu") (net 2 "CLK")))
      (footprint "pkg" (layer "F.Cu") (at 20 10) (property "Reference" "U2") (property "Value" "B")
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "DATA"))
        (pad "2" smd rect (at 0 5) (size 1 1) (layers "F.Cu") (net 2 "CLK")))
      (segment (start 10 10) (end 20 10) (width 0.25) (layer "F.Cu") (net 1))
      (segment (start 10 15) (end 20 15) (width 0.25) (layer "F.Cu") (net 2))
      (via (at 20 10) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))
      (via (at 20 15) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 2))
      (gr_rect (start 2 2) (end 28 24) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))))";
    std::ofstream(path, std::ios::binary) << two_via_board;
    const auto dru_path = fs::path(path).replace_extension(".kicad_dru");
    std::ofstream(dru_path, std::ios::binary) << "(version 1)\n";

    GuiDocument doc;
    doc.open(path);
    GuiPcb view;
    view.load(doc.snapshot(), true);
    const auto initial = doc.snapshot();

    // 1. Unavailable CLI: preview runs local checks, marks kicad_drc unavailable (never empty complete), blocks Apply!
    {
        GuiLocalAiHost no_cli_host;
        no_cli_host.kicad_cli = gui_path_text(root / "missing-kicad-cli");
        GuiLocalAiPanel panel(no_cli_host);
        panel.sync(doc, view);
        REQUIRE(panel.findings() >= 2);
        const auto scope = panel.inspect_repair_scope(doc, view, 0);
        REQUIRE(scope.has_value());
        CHECK(scope->repair_name == "Remove dangling via");
        CHECK(scope->board_wide);
        CHECK(scope->consent_required);
        CHECK(scope->affected_objects.size() == 2);

        // Without explicit board-wide consent -> preview refused!
        CHECK_FALSE(panel.preview(doc, view, 0, false));
        CHECK(panel.status().find("Board-wide") != std::string::npos);

        // With explicit board-wide consent -> preview succeeds in preview-only mode (DRC unavailable), Apply blocked!
        REQUIRE(panel.preview(doc, view, 0, true));
        const auto checks = panel.last_repair_checks();
        auto find_check = [&](std::string_view name) {
            auto it = std::ranges::find(checks, name, &GuiRepairCheckStatus::name);
            REQUIRE(it != checks.end());
            return *it;
        };
        CHECK(find_check("continuity").status == "pass");
        CHECK(find_check("exact_cpu").status == "pass");
        CHECK(find_check("dfm_hygiene").status == "pass");
        CHECK(find_check("kicad_drc").status == "unavailable");
        CHECK(find_check("erc").status == "inapplicable");
        CHECK(find_check("si").status == "inapplicable");
        CHECK_FALSE(panel.apply(doc));
        CHECK_FALSE(doc.dirty());
    }

    // 2. Equal-count / different-fault DRC swap & wrong board digest -> preview refused!
    {
        GuiLocalAiHost host;
        host.drc_verify = [&](const GuiDesign& design, const std::string& bytes) {
            ai_workflows::RoutingState st;
            st.board_sha256 = input_sha256(design.board);
            st.drc.rules_revision = gui_ai::design_rules_sha256(design);
            st.drc.refilled_and_reloaded = true;
            st.drc.locks_preserved = true;
            const bool is_before = (bytes == design.board);
            st.drc.faults.insert({"clearance", is_before ? "fault-A/uuid1" : "fault-B/uuid2", "F.Cu", 1000, 2000});
            return st;
        };
        GuiLocalAiPanel panel(host);
        panel.sync(doc, view);
        CHECK_FALSE(panel.preview(doc, view, 0, true));
        CHECK(panel.status().find("New or swapped KiCad DRC fault") != std::string::npos);

        // DRC result bound to a different board digest -> preview refused!
        GuiLocalAiHost wrong_digest_host;
        wrong_digest_host.drc_verify = [&](const GuiDesign& design, const std::string&) {
            ai_workflows::RoutingState st;
            st.board_sha256 = std::string(64, '0');
            st.drc.rules_revision = gui_ai::design_rules_sha256(design);
            st.drc.refilled_and_reloaded = true;
            st.drc.locks_preserved = true;
            return st;
        };
        GuiLocalAiPanel panel2(wrong_digest_host);
        panel2.sync(doc, view);
        CHECK_FALSE(panel2.preview(doc, view, 0, true));
        CHECK(panel2.status().find("different board digest") != std::string::npos);
    }

    // 3. Lost connectivity & exact CPU clearance checks fail closed directly.
    {
        auto broken_board = two_via_board;
        const auto seg_pos = broken_board.find("(segment (start 10 10)");
        broken_board.erase(seg_pos, broken_board.find('\n', seg_pos) - seg_pos + 1);
        const auto cpu = gui_ai::verify_exact_cpu_and_continuity(*initial.design, broken_board);
        CHECK_FALSE(cpu.continuity_ok);
        CHECK(cpu.continuity_detail.find("DATA") != std::string::npos);
    }

    // 4. View Only, missing recovery, rules-only change, no CleanReroute feedback, and exact byte Undo!
    {
        bool recovery_ok = true;
        GuiLocalAiHost host;
        host.recovery_available = [&] { return recovery_ok; };
        host.drc_verify = [](const GuiDesign& design, const std::string&) {
            ai_workflows::RoutingState st;
            st.board_sha256 = input_sha256(design.board);
            st.drc.rules_revision = gui_ai::design_rules_sha256(design);
            st.drc.refilled_and_reloaded = true;
            st.drc.applicable_checks_passed = true;
            st.drc.locks_preserved = true;
            return st;
        };
        GuiLocalAiPanel panel(host);
        panel.sync(doc, view);

        // Enable workspace house-style learner to prove cleanup is NEVER recorded as CleanReroute.
        ai_house_style::Learner learner(root);
        learner.set_learning_opt_in(true);
        REQUIRE(learner.save());

        REQUIRE(panel.preview(doc, view, 0, true));

        // View Only blocks Apply
        panel.set_view_only(true);
        CHECK_FALSE(panel.apply(doc));
        CHECK(panel.status().find("View Only") != std::string::npos);
        CHECK_FALSE(doc.dirty());
        panel.set_view_only(false);

        // Missing recovery blocks Apply
        recovery_ok = false;
        CHECK_FALSE(panel.apply(doc));
        CHECK(panel.status().find("Undo/recovery") != std::string::npos);
        CHECK_FALSE(doc.dirty());
        recovery_ok = true;

        // Rules-only change (same board bytes, modified .kicad_dru) blocks Apply!
        std::ofstream(dru_path, std::ios::binary) << "(version 1)\n(rule \"tight\" (constraint clearance (min 0.3mm)))\n";
        doc.open(path);
        CHECK_FALSE(panel.apply(doc));
        CHECK_FALSE(doc.dirty());

        // Restore .kicad_dru, re-sync, preview, Apply, verify no CleanReroute feedback, and exact Undo!
        std::ofstream(dru_path, std::ios::binary) << "(version 1)\n";
        doc.open(path);
        view.load(doc.snapshot(), true);
        const auto exact_start = doc.snapshot();
        panel.sync(doc, view);
        REQUIRE(panel.preview(doc, view, 0, true));
        REQUIRE(panel.apply(doc));
        CHECK(doc.dirty());
        CHECK(read_kicad_pcb(doc.snapshot().design->board).vias.empty());

        ai_house_style::Learner after_learner(root);
        after_learner.set_learning_opt_in(true);
        after_learner.load();
        CHECK(after_learner.counts(ai_house_style::FixStrategyKind::CleanReroute,
                                   ai_house_style::Discipline::Routing).accepted == 0);

        REQUIRE(panel.undo(doc));
        const auto restored = doc.snapshot();
        CHECK(restored.design->board == exact_start.design->board);
        CHECK(restored.design->project == exact_start.design->project);
        CHECK(restored.design->rules == exact_start.design->rules);
        CHECK_FALSE(doc.dirty());
        CHECK_FALSE(doc.can_undo());
    }

    // 5. Exact CPU verify_routes() regression rejects a new track-to-track clearance violation.
    {
        auto clash_board = two_via_board;
        clash_board.insert(clash_board.find("(gr_rect"),
                           " (segment (start 10 10.1) (end 20 10.1) (width 0.25) (layer \"F.Cu\") (net 2))\n");
        const auto cpu = gui_ai::verify_exact_cpu_and_continuity(*initial.design, clash_board);
        CHECK(cpu.continuity_ok);
        CHECK_FALSE(cpu.exact_cpu_ok);
        CHECK(cpu.exact_cpu_detail.find("new violation") != std::string::npos);
    }

    // 6. Real KiCad 10.0.9 CLI refill & DRC comparison end-to-end when kicad-cli is configured.
    {
        gui_ai::Engineering cli_probe;
        cli_probe.reset(initial, view.board());
        if (!cli_probe.cli.empty() && fs::exists(gui_path(cli_probe.cli))) {
            GuiLocalAiHost real_cli_host;
            real_cli_host.kicad_cli = cli_probe.cli;
            GuiLocalAiPanel panel(real_cli_host);
            panel.sync(doc, view);
            REQUIRE(panel.preview(doc, view, 0, true));
            const auto checks = panel.last_repair_checks();
            auto it = std::ranges::find(checks, "kicad_drc", &GuiRepairCheckStatus::name);
            REQUIRE(it != checks.end());
            INFO(it->detail);
            CHECK(it->status == "pass");
            REQUIRE(panel.apply(doc));
            REQUIRE(panel.undo(doc));
            CHECK(doc.snapshot().design->board == initial.design->board);

            // Also run real kicad-cli DRC on a board with an actual copper clearance violation
            // so full fault identity (rule, sorted item UUIDs, layer, pos) parsing is verified end-to-end.
            auto violation_board = two_via_board;
            violation_board.insert(
                violation_board.find("(gr_rect"),
                " (segment (start 10 10.1) (end 20 10.1) (width 0.25) (layer \"F.Cu\") (net 2))\n");
            const auto drc_state = gui_ai::run_kicad_drc_check(cli_probe.cli, *initial.design, violation_board);
            CHECK(drc_state.drc.refilled_and_reloaded);
            CHECK_FALSE(drc_state.drc.faults.empty());
            CHECK_FALSE(drc_state.drc.applicable_checks_passed);
        }
    }

    // 7. Render both Setup and Copilot frames (covering readiness probes, roles, Item 1025 gaps,
    //    board-wide consent UI, selected track context, and View Only UI).
    {
        view.resize({800, 600});
        view.fit();
        view.pick(view.camera().screen({15000, 10000}));
        GuiLocalAiHost host;
        host.kicad_cli = gui_path_text(root / "missing-kicad-cli");
        GuiLocalAiPanel panel(host);
        panel.initialize(root / "prefs-ui", root / "missing-worker");
        panel.set_view_only(true);
        CHECK(panel.view_only());
        panel.sync(doc, view);
        Frame frame;
        panel.toggle();
        frame.render(panel, doc, view);
        CHECK_FALSE(panel.preview(doc, view, 0, false));
        frame.render(panel, doc, view);
        REQUIRE(panel.preview(doc, view, 0, true));
        REQUIRE(panel.last_repair_summary().has_value());
        frame.render(panel, doc, view);
        auto* drawer = ImGui::FindWindowByName("Local copilot");
        REQUIRE(drawer);
        ImGui::ActivateItemByID(drawer->GetID("Pack manager"));
        frame.render(panel, doc, view);
        frame.render(panel, doc, view);
        panel.invalidate("Manual invalidation");
        CHECK(panel.transcript() == nullptr);
        CHECK_FALSE(panel.run_engineering_tool(1, doc, view, std::nullopt));
    }
}

TEST_CASE_METHOD(Workspace, "Item 1021: orphan stub repair, unsupported rule, DRC edge cases, and live pick binding",
                 "[gui_local_ai_panel][local_ai][item1021]") {
    // 1. design_rule_source and compare_drc_by_fault_identity edge cases.
    {
        GuiDesign d;
        CHECK(gui_ai::design_rule_source(d).find("board defaults") != std::string::npos);
        d.project = "{}";
        CHECK(gui_ai::design_rule_source(d) == ".kicad_pro");
        d.rules = "(version 1)";
        CHECK(gui_ai::design_rule_source(d) == ".kicad_pro + .kicad_dru");
        d.project.reset();
        CHECK(gui_ai::design_rule_source(d) == ".kicad_dru");

        ai_repair::Evidence before, after;
        std::string detail;
        CHECK_FALSE(gui_ai::compare_drc_by_fault_identity(before, after, detail));
        CHECK(detail.find("Incomplete") != std::string::npos);
        before.refilled_and_reloaded = after.refilled_and_reloaded = true;
        before.rules_revision = "r1";
        after.rules_revision = "r2";
        CHECK_FALSE(gui_ai::compare_drc_by_fault_identity(before, after, detail));
        CHECK(detail.find("Rules changed") != std::string::npos);
        after.rules_revision = "r1";
        after.locks_preserved = false;
        CHECK_FALSE(gui_ai::compare_drc_by_fault_identity(before, after, detail));
        CHECK(detail.find("locked copper") != std::string::npos);
    }

    // 2. Orphan stub scope/preview/apply/undo + unsupported hygiene finding (redundant loop).
    {
        const std::string stub_and_loop_board = R"((kicad_pcb (version 20260206) (generator "pcbnew")
          (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
          (net 1 "SIG") (net 2 "LOOP")
          (footprint "pkg" (layer "F.Cu") (at 10 10) (property "Reference" "U1") (property "Value" "A")
            (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "SIG"))
            (pad "2" smd rect (at 0 10) (size 1 1) (layers "F.Cu") (net 2 "LOOP")))
          (footprint "pkg" (layer "F.Cu") (at 20 10) (property "Reference" "U2") (property "Value" "B")
            (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "SIG"))
            (pad "2" smd rect (at 0 10) (size 1 1) (layers "F.Cu") (net 2 "LOOP")))
          (segment (start 10 10) (end 20 10) (width 0.25) (layer "F.Cu") (net 1))
          (segment (start 15 10) (end 15 14) (width 0.25) (layer "F.Cu") (net 1))
          (segment (start 10 20) (end 20 20) (width 0.25) (layer "F.Cu") (net 2))
          (segment (start 10 20) (end 15 24) (width 0.25) (layer "F.Cu") (net 2))
          (segment (start 15 24) (end 20 20) (width 0.25) (layer "F.Cu") (net 2))
          (gr_rect (start 2 2) (end 28 28) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))))";
        const auto p = root / "stub_loop.kicad_pcb";
        std::ofstream(p, std::ios::binary) << stub_and_loop_board;
        GuiDocument doc;
        doc.open(p);
        GuiPcb view;
        view.load(doc.snapshot(), true);
        view.resize({800, 600});
        view.fit();

        GuiLocalAiHost host;
        host.worker_path = gui_path(KR_NATIVE_WORKER);
        host.fixture_mode = true;
        host.drc_verify = [](const GuiDesign& design, const std::string&) {
            ai_workflows::RoutingState st;
            st.board_sha256 = input_sha256(design.board);
            st.drc.rules_revision = gui_ai::design_rules_sha256(design);
            st.drc.refilled_and_reloaded = true;
            st.drc.applicable_checks_passed = true;
            st.drc.locks_preserved = true;
            return st;
        };
        GuiLocalAiPanel panel(host);
        panel.initialize(root / "prefs-stub");
        panel.sync(doc, view);
        REQUIRE(panel.findings() >= 2);

        std::optional<std::size_t> stub_row, unsupported_row;
        for (std::size_t i = 0; i < panel.findings(); ++i) {
            const auto sc = panel.inspect_repair_scope(doc, view, i);
            REQUIRE(sc.has_value());
            if (sc->repair_name == "Remove orphan stub") stub_row = i;
            if (!sc->supported) unsupported_row = i;
        }
        REQUIRE(stub_row.has_value());
        REQUIRE(unsupported_row.has_value());
        CHECK_FALSE(panel.preview(doc, view, *unsupported_row));
        REQUIRE(panel.preview(doc, view, *stub_row, false));

        // Render with viewport fitted so coach hints, repair buttons, and Setup with worker render.
        Frame frame;
        panel.toggle();
        frame.render(panel, doc, view);
        ImGui::NewFrame();
        ImGui::Begin("Canvas");
        panel.pins(view, {0, 0});
        ImGui::End();
        ImGui::Render();
        frame.render(panel, doc, view);
        auto* drawer = ImGui::FindWindowByName("Local copilot");
        REQUIRE(drawer);
        ImGui::ActivateItemByID(drawer->GetID("Pack manager"));
        frame.render(panel, doc, view);
        frame.render(panel, doc, view);

        REQUIRE(panel.apply(doc));
        REQUIRE(panel.undo(doc));
        CHECK(doc.snapshot().design->board == stub_and_loop_board);
    }

    // 3. Live GuiPcb::pick across Part, Pad, Segment, Arc, Via, Zone + Pin/Part search hits + Z0 ambiguity.
    {
        const std::string rich_board = R"((kicad_pcb (version 20260206) (generator "pcbnew")
          (layers (0 "F.Cu" signal) (31 "B.Cu" signal))
          (setup (stackup
            (layer "F.Cu" (type "copper") (thickness 0.035))
            (layer "dielectric 1" (type "core") (thickness 0.2) (material "FR4") (epsilon_r 4.2))
            (layer "B.Cu" (type "copper") (thickness 0.035))))
          (net 1 "SIG_A") (net 2 "SIG_B") (net 3 "GND")
          (footprint "Pkg" (layer "F.Cu") (at 10 10)
            (property "Reference" "U1") (property "Value" "IC1")
            (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "SIG_A"))
            (pad "2" smd rect (at 0 5) (size 1 1) (layers "F.Cu") (net 2 "SIG_B")))
          (footprint "Pkg" (layer "F.Cu") (at 30 10)
            (property "Reference" "U2") (property "Value" "IC2")
            (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "SIG_A"))
            (pad "2" smd rect (at 0 5) (size 1 1) (layers "F.Cu") (net 2 "SIG_B")))
          (segment (start 10 10) (end 20 10) (width 0.25) (layer "F.Cu") (net 1))
          (segment (start 20 10) (end 30 10) (width 0.45) (layer "F.Cu") (net 1))
          (segment (start 10 15) (end 30 15) (width 0.30) (layer "F.Cu") (net 2))
          (arc (start 12 22) (mid 16 24) (end 20 22) (width 0.25) (layer "F.Cu") (net 2))
          (via (at 25 22) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net 2))
          (zone (net 3) (net_name "GND") (layer "B.Cu") (polygon (pts (xy 0 0) (xy 40 0) (xy 40 30) (xy 0 30))))
          (gr_rect (start 0 0) (end 40 30) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))))";
        const auto p = root / "rich.kicad_pcb";
        std::ofstream(p, std::ios::binary) << rich_board;
        GuiDocument doc;
        doc.open(p);
        GuiPcb view;
        view.load(doc.snapshot(), true);
        view.resize({800, 600});
        view.fit();

        gui_ai::Engineering eng;
        eng.reset(doc.snapshot(), view.board());
        CHECK(eng.reference.reference_net == "GND");
        CHECK(eng.bound_plane_layer_name == "B.Cu");

        // Part hit on U1 (2 nets) -> ambiguous!
        BoardSearchHit part_hit;
        part_hit.target.kind = BoardObjectKind::Part;
        part_hit.target.primary_index = 0;
        eng.bind_selection(view, part_hit, *doc.snapshot().design);
        CHECK(eng.ambiguous);
        CHECK(eng.ambiguity_prompt.find("SIG_A") != std::string::npos);
        CHECK(eng.ambiguity_prompt.find("SIG_B") != std::string::npos);
        CHECK_THROWS(eng.run(1));
        CHECK_THROWS(eng.run(3));

        // Pin hit on U1.2 -> unambiguously binds to SIG_B on F.Cu!
        BoardSearchHit pin_hit;
        pin_hit.target.kind = BoardObjectKind::Pin;
        pin_hit.target.primary_index = 0;
        pin_hit.target.secondary_index = 1;
        eng.bind_selection(view, pin_hit, *doc.snapshot().design);
        CHECK_FALSE(eng.ambiguous);
        CHECK(eng.reference.signal_net == "SIG_B");
        CHECK(eng.bound_endpoints == "U1.2");
        CHECK(eng.bound_signal_layer_name == "F.Cu");

        // Live canvas picks across Segment, Arc, Via, Pad, Part (courtyard/body), Zone
        for (const Vec2 pt : {Vec2{15000, 15000}, Vec2{16000, 24000}, Vec2{25000, 22000},
                              Vec2{10000, 10000}, Vec2{10000, 12500}, Vec2{5000, 5000}}) {
            view.pick(view.camera().screen(pt));
            eng.bind_selection(view, std::nullopt, *doc.snapshot().design);
        }
        // Also test Engineering::unblock stale-snapshot guard.
        {
            const auto cur = doc.snapshot();
            const GuiSnapshot stale{cur.revision + 99, cur.design};
            CHECK_THROWS(eng.unblock(stale));
        }

        // Z0 measurement via panel.ask(): SIG_A has 2 widths -> ambiguous; SIG_B has 1 width -> verified Z0!
        GuiLocalAiPanel panel;
        panel.sync(doc, view);
        auto ask_and_wait = [&](const std::string& q) {
            panel.ask(q);
            const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (panel.transcript()->state() == ai_copilot::TurnState::Streaming &&
                   std::chrono::steady_clock::now() < end) {
                panel.poll();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            return panel.transcript()->buffer();
        };
        const auto amb = ask_and_wait("SIG_A");
        CHECK(amb.find("Z0 scope ambiguous") != std::string::npos);
        const auto exact = ask_and_wait("SIG_B");
        CHECK(exact.find("Z0") != std::string::npos);
        CHECK(exact.find("F.Cu") != std::string::npos);

        // PlacementCards::apply respects view_only
        gui_ai::PlacementCards cards;
        CHECK_FALSE(cards.apply(doc, true));
    }
}
