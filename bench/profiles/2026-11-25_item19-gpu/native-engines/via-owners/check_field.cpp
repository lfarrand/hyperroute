// SPDX-License-Identifier: AGPL-3.0-or-later
#include "owner_field.hpp"

#include <stdexcept>

// Compare against direct per-net permission checks, including mismatched owners,
// explicit keepouts, empty disks and disks crossing each edge of a non-square grid.
int main() {
    using namespace kr::via_owners;
    const std::vector<int32_t> layer0 = {any, any, 0, 1, 0, any, any, 2, 1, any, none, 2};
    const std::vector<int32_t> layer1 = {any, 1, 0, 0, 0, any, 2, any, 1, none, any, 2};
    const std::vector<int32_t> centres = {any, 1, 0, 1, none, 2, any, 0, any, any, 0, any};
    std::vector<int32_t> folded(layer0.size());
    for (std::size_t c = 0; c < folded.size(); ++c) folded[c] = intersect(layer0[c], layer1[c]);
    const std::vector<std::vector<Offset>> disks = {
        {}, {{0, 0}}, {{0, 0}, {1, 0}, {-1, 0}}, {{0, 0}, {0, 1}, {0, -1}}, {{-4, 0}, {0, 3}}
    };
    for (const auto& disk : disks) {
        const auto field = build(folded, centres, disk, 4, 3);
        if (field.size() != folded.size()) throw std::runtime_error("field size changed");
        for (int c = 0; c < 12; ++c) {
            for (int net = 0; net < 4; ++net) {
                auto permits = [net](int32_t value) { return value == any || value == net; };
                bool expected = permits(centres[c]);
                for (auto [dx, dy] : disk) {
                    const int x = c % 4 + dx, y = c / 4 + dy;
                    if (x < 0 || x >= 4 || y < 0 || y >= 3) { expected = false; break; }
                    expected = expected && permits(layer0[y * 4 + x]) && permits(layer1[y * 4 + x]);
                }
                if (permits(field[c]) != expected) throw std::runtime_error("incorrect permission");
            }
        }
    }
}
