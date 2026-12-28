// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <array>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace kr {

enum class SweepAxis { Step, Frequency, Component };

// Borrow the original canonical CSC arrays and right side for one call.
// Supply stable variable IDs in equation order (empty means 0..n-1).
// Source rows and resistances come from the deck, never from a matrix heuristic.
template<class T>
struct SparseSweepSample {
    std::span<const std::size_t> offsets, rows;
    std::span<const T> values, rhs;
    SweepAxis axis;
    bool factorized;  // This sample established new factors, after comparison.
    std::span<const std::size_t> order{}, ideal_sources{};
    std::span<const double> ohms{};
    std::span<const T> solution{};  // Optional actual solution for the FP64 residual.
    bool transpose = false;         // Ordinary transpose, e.g. noise.
};

// One ordered stream per circuit and scalar type (double or complex<double>).
// Each call returns one JSON record. No solve or report in SPICE uses this class.
// Keep two snapshots and the last eight nonempty (row, column) sets per
// axis and comparison. Histograms have at most max_rows + 1 bins each.
template<class T>
class SparseSweepDiagnostics {
public:
    std::string observe(const SparseSweepSample<T>& sample);
    std::string distribution() const;

private:
    struct Snapshot {
        std::vector<std::size_t> offsets, rows, order;
        std::vector<T> values, rhs;
        bool transpose;
    };
    using Indices = std::vector<std::size_t>;
    struct History {
        std::deque<std::pair<Indices, Indices>> sets;
        std::map<std::size_t, std::uint64_t> rows, columns, rhs;
        std::uint64_t repeats{}, reordered{}, transposed{}, structure{};
    };
    std::shared_ptr<const Snapshot> last_, factor_;
    std::array<std::array<History, 2>, 3> histories_;
};

}  // namespace kr
