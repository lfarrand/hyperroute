# SPDX-License-Identifier: AGPL-3.0-or-later
"""Capture first-pass corridor requests belonging to different nets in the same live batch."""
from pathlib import Path
import sys

root=Path(sys.argv[1])/"src"
p=root/"router_internal.hpp"
s=p.read_text()
at=s.index("    void allocate_edge_cache();")
p.write_text(s[:at]+"""    int corridor_probe_batch_ = 0;
    std::set<int> corridor_probe_nets_;
"""+s[at:])
p=root/"router_negotiate.cpp"
s=p.read_text().replace("    const bool several = batch.size() > 1;", """    ++corridor_probe_batch_;
    const bool several = batch.size() > 1;""",1)
assert s.count("++corridor_probe_batch_")==1
p.write_text(s)
p=root/"router_search.cpp"
s=p.read_text()
start=s.index("bool GridRouter::make_corridor(")
end=s.index("bool GridRouter::global_corridor_search(",start)
a=s[start:end]
key="    int found = -1;"
a=a.replace(key, '''    const bool record = phase_open_.name=="negotiate 1" && cx.clipped && cx.concurrent &&
                        corridor_probe_nets_.insert(net).second;
    if (opt_.threads!=1) throw std::runtime_error("corridor capture requires one worker");
    const auto previous=cx.coarse_expansions;
    size_t max_queue=open.size();
    uint32_t trace=2166136261u;
'''+key,1)
a=a.replace("        const uint64_t top = open.pop();", """        if (record) max_queue=std::max(max_queue,open.size());
        const uint64_t top = open.pop();""",1)
a=a.replace("        ++cx.coarse_expansions;", """        if (record) trace=(trace^static_cast<uint32_t>(c))*16777619u;
        ++cx.coarse_expansions;""",1)
key="    if (found < 0) return false;"
a=a.replace(key, '''    if (record) {
        static std::ofstream out("corridors.bin",std::ios::binary);
        auto put=[&](uint32_t n) { out.write(reinterpret_cast<const char*>(&n),4); };
        if(out.tellp()==0) {
            put(0x434f5231); put(cnx_); put(cny_); put(nl_); put(pass);
            for (auto n:cfree_) put(n>=pass);
            for (int dy=0;dy<cny_;++dy) for(int dx=0;dx<cnx_;++dx) {
                float value=static_cast<float>(std::max(dx,dy)+(kSqrt2-1)*std::min(dx,dy));
                put(std::bit_cast<uint32_t>(value));
            }
        }
        put(corridor_probe_batch_); put(net); put(cx0); put(cy0); put(cx1); put(cy1);
        put(p.via>=0); put(std::bit_cast<uint32_t>(via_c));
        put(static_cast<uint32_t>(cx.coarse_expansions-previous)); put(trace); put(static_cast<uint32_t>(max_queue));
        std::vector<int> initial,goals,path;
        for(int t:pad_terms) initial.push_back(cnode(t));
        for(int t:tree) goals.push_back(cnode(t));
        for(int c=found;c>=0;c=cx.cparent[c]) path.push_back(c);
        for(const auto* v:{&initial,&goals,&path}) { put(static_cast<uint32_t>(v->size())); for(int item:*v) put(item); }
        out.flush();
        if(!out) throw std::runtime_error("could not write corridor capture");
    }
'''+key,1)
p.write_text('#include <fstream>\n#include <set>\n'+s[:start]+a+s[end:])
# The declaration is shared across translation units.
p=root/"router_internal.hpp"
p.write_text("#include <set>\n"+p.read_text())
