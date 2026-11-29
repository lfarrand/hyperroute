// SPDX-License-Identifier: AGPL-3.0-or-later
#include <metal_stdlib>
using namespace metal;

struct Input {
    uint active, terminals;
    uint cell[16], occupancy[16], history[16];
};

// Window restrictions, net and goals are deliberately absent from the predicate.
// Sixteen lanes produce one mask. The host intersects it with the active lanes.
kernel void unit_masks(device const Input* inputs [[buffer(0)]],
                       device uint4* masks [[buffer(1)]],
                       constant uint& count [[buffer(2)]],
                       uint tid [[thread_position_in_grid]]) {
    uint square = tid / 16, lane = tid % 16;
    uint4 mask = 0;
    if (square < count) {
        device const Input& input = inputs[square];
        uint flags = input.cell[lane];
        if ((flags & 0x1fffffffu) == 0x0fffffffu &&
            input.occupancy[lane] == 0 && input.history[lane] == 0)
            mask.x = 1u << lane;
        if (flags & 0x10000000u) mask.y = 1u << lane;
        if (input.occupancy[lane]) mask.z = 1u << lane;
    }
    for (ushort offset = 8; offset; offset >>= 1)
        mask |= simd_shuffle_xor(mask, offset);
    if (lane == 0 && square < count) masks[square] = mask;
}
