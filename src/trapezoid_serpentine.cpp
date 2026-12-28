// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/trapezoid_serpentine.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <utility>

#include "kr/length_match.hpp"
#include "kr/route_tidy.hpp"

namespace kr {
namespace {

constexpr double nm = 0.001;

double snap(double x) { return std::round(x * 1000) / 1000; }
Vec2 snap(Vec2 p) { return {snap(p.x), snap(p.y)}; }

bool representable(Vec2 p) {
    return valid_length_um(std::abs(p.x)) && valid_length_um(std::abs(p.y));
}

struct Edge {
    Vec2 point, inward;

    double distance(Vec2 p) const { return dot(p - point, inward); }
};

struct Window {
    Vec2 axis, normal;
    std::array<Edge, 4> edges;

    explicit Window(const std::array<Vec2, 4>& p) {
        const double sign = cross(p[1] - p[0], p[2] - p[1]) > 0 ? 1 : -1;
        for (int i = 0; i < 4; ++i) {
            const Vec2 d = p[(i + 1) % 4] - p[i];
            if (!representable(p[i]) || !(sign * cross(d, p[(i + 2) % 4] - p[i]) > 0))
                throw std::invalid_argument("Expected four convex corners in perimeter order");
            edges[i] = {p[i], Vec2{-d.y, d.x} * (sign / norm(d))};
        }
        axis = (p[1] - p[0]) * (1 / norm(p[1] - p[0]));
        normal = {-axis.y, axis.x};
    }

    // A convex window contains a whole capsule iff both end discs fit.
    bool contains(Vec2 p, double radius) const {
        for (const auto& edge : edges)
            if (edge.distance(p) <= radius) return false;
        return true;
    }

