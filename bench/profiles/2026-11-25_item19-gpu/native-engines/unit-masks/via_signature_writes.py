# SPDX-License-Identifier: AGPL-3.0-or-later
"""Use the static square exclusion to reproduce just the scalar scan's cache updates."""
import argparse
from pathlib import Path
from textwrap import indent

from scan_opportunity import replace


def instrument(root, audit):
    path = root/'src/router_search.cpp'
    text = path.read_text()
    start = text.index('    auto eval_via =')
    stop = text.index('    long long hexp =', start)
    body = text[start:stop]
    begin = body.index('        bool safe_skip = excluded;')
    end = body.index('        float best = detail::kHeurInf;', begin)
    if 'if (safe_skip) return detail::kHeurInf;' not in body[begin:end]:
        raise ValueError('apply to the private release via-signature source')
    # Leave the original filtering, compiled into two loops. The excluded specialization only
    # computes occupancy when hard routing can reject a candidate before its original via_check.
    scan = body[end:body.rindex('    };')]
    mark = '                if (no_via_[c] || cx.sites[c].own) continue;'
    scan = replace(scan, mark, mark+'''
                if constexpr (Rejected) {
                    if (cx.sites[c].seen == cx.search_gen) continue;
                }''')
    mark = '                const int tocc = one ?'
    scan = replace(scan, mark, '''                int tocc = 0;
                if (!Rejected || hard_) tocc = one ?''')
    mark = '                const int vocc = via_check(cx, net, x, y);'
    scan = replace(scan, mark, '''                if constexpr (Rejected) {
                    // A clear bit proves via_check would store an illegal result for this site.
                    cx.sites[c].seen = cx.search_gen;
                    cx.sites[c].occ = 0xffff;
                    ++cx.via_checks;
                    continue;
                }
''' + mark)
    inner = '        auto scan = [&]<bool Rejected>() -> float {\n' + indent(scan, '    ') + '        };\n'
    branch = '''        if (!excluded) return scan.template operator()<false>();
'''
    if audit:
        branch += '''        static_assert(kHeurShift == 2);
        std::array<SiteRec, 16> initial, predicted;
        auto visit = [&](auto&& action) {
            unsigned i = 0;
            for (int y = fy0; y <= fy1; ++y)
                for (int x = fx0; x <= fx1; ++x)
                    action(i++, cx.sites[static_cast<std::size_t>(y)*nx_+x]);
        };
        visit([&](unsigned i, SiteRec& site){ initial[i] = site; });
        const auto old_count = cx.via_checks;
        const float shortcut = scan.template operator()<true>();
        visit([&](unsigned i, SiteRec& site){ predicted[i] = site; site = initial[i]; });
        const auto predicted_count = cx.via_checks;
        cx.via_checks = old_count;
        const float original = scan.template operator()<false>();
        if (original != detail::kHeurInf || shortcut != original || cx.via_checks != predicted_count)
            throw std::runtime_error("excluded via scan differs from scalar");
        visit([&](unsigned i, const SiteRec& site) {
            if (site.seen != predicted[i].seen || site.occ != predicted[i].occ || site.own != predicted[i].own)
                throw std::runtime_error("excluded via scan changed different cache entries");
        });
        ++excluded_scans;
        excluded_cells += (fy1-fy0+1)*(fx1-fx0+1);
        installed_entries += predicted_count - old_count;
        return original;
'''
    else:
        branch += '        return scan.template operator()<true>();\n'
    counters = '    long long excluded_scans = 0, excluded_cells = 0, installed_entries = 0;\n' if audit else ''
    text = text[:start]+counters+body[:begin]+inner+branch+'    };\n\n'+text[stop:]
    if audit:
        mark = 'kHeurCapMult, kHeurCapAdd, decode_fn, eval_sq, eval_via, hexp, &dir_step_);'
        text = replace(text, mark, mark+r'''
    std::fprintf(stderr, "via_cache_writes %lld %lld %lld\n", excluded_scans, excluded_cells, installed_entries);''')
    path.write_text(text)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('--audit', action='store_true')
    args = parser.parse_args()
    instrument(args.source, args.audit)
