// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_pcb.hpp"
#include "kr/library_repair.hpp"
#include "board_shapes.hpp"

#include <numeric>
#include <set>
#include <stdexcept>

namespace kr {
namespace {

// Compare native records, not offsets. An insertion moves every subsequent offset.
struct Record {
    std::string_view bytes;
    std::string label;
    Box box;
    const KiCadFootprint* part = nullptr;
};
using Records = std::map<std::string, Record>;

Records records(const GuiDesign& design, const KiCadPcb& board) {
    Records result;
    const auto pads = detail::exact_pad_geometry(board);
    auto record = [&](std::size_t index, std::string label) -> Record& {
        const auto& node = board.root.items.at(index);
        auto& row = result[design.object_keys.at(node.byte_start)];
        row.bytes = std::string_view(design.board).substr(node.byte_start, node.byte_end - node.byte_start);
        row.label = std::move(label);
        return row;
    };
    for (const auto& part : board.footprints) {
        auto& row = record(part.top_level_index, "part " + part.reference);
        row.part = &part;
        row.box.add(part.position_um);
        for (const auto& pad : part.pads) row.box.add(pads.at(&pad).bbox);
    }
    auto track = [](const KiCadSegment& s) {
        return Shape::capsule(s.start_um, s.end_um, s.width_um * .5).bbox();
    };
    for (const auto& s : board.segments)
        record(s.top_level_index, "track on " + s.layer).box = track(s);
    for (const auto& arc : board.arcs) {
        auto& row = record(arc.top_level_index, "arc on " + arc.layer);
        for (const auto& chord : arc.chords()) row.box.add(track(chord));
    }
    for (const auto& via : board.vias)
        record(via.top_level_index, "via").box = Shape::circle(via.position_um, via.size_um * .5).bbox();
    for (const auto& zone : board.zones) {
        auto& row = record(zone.top_level_index, "zone " + zone.name);
        for (auto point : zone.outline_um) row.box.add(point);
    }
    for (const auto& property : board.properties)
        record(property.top_level_index, "board property " + property.key);
    for (std::size_t i = 1; i < board.root.size(); ++i) {
        const auto& node = board.root.items[i];
        if (!node.head().starts_with("gr_")) continue;
        auto& row = record(i, "board drawing");
        KiCadPcb drawing;
        drawing.root.items.push_back(node);
        for (const auto& segment : detail::read_edge_cuts(drawing).segments) row.box.add(segment.bbox);
    }
    return result;
}

std::string describe(const Record& row, const Record& next) {
    if (row.part && next.part) {
        const auto& a = *row.part;
        const auto& b = *next.part;
        if (a.position_um.x != b.position_um.x || a.position_um.y != b.position_um.y)
            return "Move " + a.reference;
        if (a.rotation_deg != b.rotation_deg) return "Rotate " + a.reference;
        if (a.value != b.value) return "Change " + a.reference + " value from " + a.value + " to " + b.value;
    }
    return "Edit " + row.label;
}

// A schematic symbol has no board coordinates. Use its placed counterpart when available.
std::set<std::string> changed_parts(const RepairFiles& before, const RepairFiles& after) {
    std::set<std::string> references;
    for (const auto& [name, bytes] : before) {
        const auto& updated = after.at(name);
        if (bytes == updated || !name.ends_with(".kicad_sch")) continue;
        const auto sheet = parse_kicad_sexpr(bytes);
        const auto repaired = parse_kicad_sexpr(updated);
        const auto symbols = repaired.find_all("symbol");
        std::size_t index = 0;
        for (const auto* symbol : sheet.find_all("symbol")) {
            const auto* next = symbols.at(index++);
            if (std::string_view(bytes).substr(symbol->byte_start, symbol->byte_end - symbol->byte_start) ==
                std::string_view(updated).substr(next->byte_start, next->byte_end - next->byte_start)) continue;
            for (const auto* property : symbol->find_all("property"))
                if (property->atom_at(1) == "Reference") references.insert(property->atom_at(2));
        }
    }
    return references;
}

GuiHistoryAction difference(const GuiDesign& before, const GuiDesign& after,
                         const std::set<std::string>& repaired) {
    const auto old_board = read_kicad_pcb(before.board, UnknownBoardToken::Preserve);
    const auto new_board = read_kicad_pcb(after.board, UnknownBoardToken::Preserve);
    const auto old = records(before, old_board);
    const auto next = records(after, new_board);
    GuiHistoryAction change;
    Box whole;
    std::size_t count = 0;
    auto include = [&](std::string label, Box box) {
        if (!count++) change.label = std::move(label);
        change.affected.add(box);
    };
    for (const auto& [key, row] : old) {
        whole.add(row.box);
        if (row.part && repaired.contains(row.part->reference)) change.affected.add(row.box);
        const auto it = next.find(key);
        if (it == next.end()) include("Remove " + row.label, row.box);
        else if (row.bytes != it->second.bytes) {
            include(describe(row, it->second), row.box);
            change.affected.add(it->second.box);
        }
    }
    for (const auto& [key, row] : next) {
        whole.add(row.box);
        if (!old.contains(key)) include("Add " + row.label, row.box);
    }
    if (before.project != after.project) include("Edit project settings", whole);
    if (before.rules != after.rules) include("Edit design rules", whole);
    if (!count) change.label = "Edit board settings";
    if (count > 1) change.label += " and " + std::to_string(count - 1) + " more";
    if (change.affected.empty()) change.affected = whole;
    return change;
}

}  // namespace

void GuiDocument::commit(Entry entry, std::shared_ptr<const LibraryRepair> repair) {
    const auto parts = repair ? changed_parts(repair->before_, repair->after_) : std::set<std::string>{};
    GuiHistoryAction edit;
    if (history_[cursor_].design == entry.design && !repair) {
        edit.label = "Edit tool settings";
    } else {
        edit = difference(*history_[cursor_].design, *entry.design, parts);
    }
    ActionRecord action{std::move(edit), std::move(repair)};
    // Finish allocations before publication. A refusal must also preserve the redo tail.
    if (history_.capacity() < cursor_ + 2) history_.reserve((cursor_ + 1) * 2);
    if (actions_.capacity() < cursor_ + 1) actions_.reserve((cursor_ + 1) * 2);
    if (action.repair) {
        action.edit.label = "Repair " + std::to_string(action.repair->count()) + " library bindings";
        action.repair->publish(path_, true);
        saved_ = entry.design;
    }
    history_.resize(cursor_ + 1);
    actions_.resize(cursor_);
    if (!entry.keeps_indices) selection_.clear();
    history_.push_back(std::move(entry));
    actions_.push_back(std::move(action));
    cancel();
    build_ = {};
    action_ = Action::Edit;
    ++cursor_;
    ++revision_;
}

void GuiDocument::replay(bool forward) {
    const auto next = forward ? cursor_ + 1 : cursor_ - 1;
    const auto& action = actions_[forward ? cursor_ : next];
    if (action.repair) {
        check_source();
        if (dirty()) throw std::logic_error("Save the board before changing library bindings.");
        action.repair->publish(path_, forward);
        saved_ = history_[next].design;
    }
    cancel();
    build_ = {};
    action_ = forward ? Action::Redo : Action::Undo;
    if (!forward && !history_[cursor_].keeps_indices) selection_.clear();
    cursor_ = next;
    if (forward && !history_[cursor_].keeps_indices) selection_.clear();
    redone_ = forward;
    announced_revision_ = ++revision_;
}

bool GuiDocument::can_restore() const {
    return can_undo() && actions_[cursor_ - 1].repair && !dirty() && !preview_;
}

void GuiDocument::restore() {
    if (!can_restore()) throw std::logic_error("No library repair to restore.");
    undo();
}

std::optional<UndoToast> GuiDocument::history_toast(Box viewport, double padding) const {
    if (!revision_ || announced_revision_ != revision_) return {};
    return actions_[redone_ ? cursor_ - 1 : cursor_].edit.toast(redone_, viewport, padding);
}

Box GuiCamera::viewport() const {
    Box box;
    box.add(world({}));
    box.add(world({size.x, 0}));
    box.add(world({0, size.y}));
    box.add(world(size));
    return box;
}

void GuiPcb::show_history(Box target) {
    if (target.empty() || camera_.size.x <= 0 || camera_.size.y <= 0) return;
    camera_.center = {std::midpoint(target.x0, target.x1), std::midpoint(target.y0, target.y1)};
    camera_.scale = std::min({4., camera_.size.x / (target.x1 - target.x0),
                                  camera_.size.y / (target.y1 - target.y0)});
    fit_ = false;
}

}  // namespace kr
