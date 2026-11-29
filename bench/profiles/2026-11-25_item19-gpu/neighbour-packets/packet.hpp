// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include "astar_heap.hpp"
#include "persistent.hpp"
#include <bit>
#include <cstdlib>
#include <memory>
#include <string_view>
#include <unordered_map>

namespace kr::neighbours {
struct Edge {
    float g, step, bend, history;
    uint32_t occupancy;
    int destination=-1;
    float cost(float pressure) const {
        const float h=1.0f+history;
        const float price=occupancy==0 ? h : h*(1.0f+pressure*static_cast<float>(occupancy));
        return g+(step*price+bend);
    }
};
struct Label { uint32_t g; uint8_t dir; size_t offset; };
class Probe {
    static constexpr size_t width=256, horizon=512;
    std::unordered_map<int,Label> labels;
    std::vector<uint32_t> input, host_result;
    std::unordered_map<int,size_t> destinations;
    std::unique_ptr<dyn_via::PersistentKernel> kernel;
    const uint32_t* ready{};
    bool pending{}, cpu{}, sync{};
    const char* shader{};
    uint64_t window{}, packet_window{}, issued_at{}, period;
    void collect() {
        ready=kernel->collect();
        pending=false;
    }
public:
    bool cells,verify;
    uint64_t outputs{}, ready_observed{}, ready_within_512{}, late_uses{};
    const uint32_t* cell_price(int id) const {
        if(!cells || !ready || packet_window!=window) return nullptr;
        const auto it=destinations.find(id);
        return it==destinations.end() ? nullptr : ready+it->second;
    }
    void used_cost() {
        ++used;
        if (pops-issued_at>horizon) ++late_uses;
    }
    uint64_t pops{}, batches{}, candidates{}, matched{}, used{}, pushed{}, busy_skips{};
    Probe(std::string_view mode,uint64_t interval)
        : cpu(mode=="cpu" || mode=="cells-cpu"),sync(mode=="sync" || mode=="cells-sync"),shader(std::getenv("HR_PACKET_SHADER")),period(interval),
          cells(mode.starts_with("cells-")),verify(std::getenv("HR_PACKET_VERIFY")!=nullptr) {
        if ((!cpu && !sync && mode!="async" && mode!="cells-async") || (!cpu && !shader) || interval<horizon)
            throw std::runtime_error("invalid packet mode, shader or interval");
    }
    void new_window() { ++window; ready=nullptr; }
    template<class Nodes, class EdgeAt>
    const uint32_t* pop(const detail::RadixHeap& open,const Nodes& nodes,int n,uint8_t expanded,
                        float pres,EdgeAt edge_at) {
        ++pops;
        if ((pops-1)%period==0 && open.size()>=8) {
            if(pending && !kernel->ready()) ++busy_skips;
            else {
                if(pending) collect();
                ready=nullptr;
                labels.clear(); destinations.clear(); input.clear(); host_result.clear();
                auto snapshot=open;
                while (!snapshot.empty() && labels.size()<width) {
                    int id=detail::heap_node(snapshot.pop());
                    if(id==n || (nodes[id].flags&expanded)) continue;
                    const auto& rec=nodes[id];
                    const Label label{std::bit_cast<uint32_t>(rec.g),rec.dir,labels.size()*8};
                    if(!labels.emplace(id,label).second) continue;
                    for(int d=0;d<8;++d) {
                        Edge edge=edge_at(id,d);
                        if(cells) {
                            if(edge.destination<0 || !destinations.emplace(edge.destination,destinations.size()).second) continue;
                            if(cpu) {
                                const float h=1.0f+edge.history;
                                const float price=edge.occupancy==0 ? h : h*(1.0f+pres*float(edge.occupancy));
                                host_result.push_back(std::bit_cast<uint32_t>(price));
                            } else {
                                input.push_back(std::bit_cast<uint32_t>(edge.history));
                                input.push_back(edge.occupancy);
                            }
                            continue;
                        }
                        if(cpu) host_result.push_back(std::bit_cast<uint32_t>(edge.cost(pres)));
                        else {
                            input.insert(input.end(),{label.g,std::bit_cast<uint32_t>(edge.step),
                                std::bit_cast<uint32_t>(edge.bend),std::bit_cast<uint32_t>(edge.history),edge.occupancy});
                        }
                    }
                }
                packet_window=window; issued_at=pops;
                const auto count=static_cast<uint32_t>(cells ? destinations.size() : labels.size()*8);
                if(count) {
                    outputs+=count;
                    ++batches; candidates+=labels.size();
                    if(cpu) ready=host_result.data();
                    else {
                        if(!kernel) kernel=std::make_unique<dyn_via::PersistentKernel>(shader);
                        kernel->submit({count,std::bit_cast<uint32_t>(pres),uint32_t(cells),0,0,0},input,count);
                        pending=true;
                        if(sync) collect();
                    }
                }
            }
        }
        if(packet_window!=window) return nullptr;
        const uint64_t age=pops-issued_at;
        if(pending && age%16==0 && kernel->ready()) {
            collect();
            ++ready_observed;
            if(age<=horizon) ++ready_within_512;
        }
        if(cells || !ready || age>horizon) return nullptr;
        const auto it=labels.find(n);
        if(it==labels.end() || it->second.g!=std::bit_cast<uint32_t>(nodes[n].g) || it->second.dir!=nodes[n].dir)
            return nullptr;
        ++matched;
        return ready+it->second.offset;
    }
};
} // namespace kr::neighbours
