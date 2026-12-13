// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace kr::detail {
// Offsets are relative to an interior disk centre. Short rows use narrower
// loads so that no lane reads outside the original disk or the allocation.
struct SpanMax {
    std::array<std::vector<std::ptrdiff_t>, 4> starts;

    template<class Spans>
    void build(const Spans& rows, int stride) {
        for (auto& offsets : starts) offsets.clear();
        for (const auto& row : rows) {
            std::ptrdiff_t at = std::ptrdiff_t(row.dy) * stride + row.dx0;
            int left = row.dx1 - row.dx0 + 1;
            for (int power = 3; power >= 0; --power) {
                const int width = 1 << power;
                while (left >= width) {
                    starts[power].push_back(at);
                    at += width;
                    left -= width;
                }
            }
        }
    }

    template<unsigned Power>
    uint16_t maximum(const uint16_t* centre) const {
        constexpr unsigned width = 1u << Power;
        std::array<uint16_t, width> best{};
        for (const auto offset : starts[Power]) {
            const uint16_t* row = centre + offset;
            for (unsigned lane = 0; lane < width; ++lane)
                best[lane] = std::max(best[lane], row[lane]);
        }
        return *std::max_element(best.begin(), best.end());
    }

    uint16_t maximum(const uint16_t* centre) const {
        return std::max({maximum<3>(centre), maximum<2>(centre),
                         maximum<1>(centre), maximum<0>(centre)});
    }
};
}  // namespace kr::detail
