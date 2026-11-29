// SPDX-License-Identifier: AGPL-3.0-or-later
kernel void load_rows(device const uint* wire [[buffer(0)]],
                      device uint* v [[buffer(1)]],device uint* sq [[buffer(2)]],
                      device uint* cells [[buffer(3)]],device uint* sites [[buffer(4)]],
                      device ushort* occ [[buffer(5)]],device uchar* vvalid [[buffer(6)]],
                      device uchar* sqvalid [[buffer(7)]],constant Config& c [[buffer(8)]],
                      uint lane [[thread_index_in_threadgroup]],uint group [[threadgroup_position_in_grid]]) {
    device const uint* desc=wire+1+3*group;
    uint dest=desc[0]+lane,format=desc[2],n=format&127,kind=(format>>7)&7;
    if (lane>=n) return;
    device const uint* p=wire+1+3*wire[0]+desc[1];
    uint stride=kind==0 ? 5 : kind==1 ? 8 : kind==4 ? 1 : 3;
    for (uint f=0;f<stride;++f) {
        uint mode=(format>>(10+2*f))&3,value=0;
        if (mode==1) value=*p++;
        if (mode==2) { value=p[lane]; p+=n; }
        if (mode==3) {
            uint width=*p++,base=*p++;
            if (width==33) {
                uint lo=*p++,hi=*p++;
                uint mask=lane<32 ? lo : hi;
                uint bit=1u<<(lane%32);
                uint rank=(lane<32 ? 0u : popcount(lo))+popcount(mask&(bit-1u));
                value=(mask&bit) ? p[rank] : base;
                p+=popcount(lo)+popcount(hi);
            } else {
                uint pos=lane*width,shift=pos%32;
                uint bits=p[pos/32]>>shift;
                if (shift+width>32) bits|=p[pos/32+1]<<(32-shift);
                value=base+(bits&(0xffffffffu>>(32-width)));
                p+=(n*width+31)/32;
            }
        }
        if (kind==4) occ[dest]=ushort(value);
        else {
            device uint* out=kind==0 ? v : kind==1 ? sq : kind==2 ? cells : sites;
            out[dest*stride+f]=value;
        }
    }
    if (dest<uint(c.grid_w)*c.grid_height) {
        if (kind==0) vvalid[dest]=1;
        if (kind==1) sqvalid[dest]=1;
    }
}
