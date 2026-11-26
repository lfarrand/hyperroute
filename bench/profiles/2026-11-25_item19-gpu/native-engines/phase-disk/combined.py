# SPDX-License-Identifier: AGPL-3.0-or-later
"""Combine two previously verified exact shortcuts in a private owner-field build."""
import argparse
from pathlib import Path
import runpy

from instrument import change


def prepare(tree, audit):
    engines = Path(__file__).resolve().parent.parent
    for experiment in ("coarse-flags", "via-cached-reject"):
        runpy.run_path(str(engines / experiment / "instrument.py"))["instrument"](tree, audit)
    if not audit:
        return

    src = tree / "src"
    change(src / "router_internal.hpp", "    struct Ctx {", """    struct Ctx {
        uint64_t combined_sites = 0, combined_rejected = 0, combined_candidates = 0;
        uint64_t combined_track_cells = 0, combined_via_cells = 0;""")
    search = src / "router_search.cpp"
    change(search, "            ++site_audit.eligible;", """            ++site_audit.eligible;
            ++cx.combined_sites;
            cx.combined_rejected += rejected;""")
    change(search, "                    ++site_audit.with_candidate;",
           "                    ++site_audit.with_candidate;\n                    ++cx.combined_candidates;")
    # Distinguish the two coarse callbacks, even on builds where only one is used.
    text = search.read_text()
    start = text.index("    auto eval_sq =")
    middle = text.index("    auto eval_via =", start)
    end = text.index("    long long hexp = 0;", middle)
    parts = []
    for block, counter in ((text[start:middle], "track"), (text[middle:end], "via")):
        anchor = "                const uint32_t flags = word >>"
        if block.count(anchor) != 1:
            raise ValueError(f"expected one packed flag read in {counter} callback")
        parts.append(block.replace(anchor, f"                ++cx.combined_{counter}_cells;\n" + anchor))
    search.write_text(text[:start] + "".join(parts) + text[end:])
    change(src / "router.cpp", "    if (phase_is_open_) {", """    if (phase_is_open_) {
        uint64_t sites = 0, rejected = 0, candidates = 0, track_cells = 0, via_cells = 0;
        for (auto& cx : ctx_) {
            sites += cx.combined_sites;
            rejected += cx.combined_rejected;
            candidates += cx.combined_candidates;
            track_cells += cx.combined_track_cells;
            via_cells += cx.combined_via_cells;
            cx.combined_sites = cx.combined_rejected = cx.combined_candidates = 0;
            cx.combined_track_cells = cx.combined_via_cells = 0;
        }
        std::cerr << "hr_combined " << phase_open_.name << " " << sites << " " << rejected
                  << " " << candidates << " " << track_cells << " " << via_cells << "\\n";""")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("--audit", action="store_true")
    args = parser.parse_args()
    prepare(args.source, args.audit)
