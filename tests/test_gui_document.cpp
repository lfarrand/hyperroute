// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_document.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <set>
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
    fs::path directory = fs::temp_directory_path() /
        ("kr-document-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::path board = directory / "board.kicad_pcb";
    fs::path project = directory / "board.kicad_pro";
    fs::path rules = directory / "board.kicad_dru";
    fs::path copy = directory / "copy.kicad_pcb";
    std::string blank = "(kicad_pcb (version 20260206)\r\n\t(generator \"pcbnew\")\r\n)\r\n";
    kr::GuiDocument doc;

    BoardFiles() {
        REQUIRE(fs::create_directory(directory));
        write_bytes(board, blank);
    }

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

}  // namespace
