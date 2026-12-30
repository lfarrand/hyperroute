// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/ai_routing_guidance.hpp"

#include "kr/exact_geometry.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <stdexcept>
#include <string_view>
#include <tuple>

namespace kr {
namespace {

using Guide = AiRoutingGuidance;

double blend(double alpha) {
    return std::isfinite(alpha) ? std::clamp(alpha, 0.0, 1.0) : 0.0;
}

double risk(const Guide::Signal& signal, bool& fallback) {
    if (signal.prediction && std::isfinite(*signal.prediction))
        return std::clamp(*signal.prediction, 0.0, 1.0);
    fallback = true;
    const double n = static_cast<double>(signal.demand);
    return n / (n + 1.0);
}

}  // namespace

AiRoutingGuidance::NetOrder AiRoutingGuidance::compute_guided_net_order(
    std::span<const Net> baseline, double alpha) {
    NetOrder result;
    alpha = blend(alpha);
    result.order.reserve(baseline.size());
    const double count = static_cast<double>(baseline.size());
    for (const Net& net : baseline) {
        const double rank = (count - static_cast<double>(result.order.size())) / count;
        const double score = alpha == 0 ? rank : (1 - alpha) * rank + alpha * risk(net.conflict, result.fallback_used);
        result.order.push_back({net.net_id, std::clamp(score, 0.0, 1.0)});
    }
    if (alpha == 0) return result;
    std::sort(result.order.begin(), result.order.end(), [](const Priority& a, const Priority& b) {
        return a.score != b.score ? a.score > b.score : a.net_id < b.net_id;
    });
    for (std::size_t i = 0; i < baseline.size(); ++i)
        if (result.order[i].net_id != baseline[i].net_id) ++result.reordered_nets;
    return result;
}

AiRoutingGuidance::PenaltyGrid AiRoutingGuidance::build_congestion_penalty_grid(
    std::span<const Signal> cells, double alpha, std::size_t top_k) {
    PenaltyGrid grid;
    alpha = blend(alpha);
    grid.multipliers.resize(cells.size(), 1);
    if (alpha == 0) return grid;
    auto& hot = grid.top_hotspot_cells;
    for (std::size_t i = 0; i < cells.size(); ++i) {
        const double cost = 1 + 3 * alpha * risk(cells[i], grid.fallback_used);
        grid.multipliers[i] = cost;
        grid.max_penalty_multiplier = std::max(grid.max_penalty_multiplier, cost);
        if (cost > 1 && top_k != 0) hot.push_back(i);
    }
    const auto k = std::min(top_k, hot.size());
    std::partial_sort(hot.begin(), hot.begin() + k, hot.end(), [&](auto i, auto j) {
        const double a = grid.multipliers[i], b = grid.multipliers[j];
        return a != b ? a > b : i < j;
    });
    hot.resize(k);
    return grid;
}

namespace {

bool valid_edge(const PlacerBoard& board, Guide::Edge edge) {
    const auto valid = [&](Guide::Pad p) {
        return p.part < board.parts.size() && p.pin < board.parts[p.part].pins.size();
    };
    if (!valid(edge.a) || !valid(edge.b)) return false;
    const auto& net = board.parts[edge.a.part].pins[edge.a.pin].net_name;
    return !net.empty() && net == board.parts[edge.b.part].pins[edge.b.pin].net_name;
}

bool valid_pair(const PlacerBoard& board, const Guide::DecouplingPair& pair) {
    const auto [p, g] = pair;
    return valid_edge(board, p) && valid_edge(board, g) && p.a.part != p.b.part &&
           p.a.part == g.a.part && p.b.part == g.b.part &&
           board.parts[p.a.part].pins[p.a.pin].net_name != board.parts[g.a.part].pins[g.a.pin].net_name;
}

Vec2 world(const PlacerBoard& board, Guide::Pad p) {
    const auto& part = board.parts[p.part];
    return placer_part_pin_world(part, part.pins[p.pin]);
}

struct Segment {
    exact::Point a, b;
    std::string_view net;
    bool operator==(const Segment&) const = default;
};

bool crosses(const Segment& a, const Segment& b) {
    return a.net != b.net && exact::crossing(a.a, a.b, b.a, b.b) == exact::Crossing::Cross;
}

// Quantize once at the board's nanometre resolution. Keep sums in nm until reporting.
struct Measurement {
    Guide::Metrics totals{};
    std::vector<std::int64_t> loops_nm;
    std::vector<Segment> segments;
};

std::optional<Measurement> measure(const PlacerBoard& board, std::span<const Guide::Edge> edges,
                                   std::span<const Guide::DecouplingPair> pairs,
                                   const Measurement* baseline, const Guide::PlacementProgress* progress) {
    Measurement result;
    auto& totals = result.totals;
    std::map<std::string_view, Box> nets;
    std::vector<std::vector<exact::Point>> points(board.parts.size());
    for (std::size_t i = 0; i < board.parts.size(); ++i) {
        const auto& part = board.parts[i];
        for (const auto& pin : part.pins) {
            const Vec2 p = placer_part_pin_world(part, pin);
            // Bound before rounding, including overflow in the world transform.
            if (!(std::abs(p.x) <= 1e12 && std::abs(p.y) <= 1e12)) return std::nullopt;
            const exact::Point nm{std::llround(p.x * 1000), std::llround(p.y * 1000)};
            points[i].push_back(nm);
            if (!pin.net_name.empty())
                nets[pin.net_name].add(Vec2{static_cast<double>(nm.x), static_cast<double>(nm.y)});
        }
    }
    double hpwl_nm = 0;
    for (const auto& [name, box] : nets) hpwl_nm += (box.x1 - box.x0) + (box.y1 - box.y0);
    totals.hpwl_mm = hpwl_nm / 1e6;

    const auto point = [&](Guide::Pad p) { return points[p.part][p.pin]; };
    result.segments.reserve(edges.size());
    for (const auto& [a, b] : edges)
        result.segments.push_back({point(a), point(b), board.parts[a.part].pins[a.pin].net_name});

    // Only pairs incident to a changed segment can change their crossing count.
    // If both segments changed, count the pair at its lower index just once.
    const auto& now = result.segments;
    const auto changed = [&](std::size_t i) { return !baseline || now[i] != baseline->segments[i]; };
    if (baseline) totals.crossings = baseline->totals.crossings;
    for (std::size_t i = 0; i < now.size(); ++i) {
        if (progress && progress->cancel) return std::nullopt;
        if (!changed(i)) continue;
        for (std::size_t j = 0; j < now.size(); ++j) {
            if (i == j || (j < i && changed(j))) continue;
            if (baseline && crosses(baseline->segments[i], baseline->segments[j])) --totals.crossings;
            if (crosses(now[i], now[j])) ++totals.crossings;
        }
    }
    const auto distance = [&](Guide::Edge edge) {
        const auto a = point(edge.a), b = point(edge.b);
        return std::abs(a.x - b.x) + std::abs(a.y - b.y);
    };
    double loop_nm = 0;
    for (const auto& pair : pairs) {
        const auto length = distance(pair.power) + distance(pair.ground);
        result.loops_nm.push_back(length);
        loop_nm += static_cast<double>(length);
    }
    totals.loop_distance_mm = loop_nm / 1e6;
    constexpr double nh_per_mm = 0.8;  // Screening estimate for the two unrouted legs.
    totals.loop_inductance_nh = totals.loop_distance_mm * nh_per_mm;
    return result;
}

Guide::Pose pose(const PlacerPart& part) {
    return {part.pos_um, part.angle_deg};
}

bool fits(const PlacerBoard& board, const PlacerPart& part) {
    // Check the courtyard even for connectors allowed to overhang in normal placement.
    PlacerPart envelope;
    const Box a = placer_part_courtyard_world(part);
    // Ghost previews never rely on a side or rule exemption for overlapping boxes.
    for (const auto& other : board.parts) {
        if (&part == &other) continue;
        const Box b = placer_part_courtyard_world(other);
        if (a.x0 < b.x1 && b.x0 < a.x1 && a.y0 < b.y1 && b.y0 < a.y1) return false;
    }
    envelope.local_courtyard_um = a;
    return is_part_on_board(board, envelope) && is_part_on_board(board, part);
}

// Align the two pad midpoints, then slide to each face of the IC courtyard.
// The legality check also considers other footprints, cutouts and keepouts.
std::vector<Vec2> pull_sites(const PlacerBoard& board, const Guide::DecouplingPair& pair,
                             const PlacerOptions& options) {
    const auto& cap = board.parts[pair.power.a.part];
    const auto& ic = board.parts[pair.power.b.part];
    const Box a = placer_part_courtyard_world(cap), b = placer_part_courtyard_world(ic);
    const double gap = placer_pair_gap_um(board, cap, ic, options);
    const auto offset = [&](Guide::Edge e) { return world(board, e.b) - world(board, e.a); };
    const Vec2 aligned = cap.pos_um + (offset(pair.power) + offset(pair.ground)) * 0.5;
    return {{cap.pos_um.x + (b.x0 - a.x1 - gap), aligned.y},
            {cap.pos_um.x + (b.x1 - a.x0 + gap), aligned.y},
            {aligned.x, cap.pos_um.y + (b.y0 - a.y1 - gap)},
            {aligned.x, cap.pos_um.y + (b.y1 - a.y0 + gap)}};
}

}  // namespace

std::vector<AiRoutingGuidance::GhostMove> AiRoutingGuidance::propose_placement_improvements(
    const PlacerBoard& board, std::span<const Edge> ratsnest, std::span<const DecouplingPair> pairs,
    const PlacerOptions& options, PlacementProgress* progress) {
    const auto stopped = [&] { return progress && (progress->cancel || progress->checked >= progress->budget); };
    if (stopped()) return {};
    if (!validate_placer_board(board, options)) return {};
    for (const auto& e : ratsnest)
        if (!valid_edge(board, e)) return {};
    for (const auto& pair : pairs)
        if (!valid_pair(board, pair)) return {};
    const auto initial = measure(board, ratsnest, pairs, nullptr, progress);
    if (!initial) return {};
    const Metrics before = initial->totals;
    const auto movable = classify_movable_mask(board, options.mode);
    PlacerBoard trial = board;
    std::vector<GhostMove> cards;

    // Mutate only the trial poses. A swap is checked once with both parts in place.
    auto consider = [&](Move kind, std::vector<Change> changes, std::optional<std::size_t> target = {}) {
        for (const auto& change : changes) {
            auto& part = trial.parts[change.part];
            part.pos_um = change.after.pos_um;
            part.angle_deg = change.after.angle_deg;
        }
        const auto score = measure(trial, ratsnest, pairs, &*initial, progress);
        if (progress) ++progress->checked;
        const auto improves = [&] {
            if (!score) return false;
            const auto& after = score->totals;
            if (after.hpwl_mm > before.hpwl_mm || after.crossings > before.crossings) return false;
            for (std::size_t i = 0; i < pairs.size(); ++i)
                if (score->loops_nm[i] > initial->loops_nm[i]) return false;
            if (target && score->loops_nm[*target] >= initial->loops_nm[*target]) return false;
            return after.hpwl_mm < before.hpwl_mm || after.crossings < before.crossings ||
                   after.loop_distance_mm < before.loop_distance_mm;
        };
        if (improves() && std::all_of(changes.begin(), changes.end(), [&](const Change& c) {
                return fits(trial, trial.parts[c.part]);
            }) && verify_placement_legality(trial, {}, options, &board).ok) {
            const auto& after = score->totals;
            cards.push_back({kind, changes, before, after, after.hpwl_mm - before.hpwl_mm,
                             after.crossings - before.crossings,
                             after.loop_inductance_nh - before.loop_inductance_nh, 0});
        }
        for (const auto& change : changes) {
            auto& part = trial.parts[change.part];
            part.pos_um = change.before.pos_um;
            part.angle_deg = change.before.angle_deg;
        }
    };

    for (std::size_t i = 0; i < board.parts.size(); ++i) {
        if (stopped()) break;
        if (!movable[i]) continue;
        const auto& a = board.parts[i];
        const auto normalize = [](double angle) {
            const double degrees = std::fmod(angle, 360.0);
            return degrees < 0 ? degrees + 360 : degrees;
        };
        for (const int turn : {90, 180, 270}) {
            if (stopped()) break;
            const double angle = normalize(normalize(a.angle_deg) + turn);
            if (options.quarter_turns_only && std::fmod(angle, 90.0) != 0) continue;
            const auto& allowed = a.allowed_rotations_deg;
            if (!allowed.empty() && std::none_of(allowed.begin(), allowed.end(),
                                                 [&](int deg) { return normalize(deg) == angle; })) continue;
            consider(Move::Rotate, {{i, pose(a), {a.pos_um, angle}}});
        }
        if (a.footprint.empty()) continue;
        for (std::size_t j = i + 1; j < board.parts.size(); ++j) {
            if (stopped()) break;
            const auto& b = board.parts[j];
            if (!movable[j] || a.side != b.side || a.footprint != b.footprint) continue;
            consider(Move::Swap, {{i, pose(a), {b.pos_um, a.angle_deg}},
                                  {j, pose(b), {a.pos_um, b.angle_deg}}});
        }
    }
    for (std::size_t i = 0; i < pairs.size(); ++i) {
        if (stopped()) break;
        const auto cap = pairs[i].power.a.part;
        if (!movable[cap]) continue;
        const auto& a = board.parts[cap];
        for (Vec2 site : pull_sites(board, pairs[i], options)) {
            if (stopped()) break;
            consider(Move::Pull, {{cap, pose(a), {site, a.angle_deg}}}, i);
        }
    }

    if (progress && progress->cancel) return {};
    // Exact ties retain the enumeration order (part, turn, partner, then pair and face).
    std::stable_sort(cards.begin(), cards.end(), [](const GhostMove& a, const GhostMove& b) {
        return std::tie(a.crossing_delta, a.loop_inductance_delta_nh, a.hpwl_delta_mm) <
               std::tie(b.crossing_delta, b.loop_inductance_delta_nh, b.hpwl_delta_mm);
    });
    for (std::size_t i = 0; i < cards.size(); ++i) cards[i].undo_group_id = i + 1;
    return cards;
}

namespace {

std::string number(double value) {
    if (!std::isfinite(value)) throw std::invalid_argument("non-finite ghost move");
    if (value == 0) return "0";
    char buf[64];
    const auto end = std::to_chars(buf, buf + sizeof(buf), value, std::chars_format::general).ptr;
    return {buf, end};
}

std::string metrics_json(const Guide::Metrics& m) {
    return "{\"hpwl_mm\":" + number(m.hpwl_mm) + ",\"crossings\":" + std::to_string(m.crossings) +
           ",\"loop_distance_mm\":" + number(m.loop_distance_mm) +
           ",\"loop_inductance_nh\":" + number(m.loop_inductance_nh) + "}";
}

std::string pose_json(const Guide::Pose& p) {
    return "{\"x_um\":" + number(p.pos_um.x) + ",\"y_um\":" + number(p.pos_um.y) +
           ",\"angle_deg\":" + number(p.angle_deg) + "}";
}

}  // namespace

std::string AiRoutingGuidance::to_json(std::span<const GhostMove> cards) {
    std::string out = "{\"schema_version\":1,\"cards\":[";
    for (const auto& card : cards) {
        if (out.back() != '[') out += ',';
        out += "{\"kind\":\"";
        out += card.kind == Move::Rotate ? "rotate" : card.kind == Move::Pull ? "pull" : "swap";
        out += "\",\"undo_group_id\":" + std::to_string(card.undo_group_id) + ",\"changes\":[";
        for (const auto& c : card.changes) {
            if (out.back() != '[') out += ',';
            out += "{\"part\":" + std::to_string(c.part) + ",\"before\":" + pose_json(c.before) +
                   ",\"after\":" + pose_json(c.after) + "}";
        }
        out += "],\"before\":" + metrics_json(card.before) + ",\"after\":" + metrics_json(card.after) +
               ",\"hpwl_delta_mm\":" + number(card.hpwl_delta_mm) +
               ",\"crossing_delta\":" + std::to_string(card.crossing_delta) +
               ",\"loop_inductance_delta_nh\":" + number(card.loop_inductance_delta_nh) + "}";
    }
    return out + "]}";
}

}  // namespace kr
