# SPDX-License-Identifier: AGPL-3.0-or-later
"""Use consecutive device-selected expansions in the live route before returning to the host."""
import argparse
from pathlib import Path
import shutil

from instrument import change
from patch_frontier import prepare as capture


def prepare(tree):
    capture(tree)
    here=Path(__file__).resolve().parent
    src=tree/"src"
    for n in ("patch_live.hpp","patch_live.mm"):
        shutil.copyfile(here/n, src/n)
    code="#define HR_PATCH_LIVE 1\n"+(here/"patch_frontier.metal").read_text()
    (src/"patch_kernel.hpp").write_text('constexpr char patch_kernel[]=R"PATCH('+code+')PATCH";\n')
    search=src/"router_search.cpp"
    change(search,"#include <fstream>",'#include "patch_live.hpp"')
    s=search.read_text()
    lo=s.index("    std::vector<uint64_t> patch_pushes;");hi=s.index("    const double hw",lo)
    s=s[:lo]+"""    patch_live::Batch device;
    size_t cursor=0;
    auto push = [&open](float f, int node) { open.push(detail::heap_key(f,node)); };
"""+s[hi:]
    lo=s.index('            const auto prefix = "patch-"'); hi=s.index("            auto f =",lo)
    s=s[:lo]+"""            std::vector<uint32_t> input;
            auto u = [&](uint32_t v) { input.push_back(v); };
"""+s[hi:]
    lo=s.index("            raw.close();");hi=s.index("        trace.accepted(top);",lo)
    s=s[:lo]+"""            device=patch_live::run(input);
            cursor=0;
            std::fprintf(stderr,"hr_patch_batch %u %d %zu %u %zu\\n",ordinal,part,device.pops.size(),device.stop,input.size()*4);
        }
"""+s[hi:]
    search.write_text(s)
    anchor="        nrec.flags |= kFlagExpanded;\n        const bool do_pathmax ="
    change(search,anchor,"""        nrec.flags |= kFlagExpanded;
        if (cursor<device.pops.size()) {
            const auto& pop=device.pops[cursor++];
            const auto& row=pop.words;
            if (top!=((uint64_t(row[1])<<32)|row[0]) || part<0)
                throw std::runtime_error("live patch prefix disagrees with ordered heap");
            for (uint32_t j=0;j<pop.probes[0];++j) {
                int el,ex,ey;
                decode(int(pop.probes[j+1]),el,ex,ey);
                (void)h(el,ex,ey);
            }
            for (uint32_t j=0;j<row[2];++j) {
                const auto* data=row.data()+7+6*j;
                auto& dest=cx.nodes[data[0]];
                std::memcpy(&dest,data+2,sizeof(dest));
                open.push((uint64_t(data[1])<<32)|data[0]);
            }
            via_cache_valid=row[3]!=0; cx.via_checks+=row[4];
            auto& site=cx.sites[y*nx_+x];
            site.seen=row[5]; std::memcpy(&site.occ,row.data()+6,4);
            std::fprintf(stderr,"hr_patch_commit %u %d %d %llu %u %u %u\\n",
                         ordinal,part,at,static_cast<unsigned long long>(top),row[2],row[4],pop.probes[0]);
            continue;
        }
        const bool do_pathmax =""")
    anchor="        auto trigger_rekey = [&](bool fine_stage) -> bool {"
    change(search,anchor,anchor+"\n            device.pops.clear(); cursor=0;")
    cmake=tree/"CMakeLists.txt"
    for end in (")", " PROPERTIES"):
        change(cmake,"src/owner_field.mm"+end,"src/owner_field.mm src/patch_live.mm"+end)


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("source",type=Path)
    prepare(p.parse_args().source)
