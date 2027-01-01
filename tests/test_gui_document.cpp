// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/job_spec.hpp"
#include "kr/project_view_only.hpp"
#include "gui_png.hpp"
#include "kr/ai_schematic_copilot.hpp"
#include "kr/gui_schematic_editor.hpp"
#include "kr/gui_quick_view.hpp"
#include "kr/gui_options.hpp"
#include "kr/cli.hpp"
#include "kr/gui_document.hpp"
#include "kr/gui_pcb.hpp"
#include "test_environment.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <limits>
#include <set>
#include <sstream>
#include <type_traits>

namespace {
namespace fs = std::filesystem;

std::string read_bytes(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    REQUIRE(stream.good());
    return {std::istreambuf_iterator<char>(stream), {}};
}

void write_bytes(const fs::path& path, const std::string& bytes) {
    std::ofstream out(path, std::ios::binary);
    out << bytes;
    out.close();
    REQUIRE(out.good());
}

struct BoardFiles {
    fs::path directory = krtest::create_test_directory(fs::temp_directory_path() /
        ("kr-document-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())));
    fs::path board = directory / "board.kicad_pcb";
    fs::path project = directory / "board.kicad_pro";
    fs::path rules = directory / "board.kicad_dru";
    fs::path copy = directory / "copy.kicad_pcb";
    std::string blank = "(kicad_pcb (version 20260206)\r\n\t(generator \"pcbnew\")\r\n)\r\n";
    kr::GuiDocument doc;

    BoardFiles() { write_bytes(board, blank); }

    ~BoardFiles() {
        std::error_code ec;
        fs::remove_all(directory, ec);
        CHECK_FALSE(ec);
    }

    kr::GuiCommand edit() const {
        kr::GuiCommand command;
        command.base_revision = doc.revision();
        command.edits.upsert_properties.push_back({"Revision", "B"});
        return command;
    }
};

TEST_CASE_METHOD(BoardFiles, "907 View Only protects all project bytes and editor history", "[907][gui_document]") {
    using namespace kr;
    write_bytes(project, "{}\n");
    write_bytes(rules, "(version 1)\n");
    const auto sheet = directory / "board.kicad_sch";
    GuiSchematicEditor editor;
    editor.save_as(sheet);
    const auto schematic = read_bytes(sheet);
    CHECK_THROWS(doc.set_view_only(true));
    doc.open(board);
    doc.stage(edit());
    doc.accept();
    doc.stage(edit());
    const auto revision = doc.revision();
    const auto before = doc.snapshot().design;
    const auto preview = doc.preview();
    doc.set_view_only(true);
    REQUIRE(doc.view_only());
    const auto nested = directory / "child" / "nested.kicad_pcb";
    fs::create_directory(nested.parent_path());
    write_bytes(nested, blank);
    GuiDocument child;
    child.open(nested);
    REQUIRE(child.view_only());
    CHECK_THROWS(child.set_view_only(false));
    CHECK(doc.view_only());
    CHECK(read_bytes(nested) == blank);
    GuiDocument other;
    other.open(board);
    REQUIRE(other.view_only());
    const auto unchanged = [&] {
        CHECK(read_bytes(board) == blank);
        CHECK(read_bytes(project) == "{}\n");
        CHECK(read_bytes(rules) == "(version 1)\n");
        CHECK(read_bytes(sheet) == schematic);
        CHECK_FALSE(fs::exists(copy));
        CHECK(doc.revision() == revision);
        const auto current = doc.snapshot().design;
        CHECK(current->board == before->board);
        CHECK(current->project == before->project);
        CHECK(current->rules == before->rules);
        CHECK(doc.preview() == preview);
        CHECK_FALSE(editor.dirty());
    };
    const auto blocked = [&](auto command) {
        CHECK_THROWS_WITH(command(), inspect::refusal);
        unchanged();
    };
    auto command = edit();
    command.project = "{ }\n";
    command.rules = "(version 1)\r\n";
    blocked([&] { other.stage(command); });
    blocked([&] { doc.accept(); });
    blocked([&] { doc.undo(); });
    blocked([&] { doc.redo(); });
    blocked([&] { doc.save(); });
    blocked([&] { doc.save_as(copy); });
    blocked([&] { doc.apply_placement({}, revision); });
    editor.activate(GuiSchematicEditor::Tool::Label);
    blocked([&] { editor.click({10, 20}, 0.1); });
    blocked([&] { editor.new_schematic(); });
    blocked([&] { editor.undo(); });
    blocked([&] { editor.redo(); });
    blocked([&] { editor.save(); });
    blocked([&] { editor.apply_coach({}, {}); });
    std::string error;
    const std::uint8_t pixel[4]{};
    CHECK_FALSE(gui_write_png_rgba(board.string(), 1, 1, pixel, 4, error));
    CHECK(error == inspect::refusal);
    unchanged();
    blocked([&] { editor.save_as(directory / "copy.kicad_sch"); });
    GuiSchematicEditor linked;
    linked.set_project(board);
    linked.open(sheet);
    blocked([&] { linked.new_schematic(); });
    CHECK_FALSE(fs::exists(directory / "copy.kicad_sch"));
    const auto other_root = directory.parent_path() / (directory.filename().string() + "-outside.kicad_sch");
    write_bytes(other_root, schematic);
    linked.open(other_root);
    blocked([&] { linked.save(); });
    CHECK(read_bytes(other_root) == schematic);
    fs::remove(other_root);
    doc.set_view_only(false);
    CHECK_FALSE(other.view_only());
    doc.cancel();
    doc.undo();
    doc.redo();
    doc.save();
    CHECK(read_bytes(board) == before->board);
}

TEST_CASE_METHOD(BoardFiles, "907 CLI refuses outputs before dispatch and permits inspection", "[907][gui_model]") {
    using namespace kr;
    const auto pcb = board.string();
    const auto target = copy.string();
    const auto check = [&](const std::vector<std::string>& args) {
        std::ostringstream out, err;
        CAPTURE(args);
        CHECK(run_cli(args, out, err) == kExitUsage);
        CHECK(err.str().find("View Only") != std::string::npos);
        CHECK(read_bytes(board) == blank);
        CHECK_FALSE(fs::exists(copy));
    };
    for (const auto& flag : {"--pcb-out", "--output", "--save-hr", "--report", "--audit-json",
                             "--save-plan", "--prompt-out", "--studio-render", "--job-file"}) {
        check({"--pcb-in", pcb, flag, target, "--view-only"});
    }
    const auto job = directory / "job.json";
    JobRequest request;
    request.args = {"--view-only", "--version"};
    request.result_path = copy.generic_string();
    write_bytes(job, serialize_job_request(request));
    check({"--job-file", job.string()});
    request.result_path.reset();
    request.working_dir = directory.generic_string();
    request.args = {"--prompt", "new board"};
    const auto default_folder = directory / "prompt-project";
    fs::create_directories(default_folder / ".hr-view-only");
    write_bytes(job, serialize_job_request(request));
    check({"--job-file", job.string()});
    CHECK(fs::is_empty(default_folder / ".hr-view-only"));
    check({"session", "--view-only"});
    check({"--view-only", "--pcb-in", pcb, "--audit-board", "--report", target});
    doc.open(board);
    doc.set_view_only(true);
    check({"--pcb-in", pcb, "--save-hr", target});
    check({"--finding-page", "1=" + target});
    check({"--only-nets", "@" + pcb, "--output", "test.ses"});
    check({"--prompt", "test project", "--prompt-out", directory.string()});
    check({"--prompt", "test project", "--prompt-edit", directory.string()});
    CHECK_FALSE(inspect::locked_arguments({"--prompt", pcb}));
    CHECK_FALSE(inspect::locked_arguments({"--only-nets", std::string(50000, 'a')}));
    CHECK_FALSE(inspect::locked_arguments({"--only-parts"}));
    check({"--output", (directory / "sub" / "x.ses").string()});
    for (const auto& args : std::vector<std::vector<std::string>>{
             {"--view-only", "--board-facts", pcb}, {"--list-diff-pairs", pcb},
             {"--view-only", "--input", "cross_format/dsn/hr_crossfmt_4l.dsn", "--query-point", "SIG_A@5000,5000,F.Cu"},
             {"--input", "cross_format/dsn/hr_crossfmt_4l.dsn", "--query-via-sites", "SIG_A@5000,5000,100",
              "--grid-um", "100", "--view-only"},
             {"--view-only", "--version"}, {"--view-only", "--pcb-in", "native-front.kicad_pcb", "--audit-board"}}) {
        std::ostringstream out, err;
        const int status = run_cli(args, out, err);
        CAPTURE(args, err.str());
        if (args.back() == "--audit-board") {
            std::ostringstream baseline, errors;
            const auto normal = run_cli({"--pcb-in", "native-front.kicad_pcb", "--audit-board"}, baseline, errors);
            REQUIRE(normal == kExitPartial);
            CHECK(status == normal);
            CHECK(out.str() == baseline.str());
        } else CHECK(status == kExitOk);
        CHECK_FALSE(out.str().empty());
        CHECK(read_bytes(board) == blank);
    }
    GuiOptionState state;
    state.set_bool("view_only", true);
    state.set_string("board_facts", pcb);
    CHECK_FALSE(gui_has_validation_errors(gui_validate_state(state)));
    const auto args = gui_build_cli_args(state);
    CHECK(std::find(args.begin(), args.end(), "--view-only") != args.end());
    state.set_string("pcb_out", target);
    CHECK(gui_has_validation_errors(gui_validate_state(state)));
    doc.set_view_only(false);
    CHECK(inspect::inspection_command({"--inspect-hr", "board.hr"}));
    CHECK(inspect::inspection_command({"--explain-rule", "board.kicad_pcb", "clearance", "F.Cu", "pad:A"}));
    CHECK_FALSE(inspect::inspection_command({"--explain-rule", "board.kicad_pcb", "--output", "file"}));
    CHECK_FALSE(inspect::inspection_command({"--view-only", "--pcb-in"}));
    CHECK_FALSE(inspect::inspection_command({"--pcb-in", "--output", "--audit-board"}));
}

TEST_CASE_METHOD(BoardFiles, "907 PCB rotation preserves saved geometry and pixel anchors", "[907][gui_pcb]") {
    using namespace kr;
    const auto bytes = read_bytes("native-front.kicad_pcb");
    write_bytes(board, bytes);
    doc.open(board);
    doc.set_view_only(true);
    GuiPcb pcb;
    pcb.load(doc.snapshot(), true);
    pcb.resize({1050, 840});
    const Vec2 pad{10500, 9000};
    for (double degrees : {15., 37.5, 90., 180., 243.}) {
        pcb.fit();
        pcb.rotate_to(degrees);
        const auto& cam = pcb.camera();
        const auto pixel = cam.screen(pad);
        pcb.pick(pixel);
        REQUIRE(pcb.selected());
        CHECK(pcb.selected()->kind == GuiPcbKind::Pad);
        pcb.zoom(pixel, 2);
        CHECK(norm(cam.world(pixel) - pad) < 1e-8);
        pcb.pan({20, -15});
        CHECK(norm(cam.screen(pad) - (pixel + Vec2{20, -15})) < 1e-8);
        pcb.fit_at(pad);
        CHECK(norm(cam.center - pad) < 1e-8);
        GuiCamera2D quick;
        quick.theta_deg = degrees;
        quick.fit({}, 500, 400);
        const auto q = quick.world_to_screen(0.1f, 0.2f, 5, 9, 500, 400);
        quick.pan_pixels(13, 18);
        quick.zoom_at_screen(1.2f, q.x + 13, q.y + 18, 5, 9, 500, 400);
        const auto w = quick.screen_to_world(q.x + 13, q.y + 18, 5, 9, 500, 400);
        CHECK(std::abs(w.x - 0.1) < 1e-5);
        CHECK(std::abs(w.y - 0.2) < 1e-5);
        CHECK(doc.snapshot().design->board == bytes);
        CHECK(read_bytes(board) == bytes);
    }
    CHECK_THROWS(pcb.rotate_to(std::numeric_limits<double>::infinity()));
    pcb.rotate_to(0);
    CHECK(pcb.camera().theta_deg == 0);
    doc.set_view_only(false);
    doc.save_as(copy);
    CHECK(read_bytes(copy) == bytes);
}

void no_links(const fs::path&, const fs::path&, std::error_code& ec) {
    ec = std::make_error_code(std::errc::operation_not_supported);
}

void create_competing_project(const fs::path&, const fs::path& destination, std::error_code& ec) {
    if (destination.extension() == ".kicad_pro") write_bytes(destination, "external");
    ec = std::make_error_code(std::errc::cross_device_link);
}

void deny_link(const fs::path&, const fs::path&, std::error_code& ec) {
    ec = std::make_error_code(std::errc::permission_denied);
}

TEST_CASE_METHOD(BoardFiles, "Local board diagnostics preserve Unicode filenames", "[gui_document]") {
    const auto path = directory / u8"\u96fb\u8def.kicad_pcb";
    doc.open(board);
    doc.save_as(path);
    doc.open(path);
    const auto missing = directory / u8"\u96fb\u8def_missing.kicad_pcb";
    try {
        doc.open(missing);
        FAIL("Missing board should fail");
    } catch (const std::runtime_error& e) {
        CHECK(std::string(e.what()).find("\xe9\x9b\xbb\xe8\xb7\xaf") != std::string::npos);
    }
}

TEST_CASE_METHOD(BoardFiles, "Save and Save As work without hard links", "[gui_document][gui_model][item415]") {
    write_bytes(project, "{}");
    write_bytes(rules, "(version 1)");
    kr::GuiDocument design(no_links);
    design.open(board);
    kr::GuiCommand command;
    command.base_revision = design.revision();
    command.edits.upsert_properties.push_back({"Revision", "B"});
    command.project = std::string(1024 * 1024, ' ') + "{\r\n}\r\n";
    command.rules = "";
    design.stage(command);
    design.accept();
    const auto accepted = design.snapshot();

    // The third file fails after Save replaces the board and the project.
    const auto perms = fs::status(rules).permissions();
    fs::permissions(rules, fs::perms::owner_read);
    CHECK_THROWS_AS(design.save(), std::runtime_error);
    fs::permissions(rules, perms);
    CHECK(read_bytes(board) == blank);
    CHECK(read_bytes(project) == "{}");
    CHECK(read_bytes(rules) == "(version 1)");
    CHECK(design.dirty());
    design.save();
    CHECK(read_bytes(board) == accepted.design->board);
    CHECK(read_bytes(project) == command.project);
    CHECK(read_bytes(rules).empty());
    design.save_as(copy);
    CHECK(read_bytes(copy) == accepted.design->board);
    CHECK(read_bytes(directory / "copy.kicad_pro") == command.project);
    CHECK(read_bytes(directory / "copy.kicad_dru").empty());
}

TEST_CASE_METHOD(BoardFiles, "Exclusive creation preserves a concurrent file", "[gui_document][gui_model][item415]") {
    write_bytes(project, "{}");
    kr::GuiDocument design(create_competing_project);
    design.open(board);
    CHECK_THROWS_AS(design.save_as(copy), fs::filesystem_error);
    CHECK_FALSE(fs::exists(copy));
    CHECK(read_bytes(directory / "copy.kicad_pro") == "external");
    CHECK(read_bytes(project) == "{}");
    CHECK(design.path() == board);
    CHECK_FALSE(fs::exists(directory / "copy.kicad_pcb.save"));
}

TEST_CASE_METHOD(BoardFiles, "Save As reports a link access error", "[gui_document][gui_model][item415]") {
    kr::GuiDocument design(deny_link);
    design.open(board);
    CHECK_THROWS_AS(design.save_as(copy), fs::filesystem_error);
    CHECK_FALSE(fs::exists(copy));
}

TEST_CASE_METHOD(BoardFiles, "A blank board has one history across saves", "[gui_document][gui_model][item415]") {
    CHECK_THROWS(doc.save());
    CHECK_THROWS(doc.open(project));
    CHECK_THROWS(doc.open(copy));
    doc.open(board);
    const auto first = doc.revision();
    CHECK_FALSE(doc.dirty());
    CHECK_FALSE(doc.can_undo());
    CHECK_THROWS(doc.undo());
    CHECK_THROWS(doc.redo());
    CHECK_THROWS(doc.accept());
    doc.save();
    doc.stage(edit());
    REQUIRE(doc.preview());
    const auto accepted = doc.preview()->board;
    CHECK(accepted == blank.substr(0, blank.size() - 3) + "\t(property \"Revision\" \"B\")\r\n)\r\n");
    CHECK_THROWS(doc.stage(edit()));
    CHECK(doc.snapshot().design->board == blank);
    doc.accept();
    CHECK(doc.revision() > first);
    CHECK(doc.dirty());
    CHECK(read_bytes(board) == blank);
    doc.save();
    CHECK(read_bytes(board) == accepted);
    CHECK_FALSE(doc.dirty());
    const auto second = doc.revision();
    doc.undo();
    CHECK(doc.revision() > second);
    CHECK(doc.snapshot().design->board == blank);
    CHECK(doc.dirty());
    doc.save();
    CHECK(read_bytes(board) == blank);
    const auto third = doc.revision();
    doc.redo();
    CHECK(doc.revision() > third);
    CHECK(doc.snapshot().design->board == accepted);
    doc.save();
    doc.open(board);
    CHECK_FALSE(doc.can_undo());
    CHECK(doc.snapshot().design->board == accepted);
}

TEST_CASE_METHOD(BoardFiles, "A canceled preview leaves all three files intact", "[gui_document][gui_model][item415]") {
    write_bytes(project, "{}\n");
    write_bytes(rules, "(version 1)\n");
    doc.open(board);
    auto command = edit();
    command.project = "{ }\n";
    command.rules = "(version 1)\r\n";
    doc.stage(command);
    REQUIRE(doc.preview());
    CHECK(doc.preview()->project == command.project);
    doc.cancel();
    CHECK_FALSE(doc.preview());
    CHECK_FALSE(doc.dirty());
    CHECK_FALSE(doc.can_undo());
    CHECK(doc.revision() == command.base_revision);
    CHECK(doc.snapshot().design->board == blank);
    CHECK(read_bytes(board) == blank);
    CHECK(read_bytes(project) == "{}\n");
    CHECK(read_bytes(rules) == "(version 1)\n");
}

TEST_CASE_METHOD(BoardFiles, "A late worker cannot overwrite an edit or an undo", "[gui_document][gui_model][item415]") {
    doc.open(board);
    auto worker = doc.snapshot();
    static_assert(!std::is_copy_constructible_v<kr::GuiDocument>);
    static_assert(!std::is_assignable_v<decltype((worker.revision)), std::uint64_t>);
    static_assert(std::is_const_v<std::remove_reference_t<decltype(*worker.design)>>);
    static_assert(!std::is_assignable_v<decltype((worker.design->board)), std::string>);
    CHECK(worker.design != doc.snapshot().design);
    doc.stage(edit());
    doc.accept();
    auto result = std::async(std::launch::async, [worker] {
        kr::GuiCommand command;
        command.base_revision = worker.revision;
        command.edits.upsert_properties.push_back({"Worker", "late"});
        return command;
    }).get();
    CHECK(worker.design->board == blank);
    CHECK_THROWS(doc.stage(result));
    doc.undo();
    CHECK_THROWS(doc.stage(result));
    doc.stage(edit());
    doc.redo();
    CHECK_FALSE(doc.preview());
    doc.undo();
    doc.stage(edit());
    doc.accept();
    CHECK_FALSE(doc.can_redo());
    const auto stale = edit();
    doc.open(board);
    CHECK_THROWS(doc.stage(stale));
}

TEST_CASE_METHOD(BoardFiles, "External edits stop preview, acceptance and save", "[gui_document][gui_model][item415]") {
    write_bytes(project, "{\"v\":1}");
    doc.open(board);
    const auto timestamp = fs::last_write_time(project);
    doc.stage(edit());
    write_bytes(project, "{\"v\":2}");
    fs::last_write_time(project, timestamp);
    CHECK_THROWS(doc.accept());
    doc.cancel();
    CHECK_THROWS(doc.stage(edit()));
    CHECK(doc.snapshot().design->board == blank);
    doc.open(board);
    doc.stage(edit());
    doc.accept();
    write_bytes(rules, "(version 1)");
    CHECK_THROWS(doc.save());
    fs::remove(rules);
    fs::remove(project);
    CHECK_THROWS(doc.save());
    write_bytes(project, "{\"v\":2}");
    write_bytes(board, "(kicad_pcb)");
    CHECK_THROWS(doc.save());
    CHECK_THROWS(doc.save_as(copy));
    CHECK_FALSE(fs::exists(copy));
    CHECK(read_bytes(board) == "(kicad_pcb)");
    CHECK(read_bytes(project) == "{\"v\":2}");
    CHECK(doc.dirty());
}

TEST_CASE_METHOD(BoardFiles, "Failure on file three restores the board and the project", "[gui_document][gui_model][item415]") {
    const bool existing = GENERATE(false, true);
    if (existing) write_bytes(project, "{}");
    write_bytes(rules, "(version 1)");
    doc.open(board);
    auto command = edit();
    command.project = "{\"v\":2}";
    command.rules = "(version 1)\n";
    doc.stage(command);
    doc.accept();
    const auto accepted = doc.snapshot();
    const auto perms = fs::status(rules).permissions();
    fs::permissions(rules, fs::perms::owner_read);
    CHECK_THROWS_AS(doc.save(), std::runtime_error);
    fs::permissions(rules, perms);
    CHECK(read_bytes(board) == blank);
    CHECK(fs::exists(project) == existing);
    if (existing) CHECK(read_bytes(project) == "{}");
    CHECK(read_bytes(rules) == "(version 1)");
    CHECK(doc.dirty());
    CHECK(doc.revision() == accepted.revision);
    doc.save();
    CHECK(read_bytes(board) == accepted.design->board);
    CHECK(read_bytes(project) == command.project);
    CHECK(read_bytes(rules) == command.rules);
    doc.undo();
    doc.save();
    CHECK(fs::exists(project) == existing);
    CHECK(read_bytes(board) == blank);
    CHECK(read_bytes(rules) == "(version 1)");
}

TEST_CASE_METHOD(BoardFiles, "Save As protects other designs and keeps the history", "[gui_document][gui_model][item415]") {
    write_bytes(project, "{}");
    write_bytes(rules, "(version 1)");
    doc.open(board);
    doc.stage(edit());
    doc.accept();
    const auto accepted = doc.snapshot();
    const auto other = directory / "copy.kicad_pro";
    write_bytes(other, "external");
    CHECK_THROWS(doc.save_as(copy));
    CHECK_FALSE(fs::exists(copy));
    CHECK(read_bytes(other) == "external");
    CHECK(doc.path() == board);
    fs::remove(other);
    doc.save_as(copy);
    CHECK(doc.revision() > accepted.revision);
    CHECK(doc.path() == copy);
    CHECK(read_bytes(copy) == accepted.design->board);
    CHECK(read_bytes(other) == "{}");
    CHECK(read_bytes(directory / "copy.kicad_dru") == "(version 1)");
    CHECK(read_bytes(board) == blank);
    doc.undo();
    doc.save();
    CHECK(read_bytes(copy) == blank);
    doc.redo();
    doc.save();
    doc.open(copy);
    CHECK(doc.snapshot().design->board == accepted.design->board);
}

TEST_CASE_METHOD(BoardFiles, "A failed open or save keeps the accepted revision", "[gui_document][gui_model][item415]") {
    doc.open(board);
    doc.stage(edit());
    doc.accept();
    const auto accepted = doc.snapshot();
    write_bytes(copy, "(kicad_pcb");
    CHECK_THROWS(doc.open(copy));
    CHECK_THROWS(doc.save_as(copy));
    CHECK(read_bytes(copy) == "(kicad_pcb");
    const auto scratch = directory / "board.kicad_pcb.save";
    fs::create_directory(scratch);
    write_bytes(scratch / "backup", "original");
    CHECK_THROWS(doc.save());
    CHECK(read_bytes(scratch / "backup") == "original");
    fs::create_directory(project);
    CHECK_THROWS(doc.save());
    CHECK(doc.path() == board);
    CHECK(doc.revision() == accepted.revision);
    CHECK(doc.snapshot().design->board == accepted.design->board);
    CHECK(read_bytes(board) == blank);
}

TEST_CASE_METHOD(BoardFiles, "Keys identify pads without UUIDs after a footprint moves", "[gui_document][gui_model][item415]") {
    const std::string footprint = R"((footprint "Header" (layer "F.Cu") (at 5 7)
      (property "Reference" "J1")
      (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu"))
      (pad "1" smd rect (at 0 2) (size 1 1) (layers "F.Cu"))))";
    write_bytes(board, "(kicad_pcb " + footprint + ")");
    doc.open(board);
    const auto original = doc.snapshot();
    std::set<std::string> keys;
    for (const auto& entry : original.design->object_keys) CHECK(keys.insert(entry.second).second);
    CHECK(keys.contains("board/footprint:J1/pad:1"));
    auto moved = footprint;
    moved.replace(moved.find("5 7"), 3, "25 17");
    kr::GuiCommand command;
    command.base_revision = original.revision;
    command.edits.replace_top_level_raw.emplace_back(1, moved);
    doc.stage(command);
    doc.accept();
    doc.save();
    doc.open(board);
    const auto reloaded = doc.snapshot();
    CHECK(reloaded.design->board == "(kicad_pcb " + moved + ")");
    std::set<std::string> after;
    for (const auto& entry : reloaded.design->object_keys) after.insert(entry.second);
    CHECK(keys == after);
}

TEST_CASE_METHOD(BoardFiles, "KiCad 10 records and object keys survive a property edit", "[gui_document][gui_model][item415]") {
    auto original = read_bytes(fs::path(KR_SOURCE_DIR) / "tests/fixtures/via_protection/tented_only.kicad_pcb");
    original.insert(original.find("(general"),
                    "(property  \"Revision\"  \"A\" (future  1))\n\t(future_record (text \"x\"))\n\t");
    write_bytes(board, original);
    doc.open(board);
    const auto input = doc.snapshot();
    std::set<std::string> keys;
    for (const auto& entry : input.design->object_keys) CHECK(keys.insert(entry.second).second);
    CHECK(keys.contains("uuid:267a0000-0000-4000-8000-000000000009"));
    CHECK(keys.contains("uuid:267a0000-0000-4000-8000-000000000004"));
    CHECK(keys.contains("board/property:Revision"));
    auto expected = original;
    expected.replace(expected.find("\"A\""), 3, "\"Longer\"");
    auto command = edit();
    command.edits.upsert_properties.push_back({"Revision", "Longer"});
    doc.stage(command);
    doc.accept();
    CHECK(doc.snapshot().design->board == expected);
    doc.undo();
    CHECK(doc.snapshot().design->board == original);
    doc.redo();
    doc.save();
    doc.open(board);
    const auto reloaded = doc.snapshot();
    CHECK(reloaded.design->board == expected);
    CHECK(read_bytes(board) == expected);
    std::set<std::string> after;
    for (const auto& entry : reloaded.design->object_keys) after.insert(entry.second);
    CHECK(keys == after);
}

const std::string workspace_board = R"((kicad_pcb (version 20260206) (generator "pcbnew")
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (4 "In1.Cu" power) (25 "Edge.Cuts" user))
  (net "GND")
  (gr_rect (start 0 0) (end 40 20) (stroke (width 0.05) (type default)) (layer "Edge.Cuts"))
  (footprint "R" (layer "F.Cu") (at 10 10)
    (property "Reference" "R1") (property "Value" "10k" (effects (font (size 1 1))))
    (pad "1" smd rect (at -2 0 90) (size 4 2) (layers "F.Cu") (net "GND"))
    (pad "2" thru_hole circle (at 2 0) (size 2 2) (drill 1) (layers "*.Cu") (net "GND")))
  (footprint "C" (layer "B.Cu") (locked yes) (at 30 10)
    (property "Reference" "C1") (property "Value" "1u"))
  (segment (start 12 10) (end 28 10) (width 0.5) (layer "F.Cu") (net "GND"))
  (segment (start 12 10) (end 28 10) (width 0.5) (layer "B.Cu") (net "GND"))
  (via (at 25 10) (size 2) (drill 1) (layers "F.Cu" "B.Cu") (net "GND"))
  (arc (start 14 7) (mid 17 4) (end 20 7) (width 0.4) (layer "F.Cu") (net "GND"))
  (zone (net "GND") (layer "F.Cu") (name "Return")
    (connect_pads (clearance 0.3)) (min_thickness 0.2)
    (polygon (pts (xy 28 2) (xy 38 2) (xy 38 8) (xy 28 8)))
    (polygon (pts (xy 30 4) (xy 33 4) (xy 33 6) (xy 30 6)))))
)";

