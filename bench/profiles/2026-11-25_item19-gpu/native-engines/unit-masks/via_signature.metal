// SPDX-License-Identifier: AGPL-3.0-or-later
#include <metal_stdlib>
using namespace metal;

// One bit per owner residue. An absent bit excludes that net everywhere in the square.
kernel void via_signatures(device const int* owner [[buffer(0)]], device uint* output [[buffer(1)]],
                           constant uint2& size [[buffer(2)]], uint square [[thread_position_in_grid]]) {
    uint stride = (size.x + 3) / 4;
    uint x0 = (square % stride) * 4, y0 = (square / stride) * 4;
    uint mask = 0;
    for (uint y = y0; y < min(size.y, y0 + 4); ++y) {
        for (uint x = x0; x < min(size.x, x0 + 4); ++x) {
            int id = owner[y * size.x + x];
            if (id == -1) mask = ~0u;
            else if (id >= 0) mask |= 1u << (uint(id) % 32u);
        }
    }
    output[square] = mask;
}
