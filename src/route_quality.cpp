// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "route_quality.hpp"

#include <algorithm>
#include <cmath>
#include <tuple>
#include <utility>
#include <vector>

namespace kr::detail {
namespace {

struct Segment {
    int layer;
    Vec2 a, b, unit;
    double length, width;
};
using Segments = std::vector<Segment>;
using Point = std::tuple<int, double, double>;
constexpr double sin5 = 0.08715574274765817;
constexpr double cos5 = 0.9961946980917455;

void measure(const Segments& lines, int connections, int vias, bool two_pad, QualityCounts& q) {
    q.connections += connections;
    if (connections > 0) {
        const int bin = vias == 0 ? 0 : vias <= connections ? 1 : vias - connections <= connections ? 2 : 3;
        q.via_bins[bin] += connections;
        if (two_pad && connections == 1) ++q.two_pad_vias[vias];
    }

    // Join separate wire records at their common endpoint. A branch is not a turn.
    std::map<Point, std::vector<Vec2>> joints;
    for (const auto& s : lines) {
        ++q.segments;
        q.length += s.length;
        const double against = s.layer % 2 ? s.unit.x : s.unit.y;
        q.wrong += s.length * against * against;
        joints[{s.layer, s.a.x, s.a.y}].push_back(s.unit);
        joints[{s.layer, s.b.x, s.b.y}].push_back(s.unit * -1);
    }
    for (const auto& [point, arms] : joints) {
        if (arms.size() != 2) continue;
        const double d = dot(arms[0], arms[1]);
        if (d > -cos5) ++q.bends;
        if (std::abs(d) <= sin5) ++q.right;
        if (d > sin5) ++q.acute;
    }
    for (const auto& s : lines) {
        if (s.length > 2 * s.width + kZeroGap) continue;
        const auto& a = joints.at({s.layer, s.a.x, s.a.y});
        const auto& b = joints.at({s.layer, s.b.x, s.b.y});
        if (a.size() != 2 || b.size() != 2) continue;
        const Vec2 u = a[0] + a[1] - s.unit, v = b[0] + b[1] + s.unit;
        if (dot(u, v) <= -cos5 && std::abs(dot(u, s.unit)) < cos5 && std::abs(dot(v, s.unit)) < cos5)
            ++q.jogs;
    }
}

// Union the projections. Two pieces of the other leg can cover the same interval.
double coverage(const Segment& s, const Segments& other, int side) {
    std::vector<std::pair<double, double>> spans;
    for (const auto& t : other) {
        if (s.layer != t.layer || std::abs(cross(s.unit, t.unit)) > 1e-6) continue;
        const double gap = cross(s.unit, t.a - s.a);
        if (std::abs(gap) > 2 * (s.width + t.width) + kZeroGap) continue;
        if (side && gap * side <= 0) continue;
        const double x = dot(s.unit, t.a - s.a), y = dot(s.unit, t.b - s.a);
        const double lo = std::max(0.0, std::min(x, y)), hi = std::min(s.length, std::max(x, y));
        if (lo < hi) spans.emplace_back(lo, hi);
    }
    std::sort(spans.begin(), spans.end());
    double total = 0, end = 0;
    for (auto [lo, hi] : spans) {
        total += std::max(0.0, hi - std::max(lo, end));
        end = std::max(end, hi);
    }
    return std::min(total, s.length);
}

// Count each leg in its own class. For a bus take the side with more overlap.
// Orient horizontal runs to the right and vertical runs up, independent of the file order.
void neighbors(const Segments& leg, const Segments& other, bool bus, QualityCounts& q) {
    double left = 0, right = 0;
    for (const auto& s : leg) {
        if (bus) {
            const double axis = std::abs(s.unit.x) >= std::abs(s.unit.y) ? s.unit.x : s.unit.y;
            const int sign = axis < 0 ? -1 : 1;
            q.bus_length += s.length;
            left += coverage(s, other, sign);
            right += coverage(s, other, -sign);
        } else {
            q.pair_length += s.length;
            q.pair_uncoupled += s.length - coverage(s, other, 0);
        }
    }
    q.bus_ordered += std::max(left, right);
}

}  // namespace

RouteQuality route_quality(const Board& board, const RouteResult& result) {
    RouteQuality out;
    const auto n = std::min(board.nets.size(), result.nets.size());
    std::vector<Segments> lines(n);
    std::vector<QualityCounts*> classes;
    std::map<std::string, std::size_t> names;
    for (std::size_t i = 0; i < n; ++i) {
        const auto& net = board.nets[i];
        const auto& route = result.nets[i];
        const auto& c = net.class_name;
        classes.push_back(&out.classes[c.empty() || c == "kicad_default" ? "Default" : c]);
        names.emplace(net.name, i);
        for (const auto& w : route.wires) {
            for (std::size_t k = 1; k < w.pts.size(); ++k) {
                const Vec2 a = w.pts[k - 1], b = w.pts[k];
                const double len = norm(b - a);
                if (len > 0) lines[i].push_back({w.layer, a, b, (b - a) * (1 / len), len, w.width});
            }
        }
        for (auto* q : {&out.board, classes[i]})
            measure(lines[i], route.connections_routed - route.connections_existing,
                    static_cast<int>(route.vias.size()), net.pads.size() == 2, *q);
    }

    // DSN has no bus or pair declarations. Use the same conservative names as compare_routes.
    for (const auto& [name, i] : names) {
        const auto match = [&](const std::string& mate, bool bus) {
            const auto it = names.find(mate);
            if (it == names.end()) return;
            const auto j = it->second;
            for (auto* q : {&out.board, classes[i]}) neighbors(lines[i], lines[j], bus, *q);
            for (auto* q : {&out.board, classes[j]}) neighbors(lines[j], lines[i], bus, *q);
        };
        if (name.ends_with("_P")) match(name.substr(0, name.size() - 1) + "N", false);
        if (name.ends_with('+')) match(name.substr(0, name.size() - 1) + "-", false);
        const bool bracket = name.ends_with(']');
        const auto end = name.size() - (bracket ? 1 : 0);
        auto start = end;
        while (start && name[start - 1] >= '0' && name[start - 1] <= '9') --start;
        if (!start || start == end || end - start > 9 || (bracket && name[start - 1] != '[')) continue;
        int index = 0;
        for (auto k = start; k < end; ++k) index = 10 * index + (name[k] - '0');
        auto next = std::to_string(index + 1);
        if (next.size() < end - start) next.insert(0, end - start - next.size(), '0');
        match(name.substr(0, start) + next + (bracket ? "]" : ""), true);
    }
    return out;
}

}  // namespace kr::detail
