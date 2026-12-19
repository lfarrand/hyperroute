// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/placement_reuse.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>
#include <tuple>
#include <utility>

#include "kr/place_route_loop.hpp"
#include "kr/placement_io.hpp"

namespace kr {
namespace {

using Parts = std::map<std::string, const PlacementPart*>;
using Key = std::vector<std::string>;

Key match_key(const PlacementPart& p, int tier) {
    const auto& fp = p.footprint;
    switch (tier) {
        case 1:
            if (p.sheet_path.empty() || p.sheet_path == "/") return {};
            return {p.sheet_path};
        case 2:
            if (fp.empty()) return {};
            return {p.reference, fp};
        case 3:
            return {p.reference};
        case 4: {
            if (fp.empty()) return {};
            std::vector<std::pair<std::string, std::string>> pins;
            for (const auto& pad : p.pads) {
                if (!pad.net_name.empty()) pins.emplace_back(pad.pad_number, pad.net_name);
            }
            if (pins.empty()) return {};
            std::sort(pins.begin(), pins.end());
            Key key{fp};
            for (const auto& [pin, net] : pins) {
                key.push_back(pin);
                key.push_back(net);
            }
            return key;
        }
        case 5:
            if (fp.empty() || p.value.empty()) return {};
            return {fp, p.value};
        default: {
            const auto colon = fp.rfind(':');
            const auto name = colon == std::string::npos ? fp : fp.substr(colon + 1);
            const auto family = name.substr(0, name.find_first_of("_-"));
            if (family.empty() || p.value.empty()) return {};
            return {family, p.value};
        }
    }
}

// Complete each tier on both boards before the next tier can use a part.
// A repeated key can resolve at a later tier. Never pair parts by file order.
void match_parts(Parts before, Parts after, LayoutReuseResult& result) {
    std::set<std::string> ambiguous;
    for (int tier = 1; tier <= 6; ++tier) {
        auto index = [tier](const Parts& parts) {
            std::map<Key, std::vector<std::string>> groups;
            for (const auto& [ref, part] : parts) {
                auto key = match_key(*part, tier);
                if (!key.empty()) groups[std::move(key)].push_back(ref);
            }
            return groups;
        };
        const auto old = index(before);
        for (const auto& [key, targets] : index(after)) {
            const auto it = old.find(key);
            if (it == old.end()) continue;
            if (targets.size() != 1 || it->second.size() != 1) {
                ambiguous.insert(targets.begin(), targets.end());
                continue;
            }
            const auto& src = it->second.front();
            const auto& dst = targets.front();
            const auto& a = *before.at(src);
            const auto& b = *after.at(dst);
            result.matches.push_back({src, dst, tier, a.footprint, b.footprint});
            if (a.footprint != b.footprint) result.changed_footprints.push_back(dst);
            before.erase(src);
            after.erase(dst);
        }
    }
    std::sort(result.matches.begin(), result.matches.end(), [](const auto& a, const auto& b) {
        return std::tie(a.tier, a.target) < std::tie(b.tier, b.target);
    });
    std::sort(result.changed_footprints.begin(), result.changed_footprints.end());
    for (const auto& [ref, part] : before) result.removed.push_back(ref);
    for (const auto& [ref, part] : after) {
        result.added.push_back(ref);
        if (ambiguous.contains(ref)) result.ambiguous.push_back(ref);
    }
}

// Use the target reference for both ends of a match. A rename alone changes no net.
void compare_nets(const KiCadPcb& reference, const KiCadPcb& target,
                  const Parts& before, const Parts& after, LayoutReuseResult& result) {
    std::map<std::string, std::string> renamed;
    for (const auto& m : result.matches) renamed[m.reference] = m.target;
    std::set<std::string> names;
    auto endpoints = [&](const KiCadPcb& pcb, const Parts& parts, bool old) {
        using Endpoint = std::tuple<bool, std::string, std::string>;
        std::map<std::string, std::multiset<Endpoint>> nets;
        for (const auto& net : pcb.nets) {
            if (!net.name.empty()) nets[net.name];
        }
        for (const auto& [ref, part] : parts) {
            const bool removed = old && !renamed.contains(ref);
            const auto& id = old && !removed ? renamed.at(ref) : ref;
            for (const auto& pad : part->pads) {
                if (!pad.net_name.empty()) nets[pad.net_name].emplace(removed, id, pad.pad_number);
            }
        }
        for (const auto& [name, pins] : nets) names.insert(name);
        return nets;
    };
    const auto a = endpoints(reference, before, true);
    const auto b = endpoints(target, after, false);
    for (const auto& name : names) {
        if (!a.contains(name) || !b.contains(name) || a.at(name) != b.at(name)) {
            result.changed_nets.push_back(name);
        }
    }
}

Vec2 rotate(Vec2 p, int degrees) {
    // In the KiCad frame a positive quarter turn takes +X to -Y.
    switch (degrees) {
        case 90: return {p.y, -p.x};
        case 180: return {-p.x, -p.y};
        case 270: return {-p.y, p.x};
        default: return p;
    }
}

Vec2 origin(const PlacementPart& p) { return {p.x_um, p.y_um}; }

void fit(const PlacementBoard& reference, const PlacementBoard& target,
         const Parts& before, const Parts& after, LayoutReuseResult& result) {
    std::vector<std::pair<Vec2, Vec2>> anchors;
    Vec2 a{}, b{};
    for (const auto& m : result.matches) {
        const auto& dst = *after.at(m.target);
        if (!dst.locked) continue;
        const auto& src = *before.at(m.reference);
        result.anchors.push_back(m.target);
        anchors.emplace_back(origin(src), origin(dst));
        a = a + origin(src);
        b = b + origin(dst);
    }
    if (anchors.size() < 2) {
        if (!reference.has_outline()) {
            result.error = "The reference needs a closed outline or two matched fixed parts.";
            return;
        }
        auto center = [](Box box) { return Vec2{(box.x0 + box.x1) / 2, (box.y0 + box.y1) / 2}; };
        result.translation_um = center(target.outline_bbox()) - center(reference.outline_bbox());
        return;
    }

    // The difference of the centroids gives the least-squares translation for each rotation.
    // A tie selects the smallest angle.
    const double weight = 1.0 / static_cast<double>(anchors.size());
    double best = std::numeric_limits<double>::infinity();
    for (int angle : {0, 90, 180, 270}) {
        const Vec2 shift = (b - rotate(a, angle)) * weight;
        double residual = 0;
        for (const auto& [src, dst] : anchors) {
            const Vec2 d = rotate(src, angle) + shift - dst;
            residual += dot(d, d);
        }
        if (residual < best) {
            best = residual;
            result.rotation_deg = angle;
            result.translation_um = shift;
        }
    }
}

Vec2 transferred(const PlacementPart& old, const LayoutReuseResult& result) {
    const Vec2 p = rotate(origin(old), result.rotation_deg) + result.translation_um;
    return {p.x, -p.y};  // The placer uses positive Y up.
}

void keep_legal(PlacerBoard& board, const FloorplanSpec& floorplan,
                const Parts& before, const Parts& after, LayoutReuseResult& result) {
    std::map<std::string, PlacerPart*> movable;
    PlacerBoard probe = board;
    probe.parts.clear();
    for (auto& part : board.parts) {
        if (part.locked) probe.parts.push_back(part);
        else movable.emplace(part.ref, &part);
    }

    // Check all proposals together. New parts and staged coordinates cannot block a proposal.
    const auto fixed = probe.parts.size();
    for (const auto& m : result.matches) {
        const auto& src = *before.at(m.reference);
        if (!movable.contains(m.target) || src.side != after.at(m.target)->side) continue;
        auto& p = probe.parts.emplace_back(*movable.at(m.target));
        p.pos_um = transferred(src, result);
        p.angle_deg = std::fmod(src.angle_deg + result.rotation_deg, 360.0);
    }
    std::set<std::string> conflicts;
    for (const auto& v : verify_placement_legality(probe, floorplan).violations) {
        conflicts.insert(v.part_a);
        conflicts.insert(v.part_b);
    }

    // Only conflicts need a second check, in tier and target order. Keep the original
    // lock flags for this check so that the normal courtyard margin still applies.
    auto proposals = std::move(probe.parts);
    probe.parts.assign(proposals.begin(), proposals.begin() + fixed);
    for (auto i = fixed; i < proposals.size(); ++i) {
        auto& p = probe.parts.emplace_back(std::move(proposals[i]));
        if (conflicts.contains(p.ref) && !verify_placement_legality(probe, floorplan).ok) {
            probe.parts.pop_back();
            continue;
        }
        auto& dst = *movable.at(p.ref);
        dst.pos_um = p.pos_um;
        dst.angle_deg = p.angle_deg;
        dst.locked = true;  // Temporary obstacle for the remaining parts.
        result.kept.push_back(p.ref);
    }
}

void repack(PlacerBoard& board, const FloorplanSpec& floorplan,
            const Parts& before, LayoutReuseResult& result) {
    if (result.variant != ReuseVariant::Pull) {
        auto placed = place_board(board, floorplan);
        result.unplaced = std::move(placed.report.unplaced_parts);
        result.error = std::move(placed.report.error);
        if (!placed.ok && result.error.empty()) {
            result.error = placed.report.legality.violations.front().detail;
        }
        board = std::move(placed.board);
        return;
    }

    // Pull halfway from the global solution to the old pose. The legalizer can move
    // every unlocked part and must still satisfy the original floorplan.
    const auto staged = board;
    if (!run_global_placement(board, floorplan, {}, nullptr, &result.error)) return;
    std::map<std::string, Vec2> targets;
    for (const auto& m : result.matches) targets[m.target] = transferred(*before.at(m.reference), result);
    for (auto& p : board.parts) {
        if (!p.locked && targets.contains(p.ref)) p.pos_um = (p.pos_um + targets.at(p.ref)) * 0.5;
    }
    if (!legalize_placement(board, floorplan, {}, staged, &result.unplaced, nullptr, &result.error)
        && result.error.empty()) {
        result.error = "The legalizer found no pose for the listed parts.";
    }
}

void apply_group_locks(PlacementBoard& board) {
    std::set<std::string> locked;
    for (const auto& g : board.groups) {
        if (g.locked) locked.insert(g.member_uuids.begin(), g.member_uuids.end());
    }
    // A group can contain another group.
    std::size_t count;
    do {
        count = locked.size();
        for (const auto& g : board.groups) {
            if (locked.contains(g.uuid)) locked.insert(g.member_uuids.begin(), g.member_uuids.end());
        }
    } while (count != locked.size());
    for (auto& p : board.parts) {
        if (!p.uuid.empty() && locked.contains(p.uuid)) p.locked = true;
    }
}

PlacerBoard target_board(const PlacementBoard& placement, const KiCadPcb& pcb,
                         const KiCadDesignRules* rules) {
    auto board = build_placer_board_from_placement(placement, pcb, rules);
    board.place_connectors = false;
    // The adapter sets the net class clearance. The project minimum also applies.
    if (rules && rules->board_rules.min_clearance_um) {
        for (auto& net : board.nets) {
            net.min_clearance_um = std::max(net.min_clearance_um, *rules->board_rules.min_clearance_um);
        }
    }
    return board;
}

}  // namespace

LayoutReuseResult reuse_layout(const KiCadPcb& reference, const KiCadPcb& target,
                               ReuseVariant variant, const FloorplanSpec& floorplan,
                               const KiCadDesignRules* rules) {
    LayoutReuseResult result;
    result.variant = variant;
    if (!validate_floorplan(floorplan, &result.error)) return result;
    if (!floorplan.connectors.empty()) {
        result.error = "Connector rules require --place missing or --place all.";
        return result;
    }
    const auto old = extract_placement_board(reference);
    auto current = extract_placement_board(target);
    apply_group_locks(current);
    Parts before, after;
    for (const auto& p : old.parts) {
        if (p.reference.empty() || !before.emplace(p.reference, &p).second) {
            result.error = "Missing or duplicate reference on the old board: " + p.reference;
            return result;
        }
    }
    for (const auto& p : current.parts) {
        if (p.reference.empty() || !after.emplace(p.reference, &p).second) {
            result.error = "Missing or duplicate reference on the target board: " + p.reference;
            return result;
        }
    }
    match_parts(before, after, result);
    compare_nets(reference, target, before, after, result);
    const auto original = target_board(current, target, rules);
    if (!validate_placer_board(original, {}, &result.error)) return result;
    if (variant != ReuseVariant::Ignore) {
        fit(old, current, before, after, result);
        if (!result.ok()) return result;
        result.fitted = true;
    }

    auto board = original;
    withhold_movable_coordinates(board);
    if (variant == ReuseVariant::Keep) keep_legal(board, floorplan, before, after, result);
    if (variant == ReuseVariant::Pull) {
        const auto check = check_floorplan_feasibility(board, floorplan);
        if (!check.ok) {
            result.error = check.diagnostics.front().detail;
            return result;
        }
    }
    repack(board, floorplan, before, result);
    if (!result.ok()) return result;

    auto written = apply_placement_moves_to_pcb_text(
        target.raw_text, extract_placement_moves(current, board));
    if (!written.ok) {
        result.error = written.errors.front();
        return result;
    }

    // Check the final file at KiCad precision, with the original locks and clearances.
    const auto pcb = read_kicad_pcb(written.pcb_text);
    auto placed = extract_placement_board(pcb);
    apply_group_locks(placed);
    const auto final_board = target_board(placed, pcb, rules);
    const auto check = verify_placement_legality(final_board, floorplan, {}, &original);
    if (!check.ok) {
        result.error = check.violations.front().detail;
        return result;
    }
    const auto native = check_placement_legality(placed);
    if (!native.legal) {
        result.error = native.violations.front().part_ref + ": " + native.violations.front().detail;
        return result;
    }
    result.pcb_text = std::move(written.pcb_text);
    return result;
}

}  // namespace kr
