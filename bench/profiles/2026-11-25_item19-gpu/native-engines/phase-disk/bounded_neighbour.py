# SPDX-License-Identifier: AGPL-3.0-or-later
"""Generalize the empty-disk certificate to any unsaturated neighbouring maximum."""
import argparse
from pathlib import Path
import shutil
from instrument import change
from zero_neighbour import prepare as empty_neighbour


def prepare(source, audit):
    empty_neighbour(source, audit)
    src = source / "src"
    shutil.copyfile(Path(__file__).with_name("bounded_neighbour.hpp"), src / "bounded_neighbour.hpp")
    internal, search = src / "router_internal.hpp", src / "router_search.cpp"
    change(internal, '#include "zero_neighbour.hpp"', '#include "bounded_neighbour.hpp"')
    change(internal, "detail::DiskFringes fringes;", "detail::BoundedDisk fringes;")
    change(search, "vc.fringes.known_empty(", "vc.fringes.known_maximum(")
    site = "cx.sites.data() + c"
    if audit:
        change(internal, "uint64_t eligible_cells = 0, positive_fringes = 0;",
               "uint64_t eligible_cells = 0, positive_fringes = 0, common_reads = 0, probes = 0, zero_bounds = 0;")
        change(search, "                    ++cx.eligible_disks;", """                    ++cx.eligible_disks;
                    cx.probes += dir < 0 ? 4 : dir + 1;""")
        change(search, "                        if (vc.fringes.maximum(base + c, dir) != m)",
               f"""                        const auto bound = ({site})[vc.fringes.neighbour[dir]].occ;
                        cx.zero_bounds += bound == 0;
                        if (vc.fringes.bounded_maximum<true>(base + c, dir, bound, cx.common_reads) != m)""")
        router = src / "router.cpp"
        change(router, "hr_zero_neighbour ", "hr_bounded_neighbour ")
        change(router, '<< " " << cx.positive_fringes << "\\n";',
               '<< " " << cx.positive_fringes << " " << cx.common_reads << " " << cx.probes << " " << cx.zero_bounds << "\\n";')
        change(router, "cx.eligible_cells = cx.positive_fringes = 0;", "cx.eligible_cells = cx.positive_fringes = cx.common_reads = cx.probes = cx.zero_bounds = 0;")
    else:
        change(search, "                    occ = vc.fringes.maximum(site_occ_.data() + c, dir);",
               f"""                    const auto bound = ({site})[vc.fringes.neighbour[dir]].occ;
                    uint64_t unused = 0;
                    occ = vc.fringes.bounded_maximum<false>(site_occ_.data() + c, dir, bound, unused);""")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("source", type=Path)
    cli.add_argument("--audit", action="store_true")
    args = cli.parse_args()
    prepare(args.source, args.audit)
