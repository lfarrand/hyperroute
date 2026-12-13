# SPDX-License-Identifier: AGPL-3.0-or-later
"""Observe settled coarse corners and exact request identity in a private one-worker build."""
from pathlib import Path
import sys

from prepare import replace


def instrument(root):
    header = root / "src/heuristic.hpp"
    text = header.read_text()
    marker = "            const float du = cr.d;\n            ++expansions_out;"
    text = replace(text, marker, marker + "\n            hr_distance_trace::settled(vi, du);")
    header.write_text('#include "distance_trace.hpp"\n' + text)
    (root / "src/distance_trace.hpp").write_bytes(Path(__file__).with_name("distance_trace.hpp").read_bytes())
    search = root / "src/router_search.cpp"
    text = search.read_text()
    marker = "    const bool ok = cx.heur.build(cx.marked_goals,"
    text = replace(text, marker, '''    auto inside = [&](const std::vector<int>& nodes) {
        std::vector<int> filtered;
        for (int n : nodes) {
            int l, x, y;
            decode_fn(n, l, x, y);
            if (x >= rx0 && x <= rx1 && y >= ry0 && y <= ry1) filtered.push_back(n);
        }
        std::sort(filtered.begin(), filtered.end());
        filtered.erase(std::unique(filtered.begin(), filtered.end()), filtered.end());
        return filtered;
    };
    hr_distance_trace::begin(net, rx0, ry0, rx1, ry1, key.no_track_layers, key.mode_flags,
                             key.pres_bits, key.stamp_events, key.own_hash, key.corr_hash,
                             key.forbid_key, inside(cx.marked_goals), inside(sources));
''' + marker)
    marker = "kHeurCapMult, kHeurCapAdd, decode_fn, eval_sq, eval_via, hexp, &dir_step_);"
    search.write_text(replace(text, marker, marker + """
    hr_distance_trace::finish(hexp, ok, cx.heur.exhausted());"""))


if __name__ == "__main__":
    instrument(Path(sys.argv[1]))