TEST_CASE_METHOD(BoardFiles, "The PCB view fits a blank board and clears a prior selection on reload",
                 "[gui_model][item416]") {
    kr::GuiPcb view;
    view.resize({800, 400});
    write_bytes(board, workspace_board);
    doc.open(board);
    view.load(doc.snapshot(), true);
    view.pick(view.camera().screen({10000, 10000}));
    REQUIRE(view.selected());
    view.activate(2);
    view.show(1, false);
    write_bytes(board, blank);
    doc.open(board);
    view.load(doc.snapshot(), true);
    view.layer_wheel(-1);
    view.zoom({0, 0}, 1);
    view.pick({400, 200});
    CHECK(view.layers().empty());
    CHECK(view.draw_order().empty());
    CHECK_FALSE(view.selected());
    CHECK_FALSE(view.can_edit_value());
    CHECK_THROWS(view.stage_value(doc, "X"));
    write_bytes(board, workspace_board);
    doc.open(board);
    view.load(doc.snapshot(), true);
    CHECK(view.active() == 0);
    CHECK(view.visible(1));
}

TEST_CASE_METHOD(BoardFiles, "Layer steps stop at both ends and only visible copper can win a pick",
                 "[gui_model][item416]") {
    write_bytes(board, workspace_board);
    doc.open(board);
    kr::GuiPcb view;
    view.load(doc.snapshot(), true);
    view.resize({800, 400});
    REQUIRE(view.layers() == std::vector<std::string>{"F.Cu", "In1.Cu", "B.Cu", "Edge.Cuts"});
    const auto center = view.camera().screen({20000, 10000});
    const auto scale = view.camera().scale;
    view.layer_wheel(1);
    CHECK(view.active() == 0);
    view.pick(center);
    REQUIRE(view.selected());
    CHECK(view.selected()->kind == kr::GuiPcbKind::Segment);
    CHECK(view.selected()->index == 0);
    view.layer_wheel(-0.5);
    CHECK(view.active() == 0);
    view.layer_wheel(-1.5);
    CHECK(view.active() == 2);
    CHECK(view.camera().scale == scale);
    view.pick(center);
    REQUIRE(view.selected());
    CHECK(view.selected()->index == 1);
    view.show(2, false);
    CHECK_FALSE(view.selected());
    CHECK(view.active() == 2);
    view.pick(center);
    REQUIRE(view.selected());
    CHECK(view.selected()->index == 0);
    view.show(0, false);
    view.pick(center);
    CHECK_FALSE(view.selected());
    view.layer_wheel(-20);
    view.layer_wheel(-1);
    CHECK(view.active() == 3);
    view.show(1, false);
    view.show(3, false);
    CHECK(view.draw_order().empty());
}

