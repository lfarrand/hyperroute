// SPDX-License-Identifier: AGPL-3.0-or-later
// Compact one lane's private journal before applying any global writes.
__device__ uint reconcile_cache(uint* words,uint& length,const Square* squares,const Site* sites,Config c) {
    uint read=0,out=0;
    while (read<length) {
        if ((words[read]&3)==1) {
            words[out++]=words[read++];
            words[out++]=words[read++];
            continue;
        }
        uint group=read;
        while (read<length && (words[read]&3)==2) read+=2;
        // price_corner always ends a group of site writes with its via square.
        uint tag=words[read++], index=tag>>2;
        uint price=words[read++],called=words[read++],written=words[read++];
        if (squares[index].cached) {
            if (__float_as_uint(squares[index].via)!=price) return 3;
            continue;
        }
        int x0=max(4*int(index%uint(c.grid_w)),c.rx0);
        int y0=max(4*int((index/uint(c.grid_w))%uint(c.grid_height)),c.ry0);
        for (uint pos=group;pos<read-4;pos+=2) {
            uint site_tag=words[pos], at=site_tag>>2, value=words[pos+1];
            if (!sites[at].valid) {
                words[out++]=site_tag;
                words[out++]=value;
            } else {
                // The first caller may have used an unsaturated value above 65534.
                if (sites[at].value!=value || (sites[at].owner && value==65534)) return 4;
                int x=int(at%uint(4*c.grid_w)), y=int(at/uint(4*c.grid_w));
                written &= ~(1u<<(4*(y-y0)+x-x0));
            }
        }
        words[out++]=tag;
        words[out++]=price;
        words[out++]=called;
        words[out++]=written;
    }
    length=out;
    return 0;
}
