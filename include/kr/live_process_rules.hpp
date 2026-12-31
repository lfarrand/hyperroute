// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/dfa_solder_audit.hpp"
#include "kr/regional_stack_si.hpp"

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace kr {

enum class ProcessKind { pad, via, trace, plane, spoke, legend, courtyard, paste, body };

struct ProcessPassive {
    std::string package;  // 0201, 0402 or 0603
    std::array<std::string, 2> pads;
    bool operator==(const ProcessPassive&) const = default;
};

// One stable ID per face and feature, including each paste aperture and ink stroke.
// Use the same pose on all members of a footprint. A mirror also swaps the face.
// Geometry is local to the pose, in um. Supply simple solid polygons, circles
// or capsules. Bodies and passive lands are polygons, vias are circles.
struct LiveProcessItem {
    ProcessKind kind = ProcessKind::pad;
    Shape shape;
    dfa::Face face = dfa::Face::Front;
    Transform pose;
    std::string owner;  // Component for bodies, lands and courtyards. Label ID for ink.
    std::string net;    // Match traces, planes, spokes and vias to a passive land.
    std::optional<Shape> mask;  // Actual pad/via opening before extra expansion. Absent = covered.
    double height_um = 0;      // Body height for wave soldering.
    std::optional<ProcessPassive> passive;  // On the body, references both pad IDs.
};

struct ProcessWave {
    dfa::Face face = dfa::Face::Front;
    double direction_deg = 0, elevation_deg = 45;
    bool operator==(const ProcessWave&) const = default;
};

struct LiveProcessRules {
    double min_web_um = 0, registration_um = 0, mask_expansion_um = 0;
    double legend_um = 0, courtyard_um = 0, edge_um = 0, paste_um = 0;
    double max_perimeter_delta_um = 0;
    std::optional<ProcessWave> wave;
    bool operator==(const LiveProcessRules&) const = default;
};

struct LiveProcessBoard {
    std::uint64_t revision = 0;
    LiveProcessRules rules;
    Shape outline;  // Board polygon in um. Polygonal cutouts are allowed.
    std::map<std::string, LiveProcessItem> items;
    std::shared_ptr<const SiDraft> routed{};
};

enum class ProcessRule {
    mask_web, mask_exposure, legend_pad, legend_opening, legend_overlap,
    courtyard_clearance, courtyard_edge, paste_bridge, thermal_asymmetry,
    tombstoning, wave_shadow
};
enum class ProcessSeverity { warning, error };

struct ProcessFinding {
    ProcessRule rule;
    ProcessSeverity severity;
    dfa::Face face;
    std::string first, second;  // Empty second for a single body or board edge.
    // Nearest nm. Gap is zero on contact. Qualitative risks have zero deficit.
    std::int64_t deficit_nm, x_nm, y_nm;
    std::array<std::string, 2> terminals{};  // Pad IDs for passive warnings.
    auto operator<=>(const ProcessFinding&) const = default;
};

enum class ProcessFallback { none, first_revision, settings, outline, unknown_dependency };

struct LiveProcessReport {
    std::uint64_t revision = 0;
    ProcessFallback fallback = ProcessFallback::none;
    std::size_t candidate_pairs = 0, passive_checks = 0, indexed_items = 0;
    std::vector<ProcessFinding> findings;  // Complete sorted markers for this revision.
    std::vector<ProcessFinding> added, removed;  // Relative to the last settled revision.
    std::optional<SiReport> si{};
};

// Exhaustive reference. Invalid geometry, settings or references throw invalid_argument.
LiveProcessReport complete_process_rules(const LiveProcessBoard& board);

// One serialized worker per document. Announce every edit (including undo) with
// a strictly increasing revision. Pass false if a dependency could not be tracked.
// While pending, current() is null. A failed check stays pending. A superseded
// snapshot cannot settle. For a drag, discard the preview to cancel it.
class LiveProcessChecker {
public:
    bool begin(std::uint64_t revision, bool dependencies_known = true);
    bool settle(const LiveProcessBoard& board);
    const LiveProcessReport* current() const;
    LiveProcessReport preview(const LiveProcessBoard& draft) const;

private:
    struct Cache;
    std::shared_ptr<const Cache> previous_;
    std::optional<std::uint64_t> requested_;
    bool force_full_ = false;
};

}  // namespace kr
