// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <cstddef>
#include <functional>
#include <map>
#include <vector>

#include "kr/field_mesh.hpp"

namespace kr {

// Use the lower node of an edge (E) or the lower corner of a face (H).
// The component number gives the edge direction or the face normal.
struct FdtdSite {
    std::size_t x, y, z;
    enum Component { Ex, Ey, Ez, Hx, Hy, Hz } component;
};

struct FdtdSeed {
    FdtdSite site;
    double value;  // V/m at time 0 or A/m at time -dt/2.
};

struct FdtdResult;
struct FdtdBand;

struct FdtdRequest {
    std::size_t steps = 0, step_limit = 0, check_every = 1, workers = 1;
    double dt = 0;  // Seconds. Zero selects 95% of the vacuum Courant limit.
    // Set the depth in cells at both ends of each axis. Zero selects PEC walls.
    std::array<std::size_t, 3> cpml{};
    // Use a magnetic symmetry plane at each end of this axis for a plane wave.
    std::array<bool, 3> magnetic_symmetry{};
    std::vector<FdtdSeed> initial;
    std::vector<FdtdSite> probes;
    // Zero disables the applicable test. Test decay against the initial energy.
    double decay_fraction = 0, energy_limit_j = 0;
    // Main thread, after each complete step and any port correction. Do not retain the reference.
    std::function<void(const FdtdResult&)> observe{};
};

enum class FdtdStop { duration, step_limit, decay, non_finite, energy_limit };

struct FdtdEnergy {
    std::size_t step;
    double joules;
};

struct FdtdResult {
    FdtdStop stop = FdtdStop::step_limit;
    std::size_t steps = 0;
    double dt = 0, cfl = 0;
    bool complete = false, converged = false;
    std::vector<FdtdEnergy> energy;
    // One trace per probe. Sample zero gives the initial value.
    std::vector<std::vector<double>> traces;
    // Final fields in component order. Use the mesh node counts, x first and fastest.
    // At step n, E is at n*dt and H is at (n-0.5)*dt.
    std::vector<std::array<double, 6>> fields;
};

// Use a mesh that passed its contact checks. Supply a duration in steps and a
// hard step limit. Invalid input throws std::invalid_argument.
FdtdResult solve_fdtd_cpu(const FieldMesh& mesh, const FdtdRequest& request);

namespace detail {
// The solver calls these functions on the main thread. The edge references
// stay valid until the solver returns. Supply the extra stored energy in J.
struct FdtdCoupling {
    // The implicit port solve uses the material update's effective capacitance.
    std::map<double*, double*> gap_capacitances;
    const FdtdBand* dispersion = nullptr;
    virtual ~FdtdCoupling() = default;
    virtual void edge(FdtdSite site, double& field, double length, double area,
                      double capacitance, double loss_capacitance) = 0;
    virtual void prepare(double dt) = 0;
    virtual double after_curl(std::size_t step) = 0;
};
FdtdResult solve_coupled(const FieldMesh&, const FdtdRequest&, FdtdCoupling*);
}  // namespace detail

}  // namespace kr
