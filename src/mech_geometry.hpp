// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/library_mech_audit.hpp"

#include <cmath>
#include <numbers>

namespace kr::mech {

using V = MechPoint;
constexpr double eps = 1e-9; // mm, for closure and coplanarity
constexpr double radians = std::numbers::pi / 180;

inline V operator+(V a, V b) { return {a.x+b.x, a.y+b.y, a.z+b.z}; }
inline V operator-(V a, V b) { return {a.x-b.x, a.y-b.y, a.z-b.z}; }
inline V operator*(V a, double s) { return {a.x*s, a.y*s, a.z*s}; }
inline double dot(V a, V b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
inline V cross(V a, V b) { return {a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x}; }
inline double length(V v) { return std::sqrt(dot(v,v)); }
inline V unit(V v) { return v * (1 / length(v)); }

struct Face {
    MechFace id;
    V normal;
    std::vector<V> points;
    V next(std::size_t i) const { return points[(i+1) % points.size()]; }
};

struct Solid {
    std::vector<V> points;
    std::vector<Face> faces;
    std::vector<V> directions;
};

std::optional<Solid> solid(const MechAssembly& assembly, std::size_t index);
// If requested, give a closest point on a or a point in the intersection.
MechFinding clearance(const Solid& a, const Solid& b, double limit, V* witness = nullptr);

}  // namespace kr::mech
