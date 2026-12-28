// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/mirrored_groups.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

using Index = std::map<std::string, std::size_t>;
using Mask = unsigned;
constexpr Mask x = 1, y = 2;

std::vector<Mask> images(const MirrorAxes& axes) {
    if ((!axes.x_um && !axes.y_um) || !std::isfinite(axes.x_um.value_or(0)) ||
        !std::isfinite(axes.y_um.value_or(0)) || !std::isfinite(axes.tolerance_um) ||
        axes.tolerance_um < 0) return {};
    if (axes.x_um && axes.y_um) return {0, x, y, x | y};
    return {0, axes.x_um ? x : y};
}

Index index_parts(const PlacerBoard& board) {
    Index index;
    for (std::size_t i = 0; i < board.parts.size(); ++i) {
        const auto& ref = board.parts[i].ref;
        if (ref.empty() || !index.emplace(ref, i).second)
            throw std::invalid_argument("Check the part reference: " + ref);
    }
    return index;
}

Vec2 reflect(Vec2 point, const MirrorAxes& axes, Mask mask) {
    if (mask & x) point.x = *axes.x_um - (point.x - *axes.x_um);
    if (mask & y) point.y = *axes.y_um - (point.y - *axes.y_um);
    return point;
}

double distance(Vec2 a, Vec2 b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}

const PlacerPin* pin(const PlacerPart& part, const std::string& name) {
    const PlacerPin* result = nullptr;
    for (const auto& p : part.pins) {
        if (p.name != name || name.empty()) continue;
        if (result) return nullptr;
        result = &p;
    }
    return result;
}

bool has_net(const PlacerPart& part, const std::string& net) {
    return !net.empty() && (part.pins[0].net_name == net || part.pins[1].net_name == net);
}

MirrorBlock compare(const PlacerPart& a, const PlacerPart& b, const MirrorAxes& axes,
                    Mask mask, double& error) {
    const auto centre = reflect(a.pos_um, axes, mask);
    const auto gap = distance(centre, b.pos_um);
    if (!std::isfinite(gap)) return MirrorBlock::Invalid;
    error = std::max(error, gap);
    if (a.footprint.empty() || a.footprint != b.footprint) return MirrorBlock::Footprint;
    if (a.side != b.side) return MirrorBlock::Side;
    if (a.pins.size() != 2 || b.pins.size() != 2 || a.pins[0].name == a.pins[1].name ||
        distance(a.pins[0].local_pos_um, a.pins[1].local_pos_um) == 0) return MirrorBlock::PadRole;

    // Compare the vectors from the origin separately. A large position tolerance
    // must not permit a turn that interchanges the anode and the cathode.
    bool aligned = true;
    double worst = gap;
    for (const auto& p : a.pins) {
        const auto* q = pin(b, p.name);
        if (!q || p.through_hole != q->through_hole || p.pad_radius_um != q->pad_radius_um ||
            distance(p.local_pos_um, q->local_pos_um) != 0) return MirrorBlock::PadRole;
        // Two channels can have different signals. A common net must keep its role.
        if (p.net_name != q->net_name && (has_net(b, p.net_name) || has_net(a, q->net_name)))
            return MirrorBlock::PadRole;
        const auto expected = reflect(placer_part_pin_world(a, p), axes, mask);
        const auto actual = placer_part_pin_world(b, *q);
        const double d = distance(expected, actual);
        if (!std::isfinite(d)) return MirrorBlock::Invalid;
        worst = std::max(worst, d);
        if (distance(expected - centre, actual - b.pos_um) > 1e-7) aligned = false;
    }
    error = std::max(error, worst);
    if (!aligned) return MirrorBlock::Orientation;
    return worst > axes.tolerance_um ? MirrorBlock::Tolerance : MirrorBlock::None;
}

MirrorReport check(const PlacerBoard& board, const Index& index, const MirroredGroup& group,
                   const std::vector<Mask>& masks) {
    const auto& refs = group.members;
    if (masks.empty() || refs.size() != masks.size()) return {0, MirrorBlock::Invalid, {}, "axes or members"};
    std::set<std::string> seen;
    for (const auto& ref : refs)
        if (!index.contains(ref) || !seen.insert(ref).second) return {0, MirrorBlock::Invalid, ref, ref};

    MirrorReport result;
    // Check all six pairs in a group of four. Two errors can add across an axis.
    for (std::size_t i = 0; i < refs.size(); ++i) {
        for (std::size_t j = i + 1; j < refs.size(); ++j) {
            const auto block = compare(board.parts[index.at(refs[i])], board.parts[index.at(refs[j])],
                                       group.axes, masks[i] ^ masks[j], result.max_error_um);
            if (result.ok() && block != MirrorBlock::None)
                result = {result.max_error_um, block, refs[j], refs[i]};
        }
    }
    return result;
}

