// SPDX-License-Identifier: AGPL-3.0-or-later
// Query an inclusive summed-area table of goals, one plane per copper layer.
#pragma once

#if defined(__HIPCC__) || defined(__HIP__)
#define HR_GOAL_INLINE __host__ __device__ inline
#else
#define HR_GOAL_INLINE inline
#endif

namespace goal_distance {
HR_GOAL_INLINE unsigned prefix(const unsigned* sums, int width, int x, int y) {
    return x < 0 || y < 0 ? 0 : sums[y * width + x];
}

HR_GOAL_INLINE bool contains_goal(const unsigned* sums, int width, int height, int x, int y, int radius) {
    const int right = x + radius < width ? x + radius : width - 1;
    const int bottom = y + radius < height ? y + radius : height - 1;
    const int left = x - radius - 1, top = y - radius - 1;
    return prefix(sums, width, right, bottom) - prefix(sums, width, left, bottom)
           > prefix(sums, width, right, top) - prefix(sums, width, left, top);
}

HR_GOAL_INLINE unsigned remaining(const unsigned* sums, int width, int height, int layers, int node) {
    const int plane = width * height, layer = node / plane;
    const int x = node % width, y = node % plane / width;
    unsigned best = ~0u;
    for (int l = 0; l < layers; ++l) {
        const unsigned* goals = sums + l * plane;
        if (!goals[plane - 1]) continue;
        const int via = l != layer;
        int lo = 0, hi = width > height ? width - 1 : height - 1;
        if (best <= static_cast<unsigned>(hi + via)) {
            if (best <= static_cast<unsigned>(via)) continue;
            hi = static_cast<int>(best) - via - 1;
            if (!contains_goal(goals, width, height, x, y, hi)) continue;
        }
        while (lo < hi) {
            const int mid = lo + (hi - lo) / 2;
            if (contains_goal(goals, width, height, x, y, mid)) hi = mid;
            else lo = mid + 1;
        }
        best = static_cast<unsigned>(lo + via);
    }
    return best;
}
}
#undef HR_GOAL_INLINE
