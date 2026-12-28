// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/placement_crossing_cost.hpp"

#include "kr/bus_guidance.hpp"

#include <cmath>
#include <map>
#include <numbers>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

exact::Point point_nm(Vec2 p) {
    return {std::llround(p.x * 1000.0), std::llround(p.y * 1000.0)};
}

Vec2 world(const PlacerPart& part, Vec2 local) {
    PlacerPin point;
    point.local_pos_um = local;
    return placer_part_pin_world(part, point);
}

Vec2 centre(const Box& b) {
    return {(b.x0 + b.x1) * 0.5, (b.y0 + b.y1) * 0.5};
}

// Use the pad field, as in floorplan_signals. Corner pads can belong to two
// edges. A group with no unique common edge has no preferred direction.
Vec2 common_normal(const Box& box, const std::vector<Vec2>& pads) {
    enum Edge : unsigned { Left = 1, Right = 2, Down = 4, Up = 8 };
    unsigned common = Left | Right | Down | Up;
    for (Vec2 p : pads) {
        const auto d = p - centre(box);
        const double x = box.x1 > box.x0 ? d.x / (box.x1 - box.x0) : 0.0;
        const double y = box.y1 > box.y0 ? d.y / (box.y1 - box.y0) : 0.0;
        unsigned edges = 0;
        if (x != 0 && std::abs(x) + 1e-9 >= std::abs(y)) edges |= x > 0 ? Right : Left;
        if (y != 0 && std::abs(y) + 1e-9 >= std::abs(x)) edges |= y > 0 ? Up : Down;
        if (edges) common &= edges;
    }
    switch (common) {
        case Left: return {-1, 0};
        case Right: return {1, 0};
        case Down: return {0, -1};
        case Up: return {0, 1};
        default: return {};
    }
}

}  // namespace

std::int64_t count_placement_crossings(std::span<const PlacerBusSegment> bus) {
    std::int64_t count = 0;
    for (std::size_t i = 0; i < bus.size(); ++i) {
        for (std::size_t j = 0; j < i; ++j) {
            if (exact::crossing(bus[i].a_nm, bus[i].b_nm, bus[j].a_nm, bus[j].b_nm)
                == exact::Crossing::Cross) ++count;
        }
    }
    return count;
}

double PlacerCrossingScore::cost(double wirelength, const PlacerOptions& options) const {
    return wirelength + options.crossing_weight * static_cast<double>(crossings)
                      + options.pin_side_weight * pin_side_penalty;
}

PlacerCrossingCost::PlacerCrossingCost(const PlacerBoard& board, const PlacerIdentityTable& ids,
                                       const BusPlan& plan) {
    std::vector<Box> fields(board.parts.size());
    for (std::size_t i = 0; i < board.parts.size(); ++i)
        for (const auto& pin : board.parts[i].pins) fields[i].add(pin.local_pos_um);

    // A pad number can repeat. Bind the actual pin chosen by cluster_buses,
    // including its net and initial position, before any rotation or flip.
    auto bind = [&](const BusEndpointPad& pad, const std::string& net) -> Pad {
        const auto i = ids.key_to_idx.at(pad.ref);
        const auto& part = board.parts.at(i);
        for (std::size_t j = 0; j < part.pins.size(); ++j) {
            const auto& pin = part.pins[j];
            if (pin.name != pad.pin || pin.net_name != net) continue;
            const auto p = placer_part_pin_world(part, pin);
            if (p.x == pad.pos_um.x && p.y == pad.pos_um.y) return {i, j};
        }
        throw std::invalid_argument("Bus endpoint does not match the initial placement");
    };
    for (const auto& cluster : plan.clusters) {
        auto& links = buses_.emplace_back();
        std::map<std::pair<std::size_t, std::size_t>, std::vector<Vec2>> groups;
        for (const auto& m : cluster.members) {
            const Pad a = bind(m.start_pad, m.net_name), b = bind(m.end_pad, m.net_name);
            links.push_back({a, b});
            if (a.part == b.part) continue;
            groups[{a.part, b.part}].push_back(board.parts[a.part].pins[a.pin].local_pos_um);
            groups[{b.part, a.part}].push_back(board.parts[b.part].pins[b.pin].local_pos_um);
        }
        for (const auto& [pair, pads] : groups) {
            const auto [i, j] = pair;
            const auto normal = common_normal(fields[i], pads);
            if (normal.x != 0 || normal.y != 0)
                faces_.push_back({i, j, centre(fields[i]), centre(fields[j]), normal});
        }
    }
}

PlacerCrossingScore PlacerCrossingCost::evaluate(const PlacerBoard& board, const PlacerOptions& options,
                                                 std::vector<PlacerBusCrossings>* report) const {
    PlacerCrossingScore score;
    if (options.crossing_weight > 0 || report) {
        auto position = [&](Pad pad) {
            const auto& part = board.parts.at(pad.part);
            return point_nm(placer_part_pin_world(part, part.pins.at(pad.pin)));
        };
        std::vector<PlacerBusSegment> segments;
        for (std::size_t k = 0; k < buses_.size(); ++k) {
            segments.clear();
            for (const auto& link : buses_[k]) segments.push_back({position(link.a), position(link.b)});
            const auto count = count_placement_crossings(segments);
            if (report) report->at(k).after = static_cast<int>(count);
            score.crossings += count;
        }
    }
    if (options.pin_side_weight > 0) {
        // Accumulate whole microdegrees so the order of parts cannot change a sum.
        std::int64_t microdegrees = 0;
        for (const auto& face : faces_) {
            const auto& part = board.parts.at(face.part);
            const Vec2 toward = world(board.parts.at(face.other), face.other_centre) - world(part, face.centre);
            if (norm(toward) <= kZeroGap) continue;
            const Vec2 normal = world(part, face.normal) - part.pos_um;
            const double angle = std::atan2(std::abs(cross(normal, toward)), dot(normal, toward));
            microdegrees += std::llround(angle * (180e6 / std::numbers::pi));
        }
        score.pin_side_penalty = static_cast<double>(microdegrees) / 1e6;
    }
    return score;
}

}  // namespace kr
