// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/em3d_sbr.hpp"
#include "kr/em3d_verify.hpp"

namespace kr {
// The export allowlist has no strings, board database, layer or net table.
struct EmLanding {
    EmPoint signal_m{}, return_m{}; // both on the indicated box face
    int normal = 0;                 // outward signed axis, +/-1 through +/-3
    double ohm = 0;
};
struct EmTangents {
    std::array<EmPhasor, 2> j{}, m{}; // cyclic axes following the normal axis
};
struct EmComponent {
    EmPoint low_m{}, high_m{};
    std::array<unsigned, 3> divisions{};
    std::vector<EmLanding> ports;
    std::vector<Em3dSample> samples;
    // Frequency-major then drive port, faces -X,+X,-Y,+Y,-Z,+Z.
    // Uniform face tiles, first cyclic tangent fastest. Unit incident watt.
    std::vector<EmTangents> currents;
};
// Header line is canonical JSON. Binary tables are little-endian doubles,
// complex as (real,imag). Box low/high, landings (signal,return,normal,Z0),
// then Hz and row-major S per frequency, then J0,J1,M0,M1 per tile.
// Final JSON line checks header and payload against accidental edits.
// An unsigned digest does not establish publisher identity.
std::string export_hremcomp(const EmComponent&);
EmComponent import_hremcomp(std::string_view bytes);
// Touchstone S, common real Z0. Comments are discarded.
std::vector<Em3dSample> em_component_snp(std::string_view text, const std::vector<EmLanding>&);
enum class EmHost { fdtd, palace, sbr };
struct EmMount {
    EmHost host;
    std::size_t frequency, drive; // indices into component.samples and component.ports
    EmComponent component;
    std::vector<EmRayTile> source;
    std::string disclosure;
};
EmMount mount_hremcomp(std::string_view bytes, EmHost, EmPoint translation_m, std::size_t frequency,
                       std::size_t drive);
} // namespace kr
