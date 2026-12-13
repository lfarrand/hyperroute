// SPDX-License-Identifier: AGPL-3.0-or-later
// Replay into a clean snapshot so writes from a partially attempted pop never enter the refill.
uint2 label_slot(device const uint* a, uint n, uint prefix) {
    uint nx=a[3],ny=a[4],tiles=a[15]/8,x=n%nx,y=n/nx%ny,l=n/nx/ny;
    uint id=y/8*((nx+7)/8)+x/8, lo=0,hi=tiles;
    while(lo<hi) {
        uint mid=(lo+hi)/2;
        if(a[prefix-tiles+mid]<id) lo=mid+1; else hi=mid;
    }
    uint pos=y%8*8+x%8;
    return uint2(prefix+tiles*384+((l*tiles+lo)*64+pos)*9, prefix+(lo*64+pos)*6);
}
kernel void replay_committed(device uint* snapshot [[buffer(0)]],device const uint* result [[buffer(1)]],
                             constant uint& prefix [[buffer(2)]]) {
    for(uint i=0;i<result[0];++i) {
        device const uint* r=result+2+73*i;
        uint2 loc=label_slot(snapshot,r[0],prefix);
        snapshot[loc.x+3]|=0x1000u;
        snapshot[loc.y+1]=r[5]; snapshot[loc.y+2]=r[6];
        for(uint j=0;j<r[2];++j) {
            device const uint* v=r+7+j*6;
            uint dst=label_slot(snapshot,v[0],prefix).x;
            for(uint k=0;k<4;++k) snapshot[dst+k]=v[2+k];
        }
    }
}
kernel void correct_words(device const uint* changes [[buffer(0)]],device uint* dst [[buffer(1)]],
                          uint i [[thread_position_in_grid]]) {
    dst[changes[2*i]]=changes[2*i+1];
}
