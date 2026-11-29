# SPDX-License-Identifier: AGPL-3.0-or-later
"""Insert the bounded native Vulkan forward search into a separate CPU source tree."""
from pathlib import Path
import sys

here=Path(__file__).resolve().parent
root=Path(sys.argv[1])
capture_only = "--capture-only" in sys.argv[2:]
src=root/"src"
p=src/"router_search.cpp"
s=p.read_text()
a=s.index("bool GridRouter::search_window(")
b=s.index("void GridRouter::mark_neck_zone(",a)
part=s[a:b]
part=part.replace("    const long long e_start = cx.expansions;", '#include "forward_live.inc"\n    const long long e_start = cx.expansions;')
part=part.replace("        ++cx.expansions;", """        if (verify_gpu) {
            ++taken;
            trace=(trace^local(n))*16777619u;
            trace=(trace^std::bit_cast<uint32_t>(f_pop))*16777619u;
        }
        ++cx.expansions;""")
needle="            std::reverse(path.begin(), path.end());"
part=part.replace(needle,needle+"\n            compare_gpu(true);")
needle="    }\n    return false;\n}\n\n"
assert part.count(needle)==1
part=part.replace(needle,"    }\n    compare_gpu(false);\n    return false;\n}\n\n")
headers = ("#include <bit>\n#include <cstdlib>\n#include <fstream>\n#include <iostream>\n"
           if capture_only else '#include "forward_vk.hpp"\n')
p.write_text(headers+s[:a]+part+s[b:])
p=src/"router_internal.hpp"
s=p.read_text().replace("    void allocate_edge_cache();","""    void allocate_edge_cache();
    uint64_t forward_calls_ = 0, forward_done_ = 0, forward_expansions_ = 0;
""")
p.write_text(s)
p=src/"router.cpp"
s=p.read_text()
pos=s.index("{",s.index("void GridRouter::finish_profile("))+1
p.write_text('#include <iostream>\n'+s[:pos]+'''
    if (forward_calls_) std::cerr << "forward GPU " << forward_done_ << " of " << forward_calls_
                                 << " windows " << forward_expansions_ << " expansions\\n";
'''+s[pos:])

# Both capture and live search form the same real data from production CPU tables.
cap=(here/"capture.inc").read_text()
a=cap.index("    put(0x46574431)")
b=cap.index("    snapshot.flush()")
data=cap[a:cap.index("\n}\nauto finish_forward",a)].replace("put(forward_batch_)","put(0)").replace("put(net);","put(net);")
# The weighted variant passes frozen per-cell costs from this exact routing state.
data=data.replace("put(0x46574431);", "put(weighted ? 0x46574432 : 0x46574431);")
data=data.replace("if(cx.nodes[c].g!=0)", "if(!weighted && cx.nodes[c].g!=0)").replace("        put(local(c));", """        put(local(c));
        if(weighted) put(std::bit_cast<uint32_t>(cx.nodes[c].g));""")
data=data.replace("if(hist_[n]!=0)", "if(!weighted && hist_[n]!=0)")
data=data.replace("        if (p.via>=0 && !cx.sites[static_cast<size_t>(y)*nx_+x].own && via_check(cx,net,x,y)>=0) bits|=1024;", """        int via_occ=-1;
        if (p.via>=0 && !cx.sites[static_cast<size_t>(y)*nx_+x].own) via_occ=via_check(cx,net,x,y);
        if(via_occ>=0) bits|=1024;""")
data=data.replace("put(std::bit_cast<uint32_t>(h(l,x,y)));", """put(std::bit_cast<uint32_t>(h(l,x,y)));
        if(weighted) {
            put(std::bit_cast<uint32_t>(node_cost(static_cast<int>(n),cnt[n])));
            put(std::bit_cast<uint32_t>(node_cost(static_cast<int>(n),std::max(via_occ,int(cnt[n])))));
        }""")
