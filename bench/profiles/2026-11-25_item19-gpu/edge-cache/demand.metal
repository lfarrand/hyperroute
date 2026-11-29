// SPDX-License-Identifier: AGPL-3.0-or-later
#include <metal_stdlib>
using namespace metal;

static int combine(int seen, int owner) {
    return seen == -1 || seen == owner ? owner : -2;
}
kernel void certificates(device const uint2* queries [[buffer(0)]],
                         device const int* offsets [[buffer(1)]], device const int* ids [[buffer(2)]],
                         device const int* records [[buffer(3)]], device int* results [[buffer(4)]],
                         constant uint4& dims [[buffer(5)]], uint i [[thread_position_in_grid]]) {
    if (i >= dims.w) return;
    uint2 query = queries[i];
    uint row = query.x / dims.x;
    uint layer = row / dims.y;
    int2 a = int2(query.x % dims.x, row % dims.y);
    constexpr int2 step[8] = {{1,0},{1,1},{0,1},{-1,1},{-1,0},{-1,-1},{0,-1},{1,-1}};
    int2 b = a + step[query.y];
    uint tile = (layer * ((dims.y + 15) / 16) + uint(a.y) / 16) * ((dims.x + 15) / 16) + uint(a.x) / 16;
    int certain = -1, possible = -1;
    for (int pos = offsets[tile]; pos < offsets[tile + 1]; ++pos) {
        device const int* item = records + 9 * ids[pos];
        if (any(max(a,b) < int2(item[0],item[1])) || any(min(a,b) > int2(item[2],item[3]))) continue;
        possible = combine(possible, item[8]);
        int2 lo(item[4],item[5]), hi(item[6],item[7]);
        if ((all(a >= lo) && all(a <= hi)) || (all(b >= lo) && all(b <= hi)))
            certain = combine(certain, item[8]);
        if (certain == -2) break;
    }
    results[i] = certain == possible || certain == -2 ? certain : as_type<int>(0x80000000u);
}
