// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/native_dialogs.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <chrono>
#include <fstream>
#include <stdexcept>

namespace {
using namespace kr;
using enum DialogHost;
using enum DialogButton;
namespace fs = std::filesystem;

TEST_CASE("Native pickers preserve the request and reject other sources", "[native_dialogs]") {
    struct Row {
        DialogHost host;
        bool portal;
        std::array<std::string_view, 5> api;
    };
    const Row rows[] = {
        {Mac, false, {"NSOpenPanel", "NSSavePanel", "NSOpenPanel", "NSColorPanel", "NSPrintPanel"}},
        {Windows, false, {"IFileDialog", "IFileDialog", "IFileDialog", "ChooseColorW", "PrintDlgExW"}},
        {Gnome, false, {"GtkFileDialog", "GtkFileDialog", "GtkFileDialog", "GtkColorDialog", "GtkPrintDialog"}},
        {Kde, false, {"QFileDialog", "QFileDialog", "QFileDialog", "QColorDialog", "QPrintDialog"}},
        {Gnome, true, {"org.freedesktop.portal.FileChooser", "org.freedesktop.portal.FileChooser",
                       "org.freedesktop.portal.FileChooser", "GtkColorDialog", "org.freedesktop.portal.Print"}},
        {Kde, true, {"org.freedesktop.portal.FileChooser", "org.freedesktop.portal.FileChooser",
                     "org.freedesktop.portal.FileChooser", "QColorDialog", "org.freedesktop.portal.Print"}},
    };
    constexpr std::array kinds{PickerKind::Open, PickerKind::Save, PickerKind::Folder,
                               PickerKind::Color, PickerKind::Print};
    for (const auto& row : rows) {
        for (std::size_t i = 0; i < kinds.size(); ++i) {
            const PickerRequest request{kinds[i], "Board 'A' & B", "my folder/a $b.kicad_pcb",
                                        {{"Boards", {"kicad_pcb", "dsn"}}, {"Sessions", {"ses"}}},
                                        PickerColor{1, 2, 3, 4}};
            const auto picker = native_picker(row.host, request, row.portal);
            const auto api = row.api[i];
            CHECK(picker.api() == api);
            CHECK(picker.request == request);
            for (auto name : {"osascript", "zenity", "kdialog"})
                CHECK(std::holds_alternative<PickerError>(picker.receive(name, request.initial_path)));
            CHECK(std::holds_alternative<PickerCancelled>(picker.receive(api, PickerCancelled{})));
            CHECK(std::get<PickerError>(picker.receive(api, PickerError{"Busy"})).message == "Busy");
            CHECK(std::holds_alternative<PickerError>(picker.receive(api, fs::path{})));
            if (request.kind == PickerKind::Color) {
                CHECK(std::get<PickerColor>(picker.receive(api, *request.initial_color)) == *request.initial_color);
            } else if (request.kind == PickerKind::Print) {
                CHECK(std::get<PrintSelection>(picker.receive(api, PrintSelection{"A4"})).settings == "A4");
            } else {
                CHECK(std::get<fs::path>(picker.receive(api, request.initial_path)) == request.initial_path);
                CHECK(std::holds_alternative<PickerError>(picker.receive(api, *request.initial_color)));
            }
        }
    }
}

TEST_CASE("The desktop sets button order and only safe actions use Return", "[native_dialogs]") {
    for (auto host : {Mac, Windows, Gnome, Kde}) {
        auto layout = dialog_layout(host, Open);
        CHECK(layout.initial_focus() == Open);
        CHECK(layout.key(DialogKey::Return) == Open);
        CHECK(layout.key(DialogKey::Escape) == Cancel);
        CHECK(layout.key(DialogKey::CommandPeriod) == (host == Mac ? std::optional{Cancel} : std::nullopt));
        CHECK_FALSE(layout.separate);
        CHECK(layout.use_qt_roles() == (host == Kde));
        if (host == Windows) {
            CHECK(layout.buttons == std::vector{Open, Cancel});
            CHECK(dialog_layout(host, Apply, Close).buttons == std::vector{Apply, Close});
        } else if (host != Kde) {
            CHECK(layout.buttons == std::vector{Cancel, Open});
        }
        layout = dialog_layout(host, Save, Cancel, DontSave);
        REQUIRE(layout.buttons.size() == 3);
        if (host == Windows) CHECK(layout.buttons == std::vector{Save, DontSave, Cancel});
        else if (host != Kde) CHECK(layout.buttons == std::vector{Cancel, DontSave, Save});
        else {
            CHECK(button_role(Save) == DialogRole::Accept);
            CHECK(button_role(DontSave) == DialogRole::Destructive);
            CHECK(button_role(Cancel) == DialogRole::Reject);
        }
        CHECK(layout.separate == DontSave);
        CHECK(layout.initial_focus() == Cancel);
        CHECK(dialog_layout(host, Reset).initial_focus() == Cancel);
        CHECK_FALSE(layout.key(DialogKey::Return));
        CHECK_FALSE(dialog_layout(host, Reset).key(DialogKey::Return));
    }
    CHECK_THROWS_AS(dialog_layout(Mac, Cancel), std::invalid_argument);
    CHECK_THROWS_AS(dialog_layout(Windows, Apply, Discard), std::invalid_argument);
    CHECK_THROWS_AS(dialog_layout(Kde, Reset, Cancel, Discard), std::invalid_argument);
    CHECK_THROWS_AS(dialog_layout(Gnome, Save, Cancel, Open), std::invalid_argument);
    CHECK(button_text(Open) == "Open");
    CHECK(button_text(Apply) == "Apply");
    CHECK(button_text(Save) == "Save");
    CHECK(button_text(Cancel) == "Cancel");
    CHECK(button_text(Close) == "Close");
    CHECK(button_text(Reset) == "Reset Options");
    CHECK(button_text(Reload) == "Reload");
    CHECK(button_text(Discard) == "Discard Changes");
    CHECK(button_text(DontSave) == "Don't Save");
}

std::string bytes(const fs::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) throw std::runtime_error("Cannot read the test file.");
    return {std::istreambuf_iterator<char>{stream}, {}};
}

