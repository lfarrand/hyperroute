// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/gui_fast_placement_panel.hpp"

#include "kr/decoupling_placement.hpp"
#include "kr/place_route_loop.hpp"
#include "kr/silk_refdes_placer.hpp"

#include <algorithm>
#include <chrono>
#include <iomanip>
#include <limits>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

#ifdef KR_HAS_IMGUI
#include "imgui.h"
#endif

namespace kr {
namespace {

bool same_pose(const PlacerPart& a, const PlacerPart& b) {
    return a.ref == b.ref && a.uuid == b.uuid && a.source_order == b.source_order &&
           a.pos_um.x == b.pos_um.x && a.pos_um.y == b.pos_um.y &&
           a.angle_deg == b.angle_deg && a.side == b.side;
}

// Work on the preview copy. Keep unrelated copper and refuse to remove locked items.
std::size_t rip_up_moved_nets(const KiCadPcb& before, KiCadPcb& after) {
    if (after.segments.empty() && after.arcs.empty() && after.vias.empty()) return 0;
    if (before.footprints.size() != after.footprints.size()) throw std::runtime_error("Footprint count changed");
    std::set<std::string> moved;
    for (std::size_t i = 0; i < after.footprints.size(); ++i) {
        const auto& a = before.footprints[i];
        const auto& b = after.footprints[i];
        if (a.position_um.x == b.position_um.x && a.position_um.y == b.position_um.y &&
            a.rotation_deg == b.rotation_deg && a.layer == b.layer) continue;
        for (const auto& pad : b.pads)
            if (!pad.net_name.empty()) moved.insert(pad.net_name);
    }
    KiCadEditSet edits;
    std::set<std::string> affected;
    const auto collect = [&](const auto& items) {
        for (const auto& item : items) {
            if (!moved.contains(item.net_name)) continue;
            if (item.locked) throw std::runtime_error("Cannot remove locked copper on " + item.net_name);
            edits.remove_top_level_indices.push_back(item.top_level_index);
            affected.insert(item.net_name);
        }
    };
    collect(after.segments);
    collect(after.arcs);
    collect(after.vias);
    if (!affected.empty())
        after = read_kicad_pcb(after.write_with_edits(edits), UnknownBoardToken::Preserve);
    return affected.size();
}

PlacerOptions options_for(FastPlacePreset preset) {
    PlacerOptions options;
    options.fast_legalize = true;
    if (preset == FastPlacePreset::InteractiveFast) {
        options.max_global_iters = 12;
        options.max_swap_passes = 0;
        options.placement_grid_um = 1500;
    } else if (preset == FastPlacePreset::Balanced) {
        options.max_global_iters = 48;
        options.max_swap_passes = 2;
        options.placement_grid_um = 500;
    }
    return options;
}

bool key_part(const PlacerBoard& board, const PlacerPart& part) {
    // An off-board candidate needs placement before it can be a useful pin.
    if (!is_part_on_board(board, part)) return false;
    auto name = part.footprint + " " + part.value;
    for (auto& ch : name) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    const auto prefix = part.ref.substr(0, part.ref.find_first_of("0123456789"));
    if (prefix == "J" || prefix == "P" || prefix == "H" || prefix == "MH" ||
        name.find("connector") != std::string::npos || name.find("socket") != std::string::npos ||
        name.find("mountinghole") != std::string::npos || name.find("mounting hole") != std::string::npos ||
        name.find("terminalblock") != std::string::npos || part.allow_body_overhang) return true;

    const auto box = placer_part_courtyard_world(part);
    if ((prefix == "U" || prefix == "IC") &&
        (part.pins.size() >= 16 || (box.x1 - box.x0) * (box.y1 - box.y0) >= 64e6)) return true;

    // Measure from the courtyard, including on boards with oblique edges.
    const Shape body = Shape::rect(box.x0, box.y0, box.x1, box.y1);
    auto last = board.outline_um.back();
    for (const auto& point : board.outline_um) {
        if (dist_shape_shape(body, Shape::capsule(last, point, 0)) <= 1000) return true;
        last = point;
    }
    return false;
}

// Count same-face reference pairs inside the silk clearance, plus one conflict
// per reference hitting fixed silk artwork. Font, edge and mask issues are
// separate checks and do not inflate this metric.
std::size_t silk_conflicts(KiCadPcb& pcb, bool place = false) {
    SilkRefdesOptions audit;
    // Pinning a component fixes its pose. Text remains independently editable
    // in the opt-in pass. Native locks are enforced by the reference placer.
    if (!place) {
        for (const auto& fp : pcb.footprints) audit.manual_overrides.insert(fp.reference);
    }
    auto labels = SilkRefdesPlacer::apply(pcb, audit);
    std::erase_if(labels, [](const auto& label) { return !label.demoted_to_fab_reason.empty(); });
    std::size_t count = 0;
    for (auto i = labels.begin(); i != labels.end(); ++i) {
        if (std::any_of(i->manual_violations.begin(), i->manual_violations.end(),
                        [](const auto& v) { return v == "silk text" || v == "silk graphic"; })) ++count;
        for (auto j = labels.begin(); j != i; ++j) {
            if (i->layer.front() != j->layer.front()) continue;
            const auto& a = i->bounds_um;
            const auto& b = j->bounds_um;
            const double dx = std::max({0.0, a.x0 - b.x1, b.x0 - a.x1});
            const double dy = std::max({0.0, a.y0 - b.y1, b.y0 - a.y1});
            const double gap = audit.silk_clearance_mm * 1000 + kZeroGap;
            if (dx * dx + dy * dy <= gap * gap) ++count;
        }
    }
    return count;
}

// A rule may waive a violation between two fixed components. The physical
// overlap still counts in this panel and prevents applying a preview.
int physical_overlaps(const PlacerBoard& board, const PlacerLegalityReport& report) {
    if (!board.rules) return report.courtyard_overlap_count;
    auto geometry = board;
    geometry.rules.reset();
    return verify_placement_legality(geometry).courtyard_overlap_count;
}

void measure(const PlacerBoard& board, const FloorplanSpec& plan, FastPlacementMetrics& m) {
    m.total_parts = board.parts.size();
    for (const auto& part : board.parts) {
        if (part.locked) ++m.locked_key_parts;
        else if (is_part_on_board(board, part)) ++m.placed_unlocked_parts;
    }
    m.hpwl_after_mm = compute_weighted_hpwl(board) / 1000;
    if (!plan.decoupling.rules.empty()) {
        const auto report = evaluate_decoupling(board, plan, {}, {}, &board);
        for (const auto* rows : {&report.capacitors, &report.critical_parts}) {
            for (const auto& row : *rows) {
                if (row.met) ++m.distance_targets_met;
            }
        }
        m.distance_targets_missed = plan.decoupling.rules.size() - m.distance_targets_met;
    }
}

}  // namespace

bool same_fast_placement(const PlacerBoard& a, const PlacerBoard& b) {
    return std::equal(a.parts.begin(), a.parts.end(), b.parts.begin(), b.parts.end(), same_pose);
}

std::string FastPlacementMetrics::to_json() const {
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(std::numeric_limits<double>::max_digits10)
       << "{\"total_parts\":" << total_parts << ",\"locked_key_parts\":" << locked_key_parts
       << ",\"placed_unlocked_parts\":" << placed_unlocked_parts
       << ",\"courtyard_overlaps_before\":" << courtyard_overlaps_before
       << ",\"courtyard_overlaps\":" << courtyard_overlaps
       << ",\"hpwl_before_mm\":" << hpwl_before_mm << ",\"hpwl_after_mm\":" << hpwl_after_mm
       << ",\"hpwl_delta_pct\":" << hpwl_delta_pct
       << ",\"distance_targets_met\":" << distance_targets_met
       << ",\"distance_targets_missed\":" << distance_targets_missed
       << ",\"distance_targets_missed_before\":" << distance_targets_missed_before
       << ",\"silkscreen_measured\":" << std::boolalpha << silkscreen_measured
       << ",\"silkscreen_overlaps_before\":" << silkscreen_overlaps_before
       << ",\"silkscreen_overlaps_after\":" << silkscreen_overlaps_after
       << ",\"solver_ms\":" << solver_ms << '}';
    return os.str();
}

void GuiFastPlacementController::load(PlacerBoard board, DecouplingPlan targets) {
    *this = {};
    current_.board = std::move(board);
    current_.plan.decoupling = std::move(targets);
    initialize();
}

void GuiFastPlacementController::load(KiCadPcb pcb) {
    auto board = build_placer_board_from_placement(extract_placement_board(pcb), pcb);
    auto facts = discover_functional_regions(build_infer_board_from_kicad_pcb(pcb)).decoupling_facts;
    *this = {};
    current_.board = std::move(board);
    facts_ = std::move(facts);
    if (current_.board.has_valid_outline()) {
        try {
            current_.metrics.silkscreen_overlaps_after = silk_conflicts(pcb);
            current_.metrics.silkscreen_measured = true;
        } catch (const std::invalid_argument&) {
            // Unsupported artwork is reported as unavailable. A requested
            // silk pass must still succeed before a preview can be applied.
        }
    }
    current_.pcb = std::make_shared<KiCadPcb>(std::move(pcb));
    initialize();
}

void GuiFastPlacementController::initialize() {
    const auto& b = current_.board;
    ids_ = resolve_placer_identities(b);
    refresh();
    if (error_.empty()) {
        for (std::size_t i = 0; i < b.parts.size(); ++i) {
            const auto& p = b.parts[i];
            if (p.locked || !key_part(b, p)) continue;
            suggestions_.push_back(ids_.parts[i].shared_or_empty_ref ? ids_.parts[i].key : p.ref);
        }
        std::sort(suggestions_.begin(), suggestions_.end());
    }
    original_ = current_;
}

void GuiFastPlacementController::refresh() {
    preview_.reset();
    error_.clear();
    const auto& b = current_.board;
    if (!validate_placer_board(b, {}, &error_)) return;
    if (facts_) current_.plan.decoupling = assign_decoupling_capacitors(b, *facts_, {}, {}, 0);
    FastPlacementMetrics m;
    measure(b, current_.plan, m);
    m.hpwl_before_mm = m.hpwl_after_mm;
    m.courtyard_overlaps_before = m.courtyard_overlaps =
        physical_overlaps(b, verify_placement_legality(b, current_.plan));
    m.distance_targets_missed_before = m.distance_targets_missed;
    m.silkscreen_measured = current_.metrics.silkscreen_measured;
    m.silkscreen_overlaps_before = m.silkscreen_overlaps_after = current_.metrics.silkscreen_overlaps_after;
    current_.metrics = m;
}

bool GuiFastPlacementController::set_pin(std::string_view ref, bool locked) {
    const auto match = resolve_part_selector(ids_, ref);
    if (match.kind != PartMatchKind::Unique || original_.board.parts[match.index].locked) return false;
    auto& part = current_.board.parts[match.index];
    return std::exchange(part.locked, locked) != locked;
}

bool GuiFastPlacementController::pin(std::string_view ref) {
    if (!set_pin(ref, true)) return false;
    refresh();
    return true;
}

bool GuiFastPlacementController::unpin(std::string_view ref) {
    if (!set_pin(ref, false)) return false;
    refresh();
    return true;
}

std::size_t GuiFastPlacementController::pin_selected(const std::vector<std::string>& refs) {
    std::size_t changed = 0;
    for (const auto& ref : refs) {
        if (set_pin(ref, true)) ++changed;
    }
    if (changed) refresh();
    return changed;
}

void GuiFastPlacementController::unpin_all() {
    for (std::size_t i = 0; i < current_.board.parts.size(); ++i)
        current_.board.parts[i].locked = original_.board.parts[i].locked;
    refresh();
}

bool GuiFastPlacementController::preview(FastPlacePreset preset, bool place_silk,
                                         std::function<bool()> cancel_requested) {
    const auto start = std::chrono::steady_clock::now();
    preview_.reset();
    error_.clear();
    const auto& before = current_.board;
    auto options = options_for(preset);
    options.cancel_requested = std::move(cancel_requested);
    if (options.cancelled()) return false;
    Snapshot next;
    next.board = before;
    next.plan = current_.plan;
    auto& b = next.board;
    if (!run_global_placement(b, current_.plan, options, nullptr, &error_)) return false;
    std::vector<std::string> unplaced;
    const bool legal = legalize_placement(b, current_.plan, options, before, &unplaced, nullptr, &error_);
    if (options.cancelled()) return false;
    if (!legal || !unplaced.empty()) {
        if (error_.empty()) error_ = "Some parts have no legal position";
        return false;
    }
    if (options.max_swap_passes) refine_placement(b, current_.plan, options);
    if (options.cancelled()) return false;

    auto& m = next.metrics;
    const auto check = [&] {
        for (std::size_t i = 0; i < before.parts.size(); ++i) {
            if (before.parts[i].locked && !same_pose(before.parts[i], b.parts.at(i))) {
                error_ = "Locked pose changed for " + before.parts[i].ref;
                return false;
            }
        }
        const auto report = verify_placement_legality(b, current_.plan, options, &before);
        m.courtyard_overlaps = physical_overlaps(b, report);
        if (!report.ok) error_ = report.violations.front().detail;
        else if (m.courtyard_overlaps) error_ = "Fixed courtyards overlap";
        return report.ok && m.courtyard_overlaps == 0;
    };
    if (!check()) return false;

    const auto& base = current_.metrics;
    if (current_.pcb) {
        try {
            const auto moves = extract_placement_moves(extract_placement_board(*current_.pcb), b);
            const auto write = apply_placement_moves_to_pcb_text(current_.pcb->raw_text, moves);
            if (!write.ok) {
                error_ = write.errors.front();
                return false;
            }
            auto pcb = read_kicad_pcb(write.pcb_text, UnknownBoardToken::Preserve);
            next.affected_nets = rip_up_moved_nets(*current_.pcb, pcb);
            if (place_silk || base.silkscreen_measured) {
                m.silkscreen_measured = base.silkscreen_measured;
                m.silkscreen_overlaps_before = base.silkscreen_overlaps_after;
                m.silkscreen_overlaps_after = silk_conflicts(pcb, place_silk);
            }
            // Check the actual serialized geometry, including coordinate rounding.
            const auto placement = extract_placement_board(pcb);
            const auto native = check_placement_legality(placement);
            if (const auto* issue = native.first_error()) {
                error_ = issue->detail;
                return false;
            }
            b = build_placer_board_from_placement(placement, pcb);
            if (b.parts.size() != before.parts.size()) throw std::runtime_error("Footprint count changed");
            for (std::size_t i = 0; i < b.parts.size(); ++i) b.parts[i].locked = before.parts[i].locked;
            if (!check()) return false;
            next.pcb = std::make_shared<KiCadPcb>(std::move(pcb));
        } catch (const std::exception& ex) {
            error_ = ex.what();
            return false;
        }
    }

    measure(b, current_.plan, m);
    m.courtyard_overlaps_before = base.courtyard_overlaps;
    m.distance_targets_missed_before = base.distance_targets_missed;
    m.hpwl_before_mm = base.hpwl_after_mm;
    if (m.hpwl_before_mm > 0)
        m.hpwl_delta_pct = 100 * (m.hpwl_after_mm - m.hpwl_before_mm) / m.hpwl_before_mm;
    m.solver_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    if (options.cancelled()) return false;
    preview_ = std::move(next);
    return true;
}

bool GuiFastPlacementController::apply(CopperAction action) {
    if (!preview_ || (affected_nets() && action != CopperAction::RipUpAffectedNets)) return false;
    previous_ = std::move(current_);
    current_ = std::move(*preview_);
    preview_.reset();
    return true;
}

bool GuiFastPlacementController::undo() {
    if (!can_undo()) return false;
    error_.clear();
    if (preview_) {
        preview_.reset();
    } else {
        current_ = std::move(*previous_);
        previous_.reset();
    }
    return true;
}

void GuiFastPlacementController::revert_to_original() {
    preview_.reset();
    previous_.reset();
    current_ = original_;
    error_.clear();
}

const KiCadPcb& GuiFastPlacementController::apply_to_kicad_pcb() const {
    if (!current_.pcb) throw std::logic_error("No native board loaded");
    return *current_.pcb;
}

#ifdef KR_HAS_IMGUI
void FastPlacementPanelState::start(const GuiFastPlacementController& controller) {
    if (busy()) return;
    error.clear();
    discard = false;
    try {
        stop = std::make_shared<std::atomic<bool>>(false);
        pending = std::async(std::launch::async, [copy = controller, mode = preset, silk = place_silk,
                                                  flag = stop]() mutable {
            copy.preview(mode, silk, [flag] { return flag->load(); });
            return std::move(copy);
        });
    } catch (const std::exception& e) {
        error = e.what();
    }
}

void FastPlacementPanelState::cancel() {
    discard = true;
    if (stop) stop->store(true);
}

void FastPlacementPanelState::poll(GuiFastPlacementController& controller) {
    if (!busy() || pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    try {
        auto result = pending.get();
        if (!discard) controller = std::move(result);
    } catch (const std::exception& e) {
        if (!discard) error = e.what();
    }
}

bool draw_fast_placement_panel(GuiFastPlacementController& c, FastPlacementPanelState& state,
                               const std::vector<std::string>& selection) {
    bool changed = false;
    ImGui::PushID(&c);
    state.poll(c);
    if (state.busy()) {
        if (state.discard) ImGui::TextWrapped("Stopping the solver...");
        else {
            if (ImGui::Button("Cancel preview")) state.cancel();
            ImGui::SameLine();
            ImGui::TextWrapped("Calculating placement...");
        }
    }
    ImGui::BeginDisabled(state.busy());
    ImGui::TextUnformatted("Pin key parts & auto-place rest");
    ImGui::BeginDisabled(selection.empty());
    if (ImGui::Button("Pin selected")) c.pin_selected(selection);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Pin suggested")) c.pin_selected(c.suggested_pins());
    ImGui::SameLine();
    if (ImGui::Button("Unpin all")) c.unpin_all();
    if (ImGui::BeginChild("Parts", ImVec2(0, ImGui::GetTextLineHeightWithSpacing() * 7))) {
        for (std::size_t i = 0; i < c.applied().parts.size(); ++i) {
            const auto& id = c.identities().parts[i];
            const auto& part = c.applied().parts[i];
            const auto& selector = id.shared_or_empty_ref ? id.key : part.ref;
            bool pinned = part.locked;
            ImGui::PushID(static_cast<int>(i));
            ImGui::BeginDisabled(c.original().parts[i].locked);
            if (ImGui::Checkbox(id.display.c_str(), &pinned)) {
                if (pinned) c.pin(id.key);
                else c.unpin(id.key);
            }
            ImGui::EndDisabled();
            if (std::binary_search(c.suggested_pins().begin(), c.suggested_pins().end(), selector)) {
                ImGui::SameLine();
                ImGui::TextDisabled("suggested");
            }
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    int preset = static_cast<int>(state.preset);
    if (ImGui::Combo("Preset", &preset, "Interactive fast\0Balanced\0High quality\0")) {
        state.preset = static_cast<FastPlacePreset>(preset);
        if (c.has_preview()) c.undo();
    }
    ImGui::BeginDisabled(!c.has_kicad_pcb());
    if (ImGui::Checkbox("Place silk references", &state.place_silk) && c.has_preview()) c.undo();
    ImGui::EndDisabled();
    if (ImGui::Button("Preview")) state.start(c);
    ImGui::SameLine();
    ImGui::BeginDisabled(!c.has_preview());
    if (c.affected_nets()) {
        if (ImGui::Button("Apply and rip up affected nets"))
            changed = c.apply(GuiFastPlacementController::CopperAction::RipUpAffectedNets);
    } else if (ImGui::Button("Apply")) changed = c.apply();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(!c.can_undo());
    if (ImGui::Button("Undo")) {
        changed = !c.has_preview();
        c.undo();
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Revert to original")) {
        c.revert_to_original();
        changed = true;
    }
    ImGui::EndDisabled();
    if (c.affected_nets())
        ImGui::TextWrapped("Affected nets: %zu. This action removes all tracks and vias on these nets. "
                           "Route these nets again.", c.affected_nets());
    if (!state.error.empty()) ImGui::TextWrapped("%s", state.error.c_str());
    if (!c.error().empty()) ImGui::TextWrapped("%s", c.error().c_str());
    const auto& m = c.metrics();
    ImGui::Separator();
    ImGui::Text("%s   %.2f ms", c.has_preview() ? "Preview" : "Current", m.solver_ms);
    ImGui::Text("%zu parts   %zu pinned   %zu placed unlocked",
                m.total_parts, m.locked_key_parts, m.placed_unlocked_parts);
    ImGui::Text("Courtyard overlaps   %d -> %d", m.courtyard_overlaps_before, m.courtyard_overlaps);
    ImGui::Text("HPWL   %.2f -> %.2f mm (%+.1f%%)", m.hpwl_before_mm, m.hpwl_after_mm, m.hpwl_delta_pct);
    ImGui::Text("Missed distances   %zu -> %zu   (%zu met)", m.distance_targets_missed_before,
                m.distance_targets_missed, m.distance_targets_met);
    if (m.silkscreen_measured)
        ImGui::Text("Silk conflicts   %zu -> %zu", m.silkscreen_overlaps_before, m.silkscreen_overlaps_after);
    else ImGui::TextDisabled("Silk geometry unavailable");
    ImGui::PopID();
    return changed;
}
#endif

}  // namespace kr
