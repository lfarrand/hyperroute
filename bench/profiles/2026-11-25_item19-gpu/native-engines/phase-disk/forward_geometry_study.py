# SPDX-License-Identifier: AGPL-3.0-or-later
"""Supply directed track-geometry decisions to the exact live forward expansion."""
import json
import struct
from pathlib import Path
from zipfile import ZipFile

from corner_page_batch import replace

ROOT = Path(__file__).resolve().parent


def selected(archive):
    found = []
    for row in json.loads(archive.read("summary.json"))["samples"]:
        stem = f"{row['ordinal']}-{row['part']}"
        count, stop = struct.unpack_from("<2I", archive.read(f"tiles-{stem}.device"))
        if stop == 3:
            found.append((row["ordinal"], row["part"], count))
    return found


GATHER = """
                unsigned allowed=0;
                if (!(cx.no_track_layers&(1u<<ll))) for (unsigned dir=0;dir<8;++dir) {
                    const int ex=xx+kDx[dir], ey=yy+kDy[dir];
                    if (ex<rx0 || ex>rx1 || ey<ry0 || ey>ry1) continue;
                    const int nb=ll*layer_stride+ey*nx_+ex;
                    const bool terminal=(label.flags|cx.nodes[nb].flags)&kFlagTerm;
                    if (!terminal && !((static_cell_[nn]|static_cell_[nb])&kStaticNear)) continue;
                    if (!(cx.nodes[nb].flags&kFlagTerm) && !cell_track_ok(static_cell_[nb],uint32_t(net))) continue;
                    bool ok;
                    if (terminal) {
                        ++exact_prepared;
                        ok=exact_ok_ro(cx.qs,net,ll,center(xx,yy),center(ex,ey),p.w);
                    } else {
                        ++blockers_prepared;
                        auto blocker=edge_blocker(cx,nn,int(dir),true);
                        ok=blocker==kFree || blocker==net;
                    }
                    if (ok) allowed|=1u<<dir;
                }
                u((allowed<<8)|unsigned(cx.forbid_on && cx.forbid[nn]==cx.forbid_gen));
"""
REPLAY = """
            unsigned exact_used=0,blockers_used=0;
            for (unsigned dir=0;dir<8;++dir) if (pop.geometry&(1u<<dir)) {
                int xx=x+kDx[dir],yy=y+kDy[dir],nb=n+kDy[dir]*nx_+kDx[dir];
                bool ok;
                if ((cx.nodes[n].flags|cx.nodes[nb].flags)&kFlagTerm) {
                    ++exact_used; ok=exact_ok(cx,net,l,center(x,y),center(xx,yy),p.w);
                } else {
                    ++blockers_used; auto blocker=edge_blocker(cx,n,int(dir));
                    ok=blocker==kFree || blocker==net;
                }
                if (ok!=bool(pop.geometry&(1u<<(dir+8)))) throw std::runtime_error("forward geometry decision differs");
            }
            if (pop.geometry) std::fprintf(stderr,"hr_edge_used %u %d %d %u %u %u\\n",ordinal,part,at,pop.geometry,exact_used,blockers_used);
"""


