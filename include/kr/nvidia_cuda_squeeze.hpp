// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace kr::gpu::cq {
enum class Status {
    Ready,
    HardwareAbsent,
    DriverAbsent,
    RuntimeProviderAbsent,
    CapabilityUnsupported,
    ExecutionFailed,
    Accuracy,
    InvalidInput
};

struct CudaCaps {
    Status status = Status::HardwareAbsent;
    int sm = 0;
    bool graphs = false, optix = false, tma = false, cudss = false, amgx = false;
};

CudaCaps probe_cuda();

// Canonical zero-based CSR with strictly increasing columns per row.
struct System {
    std::vector<int> row, col;
    std::vector<double> a, b;
    bool valid() const;
    std::vector<double> residual(std::span<const double> x) const;
    double relative(std::span<const double> defect) const;
};

struct Solution {
    Status status = Status::InvalidInput; // GPU outcome. Empty x means CPU also refused.
    std::vector<double> x;
    double error = 0;
    unsigned iterations = 0;
};

Solution cpu_lu(const System&, Status reason);
Solution verify_solution(const System&, std::vector<double> candidate);
enum class Solver { CuDSS, AmgX, Tensor8 };

// Closed integer rectangles in nm. Indices are stable through same-topology refits.
struct Box {
    std::int64_t left, bottom, right, top;
};

using Bounds = std::array<float, 6>;
using Pair = std::pair<unsigned, unsigned>;

struct Clearance {
    Status status = Status::InvalidInput;
    std::vector<Pair> pairs;
    std::size_t missed = 0; // Raw omissions detected and repaired before publication.
};

using Traverse = std::function<bool(std::span<const Bounds>, bool refit, std::vector<Pair>&)>;

class Broadphase {
    std::vector<Bounds> bounds_;
    Traverse traverse_;
    bool built_ = false;
    Status unavailable_;

public:
    explicit Broadphase(Traverse traverse = {}, Status reason = Status::CapabilityUnsupported)
        : traverse_(std::move(traverse)), unavailable_(reason) {}

    Broadphase(const Broadphase&) = delete;
    Broadphase& operator=(const Broadphase&) = delete;
    Broadphase(Broadphase&&) = default;
    Broadphase& operator=(Broadphase&&) = default;

    Clearance query(std::span<const Box>, std::int64_t distance);

    std::span<const Bounds> bounds() const { return bounds_; }
};

struct Wave {
    std::vector<unsigned> cost;
    unsigned winner = 0;
    Status status = Status::InvalidInput;
};

// Independent backward Euler RC nodes, unit conductance, cubic shunt.
// Drive is timestep-major. Return the final voltages and last L1 Newton defect.
struct Newton {
    std::vector<double> volts;
    double defect = 0;
    Status status = Status::InvalidInput;
};

using Tile = std::array<double, 512>; // 8x8x8 with one-cell halo

// The optional shared object is built from nvidia_cuda_squeeze_kernels.cu.
// Pass a trusted absolute path. No CUDA SDK or runtime needed by the CPU binary.
class Cuda {
    CudaCaps caps_;
    void* module_ = nullptr;
    Status unavailable() const;

public:
    explicit Cuda(const std::string& module = {});
    ~Cuda();
    Cuda(const Cuda&) = delete;
    Cuda& operator=(const Cuda&) = delete;
    Wave route(std::span<const unsigned> initial, unsigned width, unsigned waves) const;
    Newton transient(std::span<const double> drive, unsigned nodes, unsigned iterations) const;
    Status stencil(std::span<const Tile> in, std::span<Tile> out) const;
    Solution solve(const System&, Solver) const;
    // PTX from the same source compiled with -DKR_OPTIX_DEVICE --ptx.
    Broadphase optix(const std::string& ptx) const;
};
} // namespace kr::gpu::cq
