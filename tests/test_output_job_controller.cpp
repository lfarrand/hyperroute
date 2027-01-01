// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/output_job_controller.hpp"

#include <catch2/catch_test_macros.hpp>
#ifdef KR_HAS_IMGUI
#include "gui_output_job_panel.hpp"
#include "imgui_internal.h"
#endif

#include "gui_png.hpp"

#include <cstdlib>
#include <fstream>
#include <random>
#include <stdexcept>

namespace {
using namespace kr;
using namespace kr::studio;
namespace fs = std::filesystem;

struct Design {
    fs::path root = fs::temp_directory_path() / ("hrjob-" + std::to_string(std::random_device{}()));
    fs::path pcb = root / "four.kicad_pcb", job = root / "four.hrjob", config = root / "kr_drawing.json";
    GuiDocument doc;
    Design() {
        REQUIRE(fs::create_directory(root));
        const auto fixtures = fs::path(KR_SOURCE_DIR) / "tests/fixtures/fab_drawings";
        for (const auto& path : {pcb, config}) fs::copy_file(fixtures / path.filename(), path);
        doc.open(pcb);
    }
    ~Design() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

TEST_CASE("Drawing edits rebind to the current PCB and preserve independent job history", "[hrjob]") {
    Design design;
    auto board = read_studio_file(design.pcb);
    std::string reason;
    std::vector<std::uint8_t> pixels(256 * 256 * 4, 0xff);
    REQUIRE(gui_write_png_rgba((design.root / "test.png").string(), 256, 256, pixels.data(), 1024, reason));
    CHECK(read_studio_file(design.root / "test.png").starts_with("\x89PNG"));
    CHECK(gui_zlib_store({}).size() == 11);
    CHECK(board_variants(board) == Names{"", "Full", "Lite"});
    CHECK_THROWS(board_variants("(kicad_pcb (variants (variant (name \"base\"))))"));
    DrawingEditor edit(read_studio_file(design.config));
    DrawingStudio studio;
    CHECK_FALSE(edit.undo());
    CHECK_THROWS(edit.annotate("", "", ""));
    CHECK_THROWS(DrawingEditor("{"));
    CHECK_THROWS(DrawingEditor(R"({"title":0})"));
    const auto initial = edit.bind(board, "Full");
    const auto first = studio.preview(initial);
    REQUIRE(first.releasable());
    CHECK(first.width_mm == 297);
    CHECK(first.height_mm == 210);
    CHECK(first.strokes.at("stackup").size() > 100);
    CHECK(studio.current(initial).pdf == first.pdf);
    edit.annotate("Unit \"A\"", "Round corners", "C first run");
    CHECK(edit.title() == "Unit \"A\"");
    edit.annotate(edit.title(), "", "");
    const auto next = edit.bind(board, "Full");
    CHECK_THROWS(studio.current(next));
    CHECK(studio.preview(next).svg.at("notes").find("Round corners") != std::string::npos);
    CHECK(studio.current(next).svg.at("notes").find("C first run") != std::string::npos);
    REQUIRE(edit.undo());
    CHECK(edit.bind(board, "Full") == initial);
    CHECK(edit.redo());
    CHECK_FALSE(edit.redo());
    REQUIRE(edit.undo());
    edit.annotate("Branch", "", "");
    CHECK_FALSE(edit.redo());
    for (const auto& [from, to, page] : std::vector<std::array<std::string, 3>>{
             {"drill 0.3", "drill 0.35", "drills"}, {"FR4", "FR5", "stackup"}, {"end 60 50", "end 64 50", "outline"}}) {
        auto moved = initial;
        moved.board.replace(board.find(from), from.size(), to);
        CHECK_THROWS(studio.current(moved));
        CHECK(studio.preview(moved).svg.at(page) != first.svg.at(page));
        CHECK(studio.current(moved).record != first.record);
    }
    auto lite = edit.bind(board, "Lite");
    CHECK_THROWS(studio.current(lite));
    const auto& bottom = studio.preview(lite).svg.at("bottom");
    CHECK(bottom.find("D1  DNP") != std::string::npos);
    CHECK(bottom.find("Inspect after reflow") == std::string::npos);
    lite.variant = "Full";
    CHECK_THROWS(studio.preview(lite));
    lite = initial;
    lite.board.erase(board.find("(rev \"B\")"), 9);
    CHECK_FALSE(studio.preview(lite).releasable());
    CHECK_THROWS(studio.current(lite));
}

TEST_CASE("Edited variant jobs render identical files and exclude DNP parts", "[hrjob]") {
    Design d;
    JobEditor edit;
    CHECK_FALSE(edit.undo());
    edit.add({"html", Output::AssemblyHtml, {"Full"}, {}});
    edit.bind(0, "Lite", true);
    edit.add({"pdf", Output::AssemblyPdf, {"Full", "Lite"}, {}});
    edit.move(1, 0);
    edit.add({"sheet", Output::Drawings, {"Lite"}, {}});
    const auto saved = hrjob(edit.steps());
    CHECK(parse_hrjob(saved) == edit.steps());
    edit.remove(0);
    CHECK(edit.undo());
    CHECK(hrjob(edit.steps()) == saved);
    CHECK(edit.redo());
    CHECK(edit.undo());
    CHECK_THROWS(edit.add(edit.steps().front()));
    CHECK_THROWS(edit.bind(2, "Lite", false));
    CHECK_THROWS(render_assembly(edit.steps(), d.doc.snapshot(), nullptr));
    edit.add({"parts", Output::Bom, {"Full", "Lite"}, {}});
    edit.add({"placement", Output::Cpl, {"Full", "Lite"}, {}});
    CHECK_FALSE(edit.redo());
    const auto config = read_studio_file(d.config);
    DrawingEditor editor(config);
    const auto release = render_assembly(edit.steps(), d.doc.snapshot(), &editor);
    const auto& pdf = release.files.at("pdf/variant-Lite/assembly.pdf");
    const auto& html = release.files.at("html/variant-Lite/assembly.html");
    CHECK(pdf.starts_with("%PDF-1.4"));
    CHECK(pdf.find("/EmbeddedFiles") != std::string::npos);
    CHECK(pdf.ends_with("%%EOF\n"));
    CHECK(html.find("onpointermove") != std::string::npos);
    CHECK(html != release.files.at("html/variant-Full/assembly.html"));
    for (const auto* token : {"http:", "https:", "src=", "fetch(", "/URI"}) {
        CHECK(html.find(token) == std::string::npos);
        CHECK(pdf.find(token) == std::string::npos);
    }
    std::ofstream(d.job, std::ios::binary) << hrjob(edit.steps());
    for (const auto& dir : {"first", "second"}) {
        write_assembly(d.pcb, d.job, d.root / dir);
        for (const auto& [name, data] : release.files) CHECK(read_studio_file(d.root / dir / name) == data);
    }
    CHECK_THROWS(write_assembly(d.pcb, d.job, d.root / "first"));
    CHECK_THROWS(read_studio_file(d.root / "missing"));
    const auto tables = run({edit.steps()[3], edit.steps()[4]}, d.doc.snapshot());
    for (const auto& [name, data] : tables.files) {
        if (!name.ends_with(".csv")) continue;
        CHECK(data.find("J1") != std::string::npos);
        CHECK((data.find("D1") != std::string::npos) == (name.find("Full") != std::string::npos));
    }
}

#ifdef KR_HAS_IMGUI
TEST_CASE("The order window edits a pipeline and opens the review inventory", "[hrjob-gui]") {
    Design d;
    GuiOutputJobPanel panel;
    std::unique_ptr<GuiOrderCheckPanel> gate;
    std::string error;
    auto* ctx = ImGui::CreateContext();
    auto& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {1600, 1400};
    io.Fonts->AddFontDefault();
    io.Fonts->Build();
    auto frame = [&](const char* control = nullptr) {
        ImGui::NewFrame();
        ImGui::SetNextWindowSize({1400, 1200});
        ImGui::Begin("Order");
        if (control) ImGui::ActivateItemByID(ImGui::GetID(control));
        panel.draw(d.doc, gate, error);
        ImGui::End();
        ImGui::Render();
    };
    auto click = [&](const char* control) {
        frame(control);
        frame();
    };
    frame();
    click("Output Job and Drawing Studio");
    REQUIRE(panel.drawing);
    const auto board = read_studio_file(d.pcb);
    auto drilled = board;
    drilled.replace(drilled.find("drill 0.3"), 9, "drill 0.32");
    std::ofstream(d.pcb, std::ios::binary) << drilled;
    panel.next_read = 0;
    frame();
    CHECK(panel.source == drilled);
    CHECK(panel.preview.current(panel.drawing->bind(drilled, "")).releasable());
    std::ofstream(d.pcb, std::ios::binary) << board;
    panel.next_read = 0;
    frame();
    CHECK(panel.variants.size() == 3);
    click("bom");
    click("Lite");
    click("bom");
    REQUIRE(panel.editor.steps().size() == 1);
    CHECK(panel.editor.steps()[0].variants.size() == 2);
    click("bom");
    click("Base");
    click("bom");
    CHECK(panel.editor.steps().empty());
    click("Undo job");
    click("Redo job");
    click("drawings");
    panel.heading = "New title";
    panel.note = "Inspect holes";
    click("Apply notes");
    CHECK(panel.drawing->title() == "New title");
    click("Undo notes");
    CHECK(panel.drawing->title() != "New title");
    click("Redo notes");
    click("Save job");
    CHECK(parse_hrjob(read_studio_file(d.job)) == panel.editor.steps());
    click("Reload from disk");
    CHECK(panel.drawing->title() == "New title");
    // Drive the actual non-shell process runner. The stand-in only returns
    // a review inventory. The live Python suite runs KiCad and the renderer.
#ifndef _WIN32
    const auto script = d.root / "release.py";
    std::ofstream(script) << "from pathlib import Path\nimport sys\n"
                             "out = Path(sys.argv[sys.argv.index('--review-dir')+1])\n"
                             "out.mkdir(parents=True)\n(out/'bom.csv').write_text('R1')\n";
    panel.script = script.string();
    click("Save and run");
    while (panel.runner.is_running()) std::this_thread::yield();
    frame();
    REQUIRE(gate);
    CHECK(gate->gate.files().size() == 1);
    click("Output Job and Drawing Studio");
#endif
    std::ofstream(d.job) << "changed";
    CHECK_THROWS(panel.save());
    panel.script.clear();
    click("Save and run");
    CHECK_FALSE(panel.message.empty());
    ImGui::DestroyContext(ctx);
    panel.review_dir = d.root / "review";
    fs::create_directories(panel.review_dir / "odb/fonts");
    for (const auto* file : {"assembly.html", "drawing.json", "odb/fonts/standard", "bom.csv"})
        std::ofstream(panel.review_dir / file) << "data";
    panel.review(gate);
    CHECK(gate->gate.files().size() == 4);
    CHECK_FALSE(panel.visible);
    for (const auto& f : gate->gate.files()) gate->gate.approve(f.path, "Checked", "2027-01-01T00:00:00Z");
    const auto approval = gate->gate.export_approved_package(d.root / "approved");
    panel.previous = (d.root / order_manifest_name).string();
    std::ofstream(panel.previous, std::ios::binary) << approval;
    std::ofstream(panel.review_dir / "bom.csv") << "changed";
    panel.review(gate);
    CHECK(gate->gate.files()[1].change == OrderChange::Modified);
    std::ofstream(d.pcb) << "edited";
    CHECK_THROWS(panel.start(d.doc));
}
#endif
}  // namespace
