# SPDX-License-Identifier: AGPL-3.0-or-later
"""Audit two cross-layer bounds or skip previously empty via scans in a private build."""
import argparse
from pathlib import Path

from instrument import change


def instrument(tree):
    src = tree / "src"
    header = src / "router_internal.hpp"
    change(header, "    struct alignas(8) SiteRec {", """    struct alignas(8) SiteRec {
        uint32_t failed_gen = 0, all_seen_gen = 0;
        float failed_g = 0, max_layer_g = 0;""")
    change(header, 'sizeof(SiteRec) == 8, "eight site records per cache line"',
           'sizeof(SiteRec) == 24, "site record with diagnostic bounds"')
    change(header, "    struct Ctx {", """    struct Ctx {
        // Eligible scans, previously empty, all layers seen, both, either, also cache-rejected,
        // original destination layers bypassable, empty scans, complete layer observations.
        std::array<uint64_t, 9> dominance_counts{};""")
    search = src / "router_search.cpp"
    old = "        clear_sites(cx, &SiteRec::seen);"
    change(search, old, old + """
        clear_sites(cx, &SiteRec::failed_gen);
        clear_sites(cx, &SiteRec::all_seen_gen);""")
    old = "            bool any_cand = false;\n            uint64_t cand_mask = 0;"
    change(search, old, """            auto& memo = cx.sites[static_cast<std::size_t>(y) * nx_ + x];
            const bool eligible = hist_nonneg && vc_f >= 0;
            const bool failed = eligible && memo.failed_gen == cx.search_gen && gn >= memo.failed_g;
            const bool dominated = eligible && memo.all_seen_gen == cx.search_gen &&
                                   gn + vc_f >= memo.max_layer_g;
            auto& counts = cx.dominance_counts;
            counts[0] += eligible;
            counts[1] += failed;
            counts[2] += dominated;
            counts[3] += failed && dominated;
            counts[4] += failed || dominated;
            if (failed || dominated) {
                counts[5] += memo.seen == cx.search_gen && (memo.occ == 0xffff || (hard_ && memo.occ > 0));
                counts[6] += nl_ - 1;
            }
""" + old)
    # Keep every original destination test, clearance call and relaxation in place.
    old = "            if (any_cand) {\n                int occ = via_check"
    change(search, old, """            if ((failed || dominated) && any_cand)
                throw std::logic_error("cached cost bound rejected a real via destination");
            if (eligible && !any_cand) {
                ++counts[7];
                if (memo.failed_gen != cx.search_gen || gn < memo.failed_g) memo.failed_g = gn;
                memo.failed_gen = cx.search_gen;
            }
""" + old)
    end = "        }\n    }\n    return false;\n}\n\nvoid GridRouter::mark_neck_zone"
    change(search, end, """            // Diagnostic only. Observe all g values after the original offers finish.
            // A later release would also pay for maintaining this bound.
            if (eligible) {
                float bound = gn;
                bool all_seen = true;
                for (int dest = 0; dest < nl_; ++dest) {
                    const auto& nr = cx.nodes[n + (dest - l) * layer_stride];
                    if (nr.seen != cx.search_gen) { all_seen = false; break; }
                    bound = std::max(bound, nr.g);
                }
                if (all_seen) {
                    ++counts[8];
                    memo.all_seen_gen = cx.search_gen;
                    memo.max_layer_g = bound;
                }
            }
""" + end)
    router = src / "router.cpp"
    mark = "    if (phase_is_open_) {"
    change(router, mark, mark + """
        std::array<uint64_t, 9> totals{};
        for (auto& cx : ctx_) {
            for (size_t i = 0; i < totals.size(); ++i) totals[i] += cx.dominance_counts[i];
            cx.dominance_counts.fill(0);
        }
        std::cerr << "hr_via_dominance " << phase_open_.name;
        for (auto count : totals) std::cerr << " " << count;
        std::cerr << "\\n";""")


def prepare_release(tree):
    header = tree / "src/router_internal.hpp"
    change(header, "    struct alignas(8) SiteRec {", """    struct alignas(8) SiteRec {
        uint32_t failed_gen = 0;
        float failed_g = 0;""")
    change(header, 'sizeof(SiteRec) == 8, "eight site records per cache line"',
           'sizeof(SiteRec) == 16, "site record with the previous failed scan"')
    search = tree / "src/router_search.cpp"
    clear = "        clear_sites(cx, &SiteRec::seen);"
    change(search, clear, clear + "\n        clear_sites(cx, &SiteRec::failed_gen);")
    start = "            bool any_cand = false;\n            uint64_t cand_mask = 0;"
    data = search.read_text()
    end = data.index("\nvoid GridRouter::mark_neck_zone", data.index(start))
    if not data[data.index("\n        }\n", data.index(start)):end] == "\n        }\n    }\n    return false;\n}\n":
        raise ValueError("the via block must be the final operation of the expansion")
    change(search, start, """            auto& memo = cx.sites[static_cast<std::size_t>(y) * nx_ + x];
            const bool can_reuse = hist_nonneg && vc_f >= 0;
            if (can_reuse && memo.failed_gen == cx.search_gen && gn >= memo.failed_g) continue;
""" + start)
    old = "            if (any_cand) {\n                int occ = via_check"
    change(search, old, """            if (!any_cand && can_reuse) {
                // A higher or equal g was skipped above. This is the first or lowest empty scan.
                memo.failed_gen = cx.search_gen;
                memo.failed_g = gn;
            }
""" + old)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tree", type=Path)
    parser.add_argument("--audit", action="store_true")
    args = parser.parse_args()
    (instrument if args.audit else prepare_release)(args.tree)