TEST_CASE_METHOD(BoardFiles, "The 2D transform and picks agree after zoom and pan", "[gui_model][item416]") {
    write_bytes(board, workspace_board);
    doc.open(board);
    kr::GuiPcb view;
    view.load(doc.snapshot(), true);
    view.resize({800, 400});
    const auto scale = view.camera().scale;
    view.zoom({800, 0}, 2);
    view.zoom({0, 400}, 2);
    view.zoom({-1, 0}, -1);
    CHECK(view.camera().scale == scale);
    for (const auto steps : {-5, 0, 7, 100}) {
        for (const auto& [world, kind] : std::vector<std::pair<kr::Vec2, kr::GuiPcbKind>>{
                 {{8000, 11500}, kr::GuiPcbKind::Pad}, {{10000, 10000}, kr::GuiPcbKind::Part},
                 {{25000, 10000}, kr::GuiPcbKind::Via}, {{17000, 4000}, kr::GuiPcbKind::Arc},
                 {{35000, 5000}, kr::GuiPcbKind::Zone}, {{22000, 10000}, kr::GuiPcbKind::Segment}}) {
            view.fit();
            const auto pixel = view.camera().screen(world);
            view.zoom(pixel, steps);
            CHECK(kr::norm(view.camera().world(pixel) - world) < 1e-6);
            view.pan({-15, 10});
            view.resize({800, 400});
            view.pick(pixel + kr::Vec2{-15, 10});
            REQUIRE(view.selected());
            CHECK(view.selected()->kind == kind);
            view.pick({800, 400});
            CHECK(view.selected());
            CHECK(view.active() == 0);
        }
    }
    view.fit();
    view.pick(view.camera().screen({31500, 5000}));  // Zone cutout.
    CHECK_FALSE(view.selected());
    view.pick(view.camera().screen({9500, 11500}));  // Outside the rotated pad.
    CHECK_FALSE(view.selected());
}

