// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/gui_options.hpp"
#include <array>
#include <iosfwd>
#include <optional>

namespace kr {
enum class TuiScope { Global, Project, File };
enum class TuiKey { Up, Down, Enter, Esc, Tab, Slash, Backspace, Text };
struct TuiJob {
    std::uint64_t pid;
    std::string board, phase;
    int completed, total;
    std::uint64_t expansions;
};

// Feed decoded key events and process snapshots from the host. No terminal
// mode changes, shell evaluation, IO, process polling or wall clock here.
class CliTui {
public:
    CliTui();
    void key(TuiKey, std::string_view text = {});
    void search(std::string query);
    std::string selected() const;
    bool set(TuiScope, const std::string& id, std::string value);
    void reset(TuiScope, const std::string& id);
    std::optional<TuiScope> provenance(const std::string& id) const;
    GuiOptionState effective() const;
    // Run before launching a job to include cross-option conflicts and required inputs.
    std::vector<GuiValidationIssue> validate() const { return gui_validate_state(effective()); }
    // Sorted explicit overrides, including overrides equal to a built-in default.
    std::string serialize() const;
    void update(TuiJob job);
    bool progress(std::uint64_t pid, const std::string& board, std::string_view line);
    void command(const std::string& line);
    void remove(std::uint64_t pid);
    std::string render(bool ansi = false, std::size_t rows = 12) const;
    const std::string& error() const { return error_; }
private:
    std::array<std::map<std::string, std::string>, 3> values_;
    std::map<std::uint64_t, TuiJob> jobs_;
    TuiScope scope_ = TuiScope::Global;
    std::vector<GuiFilterMatch> visible_;
    std::size_t cursor_ = 0;
    enum class Mode { Browse, Search, Edit } mode_ = Mode::Browse;
    std::string query_, input_, error_;
};
int run_tui(const std::vector<std::string>& args, std::istream& in, std::ostream& out, std::ostream& err);
}  // namespace kr
