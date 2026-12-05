# SPDX-License-Identifier: AGPL-3.0-or-later
"""Capture the first predicted long negotiation search in each of four larger graph-size bands."""
import argparse
import json
from pathlib import Path
import subprocess
import sys
from handoff_budget import source_windows
from instrument import change


def select(windows):
    prior = {}
    result = {}
    for ordinal, (phase, line) in enumerate(windows):
        if not phase.startswith("negotiate "):
            continue
        _, net, x0, y0, x1, y1, pops, digest = line.split()
        key = tuple(map(int, (net, x0, y0, x1, y1)))
        _, x0, y0, x1, y1 = key
        cells = 4 * (x1-x0+1) * (y1-y0+1)
        band = (cells-1).bit_length()
        if 16 <= band <= 19 and band not in result and prior.get(key, 0) > 8192:
            result[band] = dict(ordinal=ordinal, phase=phase, net=key[0], bounds=list(key[1:]), cells=cells,
                                prior_pops=prior[key], pops=int(pops), digest=digest)
        prior[key] = int(pops)
    if len(result) != 4:
        raise ValueError("missing graph size band")
    return sorted(result.values(), key=lambda r: r["ordinal"])


def prepare(tree, remaining=False):
    cases = select(source_windows()[0])
    (tree / "long-windows.json").write_text(json.dumps(cases, indent=2)+"\n")
    forward = Path(__file__).resolve().parents[2] / "forward-batches/weighted_capture.py"
    subprocess.run([sys.executable, forward, tree], check=True)
    search = tree / "src/router_search.cpp"
    change(tree / "src/router_internal.hpp", "    PhaseProfile phase_open_;",
           "    unsigned long_window_ordinal_ = 0;\n    PhaseProfile phase_open_;")
    change(search, "    ++cx.search_gen;", "    const unsigned ordinal = long_window_ordinal_++;\n    ++cx.search_gen;")
    path = tree / "src/forward_live.inc"
    text = path.read_text()
    begin, end = text.index("static int samples=0;"), text.index("std::vector<uint32_t> reply;")
    select_ordinal = " || ".join(f"ordinal == {r['ordinal']}" for r in cases)
    text = text[:begin] + f"""const bool weighted = true;
const bool eligible = {select_ordinal};
if (eligible && (opt_.threads != 1 || use_heur || hard_ || count_dom || !single || p.has_neck || nl_ != 4))
    throw std::logic_error("selected long search has unsupported semantics");
""" + text[end:]
    text = text.replace("    ++samples;","").replace('std::to_string(samples)', 'std::to_string(ordinal)')
    if remaining:
        # The initial capture already saved the two larger bands. Apply the eligibility
        # predicate at entry so an unsupported net cannot stop the complete route.
        import shutil
        shutil.copyfile(Path(__file__).resolve().parent.parent / "indexed-search/live_queue_trace.hpp",
                        tree / "src/live_queue_trace.hpp")
        change(tree / "src/router_internal.hpp", "    unsigned long_window_ordinal_ = 0;", """
    std::map<std::array<int,5>, long long> prior_negotiation_pops_;
    unsigned captured_entry_bands_ = 0;
    unsigned long_window_ordinal_ = 0;""")
        change(tree / "src/router_internal.hpp", '#include "astar_heap.hpp"', '#include <map>\n#include <array>\n#include "astar_heap.hpp"')
        change(search, '#include "router_internal.hpp"', '#include "router_internal.hpp"\n#include "live_queue_trace.hpp"')
        anchor = "    const unsigned ordinal = long_window_ordinal_++;"
        change(search, anchor, anchor + """
    indexed_search::WindowTrace accepted(net, rx0, ry0, rx1, ry1);
    const bool negotiation = phase_open_.name.starts_with("negotiate ");
    const std::array<int,5> identity = {net, rx0, ry0, rx1, ry1};
    auto* previous = negotiation ? &prior_negotiation_pops_[identity] : nullptr;
    const long long prior_pops = previous ? *previous : 0;
    struct Remember {
        long long* previous;
        const long long& expansions;
        long long start;
        ~Remember() { if (previous) *previous = expansions - start; }
    } remember{previous, cx.expansions, cx.expansions};""")
        change(search, "        ++cx.expansions;", "        accepted.accepted(top);\n        ++cx.expansions;")
        a, b = text.index("const bool eligible"), text.index("std::vector<uint32_t> reply;")
        text = text[:a] + """const auto cells = int64_t(fw) * fh * nl_;
const unsigned band = cells > 32768 && cells <= 65536 ? 1u : cells > 65536 && cells <= 131072 ? 2u : 0u;
const bool proposed = prior_pops > 8192 && band && !(captured_entry_bands_ & band);
const bool eligible = proposed && opt_.threads == 1 && !use_heur && !hard_ && !count_dom &&
                      single && !p.has_neck && nl_ == 4;
if (proposed) std::fprintf(stderr, "hr_entry_proposal %u %lld %u %d %d %d %d %d %d\\n", ordinal,
                           prior_pops, band, int(eligible), int(use_heur), int(hard_), int(count_dom), int(single), int(p.has_neck));
if (eligible) captured_entry_bands_ |= band;
""" + text[b:]
    path.write_text(text)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tree", type=Path)
    parser.add_argument("--remaining", action="store_true")
    args = parser.parse_args()
    prepare(args.tree, args.remaining)
