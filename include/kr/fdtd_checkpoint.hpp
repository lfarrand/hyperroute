// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/fdtd_port.hpp"

#include <array>
#include <functional>
#include <string_view>

namespace kr {

using FdtdPosition = std::array<double, 3>;
enum class FdtdQuantity { Ex, Ey, Ez, Hx, Hy, Hz, Kx, Ky };

// Opposite corners in board um. Snap to the nearest Yee samples on the graded
// mesh. Equal corners select a point, one fixed mesh axis selects a slice.
// Components follow the mesh. K is sheet current on horizontal copper (+z normal).
struct FdtdProbeRegion {
    FdtdPosition first, last;
    FdtdQuantity quantity;
    double hz;
};

struct FdtdExperiment {
    FdtdRequest request;
    std::optional<FdtdPort> port;
    Transform to_board;
    std::vector<FdtdProbeRegion> regions;
    std::string board_revision; // Optional identity for inputs outside the mesh.
};

struct FdtdReading {
    FdtdPosition board_um;
    std::complex<double> phasor;
};

struct FdtdView {
    FdtdQuantity quantity;
    double hz;
    std::array<std::size_t, 3> dimensions; // Mesh x varies fastest.
    std::vector<FdtdReading> readings;
    std::string_view units() const;
    std::optional<std::size_t> peak() const;
    std::string vtk() const;
    // p selects the peak, h/l, j/k and [/] move one sample along x, y and z.
    std::size_t navigate(std::size_t cursor, char key) const;
};

struct FdtdRecord {
    FdtdResult run;
    std::optional<FdtdReflection> reflection;
    std::vector<FdtdView> views;
    std::vector<std::string> warnings;
    std::size_t requested_steps = 0;
    bool cancelled = false;
    std::string input_sha256, material_sha256;

    std::string_view reason() const;
    // Smith chart unit disk, real and imaginary parts of valid S11 only.
    std::optional<Vec2> smith(std::size_t bin) const;
    std::string table() const;
};

enum class FdtdAction { start, reopen, resume };
struct FdtdCheckpoint {
    std::filesystem::path file; // Empty permits an in-memory run only.
    std::size_t max_bytes = 1ULL << 30;
    FdtdAction action = FdtdAction::start;
    // Return true to cancel at this full time step. Cancellation saves a resumable record.
    std::function<bool(std::size_t)> cancel{};
};

// Reopen rebuilds the grid and reads the record without taking a time step.
// Resume requires a cancelled record and the same experiment and CPU backend.
FdtdRecord run_fdtd_local(const FieldMesh&, const FdtdExperiment&, const FdtdCheckpoint&);

namespace detail {
// Exchange only dynamic state. Rebuild coefficients and edge references from
// the verified mesh. Never replace the storage to which a drive holds references.
struct FdtdArchive {
    virtual ~FdtdArchive() = default;
    virtual void value(double&) = 0;
    virtual void index(std::size_t&) = 0;
    void complex(std::complex<double>& z) {
        double re = z.real(), im = z.imag();
        value(re);
        value(im);
        z = {re, im};
    }
};

using FdtdHistory = std::function<void(FdtdArchive&)>;
struct FdtdObserver {
    FdtdHistory drive;
    std::function<bool(FdtdResult&, const FdtdHistory&)> restore;
    std::function<bool(const FdtdResult&)> sample;
    std::function<void(FdtdResult&, const FdtdHistory&)> save;
};

FdtdResult observe_cpu(const FieldMesh&, const FdtdRequest&, FdtdCoupling*, FdtdObserver*);
FdtdReflection observe_port(const FieldMesh&, const FdtdRequest&, const FdtdPort&, FdtdObserver*, FdtdResult&);
}  // namespace detail
}  // namespace kr
