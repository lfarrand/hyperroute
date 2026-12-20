# SPDX-License-Identifier: AGPL-3.0-or-later
"""Apply the parent permutation and integer residual encoding to the pinned vector integration."""
from pathlib import Path
from zipfile import ZipFile

from corner_page_batch import replace

ROOT = Path(__file__).resolve().parent

READ = """
    uint value;
    if (count==17 || count==18) {
        uint rank=lane;
        bool active=true;
        if (count==17) {
            uint mask=data[2+lane/32], bit=1u<<(lane%32);
            active=(mask & bit)!=0;
            rank=popcount(mask & (bit-1)) + (lane<32 ? 0 : popcount(data[2]));
        }
        uint width=data[1], start=rank*width;
        device const uint* values=data+(count==17 ? 4 : 2);
        uint diff=0;
        if (active && width) {
            uint shift=start%32;
            diff=values[start/32]>>shift;
            if (shift+width>32) diff |= values[start/32+1]<<(32-shift);
            if (width<32) diff &= (1u<<width)-1;
        }
        value=active ? data[0]+diff : 0u;
    } else {
        uint idx=0;
        if (!count) idx=lane;
        else if (count>1) {
            uint bits=count<=2 ? 1 : count<=4 ? 2 : 4;
            idx=(data[count+lane*bits/32] >> ((lane*bits)%32)) & ((1u<<bits)-1);
        }
        value=data[idx];
    }
    uint field=group%per_tile;
    if (group<regular && field>=6 && (field-6)%9==1 && value!=0xffffffffu) {
        uint id=src[prefix-tiles+group/per_tile], bx=(src[3]+7)/8;
        uint x=min(src[3]-1,(id%bx)*8+lane%8);
        uint y=min(src[4]-1,(id/bx)*8+lane/8);
        uint n=((field-6)/9*src[4]+y)*src[3]+x;
        value=(value==0xffffffffu-n) ? n-1 : n+value;
    }
    dst[out]=value;"""


def prepare(src):
    host, device = src/'forward_vectors.hpp', src/'forward_vectors_decode.hpp'
    with ZipFile(ROOT/'m4-forward-vectors.zip') as a:
        for f in (host, device, src/'patch_live.mm', src/'router_search.cpp'):
            if f.read_bytes() != a.read('live/source/src/'+f.name):
                raise ValueError('unexpected vector source '+f.name)
    code = host.read_text()
    residual = (ROOT/'forward_residuals.hpp').read_text()
    # Helpers use the existing field and payload types inside their namespace.
    code = replace(code, 'struct Encoder {', residual[residual.index('// The predecessor'):]+'\nstruct Encoder {')
    code = replace(code, 'size_t base, unsigned stride)', 'size_t base, unsigned stride, int parent_tile=-1, unsigned layer=0)')
    code = replace(code, '            auto prior =', '''            if (parent_tile >= 0) {
                const unsigned nx=src[3], ny=src[4], bx=(nx+7)/8;
                const unsigned tile=src[prefix-tiles+unsigned(parent_tile)];
                for (unsigned i=0; i<64; ++i) {
                    unsigned x=std::min(nx-1,(tile%bx)*8+i%8);
                    unsigned y=std::min(ny-1,(tile/bx)*8+i/8);
                    field[i]=parent_code(field[i], (layer*ny+y)*nx+x);
                }
            }
            auto prior =''')
    code = replace(code, 'if (added) it->second = define(field, payload);',
                   'if (added) it->second = define_residual(field, payload);')
    code = replace(code, 'emit(nodes+(l*tiles+t)*64*9+f, 9);',
                   'emit(nodes+(l*tiles+t)*64*9+f, 9, f==1 ? int(t) : -1, l);')
    code = replace(code, 'src[15] % 8 ||', 'src[3]==0 || src[4]==0 || uint64_t(src[3])*src[4]*4>INT32_MAX ||\n            src[15] % 8 ||')
    host.write_text(code)
    shader = device.read_text()
    device.write_text(shader[:shader.index('    uint idx=0;')]+READ+shader[shader.index('    dst[out]=data[idx];')+len('    dst[out]=data[idx];'):])
