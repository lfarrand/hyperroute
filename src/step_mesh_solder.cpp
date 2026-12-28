// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "kr/step_mesh_solder.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <set>
#include <stdexcept>
#include <utility>

namespace kr {
namespace {

Vec3 add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
Vec3 sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 scale(Vec3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
double dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
bool finite(Vec3 p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); }

bool rigid(const StepTransform& t) {
    const Vec3 x{t[0], t[1], t[2]}, y{t[4], t[5], t[6]}, z{t[8], t[9], t[10]};
    constexpr double eps = 1e-8;
    return finite({t[3], t[7], t[11]}) && std::abs(dot(x, x) - 1) < eps &&
           std::abs(dot(y, y) - 1) < eps && std::abs(dot(x, y)) < eps &&
           dot(sub(cross(x, y), z), sub(cross(x, y), z)) < eps * eps;
}

Vec3 world(const StepTransform& t, Vec3 p) {
    return {dot({t[0], t[1], t[2]}, p) + t[3], dot({t[4], t[5], t[6]}, p) + t[7],
            dot({t[8], t[9], t[10]}, p) + t[11]};
}

using Point = std::array<double, 3>;
using Edge = std::pair<Point, Point>;
using Splits = std::map<Edge, Vec3>;

Point key(Vec3 v) {
    if (!finite(v)) throw std::invalid_argument("Non-finite STEP coordinate");
    return {v.x, v.y, v.z};
}

Edge edge(Vec3 a, Vec3 b) {
    const auto x = key(a), y = key(b);
    return x < y ? Edge{x, y} : Edge{y, x};
}

bool inside(const Box3& b, Vec3 p) {
    return p.x >= b.min.x && p.x <= b.max.x && p.y >= b.min.y && p.y <= b.max.y &&
           p.z >= b.min.z && p.z <= b.max.z;
}

Splits focus_edges(const StepPlacement& placement, const StepFocus& focus) {
    const auto& c = focus.camera;
    if (!c.height) throw std::invalid_argument("Empty STEP viewport");
    const double limit = 2 * c.distance_um * std::tan(c.fov_y_deg * std::numbers::pi / 360) *
                         focus.max_edge_pixels / c.height;
    if (!(c.fov_y_deg > 0 && c.fov_y_deg < 180) || !(c.distance_um > 0) ||
        !(limit > 0) || !std::isfinite(limit))
        throw std::invalid_argument("Invalid STEP focus projection");

    Splits splits;
    std::set<std::uint64_t> active;
    std::map<Edge, const StepEdgeSample*> samples;
    for (const auto& s : placement.solid->samples) {
        const auto [it, inserted] = samples.emplace(edge(s.a, s.b), &s);
        if (!finite(s.midpoint) || (!inserted && (it->second->midpoint != s.midpoint ||
                                                   it->second->strip != s.strip)))
            throw std::invalid_argument("Invalid STEP edge samples");
    }
    for (const auto& face : placement.solid->faces) {
        for (const auto& tri : face.triangles) {
            for (int i = 0; i < 3; ++i) {
                const auto a = tri[i], b = tri[(i + 1) % 3];
                if (dot(sub(a, b), sub(a, b)) <= limit * limit) continue;
                const auto e = edge(a, b);
                const auto it = samples.find(e);
                const auto mid = it == samples.end() ? scale(add(a, b), 0.5) : it->second->midpoint;
                if (!inside(focus.box_um, world(placement.transform, mid))) continue;
                splits.emplace(e, mid);
                if (it != samples.end() && it->second->strip) active.insert(it->second->strip);
            }
        }
    }
    // Split the corresponding arcs and diagonals as a unit. Otherwise a curved
    // midpoint can extend past the opposite chord of a narrow chamfer.
    for (const auto& [e, sample] : samples)
        if (active.contains(sample->strip)) splits.emplace(e, sample->midpoint);
    return splits;
}

// Use the same split on both sides, even across a sharp edge. Only the positions
// coincide there. A separate vertex table below owns the normals for each run.
void subdivide(const StepTriangle& t, const Splits& splits, std::vector<StepTriangle>& result) {
    std::array<const Vec3*, 3> mid{};
    int count = 0;
    for (int i = 0; i < 3 && !splits.empty(); ++i) {
        const auto it = splits.find(edge(t[i], t[(i + 1) % 3]));
        if (it != splits.end()) {
            mid[i] = &it->second;
            ++count;
        }
    }
    if (!count) {
        result.push_back(t);
        return;
    }
    const Vec3 parent = cross(sub(t[1], t[0]), sub(t[2], t[0]));
    auto projected_area = [&](Vec3 a, Vec3 b, Vec3 c) {
        return dot(parent, cross(sub(b, a), sub(c, a)));
    };
    auto emit = [&](Vec3 a, Vec3 b, Vec3 c) {
        if (!(projected_area(a, b, c) > 0))
            throw std::invalid_argument("CAD samples fold a STEP triangle");
        result.push_back({a, b, c});
    };
    if (count == 3) {
        for (int i = 0; i < 3; ++i) emit(t[i], *mid[i], *mid[(i + 2) % 3]);
        emit(*mid[0], *mid[1], *mid[2]);
        return;
    }
    // Rotate the triangle so that AB is split and CA is not.
    int i = 0;
    while (!mid[i] || mid[(i + 2) % 3]) ++i;
    const Vec3 a = t[i], b = t[(i + 1) % 3], c = t[(i + 2) % 3], m = *mid[i];
    if (const auto* n = mid[(i + 1) % 3]) {
        emit(m, b, *n);
        // Choose the diagonal with the larger minimum signed area. On the
        // two halves of a curved strip the valid diagonals can be opposite.
        if (std::min(projected_area(a, m, *n), projected_area(a, *n, c)) >=
            std::min(projected_area(a, m, c), projected_area(m, *n, c))) {
            emit(a, m, *n);
            emit(a, *n, c);
        } else {
            emit(a, m, c);
            emit(m, *n, c);
        }
    } else {
        emit(a, m, c);
        emit(m, b, c);
    }
}

void append_run(StepMesh& mesh, bool curved, const std::vector<StepTriangle>& triangles) {
    std::map<Point, std::size_t> local;
    const auto start = mesh.vertices.size();
    for (const auto& t : triangles) {
        const Vec3 n = cross(sub(t[1], t[0]), sub(t[2], t[0]));
        if (!(dot(n, n) > 0)) throw std::invalid_argument("Degenerate STEP triangle");
        auto& indices = mesh.triangles.emplace_back();
        for (int i = 0; i < 3; ++i) {
            auto index = mesh.vertices.size();
            if (curved) index = local.emplace(key(t[i]), index).first->second;
            if (index == mesh.vertices.size()) mesh.vertices.push_back({t[i], {}});
            auto& normal = mesh.vertices[index].normal;
            normal = add(normal, n);  // Area weighted, strictly within this face run.
            indices[i] = index;
        }
    }
    for (auto i = start; i < mesh.vertices.size(); ++i) {
        auto& n = mesh.vertices[i].normal;
        const double length = std::sqrt(dot(n, n));
        if (!(length > 0) || !std::isfinite(length)) throw std::invalid_argument("Invalid STEP normal");
        n = scale(n, 1 / length);
    }
}

// Compare exact local geometry, winding and run boundaries. CAD handles and
// assembly transforms do not identify a prototype. Retain the first copy's order.
using RunKey = std::pair<bool, std::vector<std::array<Point, 3>>>;
using MeshKey = std::pair<std::uint32_t, std::vector<RunKey>>;

StepAssembly assemble(std::span<const StepPlacement> placements, std::size_t budget, const StepFocus* focus) {
    StepAssembly result;
    std::map<MeshKey, std::size_t> prototypes;
    std::map<const StepSolid*, std::size_t> base;
    for (const auto& placement : placements) {
        const auto* solid = placement.solid;
        if (!solid || !rigid(placement.transform)) throw std::invalid_argument("Invalid STEP placement");
        const auto splits = focus ? focus_edges(placement, *focus) : Splits{};
        if (splits.empty() && base.contains(solid)) {
            result.instances.push_back({base.at(solid), placement.transform});
            continue;
        }
        MeshKey id{solid->rgba, {}};
        std::vector<std::vector<StepTriangle>> runs;
        std::size_t count = 0;
        for (const auto& face : solid->faces) {
            auto& triangles = runs.emplace_back();
            for (const auto& t : face.triangles) {
                subdivide(t, splits, triangles);
                if (triangles.size() > budget - count) break;
            }
            count += triangles.size();
            if (count > budget) {
                StepAssembly failure;
                failure.budget_diagnostic = "STEP triangle budget " + std::to_string(budget) +
                    " exceeded by one solid";
                return failure;
            }
            auto& keys = id.second.emplace_back(face.curved, std::vector<std::array<Point, 3>>{}).second;
            for (const auto& t : triangles) {
                std::array<Point, 3> points{key(t[0]), key(t[1]), key(t[2])};
                std::rotate(points.begin(), std::min_element(points.begin(), points.end()), points.end());
                keys.push_back(points);
            }
            std::sort(keys.begin(), keys.end());
        }
        if (!count) throw std::invalid_argument("Empty STEP solid");
        std::sort(id.second.begin(), id.second.end());
        const auto [it, inserted] = prototypes.emplace(std::move(id), result.prototypes.size());
        if (inserted) {
            if (count > budget - result.stored_triangles) {
                StepAssembly failure;
                failure.budget_diagnostic = "STEP triangle budget " + std::to_string(budget) +
                    " exceeded at placement " + std::to_string(result.instances.size() + 1);
                return failure;
            }
            auto& mesh = result.prototypes.emplace_back();
            mesh.rgba = solid->rgba;
            for (std::size_t i = 0; i < runs.size(); ++i)
                append_run(mesh, solid->faces[i].curved, runs[i]);
            result.stored_triangles += count;
        }
        if (splits.empty()) base.emplace(solid, it->second);
        else ++result.refined_instances;
        result.instances.push_back({it->second, placement.transform});
    }
    return result;
}

// Compare all four corners one-to-one. The distance is Euclidean, so two
// independent 20 um offsets already exceed the 25 um registration limit.
using Quad = std::array<Vec3, 4>;
bool matches(const Quad& measured, const Quad& expected) {
    constexpr double tolerance_um = 25;
    std::array<int, 4> order{0, 1, 2, 3};
    do {
        bool ok = true;
        for (int i = 0; i < 4; ++i) {
            const auto delta = sub(measured[order[i]], expected[i]);
            ok = ok && dot(delta, delta) <= tolerance_um * tolerance_um;
        }
        if (ok) return true;
    } while (std::next_permutation(order.begin(), order.end()));
    return false;
}

std::optional<StepMesh> toe(const SolderPad& pad, bool left, const StepTransform& transform) {
    const auto [x0, y0] = pad.min_um;
    const auto [x1, y1] = pad.max_um;
    const double x = pad.terminal_x_um, z = pad.z_um;
    if (!(x0 < x && x < x1 && y0 < y1)) return {};
    const double plane = pad.pad_face.front().z;
    const double wall = pad.terminal_face.front().x;
    double top = plane, end = left ? x1 : x0;
    for (const auto& v : pad.pad_face) {
        if (!finite(v) || v.z != plane) return {};
        end = left ? std::min(v.x, end) : std::max(v.x, end);
    }
    for (const auto& v : pad.terminal_face) {
        if (!finite(v) || v.x != wall) return {};
        top = std::max(top, v.z);
    }
    if (!matches(pad.pad_face, {{{x0, y0, z}, {x1, y0, z}, {x1, y1, z}, {x0, y1, z}}}) ||
        !matches(pad.terminal_face, {{{x, y0, z}, {x, y1, z}, {x, y1, top}, {x, y0, top}}}) ||
        !(top > plane && (left ? end < wall : end > wall))) return {};

    // Extrude a concave quadratic meniscus along the common pad/terminal width.
    double lo = y0, hi = y1;
    for (const auto& face : {pad.pad_face, pad.terminal_face}) {
        const auto [a, b] = std::minmax_element(face.begin(), face.end(),
            [](Vec3 u, Vec3 v) { return u.y < v.y; });
        lo = std::max(lo, a->y);
        hi = std::min(hi, b->y);
    }
    if (!(lo < hi)) return {};
    const double height = std::min(top - plane, std::abs(end - wall));
    auto point = [&](double u, double y) {
        return world(transform, {wall + (end - wall) * u * u, y, plane + height * (1 - u) * (1 - u)});
    };
    const Vec3 a = world(transform, {wall, lo, plane}), b = world(transform, {wall, hi, plane});
    std::vector<StepTriangle> skin, caps;
    auto quad = [](auto& faces, Vec3 p, Vec3 q, Vec3 r, Vec3 s) {
        faces.push_back({p, q, r});
        faces.push_back({p, r, s});
    };
    quad(caps, a, b, point(1, hi), point(1, lo));
    quad(caps, b, a, point(0, lo), point(0, hi));
    constexpr int segments = 6;
    for (int i = 0; i < segments; ++i) {
        const double u = double(i) / segments, v = double(i + 1) / segments;
        quad(skin, point(u, lo), point(v, lo), point(v, hi), point(u, hi));
        caps.push_back({a, point(v, lo), point(u, lo)});
        caps.push_back({b, point(u, hi), point(v, hi)});
    }
    if (left) {
        for (auto& t : skin) std::swap(t[1], t[2]);
        for (auto& t : caps) std::swap(t[1], t[2]);
    }
    StepMesh mesh{0xb9bec4ff, {}, {}};
    append_run(mesh, true, skin);
    append_run(mesh, false, caps);
    return mesh;
}

bool passive(const SolderComponent& part) {
    const auto& ref = part.reference;
    return part.smd && part.pads.size() == 2 && rigid(part.transform) && ref.size() > 1 &&
           (ref.front() == 'R' || ref.front() == 'C') &&
           ref.find_first_not_of("0123456789", 1) == std::string::npos;
}

}  // namespace

StepAssembly build_step_assembly(std::span<const StepPlacement> placements, std::size_t triangle_budget,
                                 const StepFocus* focus) {
    auto result = assemble(placements, triangle_budget, focus);
    if (focus && !result.budget_diagnostic.empty()) {
        auto coarse = assemble(placements, triangle_budget, nullptr);
        if (coarse.budget_diagnostic.empty())
            coarse.budget_diagnostic = result.budget_diagnostic + "; using base detail";
        return coarse;
    }
    return result;
}

void SolderPreview::set_enabled(bool enable, std::span<const SolderComponent> parts) {
    SolderPreview next;
    next.enabled = enable;
    next.accumulation_reset_required = enable != enabled;
    if (enable) {
        for (const auto& part : parts) {
            if (!passive(part)) continue;
            const auto* l = &part.pads[0];
            const auto* r = &part.pads[1];
            if (l->min_um.x > r->min_um.x) std::swap(l, r);
            if (!(l->max_um.x < r->min_um.x)) continue;
            auto left = toe(*l, true, part.transform);
            auto right = toe(*r, false, part.transform);
            if (!left || !right) continue;
            next.meshes.push_back(std::move(*left));
            next.meshes.push_back(std::move(*right));
            ++next.components;
        }
        next.joints = next.meshes.size();
        next.skipped = parts.size() - next.components;
    }
    *this = std::move(next);
}

}  // namespace kr
