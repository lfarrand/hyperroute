// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <complex>
#include <cstddef>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

namespace kr {

struct SpiceSparseStats {
    std::size_t nonzeros{}, fill{}, analyses{}, factorizations{}, solves{}, retries{};
    double worst{};
    // Local phase measurements for diagnostic trials only.
    double symbolic_seconds{}, numeric_seconds{}, solve_seconds{}, verify_seconds{};
};

// Accumulate duplicate stamps in deck order. Store rows in ascending order
// in each compressed column. A zero after cancellation has no entry.
template<class T>
struct SpiceCsc {
    static constexpr std::size_t max_rows = 250000, max_entries = 4000000;
    std::vector<std::size_t> offsets{0}, rows;
    std::vector<T> values;

    SpiceCsc(std::size_t n, auto stamp) {
        if (!n || n > max_rows) throw std::runtime_error("SPICE sparse row limit");
        std::vector<std::map<std::size_t, T>> columns(n);
        std::size_t count = 0;
        stamp([&](std::size_t row, std::size_t col, T value) {
            if (row >= n || col >= n) throw std::out_of_range("Invalid SPICE stamp");
            if (value == T{}) return;
            auto [it, fresh] = columns[col].try_emplace(row);
            if (fresh && ++count > max_entries) throw std::runtime_error("SPICE sparse storage limit");
            it->second += value;
        });
        for (const auto& column : columns) {
            for (const auto& [row, value] : column) {
                if (value == T{}) continue;
                rows.push_back(row);
                values.push_back(value);
            }
            offsets.push_back(rows.size());
        }
    }
};

// One instance per circuit and variable order. The scalar type and the
// limits stay fixed for the life of the instance.
template<class T>
class SpiceSparseLU {
public:
    explicit SpiceSparseLU(std::size_t max_fill = 4000000) : max_fill_(max_fill) {}
    std::vector<T> solve(const SpiceCsc<T>& a, const std::vector<T>& rhs, std::size_t sample,
                         const std::set<std::size_t>& voltage_rows = {}, bool transpose = false);
    void enable_phase_timing() { timed_ = true; }
    const SpiceSparseStats& stats() const { return stats_; }

private:
    using Line = std::vector<std::pair<std::size_t, T>>;
    const std::size_t max_fill_;
    SpiceSparseStats stats_;
    bool timed_ = false;
    std::vector<std::size_t> offsets_, rows_, order_, pivots_;
    std::vector<T> coefficients_, diagonal_;
    std::vector<Line> lower_, upper_;

    void analyze(const SpiceCsc<T>& a);
    void factor(const SpiceCsc<T>& a, bool refactor);
    std::vector<T> substitute(const std::vector<T>& rhs, bool transpose) const;
};

}  // namespace kr
