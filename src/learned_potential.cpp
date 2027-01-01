// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2027 Lee Farrand
#include "kr/learned_potential.hpp"

#include <algorithm>
#include <cstdlib>
#include <limits>

#include "search_contract.hpp"

namespace kr {

void PotentialCounts::operator+=(const PotentialCounts& other) {
    verified += other.verified;
    evaluations += other.evaluations;
    stronger += other.stronger;
    overflow += other.overflow;
    negative += other.negative;
    endpoints += other.endpoints;
    unproved += other.unproved;
}

namespace detail {
namespace {

// Fit the two tied output weights by integer least squares on a 9 x 9 empty grid.
// For distances a and b to the two diagonal intervals, the hidden units are
// ReLU(a+b), ReLU(a-b) and ReLU(b-a). The last two share a weight.
// Use twice the target cost. The normal equations have an exact integer solution.
struct Weights { int64_t sum, difference; };
consteval Weights fit() {
    int64_t xx = 0, xy = 0, yy = 0, xt = 0, yt = 0;
    for (int64_t i = 0; i <= 8; ++i) {
        for (int64_t j = 0; j <= 8; ++j) {
            const auto axial = std::max(i, j) - std::min(i, j);
            const auto target = 2 * (axial * kUnitsPerCell + std::min(i, j) * kDiagUnits);
            const auto x = i + j + axial, y = i + j - axial;
            xx += x * x;
            xy += x * y;
            yy += y * y;
            xt += x * target;
            yt += y * target;
        }
    }
    const auto det = xx * yy - xy * xy;
    return {(xt * yy - yt * xy) / det, (yt * xx - xt * xy) / det};
}
constexpr auto weights = fit();
static_assert(weights.sum == 128 && weights.difference == 53);

}  // namespace

PotentialFailure reduced_cost(uint32_t cost, uint32_t from, uint32_t to, uint64_t& result) {
    if (cost == kNoCost || from == kNoCost || to == kNoCost) return PotentialFailure::Overflow;
    // The full reduced price can exceed 32 bits. Never store it in the original g label.
    const uint64_t sum = static_cast<uint64_t>(cost) + to;
    if (sum < from) return PotentialFailure::Negative;
    result = sum - from;
    return PotentialFailure::None;
}

PotentialFailure check_endpoint(uint32_t common, uint32_t goal) {
    if (common == kNoCost || goal == kNoCost) return PotentialFailure::Overflow;
    return common == goal ? PotentialFailure::None : PotentialFailure::Endpoints;
}

uint64_t LearnedPotential::predict(int x, int y) const {
    const int64_t sum = static_cast<int64_t>(x) + y, diff = static_cast<int64_t>(x) - y;
    const auto a = std::max<int64_t>({0, lo_sum_ - sum, sum - hi_sum_});
    const auto b = std::max<int64_t>({0, lo_diff_ - diff, diff - hi_diff_});
    // Each distance is below 2^32 for nonnegative int coordinates. The numerator fits in 41 bits.
    return static_cast<uint64_t>(weights.sum * (a + b) + weights.difference * std::abs(a - b)) / 2;
}

LearnedPotential::LearnedPotential(int width, int height, std::span<const int> goals, uint32_t axial,
                                   uint32_t diagonal, bool nonnegative_prices, PotentialCounts& counts) {
    if (!nonnegative_prices || width <= 0 || height <= 0 || goals.empty()) {
        ++counts.unproved;
        return;
    }
    // An axial step changes both distances by at most one. A diagonal changes one by at most
    // two. Both slopes are positive. Test the worst drop for each class. Vias change neither.
    uint64_t price;
    const auto straight = reduced_cost(axial, static_cast<uint32_t>(weights.sum), 0, price);
    const auto diag = reduced_cost(diagonal, static_cast<uint32_t>(weights.sum + weights.difference), 0, price);
    if (straight == PotentialFailure::Overflow || diag == PotentialFailure::Overflow) {
        ++counts.overflow;
        return;
    }
    if (straight != PotentialFailure::None || diag != PotentialFailure::None) {
        ++counts.negative;
        return;
    }
    lo_sum_ = lo_diff_ = std::numeric_limits<int64_t>::max();
    hi_sum_ = hi_diff_ = std::numeric_limits<int64_t>::min();
    for (int node : goals) {
        const int64_t x = node % width, y = (node / width) % height;
        lo_sum_ = std::min(lo_sum_, x + y);
        hi_sum_ = std::max(hi_sum_, x + y);
        lo_diff_ = std::min(lo_diff_, x - y);
        hi_diff_ = std::max(hi_diff_, x - y);
    }
    // Before division the network is convex (the maximum of two positive weighted sums of
    // interval distances). The four corners bound every prediction, including every goal.
    for (int x : {0, width - 1})
        for (int y : {0, height - 1})
            if (predict(x, y) >= kNoCost) {
                ++counts.overflow;
                return;
            }
    for (int node : goals) {
        if (node < 0 || check_endpoint(0, static_cast<uint32_t>(predict(node % width, (node / width) % height))) !=
                            PotentialFailure::None) {
            ++counts.endpoints;
            return;
        }
    }
    ++counts.verified;
    counts_ = &counts;
}

uint32_t LearnedPotential::bound(int x, int y, uint32_t ordinary) const {
    if (!active()) return ordinary;
    ++counts_->evaluations;
    const auto phi = static_cast<uint32_t>(predict(x, y));
    if (phi > ordinary) ++counts_->stronger;
    // g + Phi is the reduced path cost with its start offset restored. A virtual source
    // prices each start at g(start) + Phi(start). All goals have zero correction.
    // Keep the ordinary bound as a residual max(0, ordinary - Phi), never clip an edge.
    return std::max(ordinary, phi);
}

}  // namespace detail
}  // namespace kr
