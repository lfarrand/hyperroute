// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <bit>
#include <fstream>
#include <unordered_set>

namespace crossing {
struct Writer {
    std::ofstream out;
    void start(const char* name) {
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out.open(name, std::ios::binary);
    }
    template<class T> void value(const T& x) { out.write(reinterpret_cast<const char*>(&x), sizeof(x)); }
    void words(std::initializer_list<uint32_t> row) {
        out.write(reinterpret_cast<const char*>(row.begin()), row.size()*sizeof(uint32_t));
    }
};

struct Audit {
    Writer keys, fields, cells, visits, edges, vias, near, offers, raw, meta;
    std::unordered_set<uint32_t> known_cells;
    std::unordered_set<uint64_t> known_fields;
    bool active=false;
    uint32_t row=0;
    void start() {
        keys.start("accepted"); fields.start("fields"); cells.start("cells"); visits.start("probes");
        edges.start("edges"); vias.start("vias"); near.start("near"); offers.start("offers"); raw.start("raw"); meta.start("meta");
    }
    void field(unsigned stage, uint32_t n, float h) {
        if (known_fields.insert((uint64_t(stage)<<32)|n).second)
            fields.words({stage,n,std::bit_cast<uint32_t>(h)});
        visits.words({row,n,std::bit_cast<uint32_t>(h)});
    }
    template<class Queue> void queue(const char* name, Queue copy) {
        Writer file;
        file.start(name);
        while (!copy.empty()) file.value(copy.pop());
    }
    template<class Nodes, class Sites>
    void sparse(const char* flag_name, const char* site_name, const Nodes& nodes, const Sites& sites, uint32_t gen) {
        Writer flags, memo;
        flags.start(flag_name);
        memo.start(site_name);
        for (uint32_t i=0; i<nodes.size(); ++i) {
            uint32_t fixed = nodes[i].flags & 15u;
            if (nodes[i].seen != gen && fixed) flags.words({i, fixed});
        }
        for (uint32_t i=0; i<sites.size(); ++i) {
            if (sites[i].seen == gen || sites[i].own) {
                memo.words({i, uint32_t(sites[i].seen == gen), sites[i].seen == gen ? uint32_t(sites[i].occ) : 0u,
                            uint32_t(sites[i].own)});
            }
        }
    }
    template<class Nodes> void labels(const char* name, const Nodes& nodes, uint32_t gen) {
        Writer file;
        file.start(name);
        for (uint32_t i=0; i<nodes.size(); ++i)
            if (nodes[i].seen==gen) { file.value(i); file.value(nodes[i]); }
    }
};
}
