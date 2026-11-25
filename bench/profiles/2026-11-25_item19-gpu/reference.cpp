// SPDX-License-Identifier: AGPL-3.0-or-later
// Emit synthetic windows and the production fine backward heuristic's lookup bits.
#include "heuristic.hpp"

#include <bit>
#include <iostream>
#include <random>

int main() {
    using namespace kr::detail;
    std::mt19937 rng(19);
    for (int trial = 0; trial < 40; ++trial) {
        const int nx = 1 + static_cast<int>(rng() % 8);
        const int ny = 1 + static_cast<int>(rng() % 8);
        const int nl = 1 + trial % 4;
        const int plane = nx * ny, n = plane * nl;
        const int source = n - 1;
        std::vector<int> goals{0, static_cast<int>(rng() % n)};
        const bool via_only = trial % 5 == 0;
        std::vector<float> cost(n), via(n);
        for (int i = 0; i < n; ++i) {
            cost[i] = 1.0f + static_cast<float>(rng() % 100) / 37.0f;
            if (rng() % 6 == 0) cost[i] = kHeurInf;
            via[i] = rng() % 3 == 0 ? kHeurInf : 5.25f * cost[i];
        }
        std::vector<std::array<float, 8>> steps(nl);
        for (auto& row : steps)
            for (int d = 0; d < 8; ++d) row[d] = d % 2 ? kHeurSqrt2F : 1.0f;
        auto decode = [&](int i, int& l, int& x, int& y) {
            l = i / plane;
            x = i % nx;
            y = (i % plane) / nx;
        };
        auto field = [&](int budget, float cap_mult) {
            FineBackwardHeuristic ref;
            ref.init(nl, nx, ny);
            long long expansions = 0;
            ref.build(goals, {source}, 0, 0, nx - 1, ny - 1, via_only ? ~0u : 0u, true,
                      cap_mult, 16.0f, steps, decode, [&](int i, int, int, int) { return cost[i]; },
                      [](int, int, int, int, int, int, int, int) { return true; },
                      [&](int i, int, int, int) { return via[i]; }, expansions, budget);
            std::vector<uint32_t> bits;
            for (int i = 0; i < n; ++i) {
                int l, x, y;
                decode(i, l, x, y);
                bits.push_back(std::bit_cast<uint32_t>(ref.lookup(l, x, y)));
            }
            return bits;
        };
        const auto full = field(0, 0.0f);
        const auto capped = field(250000, 1.0f);
        const auto short_budget = field(3, 0.0f);
        std::cout << nx << ' ' << ny << ' ' << nl << ' ' << via_only << '\n';
        for (int i = 0; i < n; ++i) {
            const bool goal = i == goals[0] || i == goals[1];
            std::cout << std::bit_cast<uint32_t>(cost[i]) << ' '
                      << std::bit_cast<uint32_t>(cost[i] * kHeurSqrt2F) << ' '
                      << std::bit_cast<uint32_t>(via[i]) << ' ' << goal << ' '
                      << full[i] << ' ' << capped[i] << ' ' << short_budget[i] << '\n';
        }
    }
}
