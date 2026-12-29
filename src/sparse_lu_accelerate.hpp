// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include "kr/spice_sim.hpp"
#include "sparse_lu.hpp"

#include <functional>
#include <span>

namespace kr {

enum class AccelerateSupport { unavailable, lu, lu26 };
enum class AccelerateOrder { automatic, amd, metis, mt_metis };
enum class AccelerateScaling { standard, hungarian, hungarian_and_order };
enum class AccelerateStatus { unavailable, accepted, allocation, factor, solve, nonfinite, residual, mismatch };

struct AccelerateOptions {
    AccelerateOrder order = AccelerateOrder::automatic;
    AccelerateScaling scaling = AccelerateScaling::standard;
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

template<class T>
SpiceLUComparison<T> compare_spice_accelerate(std::span<const SpiceLUStep<T>> steps,
                                              AccelerateOptions options = {});

namespace detail {
#if defined(KR_SPICE_ACCELERATE) || defined(KR_TEST_SPICE_ACCELERATE)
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
    double seconds{};
};

CircuitTrial trial_spice_lu(std::string_view deck, const SpiceOptions& options,
                            const AccelerateOptions* accelerate);
#endif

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
