// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include "kr/gui_ghost_review.hpp"
#include "kr/gui_pcb.hpp"
#include "kr/board_search.hpp"
#include "imgui.h"

#include <utility>

namespace kr {
struct GuiSchematicCoach;

class GuiCommandBar {
public:
    enum class Kind { Width, Diameter, MovePart, MoveSymbol, Stroke, Coach };
    struct Choice {
        Kind kind;
        std::size_t index;
        Vec2 value;
        std::string label;
        int score;
    };
    using Choices = std::vector<Choice>;
    static Choices pcb_actions(const GuiPcb&, const BoardSearchHit*, Vec2 cursor, const Box& region = {});
    static Choices sheet_actions(const GuiSchematicEditor&, const GuiSchematicCoach&, Vec2 cursor);
    static bool shortcut();
    bool properties = true;
    bool take_focus() { return std::exchange(focus_, false); }
    bool open() const { return open_; }
    bool radial() const { return radial_; }
    auto index() const { return index_; }
    const auto& choices() const { return choices_; }
    // Call after the canvas button. Return true if publication changed the PCB.
    bool pcb(GuiGhostReview&, GuiPcb&, std::optional<BoardSearchHit>&, ImVec2 origin, GuiThemeId);
    void sheet(GuiGhostReview&, GuiSchematicEditor&, const GuiSchematicCoach&, Vec2 origin, GuiThemeId);
    void close(GuiGhostReview&);

private:
    bool focus_ = false;
    Choices choices_;
    std::size_t index_ = 0;
    std::optional<std::size_t> shown_;
    bool open_ = false, radial_ = false, right_down_ = false;
    ImVec2 anchor_{};
    Box region_;
    std::uint64_t revision_ = 0;
    std::optional<std::size_t> marker_;
    std::string search_;
    std::string base_, error_;
    bool start(GuiGhostReview&);
    bool draw(GuiGhostReview&, GuiThemeId, const std::function<GhostEdit(const Choice&)>&,
              const std::function<void()>& overlay, bool pcb_menu = false);
};
} // namespace kr
