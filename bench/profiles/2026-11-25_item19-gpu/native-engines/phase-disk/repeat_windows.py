# SPDX-License-Identifier: AGPL-3.0-or-later
"""Count actual fine pops in whole-window streams seen earlier on the same net and bounds."""
from collections import Counter, defaultdict
import json
from handoff_budget import source_windows


def count_repeats(windows):
    previous = {}
    seen = set()
    phases = defaultdict(Counter)
    families = defaultdict(Counter)
    for phase, line in windows:
        family = "negotiation" if phase.startswith("negotiate ") else phase
        if family not in ("negotiation", "second chance"):
            continue
        tag, net, x0, y0, x1, y1, pops, digest = line.split()
        if tag != "hr_live_indexed" or len(bytes.fromhex(digest)) != 32:
            raise ValueError("invalid window key stream")
        key = (family, net, x0, y0, x1, y1)
        stream = (int(pops), digest)
        count = stream[0]
        prior = key in previous
        last_match = previous.get(key) == stream
        any_match = (key, stream) in seen
        for group in (phases[phase], families[family]):
            group.update(windows=1, nonempty=int(count > 0), pops=count,
                         prior_box_pops=count if prior else 0,
                         last_match_pops=count if last_match else 0,
                         last_match_nonempty=int(last_match and count > 0),
                         any_match_pops=count if any_match else 0,
                         any_match_nonempty=int(any_match and count > 0))
        previous[key] = stream
        seen.add((key, stream))
    return dict(per_phase=dict(phases), families=dict(families))


if __name__ == "__main__":
    print(json.dumps(count_repeats(source_windows()[0]), indent=2))
