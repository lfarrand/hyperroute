// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/gui_pcb.hpp"
#include "kr/gui_schematic_editor.hpp"
#include "kr/visual_time_machine.hpp"

namespace kr {
class GuiVisualTimeMachine {
public:
    bool open = false;
    // Call once per frame, also when the window is closed.
    bool draw(GuiDocument&, GuiSchematicEditor&, bool assisted = false);
    const auto& history() const { return history_; }

private:
    struct Pane {
        GuiPcb pcb;
        schematic::Sheet sheet;
    };
    std::optional<history::VisualTimeMachine> history_;
    inspect::ProjectLock lock_;
    std::uint64_t board_revision_ = 0, sheet_revision_ = 0;
    std::filesystem::path sheet_path_;
    history::Filter filter_;
    std::optional<history::Lanes> lanes_;
    std::optional<history::Review> review_;
    history::ReviewCamera camera_;
    std::array<Pane, 2> scenes_;
    std::array<history::Version, 2> pair_;
    std::array<std::optional<std::size_t>, 2> indices_;
    std::array<std::string, 2> refs_;
    std::map<std::array<history::Snapshot, 2>, std::vector<history::Comment>> comments_;
    std::string message_, note_, file_, trace_;
    bool split_ = false, changes_ = true, schematic_ = false;

    void observe(const GuiDocument&, const GuiSchematicEditor&, bool);
    void select(std::size_t dot);
    void filters();
    void timeline();
    void controls();
    void prepare();
    void canvas();
    void paint(int side, float x, float y);
    template <class F> void attempt(F action) {
        message_.clear();
        try {
            action();
        } catch (const std::exception& e) {
            message_ = e.what();
        }
    }
};
} // namespace kr
