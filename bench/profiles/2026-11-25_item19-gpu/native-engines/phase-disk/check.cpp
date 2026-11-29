// SPDX-License-Identifier: AGPL-3.0-or-later
#include "span_max.hpp"
#include <iostream>
#include <stdexcept>

struct Row { int dy, dx0, dx1; };

int main() {
    kr::detail::SpanMax plan;
    constexpr int stride = 47, centre = stride + 5;
    std::vector<uint16_t> map(3 * stride);
    for (int width = 1; width <= 31; ++width) {
        // A hole in the middle row and different lengths above and below it.
        std::vector<Row> rows{{-1, -5, width - 6}, {0, -3, -2}, {0, 1, 3}, {1, 2, width + 1}};
        plan.build(rows, stride);
        // Place the unique maximum at every cell, including those just outside
        // the disk. A widened load that includes a neighbour fails this test.
        for (std::size_t hot = 0; hot < map.size(); ++hot) {
            map[hot] = UINT16_MAX;
            uint16_t expected = 0;
            for (const auto& r : rows)
                for (int x = r.dx0; x <= r.dx1; ++x)
                    expected = std::max(expected, map[centre + r.dy * stride + x]);
            if (plan.maximum(map.data() + centre) != expected) throw std::runtime_error("disk maximum differs");
            map[hot] = 0;
        }
    }
    plan.build(std::vector<Row>{}, stride);
    if (plan.maximum(map.data() + centre)) throw std::runtime_error("empty disk");
    std::cout << "31 widths, 141 hot positions each, and empty reset passed\n";
}
