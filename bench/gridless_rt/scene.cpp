// SPDX-License-Identifier: AGPL-3.0-or-later
#include "scene.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <fstream>
#include <limits>
#include <numeric>
#include <sstream>
#include <stdexcept>

namespace {
size_t stride(const Scene& s) { return (s.boxes.size() + 31) / 32; }

size_t mask_size(const Scene& s) {
    const auto words = stride(s);
    if (words && s.rays.size() > std::vector<uint32_t>().max_size() / words)
        throw std::length_error("query mask too large");
    return s.rays.size() * words;
}

bool blocks(const ReplayCapsule& q, const ReplayCapsule& o) {
    if (std::max(q.first_layer, q.last_layer) < std::min(o.first_layer, o.last_layer) ||
        std::max(o.first_layer, o.last_layer) < std::min(q.first_layer, q.last_layer)) return false;
    return kr::dist_segment_segment(q.a, q.b, o.a, o.b) <= double(q.radius) + o.radius;
}

Box unite(Box a, const Box& b) {
    for (int d = 0; d < 3; ++d) {
        a.lo[d] = std::min(a.lo[d], b.lo[d]);
        a.hi[d] = std::max(a.hi[d], b.hi[d]);
    }
    return a;
}

// A median split bounds stack depth even for coincident boxes. ID breaks centroid ties.
int32_t build(Scene& s, std::vector<int32_t>& ids, size_t begin, size_t end) {
    int32_t index = static_cast<int32_t>(s.nodes.size());
    Box bounds = s.boxes[ids[begin]];
    for (size_t i = begin + 1; i < end; ++i) bounds = unite(bounds, s.boxes[ids[i]]);
    s.nodes.push_back({bounds, {-1, -1, -1, 0}});
    if (end - begin == 1) {
        s.nodes[index].meta[2] = ids[begin];
        return index;
    }
    int axis = 0;
    for (int d = 1; d < 3; ++d)
        if (bounds.hi[d] - bounds.lo[d] > bounds.hi[axis] - bounds.lo[axis]) axis = d;
    auto middle = begin + (end - begin) / 2;
    std::nth_element(ids.begin() + begin, ids.begin() + middle, ids.begin() + end,
        [&](int32_t a, int32_t b) {
            const auto ca = s.boxes[a].lo[axis] + s.boxes[a].hi[axis];
            const auto cb = s.boxes[b].lo[axis] + s.boxes[b].hi[axis];
            return ca == cb ? a < b : ca < cb;
        });
    s.nodes[index].meta[0] = build(s, ids, begin, middle);
    s.nodes[index].meta[1] = build(s, ids, middle, end);
    return index;
}

bool hits(const Ray& ray, const Box& box) {
    float enter = 0.0f, leave = 1.0f;
    for (int d = 0; d < 3; ++d) {
        const auto origin = ray.origin[d], delta = ray.delta[d];
        if (delta == 0) {
            if (origin < box.lo[d] || origin > box.hi[d]) return false;
        } else {
            auto a = (box.lo[d] - origin) / delta, b = (box.hi[d] - origin) / delta;
            if (a > b) std::swap(a, b);
            enter = std::max(enter, a);
            leave = std::min(leave, b);
            if (enter > leave) return false;
        }
    }
    return true;
}
} // namespace