TEST_CASE_METHOD(BoardFiles, "The inspector rejects hidden, locked and stale part edits", "[gui_model][item416]") {
    write_bytes(board, workspace_board);
    doc.open(board);
    kr::GuiPcb view;
    view.load(doc.snapshot(), true);
    view.resize({800, 400});
    view.pick(view.camera().screen({30000, 10000}));
    REQUIRE(view.selected());
    CHECK_FALSE(view.can_edit_value());
    view.pick(view.camera().screen({12000, 10000}));
    REQUIRE(view.can_edit_value());
    view.stage_value(doc, "1k");
    view.pick({0, 0});
    CHECK(view.selected());
    view.show(0, false);  // The through pad remains visible, but its footprint is hidden.
    CHECK(view.selected());
    CHECK_FALSE(view.can_edit_value());
    CHECK_THROWS(view.accept_value(doc));
    view.cancel_value(doc);
    CHECK_FALSE(doc.preview());
    CHECK_THROWS(view.stage_value(doc, "1k"));
    CHECK_FALSE(doc.can_undo());
    view.show(0, true);
    doc.stage(edit());
    doc.accept();
    CHECK_THROWS(view.stage_value(doc, "1k"));
    CHECK_FALSE(doc.preview());
}

TEST_CASE_METHOD(BoardFiles, "Part and board properties use one byte-exact undo history", "[gui_model][item416]") {
    write_bytes(board, workspace_board);
    doc.open(board);
    kr::GuiPcb view;
    view.load(doc.snapshot(), true);
    view.resize({800, 400});
    view.pick(view.camera().screen({8000, 10000}));
    REQUIRE(view.can_edit_value());
    view.stage_value(doc, "1\"k");
    auto expected = workspace_board;
    expected.replace(expected.find("10k"), 3, "1\\\"k");
    REQUIRE(doc.preview());
    CHECK(doc.preview()->board == expected);
    CHECK(doc.snapshot().design->board == workspace_board);
    view.accept_value(doc);
    doc.stage(edit());
    doc.accept();
    doc.undo();
    view.load(doc.snapshot(), false);
    REQUIRE(view.selected());
    CHECK(view.selected()->kind == kr::GuiPcbKind::Pad);
    CHECK(view.board().footprints[view.selected()->index].value == "1\"k");
    CHECK(doc.snapshot().design->board == expected);
    doc.undo();
    CHECK(doc.snapshot().design->board == workspace_board);
    doc.redo();
    doc.save();
    doc.open(board);
    view.load(doc.snapshot(), true);
    CHECK_FALSE(view.selected());
    CHECK(view.board().raw_text == expected);
}

}  // namespace
