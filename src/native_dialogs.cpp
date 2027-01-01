// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/native_dialogs.hpp"

#include "kr/board_input.hpp"
#include "kr/checkpoint.hpp"

#include <charconv>
#include <fstream>
#include <stdexcept>
#include <utility>

namespace kr {
namespace fs = std::filesystem;

std::string_view NativePicker::api() const {
    const auto kind = request.kind;
    const bool color = kind == PickerKind::Color;
    const bool print = kind == PickerKind::Print;
    switch (host) {
    case DialogHost::Mac:
        if (color) return "NSColorPanel";
        if (print) return "NSPrintPanel";
        return kind == PickerKind::Save ? "NSSavePanel" : "NSOpenPanel";
    case DialogHost::Windows:
        if (color) return "ChooseColorW";
        if (print) return "PrintDlgExW";
        return "IFileDialog";
    case DialogHost::Gnome:
    case DialogHost::Kde:
        if (use_portal && !color)
            return print ? "org.freedesktop.portal.Print" : "org.freedesktop.portal.FileChooser";
        if (host == DialogHost::Kde) {
            if (color) return "QColorDialog";
            return print ? "QPrintDialog" : "QFileDialog";
        }
        if (color) return "GtkColorDialog";
        return print ? "GtkPrintDialog" : "GtkFileDialog";
    }
    throw std::invalid_argument("Unknown dialog host.");
}

NativePicker native_picker(DialogHost host, PickerRequest request, bool use_portal) {
    return {std::move(request), host, use_portal};
}

PickerResponse NativePicker::receive(std::string_view source, PickerResponse response) const {
    // Reject all other sources. Never run osascript, zenity or kdialog.
    if (source != api()) return PickerError{"The picker source is not the selected native API."};
    if (std::holds_alternative<PickerCancelled>(response) || std::holds_alternative<PickerError>(response))
        return response;
    if (request.kind == PickerKind::Color) {
        if (std::holds_alternative<PickerColor>(response)) return response;
    } else if (request.kind == PickerKind::Print) {
        if (std::holds_alternative<PrintSelection>(response)) return response;
    } else if (auto* path = std::get_if<fs::path>(&response); path && !path->empty()) {
        return response;
    }
    return PickerError{"The result does not match the picker."};
}

std::string_view button_text(DialogButton button) {
    using enum DialogButton;
    switch (button) {
    case Open: return "Open";
    case Apply: return "Apply";
    case Save: return "Save";
    case Cancel: return "Cancel";
    case Close: return "Close";
    case Reset: return "Reset Options";
    case Reload: return "Reload";
    case Discard: return "Discard Changes";
    case DontSave: return "Don't Save";
    }
    throw std::invalid_argument("Unknown dialog button.");
}

DialogRole button_role(DialogButton button) {
    using enum DialogButton;
    switch (button) {
    case Open: case Apply: case Save: return DialogRole::Accept;
    case Close: case Cancel: return DialogRole::Reject;
    case Reset: case Reload: case Discard: case DontSave: return DialogRole::Destructive;
    }
    throw std::invalid_argument("Unknown dialog button.");
}

DialogLayout dialog_layout(DialogHost host, DialogButton action, DialogButton dismiss,
                           std::optional<DialogButton> destructive) {
    const bool danger = button_role(action) == DialogRole::Destructive;
    if (button_role(dismiss) != DialogRole::Reject || button_role(action) == DialogRole::Reject ||
        (destructive && (danger || button_role(*destructive) != DialogRole::Destructive)))
        throw std::invalid_argument("The dialog button roles conflict.");

    DialogLayout layout{host, {}, {}, dismiss, danger ? action : destructive};
    if (!layout.separate) layout.default_button = action;
    const bool primary_first = host == DialogHost::Windows;
    layout.buttons.push_back(primary_first ? action : dismiss);
    if (destructive) layout.buttons.push_back(*destructive);
    layout.buttons.push_back(primary_first ? dismiss : action);
    return layout;
}

std::optional<DialogButton> DialogLayout::key(DialogKey key) const {
    if (key == DialogKey::Escape || (key == DialogKey::CommandPeriod && host == DialogHost::Mac))
        return escape;
    if (key == DialogKey::Return) return default_button;
    return {};
}

DocumentGuard::DocumentGuard(GuiDocument& document, DocumentAction action)
    : document_(document), action_(action), revision_(document.revision()), dirty_(document.dirty()) {}

std::optional<DocumentPrompt> DocumentGuard::prompt(DialogHost host) const {
    using enum DialogButton;
    if (action_ == DocumentAction::Reset)
        return DocumentPrompt{"Reset all options?", "This removes all changes to the options.",
                              dialog_layout(host, Reset)};
    const bool reload = action_ == DocumentAction::Reload;
    if (!dirty_) {
        if (!reload) return {};
        return DocumentPrompt{"Reload the board?", "This replaces the board with the file on disk.",
                              dialog_layout(host, Reload)};
    }
    const auto title = reload ? "Save changes before you reload?" :
        action_ == DocumentAction::Close ? "Save changes before you close?" : "Save changes before you switch boards?";
    return DocumentPrompt{title, "If you do not save, you will lose your changes.",
                          dialog_layout(host, Save, Cancel, reload ? Discard : DontSave)};
}

bool DocumentGuard::allow(std::optional<DialogButton> choice) const {
    using enum DialogButton;
    if (document_.revision() != revision_ || document_.dirty() != dirty_ || document_.preview())
        return false;
    if (action_ == DocumentAction::Reset) return choice == Reset;
    const bool reload = action_ == DocumentAction::Reload;
    if (!dirty_) return reload ? choice == Reload : !choice;
    if (choice == Save) {
        document_.save();
        return !document_.dirty();
    }
    return choice == (reload ? Discard : DontSave);
}

NamedHistory::NamedHistory(GuiDocument& document) : document_(document), revision_(document.revision()) {
    if (document_.can_undo() || document_.can_redo())
        throw std::logic_error("Start the named history before the first edit.");
}

void NamedHistory::check_revision() const {
    if (document_.revision() != revision_)
        throw std::logic_error("The document history changed outside the named history.");
}

void NamedHistory::accept(HistoryAction action) {
    check_revision();
    if (action.name.find_first_not_of(" \t\r\n") == std::string::npos)
        throw std::invalid_argument("Give the edit an action name.");
    // Allocate before accept(). If it fails, keep all Redo steps.
    if (cursor_ == actions_.capacity()) actions_.reserve(cursor_ * 2 + 1);
    document_.accept(action.name);
    actions_.resize(cursor_);
    actions_.push_back(std::move(action));
    ++cursor_;
    revision_ = document_.revision();
}

std::string NamedHistory::undo() {
    check_revision();
    if (!cursor_) throw std::logic_error("There is no command to undo.");
    auto target = actions_[cursor_ - 1].target;
    document_.undo();
    --cursor_;
    revision_ = document_.revision();
    return target;
}

std::string NamedHistory::redo() {
    check_revision();
    if (cursor_ == actions_.size()) throw std::logic_error("There is no command to redo.");
    auto target = actions_[cursor_].target;
    document_.redo();
    ++cursor_;
    revision_ = document_.revision();
    return target;
}

void NamedHistory::save_as(const fs::path& board) {
    check_revision();
    document_.save_as(board);
    revision_ = document_.revision();
}

NativeMenuState NamedHistory::menu_state(NativeMenuState state) const {
    check_revision();
    state.undo_action = cursor_ ? actions_[cursor_ - 1].name : "";
    state.redo_action = cursor_ < actions_.size() ? actions_[cursor_].name : "";
    return state;
}

namespace {
constexpr std::string_view format = "HyperRoute autosave 1\n";

void append_field(std::string& data, std::string_view field) {
    data += std::to_string(field.size()) + "\n";
    data += field;
}

std::uint64_t number(std::string_view& data) {
    std::uint64_t value = 0;
    const auto end = data.data() + data.size();
    const auto [pos, error] = std::from_chars(data.data(), end, value);
    if (error != std::errc{} || pos == end || *pos != '\n')
        throw std::runtime_error("Invalid autosave number.");
    data.remove_prefix(pos - data.data() + 1);
    return value;
}

std::string field(std::string_view& data) {
    const auto size = number(data);
    if (size > data.size()) throw std::runtime_error("Incomplete autosave field.");
    std::string value(data.substr(0, size));
    data.remove_prefix(size);
    return value;
}

std::string source_name(const fs::path& source) {
    const auto name = fs::absolute(source).u8string();
    return {name.begin(), name.end()};
}
} // namespace

fs::path autosave_path(const fs::path& source) {
    auto path = source;
    path += ".hr-autosave";
    return path;
}

void write_autosave(const GuiDocument& document) {
    const auto snap = document.snapshot();
    std::string data = std::to_string(snap.revision) + "\n";
    append_field(data, source_name(document.path()));
    append_field(data, snap.design->board);
    for (const auto* file : {&snap.design->project, &snap.design->rules}) {
        if (*file) append_field(data, **file);
        else data += "-\n";
    }
    const auto digest = input_sha256(data);
    data.insert(0, digest);
    data.insert(0, format);
    std::string error;
    if (!write_file_atomic(autosave_path(document.path()), data, &error))
        throw std::runtime_error(error);
}

RecoveryRecord read_autosave(const fs::path& source) {
    std::ifstream file(autosave_path(source), std::ios::binary);
    if (!file) throw std::runtime_error("Cannot open the autosave file.");
    const std::string bytes(std::istreambuf_iterator<char>{file}, {});
    std::string_view data(bytes);
    if (!data.starts_with(format)) throw std::runtime_error("Unknown autosave format.");
    data.remove_prefix(format.size());
    if (data.size() < 64 || input_sha256(data.substr(64)) != data.substr(0, 64))
        throw std::runtime_error("The autosave checksum is incorrect.");
    data.remove_prefix(64);
    RecoveryRecord record{source, number(data), {}, {}, {}};
    if (field(data) != source_name(source)) throw std::runtime_error("The autosave is for another board.");
    record.board = field(data);
    for (auto* companion : {&record.project, &record.rules}) {
        if (data.starts_with("-\n")) data.remove_prefix(2);
        else *companion = field(data);
    }
    if (!data.empty()) throw std::runtime_error("Extra data in the autosave file.");
    return record;
}

} // namespace kr
