# SPDX-License-Identifier: AGPL-3.0-or-later
"""Skip destination layers when via_check already cached a rejection in this search."""
import argparse
from pathlib import Path


def replace(text, before, after):
    if text.count(before) != 1:
        raise ValueError(f"expected one source match for {before!r}")
    return text.replace(before, after)


def instrument(tree, audit):
    path = tree / "src/router_search.cpp"
    text = path.read_text()
    start = "            // Cost-first (and for default class, static/hard-occupancy) check on destination"
    guard = """            const auto& site = cx.sites[static_cast<std::size_t>(y) * nx_ + x];
            const bool rejected = site.seen == cx.search_gen && (site.occ == 0xFFFF || (hard_ && site.occ != 0));
"""
    if "const bool rejected = site.seen == cx.search_gen" in text:
        raise ValueError("this source already has the cached via check")
    if audit:
        # Count the original scan and require every candidate layer at a rejected
        # site to fail its unmodified via_check. The release copy bypasses the scan.
        guard += """            ++site_audit.eligible;
            if (rejected) {
                if (site.occ == 0xFFFF) ++site_audit.blocked;
                else ++site_audit.occupied;
            }
"""
        text = replace(text, "namespace kr::grid_router {", """#include <cstdio>
#include <stdexcept>

namespace kr::grid_router {
namespace {
struct CachedSiteAudit {
    unsigned long long eligible{}, blocked{}, occupied{}, with_candidate{};
    ~CachedSiteAudit() {
        if (eligible)
            std::fprintf(stderr, "cached via audit %llu %llu %llu %llu\\n", eligible, blocked, occupied, with_candidate);
    }
};
thread_local CachedSiteAudit site_audit;
}""")
        call = "                int occ = via_check(cx, net, x, y);"
        text = replace(text, call, call + """
                if (rejected) {
                    ++site_audit.with_candidate;
                    if (occ >= 0 && !(hard_ && occ > 0))
                        throw std::logic_error("cached via rejection would admit a move");
                }""")
    else:
        # A continue here must go to the next A* pop. Guard the insertion
        # against any future work being added after the via block.
        end = text.index("\nvoid GridRouter::mark_neck_zone")
        block_end = text.index("\n        }\n", text.index(start))
        if text[block_end:end] != "\n        }\n    }\n    return false;\n}\n":
            raise ValueError("the via block must be the final operation of the expansion")
        guard += "            if (rejected) continue;\n"
    path.write_text(replace(text, start, guard + start))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("--audit", action="store_true")
    args = parser.parse_args()
    instrument(args.source, args.audit)
