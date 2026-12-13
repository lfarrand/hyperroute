// SPDX-License-Identifier: AGPL-3.0-or-later
// Standalone oracle. Observe the real heap's pops inside this translation unit.
#include "astar_heap.hpp"

namespace kr::detail {
struct ObservedHeap : RadixHeap {
    static inline uint64_t last_pop;
    uint64_t pop() { return last_pop = RadixHeap::pop(); }
};
}
#define RadixHeap ObservedHeap
#include "heuristic.hpp"
#undef RadixHeap

#include <iostream>
#include <random>
#include <stdexcept>
#include <string_view>

struct Field {
    std::vector<uint32_t> bits;
    std::vector<uint64_t> settled;
    bool active, exhausted;
    uint64_t stop;
};

int main(int argc, char** argv) {
    using namespace kr::detail;
    const bool stops = argc == 2 && std::string_view(argv[1]) == "--stops";
    if (argc != 1 && !stops) return 2;
    std::mt19937 rng(19);
    for (int trial = 0; trial < (stops ? 44 : 40); ++trial) {
        // Keep the original 40 windows and their random stream intact.
        const int nx = trial >= 40 ? 32 : 1 + static_cast<int>(rng() % 8);
        const int ny = trial >= 40 ? 2 : 1 + static_cast<int>(rng() % 8);
        const int nl = 1 + trial % 4;
        const int plane = nx * ny, n = plane * nl;
        std::vector<int> sources{n - 1};
        std::vector<int> goals{0, static_cast<int>(rng() % n)};
        const bool via_only = trial < 40 && trial % 5 == 0;
        std::vector<float> cost(n), via(n);
        for (int i = 0; i < n; ++i) {
            cost[i] = 1.0f + static_cast<float>(rng() % 100) / 37.0f;
            if (rng() % 6 == 0) cost[i] = kHeurInf;
            via[i] = rng() % 3 == 0 ? kHeurInf : 5.25f * cost[i];
        }
        if (trial >= 40) {
            std::fill(cost.begin(), cost.end(), 1.0f);
            std::fill(via.begin(), via.end(), 5.0f);
            goals = {0};
            sources = {0};
            if (trial == 41) goals = {0, plane, plane}; // Equal keys across layers.
            if (trial == 42) sources = {3, nx + 5};     // Non-point source box.
            if (trial == 43) {
                sources = {n - 1};
                for (int i = 0; i < n; ++i)
                    if (i % nx == nx / 2) cost[i] = kHeurInf; // Unreachable source.
            }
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
            Field out{};
            // build decodes each input once, then each settled node once.
            size_t input_decodes = sources.size() + goals.size();
            auto observe = [&](int i, int& l, int& x, int& y) {
                decode(i, l, x, y);
                if (input_decodes) --input_decodes;
                else out.settled.push_back(ObservedHeap::last_pop);
            };
            out.active = ref.build(goals, sources, 0, 0, nx - 1, ny - 1, via_only ? ~0u : 0u, true,
                      cap_mult, 16.0f, steps, observe, [&](int i, int, int, int) { return cost[i]; },
                      [](int, int, int, int, int, int, int, int) { return true; },
                      [&](int i, int, int, int) { return via[i]; }, expansions, budget);
            if (static_cast<size_t>(expansions) != out.settled.size()) throw std::logic_error("incomplete trace");
            out.exhausted = ref.exhausted();
            out.stop = ObservedHeap::last_pop;
            for (int i = 0; i < n; ++i) {
                int l, x, y;
                decode(i, l, x, y);
                out.bits.push_back(std::bit_cast<uint32_t>(ref.lookup(l, x, y)));
            }
            return out;
        };
        const auto full = field(0, 0.0f);
        const auto capped = field(250000, 1.0f);
        const auto short_budget = field(3, 0.0f);
        std::cout << nx << ' ' << ny << ' ' << nl << ' ' << via_only << '\n';
        for (int i = 0; i < n; ++i) {
            const bool goal = std::find(goals.begin(), goals.end(), i) != goals.end();
            std::cout << std::bit_cast<uint32_t>(cost[i]) << ' '
                      << std::bit_cast<uint32_t>(cost[i] * kHeurSqrt2F) << ' '
                      << std::bit_cast<uint32_t>(via[i]) << ' ' << goal << ' '
                      << full.bits[i] << ' ' << capped.bits[i] << ' ' << short_budget.bits[i];
            if (stops) std::cout << ' ' << (std::find(sources.begin(), sources.end(), i) != sources.end());
            std::cout << '\n';
        }
        if (stops) {
            for (const auto* f : {&capped, &short_budget}) {
                std::cout << f->settled.size() << ' ' << f->active << ' ' << f->exhausted << ' '
                          << (f->exhausted ? UINT32_MAX : static_cast<uint32_t>(heap_node(f->stop))) << ' '
                          << std::bit_cast<uint32_t>(f->exhausted ? kHeurInf : heap_f(f->stop)) << '\n';
                for (auto k : f->settled)
                    std::cout << heap_node(k) << ' ' << std::bit_cast<uint32_t>(heap_f(k)) << '\n';
            }
        }
    }
}
