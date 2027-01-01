// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/studio_gpu_path_tracer.hpp"
#include <cmath>

namespace kr {
StudioOptics studio_optics(StudioSurface surface);
Vec3 studio_interpolate(Vec3 a, Vec3 b, Vec3 c, double u, double v);
// Splits indexed corners where needed. Authored nonzero normals take precedence.
void studio_smooth(StepMesh& mesh, double crease_deg = 42);

struct StudioModelRoots {
    std::filesystem::path project;
    std::vector<std::filesystem::path> libraries;
    double crease_deg = 42;
    bool solder = true;
    std::size_t triangle_budget = 600000; // Count each placed triangle.
};
// Geometry is shared even when material overrides or markings differ.
// Materials and footprint indices parallel instances, not prototypes.
struct StudioParts {
    StepAssembly assembly;
    std::vector<StudioOptics> materials;
    std::vector<std::size_t> footprints;
    std::vector<std::string> diagnostics;
    std::size_t loaded = 0, fallback = 0, joints = 0;
    void place(std::size_t prototype, const StepTransform& transform, StudioOptics material,
               std::size_t footprint);
    StudioModels models() const;
    StudioModels take_models() &&;
};
StudioParts studio_load_parts(const KiCadPcb& board, const StudioModelRoots& roots = {});

// Apply the inverse transpose to each corner. Normalize after interpolation.
std::array<Vec3, 3> studio_normal_matrix(const StepTransform& transform);
using StudioFace = std::array<StepVertex, 3>;
void studio_faces(const StepMesh&, const StepTransform&, const std::function<void(const StudioFace&)>&);

namespace studio_math {
inline Vec3 add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 mul(Vec3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
inline Vec3 sub(Vec3 a, Vec3 b) { return add(a, mul(b, -1)); }
inline double dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline Vec3 cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline Vec3 unit(Vec3 a) {
    double l = std::sqrt(dot(a, a));
    return l > 0 ? mul(a, 1 / l) : Vec3{0, 0, 1};
}
inline Vec3 point(const StepTransform& t, Vec3 p) {
    auto row = [&](int i) { return t[i] * p.x + t[i + 1] * p.y + t[i + 2] * p.z + t[i + 3]; };
    return {row(0), row(4), row(8)};
}
} // namespace studio_math
} // namespace kr
