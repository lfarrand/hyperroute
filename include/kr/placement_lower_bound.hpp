// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace kr {

// Integer placement snapshot. Convert the placer's micrometres to nanometres
// once at the boundary. Use one common integer scale for all net weights.
using PlacementNm = std::int64_t;
struct PlacementPoint {
    PlacementNm x = 0, y = 0;
    auto operator<=>(const PlacementPoint&) const = default;
};
struct PlacementPose {
    PlacementPoint origin;
    unsigned turns = 0;  // 0..3 counterclockwise quarter turns, after mirroring local X.
    bool back = false;
    auto operator<=>(const PlacementPose&) const = default;
};
using PlacementPolygon = std::vector<PlacementPoint>;
struct PlacementRect {
    PlacementPoint low, high;
};
struct PlacementZone {
    PlacementPolygon vertices;
    std::optional<bool> back;  // absent covers both sides
};

// Pin functions come from the schematic / rule classifier. Multiple eligible
// pins of a component may have the same function.
enum class PinFunction { Other, Regulator, Bypass, Crystal, Load, Connector, Protection, Supply, Ground };
struct PlacementTerminal {
    std::string net;
    PlacementPoint local;
    PinFunction function = PinFunction::Other;
    std::string identity{};  // stable pad identity in addition to pin number
};
struct PlacementFootprint {
    PlacementPose pose;
    bool locked = false;
    bool allow_flip = false;
    unsigned rotations = 15;  // bit i enables i quarter turns
    PlacementRect courtyard{{-1, -1}, {1, 1}};
    std::map<std::string, PlacementTerminal> pins;
    std::vector<PlacementPolygon> local_keepouts;  // on the owner's face
    // Supply the pad shapes for copper clearance beyond pin centres.
    std::vector<PlacementPolygon> local_copper;
};
struct PlacementSnapshot {
    std::map<std::string, PlacementFootprint> parts;  // unique refdes
    std::map<std::string, std::int64_t> weights;      // missing means one
    PlacementPolygon outline;  // required for legality. Use simple polygons throughout.
    std::vector<PlacementZone> keepouts, copper;
};

PlacementPoint placement_world(PlacementPose pose, PlacementPoint local);
PlacementNm placement_distance(PlacementPoint a, PlacementPoint b);  // Manhattan
PlacementZone placement_keepout(const PlacementFootprint& owner, std::size_t index);
// Require strict containment in the outline. Courtyards may abut, but
// touching a keepout counts as a collision. Use keepouts for cutouts.
bool placement_legal(const PlacementSnapshot& board);
PlacementNm placement_hpwl(const PlacementSnapshot& board);

enum class RotationModel { Fixed, Any };
struct PlacementBound {
    PlacementNm x = 0, y = 0, lower_bound = 0, achieved_hpwl = 0;
    std::map<std::string, std::int64_t> weights_used;
    std::vector<std::string> zero_weight, omitted;  // omitted has fewer than two pins
    bool unconstrained = true;                      // no positive-weight multi-pin terms
    struct Ratio {
        PlacementNm numerator, denominator;
    };
    std::optional<Ratio> gap;  // (achieved - lower_bound) / lower_bound. Absent at zero.
    // Flow on each forward arc in net, reference and pin order.
    std::vector<PlacementNm> flow_x, flow_y;
};
// A bound on weighted pin HPWL only. Fixed keeps each current orientation.
// Any relaxes each pin independently within its allowed offset envelope.
// Invalid weights and out-of-range arithmetic throw, never wrap.
PlacementBound placement_lower_bound(const PlacementSnapshot& board, RotationModel model);

// Rebuild the two networks. Check capacity, flow balance and cost without a solve.
bool verify_placement_bound(const PlacementSnapshot& board, RotationModel model, const PlacementBound& bound);

struct PlacementPinId {
    std::string ref, pin;
    auto operator<=>(const PlacementPinId&) const = default;
};
using PlacementBindings = std::map<PlacementPinId, PlacementPinId>;  // dependent -> parent
struct PlacementRoleRules {
    std::string revision;
    PlacementBindings overrides;
    bool operator==(const PlacementRoleRules&) const = default;
};
struct FrozenRoleMap {
    PlacementRoleRules rules;
    std::string topology;  // lossless length-prefixed digest, independent of pose and record order
    PlacementBindings targets;
    PlacementNm reference_cost = 0;
};
enum class RoleMapStatus { Ok, StaleTopologyMismatch };
struct PlacementComparison {
    RoleMapStatus status = RoleMapStatus::StaleTopologyMismatch;
    std::size_t denominator = 0;
    PlacementNm fixed_role_delta = 0, free_role_delta = 0;  // candidate minus reference
    PlacementBindings free_targets;
};
// For --roles-from freeze once on the reference, then use the identical
// rule revision and overrides for each comparison. Deltas are sums in nm.
FrozenRoleMap freeze_placement_roles(const PlacementSnapshot& reference, const PlacementRoleRules& rules);
PlacementComparison compare_placement_roles(const FrozenRoleMap& frozen, const PlacementSnapshot& candidate,
                                            const PlacementRoleRules& rules);

using PlacementGrid = std::map<std::string, std::vector<PlacementPoint>>;
struct PlacementCertificate {
    std::map<std::string, PlacementPose> poses;
    std::optional<PlacementNm> hpwl;  // absent if no feasible placement found
    std::uint64_t explored_leaves = 0, pruned_branches = 0;
    bool search_complete = false;
    bool operator==(const PlacementCertificate&) const = default;
};
// Include each current pose. Prefer the legal incumbent on ties, then
// canonical refdes/pose order. Completion proves only this finite domain.
PlacementCertificate certify_placement_group(const PlacementSnapshot& board, const PlacementGrid& grid,
                                             std::uint64_t max_leaves);

}  // namespace kr
