// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_constraint_matrix.hpp"
#include "kr/gui_rule_lens.hpp"
#include "kr/input_sha256.hpp"
#include "test_environment.hpp"

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <future>
#include <iostream>

namespace {
using namespace kr;
using dru_author::Names;
namespace fs = std::filesystem;
std::string sample_board() {
    std::ifstream file(fs::path(KR_SOURCE_DIR) / "tests/fixtures/rule-lens.kicad_pcb", std::ios::binary);
    REQUIRE(file.good());
    return {std::istreambuf_iterator<char>(file), {}};
}
const std::string limits = R"dru((version 1)
(rule "Default width" (constraint track_width (min 0.1mm)))
(rule "Bus" (priority 3) (layer "F.Cu") (condition "A.NetName == 'USB+'") (constraint track_width (min 0.2mm)))
(rule "Small" (constraint via_diameter (min 0.5mm)))
(rule "Large" (condition "A.NetName == 'GND'") (constraint via_diameter (min 0.9mm)))
(rule "Space" (condition "A.NetName == 'USB+' && B.NetName == 'USB-'") (constraint clearance (min 0.6mm))))dru";

struct Fixture {
    fs::path root = krtest::create_test_directory(
        fs::temp_directory_path() /
        ("kr-rule-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())));
    fs::path path = root / "bus.kicad_pcb";
    fs::path deck = root / "bus.kicad_dru";
    GuiDocument doc;
    GuiPcb pcb;

    void open(std::string bytes, std::string rules) {
        std::ofstream(path, std::ios::binary) << bytes;
        std::ofstream(root / "bus.kicad_pro", std::ios::binary) << "{}";
        std::ofstream(deck, std::ios::binary) << rules;
        doc.open(path);
        pcb.load(doc.snapshot(), true);
        pcb.resize({800, 600});
    }
    auto context() {
        auto b = std::make_shared<ai_copilot::BoardSnapshot>();
        const auto d = doc.snapshot().design;
        b->board_sha256 = input_sha256(d->board);
        b->rules = input_sha256(*d->project) + input_sha256(*d->rules);
        return b;
    }
    const GuiPcbObject& item(GuiPcbKind kind, std::size_t index = 0) {
        for (auto id : pcb.draw_order()) {
            const auto& o = pcb.object(id);
            if (o.kind == kind && o.index == index) return o;
        }
        throw std::logic_error("Missing object");
    }
    ~Fixture() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

TEST_CASE_METHOD(Fixture, "The warm board prefix explains a selection and a second hover", "[rule-lens]") {
    open(sample_board(), limits);
    auto cp = context();
    GuiRuleLens cold(doc.snapshot(), pcb.board(), cp, "bus");
    CHECK(cold.prefix() == ai_copilot::pack_context(*cp, {}).kv_prefix_sha256);
    const auto& first = item(GuiPcbKind::Segment);
    auto text = cold.explain(pcb, first, &item(GuiPcbKind::Segment, 1));
    INFO(text);
    for (auto value : {"winner Bus priority 3", "bus.kicad_dru:3", "A.NetName == 'USB+'", "min 200 um",
                       "overridden Default width", "winner Space", "J unassessed", "Z0 unassessed",
                       "Zdiff unassessed", "dT unassessed", "Return path unassessed"})
        CHECK(text.find(value) != std::string::npos);
    auto bytes = sample_board();
    bytes.replace(bytes.find("(pad_to_mask_clearance 0)"), 25, R"pcb((stackup
        (layer "F.Cu" (type "copper") (thickness 0.035))
        (layer "dielectric 1" (type "core") (thickness 0.2) (epsilon_r 4.2))
        (layer "B.Cu" (type "copper") (thickness 0.035))))pcb");
    bytes.insert(bytes.rfind(')'), R"pcb((zone (net 3) (net_name "GND") (layer "B.Cu")
      (uuid "00000000-0000-4000-8000-000000000009")
      (polygon (pts (xy 0 0) (xy 24 0) (xy 24 15) (xy 0 15)))
      (filled_polygon (layer "B.Cu") (pts (xy 0 0) (xy 24 0) (xy 24 15) (xy 0 15)))))pcb");
    open(bytes, limits);
    REQUIRE_THROWS(GuiRuleLens(doc.snapshot(), pcb.board(), cp, "bus"));
    auto& a = item(GuiPcbKind::Segment);
    CHECK(cold.explain(pcb, a).find("unassessed") != std::string::npos);
    GuiRuleLens lens(doc.snapshot(), pcb.board(), context(), "bus");
    const auto& b = item(GuiPcbKind::Segment, 1);
    pcb.pick(pcb.camera().screen({3000, 2000}));
    REQUIRE(pcb.selected() == &a);
    auto hover = pcb.hover(pcb.camera().screen({3000, 2600}));
    REQUIRE(hover);
    CHECK(&pcb.object(*hover) == &b);
    CHECK(pcb.selected() == &a);
    CHECK_FALSE(pcb.hover({-1, -1}));
    const auto actual = lens.explain(pcb, a, &b, 1.0);
    INFO(actual);
    CHECK(actual.find("J 142.9 A/mm^2") != std::string::npos);
    CHECK(actual.find("estimated dT") != std::string::npos);
    CHECK(actual.find("Nominal Z0") != std::string::npos);
    CHECK(actual.find(", Zdiff") != std::string::npos);
    CHECK(actual.find("Continuous reference plane") != std::string::npos);
    CHECK(lens.explain(pcb, b).find("J unassessed") != std::string::npos);
    const auto& pad = item(GuiPcbKind::Pad);
    const auto& via = item(GuiPcbKind::Via);
    const auto via_text = lens.explain(pcb, via);
    CHECK(via_text.find("winner Large") != std::string::npos);
    CHECK(via_text.find("overridden Small") != std::string::npos);
    CHECK(lens.explain(pcb, pad, &via).find("clearance") != std::string::npos);
    CHECK(lens.explain(pcb, pad, &item(GuiPcbKind::Zone)).find("No common") != std::string::npos);
    CHECK(lens.explain(pcb, item(GuiPcbKind::Part)).empty());
    using Clock = std::chrono::steady_clock;
    Clock::duration worst{};
    std::string replay;
    for (int n = 0; n < 300; ++n) {
        const auto start = Clock::now();
        auto result = lens.explain(pcb, pcb.object(*pcb.hover(pcb.camera().screen({3000, 2000}))), &b, 1.0) +
                      lens.explain(pcb, via, &pad) + lens.explain(pcb, pad);
        worst = std::max(worst, Clock::now() - start);
        if (!n) replay = result;
        REQUIRE(result == replay);
    }
    std::cout << "Warm maximum for three queries "
              << std::chrono::duration_cast<std::chrono::microseconds>(worst).count() << " us\nReplay "
              << input_sha256(replay) << "\n";
    CHECK(worst < std::chrono::milliseconds(200));
    std::vector<std::future<std::string>> runs;
    for (int i = 0; i < 4; ++i)
        runs.push_back(std::async(std::launch::async, [&] { return lens.explain(pcb, a, &b, 1.0); }));
    for (auto& run : runs)
        CHECK(run.get() == actual);
}

const std::string pair_prompt = "90 ohm USB diff pairs require 0.3 mm track width and 0.5 mm gap and at most "
                                "1 mm uncoupled length on F.Cu";

TEST_CASE_METHOD(Fixture, "Rule drafts cannot bypass live verification", "[rule-lens]") {
    open(sample_board(), limits);
    auto s = doc.snapshot();
    for (auto bad :
         {"1 mm track width for net USB+ on outer", "1 mm track width for net USB+ on F.Cu; extra",
          "1 mm HV clearance between USB+ and USB+ nets", "3 mm board edge keepout for net * on F.Cu",
          "90 ohm USB diff pairs require 0.3 mm track width and 0.5 mm gap and at most 1 mm on F.Cu"})
        CHECK_THROWS(GuiRulePreview::verify(s, bad));
    dru_author::Board data;
    data.nets["USB+"] = {{"Fast"}, "USB"};
    data.layers.insert("F.Cu");
    data.objects.push_back({"trace", "USB+", "F.Cu"});
    data.objects.front().checks.actual_nm = {
        {"track_width", 300000}, {"diff_pair_gap", 500000}, {"diff_pair_uncoupled", 1000001}};
    auto r = dru_author::author_english(data, pair_prompt);
    REQUIRE(r.status == dru_author::AuthorStatus::Verified);
    CHECK(r.preview.newly_flagged_drc_items == Names{"trace"});
    CHECK(dru_author::parse_and_preview(data, r.dru).dru == r.dru);
    CHECK(r.dru.find("diff_pair_uncoupled (max 1mm)") != std::string::npos);
    CHECK(dru_author::author_english(data, pair_prompt, [&](auto, auto) { return r.dru + " "; }).dru.empty());
}

#ifndef _WIN32
TEST_CASE_METHOD(Fixture, "KiCad 10.0.9 proves scope on a disposable project", "[rule-lens][live-826]") {
    if (!std::getenv("KR_LIVE_DRU_826")) SKIP("Set KR_LIVE_DRU_826 with KiCad CLI 10.0.9.");
    const std::string prior = "(version 1)\n(rule \"Old\" (condition \"A.NetName == 'GND'\") (constraint "
                              "track_width (min 0.25mm)))\n";
    open(sample_board(), prior);
    const auto s = doc.snapshot();
    const Names usb{"USB+", "USB-"};
    std::string exported;
    auto test = [&](const std::string& prompt, const Names& nets, std::size_t count) {
        INFO(prompt);
        auto p = GuiRulePreview::verify(s, prompt);
        REQUIRE(p.impact().affected_nets == nets);
        CHECK(p.added().size() == count);
        CHECK(p.removed() == 0);
        CHECK(p.rules().starts_with(prior));
        exported += p.rules();
        for (const auto& marker : p.added()) {
            exported += marker.description;
            for (const auto& id : marker.objects)
                exported += id;
        }
        CHECK(p.rules().find("KR826 scope") == std::string::npos);
        std::cout << prompt << " +" << p.added().size() << " -" << p.removed() << "\n";
        return p;
    };
    auto diff = test(pair_prompt, usb, 5);
    CHECK(diff.impact().affected_tracks.size() == 2);
    CHECK(diff.impact().affected_layers == Names{"F.Cu"});
    CHECK(diff.highlights(pcb.board(), item(GuiPcbKind::Segment)));
    CHECK_FALSE(diff.highlights(pcb.board(), item(GuiPcbKind::Via)));
    test("1 mm HV clearance between USB+ and USB- nets", usb, 1);
    test("4 mm reinforced creepage between USB+ and USB- nets", usb, 1);
    test("2 mm board edge keepout for net USB+ on F.Cu", {"USB+"}, 1);
    auto all = test("Keep copper 2 mm away from board edge on outer layers", {"USB+", "USB-", "GND"}, 3);
    CHECK(all.impact().affected_vias.size() == 1);
    CHECK(all.impact().affected_pads.size() == 1);
    CHECK(all.impact().affected_layers == Names{"F.Cu", "B.Cu"});
    test("Disallow vias under BGA U1 courtyard", {"GND"}, 1);
    auto pass = test("0.1 mm track width for net USB+ on F.Cu", {"USB+"}, 0);
    CHECK(pass.impact().affected_tracks.size() == 1);
    auto cls = GuiRulePreview::verify(s, "0.1 mm track width for netclass Default on F.Cu");
    CHECK(cls.removed() == 1);
    CHECK(cls.impact().affected_tracks.size() == 3);
    CHECK_FALSE(doc.dirty());
    diff.stage(doc);
    CHECK(doc.preview()->rules == diff.rules());
    CHECK(fs::file_size(deck) == prior.size());
    doc.accept();
    CHECK_THROWS(diff.stage(doc));
    doc.undo();
    CHECK(doc.snapshot().design->rules == prior);
    doc.redo();
    doc.save();
    CHECK(fs::file_size(deck) == diff.rules().size());
    CHECK_THROWS(GuiRulePreview::verify(doc.snapshot(), pair_prompt));
    auto config = std::make_shared<GuiDesign>(*s.design);
    config->project = R"json({"net_settings":{"classes":[{"name":"Default","priority":2147483647},
        {"name":"Fast","priority":0}],"netclass_patterns":[{"netclass":"Fast","pattern":"USB*"}]}})json";
    const auto fast =
        GuiRulePreview::verify({s.revision, config}, "0.3 mm track width for netclass Fast on F.Cu");
    CHECK(fast.impact().affected_nets == usb);
    CHECK(fast.added().size() == 2);
    std::cout << "Live replay " << input_sha256(exported + cls.rules() + fast.rules()) << "\n";
    CHECK_THROWS(fast.stage(doc));
    // HyperRoute recognises _POS and _NEG. KiCad 10.0.9 does not match them
    // with this pair selector. A clean DRC report cannot authorize this deck.
    auto other = std::make_shared<GuiDesign>(*s.design);
    other->board.replace(other->board.find("USB+"), 4, "USB_POS");
    other->board.replace(other->board.find("USB-"), 4, "USB_NEG");
    try {
        GuiRulePreview::verify({s.revision, other}, pair_prompt);
        FAIL("KiCad missed the requested pair.");
    } catch (const std::invalid_argument& e) {
        CHECK(std::string(e.what()) == "KiCad scope differs from the native preview.");
    }
    config->project = R"json({"board":{"design_settings":{"rule_severities":{"track_width":"ignore"}}}})json";
    CHECK_THROWS(GuiRulePreview::verify({s.revision, config}, "0.3 mm track width for net USB+ on F.Cu"));
}
#endif

