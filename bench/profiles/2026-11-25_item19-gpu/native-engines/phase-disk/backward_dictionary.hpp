// SPDX-License-Identifier: AGPL-3.0-or-later
// Isolated M4 study. IDs denote immutable blocks for one live backward heap.
#pragma once
#include <array>
#include <unordered_map>

namespace backward_patch {
template<std::size_t N> struct BlockHash {
    std::size_t operator()(const std::array<U,N>& words) const noexcept {
        std::size_t value=0;
        for (auto w:words) value=(value^w)*1099511628211ull;
        return value;
    }
};
template<std::size_t N> struct BlockTable {
    using Block=std::array<U,N>;
    std::unordered_map<Block,U,BlockHash<N>> ids;
    id<MTLBuffer> storage=nil;
    U intern(const Block& block,id<MTLCommandBuffer> command,std::size_t& relocated) {
        auto [it,added]=ids.emplace(block,static_cast<U>(ids.size()));
        if (added) {
            if (ids.size()>storage.length/sizeof(Block)) {
                auto length=storage.length;
                auto larger=[storage.device newBufferWithLength:2*length options:MTLResourceStorageModeShared];
                auto copy=[command blitCommandEncoder];
                if (!larger || !copy) throw std::bad_alloc();
                [copy copyFromBuffer:storage sourceOffset:0 toBuffer:larger destinationOffset:0 size:length];
                [copy endEncoding];
                relocated+=length;
                storage=larger;
            }
            std::memcpy(static_cast<char*>(storage.contents)+it->second*sizeof(Block),block.data(),sizeof(Block));
        }
        return it->second;
    }
    void allocate(id<MTLDevice> device) {
        storage=[device newBufferWithLength:65536*sizeof(Block) options:MTLResourceStorageModeShared];
        if (!storage) throw std::bad_alloc();
    }
};

struct InputDictionary {
    BlockTable<4> leaves;
    BlockTable<8> groups;
    id<MTLBuffer> decoded=nil;
    std::vector<U> indices;
    std::vector<unsigned char> top;
    std::vector<unsigned char> dense;

    void encode(id<MTLCommandBuffer> command,std::size_t& relocated) {
        indices.clear();
        for (std::size_t i=0;i<dense.size();i+=128) {
            std::array<U,8> group{};
            for (unsigned j=0;j<8 && i+j*16<dense.size();++j) {
                auto pos=i+j*16;
                std::array<U,4> leaf{};
                std::memcpy(leaf.data(),dense.data()+pos,std::min<std::size_t>(16,dense.size()-pos));
                group[j]=leaves.intern(leaf,command,relocated);
            }
            indices.push_back(groups.intern(group,command,relocated));
        }
        if (groups.ids.size()>65536) {
            top.resize(indices.size()*4);
            std::memcpy(top.data(),indices.data(),top.size());
        } else {
            top.resize((indices.size()*2+3)&~std::size_t(3));
            std::fill(top.end()-(top.size()-indices.size()*2),top.end(),0);
            for (std::size_t i=0;i<indices.size();++i) {
                auto id=static_cast<unsigned short>(indices[i]);
                std::memcpy(top.data()+2*i,&id,2);
            }
        }
    }
};
}
