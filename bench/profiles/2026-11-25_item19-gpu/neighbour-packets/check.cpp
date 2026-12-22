// SPDX-License-Identifier: AGPL-3.0-or-later
#include "packet.hpp"
#include <array>
#include <cmath>
#include <iostream>

int main(int argc,char** argv) {
    using namespace kr;
    using namespace neighbours;
    if(argc!=2) throw std::runtime_error("usage: check cpu|sync (set HR_PACKET_SHADER for sync)");
    struct Node { float g; uint8_t dir,flags; int parent; };
    std::array<Node,13> nodes{};
    detail::RadixHeap open;
    for(int i=1;i<=12;++i) {
        nodes[i]={float(i)*0.85f,uint8_t(i%8),0,i-1};
        open.push(detail::heap_key(float(i),i));
    }
    open.push(detail::heap_key(1.5f,1));
    nodes[3].flags=1;
    constexpr float pressure=0.85f;
    auto edge=[&](int n,int d) {
        return Edge{nodes[n].g,1.4142135f,d==0 ? 0.0f : 0.85f,0.125f*float(d),uint32_t(d),d};
    };
    Probe probe(argv[1],512);
    probe.new_window();
    auto pop=[&](int n) { return probe.pop(open,nodes,n,1,pressure,edge); };
    if(pop(0)!=nullptr || probe.candidates!=11 || open.size()!=13) throw std::runtime_error("bad snapshot");
    if(probe.cells) {
        if(probe.outputs!=8) throw std::runtime_error("cell packet did not deduplicate destinations");
        nodes[1].dir=7;nodes[1].g=21.0f;
        for(int d=0;d<8;++d) {
            const auto* price=probe.cell_price(d);
            const float h=1.0f+0.125f*float(d);
            const float expected=d==0 ? h : h*(1.0f+pressure*float(d));
            if(!price || *price!=std::bit_cast<uint32_t>(expected)) throw std::runtime_error("incorrect cell price");
        }
        probe.new_window();
        if(probe.cell_price(1)) throw std::runtime_error("cell price outlived window");
        std::cout<<"Verified unique destination prices, changed labels and window boundary.\n";
        return 0;
    }
    nodes[1].parent=10; // Costs only depend on g, direction and the fixed window maps.
    auto* hit=pop(1);
    if(!hit) throw std::runtime_error("expected real cost hit");
    for(int d=0;d<8;++d)
        if(hit[d]!=std::bit_cast<uint32_t>(edge(1,d).cost(pressure))) throw std::runtime_error("wrong cost bits");
    nodes[2].dir^=1;
    nodes[4].g=std::nextafter(nodes[4].g,100.0f);
    if(pop(2) || pop(3) || pop(4)) throw std::runtime_error("stale, expanded or changed candidate");
    probe.new_window();
    if(pop(1)) throw std::runtime_error("reused an earlier window");
    std::cout<<"Verified exact costs, duplicate keys, label changes and window boundary.\n";
}
