// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/design_time_machine.hpp"

namespace kr::history {

// One camera maps the same point to the same pixel in each pane.
class ReviewCamera {
public:
    void fit(Box region);
    void resize(inspect::Pixel size);
    void navigate(inspect::Pixel mouse, inspect::Pixel drag, double wheel);
    inspect::Viewport viewport() const;
    Box region() const { return region_; }

private:
    Box region_{};
    Point center_{};
    inspect::Pixel size_{1, 1};
    double scale_ = 1;
};

struct Lanes {
    std::array<std::vector<std::size_t>, 3> dots;
    std::vector<Card> cards;
};

// The log includes both editor stacks. Only explicit project transactions write files.
class VisualTimeMachine : public Timeline {
public:
    VisualTimeMachine(std::filesystem::path board, Project current);
    void observe(Project, Event, Attribution = {});
    void observe(const GuiBuild&);
    // A trace is the JSON output of tools/git_history_trace.py.
    void load_git(std::string_view trace = {});
    Version resolve(const std::string& ref) const;
    Lanes lanes(Filter) const;
    bool can_undo() const { return !undo_.empty(); }
    bool can_redo() const { return !redo_.empty(); }
    void publish(Event, inspect::ProjectLock&);
    const auto& board() const { return board_; }

private:
    std::filesystem::path board_;
    LocalGit repository() const;
    std::vector<Snapshot> undo_, redo_;
    std::size_t prefix_ = 0;
};

Box extent(const Review&);
void export_review(const Review&, const std::filesystem::path&);
} // namespace kr::history
