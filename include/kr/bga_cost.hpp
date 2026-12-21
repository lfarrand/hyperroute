// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 Lee Farrand
#pragma once

#include <cstdint>
#include <limits>

#if defined(__HIP__)
#define KR_BGA_HD __host__ __device__
#else
#define KR_BGA_HD
#endif

namespace kr::bga_cost {
using Cost = std::int64_t;
inline constexpr Cost high = std::numeric_limits<Cost>::max();
inline constexpr Cost low = std::numeric_limits<Cost>::min();

KR_BGA_HD inline Cost add(Cost a, Cost b) {
    if (b > 0 && a > high - b) return high;
    if (b < 0 && a < low - b) return low;
    return a + b;
}

KR_BGA_HD inline Cost product(Cost a, Cost b) {
    if (a > 0) {
        if (b > high / a) return high;
        if (b < low / a) return low;
    } else if (a < 0) {
        if (b > 0 && a < low / b) return low;
        if (b < 0 && a < high / b) return high;
    }
    return a * b;
}

// Round distances before multiplication. The input can contain INT64_MAX.
KR_BGA_HD inline Cost rounded(Cost nm, Cost unit) {
    return nm / unit + (nm % unit >= unit / 2);
}

template <class... Rest>
KR_BGA_HD inline Cost sum(Cost first, Rest... terms) {
    ((first = add(first, terms)), ...);
    return first;
}
}  // namespace kr::bga_cost

#undef KR_BGA_HD
