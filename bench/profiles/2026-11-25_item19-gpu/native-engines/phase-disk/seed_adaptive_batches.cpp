// SPDX-License-Identifier: AGPL-3.0-or-later
// Host-only transaction experiment. The driver supplies a copy of the resident
// header with its label subscript instrumented to collect the snapshot read set.
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <functional>
#include <stdexcept>
#include <vector>
#include "tracked.hpp"

using namespace resident;
namespace fs = std::filesystem;
static_assert(std::endian::native == std::endian::little);

void check(bool value, const char* why) {
    if (!value) throw std::runtime_error(why);
}

template<class T> std::vector<T> read(const fs::path& path) {
    auto bytes = fs::file_size(path);
    check(bytes % sizeof(T) == 0, "partial input record");
    std::vector<T> v(bytes / sizeof(T));
    std::ifstream in(path, std::ios::binary);
    in.exceptions(std::ios::badbit | std::ios::failbit);
    if (bytes) in.read(reinterpret_cast<char*>(v.data()), bytes);
    return v;
}

template<class T> bool equal_record(const T& a, const T& b) {
    return std::memcmp(&a, &b, sizeof(T)) == 0;
}

struct Indexed { U id; Label label; };
struct SiteControl { U id, valid, occ, own; };
struct Flags { U id, flags; };
static_assert(sizeof(Indexed) == 20);

struct Control {
    std::vector<Event> raw;
    std::vector<K> accepted;
    std::vector<Offer> offers;
    size_t pops = 0, pushes = 0;
    explicit Control(const fs::path& p): raw(read<Event>(p/"raw")),
        accepted(read<K>(p/"accepted")), offers(read<Offer>(p/"offers")) {}
};

enum class ConflictReason { none, label, site, cache, unavailable };

struct Proposal {
    K key;
    U cache_before;
    State state{};
    std::vector<Touch> labels;
    I site = -1;
    Site site_before{}, site_after{};
    std::array<Offer,11> offers{};

    Proposal(Input input, Label* store, Site* sites, U stage, U cache, K k):
        key(k), cache_before(cache) {
        U stride = input.m.nx * input.m.ny;
        site = lookup(sites, input.ns, U(k) % stride);
        if (site >= 0) site_before = sites[site];
        labels.reserve(24);
        // All writes are private. The one-key heap records pushes locally, and
        // mutable labels/site are restored before the next speculative lane.
        K private_heap[12] = {k};
        state.stage = stage;
        state.heap_size = 1;
        state.cache_valid = cache;
        Work w{{store, &labels}, nullptr, sites, private_heap, 12, nullptr, 0};
        Log log{};
        log.offers = offers.data();
        log.offers_cap = offers.size();
        Loop{input, w, log, state}.run(1);
        for (auto& t : labels) {
            t.after = store[t.index];
            store[t.index] = t.before;
        }
        if (site >= 0) {
            site_after = sites[site];
            sites[site] = site_before;
        }
    }

    ConflictReason conflict(const Label* current, const Site* sites, U cache) const {
        for (const auto& t : labels)
            if (!equal_record(t.before, current[t.index])) return ConflictReason::label;
        if (state.via_calls && site >= 0 && !equal_record(site_before, sites[site])) return ConflictReason::site;
        if (cache_before != cache) return ConflictReason::cache;
        if (state.status != Running) return ConflictReason::unavailable;
        return ConflictReason::none;
    }
};

struct Counts {
    U batches=0, proposals=0, raw=0, accepted=0, track=0, via=0, max_accept=0, empty=0;
    U failed_proposals=0;
    U preempt=0, label=0, site=0, cache=0, missing=0, barrier=0, goal=0, full=0;
    void print(U width, U stage) const {
        std::cout << width << ',' << stage;
        for (auto x : {batches,proposals,raw,accepted,track,via,max_accept,empty,
                       failed_proposals,preempt,label,site,cache,missing,barrier,goal,full}) std::cout << ',' << x;
        std::cout << '\n';
    }
};

struct Search {
    fs::path dir;
    Meta m;
    std::vector<Node> nodes;
    std::vector<Edge> edges;
    std::vector<Site> sites;
    Input input;
    std::vector<Label> labels;
    std::vector<K> heap;
    U row, cache, border;
    Control control;

    explicit Search(const fs::path& p): dir(p), m(read<Meta>(p/"meta").at(0)),
        nodes(read<Node>(p/"nodes")), edges(read<Edge>(p/"edges")), sites(read<Site>(p/"sites")),
        input{m,nodes.data(),edges.data(),U(nodes.size()),U(edges.size()),U(sites.size())},
        labels(nodes.size()), heap(read<K>(p/"queue")), row(m.first), cache(m.cache_valid),
        border(m.border), control(p) {
        for (size_t i=0; i<nodes.size(); ++i) labels[i].flags = nodes[i].fixed;
        for (auto rec : read<Indexed>(dir/"labels")) labels.at(index(rec.id)) = rec.label;
    }

    I index(U id) const { return lookup(nodes.data(),input.nn,id); }

    void snapshot(const char* name) const {
        auto sorted = heap;
        std::sort(sorted.begin(), sorted.end());
        check(sorted == read<K>(dir/name), name);
    }

    void activate(U stage) {
        snapshot(stage == 0 ? "pre1" : "pre2");
        std::vector<bool> pending(nodes.size());
        for (auto k : heap) pending.at(index(U(k))) = true;
        heap.clear();
        for (size_t i=0; i<pending.size(); ++i) {
            const auto& a = labels[i];
            if (!pending[i] || (a.flags & 16)) continue;
            check(a.seen == m.gen && (nodes[i].present & (2u << stage)), "rekey field");
            float h = nodes[i].h[stage];
            if (__builtin_isfinite(h)) heap.push_back(priority(a.g+h,nodes[i].id));
        }
        std::make_heap(heap.begin(),heap.end(),std::greater<K>());
        snapshot(stage == 0 ? "post1" : "post2");
    }

