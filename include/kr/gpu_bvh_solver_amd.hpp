// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace kr::gpu {
// Round-ended tracks, or circular pads when a == b. All dimensions are
// integer nm. Supply one layer and rule group at a time, excluding own copper.
struct CopperNm {
    int32_t ax, ay, bx, by;
    uint32_t radius;
};
using CopperPair = std::pair<uint32_t, uint32_t>; // query, board
struct ClearanceResult {
    std::string backend = "cpu", device_name = "host", reason;
    std::vector<CopperPair> candidates, violations;
};
// Strictly below clearance violates. Each radius and clearance <= 10^9 nm.
bool violates_clearance(CopperNm a, CopperNm b, uint32_t clearance);
ClearanceResult amd_clearance(std::span<const CopperNm> board, std::span<const CopperNm> queries,
                              uint32_t clearance, bool request_gpu = true);

// Full CSR, unique increasing columns. SPD selects Jacobi PCG, general
// selects right-preconditioned BiCGSTAB. Both require a nonzero diagonal.
struct AmdCsr {
    std::vector<uint32_t> offsets, columns;
    std::vector<double> values;
};
struct AmdSolve {
    std::string backend = "cpu", device_name = "host", precision = "binary64", reason;
    uint32_t iterations = 0;
    double relative_residual = 0, tolerance = 0;
    bool converged = false;
    std::vector<double> x;
};
AmdSolve amd_solve(const AmdCsr&, std::span<const double> rhs, bool spd = true, double tolerance = 1e-12,
                   uint32_t max_iterations = 4096, bool request_gpu = true);

namespace detail {
// Vector slots keep the entire Krylov recurrence on the device. Only
// deterministic partial sums and the solution cross back to the CPU.
enum VectorId { X, R, Shadow, P, V, T, Z, Y, VectorCount };
struct Krylov {
    virtual ~Krylov() = default;
    virtual void combine(VectorId out, double a, VectorId u, double b, VectorId v) = 0;
    virtual void precondition(VectorId out, VectorId u) = 0;
    virtual void multiply(VectorId out, VectorId u) = 0;
    virtual double dot(VectorId u, VectorId v) = 0;
    virtual std::vector<double> solution() = 0;
};
} // namespace detail
} // namespace kr::gpu