Scene load_scene(const std::string& path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("cannot open replay: " + path);
    Scene s;
    std::string line;
    size_t lineno = 0;
    int32_t max_radius = 0;
    double extent = 1.0;
    while (std::getline(input, line)) {
        ++lineno;
        auto comment = line.find('#');
        if (comment != std::string::npos) line.resize(comment);
        std::istringstream row(line);
        char kind;
        if (!(row >> kind)) continue;
        int32_t ax, ay, bx, by, radius, l0, l1;
        std::string extra;
        if ((kind != 'Q' && kind != 'O') || !(row >> ax >> ay >> bx >> by >> radius >> l0 >> l1) ||
            row >> extra || radius < 0 || l0 < 0 || l1 < 0 || l0 > 63 || l1 > 63 ||
            (kind == 'Q' && l0 != l1 && (ax != bx || ay != by)))
            throw std::runtime_error(path + ":" + std::to_string(lineno) + ": invalid replay row");
        ReplayCapsule shape{{double(ax), double(ay)}, {double(bx), double(by)}, radius, l0, l1};
        for (double coord : {shape.a.x, shape.b.x, shape.a.y, shape.b.y})
            extent = std::max(extent, std::abs(coord) + radius);
        if (kind == 'O') {
            s.obstacles.push_back(shape);
        } else {
            s.queries.push_back(shape);
            max_radius = std::max(max_radius, radius);
            Ray ray{{float(ax), float(ay), float(l0), 0},
                    {float(double(bx) - ax), float(double(by) - ay), float(l1 - l0), 0}};
            // Give point queries a nonzero RT direction within their layer slab.
            if (ax == bx && ay == by && l0 == l1) ray.delta[2] = 0.125f;
            s.rays.push_back(ray);
        }
    }
    if (input.bad()) throw std::runtime_error("cannot finish reading replay: " + path);
    if (s.obstacles.empty() || s.queries.empty()) throw std::runtime_error("empty replay: " + path);
    if (s.obstacles.size() > (size_t(std::numeric_limits<int32_t>::max()) + 1) / 2)
        throw std::length_error("too many BVH nodes");

    // Cover float rounding in the origin, direction, box bounds and slab test.
    // Use a scene-wide scale so cancellation at the far end of a long ray is covered.
    const double guard = std::max(0.001, 16 * std::numeric_limits<float>::epsilon() * extent);
    for (const auto& o : s.obstacles) {
        const double pad = double(o.radius) + max_radius + guard;
        s.boxes.push_back({{float(std::min(o.a.x, o.b.x) - pad), float(std::min(o.a.y, o.b.y) - pad),
                            float(std::min(o.first_layer, o.last_layer)) - 0.25f, 0},
                           {float(std::max(o.a.x, o.b.x) + pad), float(std::max(o.a.y, o.b.y) + pad),
                            float(std::max(o.first_layer, o.last_layer)) + 0.25f, 0}});
    }
    const auto start = std::chrono::steady_clock::now();
    std::vector<int32_t> ids(s.boxes.size());
    std::iota(ids.begin(), ids.end(), 0);
    s.nodes.reserve(2 * ids.size() - 1);
    build(s, ids, 0, ids.size());
    s.bvh_build_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    return s;
}

std::vector<uint32_t> cpu_masks(const Scene& s) {
    const auto words = stride(s);
    std::vector<uint32_t> masks(mask_size(s));
    for (size_t q = 0; q < s.rays.size(); ++q) {
        // The median split and int32 node limit bound the depth to 31.
        int32_t stack[32] = {0};
        size_t top = 1;
        while (top) {
            const auto& n = s.nodes[stack[--top]];
            if (!hits(s.rays[q], n.box)) continue;
            if (n.meta[2] >= 0) {
                const auto id = size_t(n.meta[2]);
                masks[q * words + id / 32] |= uint32_t(1) << (id % 32);
            } else {
                stack[top++] = n.meta[0];
                stack[top++] = n.meta[1];
            }
        }
    }
    return masks;
}

std::vector<uint32_t> oracle_masks(const Scene& s) {
    const auto words = stride(s);
    std::vector<uint32_t> masks(mask_size(s));
    for (size_t q = 0; q < s.queries.size(); ++q)
        for (size_t i = 0; i < s.obstacles.size(); ++i)
            if (blocks(s.queries[q], s.obstacles[i]))
                masks[q * words + i / 32] |= uint32_t(1) << (i % 32);
    return masks;
}

std::vector<uint32_t> refine(const Scene& s, const std::vector<uint32_t>& candidates) {
    const auto words = stride(s);
    if (candidates.size() != mask_size(s)) throw std::invalid_argument("wrong candidate mask size");
    std::vector<uint32_t> masks(candidates.size());
    for (size_t q = 0; q < s.queries.size(); ++q) {
        for (size_t w = 0; w < words; ++w) {
            const size_t index = q * words + w;
            for (auto bits = candidates[index]; bits; bits &= bits - 1) {
                const auto bit = std::countr_zero(bits);
                const size_t id = 32 * w + bit;
                if (id >= s.obstacles.size()) throw std::out_of_range("invalid candidate ID");
                if (blocks(s.queries[q], s.obstacles[id])) masks[index] |= uint32_t(1) << bit;
            }
        }
    }
    return masks;
}
