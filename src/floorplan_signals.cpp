// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/floorplan_signals.hpp"

#include "kr/bus_guidance.hpp"
#include "kr/placement_io.hpp"
#include "kr/region_infer.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <set>
#include <utility>

namespace kr {
namespace {

using Pads = std::vector<const PlacementPad*>;
using Pair = std::pair<std::size_t, std::size_t>;

struct Package {
    Box extent;
    Vec2 centre;
    std::map<std::string, Pads> pads;
};

bool is_electrical_pad(const PlacementPad& pad) {
    // Older inputs can omit the layer list. An explicit list with no copper is an aperture.
    return pad.pad_type != "np_thru_hole" && (!pad.has_layer_list || !pad.copper_layers.empty());
}

Vec2 mean_position(const Pads& pads) {
    Vec2 sum{};
    for (const auto* pad : pads) sum = sum + pad->position_um;
    return sum * (1.0 / static_cast<double>(pads.size()));
}

FloorplanPinGroup group(const PlacementPart& part, std::size_t index, const Package& package,
                        const std::vector<std::string>& nets, Vec2 toward) {
    FloorplanPinGroup g;
    g.part_index = index;
    g.part = part.reference;
    Pads pads;
    for (const auto& net : nets) {
        for (const auto* pad : package.pads.at(net)) {
            pads.push_back(pad);
            g.pins.push_back(pad->pad_number);
        }
    }
    g.mark_um = mean_position(pads);

    // Work in the pad field of the part. Its origin can be at pin 1.
    const auto& b = package.extent;
    const Vec2 centre{(b.x0 + b.x1) / 2, (b.y0 + b.y1) / 2};
    const double w = b.x1 - b.x0, h = b.y1 - b.y0;
    // A corner belongs to both edges. Keep the edges common to all pins.
    enum Edge : unsigned { Left = 1, Right = 2, Top = 4, Bottom = 8 };
    unsigned sides = Left | Right | Top | Bottom;
    for (const auto* pad : pads) {
        const auto d = pad->local_position_um - centre;
        const double x = w > 0 ? d.x / w : 0;
        const double y = h > 0 ? d.y / h : 0;
        unsigned edges = 0;
        if (x != 0 && std::abs(x) + 1e-9 >= std::abs(y)) edges |= x > 0 ? Right : Left;
        if (y != 0 && std::abs(y) + 1e-9 >= std::abs(x)) edges |= y > 0 ? Bottom : Top;
        if (edges) sides &= edges;
    }
    Vec2 normal;
    // KiCad stores the reflection in the pad coordinates on the back.
    const bool back = part.side == PlacementSide::Back;
    switch (sides) {
        case Left: g.package_side = "left"; normal = {-1, 0}; break;
        case Right: g.package_side = "right"; normal = {1, 0}; break;
        case Top: g.package_side = back ? "bottom" : "top"; normal = {0, -1}; break;
        case Bottom: g.package_side = back ? "top" : "bottom"; normal = {0, 1}; break;
        default: return g;
    }
    if (norm(toward) > kZeroGap) {
        normal = rotate(normal, -part.angle_deg);
        g.angle_deg = std::atan2(std::abs(cross(normal, toward)), dot(normal, toward))
                      * 180.0 / std::numbers::pi;
    }
    return g;
}

}  // namespace

FloorplanSignals floorplan_signals(const PlacementBoard& placement, const InferBoard& board,
                                   const RegionInferReport* regions) {
    std::set<std::string> rails;
    if (regions) {
        for (const auto& n : regions->nets) {
            if (region_net_role_is_global_rail(n.role)) rails.insert(n.net_name);
        }
    }

    std::vector<Package> packages(placement.parts.size());
    for (std::size_t i = 0; i < packages.size(); ++i) {
        const auto& part = placement.parts[i];
        auto& pkg = packages[i];
        for (const auto& pad : part.pads) {
            if (!is_electrical_pad(pad)) continue;
            pkg.extent.add(pad.local_position_um);
            if (!pad.net_name.empty()) {
                pkg.pads[pad.net_name].push_back(&pad);
                if (is_bus_power_pin_type(pad.pin_type)) rails.insert(pad.net_name);
            }
        }
        const auto& b = pkg.extent;
        if (!b.empty()) {
            pkg.centre = Vec2{part.x_um, part.y_um}
                         + rotate({(b.x0 + b.x1) / 2, (b.y0 + b.y1) / 2}, -part.angle_deg);
        }
    }

    // Keep every pair on a multi-part signal. Use input indices even for equal references.
    std::map<Pair, std::vector<BusNetInput>> pairs;
    for (std::size_t i = 0; i < board.nets.size(); ++i) {
        const auto& net = board.nets[i];
        if (rails.contains(net.name) || is_power_or_ground_net_name(net.name) ||
            (!regions && classify_infer_net(board, i).is_global_rail)) continue;
        for (auto a : net.part_indices) {
            if (a >= packages.size()) continue;
            const auto pa = packages[a].pads.find(net.name);
            if (pa == packages[a].pads.end()) continue;
            for (auto b : net.part_indices) {
                if (b <= a || b >= packages.size()) continue;
                const auto pb = packages[b].pads.find(net.name);
                if (pb == packages[b].pads.end()) continue;
                BusNetInput input;
                input.net_name = net.name;
                input.track_width_um = net.track_width_um > 0 ? net.track_width_um : board.default_track_width_um;
                input.clearance_um = net.clearance_um > 0 ? net.clearance_um : board.default_clearance_um;
                input.pads.push_back({placement.parts[a].reference, pa->second.front()->pad_number,
                                      mean_position(pa->second)});
                input.pads.push_back({placement.parts[b].reference, pb->second.front()->pad_number,
                                      mean_position(pb->second)});
                pairs[{a, b}].push_back(std::move(input));
            }
        }
    }

    FloorplanSignals result;
    for (const auto& [pair, inputs] : pairs) {
        // Split distinct corridors of the same pair. Keep the remaining shared signals together.
        auto plan = cluster_buses(inputs);
        auto add = [&](const std::vector<BusMember>& members) {
            if (members.empty()) return;
            FloorplanBus bus;
            double gap = 0;
            for (const auto& member : members) {
                bus.nets.push_back(member.net_name);
                bus.width_um += member.track_width_um;
                gap = std::max(gap, member.clearance_um);
            }
            bus.width_um += gap * static_cast<double>(members.size() - 1);
            bus.crossings = count_bus_segment_crossings(members);
            std::sort(bus.nets.begin(), bus.nets.end());
            for (std::size_t end = 0; end < 2; ++end) {
                const auto a = end == 0 ? pair.first : pair.second;
                const auto b = end == 0 ? pair.second : pair.first;
                bus.ends[end] = group(placement.parts[a], a, packages[a], bus.nets,
                                      packages[b].centre - packages[a].centre);
            }
            result.buses.push_back(std::move(bus));
        };
        for (const auto& cluster : plan.clusters) add(cluster.members);
        const std::set<std::string> other(plan.unclustered_nets.begin(), plan.unclustered_nets.end());
        std::vector<BusMember> rest;
        for (const auto& input : inputs) {
            if (!other.contains(input.net_name)) continue;
            auto& m = rest.emplace_back();
            m.net_name = input.net_name;
            m.track_width_um = input.track_width_um;
            m.clearance_um = input.clearance_um;
            m.start_pad = input.pads[0];
            m.end_pad = input.pads[1];
        }
        add(rest);
    }
    std::stable_sort(result.buses.begin(), result.buses.end(), [](const auto& a, const auto& b) {
        return a.nets.size() > b.nets.size();
    });
    return result;
}

}  // namespace kr
