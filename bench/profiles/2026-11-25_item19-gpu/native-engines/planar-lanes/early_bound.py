# SPDX-License-Identifier: AGPL-3.0-or-later
"""Move the two existing cost bounds ahead of the planar corridor and forbid checks."""
import argparse
from pathlib import Path


def prepare(source, audit=False):
    bounds = '                    if (xx < rx0 || xx > rx1 || yy < ry0 || yy > ry1) continue;\n'
    corridor = '''                    if (corr_on &&
                        corr_arr[static_cast<std::size_t>(div_cf_.div(static_cast<uint32_t>(yy))) * cnx_ +
                                 div_cf_.div(static_cast<uint32_t>(xx))] != corr_gen)
                        continue;
'''
    index = '                    const int nb = n + step_n[d];\n'
    forbid = '                    if (forbid_on && forbid_arr[nb] == forbid_gen) continue;\n'
    target = '''                    NodeRec& nr = nodes[nb];
                    const float step = dir_row[static_cast<std::size_t>(d)];
                    const float bend = bend_row[d];
                    const bool seen = nr.seen == sgen;
'''
    costs = '''                    if (seen) {
                        if (hist_nonneg && gn + (step + bend) >= nr.g) continue;
                        if (gn + (step * (1.0f + hist_arr[nb]) + bend) >= nr.g) continue;
                    }
'''
    old = bounds + corridor + index + forbid + target + costs
    if source.count(old) != 1:
        raise ValueError("expected the pinned default-class planar loop")
    if not audit:
        return source.replace(old, bounds + index + target + costs + corridor + forbid)
    # Run the original checks. Shadow both possible orders on every in-window direction.
    declaration = '''    struct EarlyBoundCounts {
        unsigned long long directions{}, dominated{}, corridor{}, corridor_saved{}, forbid{}, forbid_saved{};
        unsigned long long excluded{}, extra_history{};
        ~EarlyBoundCounts() {
            std::fprintf(stderr, "hr_early_bound %llu %llu %llu %llu %llu %llu %llu %llu\\n",
                         directions, dominated, corridor, corridor_saved, forbid, forbid_saved, excluded, extra_history);
        }
    };
    static thread_local EarlyBoundCounts costs_first;
'''
    anchor = '    ++cx.search_gen;'
    if source.count(anchor) != 1:
        raise ValueError("expected one fine-window start")
    shadow = '''                    {
                        const int dest = n + step_n[d];
                        const NodeRec& rec = nodes[dest];
                        const bool seen_before = rec.seen == sgen;
                        const float step_cost = dir_row[d], bend_cost = bend_row[d];
                        const bool cheap = seen_before && hist_nonneg && gn + (step_cost + bend_cost) >= rec.g;
                        const bool history_read = seen_before && !cheap;
                        const bool dominated = cheap || (history_read && gn + (step_cost * (1.0f + hist_arr[dest]) + bend_cost) >= rec.g);
                        const bool outside = corr_on && corr_arr[static_cast<std::size_t>(div_cf_.div(static_cast<uint32_t>(yy))) * cnx_
                            + div_cf_.div(static_cast<uint32_t>(xx))] != corr_gen;
                        const bool check_forbid = forbid_on && !outside;
                        const bool excluded = outside || (check_forbid && forbid_arr[dest] == forbid_gen);
                        ++costs_first.directions;
                        costs_first.dominated += dominated;
                        costs_first.corridor += corr_on;
                        costs_first.corridor_saved += corr_on && dominated;
                        costs_first.forbid += check_forbid;
                        costs_first.forbid_saved += check_forbid && dominated;
                        costs_first.excluded += excluded;
                        costs_first.extra_history += excluded && history_read;
                    }
'''
    return '#include <cstdio>\n' + source.replace(anchor, declaration + anchor).replace(old, bounds + shadow + old[len(bounds):])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("--audit", action="store_true")
    args = parser.parse_args()
    path = args.source / "src/router_search.cpp"
    path.write_text(prepare(path.read_text(), args.audit))
