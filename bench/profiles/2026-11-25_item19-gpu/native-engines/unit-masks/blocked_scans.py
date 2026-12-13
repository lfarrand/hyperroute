# SPDX-License-Identifier: AGPL-3.0-or-later
"""Count newly certifiable full scans for impassable squares after existing shortcuts."""
import argparse
from pathlib import Path

from scan_opportunity import replace


def instrument(source):
    path = source / 'src/router_search.cpp'
    text = path.read_text()
    start = text.index('    auto eval_sq =')
    stop = text.index('    auto eval_via =', start)
    body = text[start:stop]
    body = replace(body, '        const std::size_t si =', '        ++requests;\n        const std::size_t si =')
    body = replace(body, '        float best =', '        ++scans;\n        float best =')
    body = replace(body, '        return best;', '''
        if (single && !p.has_neck) {
            if (best == detail::kHeurInf) ++infinite_scans;
            bool possible = false;
            for (int yy = fy0; yy <= fy1 && !possible; ++yy) {
                for (int xx = fx0; xx <= fx1; ++xx) {
                    const auto cell = idx(l, xx, yy);
                    if (hard_ && (margin_map() ? count_m_ : count_)[cell]) continue;
                    if ((static_cell_[cell] & kStaticWireBlock) && !(cx.nodes[cell].flags & kFlagTerm)) continue;
                    if (cx.forbid_on && cx.forbid[cell] == cx.forbid_gen) continue;
                    if (cx.corr_on && cx.corr[static_cast<std::size_t>(div_cf_.div(uint32_t(yy))) * cnx_
                            + div_cf_.div(uint32_t(xx))] != cx.corr_gen) continue;
                    possible = true;
                    break;
                }
            }
            if (!possible) {
                if (best != detail::kHeurInf) throw std::runtime_error("false impassable square");
                ++certified_scans;
                certified_visits += (fx1 - fx0 + 1) * (fy1 - fy0 + 1);
            }
        }
        return best;''')
    text = text[:start] + '    long long requests=0, scans=0, infinite_scans=0, certified_scans=0, certified_visits=0;\n' + body + text[stop:]
    marker = 'kHeurCapMult, kHeurCapAdd, decode_fn, eval_sq, eval_via, hexp, &dir_step_);'
    text = replace(text, marker, marker + r'''
    std::fprintf(stderr,"blocked_opportunity %lld %lld %lld %lld %lld\n",
                 requests, scans, infinite_scans, certified_scans, certified_visits);''')
    path.write_text('#include <cstdio>\n'+text)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=Path)
    instrument(p.parse_args().source)
