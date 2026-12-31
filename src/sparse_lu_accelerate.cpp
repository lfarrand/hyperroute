// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "sparse_lu_accelerate.hpp"
#include "kr/apple_silicon_cpu_squeeze.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <new>

#if defined(__APPLE__) && defined(KR_SPICE_ACCELERATE)
#include <Availability.h>
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 150500
#define KR_HAS_ACCELERATE_LU 1
#include <Accelerate/Accelerate.h>
#include <cstdlib>
#include <optional>
#include <type_traits>
#endif
#endif

namespace kr {

std::vector<double> spice_schur(const SpiceCsc<double>& a, unsigned ports, std::span<const double> b,
                                std::span<const double> c, std::span<const double> d) {
    const auto k = a.offsets.size() - 1;
    if (!ports || !k || k > SpiceCsc<double>::max_rows || b.size() != std::uint64_t{ports} * k ||
        c.size() != b.size() || d.size() != std::uint64_t{ports} * ports)
        throw std::invalid_argument("SPICE Schur block dimensions");

    // Reuse the sparse factors for each port. Keep A sparse.
    SpiceSparseLU<double> lu;
    std::vector<double> rhs(k), x(b.size());
    for (unsigned j = 0; j < ports; ++j) {
        for (std::size_t i = 0; i < k; ++i) rhs[i] = b[i * ports + j];
        const auto column = lu.solve(a, rhs, j);
        for (std::size_t i = 0; i < k; ++i) x[i * ports + j] = column[i];
    }
    return cq::schur(ports, static_cast<unsigned>(k), d, c, x);
}

AccelerateSupport spice_accelerate_support() {
#ifdef KR_HAS_ACCELERATE_LU
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
    if (__builtin_available(macOS 26.0, *)) return AccelerateSupport::lu26;
#endif
    if (__builtin_available(macOS 15.5, *)) return AccelerateSupport::lu;
#endif
    return AccelerateSupport::unavailable;
}

namespace {
using Clock = std::chrono::steady_clock;

template<class T>
void probe(const SpiceCsc<T>& a, const AccelerateOptions& options, AccelerateStats& stats) {
    if (!options.gate) return;
    const auto start = Clock::now();
    ++stats.probes;
    stats.element_bytes = sizeof(T);
    stats.decision = sparse_solver_dispatch(a.offsets, a.rows, options.planned_reuse, *options.gate);
    stats.probe_seconds += std::chrono::duration<double>(Clock::now()-start).count();
    stats.estimates += stats.decision.elements.has_value();
    if (!stats.decision.candidate()) throw AccelerateStatus::gated;
    if (stats.decision.elements.value_or(0) > options.gate->max_bytes/sizeof(T)) {
        stats.decision.reason = "memory_limit";
        throw AccelerateStatus::gated;
    }
    // Combined scaling and ordering has no pre-numeric memory checkpoint.
    if (options.scaling == AccelerateScaling::hungarian_and_order) {
        stats.decision.reason = "unknown";
        throw AccelerateStatus::gated;
    }
}

// Apply item 572's test to the original, unscaled equation for each column.
template<class T>
void check_column(const SpiceLUStep<T>& step, std::span<const T> rhs, std::span<const T> x,
                  AccelerateStats& stats) {
    const auto start = Clock::now();
    const std::size_t n = rhs.size();
    if (n > SpiceCsc<T>::max_rows) throw AccelerateStatus::solve;
    const auto& a = step.matrix;
    std::vector<T> delta(n);
    std::vector<double> scale(n);
    for (std::size_t i = 0; i < n; ++i) {
        if (!std::isfinite(std::abs(x[i]))) throw AccelerateStatus::nonfinite;
        delta[i] = -rhs[i];
        scale[i] = std::abs(rhs[i]);
    }
    for (std::size_t j = 0; j < n; ++j) {
        for (auto p = a.offsets[j]; p < a.offsets[j+1]; ++p) {
            const auto row = step.transpose ? j : a.rows[p];
            const auto term = a.values[p]*x[step.transpose ? a.rows[p] : j];
            delta[row] += term;
            scale[row] += std::abs(term);
        }
    }
    for (std::size_t r = 0; r < n; ++r) {
        const double absolute = step.voltage_rows.contains(r) ? 1e-9 : 1e-12;
        const double error = std::abs(delta[r])/(absolute+1e-6*scale[r]);
        if (!std::isfinite(scale[r]) || !(error <= 1)) throw AccelerateStatus::residual;
        stats.worst = std::max(stats.worst, error);
    }
    ++stats.verified;
    stats.verify_seconds += std::chrono::duration<double>(Clock::now()-start).count();
}

#ifdef KR_HAS_ACCELERATE_LU
// A null reportError callback permits the framework to trap on an error.
// The callback cannot throw across the C API. Check it after each call.
thread_local bool sparse_error = false;

template<class F>
struct API_AVAILABLE(macos(15.5)) SparseOwner {
    F value;
    explicit SparseOwner(F f) : value(f) {}
    SparseOwner(const SparseOwner&) = delete;
    SparseOwner& operator=(const SparseOwner&) = delete;
    ~SparseOwner() { SparseCleanup(value); }
};

template<class T>
API_AVAILABLE(macos(15.5))
void with_factors(AccelerateOptions options, AccelerateStats& stats, auto run) {
    constexpr bool real = std::is_same_v<T, double>;
    using Matrix = std::conditional_t<real, SparseMatrix_Double, SparseMatrix_Complex_Double>;
    using Dense = std::conditional_t<real, DenseMatrix_Double, DenseMatrix_Complex_Double>;
    using Factor = std::conditional_t<real, SparseOpaqueFactorization_Double,
                                       SparseOpaqueFactorization_Complex_Double>;

    sparse_error = false;
    SparseSymbolicFactorOptions symbolic{SparseDefaultControl, SparseOrderDefault, nullptr, nullptr,
                                         std::malloc, std::free, [](const char*) { sparse_error = true; }};
    SparseNumericFactorOptions numeric{SparseDefaultControl, SparseScalingDefault, nullptr,
                                       0.01, 1e-4*std::numeric_limits<double>::epsilon()};
    if (options.order == AccelerateOrder::amd) symbolic.orderMethod = SparseOrderAMD;
    if (options.order == AccelerateOrder::metis) symbolic.orderMethod = SparseOrderMetis;
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
    if (__builtin_available(macOS 26.0, *)) {
        if (options.order == AccelerateOrder::mt_metis) symbolic.orderMethod = SparseOrderMTMetis;
        if (options.scaling == AccelerateScaling::hungarian)
            numeric.scalingMethod = SparseScalingHungarianScalingOnly;
        if (options.scaling == AccelerateScaling::hungarian_and_order)
            numeric.scalingMethod = SparseScalingHungarianScalingAndOrdering;
    }
#endif
    const bool combined = options.scaling == AccelerateScaling::hungarian_and_order;
    // A circuit can restamp its matrix in place between calls. Keep our own pattern.
    std::vector<long> offsets;
    std::vector<int> rows;
    std::vector<T> values;
    std::optional<SparseOwner<Factor>> factor;
    run([&](const SpiceLUStep<T>& step, std::vector<T>& output) {
        const auto& a = step.matrix;
        const auto n = static_cast<int>(a.offsets.size()-1);
        const bool changed = !factor || !std::ranges::equal(offsets, a.offsets) ||
                             !std::ranges::equal(rows, a.rows);
        if (changed || values != a.values) {
            if (changed) {
                probe(a, options, stats);
                // An empty column is singular. Do not pass null data to Accelerate.
                for (std::size_t j = 1; j < a.offsets.size(); ++j)
                    if (a.offsets[j] == a.offsets[j-1]) throw AccelerateStatus::factor;
            }
            if (changed || combined) factor.reset();
            if (changed) {
                offsets.assign(a.offsets.begin(), a.offsets.end());
                rows.assign(a.rows.begin(), a.rows.end());
            }
            values = a.values;
            Matrix matrix{{n, n, offsets.data(), rows.data(), {}, 1}, values.data()};
            auto start = Clock::now();
            if (combined) {
                ++stats.factorizations;
                ++stats.analyses;
                factor.emplace(SparseFactor(SparseFactorizationLUTPP, matrix, symbolic, numeric));
                stats.combined_seconds += std::chrono::duration<double>(Clock::now()-start).count();
            } else {
                if (changed) {
                    ++stats.analyses;
                    SparseOwner analysis(SparseFactor(SparseFactorizationLUTPP, matrix.structure, symbolic));
                    stats.symbolic_seconds += std::chrono::duration<double>(Clock::now()-start).count();
                    if (sparse_error || analysis.value.status != SparseStatusOK) throw AccelerateStatus::factor;
                    if (options.gate) {
                        const auto& sizes = analysis.value;
                        const auto limit = options.gate->max_bytes/(real ? 1 : 2);
                        if (sizes.factorSize_Double > limit ||
                            sizes.workspaceSize_Double > limit - sizes.factorSize_Double) {
                            // A local resource refusal does not change the structural decision.
                            throw AccelerateStatus::memory_limit;
                        }
                    }
                    ++stats.factorizations;
                    start = Clock::now();
                    factor.emplace(SparseFactor(analysis.value, matrix, numeric));
                } else {
                    ++stats.factorizations;
                    SparseRefactor(matrix, &factor->value, numeric);
                }
                stats.numeric_seconds += std::chrono::duration<double>(Clock::now()-start).count();
            }
            if (sparse_error || factor->value.status != SparseStatusOK) throw AccelerateStatus::factor;
            const auto& sizes = factor->value.symbolicFactorization;
            constexpr std::size_t multiplier = real ? 1 : 2;
            stats.factor_bytes = std::max(stats.factor_bytes, multiplier*sizes.factorSize_Double);
            stats.workspace_bytes = std::max(stats.workspace_bytes, multiplier*sizes.workspaceSize_Double);
        }

        const auto columns = static_cast<int>(step.rhs.size()/n);
        const auto first = output.size();
        output.insert(output.end(), step.rhs.begin(), step.rhs.end());
        Dense b{n, columns, n, {}, output.data()+first};
        const auto start = Clock::now();
        if (step.transpose) {
            SparseOwner view(SparseGetTranspose(factor->value));
            if (sparse_error || view.value.status != SparseStatusOK) throw AccelerateStatus::solve;
            // Solve noise columns separately. Destroy the view before any refactor.
            b.columnCount = 1;
            for (int i = 0; i < columns; ++i) {
                SparseSolve(view.value, b);
                if (sparse_error) throw AccelerateStatus::solve;
                b.data += n;
            }
        } else {
            SparseSolve(factor->value, b);
            if (sparse_error) throw AccelerateStatus::solve;
        }
        stats.solve_seconds += std::chrono::duration<double>(Clock::now()-start).count();
        stats.solves += columns;
    });
}

template<class T>
API_AVAILABLE(macos(15.5))
void run_accelerate(std::span<const SpiceLUStep<T>> steps, AccelerateOptions options,
                    std::vector<T>& output, AccelerateStats& stats) {
    with_factors<T>(options, stats, [&](auto solve) {
        for (const auto& step : steps) solve(step, output);
    });
}
#endif
bool supported(AccelerateSupport support, AccelerateOptions options) {
    return support == AccelerateSupport::lu26 ||
           (support == AccelerateSupport::lu && options.order != AccelerateOrder::mt_metis &&
            options.scaling == AccelerateScaling::standard);
}
}  // namespace

template<class T>
void detail::with_accelerate(AccelerateOptions options, AccelerateStats& stats,
                             const std::function<void(const StepSolver<T>&)>& run) {
#ifdef KR_HAS_ACCELERATE_LU
    if (__builtin_available(macOS 15.5, *)) {
        if (!supported(spice_accelerate_support(), options)) throw AccelerateStatus::unavailable;
        with_factors<T>(options, stats, [&](auto solve) {
            run([&](const SpiceLUStep<T>& step) {
                if (step.rhs.empty() || step.rhs.size()+1 != step.matrix.offsets.size())
                    throw AccelerateStatus::solve;
                std::vector<T> x;
                solve(step, x);
                check_column<T>(step, step.rhs, x, stats);
                return x;
            });
        });
        return;
    }
#endif
    // A portable build can replay the same structural decision.
    if (options.gate) {
        run([&](const SpiceLUStep<T>& step) -> std::vector<T> {
            probe(step.matrix, options, stats);
            throw AccelerateStatus::unavailable;
        });
    }
    throw AccelerateStatus::unavailable;
}

template void detail::with_accelerate<double>(AccelerateOptions, AccelerateStats&,
    const std::function<void(const StepSolver<double>&)>&);
template void detail::with_accelerate<std::complex<double>>(AccelerateOptions, AccelerateStats&,
    const std::function<void(const StepSolver<std::complex<double>>&)>&);

template<class T>
SpiceLUComparison<T> detail::check_spice_accelerate(std::span<const SpiceLUStep<T>> steps,
                                                    AccelerateOptions options, AccelerateSupport support,
                                                    AccelerateTrial<T> run) {
    SpiceLUComparison<T> result;
    for (const auto& step : steps) {
        if (step.matrix.offsets.empty()) throw std::invalid_argument("Invalid SPICE right side");
        const std::size_t n = step.matrix.offsets.size()-1;
        if (!n || n > SpiceCsc<T>::max_rows || step.rhs.empty() || step.rhs.size()%n ||
            step.rhs.size()/n > std::numeric_limits<int>::max())
            throw std::invalid_argument("Invalid SPICE right side");
    }
    const bool available = run != nullptr && supported(support, options);
    if (available || (options.gate && !steps.empty())) {
        try {
            if (!available) {
                probe(steps.front().matrix, options, result.stats);
                throw AccelerateStatus::unavailable;
            }
            run(steps, options, result.trial, result.stats);
            std::span<const T> remaining(result.trial);
            for (const auto& step : steps) {
                const auto n = step.matrix.offsets.size()-1;
                if (remaining.size() < step.rhs.size()) throw AccelerateStatus::solve;
                for (std::size_t i = 0; i < step.rhs.size(); i += n) {
                    check_column<T>(step, std::span(step.rhs).subspan(i, n), remaining.first(n), result.stats);
                    remaining = remaining.subspan(n);
                }
            }
            if (!remaining.empty()) throw AccelerateStatus::solve;
            result.status = AccelerateStatus::accepted;
        } catch (AccelerateStatus error) {
            result.status = error;
        } catch (const std::bad_alloc&) {
            result.status = AccelerateStatus::allocation;
        }
    }
    if (result.status != AccelerateStatus::accepted) std::vector<T>().swap(result.trial);

    // Always start the full reference analysis with fresh portable factors.
    SpiceSparseLU<T> portable;
    for (const auto& step : steps) {
        const auto n = step.matrix.offsets.size()-1;
        for (auto it = step.rhs.begin(); it != step.rhs.end(); it += n) {
            const auto x = portable.solve(step.matrix, {it, it+n}, step.sample, step.voltage_rows, step.transpose);
            result.solution.insert(result.solution.end(), x.begin(), x.end());
        }
    }
    if (result.status == AccelerateStatus::accepted) {
        for (std::size_t i = 0; i < result.solution.size(); ++i) {
            // Bound each sample by the RMS limit, even for large signals.
            const double limit = std::min(1e-3, 1e-9+1e-6*std::abs(result.solution[i]));
            if (std::abs(result.solution[i]-result.trial[i]) > limit) {
                result.trial.clear();
                result.status = AccelerateStatus::mismatch;
                break;
            }
        }
    }
    return result;
}

template<class T>
SpiceLUComparison<T> compare_spice_accelerate(std::span<const SpiceLUStep<T>> steps, AccelerateOptions options) {
    detail::AccelerateTrial<T> run = nullptr;
#ifdef KR_HAS_ACCELERATE_LU
    if (__builtin_available(macOS 15.5, *)) run = run_accelerate<T>;
#endif
    return detail::check_spice_accelerate(steps, options, spice_accelerate_support(), run);
}

using Complex = std::complex<double>;
template SpiceLUComparison<double> detail::check_spice_accelerate(
    std::span<const SpiceLUStep<double>>, AccelerateOptions, AccelerateSupport, AccelerateTrial<double>);
template SpiceLUComparison<Complex> detail::check_spice_accelerate(
    std::span<const SpiceLUStep<Complex>>, AccelerateOptions, AccelerateSupport, AccelerateTrial<Complex>);
template SpiceLUComparison<double> compare_spice_accelerate(std::span<const SpiceLUStep<double>>, AccelerateOptions);
template SpiceLUComparison<Complex> compare_spice_accelerate(std::span<const SpiceLUStep<Complex>>, AccelerateOptions);
}  // namespace kr
