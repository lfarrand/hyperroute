// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstddef>
#include <optional>
#include <span>
#include <string_view>

namespace kr {

// Zero disables an individual threshold. Reuse counts additional right
// sides with unchanged coefficients, guaranteed by the requested grid.
struct SparseGate {
    std::size_t min_n = 128;
    double min_fill = 2;
    std::size_t min_reuse = 1;
    std::size_t max_bytes = 256 * 1024 * 1024;
};

struct SparseDecision {
    std::string_view reason = "none";
    std::size_t n{}, nnz{};
    std::optional<std::size_t> elements{};
    bool candidate() const { return reason == "none"; }
};

// Inputs are the canonical pattern of a SpiceCsc, without its coefficients.
SparseDecision sparse_solver_dispatch(std::span<const std::size_t> offsets,
                                      std::span<const std::size_t> rows,
                                      std::optional<std::size_t> reuse,
                                      const SparseGate& gate);

}  // namespace kr
