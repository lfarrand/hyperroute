# SPDX-License-Identifier: AGPL-3.0-or-later
"""Count real scalar cell visits an ideal current unit mask could bypass after existing fast paths."""
from pathlib import Path
import argparse


def replace(text, old, new):
    if text.count(old) != 1:
        raise ValueError(f'unexpected scalar source near {old!r}')
    return text.replace(old, new)


def instrument(source):
    file = source / 'src/router_search.cpp'
    text = file.read_text()
    begin = text.index('    auto eval_sq =')
    end = text.index('    auto eval_via =', begin)
    square = text[begin:end]
    square = replace(square, '        const std::size_t si =', '''
        ++mask_requests;
        const std::size_t si =''')
    square = replace(square, '        float best =', '''
        ++mask_scans;
        unsigned visited = 0;
        float best =''')
    square = replace(square, '                if (cx.corr_on', '                ++visited;\n                if (cx.corr_on')
    square = replace(square, 'if (best <= 1.0f) return 1.0f;', '''if (best <= 1.0f) {
                        if (single && !p.has_neck) {
                            ++eligible_unit;
                            // Only a unit return can have a witness. Count whether a full, current
                            // mask intersected with this callback's restrictions would supply one.
                            bool certified = false;
                            for (int yy=fy0; yy<=fy1 && !certified; ++yy) {
                                for (int xx=fx0; xx<=fx1; ++xx) {
                                    const auto cell = idx(l,xx,yy);
                                    if ((static_cell_[cell] & 0x1fffffffu) != 0x0fffffffu ||
                                        (margin_map() ? count_m_ : count_)[cell] || hist_[cell] != 0.0f) continue;
                                    if (cx.forbid_on && cx.forbid[cell] == cx.forbid_gen) continue;
                                    if (cx.corr_on && cx.corr[static_cast<std::size_t>(div_cf_.div(uint32_t(yy))) * cnx_
                                            + div_cf_.div(uint32_t(xx))] != cx.corr_gen) continue;
                                    certified = true;
                                    break;
                                }
                            }
                            if (certified) ++saved_visits[visited-1];
                        }
                        return 1.0f;
                    }''')
    counters = '    long long mask_requests = 0, mask_scans = 0, eligible_unit = 0, saved_visits[16]{};\n'
    text = text[:begin] + counters + square + text[end:]
    marker = 'kHeurCapMult, kHeurCapAdd, decode_fn, eval_sq, eval_via, hexp, &dir_step_);'
    text = replace(text, marker, marker + r'''
    std::fprintf(stderr, "unit_mask_opportunity %lld %lld %lld", mask_requests, mask_scans, eligible_unit);
    for (auto count : saved_visits) std::fprintf(stderr, " %lld", count);
    std::fputc('\n', stderr);''')
    file.write_text('#include <cstdio>\n'+text)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    instrument(parser.parse_args().source)
