// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once
#include "kr/spice_gpu.hpp"
#include <memory>
#include <stdexcept>

namespace kr::spice {
using Index = std::uint32_t;
using Vec = std::vector<double>;
using Indices = std::vector<Index>;

struct Failure : std::runtime_error {
    SpiceRefusal reason;
    Failure(SpiceRefusal code, const std::string& why) : std::runtime_error(why), reason(code) {}
};

// Symmetric CSR with structural fill. L is the Laplacian of reciprocal inductances.
// A = G + C/dt + dt*L. The Norton history current advances by dt*L*x.
struct Matrix {
    Indices row, col, mirror, diag, order, levels, loads;
    Vec g, c, l;
    double dt;
    Index size() const { return static_cast<Index>(diag.size()); }
};
// One binary64 arena, including CSR indices, factor fill and reduction scratch.
inline std::uint64_t workspace_bytes(const Matrix& a) {
    return (16ull * a.size() + 7ull * a.col.size() + 4ull * a.loads.size() + 5) * sizeof(double);
}
struct Iteration {
    Vec x;
    bool converged = false;
    bool polish = false;
    double charge_error = 0;
};
struct Solver {
    virtual ~Solver() = default;
    virtual Iteration solve(const Vec& drive, const Vec& slope, const Vec& offset, bool first, bool chord,
                            SpiceWaveforms&) = 0;
    virtual void accept() = 0;
};
#ifdef KR_SPICE_VULKAN
std::unique_ptr<Solver> vulkan(const Matrix&, Index iterations, const std::string& device);
#endif
#ifdef KR_SPICE_CUDSS
Vec cudss(const Matrix&, const Vec& values, const Vec& rhs);
#endif
}  // namespace kr::spice
