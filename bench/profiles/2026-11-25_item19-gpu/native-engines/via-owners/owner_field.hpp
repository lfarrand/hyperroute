// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include <cstdint>
#include <vector>

namespace kr::via_owners {
constexpr int32_t any = -1, none = -2;

inline int32_t intersect(int32_t a, int32_t b) {
    if (a == any) return b;
    if (b == any || a == b) return a;
    return none;
}

struct Offset { int32_t dx, dy; };

// Both producers accept one requirement per grid site and one per via centre.
std::vector<int32_t> build(const std::vector<int32_t>& layers, const std::vector<int32_t>& centres,
                           const std::vector<Offset>& disk, int nx, int ny);

#ifdef HR_OWNER_METAL
std::vector<int32_t> build_metal(const std::vector<int32_t>& layers, const std::vector<int32_t>& centres,
                                 const std::vector<Offset>& disk, int nx, int ny);
#endif

inline int32_t scalar_site(const std::vector<int32_t>& layers, int32_t centre,
                           const std::vector<Offset>& disk, int x, int y, int nx, int ny) {
    for (auto [dx, dy] : disk) {
        const int64_t xx = int64_t(x) + dx, yy = int64_t(y) + dy;
        if (xx < 0 || yy < 0 || xx >= nx || yy >= ny) return none;
        centre = intersect(centre, layers[yy * nx + xx]);
        if (centre == none) break;
    }
    return centre;
}
}
