# SPDX-License-Identifier: AGPL-3.0-or-later
"""Record the fine loop's logical node references in selected long video windows."""
import argparse
import json
from pathlib import Path
import shutil
from zipfile import ZipFile
from instrument import change


def selected_windows(holdout=False):
    source = Path(__file__).resolve().parent.parent / "indexed-search/m4-video-batches.zip"
    choices = {"negotiation": [], "second chance": []}
    with ZipFile(source) as z:
        lines = z.read("checks/video-0-metal.log").decode().splitlines()
    phase = None
    ordinal = 0
    for line in lines:
        if line.startswith("hr_window_phase\t"):
            _, phase, _ = line.split("\t")
        elif line.startswith("hr_live_indexed "):
            _, *values, digest = line.split()
            net, x0, y0, x1, y1, pops = map(int, values)
            label = "negotiation" if phase.startswith("negotiate ") else phase
            if label in choices and pops > 24576:
                choices[label].append(dict(ordinal=ordinal, phase=phase, net=net, bounds=[x0, y0, x1, y1],
                                           pops=pops, digest=digest))
            ordinal += 1
            phase = None
    if ordinal != 22410:
        raise ValueError("incomplete video trace")
    result = []
    for windows in choices.values():
        # Select the windows containing the three midpoints of equal expansion-weighted strata.
        total = sum(w["pops"] for w in windows)
        for quantile in (1, 3, 5):
            seen = 0
            for w in windows:
                seen += w["pops"]
                if 6 * seen >= quantile * total:
                    result.append(w)
                    break
    if len({w["ordinal"] for w in result}) != 6:
        raise ValueError("expected six distinct windows")
    if holdout:
        excluded = {w["ordinal"] for w in result}
        result = []
        for windows in choices.values():
            remaining = [w for w in windows if w["ordinal"] not in excluded]
            # Sample six distinct windows uniformly by chronological rank among the
            # remaining long windows, testing the two layouts selected in the first six.
            if len(remaining) < 6:
                raise ValueError("too few new windows")
            result.extend(remaining[(2 * i + 1) * len(remaining) // 12] for i in range(6))
    return result


def prepare(tree, holdout=False):
    src = tree / "src"
    windows = selected_windows(holdout)
    (tree / "node-windows.json").write_text(json.dumps(windows, indent=2) + "\n")
    shutil.copyfile(Path(__file__).resolve().parent.parent / "indexed-search/live_queue_trace.hpp",
                    src / "live_queue_trace.hpp")
    header = src / "router_internal.hpp"
    change(header, "    PhaseProfile phase_open_;", "    unsigned next_node_window_ = 0;\n    PhaseProfile phase_open_;")
    path = src / "router_search.cpp"
    anchor = '#include "router_internal.hpp"'
    change(path, anchor, anchor + '\n#include "live_queue_trace.hpp"\n#include <fstream>\n#include <optional>')
    text = path.read_text()
    start = text.index("bool GridRouter::search_window(")
    end = text.index("\nvoid GridRouter::mark_neck_zone", start)
    body = text[start:end]
    pointer = "                NodeRec* const nodes = cx.nodes.data();\n"
    if body.count(pointer) != 1:
        raise ValueError("specialized node pointer changed")
    body = body.replace(pointer, "")
    import re
    body, replaced = re.subn(r"(?:cx\.nodes|\bnodes)\[(s|en|n|c|nb)\]", r"record_at(\1)", body)
    if replaced != 10 or "cx.nodes" in body:
        raise ValueError(f"unexpected fine-loop node access count {replaced}")
    path.write_text(text[:start] + body + text[end:])
    cases = " ".join(f"case {w['ordinal']}:" for w in windows)
    change(path, "    ++cx.search_gen;", """    if (opt_.threads != 1) throw std::logic_error("one-worker access trace required");
    const unsigned ordinal = next_node_window_++;
    std::optional<indexed_search::WindowTrace> pop_trace;
    switch (ordinal) {
    CASES
        pop_trace.emplace(net, rx0, ry0, rx1, ry1);
        break;
    }
    std::vector<uint32_t> accesses;
    bool recording = false;
    std::size_t split = 0;
    auto record_at = [&](int id) -> NodeRec& {
        if (recording) accesses.push_back(static_cast<uint32_t>(id));
        return cx.nodes[id];
    };
    ++cx.search_gen;""".replace("CASES", cases))
    anchor = "    while (!open.empty()) {\n        auto trigger_rekey"
    change(path, anchor, """    while (!open.empty()) {
        if (pop_trace) {
            const auto count = cx.expansions - e_start;
            if (count == 8192) recording = true;
            if (count == 16384 && split == 0) split = accesses.size();
            if (count == 24576 && recording) {
                recording = false;
                std::ofstream out("nodes-" + std::to_string(ordinal) + ".bin", std::ios::binary);
                out.exceptions(std::ios::badbit | std::ios::failbit);
                out.write(reinterpret_cast<const char*>(accesses.data()), accesses.size() * sizeof(uint32_t));
                out.close();
                std::fprintf(stderr, "hr_nodes %u %d %d %d %llu %llu\\n", ordinal, nx_, ny_, nl_,
                             static_cast<unsigned long long>(split), static_cast<unsigned long long>(accesses.size()));
            }
        }
        auto trigger_rekey""")
    change(path, "        ++cx.expansions;", "        if (pop_trace) pop_trace->accepted(top);\n        ++cx.expansions;")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tree", type=Path)
    parser.add_argument("--holdout", action="store_true")
    args = parser.parse_args()
    prepare(args.tree, args.holdout)
