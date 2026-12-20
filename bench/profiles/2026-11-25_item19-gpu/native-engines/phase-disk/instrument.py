# SPDX-License-Identifier: AGPL-3.0-or-later
"""Prepare an isolated owner-field build with interior via disk reductions in two phases."""
import argparse
from pathlib import Path
import shutil


def change(path, old, new):
    data = path.read_text()
    if data.count(old) != 1:
        raise ValueError(f"unexpected source at {path}: {old}")
    path.write_text(data.replace(old, new))


def instrument(source, audit):
    src = source / "src"
    shutil.copyfile(Path(__file__).with_name("span_max.hpp"), src / "phase_span_max.hpp")
    internal = src / "router_internal.hpp"
    change(internal, '#include "astar_heap.hpp"', '#include "astar_heap.hpp"\n#include "phase_span_max.hpp"')
    change(internal, "    std::vector<RowSpan> spans;", "    detail::SpanMax span_max;\n    std::vector<RowSpan> spans;")
    change(internal, "    PhaseProfile phase_open_;", "    bool phase_span_max_ = false;\n    PhaseProfile phase_open_;")
    grid = src / "router_grid.cpp"
    anchor = "        for (int y = vc.r; y < ny_ - vc.r; ++y)"
    change(grid, anchor, "        vc.span_max.build(vc.spans, nx_);\n" + anchor)
    router = src / "router.cpp"
    anchor = "    phase_open_.name = next;"
    change(router, anchor, anchor + '\n    phase_span_max_ = next.starts_with("negotiate ") || next == "second chance";')
    search = src / "router_search.cpp"
    anchor = "                int m = 0;\n                const uint16_t* base = site_occ_.data();"
    if audit:
        # Count in the worker context. Only the serial phase transition reads the counters.
        change(internal, "    struct Ctx {", "    struct Ctx {\n        uint64_t disk_calls = 0, disk_cells = 0;")
        change(router, "    if (phase_is_open_) {", """    if (phase_is_open_ && phase_span_max_) {
        uint64_t calls = 0, cells = 0;
        for (auto& cx : ctx_) {
            calls += cx.disk_calls;
            cells += cx.disk_cells;
            cx.disk_calls = cx.disk_cells = 0;
        }
        std::cerr << "hr_span_max " << phase_open_.name << " " << calls << " " << cells << "\\n";
    }
    if (phase_is_open_) {""")
        end = "                occ = m;\n"
        change(search, end, """                if (phase_span_max_ && interior) {
                    if (vc.span_max.maximum(base + c) != m) throw std::runtime_error("via disk maximum differs");
                    ++cx.disk_calls;
                    cx.disk_cells += vc.disk.size();
                }
""" + end)
    else:
        change(search, "            } else {\n" + anchor, """            } else if (phase_span_max_ && interior) {
                occ = vc.span_max.maximum(site_occ_.data() + c);
            } else {
""" + anchor)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("--audit", action="store_true")
    args = parser.parse_args()
    instrument(args.source, args.audit)
