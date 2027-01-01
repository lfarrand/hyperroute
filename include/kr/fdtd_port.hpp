// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <complex>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "kr/fdtd_cpu.hpp"

namespace kr {

enum class FdtdLoss { conductivity, debye, djordjevic_sarkar };
enum class FdtdDirection { positive_x, negative_x, positive_y, negative_y };

struct FdtdBand {
    double low_hz, high_hz;
    FdtdLoss model;
    double reference_hz = 0; // Zero selects the arithmetic band centre.
    unsigned poles = 8;
    bool operator==(const FdtdBand&) const = default;
};

// Use exp(+jwt). The imaginary part is negative for a passive dielectric.
std::complex<double> fdtd_permittivity(const FieldLayer&, FdtdBand, double hz);

struct FdtdTerminal {
    std::size_t conductor, z;  // Indices in FieldMesh.
};

struct FdtdLoad {
    // Connect the specified elements in parallel across the gap.
    // Omit R for an open circuit. Set R to zero for an ideal short circuit.
    std::optional<double> ohms;
    double henry = 0, farad = 0;
};

struct FdtdPort {
    FdtdTerminal signal, ground;
    FdtdDirection direction;
    std::size_t plane;  // Node index on the axis of propagation.
    std::vector<std::size_t> strips;  // Node indices on the other horizontal axis.
    double z0;
    FdtdLoad load;
    FdtdBand band;
    std::vector<double> frequencies_hz;
    // Zero selects half the band width for the Gaussian standard deviation.
    double pulse_sigma_hz = 0;
};

struct FdtdStrip {
    std::size_t node;
    std::complex<double> voltage, current;  // Peak phasors. Current goes into the board.
    double accepted_w;
};

enum class FdtdBinState { valid, weak, truncated, power_excess };

struct FdtdBin {
    double hz;
    FdtdBinState state = FdtdBinState::truncated;
    std::vector<FdtdStrip> strips;
    std::complex<double> voltage{}, current{};
    double incident_w = 0, accepted_w = 0;
    std::optional<std::complex<double>> s11{};
};

struct FdtdReflection {
    double z0;
    FdtdBand band;
    std::vector<std::size_t> blocked;
    std::vector<FdtdBin> bins;
    double dt = 0, peak_j = 0, residual_j = 0;
    bool converged = false, impedance_sheet = false;

    std::string json() const;
    void write_s1p(const std::filesystem::path&) const;
};

// Start with zero fields. The port calculation checks energy at each step.
// A weak bin or a failed check prevents export of the sweep.
FdtdReflection solve_fdtd_port(const FieldMesh&, const FdtdRequest&, const FdtdPort&);

}  // namespace kr
