# SPDX-License-Identifier: AGPL-3.0-or-later
"""Group the eight independent cost bounds of an interior planar expansion in a private build."""
import argparse
from pathlib import Path


def replace_once(source, old, new):
    if source.count(old) != 1:
        raise ValueError("unexpected dense-owner source around " + old[:70])
    return source.replace(old, new)


def prepare(source, audit):
    source = replace_once(source, '#include "router_internal.hpp"',
                          '#include "router_internal.hpp"\n#include <bit>\n#include <cstdio>')
    if audit:
        marker = '    ++cx.search_gen;'
        source = replace_once(source, marker, '''    struct PlanarCounts {
        unsigned long long groups[9]{}, fallback{}, eligible_skips{};
        ~PlanarCounts() {
            std::fprintf(stderr, "hr_planar_bounds %llu %llu", fallback, eligible_skips);
            for (auto n : groups) std::fprintf(stderr, " %llu", n);
            std::fputc('\\n', stderr);
        }
    };
    static thread_local PlanarCounts planar;
''' + marker)
    anchor = '                const uint32_t* const forbid_arr = forbid_on ? cx.forbid.data() : nullptr;\n'
    loop = '                for (int d = 0; d < 8; ++d) {'
    grouped = '''                const bool interior = x > rx0 && x < rx1 && y > ry0 && y < ry1 && hist_nonneg;
                unsigned remaining = 255u;
                if (interior) {
                    // These distinct neighbours cannot be modified by an earlier direction's relaxation.
                    unsigned excluded = 0;
                    for (int lane = 0; lane < 8; ++lane) {
                        const NodeRec& target = nodes[n + step_n[lane]];
                        const float bound = gn + (dir_row[lane] + bend_row[lane]);
                        const bool dominated = target.seen == sgen && bound >= target.g;
                        excluded |= static_cast<unsigned>(dominated) << lane;
                    }
                    remaining ^= excluded;
                }
'''
    if audit:
        walk = '''                if (interior) ++planar.groups[std::popcount(remaining)];
                else ++planar.fallback;
''' + loop
    else:
        walk = '''                for (; remaining; remaining &= remaining - 1) {
                    const int d = std::countr_zero(remaining);'''
    source = replace_once(source, anchor + loop, anchor + grouped + walk)
    check = '                        if (hist_nonneg && gn + (step + bend) >= nr.g) continue;'
    if audit:
        marker = '                    if (seen) {\n' + check
        oracle = '''                    if (interior) {
                        const bool rejected = (remaining & (1u << d)) == 0;
                        if (rejected != (seen && gn + (step + bend) >= nr.g))
                            throw std::runtime_error("planar bound disagrees with ordered scalar");
                        planar.eligible_skips += rejected;
                    }
'''
        return replace_once(source, marker, oracle + marker)
    return replace_once(source, check, check.replace('if (hist_nonneg', 'if (!interior && hist_nonneg'))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("source", type=Path)
    p.add_argument("--audit", action="store_true")
    args = p.parse_args()
    target = args.source / "src/router_search.cpp"
    target.write_text(prepare(target.read_text(), args.audit))
