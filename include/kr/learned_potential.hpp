// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#pragma once

#include <cstdint>
#include <span>

namespace kr {

struct PotentialCounts {
    long long verified = 0, evaluations = 0, stronger = 0;
    long long overflow = 0, negative = 0, endpoints = 0, unproved = 0;
    void operator+=(const PotentialCounts& other);
};

namespace detail {

// Costs and potentials use the units of item 207. The unreachable sentinel is never a price.
enum class PotentialFailure { None, Overflow, Negative, Endpoints, Unproved };
PotentialFailure reduced_cost(uint32_t cost, uint32_t from, uint32_t to, uint64_t& result);
PotentialFailure check_endpoint(uint32_t common, uint32_t goal);

// One immutable prediction per (x,y), independent of layer, arrival direction and search stage.
// The constructor certifies all steps before the first heap insertion. Failure disables the model.
class LearnedPotential {
public:
    LearnedPotential() = default;
    LearnedPotential(int width, int height, std::span<const int> goals, uint32_t axial, uint32_t diagonal,
                     bool nonnegative_prices, PotentialCounts& counts);

    bool active() const { return counts_ != nullptr; }
    uint32_t bound(int x, int y, uint32_t ordinary) const;

private:
    int64_t lo_sum_ = 0, hi_sum_ = 0, lo_diff_ = 0, hi_diff_ = 0;
    PotentialCounts* counts_ = nullptr;
    uint64_t predict(int x, int y) const;
};

}  // namespace detail
}  // namespace kr
