// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <array>

namespace backward_patch {
// One descriptor covers a contiguous run of first-use records on one layer.
struct PackedRows {
    std::vector<U> descriptors, values;

    unsigned field(const std::array<U,64>& v,unsigned n) {
        auto limits=std::minmax_element(v.begin(),v.begin()+n);
        const U base=*limits.first;
        if (base==*limits.second) {
            if (!base) return 0;
            values.push_back(base);
            return 1;
        }
        unsigned width=0;
        for (U range=*limits.second-base;range;range>>=1) ++width;
        const unsigned packed=(n*width+31)/32;
        unsigned different=0;
        std::uint64_t mask=0;
        for (unsigned i=0;i<n;++i) if (v[i]!=v[0]) {
            mask|=std::uint64_t(1)<<i;
            ++different;
        }
        if (4+different<n && 4+different<2+packed) {
            values.insert(values.end(),{33,v[0],U(mask),U(mask>>32)});
            for (unsigned i=0;i<n;++i) if (v[i]!=v[0]) values.push_back(v[i]);
            return 3;
        }
        if (2+packed>=n) {
            values.insert(values.end(),v.begin(),v.begin()+n);
            return 2;
        }
        values.insert(values.end(),{width,base});
        std::uint64_t acc=0;
        unsigned bits=0;
        for (unsigned i=0;i<n;++i) {
            acc|=std::uint64_t(v[i]-base)<<bits;
            bits+=width;
            if (bits>=32) {
                values.push_back(U(acc));
                acc>>=32;
                bits-=32;
            }
        }
        if (bits) values.push_back(U(acc));
        return 3;
    }

    template<class T>
    void run(unsigned kind,unsigned dest,const T* src,unsigned n) {
        const unsigned unit=sizeof(T)==2 ? 2 : 4;
        unsigned format=n|(kind<<7);
        const auto offset=U(values.size());
        const auto bytes=reinterpret_cast<const unsigned char*>(src);
        for (unsigned col=0;col<sizeof(T)/unit;++col) {
            std::array<U,64> lane{};
            for (unsigned i=0;i<n;++i)
                std::memcpy(&lane[i],bytes+sizeof(T)*i+col*unit,unit);
            format|=field(lane,n)<<(10+2*col);
        }
        descriptors.insert(descriptors.end(),{dest,offset,format});
    }

    std::vector<U> packet() const {
        std::vector<U> wire{U(descriptors.size()/3)};
        wire.insert(wire.end(),descriptors.begin(),descriptors.end());
        wire.insert(wire.end(),values.begin(),values.end());
        return wire;
    }
};
}
