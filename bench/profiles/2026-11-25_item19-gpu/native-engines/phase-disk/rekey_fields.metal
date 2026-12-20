// SPDX-License-Identifier: AGPL-3.0-or-later
#include "rekey_fields.hpp"
using namespace metal;
using namespace rekey_fields;

static int axis_distance(int value, int low, int high) {
    return max(max(low - value, value - high), 0);
}
static int corner_coord(int v, int low, int high, int start, int end, unsigned shift) {
    if (v <= low) return start;
    if (v > high) return end + 1;
    return v << shift;
}
static float adjusted(float d, constant Params& p) {
    return max(0.0f, d * p.round_slack - p.abs_slack);
}
static float coarse_value(device const Query& q, constant Params& p) {
    if (q.goal_gen == p.coarse_gen) return 0;
    float closest = INFINITY;
    for (unsigned k = 0; k < 4; ++k) {
        const Sample c = q.corners[k];
        float d = INFINITY;
        if ((c.tag & ~3u) == (p.coarse_gen | 4u)) {
            d = c.distance;
        } else if (!p.coarse_exhausted) {
            int x = corner_coord((q.x >> p.shift) + int(k & 1), p.squares.x0, p.squares.x1,
                                 p.window.x0, p.window.x1, p.shift);
            int y = corner_coord((q.y >> p.shift) + int(k >> 1), p.squares.y0, p.squares.y1,
                                 p.window.y0, p.window.y1, p.shift);
            int dx = axis_distance(x, p.coarse_sources.x0, p.coarse_sources.x1);
            int dy = axis_distance(y, p.coarse_sources.y0, p.coarse_sources.y1);
            d = max(0.0f, p.coarse_stop - float(max(dx, dy)));
        }
        closest = min(closest, d);
    }
    return isfinite(closest) ? adjusted(closest, p) : INFINITY;
}
static float fine_value(device const Query& q, constant Params& p) {
    if ((q.fine.tag & ~3u) == (p.fine_gen | 4u)) return adjusted(q.fine.distance, p);
    if (p.fine_exhausted) return INFINITY;
    int dx = axis_distance(q.x, p.fine_sources.x0, p.fine_sources.x1);
    int dy = axis_distance(q.y, p.fine_sources.y0, p.fine_sources.y1);
    int mn = min(dx, dy);
    float source_distance = float(max(dx, dy) - mn) + float(mn) * 1.41421356237309504880f;
    return adjusted(p.fine_stop - source_distance, p);
}
kernel void priorities(constant Params& p [[buffer(0)]], device const Query* queries [[buffer(1)]],
                       device Reply* out [[buffer(2)]], uint i [[thread_position_in_grid]]) {
    if (i >= p.count) return;
    device const Query& q = queries[i];
    float h = max(q.octile, coarse_value(q, p));
    if (p.fine_active && isfinite(h)) h = max(h, fine_value(q, p));
    out[i] = {h, q.g + h};
}
