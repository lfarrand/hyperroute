# SPDX-License-Identifier: AGPL-3.0-or-later
"""Record the actual search modes and heuristic stages of every window in a scalar route."""
import argparse
from pathlib import Path
import shutil

from instrument import change


def prepare(tree, trace_header=None):
    src = tree / "src"
    if trace_header is None:
        trace_header = Path(__file__).resolve().parent.parent / "indexed-search/live_queue_trace.hpp"
    shutil.copyfile(trace_header, src / "live_queue_trace.hpp")
    search = src / "router_search.cpp"
    change(search, '#include "router_internal.hpp"', '#include "router_internal.hpp"\n#include "live_queue_trace.hpp"')
    change(search, "    ++cx.search_gen;", """    if (opt_.threads != 1) throw std::logic_error("window mode audit requires one worker");
    indexed_search::WindowTrace trace(net, rx0, ry0, rx1, ry1);
    ++cx.search_gen;""")
    anchor = "    const bool post_neg = hard_ || penalised();"
    change(search, anchor, anchor + """
    struct ModeAudit {
        const char* phase;
        int layers, disk, neck, hard, penalised, count_dom, corr, forbid;
        // -1 means there was no legal goal in the window, before heuristic selection.
        int adaptive = -1;
        long long pops = 0, stages[4]{}, suffix[4]{};
        ~ModeAudit() {
            std::fprintf(stderr, "hr_window_mode\\t%s\\t%d %d %d %d %d %d %d %d %d",
                phase, layers, disk, neck, hard, penalised, count_dom, corr, forbid, adaptive);
            for (auto count : stages) std::fprintf(stderr, " %lld", count);
            for (auto count : suffix) std::fprintf(stderr, " %lld", count);
            std::fprintf(stderr, "\\n");
        }
    } mode{phase_open_.name.c_str(), nl_, static_cast<int>(p.track_disk.size()),
           p.has_neck, hard_, penalised(), opt_.count_cost_first, cx.corr_on, cx.forbid_on};""")
    change(search, "    bool heur_b4_active = false;", "    mode.adaptive = use_heur;\n    bool heur_b4_active = false;")
    change(search, "        ++cx.expansions;", """        trace.accepted(top);
        const unsigned stage = unsigned(heur_b4_active) | (unsigned(heur_fine_active) << 1);
        ++mode.stages[stage];
        if (++mode.pops > 8192) ++mode.suffix[stage];
        ++cx.expansions;""")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    prepare(parser.parse_args().source)
