# SPDX-License-Identifier: AGPL-3.0-or-later
"""Instrument a separate CPU source tree and prepare the shader's strict rounding include."""
from pathlib import Path
import shutil
import sys

here=Path(__file__).resolve().parent
root=Path(sys.argv[1])
src=root/"src"
sys.path.insert(0,str(here.parent/"native-via"))
from word_kernel import portable_adapter
(src/"dynamic_vk.hpp").write_text(portable_adapter())
shutil.copy(here.parent/"dynamic-vias/persistent.hpp",src)
shutil.copy(here/"packet.hpp",src)
strict=(here.parent/"forward-batches/live.comp").read_text()
(root/"round_cost.glsl").write_text("const uint inf=0x7f800000u;\n"+strict[strict.index("uint jam("):strict.index("uint state(")])

p=src/"router_internal.hpp"
s=p.read_text().replace('#pragma once','#pragma once\n#include "packet.hpp"',1)
anchor="    void allocate_edge_cache();"
assert s.count(anchor)==1
p.write_text(s.replace(anchor,anchor+'''
    std::unique_ptr<neighbours::Probe> neighbour_packets_;
    bool packet_trace_=false;
    uint64_t trace_hash_=14695981039346656037ull, trace_pops_=0, trace_windows_=0;'''))

p=src/"router_search.cpp"
s=p.read_text()
pos=s.index("    layer_cells_ = layer_cells;",s.index("void GridRouter::allocate()"))
s=s[:pos]+'''    packet_trace_=std::getenv("HR_PACKET_TRACE")!=nullptr;
    const char* packet_mode=std::getenv("HR_PACKET_MODE");
    if ((packet_trace_ || packet_mode) && (opt_.threads!=1 || opt_.speculate!=1))
        throw std::runtime_error("packet study requires one non-speculating worker");
    if (packet_mode) {
        const char* interval=std::getenv("HR_PACKET_INTERVAL");
        if(opt_.bend_cost<0 || opt_.hist_increment<0) throw std::runtime_error("packet study needs nonnegative costs");
        neighbour_packets_=std::make_unique<neighbours::Probe>(packet_mode, interval ? std::stoul(interval) : 32768);
    }
'''+s[pos:]
start=s.index("bool GridRouter::search_window(")
pos=s.index("    ++cx.search_gen;",start)
s=s[:pos]+'''    if(neighbour_packets_) neighbour_packets_->new_window();
    if(packet_trace_) ++trace_windows_;
'''+s[pos:]
pos=s.index("        ++cx.expansions;",pos)
s=s[:pos]+'''        if(packet_trace_) {
            ++trace_pops_;
            trace_hash_=(trace_hash_^trace_windows_)*1099511628211ull;
            trace_hash_=(trace_hash_^top)*1099511628211ull;
        }
'''+s[pos:]
pos=s.index("                for (int d = 0; d < 8; ++d)",s.index("// Fast specialized track loop",pos))
s=s[:pos]+'''                const uint32_t* prepared=nullptr;
                if(neighbour_packets_ && pres>=0) {
                    auto edge_at=[&](int id,int d) {
                        int layer,px,py;
                        decode(id,layer,px,py);
                        const int xx=px+kDx[d],yy=py+kDy[d];
                        const bool inside=xx>=0 && xx<nx_ && yy>=0 && yy<ny_;
                        const int dest=inside ? id+step_n[d] : id;
                        const auto& rec=nodes[id];
                        return neighbours::Edge{rec.g,dir_step_[layer][d],bend_tab[std::min<int>(8,rec.dir)][d],
                                                hist_arr[dest],cnt_arr[dest],inside ? dest : -1};
                    };
                    prepared=neighbour_packets_->pop(open,cx.nodes,n,kFlagExpanded,pres,edge_at);
                }
'''+s[pos:]
a=s.index("                    const float h_term",pos)
b=s.index("                    if (!seen)",a)
s=s[:a]+'''                    float ng;
                    const uint32_t* cell=neighbour_packets_ ? neighbour_packets_->cell_price(nb) : nullptr;
                    if(prepared || cell) {
                        ng=cell ? gn+(step*std::bit_cast<float>(*cell)+bend) : std::bit_cast<float>(prepared[d]);
                        neighbour_packets_->used_cost();
                        if(neighbour_packets_->verify) {
                            const float h_term=1.0f+hist_arr[nb];
                            const float nc=occ==0 ? h_term : h_term*(1.0f+pres*static_cast<float>(occ));
                            if ((cell && *cell!=std::bit_cast<uint32_t>(nc)) ||
                                std::bit_cast<uint32_t>(ng)!=std::bit_cast<uint32_t>(gn+(step*nc+bend)))
                                throw std::runtime_error("prepared track cost differs from live CPU");
                        }
                    } else {
                        const float h_term=1.0f+hist_arr[nb];
                        const float nc=occ==0 ? h_term : h_term*(1.0f+pres*static_cast<float>(occ));
                        ng=gn+(step*nc+bend);
                    }
'''+s[b:]
b=s.index("                const bool neck_n",a)
key="                        push(do_pathmax && f_pop > fn ? f_pop : fn, nb);"
assert s[a:b].count(key)==2
s=s[:a]+s[a:b].replace(key,key+"\n                        if(prepared || cell) ++neighbour_packets_->pushed;")+s[b:]
p.write_text(s)
p=src/"router.cpp";s=p.read_text()
pos=s.index("{",s.index("void GridRouter::finish_profile("))+1
p.write_text(s[:pos]+'''
    if(packet_trace_) std::cerr<<"packet trace "<<trace_hash_<<" "<<trace_pops_<<" "<<trace_windows_<<"\\n";
    if(neighbour_packets_) {
        const auto& v=*neighbour_packets_;
        std::cerr<<"neighbour packets "<<v.pops<<" pops "<<v.batches<<" batches "<<v.candidates<<" candidates "
                 <<v.matched<<" matches "<<v.used<<" costs "<<v.pushed<<" pushes "<<v.busy_skips<<" busy "<<v.outputs<<" outputs "
                 <<v.ready_observed<<" ready "<<v.ready_within_512<<" ready512 "<<v.late_uses<<" late\\n";
    }
'''+s[pos:])
with (root/"CMakeLists.txt").open("a") as f:
    f.write("\nfind_package(Vulkan REQUIRED)\ntarget_link_libraries(kr_core PRIVATE Vulkan::Vulkan)\n")
