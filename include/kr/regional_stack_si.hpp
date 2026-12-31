// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/rigid_flex_audit.hpp"
#include "kr/stackup_dispersion.hpp"

#include <memory>
#include <set>

namespace kr {

// Keep these three JSON documents together. The first two use the existing
// rigid-flex and material schemas. Version 1 bindings follow stackup_zones
// in order. Each has id, stack, kind, foils (layer -> physical foil ID),
// min_width_um, impedance_width_um (0 disables), via_spans and surface_plies.
// Coverlay is part of the material stack. Additional mechanical plies do
// not substitute for the dielectric between a trace and its reference.
struct RegionalSidecar {
    std::string rigid_flex_json, materials_json, bindings_json;
    static constexpr std::string_view native_loss =
        "Native export loses spatial stacks, foil continuity, surface plies, bends and routing limits. "
        "Retain the regional sidecar.";
};

struct RegionalPly {
    std::string kind, material, side;
    double thickness_um;
};

struct RegionalZone {
    std::string id, stack, kind;
    Shape boundary;
    std::map<std::string, std::string> foils;
    double min_width_um, impedance_width_um;
    std::set<std::pair<std::string, std::string>> via_spans;
    std::vector<RegionalPly> surface_plies;
};

struct RegionalPiece {
    std::string element, layer, zone, foil;
    double start_fraction, end_fraction, length_um;
    std::vector<std::string> reference_layers, reference_foils;
    std::optional<double> impedance_ohm, delay_ps;
    std::string unassessed;
};

struct RegionalCheck {
    std::vector<RegionalPiece> pieces;
    std::vector<RigidFlexFinding> violations;
    bool legal() const { return violations.empty(); }
};

// Immutable after validation. No fallback owner at a seam or outside the map.
// Omit frequency for search and edit legality (no impedance work).
class RegionalStackMap {
public:
    explicit RegionalStackMap(RegionalSidecar sidecar);
    const RegionalSidecar& sidecar() const { return sidecar_; }
    const StackupModel& materials() const { return model_; }
    const RegionalZone* at(Vec2 position_um) const;
    RegionalCheck check(const KiCadSegment&, std::optional<double> hz = {}) const;
    RegionalCheck check(const KiCadArc&, std::optional<double> hz = {}) const;
    RegionalCheck check(const KiCadVia&) const;
    RegionalCheck check(const KiCadPad&) const;
    RegionalCheck check(const Board&, const Pad&) const;

private:
    RegionalSidecar sidecar_;
    StackupModel model_;
    ImpedanceSynthesizer solver_;
    std::vector<RegionalZone> zones_;
    std::vector<Shape> bends_, exposed_edges_;
    std::vector<std::pair<Shape, double>> stiffeners_;
    RegionalCheck track(const KiCadSegment&, const KiCadArc*, std::optional<double>) const;
    RegionalCheck land(const Shape&, Vec2, const std::string&, const std::string&,
                       const std::vector<std::string>&, const KiCadVia*) const;
};

// A constrained path is a single unbranched net, ordered from driver_um.
// Endpoints must meet at nm precision. No inferred reference net or termination.
struct SiPath {
    Vec2 driver_um;
    std::string reference_net;
    double target_ohm = 0, tolerance_ohm = 0, load_ohm = 0;
    double max_abs_gamma = 0, edge_ps = 0;
};
struct SiPair {
    std::string positive, negative;
    double gap_um, max_uncoupled_um, max_skew_ps;
};
struct SiRules {
    std::uint64_t revision = 0;
    std::shared_ptr<const RegionalStackMap> stack;
    std::map<std::string, SiPath> paths;
    std::vector<SiPair> pairs;
    // Cumulative same-layer overlap at or below the edge gap, per net pair.
    double parallel_gap_um = 0, max_parallel_um = 0;
    double frequency_hz = 1e9;
};

struct SiDraft {
    KiCadPcb copper;  // Complete routed snapshot including current filled polygons.
    SiRules rules;
};

struct SiFinding {
    std::string id, code, net, subject, layer;
    exact::Point position_nm;
    double measured, limit;
    std::string units, evidence;
    std::map<std::string, double> values;
    static constexpr std::string_view classification = "screening";
    auto operator<=>(const SiFinding&) const = default;
};

struct SiReport {
    std::uint64_t revision;
    std::string status;  // screening_clear, findings or unassessed
    std::vector<SiFinding> findings;
    bool operator==(const SiReport&) const = default;
};

SiReport screen_routed_si(const KiCadPcb&, const SiRules&);
std::string format_si_json(const SiReport&);

}  // namespace kr