TEST_CASE_METHOD(Fixture, "A saved matrix replays every rule and each document undo", "[matrix][rule-lens]") {
    open(sample_board(), "(version 1)\n# Keep this line.\n");
    auto m = GuiConstraintMatrix::load(doc.snapshot());
    constexpr auto pcb_view = MatrixView::PCB, sch_view = MatrixView::Schematic;
    auto apply = [&](MatrixView source, const auto &p) {
        auto before = doc.snapshot();
        const auto old = input_sha256(m.canonical(pcb_view));
        if (p.error) FAIL(p.error->message);
        REQUIRE(m.commit(source, p));
        const auto after = input_sha256(m.canonical(sch_view));
        CHECK(old != after);
        CHECK(before.design->rules == doc.snapshot().design->rules);
        GuiCommand command;
        command.base_revision = before.revision;
        command.rules = m.deck();
        CHECK(command.rules->starts_with("(version 1)\n# Keep this line.\n"));
        doc.stage(command);
        CHECK(before.design->rules == doc.snapshot().design->rules);
        doc.accept();
        auto current = doc.snapshot();
        CHECK(current.design->board == before.design->board);
        CHECK(current.design->project == before.design->project);
        auto restored = GuiConstraintMatrix::load(current);
        CHECK(input_sha256(restored.canonical(pcb_view)) == after);
        CHECK(restored.violations() == m.violations());
        doc.undo();
        CHECK(input_sha256(GuiConstraintMatrix::load(doc.snapshot()).canonical(sch_view)) == old);
        CHECK(doc.snapshot().design->rules == before.design->rules);
        doc.redo();
        CHECK(input_sha256(*doc.snapshot().design->rules) == input_sha256(*command.rules));
        CHECK(input_sha256(GuiConstraintMatrix::load(doc.snapshot()).canonical(pcb_view)) == after);
    };
    apply(sch_view, m.preview({{{"Default", "clearance", "Default"}, "250um"}}));
    apply(pcb_view, m.paste("class,via_size,coupled_length\nDefault,0.9mm,2mm"));
    apply(sch_view, m.preview_rule({"Bus", "Net='USB+' AND\n Layer='F.Cu'", "width", "0.3mm", 5}));
    apply(pcb_view, m.preview_rule({"Low", "Net='USB+'", "width", "0.22mm", 1}));
    CHECK(m.deck().find("HyperRoute only") != std::string::npos);
    CHECK(m.deck().find("(rule \"Low\"") < m.deck().find("(rule \"Bus\""));
    CHECK(m.rules().size() == 2);
    CHECK(m.highlight("Diff_pair_width = 0.2mm").ids.size() == 2);
    CHECK(m.highlight("Diff_pair_gap = 400um").ids.size() == 2);
    doc.save();
    doc.open(path);
    CHECK(GuiConstraintMatrix::load(doc.snapshot()).deck() == m.deck());
    const auto bytes = m.deck();
    auto replay = [&] {
        auto copy = GuiConstraintMatrix::load(doc.snapshot());
        return input_sha256(copy.deck() + copy.canonical(pcb_view));
    };
    const auto hash = replay();
    std::cout << "Matrix replay " << hash << "\n";
    std::vector<std::future<std::string>> jobs;
    for (int i = 0; i < 4; ++i) jobs.push_back(std::async(std::launch::async, replay));
    for (auto &job : jobs) REQUIRE(job.get() == hash);
    auto broken = std::make_shared<GuiDesign>(*doc.snapshot().design);
    broken->rules->replace(bytes.find("0.300000mm"), 10, "0.100000mm");
    CHECK_THROWS(GuiConstraintMatrix::load({0, broken}));
    broken->rules = bytes.substr(0, bytes.find("# End HyperRoute"));
    CHECK_THROWS(GuiConstraintMatrix::load({0, broken}));
}