    double height(Vec2 base, Vec2 direction, double radius) const {
        double limit = 2 * kMaxLengthUm;
        for (const auto& edge : edges) {
            const double rate = -dot(direction, edge.inward);
            if (rate > 0) limit = std::min(limit, (edge.distance(base) - radius - nm) / rate);
        }
        return limit;
    }
};

// Item 312. Combine all plies on the reference side of a microstrip,
// or on both sides of an internal stripline. Never guess a missing rate.
double delay_rate(const Board& board, const KiCadStackup* stack, int layer, double width) {
    if (!stack || !stack->has_stackup || stack->copper_layers.size() != board.layers.size())
        throw std::invalid_argument("Delay requires the board stackup");
    const auto& copper = stack->copper_layers;
    double height = 0, weighted = 0;
    for (int i = std::max(0, layer - 1); i <= layer + 1 && i < static_cast<int>(copper.size()); ++i) {
        if (copper[i].canonical_name != board.layers[i].name)
            throw std::invalid_argument("Stackup layer order differs from the board");
        if (i == layer) continue;
        const auto plies = stack->dielectrics_between(copper[layer].canonical_name, copper[i].canonical_name);
        if (plies.empty()) throw std::invalid_argument("Missing dielectric layer");
        for (const auto* ply : plies) {
            const double h = ply->thickness_um.value_or(0), er = ply->epsilon_r.value_or(0);
            if (!valid_length_um(h) || h == 0 || !(er >= 1) || !std::isfinite(er))
                throw std::invalid_argument("Invalid dielectric thickness or permittivity");
            height += h;
            weighted += h * er;
        }
    }
    const double thickness = copper[layer].thickness_um.value_or(0);
    if (!valid_length_um(thickness) || thickness == 0 || height == 0 || !std::isfinite(weighted))
        throw std::invalid_argument("Incomplete physical stackup");
    const double er = weighted / height;
    return layer == 0 || layer + 1 == static_cast<int>(copper.size())
               ? microstrip_ps_per_mm(width, height, thickness, er)
               : dielectric_ps_per_mm(er);
}

struct Run {
    int net;
    RoutedWire wire;
    bool reversed;
    double start, end, offset;
};

Run straight_run(const Board& board, const RouteResult& routes, const Window& window, int net) {
    if (net < 0 || static_cast<std::size_t>(net) >= board.nets.size())
        throw std::invalid_argument("Unknown serpentine net");
    const auto& route = routes.nets[net];
    if (route.wires.size() != 1 || route.wires.front().pts.size() != 2 ||
        !route.vias.empty() || !route.arcs.empty())
        throw std::invalid_argument("Expected one straight connection per net");
    auto wire = route.wires.front();
    wire.width = snap(wire.width);
    if (wire.layer < 0 || static_cast<std::size_t>(wire.layer) >= board.layers.size() ||
        !valid_length_um(wire.width) || wire.width == 0 || wire.width < board.nets[net].min_width)
        throw std::invalid_argument("Invalid serpentine layer or width");
    Vec2& a = wire.pts[0];
    Vec2& b = wire.pts[1];
    a = snap(a);
    b = snap(b);
    const bool reversed = dot(b - a, window.axis) < 0;
    if (reversed) std::swap(a, b);
    if (!representable(a) || !representable(b) || norm(b - a) < nm ||
        std::abs(dot(b - a, window.normal)) > 2 * nm)
        throw std::invalid_argument("Connection must follow the selected axis");
    const double start = dot(a, window.axis), end = dot(b, window.axis);
    const double offset = dot((a + b) * 0.5, window.normal);
    return {net, std::move(wire), reversed, start, end, offset};
}

double length_um(const RoutedWire& wire) {
    double length = 0;
    for (std::size_t i = 1; i < wire.pts.size(); ++i) length += norm(wire.pts[i] - wire.pts[i - 1]);
    return length;
}

bool legal_turns(const Window& window, const RoutedWire& wire, double gap) {
    const auto& p = wire.pts;
    for (std::size_t i = 0; i < p.size(); ++i) {
        if (!window.contains(p[i], wire.width / 2)) return false;
        if (i == 0) continue;
        if (norm(p[i] - p[i - 1]) <= kZeroGap) return false;
        for (std::size_t j = 1; j + 1 < i; ++j)
            if (dist_segment_segment(p[j - 1], p[j], p[i - 1], p[i]) < wire.width + gap) return false;
    }
    return true;
}

bool legal_pair(const SerpentinePair& pair, const RoutedWire& a, const RoutedWire& b, double rate) {
    const double skew = std::abs(length_um(a) - length_um(b));
    if (skew > pair.max_skew_um || (pair.max_skew_ps && skew * rate / 1000 > *pair.max_skew_ps))
        return false;
    // Corresponding segments interpolate between corresponding vertices.
    // Convexity of distance bounds the gap along both entire legs, including corners.
    for (std::size_t i = 0; i < a.pts.size(); ++i) {
        if (norm(a.pts[i] - b.pts[i]) > pair.max_gap_um + a.width) return false;
        if (!i) continue;
        for (std::size_t j = 1; j < b.pts.size(); ++j)
            if (dist_segment_segment(a.pts[i - 1], a.pts[i], b.pts[j - 1], b.pts[j]) <
                pair.min_gap_um + a.width) return false;
    }
    return true;
}

struct Turn {
    double x, sign, capacity, height;
};

// A parallel offset of a square bend moves its two corners along the axis
// in opposite directions. The shifts cancel over each complete U.
Vec2 foot(const Window& window, const Run& run, double center, double x, double sign) {
    return window.axis * (x - sign * (run.offset - center)) + window.normal * run.offset;
}

RoutedWire make_wire(const Window& window, const Run& run, const std::vector<Turn>& turns,
                     double center, double pitch) {
    RoutedWire wire{run.wire.layer, run.wire.width, {run.wire.pts.front()}};
    for (const auto& turn : turns) {
        const Vec2 a = foot(window, run, center, turn.x, turn.sign);
        const Vec2 b = foot(window, run, center, turn.x + pitch, -turn.sign);
        const Vec2 rise = window.normal * (turn.sign * turn.height);
        wire.pts.insert(wire.pts.end(), {snap(a), snap(a + rise), snap(b + rise), snap(b)});
    }
    wire.pts.push_back(run.wire.pts.back());
    return wire;
}

// A keepout can cut the legal interval in two. Probe down from the requested
// height, then refine the highest legal step to 1 nm. The callback records
// every legal trial and stops the search as soon as both legs meet tolerance.
template<class Probe>
double highest_legal(double limit, const SerpentineReport& report, Probe probe) {
    double high = limit;
    for (int step = 0; step <= 8; ++step) {
        double low = limit * (8 - step) / 8;
        if (probe(low)) {
            while (!report.matched && high - low > nm) {
                const double mid = (low + high) / 2;
                if (probe(mid)) low = mid;
                else high = mid;
            }
            return low;
        }
        high = low;
        if (low == 0) break;
    }
    return -1;
}

std::vector<Turn> layout(const Window& window, const std::vector<Run>& runs, double center,
                         double pitch, double x, int count, double side, bool alternate) {
    std::vector<Turn> turns;
    for (int i = 0; i < count; ++i) {
        Turn turn{x + 2 * pitch * i, side, 2 * kMaxLengthUm, pitch};
        for (const auto& run : runs) {
            const auto a = foot(window, run, center, turn.x, side);
            const auto b = foot(window, run, center, turn.x + pitch, -side);
            for (Vec2 base : {a, b})
                turn.capacity = std::min(turn.capacity,
                    window.height(base, window.normal * side, run.wire.width / 2));
        }
        if (turn.capacity < pitch) return {};
        turns.push_back(turn);
        if (alternate) side = -side;
    }
    return turns;
}

}  // namespace

SerpentineReport fit_trapezoid_serpentine(const Board& board, RouteResult& routes,
                                          const TrapezoidSerpentine& q, const KiCadStackup* stack,
                                          const RouterOptions& options) {
    if (routes.nets.size() != board.nets.size() || !valid_length_um(q.turn_gap_um) ||
        !(q.target > 0) || !std::isfinite(q.target) || !(q.tolerance >= 0) || !std::isfinite(q.tolerance))
        throw std::invalid_argument("Invalid serpentine target, tolerance, gap or route count");
    const Window window(q.corners_um);
    std::vector<Run> runs{straight_run(board, routes, window, q.net)};
    const auto& pair = q.pair;
    if (pair) {
        runs.push_back(straight_run(board, routes, window, pair->mate));
        if (pair->mate == q.net || runs[0].wire.layer != runs[1].wire.layer ||
            runs[0].wire.width != runs[1].wire.width || !valid_length_um(pair->min_gap_um) ||
            !valid_length_um(pair->max_gap_um) || pair->max_gap_um < pair->min_gap_um ||
            !valid_length_um(pair->max_skew_um) ||
            (pair->max_skew_ps && (!std::isfinite(*pair->max_skew_ps) || *pair->max_skew_ps < 0)))
            throw std::invalid_argument("Invalid pair limits or incompatible pair legs");
    }
    const auto& first = runs.front();
    const auto& last = runs.back();
    const bool time = q.unit == SerpentineUnit::Picoseconds;
    const double rate = time || (pair && pair->max_skew_ps)
                            ? delay_rate(board, stack, first.wire.layer, first.wire.width) : 1;
    const double scale = (time ? rate : 1) / 1000;
    SerpentineReport report{q.unit, q.target, q.tolerance, false, {}};
    RouteResult trial = routes;
    double best = -1;
    const double center = (first.offset + last.offset) / 2;
    // Leave room for the offset leg and for independent rounding of both sides.
    const double gap = pair ? std::max(q.turn_gap_um, pair->min_gap_um) : q.turn_gap_um;
    const double pitch = first.wire.width + gap + std::abs(first.offset - last.offset) + 4 * nm;
    auto consider = [&](const std::vector<Turn>& turns) {
        std::vector<SerpentineLeg> legs;
        double shortest = std::numeric_limits<double>::infinity();
        bool matched = true;
        for (const auto& run : runs) {
            auto wire = make_wire(window, run, turns, center, pitch);
            if (!legal_turns(window, wire, q.turn_gap_um)) return false;
            const double value = length_um(wire) * scale;
            shortest = std::min(shortest, value);
            matched = matched && q.within_tolerance(value);
            legs.push_back({run.net, value, std::max(0.0, q.target - value), std::move(wire)});
        }
        if (pair && !legal_pair(*pair, legs[0].candidate, legs[1].candidate, rate)) return false;
        for (std::size_t i = 0; i < runs.size(); ++i) {
            auto& wire = legs[i].candidate;
            if (runs[i].reversed) std::reverse(wire.pts.begin(), wire.pts.end());
            trial.nets[legs[i].net].wires.front() = wire;
        }
        if (!verify_routes(board, trial, options).empty()) return false;
        for (const auto& run : runs)
            if (!route_tidy_connectivity_preserved(board, routes, trial, run.net)) return false;
        if (matched || shortest > best) {
            best = shortest;
            report.legs = std::move(legs);
            report.matched = matched;
            if (matched)
                for (const auto& leg : report.legs)
                    routes.nets[leg.net].wires.front() = std::move(trial.nets[leg.net].wires.front());
        }
        return true;
    };

    consider({});
    const double original = (length_um(first.wire) + length_um(last.wire)) / 2;
    const double needed = (q.target / scale - original) / 2;
    if (report.matched || needed <= 0) return report;
    const double start = std::max(first.start, last.start);
    const double span = std::min(first.end, last.end) - start;
    // As in item 69, bound the search at 32 turns. Pack at either end and
    // in the middle. Clip each turn independently against the inset edges.
    for (int count = 1; count <= 32 && 2 * count * pitch <= span; ++count) {
        if (count * pitch > needed + q.tolerance / (2 * scale) + 4 * count * nm) break;
        for (double placement : {0.5, 0.0, 1.0}) {
            const double x = start + pitch / 2 + placement * (span - 2 * count * pitch);
            for (int pattern = 0; pattern < (count == 1 ? 2 : 4); ++pattern) {
                auto turns = layout(window, runs, center, pitch, x, count,
                                    pattern % 2 == 0 ? 1 : -1, pattern >= 2);
                if (turns.empty()) continue;
                double spare = 0;
                for (const auto& turn : turns) spare += turn.capacity - pitch;
                const double desired = std::clamp(needed - count * pitch, 0.0, spare);
                auto distribute = [&](double extra) {
                    for (auto& turn : turns)
                        turn.height = pitch + (spare > 0 ? extra / spare * (turn.capacity - pitch) : 0);
                };
                const double used = highest_legal(desired, report, [&](double extra) {
                    distribute(extra);
                    return consider(turns);
                });
                if (report.matched) return report;
                if (used < 0 || used == desired || count == 1) continue;
                // A local obstacle need not shorten every other turn.
                distribute(used);
                double remaining = desired - used;
                for (auto& turn : turns) {
                    const double base = turn.height;
                    const double extra = highest_legal(std::min(remaining, turn.capacity - base), report,
                        [&](double rise) {
                            turn.height = base + rise;
                            return consider(turns);
                        });
                    if (report.matched) return report;
                    turn.height = base + std::max(0.0, extra);
                    remaining -= std::max(0.0, extra);
                    if (remaining <= nm) break;
                }
            }
        }
    }
    return report;
}

std::string format_serpentine_report_json(const SerpentineReport& report) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::setprecision(std::numeric_limits<double>::max_digits10)
        << R"({"schema_version":1,"unit":")" << (report.unit == SerpentineUnit::Millimeters ? "mm" : "ps")
        << R"(","target":)" << report.target << R"(,"tolerance":)" << report.tolerance
        << R"(,"matched":)" << std::boolalpha << report.matched << R"(,"legs":[)";
    for (std::size_t i = 0; i < report.legs.size(); ++i) {
        const auto& leg = report.legs[i];
        if (i) out << ',';
        out << R"({"net":)" << leg.net << R"(,"actual":)" << leg.actual
            << R"(,"shortfall":)" << leg.shortfall << '}';
    }
    return out.str() + "]}";
}

}  // namespace kr
