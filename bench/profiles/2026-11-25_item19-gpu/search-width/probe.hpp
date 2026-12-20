// SPDX-License-Identifier: AGPL-3.0-or-later
// Machine-independent optimistic batch counts, for the single-worker capture only.
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <fstream>
#include <map>
#include <string>
#include <vector>
namespace width_probe {
struct Totals {
    uint64_t groups=0, nodes=0, singletons=0, max_width=0;
    std::array<uint64_t,4> waves{}; // required batches at widths 8,16,32,64
    void add(uint64_t n) {
        if (!n) return;
        groups++; nodes+=n; singletons+=(n==1); max_width=std::max(max_width,n);
        for (unsigned i=0;i<waves.size();++i) {
            unsigned width=8u<<i;
            waves[i]+=(n+width-1)/width;
        }
    }
};
struct Report {
    std::map<std::string,std::array<Totals,3>> phases;
    ~Report() {
        std::ofstream f("search-width.tsv");
        f<<"phase\tmodel\texpansions\tgroups\tsingletons\tmax\tsteps8\tsteps16\tsteps32\tsteps64\n";
        for (auto& [phase,models]:phases) for (unsigned i=0;i<3;++i) {
            auto& t=models[i];
            f<<phase<<'\t'<<i<<'\t'<<t.nodes<<'\t'<<t.groups<<'\t'<<t.singletons<<'\t'<<t.max_width;
            for (auto x:t.waves) f<<'\t'<<x;
            f<<'\n';
        }
    }
};
struct Writes {
    std::vector<uint32_t> epoch;
    uint32_t serial=0;
    void advance() {
        if (++serial==0) { std::fill(epoch.begin(),epoch.end(),0); ++serial; }
    }
};
struct Window {
    static inline Report report;
    static inline Writes equal, any;
    std::array<Totals,3>& totals;
    uint64_t raw_n=0, equal_n=0, any_n=0;
    uint32_t last_f=0;
    Window(const std::string& phase,size_t size):totals(report.phases[phase]) {
        equal.epoch.resize(size); any.epoch.resize(size);
    }
    void flush() {
        totals[0].add(raw_n); totals[1].add(equal_n); totals[2].add(any_n);
        raw_n=equal_n=any_n=0;
    }
    ~Window(){flush();}
    void expand(uint32_t key,int node) {
        const bool different=key!=last_f;
        if (different) { totals[0].add(raw_n); raw_n=0; }
        if (!equal_n || different || equal.epoch[node]==equal.serial) {
            totals[1].add(equal_n); equal_n=0; equal.advance();
        }
        if (!any_n || any.epoch[node]==any.serial) {
            totals[2].add(any_n); any_n=0; any.advance();
        }
        last_f=key;
        ++raw_n; ++equal_n; ++any_n;
    }
    void push(int node) {
        if(equal_n) equal.epoch[node]=equal.serial;
        if(any_n) any.epoch[node]=any.serial;
    }
};
}
