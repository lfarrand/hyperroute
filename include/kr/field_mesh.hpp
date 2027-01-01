// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <complex>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "kr/geometry.hpp"

namespace kr {

struct FdtdDebye {
    double delta, tau_s;
};
struct FdtdLorentz {
    double delta, omega_rad_s, gamma_per_s;
};
struct FdtdMedium {
    double infinity = 1;
    std::vector<FdtdDebye> debye{};
    std::vector<FdtdLorentz> lorentz{};
    std::complex<double> at(double hz) const; // exp(+jwt)
};

// The high-frequency limit is the static relative permeability without poles.
struct FieldMagnetic {
    FdtdMedium mu_r{};
    double conductivity = 0; // magnetic conductivity, ohm/m
    bool active() const {
        return mu_r.infinity != 1 || !mu_r.debye.empty() || !mu_r.lorentz.empty() || conductivity != 0;
    }
};

// Use the KiCad axes in micrometres. The top of the first copper layer is at z = 0.
// Positive z points into the board.
struct FieldBody {
    std::string reference, material_source;
    Box bounds;
    double top = 0, bottom = 0, epsilon_r = 1;
    FieldMagnetic magnetic{};
};

struct FieldMeshRequest {
    // Identify the KiCad refill check for this exact input. A saved polygon alone
    // cannot show that the last board edit preceded the last refill.
    std::string refill_source;
    std::string feed;                       // Reference and pad number, for example J1.1.
    std::vector<std::string> returns;       // Each entry is a required net.
    std::vector<std::string> passive_parts; // Only specified two-terminal parts.
    std::vector<FieldBody> bodies;
    std::optional<Box> crop;
    double pitch = 100, fine_pitch = 20, air = 500;
    bool refine = true;
    Vec2 shift; // Fraction of a cell on each axis, in [0, 1).
    double duration_s = 1e-9;
    std::uint64_t max_bytes = 1ULL << 30, max_output_bytes = 1ULL << 30, max_steps = 10000000;
};

struct FieldLayer {
    std::string name, source;
    double top, bottom, epsilon_r, loss_tangent;
    FieldMagnetic magnetic{};
};

struct FieldCell {
    // The conductor covers an xy cell on plane z. A vertical link ends at z + 1.
    std::size_t x, y, z, conductor;
    bool vertical;
};

struct FieldMesh {
    bool pass = false;
    std::string refusal, refill_source;
    Box crop;
    std::optional<Box> review_crop;
    std::optional<Vec2> contact;
    double contact_z = 0;
    std::vector<std::string> ports, feed_nets, omissions, substitutions, conductors;
    std::vector<std::string> conductor_nets; // Same order as conductors. Names can contain spaces.
    std::vector<FieldLayer> layers;
    std::vector<FieldBody> bodies;
    std::vector<std::vector<Vec2>> outlines;
    std::vector<Shape> cutouts;
    std::vector<double> x, y, z;
    std::vector<FieldCell> copper;
    std::vector<FieldCell> terminals; // One sampled contact per port, in port order.
    std::size_t before = 0, after = 0;
    double dx_min = 0, dy_min = 0, dz_min = 0, dt = 0;
    std::uint64_t field_bytes = 0, boundary_bytes = 0, output_bytes = 0, steps = 0;
    std::string to_json() const;
};

// Use the mesh only if pass is true. The preview does not allocate the field arrays.
FieldMesh make_field_mesh(std::string_view board, const FieldMeshRequest& request);

}  // namespace kr
