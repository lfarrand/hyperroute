// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <tuple>
#include <vector>

namespace plane_packet {
using Words = std::vector<uint32_t>;
struct Span { uint32_t base, stride, length; };
using Key = std::tuple<unsigned, unsigned, unsigned, unsigned>; // role, tile, layer, field
struct Snapshot {
    Words words;
    std::map<Key,Span> spans;
};
struct Packet {
    Words words;
    uint32_t cold_words = 0, reused = 0, avoided_words = 0;
};
enum Mode : uint32_t { literal, constant, palette, prior };

inline Packet encode(Snapshot& current, const Snapshot* previous) {
    const auto& src = current.words;
    if (src.size()<30 || src[0]!=3 || src[5]!=4 || src[14]!=8 || src[15]%8)
        throw std::runtime_error("unexpected halo header");
    const unsigned tiles=src[15]/8, halos=src[12], layers=src[5];
    const unsigned tile_ids=30+2*src[26]+72+8*layers+3*src[25]+(2*src[20]+1)*(2*src[20]+1);
    const unsigned sites=tile_ids+tiles, nodes=sites+6*64*tiles, halo_ids=nodes+9*64*tiles*layers;
    const unsigned copies=src[17] && !src[16] ? layers : 1;
    const unsigned halo_base=halo_ids+halos, halo_stride=1+64*copies;
    if (tiles>81 || halo_base+uint64_t(halos)*halo_stride!=src.size())
        throw std::runtime_error("unexpected halo payload");
    Packet result;
    Words descriptors, payload;
    unsigned covered=0;
    auto emit=[&](Span span, const Key* key) {
        covered+=span.length;
        uint32_t value=src[span.base], bits=0, mode=constant, distinct=0;
        std::array<uint32_t,16> values{};
        std::array<unsigned,64> codes{};
        for (unsigned i=0;i<span.length;++i) {
            uint32_t word=src[span.base+i*span.stride];
            auto it=std::find(values.begin(),values.begin()+distinct,word);
            if (it==values.begin()+distinct) {
                if (distinct==values.size()) { mode=literal; break; }
                values[distinct++]=word;
            }
            codes[i]=unsigned(it-values.begin());
        }
        if (mode!=literal && distinct>1) {
            bits=distinct<=2 ? 1 : distinct<=4 ? 2 : 4;
            mode=distinct+(span.length*bits+31)/32 < span.length ? palette : literal;
        }
        const unsigned cold=mode==constant ? 0 : mode==literal ? span.length : distinct+(span.length*bits+31)/32;
        if (key) {
            current.spans.emplace(*key,span);
            if (previous && cold) {
                auto it=previous->spans.find(*key);
                if (it!=previous->spans.end() && it->second.length==span.length && it->second.stride==span.stride) {
                    unsigned i=0;
                    while (i<span.length && src[span.base+i*span.stride]==previous->words[it->second.base+i*span.stride]) ++i;
                    if (i==span.length) {
                        mode=prior; value=it->second.base; ++result.reused; result.avoided_words+=cold;
                    }
                }
            }
        }
        if (mode==literal) {
            value=unsigned(payload.size());
            for (unsigned i=0;i<span.length;++i) payload.push_back(src[span.base+i*span.stride]);
        } else if (mode==palette) {
            value=unsigned(payload.size());
            payload.insert(payload.end(),values.begin(),values.begin()+distinct);
            uint32_t packed=0;
            for (unsigned i=0;i<span.length;++i) {
                const unsigned shift=(i*bits)%32;
                packed|=codes[i]<<shift;
                if (shift+bits==32 || i+1==span.length) { payload.push_back(packed); packed=0; }
            }
        }
        descriptors.insert(descriptors.end(),{span.base, span.length|(span.stride<<7)|(mode<<12)|(bits<<16)|(distinct<<20),value});
    };
    auto linear=[&](unsigned base,unsigned length) {
        for (unsigned i=0;i<length;i+=64) emit({base+i,1,std::min(64u,length-i)},nullptr);
    };
    linear(0,sites);
    for (unsigned t=0;t<tiles;++t) {
        for (unsigned f=0;f<6;++f) {
            Key k{0,src[tile_ids+t],0,f}; emit({sites+64*t*6+f,6,64},&k);
        }
        for (unsigned l=0;l<layers;++l) for (unsigned f=0;f<9;++f) {
            Key k{1,src[tile_ids+t],l,f}; emit({nodes+64*(l*tiles+t)*9+f,9,64},&k);
        }
    }
    linear(halo_ids,halos);
    for (unsigned t=0;t<halos;++t) {
        unsigned base=halo_base+t*halo_stride;
        linear(base,1);
        for (unsigned l=0;l<copies;++l) {
            Key k{2,src[halo_ids+t],l,0}; emit({base+1+64*l,1,64},&k);
        }
    }
    if (covered!=src.size()) throw std::runtime_error("incomplete packet");
    result.words={unsigned(descriptors.size()/3)};
    result.words.insert(result.words.end(),descriptors.begin(),descriptors.end());
    result.words.insert(result.words.end(),payload.begin(),payload.end());
    result.cold_words=unsigned(result.words.size())+result.avoided_words;
    return result;
}
}
