// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "page_alloc.hpp"
#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace sparse_pages {
using U = std::uint32_t;
constexpr U width = 64, pages_per_slab = 256, missing = UINT32_MAX;
struct Entry { U node, physical; };
struct Buffer {
    std::shared_ptr<void> object;
    void* data{};
};
Buffer allocate(std::size_t bytes);
struct Reply {
    Buffer records;
    std::vector<int> path;
};
Reply gather(const std::vector<Buffer>& slabs, const Buffer& directory, U board_nodes,
             const std::vector<Entry>& entries, const std::vector<std::uint64_t>& masks, int goal, U generation);

inline void save(const std::string& name, const void* data, std::size_t bytes) {
    std::ofstream file(name, std::ios::binary);
    file.exceptions(std::ios::failbit | std::ios::badbit);
    if (bytes) file.write(static_cast<const char*>(data), bytes);
    file.close();
}

template<class T>
struct Store {
    kr::detail::PageVec<T> backing;
    struct Active {
        U ordinal;
        Buffer directory;
        std::vector<Buffer> slabs;
        std::vector<std::uint64_t> masks;
        std::vector<Entry> entries;
        explicit Active(U id, std::size_t size) : ordinal(id) {
            const auto pages = (size + width - 1) / width;
            directory = allocate(pages*sizeof(U));
            std::fill_n(static_cast<U*>(directory.data), pages, missing);
        }
        T& access(U id, const T& original) {
            U& page = static_cast<U*>(directory.data)[id/width];
            if (page == missing) {
                page = static_cast<U>(masks.size());
                if (page % pages_per_slab == 0) slabs.push_back(allocate(width*pages_per_slab*sizeof(T)));
                masks.push_back(0);
            }
            const U local = id % width;
            const auto bit = UINT64_C(1) << local;
            const U physical = page*width + local;
            auto* base = static_cast<T*>(slabs[page/pages_per_slab].data);
            T& record = base[physical % (pages_per_slab*width)];
            if (!(masks[page] & bit)) {
                std::memcpy(&record, &original, sizeof(T));
                masks[page] |= bit;
                entries.push_back({id, physical});
            }
            return record;
        }
    };
    std::unique_ptr<Active> active;
    T& operator[](std::size_t i) { return active ? active->access(i, backing[i]) : backing[i]; }
    const T& operator[](std::size_t i) const { return active ? active->access(i, backing[i]) : backing[i]; }
    void start(U ordinal) {
        static_assert(sizeof(T)==16 && offsetof(T,parent)==4 && offsetof(T,seen)==8 && std::is_trivially_copyable_v<T>);
        if (active || backing.size()>UINT32_MAX) throw std::logic_error("invalid sparse window");
        active = std::make_unique<Active>(ordinal,backing.size());
    }
    void finish(int goal, U generation, std::vector<int>& path) {
        if (!active) return;
        auto& a = *active;
        const auto reply = gather(a.slabs,a.directory,static_cast<U>(backing.size()),a.entries,a.masks,goal,generation);
        const auto* records = static_cast<const T*>(reply.records.data);
        for (std::size_t i=0; i<a.entries.size(); ++i) {
            const Entry e = a.entries[i];
            const auto* slab = static_cast<const T*>(a.slabs[e.physical/(width*pages_per_slab)].data);
            const T& actual = slab[e.physical%(width*pages_per_slab)];
            if (std::memcmp(&actual,&records[i],sizeof(T))) throw std::logic_error("device sparse return differs");
            backing[e.node] = records[i];
        }
        if (goal >= 0) {
            if (reply.path != path) throw std::logic_error("device sparse path differs");
            path = reply.path;
        }
        const std::string stem = "pages-" + std::to_string(a.ordinal);
        save(stem+".entries",a.entries.data(),a.entries.size()*sizeof(Entry));
        save(stem+".records",records,a.entries.size()*sizeof(T));
        save(stem+".path",reply.path.data(),reply.path.size()*sizeof(int));
        std::fprintf(stderr,"hr_sparse_pages %u %zu %u %d %zu %zu %zu %zu\n",a.ordinal,backing.size(),
                     generation,goal,a.entries.size(),a.masks.size(),a.slabs.size(),reply.path.size());
        active.reset();
    }
};
}
