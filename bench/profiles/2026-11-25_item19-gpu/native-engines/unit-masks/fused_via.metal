// SPDX-License-Identifier: AGPL-3.0-or-later
#include <metal_stdlib>
using namespace metal;

// Sixteen consecutive lanes own one four-by-four square. Padding lanes contribute zero.
kernel void owners(device const int* layers [[buffer(0)]], device const int* centres [[buffer(1)]],
                   device const int2* disk [[buffer(2)]], device int* result [[buffer(3)]],
                   constant uint4& shape [[buffer(4)]], device uint* signatures [[buffer(5)]],
                   uint tid [[thread_position_in_grid]]) {
    const uint lane = tid & 15, square = tid >> 4;
    const uint x = (square % shape.w) * 4 + (lane & 3);
    const uint y = (square / shape.w) * 4 + (lane >> 2);
    int owner = -2;
    if (x < shape.x && y < shape.y) {
        const uint c = y * shape.x + x;
        owner = centres[c];
        for (uint i = 0; i < shape.z && owner != -2; ++i) {
            const uint xx = x + uint(disk[i].x), yy = y + uint(disk[i].y);
            if (xx >= shape.x || yy >= shape.y) { owner = -2; break; }
            const int neighbour = layers[yy * shape.x + xx];
            if (owner == -1) owner = neighbour;
            else if (neighbour != -1 && owner != neighbour) owner = -2;
        }
        result[c] = owner;
    }
    uint bits = owner == -1 ? ~0u : (owner < 0 ? 0u : (1u << (uint(owner) & 31)));
    for (ushort offset = 1; offset < 16; offset *= 2)
        bits |= simd_shuffle_xor(bits, offset);
    if (lane == 0) signatures[square] = bits;
}
