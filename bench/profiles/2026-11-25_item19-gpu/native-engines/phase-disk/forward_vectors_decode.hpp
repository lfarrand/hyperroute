// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
static constexpr const char* vector_decoder = R"MSL(
#include <metal_stdlib>
using namespace metal;
kernel void decode_vectors(device const uint* wire [[buffer(0)]],
                           device const uint* prior [[buffer(1)]],
                           device uint* dst [[buffer(2)]],
                           uint group [[threadgroup_position_in_grid]],
                           uint lane [[thread_index_in_threadgroup]]) {
    device const uint* src = wire+4;
    uint prefix=wire[2], tiles=src[15]/8, layers=src[5], halos=src[12];
    uint copies=src[17] && !src[16] ? layers : 1;
    uint nodes=prefix+tiles*64*6, ids=nodes+tiles*layers*64*9;
    uint halo=ids+halos, step=1+64*copies;
    uint per_tile=6+9*layers, regular=tiles*per_tile, fields=regular+halos*copies;
    if (group>=fields) {
        uint i=(group-fields)*64+lane;
        if (i<prefix) dst[i]=src[i];
        else if (i<prefix+halos) dst[ids+i-prefix]=src[i];
        else if (i<prefix+2*halos) dst[halo+(i-prefix-halos)*step]=src[i];
        return;
    }
    uint out;
    if (group<regular) {
        uint tile=group/per_tile, f=group%per_tile;
        if (f<6) out=prefix+(tile*64+lane)*6+f;
        else {
            f-=6;
            out=nodes+((f/9*tiles+tile)*64+lane)*9+f%9;
        }
    } else {
        uint f=group-regular;
        out=halo+(f/copies)*step+1+64*(f%copies)+lane;
    }
    uint ref=src[prefix+2*halos+group], count=ref>>27;
    device const uint* owner=(ref & (1u<<26)) ? prior : wire;
    device const uint* data=owner+owner[3]+(ref & ((1u<<26)-1));
    uint idx=0;
    if (!count) idx=lane;
    else if (count>1) {
        uint bits=count<=2 ? 1 : count<=4 ? 2 : 4;
        idx=(data[count+lane*bits/32] >> ((lane*bits)%32)) & ((1u<<bits)-1);
    }
    dst[out]=data[idx];
}
)MSL";
