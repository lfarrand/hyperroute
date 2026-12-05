# SPDX-License-Identifier: AGPL-3.0-or-later
"""Apply a two- and four-layer via candidate scan to an isolated router source tree."""
import argparse
from pathlib import Path


def replace(source, old, new):
    if source.count(old) != 1:
        raise ValueError(f"expected one occurrence of {old!r}")
    return source.replace(old, new)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    args = parser.parse_args()
    search = args.source / "src/router_search.cpp"
    source = search.read_text()
    marker = "namespace kr::grid_router {\n"
    source = replace(source, marker, r"""
#ifdef HR_VIA_AUDIT
#include <cstdio>
#include <cstdlib>
#endif

namespace kr::grid_router {
#ifdef HR_VIA_AUDIT
namespace {
struct ViaAudit {
    uint64_t trace = 14695981039346656037ull;
    uint64_t accepted{}, windows{}, masks{};
    ~ViaAudit() {
        if (windows)
            std::fprintf(stderr, "via prefilter audit %llu %llu %llu %llu\n",
                         static_cast<unsigned long long>(trace), static_cast<unsigned long long>(accepted),
                         static_cast<unsigned long long>(windows), static_cast<unsigned long long>(masks));
    }
};
thread_local ViaAudit via_audit;
}
#endif
""")
    source = replace(source, "    ++cx.search_gen;", """#ifdef HR_VIA_AUDIT
    if (opt_.threads != 1 || opt_.speculate != 1) std::abort();
    ++via_audit.windows;
#endif
    ++cx.search_gen;""")
    accepted = "        if (!std::isfinite(hn) || (nrec.flags & kFlagExpanded)) continue;"
    source = replace(source, accepted, accepted + """
#ifdef HR_VIA_AUDIT
        ++via_audit.accepted;
        via_audit.trace = (via_audit.trace ^ via_audit.windows) * 1099511628211ull;
        via_audit.trace = (via_audit.trace ^ top) * 1099511628211ull;
#endif""")
    prefix = """            uint64_t cand_mask = 0;
            for (int l2 = 0; l2 < nl_; ++l2) {"""
    source = replace(source, prefix, """            uint64_t cand_mask = 0;
#ifdef HR_VIA_PREFILTER
            const bool fast_layers = nl_ == 2 || nl_ == 4;
            uint64_t fast_mask = 0;
            if (fast_layers) {
                const bool one = single && !p.has_neck;
                const float lower = gn + vc_f;
                auto layer_bit = [&](int l2) -> uint64_t {
                    const int nb = n + (l2 - l) * layer_stride;
                    if (cx.forbid_on && cx.forbid[nb] == cx.forbid_gen) return 0;
                    // Hard single-cell occupancy rejects terminal and ordinary destinations alike.
                    if (one && hard_ && cnt[nb] > 0) return 0;
                    const NodeRec& nr = cx.nodes[nb];
                    if (nr.seen == cx.search_gen) {
                        if (hist_nonneg && lower >= nr.g) return 0;
                        if (gn + vc_f * node_cost(nb, 0) >= nr.g) return 0;
                    }
                    if (one && !(nr.flags & kFlagTerm) && !cell_track_ok(static_cell_[nb], u_net)) return 0;
                    return uint64_t{1} << l2;
                };
                // XOR enumerates each other layer once for these two stack sizes.
                fast_mask = layer_bit(l ^ 1);
                if (nl_ == 4) fast_mask |= layer_bit(l ^ 2) | layer_bit(l ^ 3);
            }
#ifndef HR_VIA_AUDIT
            if (!fast_layers)
#endif
#endif
            for (int l2 = 0; l2 < nl_; ++l2) {""")
    suffix = """                if (l2 < 64) cand_mask |= uint64_t{1} << l2;
            }
            if (any_cand) {"""
    source = replace(source, suffix, """                if (l2 < 64) cand_mask |= uint64_t{1} << l2;
            }
#ifdef HR_VIA_PREFILTER
            if (fast_layers) {
#ifdef HR_VIA_AUDIT
                if (cand_mask != fast_mask || any_cand != (fast_mask != 0)) std::abort();
                ++via_audit.masks;
#endif
                cand_mask = fast_mask;
                any_cand = fast_mask != 0;
            }
#endif
            if (any_cand) {""")
    search.write_text(source)
    with (args.source / "CMakeLists.txt").open("a") as out:
        out.write("""
option(HR_VIA_PREFILTER "Experimental via candidate scan for two and four layers" OFF)
option(HR_VIA_AUDIT "Audit via masks and hash the ordered fine-search pops" OFF)
if(HR_VIA_PREFILTER)
  set_property(SOURCE src/router_search.cpp APPEND PROPERTY COMPILE_DEFINITIONS HR_VIA_PREFILTER)
  if(HR_VIA_AUDIT)
    set_property(SOURCE src/router_search.cpp APPEND PROPERTY COMPILE_DEFINITIONS HR_VIA_AUDIT)
  endif()
endif()
""")


if __name__ == "__main__":
    main()
