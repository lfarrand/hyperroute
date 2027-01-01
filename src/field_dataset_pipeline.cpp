// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/field_dataset_pipeline.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <utility>

namespace kr::field {
namespace {
using enum Operation;
constexpr std::array vectors{&Sample::E, &Sample::J, &Sample::u, &Sample::q, &Sample::H, &Sample::B};

void require(bool ok, const char* message) {
    if (!ok) throw std::invalid_argument(message);
}

bool finite(Vec v) {
    return std::ranges::all_of(v, [](double x) { return std::isfinite(x); });
}

} // namespace

void Dataset::include(Vec point) {
    require(finite(point), "field.extent");
    if (!extent) extent = Bounds{point, point};
    for (int d = 0; d < 3; ++d) {
        extent->low[d] = std::min(extent->low[d], point[d]);
        extent->high[d] = std::max(extent->high[d], point[d]);
    }
}

void Dataset::validate() {
    if (samples.empty()) return;
    auto first = samples.front().position;
    Bounds box = extent.value_or(Bounds{first, first});
    require(finite(box.low) && finite(box.high), "field.extent");
    for (const auto& s : samples) {
        require(finite(s.position) && std::isfinite(s.scalar) && std::isfinite(s.weight) && s.weight > 0,
                "field.sample");
        for (auto member : vectors)
            require(finite(s.*member), "field.vector");
        for (int d = 0; d < 3; ++d) {
            if (extent) {
                require(box.low[d] <= s.position[d] && s.position[d] <= box.high[d], "field.outside");
            } else {
                box.low[d] = std::min(box.low[d], s.position[d]);
                box.high[d] = std::max(box.high[d], s.position[d]);
            }
        }
    }
    extent = box;
}

namespace {
Dataset difference(const Dataset& a, const Dataset& b) {
    require(a.extent == b.extent && a.has_j == b.has_j, "field.layout");
    using Key = std::pair<Vec, std::uint32_t>;
    std::map<Key, const Sample*> rhs;
    for (auto& s : b.samples)
        require(rhs.emplace(Key{s.position, s.domain}, &s).second, "field.ambiguous");
    Dataset result = a;
    for (auto& s : result.samples) {
        auto it = rhs.find({s.position, s.domain});
        require(it != rhs.end() && it->second->weight == s.weight, "field.join");
        const auto& t = *it->second;
        s.scalar -= t.scalar;
        for (auto member : vectors)
            for (int d = 0; d < 3; ++d)
                (s.*member)[d] -= (t.*member)[d];
        rhs.erase(it);
    }
    require(rhs.empty(), "field.join");
    return result;
}

Dataset transform(const Node& n, const Dataset& input) {
    const auto axis = n.axis;
    Dataset result;
    result.has_j = input.has_j;
    if (n.op >= cutplane) {
        for (auto& s : input.samples) {
            bool keep = true;
            for (std::size_t d = 0; d < 3; ++d) {
                if ((n.op == cutplane && d != axis) || (n.op == cutline && d == axis)) continue;
                if (std::abs(s.position[d] - n.origin[d]) > n.tolerance) keep = false;
            }
            if (keep) result.samples.push_back(s);
        }
        return result;
    }
    auto box = *input.extent;
    const auto count = n.op == mirror ? 2 : n.copies;
    require(count >= 2 && count <= result.samples.max_size() / input.samples.size(), "field.copies");
    std::size_t separation = 3;
    if (n.op == mirror) {
        const auto plane = n.origin[axis];
        require((box.high[axis] <= plane || box.low[axis] >= plane) &&
                    (box.low[axis] != plane || box.high[axis] != plane),
                "field.mirror_overlap");
        const double lo = box.low[axis], hi = box.high[axis];
        box.low[axis] = std::min(lo, plane + (plane - hi));
        box.high[axis] = std::max(hi, plane + (plane - lo));
    } else if (n.op == periodic_array) {
        // A separating axis for adjacent copies separates all integer multiples.
        for (std::size_t d = 0; d < 3; ++d) {
            const double step = n.origin[d];
            const double width = box.high[d] - box.low[d];
            if (step != 0 && std::abs(step) >= width &&
                (separation == 3 || std::abs(step) > width)) separation = d;
            (step < 0 ? box.low[d] : box.high[d]) += (count - 1) * step;
        }
        require(separation != 3, "field.periodic_overlap");
    } else {
        require(n.parity == 1 || count % 2 == 0, "field.open_sector");
        require(box.low[0] >= 0 && box.low[1] == 0 && box.high[1] == 0, "field.meridian");
        box.low[0] = box.low[1] = -box.high[0];
        box.high[1] = box.high[0];
    }
    require(finite(box.low) && finite(box.high), "field.extent");
    result.extent = box;
    result.samples.reserve(input.samples.size() * count);
    const double angle = 2 * std::numbers::pi / count;
    for (std::size_t i = 0; i < count; ++i) {
        std::set<std::pair<Vec, std::uint32_t>> boundary;
        if (n.op == periodic_array && i) {
            // Check the rounded positions too. A small pitch can vanish at a
            // large coordinate. Only the adjacent face can contain duplicates.
            const double step = n.origin[separation];
            const auto& b = *input.extent;
            const double near_face = step > 0 ? b.low[separation] : b.high[separation];
            const double far_face = step > 0 ? b.high[separation] : b.low[separation];
            const double prev = far_face + (i - 1) * step;
            const double next = near_face + i * step;
            const double end = far_face + i * step;
            require(step > 0 ? next >= prev && end > prev : next <= prev && end < prev,
                    "field.periodic_resolution");
            if (next == prev)
                for (auto& s : std::span(result.samples).last(input.samples.size()))
                    if (s.position[separation] == prev) boundary.emplace(s.position, s.domain);
        }
        // Exact quadrant turns keep zero-tolerance cuts on the coordinate axes.
        double c = 1, t = 0;
        if (n.op == revolve) {
            if ((4 * i) % count == 0) {
                constexpr double cosine[] = {1, 0, -1, 0}, sine[] = {0, 1, 0, -1};
                c = cosine[4 * i / count];
                t = sine[4 * i / count];
            } else {
                c = std::cos(angle * i);
                t = std::sin(angle * i);
            }
        }
        auto rotate = [&](Vec v) -> Vec { return {c * v[0] - t * v[1], t * v[0] + c * v[1], v[2]}; };
        for (auto s : input.samples) {
            if (n.op == mirror && i) {
                require(s.position[axis] != n.origin[axis], "field.copy_overlap");
                s.position[axis] = n.origin[axis] + (n.origin[axis] - s.position[axis]);
                for (auto m : vectors) {
                    const bool axial = m == &Sample::H || m == &Sample::B;
                    for (std::size_t d = 0; d < 3; ++d)
                        (s.*m)[d] *= n.parity * ((d == axis) != axial ? -1 : 1);
                }
            } else if (n.op == periodic_array) {
                for (int d = 0; d < 3; ++d)
                    s.position[d] += i * n.origin[d];
                require(!boundary.contains({s.position, s.domain}), "field.copy_overlap");
            } else if (n.op == revolve) {
                require(s.position[0] > 0, "field.axis_overlap");
                s.weight *= angle * s.position[0];
                s.position = rotate(s.position);
                require(s.position[0] != 0 || s.position[1] != 0, "field.axis_overlap");
                for (auto m : vectors) {
                    s.*m = rotate(s.*m);
                    if (i % 2 && n.parity == -1)
                        for (auto& x : s.*m) x = -x;
                }
            }
            result.samples.push_back(s);
        }
    }
    return result;
}
} // namespace

Dataset evaluate(std::span<const Node> graph, std::size_t output) {
    require(output < graph.size(), "field.output");
    // Sort the whole graph, so even a disconnected cycle is refused. Only
    // materialise the requested ancestry and release parents after last use.
    std::vector<std::vector<std::size_t>> consumers(graph.size());
    std::vector<std::size_t> remaining(graph.size()), order;
    for (std::size_t id = 0; id < graph.size(); ++id) {
        const Node& n = graph[id];
        require(n.op >= solution && n.op <= cutpoint && n.axis < 3 && finite(n.origin) &&
                    (n.parity == 1 || n.parity == -1) && std::isfinite(n.tolerance) && n.tolerance >= 0,
                "field.node");
        require(n.inputs.size() == (n.op == solution          ? 0U
                                    : n.op == difference_join ? 2U
                                                              : 1U),
                "field.arity");
        remaining[id] = n.inputs.size();
        if (n.inputs.empty()) order.push_back(id);
        for (auto parent : n.inputs) {
            require(parent < graph.size() && graph[parent].op < cutplane, "field.dependency");
            consumers[parent].push_back(id);
        }
    }
    for (std::size_t i = 0; i < order.size(); ++i)
        for (auto child : consumers[order[i]])
            if (--remaining[child] == 0) order.push_back(child);
    require(order.size() == graph.size(), "field.cycle");

    std::vector<std::size_t> uses(graph.size());
    uses[output] = 1;
    for (auto it = order.rbegin(); it != order.rend(); ++it)
        if (uses[*it])
            for (auto parent : graph[*it].inputs)
                ++uses[parent];

    std::vector<Dataset> cache(graph.size());
    for (auto id : order) {
        if (!uses[id]) continue;
        const Node& n = graph[id];
        auto& data = cache[id];
        if (n.op == solution) {
            require(!n.source.samples.empty(), "field.empty");
            data = n.source;
        } else if (n.op == difference_join) {
            data = difference(cache[n.inputs[0]], cache[n.inputs[1]]);
        } else {
            data = transform(n, cache[n.inputs.front()]);
        }
        data.validate();
        for (auto parent : n.inputs)
            if (--uses[parent] == 0) cache[parent] = {};
    }
    return std::move(cache[output]);
}

Sweep::Sweep(std::size_t steps, std::size_t width, std::size_t max_field_mb, std::set<std::size_t> pins,
             std::size_t stride)
    : steps_(steps), width_(width) {
    constexpr std::size_t mib = 1U << 20;
    require(steps && width && stride && max_field_mb <= std::numeric_limits<std::size_t>::max() / mib,
            "field.budget");
    const auto slots = max_field_mb * mib / sizeof(Sample) / width;
    auto select = [&](std::size_t i) {
        require(i < steps, "field.pin");
        if (selected_.size() < slots) selected_.insert(i);
    };
    for (auto i : pins)
        select(i);
    select(0);
    select(steps - 1);
    for (std::size_t i = 0; stride < steps - i && selected_.size() < slots; i += stride)
        select(i + stride);
}

void Sweep::residual(double value) {
    require(points_.size() < steps_ && std::isfinite(value) && value >= 0, "field.residual");
    events_.push_back({PlotEvent::Kind::residual, points_.size(), iteration_++, value});
}

void Sweep::append(SweepPoint point, std::span<const Sample> fields) {
    const auto i = points_.size();
    const bool retain = wants_fields();
    require(i < steps_ && (fields.size() == width_ || (!retain && fields.empty())), "field.step");
    require(std::isfinite(point.parameter), "field.parameter");
    if (retain) volumes_.try_emplace(i, fields.begin(), fields.end());
    points_.push_back(std::move(point));
    events_.push_back({PlotEvent::Kind::step, i, iteration_, 0, points_.back().parameter, retain});
    iteration_ = 0;
}

std::span<const PlotEvent> Sweep::events(std::size_t cursor) const {
    require(cursor <= events_.size(), "field.cursor");
    return std::span(events_).subspan(cursor);
}

std::vector<std::size_t> track_modes(std::span<const Mode> previous, std::span<const Mode> current) {
    const auto n = previous.size();
    require(n && n == current.size(), "field.mode_count");
    auto normalize = [&](std::span<const Mode> modes) {
        std::vector<Mode> unit(modes.begin(), modes.end());
        for (auto& mode : unit) {
            require(mode.size() == previous.front().size(), "field.mode_shape");
            double length = 0;
            for (auto x : mode)
                length = std::hypot(length, std::abs(x));
            require(length > 0 && std::isfinite(length), "field.mode_norm");
            for (auto& x : mode)
                x /= length;
        }
        return unit;
    };
    const auto a = normalize(previous), b = normalize(current);
    std::vector<std::vector<double>> cost(n + 1, std::vector<double>(n + 1));
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = 0; j < n; ++j) {
            std::complex<double> inner{};
            for (std::size_t k = 0; k < a[i].size(); ++k)
                inner += std::conj(a[i][k]) * b[j][k];
            cost[i + 1][j + 1] = 1 - std::norm(inner);
        }
    }

    // Hungarian assignment with column zero anchoring each augmenting
    // path. Strict comparisons break equal-cost ties by ascending index.
    std::vector<double> row(n + 1), col(n + 1);
    std::vector<std::size_t> owner(n + 1), parent(n + 1), result(n);
    for (std::size_t i = 1; i <= n; ++i) {
        owner[0] = i;
        std::size_t j = 0;
        std::vector<double> slack(n + 1, std::numeric_limits<double>::infinity());
        std::vector<bool> visited(n + 1);
        do {
            visited[j] = true;
            auto r = owner[j];
            std::size_t next = 0;
            for (std::size_t k = 1; k <= n; ++k) {
                if (visited[k]) continue;
                const double reduced = cost[r][k] - row[r] - col[k];
                if (reduced < slack[k]) {
                    slack[k] = reduced;
                    parent[k] = j;
                }
                if (slack[k] < slack[next]) next = k;
            }
            const double step = slack[next];
            for (std::size_t k = 0; k <= n; ++k) {
                if (visited[k]) {
                    row[owner[k]] += step;
                    col[k] -= step;
                } else {
                    slack[k] -= step;
                }
            }
            j = next;
        } while (owner[j]);
        do {
            owner[j] = owner[parent[j]];
            j = parent[j];
        } while (j);
    }
    for (std::size_t j = 1; j <= n; ++j)
        result[owner[j] - 1] = j - 1;
    return result;
}
} // namespace kr::field