head='''const int fw=rx1-rx0+1, fh=ry1-ry0+1;
const char* shader=std::getenv("HR_FORWARD_SHADER");
const bool weighted=std::getenv("HR_FORWARD_WEIGHTED")!=nullptr;
const bool phase_ok=weighted ? (phase_open_.name.starts_with("negotiate ") && pres_>=0 && opt_.hist_increment>=0)
                             : (phase_open_.name=="negotiate 1" && pres_==0);
const bool eligible=shader && opt_.threads==1 && phase_ok && !use_heur && !hard_ && !count_dom && single && !p.has_neck && cx.clipped && cx.concurrent && !prof_corr &&
        !cx.spec_record && static_cast<int64_t>(fw)*fh*nl_<=32768;
std::vector<uint32_t> reply;
uint32_t taken=0,trace=2166136261u;
bool verify_gpu=false;
auto local=[&](int n) { return uint32_t((node_l(n)*fh+node_y(n)-ry0)*fw+node_x(n)-rx0); };
if (eligible) {
    ++forward_calls_;
    std::vector<uint32_t> words;
    words.reserve(82+8*nl_+(weighted?2:1)*sources.size()+(weighted?4:2)*fw*fh*nl_);
    auto put=[&](uint32_t v){words.push_back(v);};
'''
tail='''
    static via_probe::Kernel device(shader);
    reply=device.forward(words,static_cast<uint32_t>(fw*fh*nl_),static_cast<uint32_t>(starts.size()),nl_);
    if(reply[0]==0) {
        ++forward_done_;
        forward_expansions_+=reply[1];
        verify_gpu=std::getenv("HR_FORWARD_VERIFY")!=nullptr;
        if(!verify_gpu) {
            cx.expansions+=reply[1];
            cx.met_edge=(reply[3]!=0);
            if(reply[4]==0) return false;
            path.clear();
            for(size_t k=0;k<reply[4];++k) {
                auto c=reply[5+reply[4]-1-k];
                if(c>=uint32_t(fw*fh*nl_)) throw std::runtime_error("GPU returned invalid path node");
                path.push_back(static_cast<int>(idx(c/(fw*fh),rx0+c%fw,ry0+c/fw%fh)));
            }
            return true;
        }
    } else if(reply[0]!=1) throw std::runtime_error("GPU forward search failed");
}
auto compare_gpu=[&](bool found) {
    if(!verify_gpu) return;
    if(taken!=reply[1] || trace!=reply[2] || cx.met_edge!=(reply[3]!=0) ||
       (found?path.size():0)!=reply[4]) throw std::runtime_error("GPU forward state mismatch");
    if(found) for(size_t k=0;k<path.size();++k)
        if(local(path[k])!=reply[5+path.size()-1-k]) throw std::runtime_error("GPU forward path mismatch");
};
'''
(src/"forward_live.inc").write_text(head+data+tail)

if capture_only:
    sys.exit(0)

# Reuse the native via prototype's single-buffer Vulkan program. The shader initializes its own scratch.
s=(here.parent/"native-via/via_gpu.hpp").read_text()
a=s.index("    void run(")
b=s.index("        VkBufferCreateInfo",a)
s=s[:a]+'''    std::vector<uint32_t> forward(const std::vector<uint32_t>& input,uint32_t nodes,uint32_t seeds,uint32_t layers) {
        uint32_t start=static_cast<uint32_t>(input.size()),heap=start+5*nodes,cap=2*nodes+seeds+layers+8;
        uint32_t result=heap+2*cap;
        VkDeviceSize bytes=4ull*(result+5+nodes);
        if(bytes>properties.limits.maxStorageBufferRange) throw std::runtime_error("forward buffer exceeds GPU limit");
'''+s[b:]
a=s.index("        ptr[3*words");b=s.index("        VkDescriptorBufferInfo",a)
s=s[:a]+'''        std::memcpy(ptr,input.data(),4*input.size());
        ptr[result]=UINT32_MAX;
'''+s[b:]
a=s.index("        uint32_t groups=");b=s.index("        VkMemoryBarrier",a)
s=s[:a]+'''        Shape shape{start,heap,result,nodes,cap,8192};
        vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(shape),&shape);
        vkCmdDispatch(cmd,1,1,1);
'''+s[b:]
s=s.replace("        std::memcpy(sites,ptr+2*words,n);",'''        uint32_t len=ptr[result]==0 ? ptr[result+4] : 0;
        if(len>nodes) throw std::runtime_error("forward response exceeds buffer");
        std::vector<uint32_t> reply(ptr+result,ptr+result+(ptr[result]==0 ? 5+len : 1));''')
s=s.replace("        vkFreeMemory(device,memory,nullptr);", "        vkFreeMemory(device,memory,nullptr);\n        return reply;")
(src/"forward_vk.hpp").write_text(s)
with (root/"CMakeLists.txt").open("a") as f:
    f.write("\nfind_package(Vulkan REQUIRED)\ntarget_link_libraries(kr_core PRIVATE Vulkan::Vulkan)\n")
