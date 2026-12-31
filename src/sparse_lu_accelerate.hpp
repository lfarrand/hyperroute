// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/spice_sim.hpp"
#include "sparse_lu.hpp"
#include "sparse_solver_dispatch.hpp"

#include <functional>
#include <span>

namespace kr {

enum class AccelerateSupport { unavailable, lu, lu26 };
enum class AccelerateOrder { automatic, amd, metis, mt_metis };
enum class AccelerateScaling { standard, hungarian, hungarian_and_order };
enum class AccelerateStatus {
    unavailable, accepted, allocation, factor, solve, nonfinite, residual, mismatch, gated, memory_limit
};

struct AccelerateOptions {
    AccelerateOrder order = AccelerateOrder::automatic;
    AccelerateScaling scaling = AccelerateScaling::standard;
    // Leave this empty for the original item 573 comparison.
    std::optional<SparseGate> gate{};
    std::optional<std::size_t> planned_reuse{};
};

// The caller owns each matrix. Pack right sides in column order.
template<class T>
struct SpiceLUStep {
    const SpiceCsc<T>& matrix;
    std::vector<T> rhs;
    std::size_t sample{};
    std::set<std::size_t> voltage_rows{};
    bool transpose{};
};

struct AccelerateStats {
    std::size_t analyses{}, factorizations{}, solves{}, factor_bytes{}, workspace_bytes{};
    SparseDecision decision{};
    std::size_t probes{}, estimates{}, verified{}, element_bytes{};
    double probe_seconds{}, verify_seconds{};
    double symbolic_seconds{}, numeric_seconds{}, combined_seconds{}, solve_seconds{}, worst{};
};

template<class T>
struct SpiceLUComparison {
    std::vector<T> solution;  // Always the full portable analysis.
    std::vector<T> trial;     // Diagnostic only. Empty on rejection.
    AccelerateStatus status = AccelerateStatus::unavailable;
    AccelerateStats stats;
};

AccelerateSupport spice_accelerate_support();

// Form D - C A^-1 B for a real circuit. Store B, C and D in row order.
// A has k rows. D has ports rows and columns. Keep this trial out of route decisions.
std::vector<double> spice_schur(const SpiceCsc<double>& a, unsigned ports, std::span<const double> b,
                                std::span<const double> c, std::span<const double> d);

template<class T>
SpiceLUComparison<T> compare_spice_accelerate(std::span<const SpiceLUStep<T>> steps,
                                              AccelerateOptions options = {});

namespace detail {
// Diagnostic runs only. Each solver advances its own transient history.
// No trial waveform is used by simulate_spice or written to a user report.
template<class T>
using StepSolver = std::function<std::vector<T>(const SpiceLUStep<T>&)>;

template<class T>
void with_accelerate(AccelerateOptions options, AccelerateStats& stats,
                     const std::function<void(const StepSolver<T>&)>& run);

struct CircuitTrial {
    SpiceResult wave;
    AccelerateStats stats;
    SpiceSparseStats portable;
    std::size_t rows{};
    double seconds{}, parse_seconds{}, setup_seconds{}, output_seconds{}, total_seconds{};
    std::size_t bytes{}, parts{}, assemblies{}, rhs_count{}, output_samples{}, planned_reuse{};
    std::optional<TransientRecord> record;
    void plan(std::string_view mode, double dt, double end);
    void assemble(bool restamp) {
        assemblies += restamp;
        ++rhs_count;
    }
};

void run_spice_trial(CircuitTrial& trial, std::string_view deck, const SpiceOptions& options,
                     const AccelerateOptions* accelerate);
CircuitTrial trial_spice_lu(std::string_view deck, const SpiceOptions& options,
                            const AccelerateOptions* accelerate);

enum class SparsePolicy { portable, fixed, dimension, structure };

struct SparseJob {
    CircuitTrial reference;
    AccelerateStats candidate;
    std::string digest;  // Deterministic JSON, without local measurements.
    std::string_view fallback = "none";
    double total_seconds{}, attempt_seconds{}, comparison_seconds{};
    std::string timings;  // Local observations only.
};

SparseJob compare_sparse_job(std::string_view deck, SparsePolicy policy, SparseGate gate = {},
                             const SpiceOptions& options = {},
                             const std::vector<TransientWindow>& windows = {});

// Separate the platform call from the checks so all hosts can exercise rejection.
template<class T>
using AccelerateTrial = void (*)(std::span<const SpiceLUStep<T>>, AccelerateOptions,
                                 std::vector<T>&, AccelerateStats&);

template<class T>
SpiceLUComparison<T> check_spice_accelerate(std::span<const SpiceLUStep<T>> steps,
                                            AccelerateOptions options, AccelerateSupport support,
                                            AccelerateTrial<T> run);
}  // namespace detail
}  // namespace kr
