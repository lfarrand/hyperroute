// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <array>
#include <bit>
#include <cstdint>
#include <cstdio>

namespace kr::detail {
// Per-thread totals cover every RadixHeap used by the real router. Printing occurs
// once at thread exit, independent of clear(), early exits and heap destruction.
struct RefillSizes {
    struct Bin {
        std::uint64_t calls = 0, entries = 0, maximum = 0;
    };
    std::array<Bin, 65> bins{};
    void record(std::uint64_t n) {
        // Singleton and pair bins are exact. The next bin covers 3 alone, then
        // the ordinary dyadic intervals start at 4, 8, 16, ...
        auto& bin = bins[n <= 2 ? n - 1 : std::bit_width(n)];
        ++bin.calls;
        bin.entries += n;
        if (n > bin.maximum) bin.maximum = n;
    }
    ~RefillSizes() {
        for (unsigned i = 0; i < bins.size(); ++i) {
            const auto& bin = bins[i];
            if (bin.calls)
                std::fprintf(stderr, "hr_refill_size %u %llu %llu %llu\n", i,
                             static_cast<unsigned long long>(bin.calls),
                             static_cast<unsigned long long>(bin.entries),
                             static_cast<unsigned long long>(bin.maximum));
        }
    }
};
inline thread_local RefillSizes radix_refill_sizes;
}  // namespace kr::detail
