# SPDX-License-Identifier: AGPL-3.0-or-later
"""Join observed window semantics, exact key streams and online placement decisions."""
import argparse
from collections import defaultdict
import json
from pathlib import Path

from handoff_budget import source_windows


def checked_windows(lines, reference):
    records = (line for line in lines if line.startswith(("hr_window_mode\t", "hr_live_indexed ")))
    prior = {}
    for ordinal, (phase, expected) in enumerate(reference):
        mode = next(records, "").split("\t")
        if len(mode) != 3 or mode[:2] != ["hr_window_mode", phase] or next(records, "") != expected:
            raise ValueError(f"window {ordinal} phase, identity or ordered keys differ")
        fields = list(map(int, mode[2].split()))
        if len(fields) != 17:
            raise ValueError("incomplete mode record")
        layers, disk, neck, hard, penalised, count_dom, corr, forbid, adaptive = fields[:9]
        stages, suffix = fields[9:13], fields[13:]
        _, net, x0, y0, x1, y1, count, _ = expected.split()
        count = int(count)
        if (layers <= 0 or disk <= 0 or any(v not in (0, 1) for v in fields[2:8])
                or adaptive not in (-1, 0, 1) or min(stages + suffix) < 0 or sum(stages) != count
                or sum(suffix) != max(0, count - 8192) or any(b > a for a, b in zip(stages, suffix))
                or (adaptive == -1 and count) or (adaptive != 1 and any(stages[1:]))):
            raise ValueError(f"window {ordinal} stage accounting differs")
        family = "negotiation" if phase.startswith("negotiate ") else phase
        key = (family, net, x0, y0, x1, y1)
        predicted = prior.get(key, 0) > 8192
        prior[key] = count
        cells = (int(x1) - int(x0) + 1) * (int(y1) - int(y0) + 1) * layers
        yield dict(ordinal=ordinal, phase=phase, family=family, net=int(net), cells=cells, count=count,
                   layers=layers, disk=disk, neck=neck, hard=hard, penalised=penalised, count_dom=count_dom,
                   corr=corr, forbid=forbid, adaptive=adaptive, stages=stages, suffix=suffix, predicted=predicted)
    if next(records, None) is not None:
        raise ValueError("extra window record")


def summarize(rows):
    groups = {}
    for name in ("negotiation", "second chance"):
        windows = [r for r in rows if r["family"] == name]
        bins = defaultdict(lambda: dict(windows=0, fine_pops=0, suffix_pops=0))
        stages = [0] * 4
        suffix_stages = [0] * 4
        for r in windows:
            stages = [a + b for a, b in zip(stages, r["stages"])]
            suffix_stages = [a + b for a, b in zip(suffix_stages, r["suffix"])]
            scalar_shape = r["layers"] == 4 and r["disk"] == 1 and not r["neck"] and not r["count_dom"]
            fixed = scalar_shape and not r["hard"] and r["adaptive"] == 0
            fits = r["cells"] <= 524288
            in_bands = fits and r["cells"] > 32768
            conditions = {"all": True, "single_cell_soft": scalar_shape and not r["hard"],
                          "fixed_single_cell_soft": fixed, "fixed_in_live_bands": fixed and in_bands,
                          "predicted_fixed_in_live_bands": fixed and in_bands and r["predicted"],
                          "adaptive_single_cell_soft": scalar_shape and not r["hard"] and r["adaptive"] == 1,
                          "single_cell_soft_fits": scalar_shape and not r["hard"] and fits,
                          "over_capacity": not fits}
            for key, selected in conditions.items():
                b = bins[key]
                if selected:
                    b["windows"] += 1
                    b["fine_pops"] += r["count"]
                    b["suffix_pops"] += sum(r["suffix"])
        groups[name] = dict(coverage=dict(bins), stages=stages, suffix_stages=suffix_stages)
    return groups


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("log", type=Path)
    args = p.parse_args()
    rows = list(checked_windows(args.log.read_text().splitlines(), source_windows()[0]))
    print(json.dumps(summarize(rows), indent=2))
