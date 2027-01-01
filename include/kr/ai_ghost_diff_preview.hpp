// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/ai_provenance_ledger.hpp"
#include "kr/verification_scorecard.hpp"
#include "kr/enclosure_code_mode.hpp"

#include <array>
#include <compare>
#include <functional>
#include <memory>
#include <optional>
#include <utility>

namespace kr {
namespace cost_cliff { struct Config; }

// The editor owns these exact file bytes. No writer, serializer or model runs on live.
struct GhostDesign {
    std::string pcb, schematic, enclosure;
    std::string sha256() const;
    bool operator==(const GhostDesign&) const = default;
};

enum class GhostDomain { Placement, Copper, Schematic, Enclosure };
struct GhostEdit {
    GhostDomain domain;
    std::string base_sha256, replacement; // One privately prepared native document.
};

// Trusted project data only. Supply every constrained pair, including nonstandard
// names. Native pair declarations and discovered pairs cannot be left out.
struct GhostPath {
    std::string positive, negative;
    double width_um = 0, gap_um = 0, tolerance_um = 0;
    double impedance_ohm = 0, tolerance_ohm = 0, max_skew_ps = 0, max_reflection = 0;
};
struct GhostModels {
    std::string design_sha256, spice_deck;
    std::map<std::string, double> watts; // Footprint reference -> applied heat.
    std::optional<double> peak_amps{}; // Required for cost review.
};
class NetStackupPreview;
struct GhostProject {
    std::string project_json, custom_rules;
    std::vector<GhostPath> paths;
    double max_parallel_mm = 0, parallel_gap_mm = 0, max_coupling = 0;
    std::string probe;
    double min_voltage = 0, max_voltage = 0, thermal_cell_um = 0;
    // Regenerate solver inputs from each private revision. No pass/fail callbacks.
    std::function<GhostModels(const GhostDesign&)> models;
    EnclosureCodeOptions enclosure{};
    // Set only for a cost review. Accept repeats the audit with current inputs.
    std::shared_ptr<const cost_cliff::Config> cost{};
    std::shared_ptr<const NetStackupPreview> net_preview{};
};

enum class GhostKind { Component, Courtyard, Ratline, Segment, Via, Symbol, Wire, Label, Bounds, Surface };
struct GhostPrimitive {
    GhostKind kind;
    std::string object, layer;
    // Native XY, Z up. Bounds and bodies use opposite corners, surfaces
    // are changed triangles (including cutout walls). Via width is drill.
    std::vector<std::array<double, 3>> points_mm;
    double width_mm = 0, radius_mm = 0, start_rad = 0, end_rad = 0;
    auto operator<=>(const GhostPrimitive&) const = default;
};
struct GhostGeometry {
    std::vector<GhostPrimitive> before, after;
};
struct GhostPalette {
    using RGBA = std::array<unsigned char, 4>;
    RGBA before, after, blocked;
};
constexpr GhostPalette ghost_palette(bool dark) {
    return dark ? GhostPalette{{255, 185, 94, 204}, {80, 244, 255, 204}, {255, 118, 160, 224}}
                : GhostPalette{{135, 49, 0, 210}, {0, 65, 147, 210}, {151, 0, 55, 230}};
}

class GhostDiffPreview {
public:
    enum class State { Pending, Accepted, Rejected, Undone };
    // One editor thread. The ledger outlives the preview. The host attests
    // the source PCB, model and prompt. A proposal carries no such authority.
    GhostDiffPreview(const GhostDesign&, const GhostEdit&, const GhostProject&,
                     ai_provenance::ReviewTurn, ai_provenance::ReviewLedger&);
    GhostDiffPreview(const GhostDiffPreview&) = delete;
    GhostDiffPreview& operator=(const GhostDiffPreview&) = delete;
    // Draw a blocked proposal without solver readings. This cannot change the verdict.
    void outline_blocked_edit();
    const GhostGeometry& geometry() const { return geometry_; }
    const VerificationDelta& delta() const { return delta_; }
    State state() const { return state_; }
    const std::string& refusal() const { return refusal_; }
    bool can_accept() const { return state_ == State::Pending && refusal_.empty(); }
    bool accept(GhostDesign& live, const GhostProject& current, std::string reviewer);
    bool reject(const GhostDesign& live, std::string reviewer);
    bool undo(GhostDesign& live, std::string reviewer);

    // Reopen both revisions from bytes and compare with the ledger outcome.
    static bool replay(const GhostDesign&, const GhostDesign&, const GhostProject&,
                       std::string_view outcome);

private:
    GhostDesign before_, after_;
    GhostGeometry geometry_;
    VerificationDelta delta_;
    State state_ = State::Pending;
    std::string refusal_;
    ai_provenance::ReviewTurn turn_;
    ai_provenance::ReviewLedger& ledger_;
    bool record(State, std::string reviewer);
};

} // namespace kr
