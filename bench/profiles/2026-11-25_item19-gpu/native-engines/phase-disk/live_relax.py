# SPDX-License-Identifier: AGPL-3.0-or-later
"""Use a native device to relax real planar offers in eighteen sparse video windows."""
import argparse
import json
from pathlib import Path
import shutil
from instrument import change
from node_access import selected_windows
from path_exit import prepare as path_exit


def prepare(tree):
    path_exit(tree)
    src = tree / "src"
    for name in ("live_relax.hpp", "live_relax.mm"):
        shutil.copyfile(Path(__file__).with_name(name), src/name)
    search = src/"router_search.cpp"
    change(search, '#include "router_internal.hpp"', '#include "router_internal.hpp"\n#include "live_relax.hpp"')
    windows = selected_windows() + selected_windows(holdout=True)
    (tree/"relax-windows.json").write_text(json.dumps(windows, indent=2)+"\n")
    data = search.read_text()
    pos = data.index("    if ((phase_open_.name.", data.index("const auto ordinal = page_window_++;"))
    end = data.index("    int page_goal", pos)
    cases = "".join(f"        case {w['ordinal']}: return {3*w['pops']//4};\n" for w in windows)
    search.write_text(data[:pos]+"""    const long long late_slice = [ordinal]() {
        switch (ordinal) {
"""+cases+"""        default: return 0;
        }
    }();
    if (late_slice) cx.nodes.start(ordinal);
"""+data[end:])
    change(search, "        if (tracks_here) {\n            if (single", """        const auto accepted = cx.expansions - e_start;
        const bool sample = late_slice && ((accepted >= 8193 && accepted < 8321)
            || (accepted >= late_slice && accepted < late_slice+128));
        sparse_pages::Offers offers{};
        struct Expected { NodeRec record; float ng, priority; bool pushed, invalidate; };
        std::array<Expected, 8> expected;
        unsigned offered = 0;
        if (tracks_here) {
            if (single""")
    # Do geometry and heuristic callbacks in their original order. No planar
    # direction writes another direction's label. Commit before the via loop.
    capture = """                    if (sample) {
                        const bool seen_here = nr.seen == cx.search_gen;
                        const bool better = !seen_here || ng < nr.g;
                        const float hv = better ? h(l, xx, yy) : 0.0f;
                        const bool pushed = better && std::isfinite(hv);
                        NodeRec result = nr;
                        const bool reopened = seen_here && (nr.flags & kFlagExpanded);
                        const bool invalidate = pushed && reopened && next_since_via < nr.since_via;
                        if (pushed) {
                            result.g = ng;
                            result.seen = cx.search_gen;
                            result.parent = n;
                            result.dir = static_cast<uint8_t>(d);
                            result.flags &= static_cast<uint8_t>(~kFlagExpanded);
                            if (!reopened) result.since_via = next_since_via;
                        }
                        const float fn = ng + hv;
                        expected[d] = {result, ng, do_pathmax && f_pop > fn ? f_pop : fn, pushed, invalidate};
                        offers[d] = {static_cast<unsigned>(nb), static_cast<unsigned>(n), cx.search_gen,
                            next_since_via, do_pathmax, static_cast<unsigned>(occ), gn, step, bend_row[d],
                            pres_, hist_[nb], hv, f_pop};
                        offered |= 1u << d;
                        continue;
                    }
"""
    for anchor in ("                    const float ng = gn + (step * nc + bend);\n",
                   "                    float ng = gn + cost;\n                    if (nr.seen != cx.search_gen)"):
        if anchor.endswith("\n"):
            change(search, anchor, anchor+capture)
        else:
            capture_general = capture.replace("                        NodeRec result = nr;",
                "                        if (seen_here && better && dom) ++lc.skippable_relaxed;\n                        NodeRec result = nr;")
            change(search, anchor, anchor.replace("                    if (nr.seen", capture_general+"                    if (nr.seen"))
    anchor = "        if (p.via >= 0 && nl_ > 1 && pd != kDirVia && !cx.sites"
    change(search, anchor, """        if (offered) {
            auto& a = *cx.nodes.active;
            const auto replies = sparse_pages::relax(a.slabs, a.directory, offers, offered);
            unsigned pushed = 0, invalidated = 0, clamped = 0;
            for (int d = 0; d < 8; ++d) {
                if (!(offered & (1u << d))) continue;
                const auto& o = offers[d];
                const auto& ref = expected[d];
                const auto& got = replies[d];
                const auto& label = cx.nodes[o.node];
                if (std::memcmp(&label, &ref.record, sizeof(label)) != 0
                    || got.cost != std::bit_cast<uint32_t>(ref.ng) || got.eligible != ref.pushed
                    || got.invalidate != ref.invalidate || (ref.pushed && got.priority != std::bit_cast<uint32_t>(ref.priority)))
                    throw std::runtime_error("device planar relaxation differs from original");
                if (got.invalidate) { via_cache_valid = false; invalidated |= 1u << d; }
                if (got.eligible) {
                    pushed |= 1u << d;
                    if (do_pathmax && f_pop > ref.ng + o.heuristic) clamped |= 1u << d;
                    push(std::bit_cast<float>(got.priority), o.node);
                }
            }
            std::fprintf(stderr,"hr_live_relax %u %lld %u %u %u %u %u\\n",
                         ordinal,accepted,offered,pushed,invalidated,clamped,unsigned(do_pathmax));
        }
"""+anchor)
    cmake = tree/"CMakeLists.txt"
    for end in (")", " PROPERTIES"):
        change(cmake,"src/sparse_pages.mm src/path_exit.mm"+end,
               "src/sparse_pages.mm src/path_exit.mm src/live_relax.mm"+end)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    prepare(parser.parse_args().source)
