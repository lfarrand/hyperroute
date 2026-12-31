// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/kicad_pcb.hpp"
#include "kr/placer.hpp"
#include "kr/region_infer.hpp"

#include <atomic>
#include <cstddef>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kr {

enum class FastPlacePreset { InteractiveFast, Balanced, HighQuality };

struct FastPlacementMetrics {
    std::size_t total_parts = 0, locked_key_parts = 0, placed_unlocked_parts = 0;
    int courtyard_overlaps_before = 0, courtyard_overlaps = 0;
    double hpwl_before_mm = 0, hpwl_after_mm = 0;
    double hpwl_delta_pct = 0;  // Signed change in weighted HPWL. Zero for a zero baseline.
    std::size_t distance_targets_met = 0, distance_targets_missed = 0;
    std::size_t distance_targets_missed_before = 0;
    // Visible reference reservations colliding on the same face. A bare
    // PlacerBoard has no legend geometry, so the measurement is unavailable.
    bool silkscreen_measured = false;
    std::size_t silkscreen_overlaps_before = 0, silkscreen_overlaps_after = 0;
    double solver_ms = 0;  // Display only. Never part of a placement decision.
    std::string to_json() const;
};

// Compare identities and exact poses in board order, independent of timings.
bool same_fast_placement(const PlacerBoard& a, const PlacerBoard& b);

class GuiFastPlacementController {
public:
    // Supply pad-distance targets on a bare board. Native boards infer them
    // from the supply pins and capacitor values at load time.
    void load(PlacerBoard board, DecouplingPlan targets = {});
    void load(KiCadPcb pcb);

    // A selector is a unique reference, UUID or resolved identity key.
    // Original board locks always win. Editing pins cancels a pending preview.
    const std::vector<std::string>& suggested_pins() const { return suggestions_; }
    const PlacerIdentityTable& identities() const { return ids_; }
    bool pin(std::string_view ref);
    bool unpin(std::string_view ref);
    std::size_t pin_selected(const std::vector<std::string>& refs);
    void unpin_all();

    bool preview(FastPlacePreset preset = FastPlacePreset::InteractiveFast, bool place_silk = false,
                 std::function<bool()> cancel_requested = {});
    enum class CopperAction { Keep, RipUpAffectedNets };
    std::size_t affected_nets() const { return preview_ ? preview_->affected_nets : 0; }
    bool apply(CopperAction action = CopperAction::Keep);
    bool undo();  // Cancel a preview, otherwise restore the previous applied snapshot.
    void revert_to_original();
    bool has_preview() const { return preview_.has_value(); }
    bool can_undo() const { return has_preview() || previous_.has_value(); }
    const std::string& error() const { return error_; }

    const PlacerBoard& original() const { return original_.board; }
    const PlacerBoard& applied() const { return current_.board; }
    const PlacerBoard& board() const { return visible().board; }
    const FastPlacementMetrics& metrics() const { return visible().metrics; }
    bool has_kicad_pcb() const { return current_.pcb != nullptr; }
    // The applied native snapshot only. Pending poses never leak to the router.
    // Throws std::logic_error when loaded from a bare PlacerBoard.
    const KiCadPcb& apply_to_kicad_pcb() const;

private:
    struct Snapshot {
        PlacerBoard board;
        FloorplanSpec plan;
        FastPlacementMetrics metrics;
        std::shared_ptr<const KiCadPcb> pcb;
        std::size_t affected_nets = 0;
    };
    Snapshot original_, current_;
    std::optional<Snapshot> previous_, preview_;
    PlacerIdentityTable ids_;
    std::vector<std::string> suggestions_;
    std::optional<DecouplingFacts> facts_;
    std::string error_;

    const Snapshot& visible() const { return preview_ ? *preview_ : current_; }
    void initialize();
    void refresh();
    bool set_pin(std::string_view ref, bool locked);
};

#ifdef KR_HAS_IMGUI
struct FastPlacementPanelState {
    FastPlacePreset preset = FastPlacePreset::InteractiveFast;
    bool place_silk = false;
    void start(const GuiFastPlacementController& controller);
    void poll(GuiFastPlacementController& controller);
    void cancel();
    bool busy() const { return pending.valid(); }
    bool discard = false;
    std::string error;
private:
    std::shared_ptr<std::atomic<bool>> stop;
    std::future<GuiFastPlacementController> pending;
};

// Draw inside the host's window. Returns true when the applied layout changes.
bool draw_fast_placement_panel(GuiFastPlacementController& controller, FastPlacementPanelState& state,
                               const std::vector<std::string>& selection = {});
#endif

}  // namespace kr