    std::vector<K> peek(U width) {
        std::vector<K> keys;
        auto end = heap.end();
        while (keys.size()<width && end!=heap.begin()) {
            keys.push_back(heap.front());
            std::pop_heap(heap.begin(),end--,std::greater<K>());
        }
        while (end!=heap.end()) std::push_heap(heap.begin(),++end,std::greater<K>());
        return keys;
    }

    void retire(const Proposal& p) {
        std::pop_heap(heap.begin(),heap.end(),std::greater<K>());
        check(heap.back()==p.key,"retire minimum");
        heap.pop_back();
        Event e{row+1,U(p.key),U(p.key>>32)};
        check(equal_record(e,control.raw.at(control.pops++)),"raw pop mismatch");
        if (p.state.accepted_count) {
            check(p.key == control.accepted.at(row++),"accepted key mismatch");
        }
        for (const auto& t : p.labels) labels[t.index] = t.after;
        if (p.state.via_calls && p.site >= 0) sites[p.site] = p.site_after;
        cache = p.state.cache_valid;
        border |= p.state.border;
        for (U i=0; i<p.state.offer_count; ++i) {
            auto offer = p.offers[i];
            offer.e.row = row;
            check(equal_record(offer,control.offers.at(control.pushes++)),"directed offer or label mismatch");
            heap.push_back((K(offer.e.high)<<32)|offer.e.id);
            std::push_heap(heap.begin(),heap.end(),std::greater<K>());
        }
    }

    void verify_exit(U goal) const {
        check(control.pops==control.raw.size() && control.pushes==control.offers.size()
              && row==control.accepted.size(),"incomplete stream");
        snapshot("exit-queue");
        std::vector<Indexed> live;
        std::vector<Flags> fixed;
        for (size_t i=0;i<nodes.size();++i) {
            if (labels[i].seen==m.gen) live.push_back({nodes[i].id, labels[i]});
            else if (labels[i].flags) fixed.push_back({nodes[i].id,labels[i].flags});
        }
        auto same = [](auto a, auto b) { return equal_record(a,b); };
        auto expected = read<Indexed>(dir/"exit-labels");
        check(std::equal(live.begin(),live.end(),expected.begin(),expected.end(),same),"exit labels");
        auto flags = read<Flags>(dir/"exit-flags");
        check(std::equal(fixed.begin(),fixed.end(),flags.begin(),flags.end(),same),"exit flags");
        auto exit_sites = read<SiteControl>(dir/"exit-sites");
        U verified=0;
        for (auto v : sites) if (v.valid || v.own) {
            I i=lookup(exit_sites.data(),U(exit_sites.size()),v.id);
            SiteControl actual{v.id,v.valid,v.occ,v.own};
            check(i>=0 && equal_record(actual,exit_sites[i]),"forward exit site");
            ++verified;
        }
        check(verified==182648,"forward site count");
        std::vector<U> path{row,border,1};
        for (I n=I(goal); n>=0; n=labels.at(index(n)).parent) {
            check(path.size()<=labels.size(),"cyclic path");
            path.push_back(U(n));
        }
        std::reverse(path.begin()+3,path.end());
        check(path==read<U>(dir/"exit"),"goal path or border");
    }

    void run(U width) {
        for (U stage=0; stage<2; ++stage) {
            activate(stage);
            Counts c;
            for (;;) {
                auto keys=peek(width);
                check(!keys.empty(),"empty frontier");
                std::vector<Proposal> lanes;
                lanes.reserve(keys.size());
                for (auto k: keys) {
                    lanes.emplace_back(input,labels.data(),sites.data(),stage,cache,k);
                    c.failed_proposals += lanes.back().state.status != Running;
                }
                ++c.batches;
                c.proposals+=U(lanes.size());
                U before=row, retired=0;
                bool barrier=false, goal=false;
                for (auto& p : lanes) {
                    if (heap.front()!=p.key) { ++c.preempt; break; }
                    auto reason=p.conflict(labels.data(),sites.data(),cache);
                    if (reason!=ConflictReason::none) {
                        switch (reason) {
                            case ConflictReason::label: ++c.label; break;
                            case ConflictReason::site: ++c.site; break;
                            case ConflictReason::cache: ++c.cache; break;
                            case ConflictReason::unavailable: ++c.missing; break;
                            case ConflictReason::none: break;
                        }
                        break;
                    }
                    retire(p);
                    ++retired;
                    c.track+=p.state.tracks;
                    c.via+=p.state.vias;
                    if (p.state.phase==4) { verify_exit(p.state.goal); goal=true; ++c.goal; break; }
                    if (stage==0 && row==m.second) { barrier=true; ++c.barrier; break; }
                }
                check(retired!=0,"batch cannot retire first lane");
                c.raw+=retired;
                c.accepted+=row-before;
                c.max_accept=std::max(c.max_accept,row-before);
                c.empty+=row==before;
                if (retired==lanes.size() && !goal && !barrier) ++c.full;
                if (goal || barrier) {
                    c.print(width,stage+1);
                    check(goal==(stage==1),"unexpected stage exit");
                    break;
                }
            }
        }
    }
};

int main(int argc, char** argv) try {
    check(argc==3,"usage: check input width");
    U width=std::stoul(argv[2]);
    check(width>=1 && width<=64,"lane range");
    Search(argv[1]).run(width);
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
