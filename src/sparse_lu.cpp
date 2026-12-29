// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "sparse_lu.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <queue>
#include <string>

namespace kr {
namespace {
// Ordinary simulations never consult the clock.
class PhaseTimer {
    using Clock = std::chrono::steady_clock;
    double* seconds;
    Clock::time_point start{};
public:
    PhaseTimer(bool enabled, double& total) : seconds(enabled ? &total : nullptr) {
        if (seconds) start = Clock::now();
    }
    ~PhaseTimer() {
        if (seconds) *seconds += std::chrono::duration<double>(Clock::now()-start).count();
    }
};

struct SpicePivotError {
    const char* reason;
    std::size_t row;
};
}  // namespace

template<class T>
void SpiceSparseLU<T>::analyze(const SpiceCsc<T>& a) {
    ++stats_.analyses;
    stats_.nonzeros = std::max(stats_.nonzeros, a.rows.size());
    offsets_ = a.offsets;
    rows_ = a.rows;
    coefficients_.clear();
    // PEX lists all resistors before the inductors. A breadth-first walk
    // keeps adjacent sections together. Visit neighbors in original index
    // order and defer wide columns (e.g. a common return) until the end.
    const auto n = offsets_.size()-1;
    order_.clear();
    std::vector<bool> queued(n);
    auto enqueue = [&](std::size_t j) {
        if (!queued[j] && offsets_[j+1]-offsets_[j] <= 32) {
            queued[j] = true;
            order_.push_back(j);
        }
    };
    std::size_t next = 0;
    for (std::size_t j = 0; j < n; ++j) {
        enqueue(j);
        while (next < order_.size()) {
            const auto col = order_[next++];
            for (auto p = offsets_[col]; p < offsets_[col+1]; ++p) enqueue(rows_[p]);
        }
    }
    for (std::size_t j = 0; j < n; ++j)
        if (!queued[j]) order_.push_back(j);
}

template<class T>
void SpiceSparseLU<T>::factor(const SpiceCsc<T>& a, bool refactor) {
    ++stats_.factorizations;
    const auto n = order_.size();
    lower_.clear();
    upper_.clear();
    lower_.resize(n);
    upper_.resize(n);
    pivots_.resize(n);
    diagonal_.resize(n);
    std::vector<std::size_t> position(n, n), seen(n, n), original(n, n), active;
    std::vector<T> work(n);
    std::size_t fill = 0;
    for (std::size_t k = 0; k < n; ++k) {
        const auto col = order_[k];
        // Scatter one column. Visit only earlier pivots that this column
        // reaches through L. The heap fixes the order of subtraction.
        std::priority_queue<std::size_t, std::vector<std::size_t>, std::greater<>> pending;
        active.clear();
        auto touch = [&](std::size_t r) {
            if (seen[r] == k) return;
            seen[r] = k;
            work[r] = T{};
            if (position[r] == n) active.push_back(r);
            else pending.push(position[r]);
        };
        auto store = [&](Line& line, std::size_t r, std::size_t index, T value) {
            if (original[r] != k && ++fill > max_fill_) throw SpicePivotError{"SPICE fill limit", r};
            line.emplace_back(index, value);
        };
        for (auto p = offsets_[col]; p < offsets_[col+1]; ++p) {
            const auto r = rows_[p];
            touch(r);
            original[r] = k;
            work[r] = a.values[p];
        }
        while (!pending.empty()) {
            const auto j = pending.top();
            pending.pop();
            const auto r = pivots_[j];
            const T u = work[r];
            if (u == T{}) continue;
            store(upper_[j], r, k, u);
            for (const auto& [row, l] : lower_[j]) {
                touch(row);
                work[row] -= l*u;
            }
        }

        std::size_t pivot = n;
        double largest = 0;
        for (const auto r : active) {
            const double d = std::abs(work[r]);
            if (!std::isfinite(d)) throw SpicePivotError{"Non-finite SPICE pivot", r};
            if (d > largest || (d == largest && r < pivot)) {
                largest = d;
                pivot = r;
            }
        }
        if (largest == 0) {
            const auto r = std::find(position.begin(), position.end(), n) - position.begin();
            throw SpicePivotError{"Singular SPICE matrix", static_cast<std::size_t>(r)};
        }
        // Use the largest pivot on the first pass. A refactor can keep
        // the old row only if it still meets the partial pivot threshold.
        if (refactor) {
            const auto old = pivots_[k];
            if (seen[old] != k || std::abs(work[old]) < 0.1*largest || work[old] == T{})
                throw SpicePivotError{"Weak SPICE pivot", old};
            pivot = old;
        }
        pivots_[k] = pivot;
        position[pivot] = k;
        diagonal_[k] = work[pivot];
        if (original[pivot] != k && ++fill > max_fill_) throw SpicePivotError{"SPICE fill limit", pivot};
        for (const auto r : active)
            if (r != pivot && work[r] != T{}) store(lower_[k], r, r, work[r]/work[pivot]);
    }
    stats_.fill = std::max(stats_.fill, fill);
    coefficients_ = a.values;
}

template<class T>
std::vector<T> SpiceSparseLU<T>::substitute(const std::vector<T>& rhs, bool transpose) const {
    auto b = rhs;
    const auto n = b.size();
    std::vector<T> x(n);
    if (!transpose) {
        for (std::size_t k = 0; k < n; ++k)
            for (const auto& [r, l] : lower_[k]) b[r] -= l*b[pivots_[k]];
        for (auto k = n; k-- > 0;) {
            T value = b[pivots_[k]];
            for (const auto& [j, u] : upper_[k]) value -= u*x[order_[j]];
            x[order_[k]] = value/diagonal_[k];
        }
    } else {
        // For P A Q = L U, solve U^T then L^T. Do not conjugate.
        for (std::size_t k = 0; k < n; ++k) {
            b[order_[k]] /= diagonal_[k];
            for (const auto& [j, u] : upper_[k]) b[order_[j]] -= u*b[order_[k]];
        }
        for (auto k = n; k-- > 0;) {
            T value = b[order_[k]];
            for (const auto& [r, l] : lower_[k]) value -= l*x[r];
            x[pivots_[k]] = value;
        }
    }
    return x;
}

template<class T>
std::vector<T> SpiceSparseLU<T>::solve(const SpiceCsc<T>& a, const std::vector<T>& rhs,
                                      std::size_t sample, const std::set<std::size_t>& voltage_rows,
                                      bool transpose) {
    const std::size_t n = rhs.size();
    if (a.offsets.empty() || n != a.offsets.size() - 1 || n > SpiceCsc<T>::max_rows)
        throw std::invalid_argument("Invalid SPICE right side");
    if (a.offsets != offsets_ || a.rows != rows_) {
        PhaseTimer timer(timed_, stats_.symbolic_seconds);
        analyze(a);
    }
    bool refactor = !coefficients_.empty() && coefficients_ != a.values;
    for (;;) {
        try {
            if (coefficients_.empty() || refactor) {
                PhaseTimer timer(timed_, stats_.numeric_seconds);
                factor(a, refactor);
            }
            ++stats_.solves;
            std::vector<T> x;
            {
                PhaseTimer timer(timed_, stats_.solve_seconds);
                x = substitute(rhs, transpose);
            }
            PhaseTimer verify(timed_, stats_.verify_seconds);
            auto delta = rhs;
            std::vector<double> scale(n);
            for (std::size_t i = 0; i < n; ++i) {
                if (!std::isfinite(std::abs(x[i]))) throw SpicePivotError{"Non-finite SPICE solution", i};
                delta[i] = -rhs[i];
                scale[i] = std::abs(rhs[i]);
            }
            for (std::size_t j = 0; j < n; ++j) {
                for (auto p = offsets_[j]; p < offsets_[j+1]; ++p) {
                    const auto row = transpose ? j : rows_[p];
                    const auto term = a.values[p]*x[transpose ? rows_[p] : j];
                    delta[row] += term;
                    scale[row] += std::abs(term);
                }
            }
            double worst = 0;
            for (std::size_t r = 0; r < n; ++r) {
                const double absolute = voltage_rows.contains(r) ? 1e-9 : 1e-12;
                const double error = std::abs(delta[r])/(absolute+1e-6*scale[r]);
                if (!std::isfinite(scale[r]) || !(error <= 1))
                    throw SpicePivotError{"SPICE did not converge", r};
                worst = std::max(worst, error);
            }
            stats_.worst = std::max(stats_.worst, worst);
            return x;
        } catch (const SpicePivotError& error) {
            coefficients_.clear();
            if (!refactor)
                throw std::runtime_error(std::string(error.reason) + " at sample " + std::to_string(sample) +
                                         ", row " + std::to_string(error.row));
            ++stats_.retries;
            refactor = false;
        }
    }
}

template class SpiceSparseLU<double>;
template class SpiceSparseLU<std::complex<double>>;
}  // namespace kr
