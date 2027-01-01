// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/placement_compare.hpp"

#include <algorithm>
#include <cmath>
#include <future>
#include <set>
#include <stdexcept>
#include <tuple>

namespace kr {
namespace {
PlacementNm integer(double value) {
    if (!std::isfinite(value) || std::abs(value) > 9007199254740991.0)
        throw std::invalid_argument("placement number out of range");
    return std::llround(value);
}

PlacementPoint point(Vec2 um) {
    return {integer(um.x * 1000), integer(-um.y * 1000)};
}

// Keep the order of polygon vertices. Ignore white space and comments.
std::string key(const KiCadSExpr& node) {
    if (!node.is_list) return std::to_string(node.atom.size()) + ":" + node.atom;
    std::string result = "(";
    for (const auto& child : node.items) result += key(child);
    return result + ")";
}

using Records = std::multiset<std::string>;

// Compare the original records. A bounding box can hide a courtyard edit.
Records board_records(const KiCadPcb& pcb) {
    Records records;
    for (const auto& node : pcb.root.items)
        if (node.head() != "footprint") records.insert(key(node));
    return records;
}

Records footprint_records(const KiCadPcb& pcb, const KiCadFootprint& part) {
    const auto& fp = pcb.root.items.at(part.top_level_index);
    if (fp.head() != "footprint" || fp.find_all("at").size() != 1)
        throw std::invalid_argument("expected one footprint pose");
    Records records;
    for (const auto& node : fp.items) {
        if (node.head() == "at") continue;
        if (node.head() != "pad" && node.head() != "property" && node.head() != "fp_text") {
            records.insert(key(node));
            continue;
        }
        // Pad angles are absolute. Text can move when the placer moves a part.
        std::string record;
        for (const auto& child : node.items) {
            if (child.head() != "at") record += key(child);
            else if (node.head() == "pad") {
                const double angle = child.size() > 3 ? child.number_at(3) : 0;
                double local = std::fmod(angle - part.rotation_deg, 360.0);
                if (local < 0) local += 360;
                record += "@" + std::to_string(integer(local * 1000000)) + ";";
                record += key(child.items.at(1)) + key(child.items.at(2));
            }
        }
        records.insert(std::move(record));
    }
    return records;
}

struct Revision {
    PlacementSnapshot snapshot;
    std::map<std::string, Records> records;
};

Revision revision(const KiCadPcb& pcb, const DecouplingFacts& facts, const KiCadDesignRules& rules) {
    const auto placement = extract_placement_board(pcb);
    if (!placement.has_outline() || pcb.footprints.empty() || !check_placement_legality(placement, &rules).legal)
        throw std::invalid_argument("expected a legal placement with an outline");
    const auto locked = placement.locked_group_members();
    std::set<std::pair<std::string, std::string>> bypass;
    std::set<std::tuple<std::string, std::string, std::string>> supply;
    for (const auto& c : facts.capacitors) bypass.emplace(c.ref, c.supply_net);
    for (const auto& p : facts.supply_pins) supply.emplace(p.ic_ref, p.pin, p.net);
    Revision result;
    for (const auto& fp : pcb.footprints) {
        const auto& ref = fp.reference;
        if (ref.empty() || !result.records.emplace(ref, footprint_records(pcb, fp)).second)
            throw std::invalid_argument("expected unique component references");
        auto& p = result.snapshot.parts[ref];
        p.locked = fp.locked || locked.contains(fp.uuid);
        if (std::fmod(fp.rotation_deg, 90.0) != 0)
            throw std::invalid_argument("expected quarter turns");
        const int turns = static_cast<int>(std::fmod(fp.rotation_deg, 360.0) / 90);
        p.pose = {point(fp.position_um), static_cast<unsigned>((turns + 4) % 4), fp.layer == "B.Cu"};
        for (const auto& pad : fp.pads) {
            if (pad.copper_layers.empty() || pad.pad_type == "np_thru_hole") continue;
            auto local = point(pad.local_position_um);
            if (p.pose.back) local.x = -local.x;
            PinFunction fn = PinFunction::Other;
            if (supply.contains({ref, pad.pad_number, pad.net_name})) fn = PinFunction::Supply;
            if (bypass.contains({ref, pad.net_name})) fn = PinFunction::Bypass;
            PlacementTerminal terminal{pad.net_name, local, fn, pad.pad_number};
            const auto id = pad.uuid.empty() ? "pin:" + pad.pad_number : "uuid:" + pad.uuid;
            if (!p.pins.emplace(id, std::move(terminal)).second)
                throw std::invalid_argument("ambiguous pad identity");
        }
    }
    return result;
}
}  // namespace

PlacementAB compare_placements(const KiCadPcb& reference, const KiCadPcb& candidate,
                               const KiCadDesignRules& rules, bool inferred,
                               std::optional<NetWeightTrial> trial, int threads) {
    if (board_records(reference) != board_records(candidate))
        throw std::invalid_argument("board constraints or net records changed");
    const auto regions = discover_functional_regions(build_infer_board_from_kicad_pcb(reference, &rules));
    auto a = revision(reference, regions.decoupling_facts, rules);
    auto b = revision(candidate, regions.decoupling_facts, rules);
    if (a.records != b.records) throw std::invalid_argument("footprint, courtyard or pin records changed");
    for (const auto& [ref, part] : a.snapshot.parts)
        if (part.locked && part.pose != b.snapshot.parts.at(ref).pose)
            throw std::invalid_argument("fixed component moved");
    for (const auto& net : regions.placement_rules.net_weights) {
        double w = inferred ? net.weight : 1.0;
        if (trial) {
            if (trial->mode == NetWeightTrial::Mode::Equal) w = 1.0;
            else if (net.role == trial->role) w *= trial->mode == NetWeightTrial::Mode::Half ? 0.5 : 2;
        }
        a.snapshot.weights[net.net_name] = integer(w * PlacementAB::weight_scale);
    }
    b.snapshot.weights = a.snapshot.weights;
    const PlacementRoleRules role_rules{"decoupling-328-v1", {}};
    const auto frozen = freeze_placement_roles(a.snapshot, role_rules);
    auto roles = compare_placement_roles(frozen, b.snapshot, role_rules);
    if (roles.status != RoleMapStatus::Ok) throw std::invalid_argument("stale placement roles");
    // Split by board first. With four workers, also split by rotation model.
    auto score = [threads](const PlacementSnapshot& s) {
        const auto policy = threads >= 4 ? std::launch::async : std::launch::deferred;
        auto fixed = std::async(policy, [&] { return placement_lower_bound(s, RotationModel::Fixed); });
        auto any = placement_lower_bound(s, RotationModel::Any);
        return PlacementScores{fixed.get(), std::move(any)};
    };
    const auto policy = threads > 1 ? std::launch::async : std::launch::deferred;
    auto first = std::async(policy, [&] { return score(a.snapshot); });
    auto second = score(b.snapshot);
    return {std::move(roles), first.get(), std::move(second)};
}

}  // namespace kr