struct BoardFile {
    fs::path dir = fs::temp_directory_path() /
        ("kr-dialog-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::path path = dir / "A B.kicad_pcb";
    GuiDocument doc;

    BoardFile() {
        if (!fs::create_directory(dir)) throw std::runtime_error("Cannot make the test directory.");
        std::ofstream(path) << "(kicad_pcb (version 20260206) (generator \"pcbnew\"))\n";
        doc.open(path);
    }
    ~BoardFile() {
        std::error_code error;
        fs::remove_all(dir, error);
    }
    void stage(std::string value) {
        GuiCommand change;
        change.base_revision = doc.revision();
        change.edits.upsert_properties.push_back({"Revision", std::move(value)});
        doc.stage(change);
    }
};

TEST_CASE_METHOD(BoardFile, "Require explicit consent before a destructive action", "[native_dialogs]") {
    for (auto action : {DocumentAction::Close, DocumentAction::Switch}) {
        const DocumentGuard clean(doc, action);
        CHECK_FALSE(clean.prompt(Mac));
        CHECK(clean.allow());
        CHECK_FALSE(clean.allow(Cancel));
    }
    const DocumentGuard reload(doc, DocumentAction::Reload);
    REQUIRE(reload.prompt(Windows));
    CHECK_FALSE(reload.allow());
    CHECK(reload.allow(Reload));
    CHECK_FALSE(reload.allow(Discard));
    const auto original = bytes(path);
    stage("B");
    CHECK_FALSE(reload.allow(Reload));
    doc.accept();
    CHECK_FALSE(reload.allow(Reload));
    const auto before = doc.snapshot();
    for (auto action : {DocumentAction::Reset, DocumentAction::Reload, DocumentAction::Close, DocumentAction::Switch}) {
        const DocumentGuard guard(doc, action);
        const auto prompt = guard.prompt(Mac);
        REQUIRE(prompt);
        const auto& layout = prompt->layout;
        REQUIRE(layout.separate);
        CHECK_FALSE(guard.allow());
        CHECK_FALSE(guard.allow(layout.key(DialogKey::Return)));
        CHECK_FALSE(guard.allow(layout.key(DialogKey::Escape)));
        CHECK_FALSE(guard.allow(layout.key(DialogKey::CommandPeriod)));
        CHECK_FALSE(guard.allow(Apply));
        CHECK(doc.revision() == before.revision);
        CHECK(doc.snapshot().design->project == before.design->project);
        CHECK(doc.snapshot().design->rules == before.design->rules);
        CHECK(doc.snapshot().design->board == before.design->board);
        CHECK(doc.dirty());
        CHECK(bytes(path) == original);
        if (action == DocumentAction::Reset) {
            CHECK(layout.buttons == std::vector{Cancel, Reset});
            CHECK_FALSE(guard.allow(Save));
            CHECK(guard.allow(Reset));
        } else {
            const auto discard = action == DocumentAction::Reload ? Discard : DontSave;
            CHECK(layout.buttons == std::vector{Cancel, discard, Save});
            CHECK(guard.allow(discard));
            CHECK_FALSE(guard.allow(Reset));
        }
    }
    const DocumentGuard guard(doc, DocumentAction::Close);
    REQUIRE(guard.allow(Save));
    CHECK(bytes(path) == before.design->board);
    CHECK_FALSE(doc.dirty());
    CHECK_FALSE(guard.allow(DontSave));
}

TEST_CASE_METHOD(BoardFile, "A save error keeps the dirty document and the external file", "[native_dialogs]") {
    stage("B");
    doc.accept();
    const auto before = doc.snapshot();
    const DocumentGuard guard(doc, DocumentAction::Reload);
    std::ofstream(path, std::ios::app) << " ";
    const auto external = bytes(path);
    CHECK_THROWS_AS(guard.allow(Save), std::runtime_error);
    CHECK(bytes(path) == external);
    CHECK(doc.dirty());
    CHECK(doc.snapshot().design->board == before.design->board);
}

TEST_CASE_METHOD(BoardFile, "The Edit menu follows named revisions and returns the target", "[native_dialogs]") {
    NamedHistory history(doc);
    const auto label = [&](std::string_view id) {
        const auto menu = native_menus(ShellHost::WinUI3Win32, {}, 1200, doc, history.menu_state());
        for (const auto& group : menu.menus)
            if (group.title == "Edit")
                for (const auto& entry : group.items)
                    if (entry.id == id) return entry.label;
        throw std::logic_error("The Edit menu has no such action.");
    };
    CHECK_THROWS_AS(history.undo(), std::logic_error);
    CHECK_THROWS_AS(history.redo(), std::logic_error);
    stage("B");
    CHECK_THROWS_AS(history.accept({" ", "board"}), std::invalid_argument);
    history.accept({"Set Property", "board"});
    const auto first = doc.snapshot();
    CHECK_THROWS_AS(NamedHistory{doc}, std::logic_error);
    stage("C");
    history.accept({"Change Revision", "Revision"});
    const auto second = doc.snapshot();
    CHECK(label("undo") == "Undo Change Revision");
    CHECK(label("redo") == "Redo");
    CHECK(history.undo() == "Revision");
    CHECK(doc.snapshot().design->board == first.design->board);
    CHECK(label("undo") == "Undo Set Property");
    CHECK(label("redo") == "Redo Change Revision");
    CHECK_THROWS_AS(history.accept({"No Preview", ""}), std::logic_error);
    CHECK(history.redo() == "Revision");
    CHECK(doc.snapshot().design->board == second.design->board);
    CHECK(history.undo() == "Revision");
    CHECK(history.undo() == "board");
    CHECK(label("undo") == "Undo");
    CHECK(label("redo") == "Redo Set Property");
    stage("D");
    history.accept({"Set Board Property", "board"});
    CHECK_FALSE(doc.can_redo());
    CHECK(history.menu_state().redo_action.empty());
    history.save_as(dir / "other.kicad_pcb");
    CHECK(label("undo") == "Undo Set Board Property");
    doc.undo();
    CHECK_THROWS_AS(history.menu_state(), std::logic_error);
}

TEST_CASE_METHOD(BoardFile, "Recover the last complete autosave without changing the board", "[native_dialogs]") {
    const auto original = bytes(path);
    const auto file = autosave_path(path);
    CHECK_THROWS_AS(read_autosave(path), std::runtime_error);
    write_autosave(doc);
    const auto first = read_autosave(path);
    CHECK(first.source == path);
    CHECK(first.board == original);
    CHECK_FALSE(first.project);
    CHECK_FALSE(first.rules);
    GuiCommand edit;
    edit.base_revision = doc.revision();
    edit.edits.upsert_properties.push_back({"Revision", "B"});
    edit.project = std::string("a\nb\0c", 5);
    edit.rules = "";
    doc.stage(edit);
    doc.accept();
    write_autosave(doc);
    const auto recovered = read_autosave(path);
    CHECK(recovered.revision == doc.revision());
    CHECK(recovered.revision != first.revision);
    CHECK(recovered.board == doc.snapshot().design->board);
    CHECK(recovered.project == edit.project);
    CHECK(recovered.rules == edit.rules);
    CHECK(bytes(path) == original);
    CHECK(doc.dirty());

    const auto other = dir / "other.kicad_pcb";
    fs::copy_file(file, autosave_path(other));
    CHECK_THROWS_AS(read_autosave(other), std::runtime_error);
    auto data = bytes(file);
    data.back() ^= 1;
    std::ofstream(file, std::ios::binary) << data;
    CHECK_THROWS_AS(read_autosave(path), std::runtime_error);
    fs::resize_file(file, 3);
    CHECK_THROWS_AS(read_autosave(path), std::runtime_error);
    fs::remove(file);
    fs::create_directory(file);
    CHECK_THROWS_AS(write_autosave(doc), std::runtime_error);
    CHECK(bytes(path) == original);
}
} // namespace
