// SPDX-License-Identifier: AGPL-3.0-or-later
#include <metal_stdlib>
using namespace metal;

kernel void decode_planes(device const uint* packet [[buffer(0)]], device const uint* previous [[buffer(1)]],
                          device uint* snapshot [[buffer(2)]], uint i [[thread_index_in_threadgroup]],
                          uint3 group [[threadgroup_position_in_grid]]) {
    const device uint* d=packet+1+3*group.x;
    uint info=d[1], length=info&127, stride=(info>>7)&31, mode=(info>>12)&3;
    if (i>=length) return;
    const device uint* payload=packet+1+3*packet[0];
    uint v=d[2];
    if (mode==0) v=payload[v+i];
    else if (mode==2) {
        uint bits=(info>>16)&15, distinct=info>>20;
        uint code=(payload[v+distinct+(i*bits)/32]>>((i*bits)%32))&((1u<<bits)-1);
        v=payload[v+code];
    } else if (mode==3) v=previous[v+i*stride];
    snapshot[d[0]+i*stride]=v;
}