def prepare(tree):
    src=tree/"src"
    with ZipFile(ROOT/"m4-current-labels.zip") as archive:
        for name in ("router_internal.hpp","router_search.cpp","patch_live.mm","patch_live.hpp","patch_kernel.hpp"):
            if (src/name).read_bytes()!=archive.read("live/source/src/"+name):
                raise ValueError("original geometry-stop source differs")
        samples=selected(archive)
    # Limit new continuations to the number of independent scalar rows already captured.
    long_cases=" || ".join(f"(p->ordinal=={o} && p->part=={part})" for o,part,n in samples if n>=128)
    cases=" || ".join(f"(ordinal=={o} && part=={part})" for o,part,_ in samples)
    f=src/"router_internal.hpp"
    f.write_text(replace(f.read_text(),"int32_t edge_blocker(Ctx& cx, int n, int d);",
                         "int32_t edge_blocker(Ctx& cx, int n, int d, bool inspect=false);"))
    f=src/"router_search.cpp"
    t=replace(f.read_text(),"int32_t GridRouter::edge_blocker(Ctx& cx, int n, int d) {","int32_t GridRouter::edge_blocker(Ctx& cx, int n, int d, bool inspect) {")
    for counter in ("edge_lookups","edge_misses"):
        t=replace(t,"    ++cx."+counter+";","    if (!inspect) ++cx."+counter+";")
    t=replace(t,"if (v) v->store(res,", "if (v && !inspect) v->store(res,")
    t=replace(t,"const bool extended = part >= 0;", "const bool extended = "+cases+";")
    t='#include <chrono>\n'+t
    t=replace(t,"            std::vector<uint32_t> input;", """            auto gather_start=std::chrono::steady_clock::now();
            unsigned exact_prepared=0,blockers_prepared=0;
            std::vector<uint32_t> input;""")
    t=replace(t,"                u(cx.forbid_on && cx.forbid[nn]==cx.forbid_gen);",GATHER)
    t=replace(t,'            const auto stem="tiles-"','''            auto gathered=std::chrono::steady_clock::now();
            std::fprintf(stderr,"hr_edge_prepared %u %d %u %u %lld\\n",ordinal,part,exact_prepared,blockers_prepared,
                         (long long)std::chrono::duration_cast<std::chrono::nanoseconds>(gathered-gather_start).count());
            const auto stem="tiles-"''')
    t=replace(t,"            for (uint32_t j=0;j<pop.probes[0];++j)",REPLAY+"            for (uint32_t j=0;j<pop.probes[0];++j)")
    f.write_text(t)
    f=src/"patch_live.hpp"
    f.write_text(replace(f.read_text(),"struct Pop {","struct Pop {\n    uint32_t geometry=0;"))
    f=src/"patch_kernel.hpp"
    t=replace(f.read_text(),"uint size, valid;","uint size, valid,geometry_bits;")
    t=replace(t,"if (dest.forbidden)","if (dest.forbidden&1u)")
    t=replace(t,"if (dest.forbidden ||", "if ((dest.forbidden&1u) ||")
    t=replace(t,"if ((flags&1) || terminal || ((cur.physical|dest.physical)&0x20000000u)) return geometry;",
              """if ((flags&1) || terminal || ((cur.physical|dest.physical)&0x20000000u)) {
                geometry_bits|=1u<<d;
                if (!(cur.forbidden&(1u<<(d+8)))) continue;
                geometry_bits|=1u<<(d+8);
            }""")
    t=replace(t,"while (completed<1024)",f"uint limit_pops=({long_cases}) ? 1024 : 128;\n    while (completed<limit_pops)")
    t=replace(t,"        reason=s.expand(", "        s.geometry_bits=0;\n        reason=s.expand(")
    t=replace(t,"        ++completed;", "        result[2+1024*(73+12)+completed]=s.geometry_bits;\n        ++completed;")
    f.write_text(t)
    f=src/"patch_live.mm"
    t=replace(f.read_text(),"4*(2+1024*(73+12))","4*(2+1024*(73+12+1))")
    t=replace(t,"auto& p=batch.pops[i];","auto& p=batch.pops[i]; p.geometry=data[2+1024*(73+12)+i];")
    t='#include <chrono>\n'+t
    t=replace(t,"        static Pipeline metal;","        using Clock=std::chrono::steady_clock; auto begin=Clock::now();\n        static Pipeline metal; auto ready=Clock::now();")
    t=replace(t,"        auto packet=","        auto packed_at=Clock::now();\n        auto packet=")
    t=replace(t,"        std::ofstream out;", "        auto buffered=Clock::now();\n        std::ofstream out;")
    t=replace(t,"        auto heap=", "        auto dispatch_begin=Clock::now();\n        auto heap=")
    t=replace(t,"[encoder endEncoding]; [command commit]; [command waitUntilCompleted];","[encoder endEncoding]; auto sent=Clock::now(); [command commit]; [command waitUntilCompleted]; auto done=Clock::now();")
    t=replace(t,"        return batch;",'''        auto ns=[](auto a,auto b){return (long long)std::chrono::duration_cast<std::chrono::nanoseconds>(b-a).count();};
        std::fprintf(stderr,"hr_edge_clock %u %u %lld %lld %lld %lld %lld %lld\\n",input[1],input[2],
                     ns(begin,ready),ns(ready,packed_at),ns(packed_at,buffered),ns(dispatch_begin,sent),
                     ns(sent,done),ns(done,Clock::now()));
        return batch;''')
    f.write_text(t)
