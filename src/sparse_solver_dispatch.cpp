// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#include "sparse_solver_dispatch.hpp"
#include "sparse_lu.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace kr {

SparseDecision sparse_solver_dispatch(std::span<const std::size_t> offsets,
                                      std::span<const std::size_t> rows,
                                      std::optional<std::size_t> reuse,
                                      const SparseGate& gate) {
    const auto n = offsets.empty() ? 0 : offsets.size()-1;
    const auto nnz = rows.size();
    if (!n) return {"unknown"};
    if (n < gate.min_n) return {"below_min_n", n, nnz};
    if (n > SpiceCsc<double>::max_rows || nnz > SpiceCsc<double>::max_entries)
        return {"memory_limit", n, nnz};
    if (!nnz || offsets.front() || offsets.back() != nnz || !std::ranges::is_sorted(offsets) ||
        !std::isfinite(gate.min_fill) || gate.min_fill < 0 || (gate.min_reuse && !reuse))
        return {"unknown", n, nnz};
    if (gate.min_reuse && *reuse < gate.min_reuse) return {"below_min_reuse", n, nnz};
    if (!gate.min_fill) return {"none", n, nnz};

    // Estimate L+U with a shared diagonal on the symmetric envelope.
    // Defer wide columns as in item 572. Visit ground last. Otherwise
    // eliminating a common return first joins every node to every other.
    std::vector<std::size_t> index(n);
    std::size_t next = 0;
    for (bool wide : {false, true})
        for (std::size_t j = 1; j < n; ++j)
            if ((offsets[j+1]-offsets[j] > 32) == wide) index[j] = next++;
    index[0] = n-1;

    // An edge to an earlier column reaches its ancestors up to the first
    // column already counted in this row. No numerical pivots or dense
    // fill graph are needed. Each visit adds two entries to the estimate.
    std::vector<std::vector<std::size_t>> earlier(n);
    for (std::size_t col = 0; col < n; ++col) {
        const auto j = index[col];
        for (auto p = offsets[col]; p < offsets[col+1]; ++p) {
            if (rows[p] >= n) return {"unknown", n, nnz};
            const auto i = index[rows[p]];
            if (i != j) earlier[std::max(i, j)].push_back(std::min(i, j));
        }
    }
    std::vector<std::size_t> parent(n, n), seen(n, n);
    auto elements = n;
    for (std::size_t i = 0; i < n; ++i) {
        seen[i] = i;
        for (auto j : earlier[i]) {
            while (seen[j] != i) {
                seen[j] = i;
                elements += 2;
                if (elements > nnz + SpiceCsc<double>::max_entries)
                    return {"memory_limit", n, nnz};
                if (parent[j] == n) parent[j] = i;
                j = parent[j];
            }
        }
    }
    const double fill = static_cast<double>(elements)/static_cast<double>(nnz);
    return {fill < gate.min_fill ? "below_min_fill" : "none", n, nnz, elements};
}

}  // namespace kr
