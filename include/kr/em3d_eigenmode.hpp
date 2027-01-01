// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <complex>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace kr {
struct ShieldCan;
}

namespace kr::eigenmode {

inline constexpr char schema[] = "kr.em3d.eigenmode";
inline constexpr int schema_version = 1;

enum class Family { TE, TM };
struct Pole {
    double frequency_hz;
    double gamma_hz;  // exp(+j omega t), positive for a decaying mode
    std::complex<double> frequency() const { return {frequency_hz, gamma_hz}; }
    double unloaded_q() const;
};

// Homogeneous, nonmagnetic rectangular resonator, first-order skin loss on all
// six walls.
Pole rectangular(std::array<double, 3> length_m, std::array<int, 3> mnp, Family family,
                 double dk = 1, double sigma_s_m = 5.8e7, double loss_tan = 0);

struct Band {
    std::string name;
    double low_hz, high_hz;
    unsigned harmonics = 1;  // includes the fundamental
};
std::vector<Band> shield_bands(const ShieldCan& shield);

struct Collision {
    std::string band;
    unsigned harmonic;
};

using Vector = std::array<std::complex<double>, 3>;
struct Sample {
    std::array<double, 3> xyz_mm;
    Vector e, h;
};
struct Mode {
    unsigned index;  // stable mode identity across refinement levels
    Pole pole;
    std::vector<double> dielectric_fraction, conductor_fraction;
    std::vector<Sample> slice;
    double residual = 0;  // Absolute value of the backward error.
};
struct Record {
    Mode mode;
    std::optional<double> relative_f, relative_q;
    std::vector<Collision> alerts;
    bool converged = false;
};
struct Report {
    std::vector<Record> modes;
    unsigned rejected_dc = 0;
    bool resolved = false;
};

// Select the lowest count modes above f_min_hz. Zero selects all modes.
// Normalize both fields to their respective peak vector norms with one common
// phase. Missing, lost or unconverged modes keep the report unresolved.
Report evaluate(std::span<const Mode> coarse, std::span<const Mode> fine,
                std::span<const Band> bands = {}, double f_tol = .002, double q_tol = .02,
                double dc_hz = 1, double f_min_hz = 0, std::size_t count = 0);

}  // namespace kr::eigenmode
