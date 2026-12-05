// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <array>
#include <chrono>
#include <unordered_map>

namespace patch_live {
struct ForwardBlocks {
    using Block=std::array<uint32_t,4>;
    struct Hash {
        std::size_t operator()(const Block& words) const noexcept {
            std::size_t h=0;
            for (auto w:words) h=(h^w)*1099511628211ull;
            return h;
        }
    };
    std::unordered_map<Block,uint32_t,Hash> ids;
    id<MTLBuffer> resident=nil;
    unsigned ordinal=0;
    std::vector<uint32_t> pack(const std::vector<uint32_t>& src,unsigned window,unsigned part) {
        if (!part) { ids.clear(); resident=nil; ordinal=window; }
        else if (part!=1 || window!=ordinal) throw std::runtime_error("forward dictionary window differs");
        const unsigned base=unsigned(ids.size());
        std::vector<Block> added;
        std::vector<uint32_t> refs;
        for (std::size_t i=0;i<src.size();i+=4) {
            Block block{};
            std::copy_n(src.begin()+i,std::min<std::size_t>(4,src.size()-i),block.begin());
            auto [it,fresh]=ids.emplace(block,unsigned(ids.size()));
            if (fresh) added.push_back(block);
            refs.push_back(it->second);
        }
        const unsigned span=ids.size()<=65536 ? 2u : 1u;
        const auto nrefs=(refs.size()+span-1)/span;
        std::vector<uint32_t> wire{uint32_t(4*src.size()),16u,base,unsigned(added.size())};
        if (4*added.size()+nrefs>=src.size()) {
            for (const auto& block:added) ids.erase(block);
            wire[1]=wire[3]=0;
            wire.insert(wire.end(),src.begin(),src.end());
        } else {
            for (const auto& block:added) wire.insert(wire.end(),block.begin(),block.end());
            if (span==1) wire.insert(wire.end(),refs.begin(),refs.end());
            else for (std::size_t i=0;i<refs.size();i+=2)
                wire.push_back(refs[i] | (i+1<refs.size() ? refs[i+1]<<16 : 0u));
        }
        return wire;
    }
};
}
