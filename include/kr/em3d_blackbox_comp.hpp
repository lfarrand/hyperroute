// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/em3d_sbr.hpp"
#include "kr/em3d_verify.hpp"
#include "kr/fdtd_cpu.hpp"
#include "kr/ip_export_redactor.hpp"

namespace kr {
// Export only the outer box, terminal planes, network and current tables.
struct EmLanding {
    EmPoint signal_m{}, return_m{}; // both on the indicated box face
    int normal = 0;                 // outward signed axis, +/-1 through +/-3
    double ohm = 0;
};
struct EmTangents {
    std::array<EmPhasor, 2> j{}, m{}; // cyclic axes following the normal axis
};
// Use the same JSON object in each archive and each mounted result.
inline constexpr std::string_view em_disclosure =
    R"({"outer_boundary_re-scattering":"omitted","radiative_port_feedback":"omitted","source":"one-way"})";

struct EmComponent {
    EmPoint low_m{}, high_m{};
    std::array<unsigned, 3> divisions{};
    std::vector<EmLanding> ports;
    std::vector<Em3dSample> samples;
    // Frequency-major then drive port, faces -X,+X,-Y,+Y,-Z,+Z.
    // Uniform face tiles, first cyclic tangent fastest. Unit incident watt.
    std::vector<EmTangents> currents;
    std::string disclosure{em_disclosure};
};
// Header line is canonical JSON. Binary tables are little-endian doubles,
// complex as (real,imag). Box low/high, landings (signal,return,normal,Z0),
// then Hz and row-major S per frequency, then J0,J1,M0,M1 per tile.
// Final JSON line checks header and payload against accidental edits.
// An unsigned digest does not establish publisher identity.
// Keep the restricted names and polygons local. Use the same policy for both checks.
std::string export_hremcomp(const EmComponent&, const disclosure::Manifest& = {});
EmComponent import_hremcomp(std::string_view bytes, const disclosure::Manifest& = {});
// Touchstone S, common real Z0. Comments are discarded.
std::vector<Em3dSample> em_component_snp(std::string_view text, const std::vector<EmLanding>&);
// Recover a Touchstone 1 RI file with the same samples and port order.
std::string em_component_touchstone(std::string_view bytes, const disclosure::Manifest& = {});
enum class EmHost { fdtd, palace, sbr };
struct EmMount {
    EmHost host;
    std::size_t frequency, drive; // indices into component.samples and component.ports
    EmComponent component;
    std::vector<EmRayTile> source;
    std::string disclosure;
};
EmMount mount_hremcomp(std::string_view bytes, EmHost, EmPoint translation_m, std::size_t frequency,
                       std::size_t drive, const disclosure::Manifest& = {});

// Supply archive bytes at the solver boundary. Each solver checks them before use.
struct EmPlacement {
    std::string_view archive;
    EmPoint translation_m{};
    std::size_t frequency = 0, drive = 0;
    disclosure::Manifest restricted{};
};

// Align the tile edges with mesh nodes. Use peak phasors with exp(+jwt).
FdtdResult solve_hremcomp_fdtd(const EmPlacement&, const FieldMesh&, const FdtdRequest&);
EmSbrResult solve_hremcomp_sbr(const EmPlacement&, EmSbrScene);

// Connect Palace port 2 to the selected landing. Drive port 1 with one watt.
// Terminate the other component ports in their reference impedances.
struct EmPalaceResponse {
    std::string_view disclosure{em_disclosure};
    EmPhasor incident, reflection;
    std::vector<EmPhasor> outgoing;
    std::vector<EmRayTile> source;
};
EmPalaceResponse solve_hremcomp_palace(const EmPlacement&, std::string_view manifest_json,
                                       std::string_view fine_s2p);
} // namespace kr
