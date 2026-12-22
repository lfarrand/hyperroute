// SPDX-License-Identifier: AGPL-3.0-or-later
#include <metal_stdlib>
using namespace metal;

struct Input {
    uint active, terminals;
    uint cell[16], occupancy[16], history[16];
};

kernel void price_squares(device const Input* inputs [[buffer(0)]], constant uint4& params [[buffer(1)]],
                          device uint* output [[buffer(2)]], uint tid [[thread_position_in_grid]]) {
    #pragma clang fp contract(off)
    const uint square = tid / 16, lane = tid % 16, bit = 1u << lane;
    float price = INFINITY;
    if (square < params.w) {
        device const Input& s = inputs[square];
        const uint sc = s.cell[lane], owner = sc & 0x0fffffffu;
        const bool track = !(sc & 0x10000000u) && (owner == params.x || owner == 0x0fffffffu);
        const uint occ = s.occupancy[lane];
        if ((s.active & bit) && ((s.terminals & bit) || track) && !(params.y && occ)) {
            const float h = 1.0f + as_type<float>(s.history[lane]);
            price = params.y ? h : h * (1.0f + as_type<float>(params.z) * float(occ));
            if (price <= 1.0f) price = 1.0f;
        }
    }
    for (ushort offset = 8; offset; offset >>= 1)
        price = min(price, simd_shuffle_xor(price, offset));
    if (!lane && square < params.w) output[square] = as_type<uint>(price);
}
