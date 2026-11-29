// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "forward_vectors.hpp"
#include "patch_live.hpp"
#include <map>

namespace changed_tiles {
using forward_vectors::Words;
constexpr uint32_t shared_tile = 1u<<31;
struct Layout {
    uint32_t nx, ny, tiles, halos, copies, prefix, nodes, ids, halo;
    explicit Layout(const Words& a) {
        nx=a.at(3); ny=a.at(4); tiles=a.at(15)/8; halos=a.at(12);
        copies=a.at(17) && !a.at(16) ? 4:1;
        const uint32_t side=2*a.at(20)+1;
        prefix=30+2*a.at(26)+72+32+3*a.at(25)+side*side+tiles;
        nodes=prefix+tiles*64*6; ids=nodes+tiles*4*64*9; halo=ids+halos;
        if (a.at(5)!=4 || halo+size_t(halos)*(1+64*copies)!=a.size())
            throw std::runtime_error("changed tile layout");
    }
    uint32_t site(unsigned t) const {return prefix+t*64*6;}
    uint32_t node(unsigned t,unsigned l) const {return nodes+(l*tiles+t)*64*9;}
    uint32_t occupancy(unsigned t) const {return halo+t*(1+copies*64);}
};

inline void apply_commits(Words& before,const patch_live::Batch& batch) {
    Layout m(before);
    auto slot=[&](unsigned n) {
        unsigned l=n/(m.nx*m.ny), x=n%m.nx, y=(n/m.nx)%m.ny;
        unsigned id=(y/8)*((m.nx+7)/8)+x/8;
        auto start=before.begin()+m.prefix-m.tiles, end=start+m.tiles;
        auto it=std::lower_bound(start,end,id);
        if (it==end || *it!=id || l>=4) throw std::runtime_error("committed slot missing");
        unsigned t=unsigned(it-start), pos=y%8*8+x%8;
        return std::make_pair(m.node(t,l)+9*pos,m.site(t)+6*pos);
    };
    for (const auto& pop:batch.pops) {
        const auto& r=pop.words;
        auto here=slot(r[0]);
        before[here.first+3]|=0x1000u;
        before[here.second+1]=r[5]; before[here.second+2]=r[6];
        for (unsigned j=0;j<r[2];++j) {
            const auto* offer=r.data()+7+6*j;
            std::copy_n(offer+2,4,before.begin()+slot(offer[0]).first);
        }
    }
}

inline unsigned definition_size(const Words& wire,uint32_t ref) {
    unsigned mode=ref>>27, at=wire[3]+(ref & (forward_vectors::previous_bit-1));
    if (!mode) return 64;
    if (mode==1) return 1;
    if (mode<=16) return mode+(mode==2?2:mode<=4?4:8);
    if (mode==18) return 2+2*wire.at(at+1);
    if (mode!=17) throw std::runtime_error("invalid residual mode");
    unsigned bits=__builtin_popcount(wire.at(at+2))+__builtin_popcount(wire.at(at+3));
    return 4+(bits*wire.at(at+1)+31)/32;
}

inline Words pack(const Words& now,const Words& before,const Words& ordinary) {
    Layout m(now), old(before);
    if (ordinary[0]!=1 || now[2]!=1 || before[2]!=0 || now[1]!=before[1] ||
        old.nx!=m.nx || old.ny!=m.ny || old.copies!=m.copies || before[7]!=now[7])
        return ordinary;
    unsigned dirs=4+m.prefix+2*m.halos;
    Words out(ordinary.begin(),ordinary.begin()+dirs), refs, payload, corrections;
    out[0]=2;
    out.insert(out.end(),{old.prefix,old.tiles,old.halos,0});
    std::map<uint32_t,uint32_t> relocated;
    auto direct=[&](unsigned first,unsigned n) {
        out.push_back(unsigned(refs.size()));
        for (unsigned i=0;i<n;++i) {
            uint32_t ref=ordinary.at(dirs+first+i);
            if (!(ref & forward_vectors::previous_bit)) {
                auto [it,fresh]=relocated.emplace(ref,0);
                if (fresh) {
                    it->second=(ref & (31u<<27)) | unsigned(payload.size());
                    unsigned start=ordinary[3]+(ref & (forward_vectors::previous_bit-1));
                    payload.insert(payload.end(),ordinary.begin()+start,
                                   ordinary.begin()+start+definition_size(ordinary,ref));
                }
                ref=it->second;
            }
            refs.push_back(ref);
        }
    };
    auto diff=[&](unsigned dst,unsigned src,unsigned count) {
        for (unsigned j=0;j<count;++j) if (now[dst+j]!=before[src+j])
            corrections.insert(corrections.end(),{dst+j,now[dst+j]});
    };
    auto find_old=[&](unsigned start,unsigned n,unsigned id) {
        auto a=before.begin()+start, b=a+n, it=std::lower_bound(a,b,id);
        return it!=b && *it==id ? unsigned(it-a) : n;
    };
    for (unsigned t=0;t<m.tiles;++t) {
        unsigned i=find_old(old.prefix-old.tiles,old.tiles,now[m.prefix-m.tiles+t]);
        if (i==old.tiles) {direct(42*t,42); continue;}
        out.push_back(shared_tile|i);
        diff(m.site(t),old.site(i),6*64);
        for (unsigned l=0;l<4;++l) diff(m.node(t,l),old.node(i,l),9*64);
    }
    for (unsigned t=0;t<m.halos;++t) {
        unsigned i=find_old(old.ids,old.halos,now[m.ids+t]);
        if (i==old.halos) {direct(42*m.tiles+t*m.copies,m.copies); continue;}
        out.push_back(shared_tile|i);
        diff(m.occupancy(t)+1,old.occupancy(i)+1,64*m.copies);
    }
    out.insert(out.end(),refs.begin(),refs.end());
    out[3]=unsigned(out.size());
    out.insert(out.end(),payload.begin(),payload.end());
    out[dirs+3]=unsigned(out.size());
    out.insert(out.end(),corrections.begin(),corrections.end());
    return out.size()<ordinary.size() ? out : ordinary;
}
}