bool overlap(const Box& a, const Box& b) {
    return a.x0 < b.x1 && b.x0 < a.x1 && a.y0 < b.y1 && b.y0 < a.y1;
}

MirrorReport constraints(const PlacerBoard& board, const Index& index, const MirroredGroup& group,
                         const MirrorRules& rules, double error) {
    const auto& sides = rules.sides;
    const auto part = [&](const std::string& ref) -> const PlacerPart& { return board.parts[index.at(ref)]; };
    for (const auto& fixed : sides.fixed) {
        if (!index.contains(fixed.ref) || part(fixed.ref).side != fixed.side)
            return {error, MirrorBlock::Side, fixed.ref, fixed.id};
    }
    for (const auto& r : sides.relations) {
        if (!index.contains(r.ref) || !index.contains(r.target))
            return {error, MirrorBlock::Invalid, r.ref, r.id};
        const auto& a = part(r.ref);
        const auto& b = part(r.target);
        if ((a.side == b.side) != (r.kind == SideRelationKind::Same) ||
            (r.kind == SideRelationKind::UnderIc &&
             !overlap(placer_part_courtyard_world(a), placer_part_courtyard_world(b))))
            return {error, MirrorBlock::Side, r.ref, r.id};
    }
    for (const auto& zone : sides.zones) {
        const auto& box = zone.rect_um;
        if (!std::isfinite(box.x0) || !std::isfinite(box.x1) || !std::isfinite(box.y0) ||
            !std::isfinite(box.y1) || box.x0 >= box.x1 || box.y0 >= box.y1)
            return {error, MirrorBlock::Invalid, {}, zone.id};
    }
    for (const auto& ref : group.members) {
        const auto& p = part(ref);
        for (const auto& zone : sides.zones) {
            if (zone.side != p.side || !overlap(placer_part_courtyard_world(p), zone.rect_um)) continue;
            if (!zone.max_height_um) return {error, MirrorBlock::Keepout, ref, zone.id};
            const auto h = sides.heights_um.find(ref);
            if (h == sides.heights_um.end() || !std::isfinite(h->second) || h->second < 0 ||
                !std::isfinite(*zone.max_height_um) || h->second > *zone.max_height_um)
                return {error, MirrorBlock::Height, ref, zone.id};
        }
    }
    for (const auto& rule : rules.distances) {
        const auto* a = index.contains(rule.ref) ? pin(part(rule.ref), rule.pin) : nullptr;
        const auto* b = index.contains(rule.target) ? pin(part(rule.target), rule.target_pin) : nullptr;
        if (!a || !b || !std::isfinite(rule.max_distance_um) ||
            !(distance(placer_part_pin_world(part(rule.ref), *a),
                       placer_part_pin_world(part(rule.target), *b)) <= rule.max_distance_um))
            return {error, MirrorBlock::PinDistance, rule.ref, rule.id};
    }

    const auto report = verify_placement_legality(board, {}, rules.options);
    if (report.ok) return {error, MirrorBlock::None, {}, {}};
    const auto& v = report.violations.front();
    const bool keepout = v.kind == PlacerViolationKind::KeepoutCollision;
    const auto block = keepout ? MirrorBlock::Keepout : MirrorBlock::Obstacle;
    if (!keepout && std::find(group.members.begin(), group.members.end(), v.part_b) != group.members.end())
        return {error, block, v.part_b, v.part_a};
    return {error, block, v.part_a, v.part_b.empty() ? v.detail : v.part_b};
}

}  // namespace

