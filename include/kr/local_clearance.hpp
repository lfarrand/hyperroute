// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/regional_stack_si.hpp"

#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace kr {

struct GuiSnapshot;

// The coordinates identify the object origin in the native board frame (um).
// For a track or arc use the start. For a filled polygon use its first vertex.
struct ClearanceSide {
    std::string object, net;
    double x_um, y_um;
    auto operator<=>(const ClearanceSide&) const = default;
};

struct ClearanceFinding {
    std::array<ClearanceSide, 2> sides;
    std::string layer, rule_kind, rule;
    double actual_um, limit_um;
    auto operator<=>(const ClearanceFinding&) const = default;
};

enum class ClearanceFallback {
    none, requested, first_revision, rules_changed, layers_changed, zone_refill,
    footprint_changed, unknown_dependency, incomplete_index, parity_mismatch
};

struct ClearanceReport {
    std::uint64_t revision = 0;
    ClearanceFallback fallback = ClearanceFallback::none;
    std::size_t candidate_pairs = 0;  // Foreign copper pairs on a common layer.
    std::vector<ClearanceFinding> findings;
    // Positions in the complete, sorted list. Both objects lead to the same row.
    std::map<std::string, std::vector<std::size_t>> by_object;
    std::map<std::pair<std::string, std::string>, std::vector<std::size_t>> by_rule;  // kind, name
    std::vector<std::string> problems;  // A nonempty list means the check is incomplete.

    // Replace all electrical markers on each revision. Geometry comparisons exclude them.
    std::optional<SiReport> si{};

    // Compare before any view filters. Equal rows at the same point count separately.
    bool agrees_with(const ClearanceReport& other) const;
    // Replace a stale or different report with the complete result for this snapshot.
    void verify(const GuiSnapshot& snapshot);
};

// Check every pair on the CPU without an index. This covers copper spacing only.
// Keep the route verifier and the final board DRC before accepting edits.
ClearanceReport complete_clearance(const GuiSnapshot& snapshot);

// Include legal pairs. The smallest signed margin identifies the two objects.
struct NetClearance {
    std::string net;
    double floor_um = 0;
    std::optional<ClearanceFinding> minimum;
};
ClearanceReport complete_clearance(const GuiSnapshot&, NetClearance&, bool selected_only);

enum class ClearanceMode { local, compare_with_full };

// One worker per document. Supply immutable snapshots in increasing revision order,
// including undo and redo. Discard a result if the document has advanced.
class LocalClearance {
public:
    ClearanceReport check(const GuiSnapshot& snapshot, ClearanceMode mode = ClearanceMode::local,
                          const SiRules* paths = nullptr);

private:
    struct Cache;
    std::shared_ptr<const Cache> previous_;
};

}  // namespace kr
