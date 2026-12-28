// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/gui_document.hpp"
#include "kr/native_menus.hpp"

#include <variant>

namespace kr {

enum class DialogHost { Mac, Windows, Gnome, Kde };
enum class PickerKind { Open, Save, Folder, Color, Print };

struct PickerFilter {
    std::string title;
    std::vector<std::string> extensions;
    bool operator==(const PickerFilter&) const = default;
};

struct PickerColor {
    std::uint8_t red, green, blue, alpha = 255;
    bool operator==(const PickerColor&) const = default;
};

struct PickerRequest {
    PickerKind kind;
    std::string title;
    std::filesystem::path initial_path;
    std::vector<PickerFilter> filters;
    std::optional<PickerColor> initial_color;
    bool operator==(const PickerRequest&) const = default;
};

struct PickerCancelled {};
struct PickerError { std::string message; };
struct PrintSelection { std::string settings; };
using PickerResponse = std::variant<PickerCancelled, PickerError, std::filesystem::path, PickerColor, PrintSelection>;

// Bind the picker to the document window. Only the specified native API can supply the result.
struct NativePicker {
    PickerRequest request;
    DialogHost host;
    bool use_portal;
    std::string_view api() const;
    PickerResponse receive(std::string_view source, PickerResponse response) const;
};

NativePicker native_picker(DialogHost host, PickerRequest request, bool use_portal = false);

enum class DialogButton { Open, Apply, Save, Cancel, Close, Reset, Reload, Discard, DontSave };
enum class DialogRole { Accept, Reject, Destructive };
enum class DialogKey { Return, Escape, CommandPeriod };

std::string_view button_text(DialogButton button);
DialogRole button_role(DialogButton button);

struct DialogLayout {
    DialogHost host;
    // For QDialogButtonBox, add the buttons by role. The desktop style sets the order.
    std::vector<DialogButton> buttons;
    std::optional<DialogButton> default_button;
    DialogButton escape;
    // Put a gap on each side of this button. Do not give it initial focus.
    std::optional<DialogButton> separate;
    // Keep focus separate from the Return key. Disable automatic defaults in the host.
    DialogButton initial_focus() const { return default_button.value_or(escape); }
    bool use_qt_roles() const { return host == DialogHost::Kde; }
    std::optional<DialogButton> key(DialogKey key) const;
};

DialogLayout dialog_layout(DialogHost host, DialogButton action,
                           DialogButton dismiss = DialogButton::Cancel,
                           std::optional<DialogButton> destructive = {});

enum class DocumentAction { Reset, Reload, Close, Switch };
struct DocumentPrompt {
    std::string_view title, consequence;
    DialogLayout layout;
};

// Ask once for the current revision. Continue only if allow() returns true.
class DocumentGuard {
public:
    DocumentGuard(GuiDocument& document, DocumentAction action);
    std::optional<DocumentPrompt> prompt(DialogHost host) const;
    // A save error goes to the caller. Keep the document open on error.
    [[nodiscard]] bool allow(std::optional<DialogButton> choice = {}) const;

private:
    GuiDocument& document_;
    DocumentAction action_;
    std::uint64_t revision_;
    bool dirty_;
};

struct HistoryAction {
    std::string name;
    std::string target;
};

// Start after open(). Use this object for each change to the document history.
class NamedHistory {
public:
    explicit NamedHistory(GuiDocument& document);
    void accept(HistoryAction action);
    // Reveal the target that these functions return.
    std::string undo();
    std::string redo();
    void save_as(const std::filesystem::path& board);
    NativeMenuState menu_state(NativeMenuState state = {}) const;

private:
    void check_revision() const;
    GuiDocument& document_;
    std::uint64_t revision_;
    std::vector<HistoryAction> actions_;
    std::size_t cursor_ = 0;
};

struct RecoveryRecord {
    std::filesystem::path source;
    std::uint64_t revision;
    std::string board;
    std::optional<std::string> project, rules;
};

// Save the accepted revision in a separate file. Recovery never writes to the source.
std::filesystem::path autosave_path(const std::filesystem::path& source);
void write_autosave(const GuiDocument& document);
RecoveryRecord read_autosave(const std::filesystem::path& source);

} // namespace kr
