# SPDX-License-Identifier: AGPL-3.0-or-later
"""Instrument the original coarse search with two read-only ranked queue observers."""
from hashlib import sha256
from zipfile import ZipFile

from corner_batch_bound import ROOT
from corner_page_batch import replace


def prepare(source):
    src = source/"src"
    with ZipFile(ROOT/"m4-activation-stages.zip") as a:
        header = a.read("audit/source/src/heuristic.hpp")
    if sha256(header).hexdigest() != "55a612ebdcd4cf6493b1b805ba9300142ebc8982a929da5162e98f4337f89e94":
        raise ValueError("coarse reference source changed")
    coarse, fine = header.decode().split("class FineBackwardHeuristic", 1)
    coarse = replace(coarse, '#include "astar_heap.hpp"', '#include "astar_heap.hpp"\n#include "distance_trace.hpp"\n#include "pending_batches.hpp"')
    coarse = replace(coarse, "        heap_.clear();", """        heap_.clear();
        pending_batches::Observer audit(vx_,vy_);
        auto enqueue=[&](uint64_t key) { heap_.push(key); audit.push(key); };""")
    for expr in ("heap_key(hs_corner(VX, VY), vi)", "heap_key(nd + hs_corner(VX, VY), vi)"):
        coarse = replace(coarse, f"heap_.push({expr});", f"enqueue({expr});")
    stale = "            if ((cr.tag & (kGenMask | kBitSettled)) == (g | kBitSettled)) continue;"
    coarse = replace(coarse, stale, """            bool stale=(cr.tag & (kGenMask | kBitSettled)) == (g | kBitSettled);
            audit.retire(top, stale ? 2u : (has_cap && fu>=cap_f ? 3u : 1u));
            if (stale) continue;""")
    coarse = replace(coarse, "            const float du = cr.d;", "            const float du = cr.d;\n            hr_distance_trace::settled(vi,du);")
    (src/"heuristic.hpp").write_text(coarse + "class FineBackwardHeuristic" + fine)
    # Remove the paired backward GPU experiment. Keep the full routing and mode traces.
    p = src/"router_search.cpp"
    if sha256(p.read_bytes()).hexdigest() != "2a0f76ed164e9834230f2a67e7536131eaa226cc437b6f9eef7213f078da8643":
        raise ValueError("router input differs from the published split-queue stage")
    s = p.read_text()
    start = s.index("    static thread_local unsigned backward_build=0;")
    end = s.index("    long long hexp = 0;",start)
    p.write_text(replace(s[:start]+s[end:], "    hook={};\n", ""))
    (src/"pending_batches.hpp").write_bytes((ROOT/"pending_batches.hpp").read_bytes())
