# SPDX-License-Identifier: AGPL-3.0-or-later
"""Test a known-empty axial neighbour as a certificate for the overlapping part of a via disk."""
import argparse
from pathlib import Path
import shutil
from instrument import change


def prepare(source, audit):
    src = source / "src"
    shutil.copyfile(Path(__file__).with_name("zero_neighbour.hpp"), src / "zero_neighbour.hpp")
    internal = src / "router_internal.hpp"
    change(internal, '#include "astar_heap.hpp"', '#include "astar_heap.hpp"\n#include "zero_neighbour.hpp"')
    change(internal, "    std::vector<RowSpan> spans;", "    detail::DiskFringes fringes;\n    std::vector<RowSpan> spans;")
    change(internal, "    PhaseProfile phase_open_;", "    bool fringe_phase_ = false;\n    PhaseProfile phase_open_;")
    anchor = "        for (int y = vc.r; y < ny_ - vc.r; ++y)"
    change(src / "router_grid.cpp", anchor, "        vc.fringes.build(vc.disk, nx_);\n" + anchor)
    router = src / "router.cpp"
    change(router, "    phase_open_.name = next;", '    phase_open_.name = next;\n    fringe_phase_ = next.starts_with("negotiate ") || next == "second chance";')
    search = src / "router_search.cpp"
    # A cached zero describes occupancy only when the original search is charging
    # occupancy. This insertion is inside the ordinary soft, positive-pressure
    # maximum path. Site records are cleared on generation wrap by search_window.
    anchor = "                int m = 0;\n                const uint16_t* base = site_occ_.data();"
    eligibility = """                const bool eligible = fringe_phase_ && interior && vc.r > 0;
                const int dir = eligible ? vc.fringes.known_empty(cx.sites.data() + c, cx.search_gen) : -1;"""
    if audit:
        change(internal, "    struct Ctx {", """    struct Ctx {
        uint64_t eligible_disks = 0, empty_neighbours = 0, full_cells = 0, fringe_cells = 0;
        uint64_t eligible_cells = 0, positive_fringes = 0;""")
        change(router, "    if (phase_is_open_) {", """    if (phase_is_open_ && fringe_phase_) {
        for (auto& cx : ctx_) {
            std::cerr << "hr_zero_neighbour " << phase_open_.name << " " << cx.eligible_disks
                      << " " << cx.eligible_cells << " " << cx.empty_neighbours << " " << cx.full_cells
                      << " " << cx.fringe_cells << " " << cx.positive_fringes << "\\n";
            cx.eligible_disks = cx.empty_neighbours = cx.full_cells = cx.fringe_cells = 0;
            cx.eligible_cells = cx.positive_fringes = 0;
        }
    }
    if (phase_is_open_) {""")
        change(search, anchor, eligibility + "\n" + anchor)
        anchor = "                occ = m;\n"
        change(search, anchor, """                if (eligible) {
                    ++cx.eligible_disks;
                    cx.eligible_cells += vc.disk.size();
                    if (dir >= 0) {
                        if (vc.fringes.maximum(base + c, dir) != m)
                            throw std::runtime_error("zero-neighbour disk maximum differs");
                        ++cx.empty_neighbours;
                        cx.positive_fringes += m > 0;
                        cx.full_cells += vc.disk.size();
                        cx.fringe_cells += vc.fringes.offsets[dir].size();
                    }
                }
""" + anchor)
    else:
        start = search.read_text().index(anchor)
        end = "                occ = m;\n"
        text = search.read_text()
        scan = text[start:text.index(end, start) + len(end)]
        change(search, scan, eligibility + """
                if (dir >= 0) {
                    occ = vc.fringes.maximum(site_occ_.data() + c, dir);
                } else {
""" + "".join("    " + line for line in scan.splitlines(keepends=True)) + "                }\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("--audit", action="store_true")
    args = parser.parse_args()
    prepare(args.source, args.audit)
