// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/fdtd_port.hpp"
#include "kr/gpu_capability.hpp"

#include <cstdint>
#include <limits>
#include <span>
#include <string_view>

namespace kr {

// Class D experiment. No automatic selection or changes to routing.
enum class FdtdBackend { reference, planes, vulkan, hip, metal, cuda, level_zero };

struct FdtdMaterials;
struct FdtdOptions {
    FdtdBackend backend = FdtdBackend::reference;
    bool separate_cpml = false;
    // Byte limits for the buffers counted by FdtdProfile.
    std::uint64_t host_limit = std::numeric_limits<std::uint64_t>::max();
    std::uint64_t device_limit = std::numeric_limits<std::uint64_t>::max();
    std::string device_name;  // Empty selects the first suitable compute device.
    bool compact_coefficients = true;  // Share identical entries across spans.
    const FdtdMaterials* materials = nullptr; // Borrow for this run. The options select the backend.
};

struct FdtdProfile {
    FdtdBackend backend = FdtdBackend::reference;
    gpu::Device device{};
    std::string precision = "binary64";
    std::vector<std::string> refusals;
    // Field, permittivity, CPML, span and kernel DFT storage in bytes.
    // Excludes mesh, axes, output histories, port circuit and driver internals.
    std::uint64_t peak_host = 0, peak_device = 0, uploaded = 0, downloaded = 0;
    std::size_t spans = 0, vector_pairs = 0;
    double setup_s = 0, transfer_s = 0, update_s = 0, total_s = 0;
    std::size_t vector_quads = 0, coefficients = 0;
};

// Class D qualification only. The caller supplies the two route byte streams.
// No valid bins means that there is no evidence for a pass.
struct FdtdParity {
    std::size_t valid_bins = 0;
    double max_s11_error = 0;
    bool same_physics = true, same_route = true;
    bool accepted() const {
        return valid_bins && max_s11_error <= 0.001 && same_physics && same_route;
    }
};
FdtdParity compare_fdtd(const FdtdReflection&, const FdtdReflection&,
                        std::string_view reference_route, std::string_view candidate_route);

// A refusal returns no result and never substitutes another backend.
// Invalid physical input has the same exceptions as the reference solver.
std::optional<FdtdResult> run_fdtd(const FieldMesh&, const FdtdRequest&, const FdtdOptions&, FdtdProfile&);
std::optional<FdtdReflection> run_fdtd_port(const FieldMesh&, const FdtdRequest&, const FdtdPort&,
                                            const FdtdOptions&, FdtdProfile&);

namespace detail {
std::optional<FdtdResult> run_coupled(const FieldMesh&, const FdtdRequest&, FdtdCoupling*,
                                      const FdtdOptions&, FdtdProfile&);
// Relative to the first node of the span. A zero boundary has no neighbour.
struct Difference {
    static constexpr std::ptrdiff_t zero = std::numeric_limits<std::ptrdiff_t>::max();
    std::ptrdiff_t hi, lo;
    double spacing, a, b;
    bool operator==(const Difference&) const = default;
};

using Phasors = std::array<double, 4>;  // V real, V imaginary, I real, I imaginary.
struct FieldKernel {
    virtual ~FieldKernel() = default;
    virtual void add(std::size_t start, double scale, Difference u, Difference v) = 0;
    virtual void prepare(FdtdResult&, std::size_t bins) = 0;
    virtual double after_drive(FdtdResult&) { return 0; }
    virtual bool impedance_sheet() const { return false; }
    virtual bool material() const { return false; }
    virtual double seed_energy(FdtdResult&, FdtdCoupling*) { return 0; }
    virtual void advance(FdtdResult&) = 0;
    virtual void accumulate(std::span<Phasors>) = 0;
};
FdtdResult solve_kernel(const FieldMesh&, const FdtdRequest&, FdtdCoupling*, FieldKernel*, std::size_t);
FdtdReflection port_kernel(const FieldMesh&, const FdtdRequest&, const FdtdPort&, FieldKernel*);
}  // namespace detail
}  // namespace kr