TEST_CASE_METHOD(Fixture, "The matrix exports a KiCad track width constraint", "[matrix][live-863]") {
    open(sample_board(), "");
    auto m = GuiConstraintMatrix::load(doc.snapshot());
    auto p = m.preview_rule({"USB width", "Net='USB+' AND Layer='F.Cu'", "width", "0.3mm"});
    REQUIRE(p.introduced.size() == 1);
    REQUIRE(m.commit(MatrixView::Schematic, p));
    CHECK(m.deck().find("A.NetName == 'USB+' && A.Layer == 'F.Cu'") != std::string::npos);
    DruEngineConfig config;
    config.raw_dru_text = m.deck();
    const auto engine = DruRuleEngine::compile(pcb.board(), {}, config);
    REQUIRE(engine.ok());
    for (const auto &t : pcb.board().segments) {
        const auto trace = engine.explain_rule(WidthQuery{engine.net_index(t.net_name), engine.layer_index(t.layer),
                                                        DruItemType::Track, t.start_um, {}});
        CHECK((trace.effective.source_name == "USB width") == m.highlight("Net='USB+'").ids.contains(t.uuid));
    }
    if (const auto *dir = std::getenv("KR_MATRIX_DRC_DIR")) {
        const fs::path target(dir);
        REQUIRE(std::ofstream(target / "bus.kicad_pcb", std::ios::binary) << sample_board());
        REQUIRE(std::ofstream(target / "bus.kicad_pro", std::ios::binary) << "{}");
        REQUIRE(std::ofstream(target / "bus.kicad_dru", std::ios::binary) << m.deck());
    }
}

TEST_CASE("A matrix reads pair lengths on an old board without UUIDs", "[matrix]") {
    std::ifstream file(fs::path(KR_SOURCE_DIR) / "tests/fixtures/arc-pair.kicad_pcb", std::ios::binary);
    auto design = std::make_shared<GuiDesign>();
    design->board.assign(std::istreambuf_iterator<char>(file), {});
    auto m = GuiConstraintMatrix::load({0, design});
    const auto all = m.highlight("NetMatches('DP*') AND Width > 0um");
    REQUIRE(all.ids.size() == 4);
    CHECK(m.highlight("Coupled_length >= 0mm").ids == all.ids);
    auto p = m.paste("class,coupled_length,diff_pair_width,diff_pair_gap\nDefault,15mm,400um,500um");
    REQUIRE(p.ok());
    CHECK(p.introduced.size() >= 8);
    CHECK_FALSE(m.paste(std::string(1048577, 'x')).ok());
}
} // namespace
