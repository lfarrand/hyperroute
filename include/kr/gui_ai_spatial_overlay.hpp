// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/exact_geometry.hpp"
#include "kr/native_pdf_datasheet.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace kr::gui_ai {

struct SpatialPoint {
    exact::Point xy;
    std::int64_t z_nm = 0;
    auto operator<=>(const SpatialPoint&) const = default;
};
struct Lasso {
    // Board or schematic nm. Opposite corners or an unclosed simple polygon.
    // Add a closed Z interval for an extruded 3D pick.
    std::vector<exact::Point> outline;
    std::optional<std::pair<std::int64_t, std::int64_t>> depth_nm;
    unsigned hops = 0;
    std::size_t token_budget = 4096;
};
enum class SpatialKind { Component, Net, ReturnPlane, Copper };
struct SpatialKey {
    SpatialKind kind;
    std::string id;
    auto operator<=>(const SpatialKey&) const = default;
};
struct SpatialObject {
    // Part, net label or plane focus point. Unanchored nets are accessible
    // only via connectivity. Copper requires both centreline ends.
    std::optional<SpatialPoint> anchor, end;
    std::set<std::string> nets; // Incident net IDs. One incidence = one hop.
    std::vector<pdf_datasheet::PinSpec> pins; // Host-linked component table.
};
using SpatialScene = std::map<SpatialKey, SpatialObject>;
struct MicroSnapshot {
    std::map<SpatialKey, unsigned> distance;
    std::string json_lines; // Conservative token cost is byte count including LF.
    bool truncated = false;
    bool operator==(const MicroSnapshot&) const = default;
};
// Closed boundary. Rows ordered by hop, kind, ID. Invalid selections and
// dangling connectivity throw invalid_argument before returning any data.
MicroSnapshot micro_snapshot(const SpatialScene&, const Lasso&);

enum class ProbeTool { TwoPads, Ruler, CrossSection };
enum class ProbeAction { ExplainInductance, CheckCreepage, SimulateRC, ExplainDistance };
struct Probe {
    ProbeTool tool;
    ProbeAction action;
    SpatialPoint from, to;
    std::string board_sha256, target;
    bool operator==(const Probe&) const = default;
};
struct ProbeReading {
    Probe probe;
    std::int64_t value; // pH, mV, ps (RC time constant) or nm respectively.
    std::string source;
    bool verified = false;
    bool operator==(const ProbeReading&) const = default;
};
using MeasureProbe = std::function<std::optional<ProbeReading>(const Probe&)>;
struct ProbeChip {
    std::string label, prompt;
    ProbeReading evidence;
    bool operator==(const ProbeChip&) const = default;
};
// The trusted host supplies the deterministic local geometry/solver callback.
std::optional<ProbeChip> probe_chip(const Probe&, const MeasureProbe&);

struct DatasheetPin {
    std::string pin_number, pin_name, expected_rail_or_role;
    bool thermal_pad_required = false;
};
struct SymbolPin {
    std::string pin_number, pin_name, rail_or_role;
};
struct FootprintPad {
    std::string pin_number, rail_or_role;
    std::optional<unsigned> thermal_vias; // Unknown differs from verified zero.
};
enum class PinVerdict { OK, Swapped, WrongRail, MissingThermalVia, Unverified };
struct PinComparison {
    std::string pin_number;
    std::optional<DatasheetPin> expected;
    std::optional<SymbolPin> symbol;
    std::optional<FootprintPad> pad;
    PinVerdict verdict = PinVerdict::Unverified;
};
// One clicked IC. Canonical rail/role IDs on both sides. Includes orphan
// and ambiguous pin numbers, which can never receive OK.
std::vector<PinComparison> verify_pinout(const std::vector<DatasheetPin>&,
                                         const std::vector<SymbolPin>&,
                                         const std::vector<FootprintPad>&);

} // namespace kr::gui_ai
