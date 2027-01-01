// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/em3d_verify.hpp"

#include <span>

namespace kr::optimetrics {

using Point = std::vector<double>;
enum class Backend { fdtd, palace, openems, pypeec };
enum class Design { grid, list, sobol, latin };
enum class Search { pattern, powell, nelder_mead };

struct Axis {
    std::string path;  // e.g. /geometry/0/end/1 or /stackup/1/dk in the exported cutout
    double low, high;
    bool integral = false;  // round to nm before clearance and solve
    double sigma = 0;  // DOE: zero for uniform, otherwise normal about the nominal value
};

struct Study {
    std::string cutout;
    std::vector<Axis> axes;
    Backend backend = Backend::fdtd;
    std::size_t budget = 0;  // Includes failures and the reserved fine replay.
    std::size_t workers = 1;
};

struct Plan {
    Design design;
    std::size_t count = 0;  // DOE draws. Sobol supports up to eight dimensions.
    std::vector<Point> values = {};  // grid: one vector per axis, list: one per trial
    std::uint32_t seed = 0;
};

enum class Status { pass, miss, failed, censored };
struct Evaluation {
    Status status = Status::failed;
    Point objectives = {};  // All minimized, in the same order as the supplied weights.
    std::string reason = {};
    std::uint64_t elements = 0;  // Required for optimization. The fine count must increase.
    bool operator==(const Evaluation&) const = default;
};

struct Trial {
    Point point;
    Evaluation result;
    std::string cutout_sha256 = {};  // Empty if the point could not be bound.
    bool operator==(const Trial&) const = default;
};

// Supply the KiCad clearance oracle for the complete bound candidate. False
// censors the draw before any solver sees it. Both callbacks must be reentrant
// for parallel sweeps. Return failed for solver failures, censored for timeouts.
using Clearance = std::function<bool(std::string_view)>;
using Solve = std::function<Evaluation(Backend, std::string_view, Em3dMesh)>;

// Bind an item 559 adapter to one backend. Audit the run before scoring it.
using Score = std::function<Evaluation(const Em3dRun&)>;
Solve bind_solver(Backend, Em3dCheck, Em3dSolver, Score);

struct Report {
    std::vector<Trial> trials;
    std::string manifest_json, manifest_sha256;
    double yield() const;
};

Report sweep(const Study&, const Plan&, const Clearance&, const Solve&);

struct Optimum {
    std::size_t attempts = 0, solves = 0;
    // Only publish candidates that passed both meshes and both clearance checks.
    std::optional<Trial> verified;
    std::string diagnostic;
};
Optimum optimize(const Study&, Search, const Point& weights, const Clearance&, const Solve&);

using Complex = std::complex<double>;
using Matrix = std::vector<std::vector<Complex>>;

// Reciprocal nondispersive media, exp(+jwt), fixed real port references.
// Each row holds one drive's complex RMS electric field components sampled
// at identical quadrature points, multiplied by sqrt(volume weight) and
// divided by its incident sqrt(watt) wave. Include all three components.
// Modal participation is integral(E.E in region) / integral(eps_c E.E
// everywhere) for a simple closed mode, or the equivalent adjoint quotient
// with full operator normalization. No conjugation in reciprocal products.
struct Nominal {
    Em3dSample sample;
    Matrix fields;
    double eps_r, tan_delta;
    Complex mode_hz, participation;
};
// All regions use the same drives, power normalization and simple mode.
// The field rows can have different lengths in different regions.
struct Region {
    Matrix fields;
    double eps_r, tan_delta;
    Complex participation;
};
struct Response {
    Matrix s;
    Complex mode_hz;
    bool operator==(const Response&) const = default;
};
struct Derivatives {
    Response eps_r, tan_delta;
    bool operator==(const Derivatives&) const = default;
};
// One nominal multiport field solution supplies every matrix entry.
Derivatives adjoint(const Nominal&);

std::vector<Derivatives> adjoint(const Em3dSample&, Complex mode_hz, std::span<const Region>);

struct Radius {
    double eps_r, tan_delta;  // Absolute one-axis limits from independent validation.
};
// Validate both signs of each proposed radius against separate holdouts.
// The callback takes absolute (eps_r, tan_delta). Limits apply to every S
// entry (absolute) and to the complex eigenfrequency (relative).
using MaterialReplay = std::function<Response(double, double)>;
class VerifiedRadius {
public:
    VerifiedRadius() = default;
    Radius limits() const { return radius; }

private:
    Radius radius{};
    double hz{}, eps_r{}, tan_delta{};
    Response nominal;
    Derivatives slopes;
    friend VerifiedRadius verify_radius(const Nominal&, const Derivatives&, Radius,
                                        double, double, const MaterialReplay&);
    friend Response tune(const Nominal&, const Derivatives&, const VerifiedRadius&, double, double);
};
VerifiedRadius verify_radius(const Nominal&, const Derivatives&, Radius,
                             double max_s_error, double max_mode_error, const MaterialReplay&);
// Throws out_of_range outside the verified weighted L1 ball.
Response tune(const Nominal&, const Derivatives&, const VerifiedRadius&, double delta_eps, double delta_loss);

}  // namespace kr::optimetrics
