# SPDX-License-Identifier: AGPL-3.0-or-later
"""Measure whole-square via ownership certificates and the cache writes their scans perform."""
import argparse
from pathlib import Path

from scan_opportunity import replace


def instrument(source):
    path = source / 'src/router_search.cpp'
    text = path.read_text()
    begin = text.index('    auto eval_via =')
    end = text.index('    long long hexp =', begin)
    body = text[begin:end]
    body = replace(body, '        if (h_stat_via_', '        ++via_requests;\n        if (h_stat_via_')
    marker = '        float best = detail::kHeurInf;'
    body = replace(body, marker, '''        ++via_scans;
        // Inspect the complete aligned square. The actual window may only use a subset.
        bool any_owner = false, allowed = false;
        const auto& owners = via_classes_[p.via_class].owner_field;
        for (int yy = Y << kHeurShift; yy < std::min(ny_, (Y + 1) << kHeurShift) && !allowed; ++yy) {
            for (int xx = X << kHeurShift; xx < std::min(nx_, (X + 1) << kHeurShift); ++xx) {
                const auto owner = owners[static_cast<std::size_t>(yy) * nx_ + xx];
                any_owner |= owner != kBlocked;
                if (owner == kFree || owner == net) { allowed = true; break; }
            }
        }
        const auto prior_checks = cx.via_checks;
        long long calls = 0;
''' + marker)
    body = replace(body, '                if (cx.corr_on', '                ++via_visits;\n                if (cx.corr_on')
    body = replace(body, '                const int vocc =', '                ++calls;\n                const int vocc =')
    body = replace(body, 'if (best <= vc_f) return vc_f;', '''if (best <= vc_f) {
                        if (!allowed) throw std::runtime_error("via certificate hid a unit price");
                        return vc_f;
                    }''')
    body = replace(body, '        return best;', '''        if (!allowed) {
            if (best != detail::kHeurInf) throw std::runtime_error("via certificate hid a finite price");
            const long long area = (fx1-fx0+1) * (fy1-fy0+1);
            // Category zero rejects every net. Category one rejects only this net.
            auto& category = certificates[any_owner ? 1 : 0];
            ++category[0];
            category[1] += area;
            category[2] += calls;
            category[3] += cx.via_checks - prior_checks;
            if (cx.via_checks == prior_checks) {
                ++category[4];
                category[5] += area;
            }
        }
        return best;''')
    text = text[:begin] + '''    long long via_requests = 0, via_scans = 0, via_visits = 0;
    long long certificates[2][6]{};
''' + body + text[end:]
    marker = 'kHeurCapMult, kHeurCapAdd, decode_fn, eval_sq, eval_via, hexp, &dir_step_);'
    text = replace(text, marker, marker + r'''
    std::fprintf(stderr, "via_square_demand %lld %lld %lld", via_requests, via_scans, via_visits);
    for (const auto& category : certificates)
        for (const auto value : category) std::fprintf(stderr, " %lld", value);
    std::fputc('\n', stderr);''')
    path.write_text('#include <cstdio>\n' + text)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('source', type=Path)
    instrument(p.parse_args().source)
