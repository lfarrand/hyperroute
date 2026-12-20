# SPDX-License-Identifier: AGPL-3.0-or-later
"""Instrument a private copy of the strict seed-list Metal search for logical graph-field reads."""
import argparse
from pathlib import Path
import shutil

from instrument import change


def prepare(root):
    source = Path(__file__).resolve().parent.parent / "indexed-search"
    target = root / "native-engines/indexed-search"
    target.mkdir(parents=True)
    for name in ("search.metal", "search_core.hpp", "batch.hpp", "layout.hpp",
                 "priority_band.hpp", "check_metal.mm"):
        shutil.copyfile(source / name, target / name)
    (root / "forward-batches").mkdir()
    shutil.copyfile(source.parents[1] / "forward-batches/window.hpp", root / "forward-batches/window.hpp")
    shader = target / "search.metal"
    change(shader, "uint lane [[thread_index_in_simdgroup]]",
           "device atomic_uint* reads [[buffer(8)]], uint lane [[thread_index_in_simdgroup]]")
    change(shader, "group.x, lane, seeds);", "group.x, lane, seeds, reads);")
    core = target / "search_core.hpp"
    change(core, "GLOBAL const Seed* seeds = nullptr)", "GLOBAL const Seed* seeds, device atomic_uint* reads)")
    change(core, "GLOBAL Node* nodes = state + w.base;", "reads += w.base;\n    GLOBAL Node* nodes = state + w.base;")
    change(core, "uint to, uint from,", "device atomic_uint* reads, uint to, uint from,")
    for line, node, bit in (("queue.offer(priority_key(g + graph[to].heuristic", "to", 2),
                            ("queue.offer(priority_key(graph[seed.node].heuristic", "seed.node", 2),
                            ("float step = w.step[layer * 8 + d] * graph[dest].track_cost", "dest", 4),
                            ("if (graph[dest].flags & 512u)", "dest", 8)):
        original = next(s for s in core.read_text().splitlines() if line in s)
        indent = original[:len(original) - len(original.lstrip())]
        change(core, line, f"atomic_fetch_or_explicit(reads + {node}, {bit}u, memory_order_relaxed);\n{indent}" + line)
    change(core, "uint flags = graph[n].flags;", """if (lane == 0)
            atomic_fetch_or_explicit(reads + n, 1u, memory_order_relaxed);
        uint flags = graph[n].flags;""")
    change(core, "if (graph[dest].flags & 512u)", """if (graph[dest].flags & 512u) {
                    atomic_fetch_or_explicit(reads + dest, 16u, memory_order_relaxed);""")
    change(core, "graph[dest].via_cost, 8, 0);", "graph[dest].via_cost, 8, 0);\n                }")
    # Both relaxation sites pass the same window-local mark buffer.
    text = core.read_text()
    if text.count("improve(queue, graph, dest,") != 2:
        raise ValueError("unexpected number of relaxation sites")
    core.write_text(text.replace("improve(queue, graph, dest,", "improve(queue, graph, reads, dest,"))

    host = target / "check_metal.mm"
    change(host, "auto queue = [device newCommandQueue];", """auto reads = [device newBufferWithLength:batch.cells.size()*sizeof(U) options:storage];
            if (!reads) throw std::runtime_error("graph audit mask allocation failed");
            std::memset(reads.contents, 0, reads.length);
            auto queue = [device newCommandQueue];""")
    change(host, "[enc setComputePipelineState:pipeline];", """[enc setBuffer:reads offset:0 atIndex:8];
            [enc setComputePipelineState:pipeline];""")
    change(host, 'std::ofstream out(argv[2]);', '''std::ofstream masks(std::string(argv[2]) + ".reads", std::ios::binary);
            masks.exceptions(std::ios::badbit | std::ios::failbit);
            masks.write(static_cast<const char*>(reads.contents), reads.length);
            masks.close();
            std::ofstream out(argv[2]);''')


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    prepare(parser.parse_args().output)
