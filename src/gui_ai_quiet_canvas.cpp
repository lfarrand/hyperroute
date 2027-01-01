// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_ai_quiet_canvas.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace kr::gui_ai {
namespace {

bool known(const CanvasIndex& index, const EntityChip& chip) {
    if (!index.board || chip.id.empty() || chip.page) return false;
    const auto& board = *index.board;
    const bool single = chip.second.empty();
    switch (chip.kind) {
    case EntityKind::Component: return single && board.components.contains(chip.id);
    case EntityKind::Net: return single && board.nets.contains(chip.id);
    case EntityKind::DrcMarker: return single && board.findings.contains(chip.id);
    case EntityKind::Pin:
        return !single && board.components.contains(chip.id) && index.pins.contains({chip.id, chip.second});
    case EntityKind::Pair:
        return !single && chip.id != chip.second && board.nets.contains(chip.id) && board.nets.contains(chip.second);
    case EntityKind::Path:
        return !single && chip.id != chip.second && board.components.contains(chip.id) &&
               board.components.contains(chip.second);
    default: return false;
    }
}

} // namespace

std::string EntityChip::label() const {
    switch (kind) {
    case EntityKind::Pin: return "[" + id + "." + second + "]";
    case EntityKind::Pair: return "[" + id + "/" + second + "]";
    case EntityKind::Path: return "[" + id + "->" + second + "]";
    case EntityKind::Datasheet:
        return "[p." + std::to_string(page) + (second.empty() ? "" : " §" + second) + "]";
    default: return "[" + id + "]";
    }
}

bool dispatch_chip(const CanvasIndex& index, const EntityChip& chip,
                   const std::function<void(const CrossProbe&)>& dispatch) {
    const auto it = index.links.find(chip);
    if (!dispatch || it == index.links.end()) return false;
    const auto& [entity, page] = it->second;
    if (!known(index, entity) || page.first.empty() || !page.second ||
        !index.board->files.contains(page.first) || !index.pages.contains(page)) return false;
    if (chip.kind == EntityKind::Datasheet) {
        if (chip.id != page.first || chip.page != page.second) return false;
    } else if (chip != entity) return false;
    dispatch({entity, entity, entity, page});
    return true;
}

bool QuietCanvas::request(CanvasSurface surface, bool user_gesture) {
    if (surface == CanvasSurface::HazardBadge) return true;
    if (!user_gesture) return false;
    if (surface == CanvasSurface::CommandBar) {
        command_bar_ = true;
        popover_.reset();
        source_.reset();
    } else if (surface == CanvasSurface::Drawer) {
        select(drawer_.value_or(DrawerTab::Chat));
    } else return false;
    return true;
}

bool QuietCanvas::key(std::string_view chord) {
    if (chord == "Cmd+K" || chord == "Ctrl+K") return request(CanvasSurface::CommandBar, true);
    if (chord != "Esc" || (!popover_ && !command_bar_ && !drawer_)) return false;
    escape();
    return true;
}

std::vector<EntityChip> QuietCanvas::hazard_badges(const CanvasIndex& index) const {
    std::vector<EntityChip> badges;
    if (!watch_ && index.board) {
        for (const auto& [id, finding] : index.board->findings) {
            if (!id.empty() && finding.focus) badges.push_back({EntityKind::DrcMarker, id});
            if (badges.size() == max_watch_pills) break;
        }
    }
    return badges;
}

AiWatchController& QuietCanvas::start_watch(std::string session, PillMemory memory,
                                           WatchPreferences preferences) {
    if (session.empty()) throw std::invalid_argument("Supply a Watch session ID.");
    return watch_.emplace(std::move(preferences), std::move(memory), std::move(session));
}

std::vector<WatchAdvisory> QuietCanvas::watch_pills(std::uint64_t now_ms) const {
    return watch_ ? watch_->inline_pills(now_ms) : std::vector<WatchAdvisory>{};
}

bool QuietCanvas::click_pill(const WatchAdvisory& pill, PillAction action, std::uint64_t now_ms) {
    // A delayed click must not silence a new hazard at the same reference.
    for (const auto& live : watch_pills(now_ms)) {
        if (live.fingerprint() != pill.fingerprint() ||
            live.geometry_fingerprint != pill.geometry_fingerprint) continue;
        if (action == PillAction::Dismiss) watch_->dismiss(live);
        else watch_->snooze(live, {}, true);
        return true;
    }
    return false;
}

DrawerState& QuietCanvas::select(DrawerTab tab) {
    command_bar_ = false;
    drawer_ = tab;
    return tabs_[tab];
}

bool QuietCanvas::open(const CanvasIndex& index, const EntityChip& chip, CanvasPoint click,
                       CanvasSize viewport, CanvasSize preferred, std::string explanation, bool verified) {
    popover_.reset();
    source_.reset();
    if (!verified || explanation.find_first_not_of(" \r\n\t") == std::string::npos || !known(index, chip) ||
        click.x < 0 || click.y < 0 || click.x >= viewport.width || click.y >= viewport.height ||
        preferred.width <= 0 || preferred.height <= 0) return false;
    CanvasSize size{std::min(preferred.width, viewport.width), std::min(preferred.height, viewport.height)};
    CanvasPoint origin{std::min(click.x, viewport.width - size.width),
                       std::min(click.y, viewport.height - size.height)};
    source_ = index.board;
    popover_ = {chip, click, origin, size, std::move(explanation)};
    command_bar_ = false;
    return true;
}

bool QuietCanvas::activate(const CanvasIndex& index, CanvasAction action,
                           const std::function<bool(CanvasAction, const EntityChip&)>& run) {
    if (!popover_ || source_ != index.board || !known(index, popover_->entity) || !run) return false;
    const auto target = popover_->entity;
    return run(action, target);
}

void QuietCanvas::escape() {
    if (popover_) {
        popover_.reset();
        source_.reset();
    } else if (command_bar_) command_bar_ = false;
    else drawer_.reset();
}

void QuietCanvas::click(CanvasPoint p) {
    if (!popover_) return;
    const auto& [x, y] = popover_->origin;
    if (p.x < x || p.y < y || p.x >= x + popover_->size.width || p.y >= y + popover_->size.height)
        escape();
}

} // namespace kr::gui_ai
