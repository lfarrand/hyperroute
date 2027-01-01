// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_copilot_controller.hpp"
#include "kr/ai_watch_review_pack.hpp"

#include <compare>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace kr::gui_ai {

enum class DrawerTab { Chat, WatchMode, ReviewRoom, Datasheets, Vault };
struct DrawerState {
    std::string draft, filter;
    unsigned scroll = 0;
};

enum class EntityKind { Component, Net, Pin, DrcMarker, Pair, Path, Datasheet };
struct EntityChip {
    EntityKind kind;
    std::string id; // Reference, net, marker or approved document ID. Never a path.
    std::string second{}; // Pin number, second net, destination reference or section.
    unsigned page = 0;
    auto operator<=>(const EntityChip&) const = default;
    std::string label() const;
};

// Construct from the live project index, never from the model's display text.
// A chip with no exact, unambiguous association has no entry in links.
struct CanvasLink {
    EntityChip entity;
    ai_copilot::Page page;
};
struct CanvasIndex {
    ai_copilot::Board board;
    std::set<std::pair<std::string, std::string>> pins;
    std::set<ai_copilot::Page> pages;
    std::map<EntityChip, CanvasLink> links;
};
struct CrossProbe {
    EntityChip schematic, pcb_2d, pcb_3d;
    ai_copilot::Page datasheet;
};
bool dispatch_chip(const CanvasIndex&, const EntityChip&, const std::function<void(const CrossProbe&)>&);

struct CanvasPoint { int x, y; };
struct CanvasSize { int width, height; };
struct InlinePopover {
    EntityChip entity;
    CanvasPoint anchor, origin;
    CanvasSize size;
    std::string explanation;
};
enum class PillAction { Dismiss, Snooze };
enum class CanvasAction { GhostDiff, Undo };
enum class CanvasSurface { HazardBadge, CommandBar, Drawer, FloatingDock, Modal };

class QuietCanvas {
public:
    // Background requests can only produce inline badges. Ctrl+K and tab
    // clicks are explicit user gestures. No floating surface is created.
    bool request(CanvasSurface, bool user_gesture = false);
    bool key(std::string_view chord);
    std::vector<EntityChip> hazard_badges(const CanvasIndex&) const;
    // Use one controller per project. While it is active, pills replace all
    // marker badges. The host saves pill_memory() before it changes projects.
    AiWatchController& start_watch(std::string session, PillMemory memory = {},
                                   WatchPreferences preferences = {});
    std::vector<WatchAdvisory> watch_pills(std::uint64_t now_ms) const;
    bool click_pill(const WatchAdvisory&, PillAction, std::uint64_t now_ms);
    bool command_bar() const { return command_bar_; }
    std::optional<DrawerTab> drawer() const { return drawer_; }
    DrawerState& select(DrawerTab);
    bool open(const CanvasIndex&, const EntityChip&, CanvasPoint click, CanvasSize viewport,
              CanvasSize preferred, std::string explanation, bool verified);
    const std::optional<InlinePopover>& popover() const { return popover_; }
    bool activate(const CanvasIndex&, CanvasAction,
                  const std::function<bool(CanvasAction, const EntityChip&)>&);
    void escape();
    void click(CanvasPoint);

private:
    std::optional<AiWatchController> watch_;
    bool command_bar_ = false;
    std::optional<DrawerTab> drawer_;
    std::map<DrawerTab, DrawerState> tabs_;
    std::optional<InlinePopover> popover_;
    ai_copilot::Board source_;
};

} // namespace kr::gui_ai
