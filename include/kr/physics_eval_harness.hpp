// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <complex>
#include <optional>
#include <string>
#include <vector>

namespace kr::physics {

enum class Reference { A, B, C };  // Analytic/NAFEMS, published measurement, solver.
enum class Support { point, radius, ring, volume, nodal_max };
enum class Scale { linear, amplitude_db, power_db };

struct Probe {
    Support support = Support::point;
    double extent = 0;  // m (radius/ring), m^3 (volume), zero for point or nodal_max
    std::string location, excitation;
    Reference reference = Reference::A;
    double low_hz = 0, high_hz = 0;
    bool metallic_corner = false;
    bool operator==(const Probe&) const = default;
};

struct Field {
    Probe probe;
    std::complex<double> sample;  // At sample_hz. dB inputs must be real.
    double sample_hz = 0;
};

struct Resonance {
    double reference_hz = 0, observed_hz = 0, linewidth_hz = 0, spacing_hz = 0;
};

struct Refinement {
    double coarse = 0, medium = 0, fine = 0, ratio = 2;
};

struct Convergence {
    double order = 0, uncertainty = 0;  // Absolute Richardson correction.
    bool resolved = false;
};

struct Provenance {
    std::string engine_sha, spec_sha, mesh_sha;
    std::vector<std::string> assumptions, missing;
};

struct Benchmark {
    std::string id, source;  // Cite the publication or identify the solver.
    Field reference, observed;
    Scale scale = Scale::linear;
    std::optional<double> tolerance;  // Relative, linear units.
    std::string tolerance_sha;  // Independently stored before observing Class B.
    Provenance provenance;
    std::optional<Resonance> resonance;
    std::optional<Refinement> refinement;
};

struct Score {
    double raw_error = 0;
    int band = 0;  // 1..4, lower is better
    std::optional<double> displacement_hz, linewidth_fraction;
    std::optional<Convergence> convergence;
    std::vector<std::string> diagnostics;
    bool passed = false;
    std::complex<double> residual{};  // Observed minus reference at the original sample, in linear units.
};

int grade(double relative_error);
Convergence richardson(const Refinement& h);
// spec_sha commits to the frozen reference, source, support and excitation.
// Hash UTF-8 id, LF, lowercase spec_sha, LF, binary64 tolerance in big endian.
std::string tolerance_lock(const std::string& id, const std::string& spec_sha, double tolerance);
// Throws invalid_argument on invalid data. A valid but incomparable sample
// retains its raw band and receives diagnostics instead of a pass.
Score evaluate(const Benchmark& benchmark);

}  // namespace kr::physics