MirrorProposals propose_mirrored_groups(const PlacerBoard& board, const MirrorAxes& axes) {
    const auto masks = images(axes);
    if (masks.empty()) throw std::invalid_argument("Check the axes and the tolerance.");
    const auto index = index_parts(board);
    MirrorProposals result;
    std::map<std::string, MirroredGroup> matches;
    for (const auto& [ref, i] : index) {
        const auto& a = board.parts[i];
        if (a.pins.size() != 2) continue;
        MirroredGroup group{axes, {ref}};
        bool ambiguous = false;
        for (const auto mask : masks) {
            if (!mask) continue;
            const auto before = group.members.size();
            const auto expected = reflect(a.pos_um, axes, mask);
            for (const auto& [other, j] : index) {
                const auto& b = board.parts[j];
                if (i == j || distance(expected, b.pos_um) > axes.tolerance_um) continue;
                double error = 0;
                if (compare(a, b, axes, mask, error) != MirrorBlock::None) continue;
                group.members.push_back(other);
            }
            if (group.members.size() > before + 1) ambiguous = true;
        }
        if (ambiguous) result.ambiguous.push_back(ref);
        else if (check(board, index, group, masks).ok()) matches.emplace(ref, std::move(group));
    }
    // Each member must refer back to the same unique set. Emit it only once.
    for (const auto& [ref, group] : matches) {
        const auto& refs = group.members;
        if (*std::min_element(refs.begin(), refs.end()) != ref) continue;
        if (std::all_of(refs.begin(), refs.end(), [&](const auto& other) {
                return matches.contains(other) && std::is_permutation(refs.begin(), refs.end(),
                                                                     matches.at(other).members.begin());
            })) result.groups.push_back(group);
    }
    return result;
}

MirrorReport check_mirrored_group(const PlacerBoard& board, const MirroredGroup& group) {
    return check(board, index_parts(board), group, images(group.axes));
}

MirrorReport legalize_mirrored_group(PlacerBoard& board, const MirroredGroup& group,
                                     const std::vector<MirrorMove>& moves, const MirrorRules& rules) {
    const auto index = index_parts(board);
    const auto masks = images(group.axes);
    const auto initial = check(board, index, group, masks);
    if (!initial.ok()) return initial;
    if (group.approval != MirrorApproval::Approved && group.approval != MirrorApproval::Declared)
        return {initial.max_error_um, MirrorBlock::Unapproved, group.members.front(), {}};
    if (moves.empty()) return {initial.max_error_um, MirrorBlock::Invalid, {}, "moves"};

    auto trial = board;
    const auto attempt = [&](const MirrorMove& move) -> MirrorReport {
        for (std::size_t i = 0; i < masks.size(); ++i) {
            const auto& ref = group.members[i];
            const auto at = index.at(ref);
            const auto& p = board.parts[at];
            auto& q = trial.parts[at];
            const auto mask = masks[i];
            q.pos_um = p.pos_um + Vec2{mask & x ? -move.delta_um.x : move.delta_um.x,
                                        mask & y ? -move.delta_um.y : move.delta_um.y};
            const int turns = move.quarter_turns % 4;
            const int sense = mask == x || mask == y ? -1 : 1;
            q.angle_deg = turns ? std::fmod(p.angle_deg + sense * turns * 90.0, 360.0) : p.angle_deg;
            if (turns && q.angle_deg < 0) q.angle_deg += 360;
            if (p.locked && (turns || distance(q.pos_um, p.pos_um) != 0))
                return {initial.max_error_um, MirrorBlock::Locked, ref, ref};
            const auto& allowed = p.allowed_rotations_deg;
            if (!allowed.empty() && std::none_of(allowed.begin(), allowed.end(), [&](int angle) {
                    return std::remainder(q.angle_deg - angle, 360.0) == 0;
                })) return {initial.max_error_um, MirrorBlock::Orientation, ref, ref};
        }
        const auto geometry = check(trial, index, group, masks);
        if (!geometry.ok()) return geometry;
        return constraints(trial, index, group, rules, geometry.max_error_um);
    };

    MirrorReport first;
    for (const auto& move : moves) {
        const auto result = attempt(move);
        if (result.ok()) {
            for (const auto& ref : group.members) {
                const auto at = index.at(ref);
                board.parts[at].pos_um = trial.parts[at].pos_um;
                board.parts[at].angle_deg = trial.parts[at].angle_deg;
            }
            return result;
        }
        if (first.ok()) first = result;
        first.max_error_um = std::max(first.max_error_um, result.max_error_um);
    }
    return first;
}

}  // namespace kr
