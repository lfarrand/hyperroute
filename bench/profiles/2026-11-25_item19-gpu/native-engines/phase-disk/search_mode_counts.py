# SPDX-License-Identifier: AGPL-3.0-or-later
"""Match each selected fine-search specialization to its mode, phase and original key stream."""
from collections import Counter, defaultdict


def count_modes(lines, original):
    tags = ("hr_search_mode ", "hr_window_mode\t", "hr_live_indexed ")
    records = iter(line for line in lines if line.startswith(tags))
    counts = defaultdict(Counter)
    for window in original:
        selected, observed, stream = (next(records, "") for _ in range(3))
        if not selected.startswith(tags[0]) or not observed.startswith(tags[1]) or stream != window:
            raise ValueError("search selection, window or ordered keys differ")
        _, phase, fields = observed.split("\t")
        values = list(map(int, fields.split()))
        if len(values) != 17:
            raise ValueError("incomplete search mode record")
        layers, disk, neck, hard, penalised, count_dom, corr, forbid = values[:8]
        pops = int(stream.split()[-2])
        if layers <= 0 or disk <= 0 or min(values[9:]) < 0 or sum(values[9:13]) != pops:
            raise ValueError("mode or stage count differs")
        expected = 0
        if disk == 1 and not (hard or count_dom or neck):
            if corr and not (forbid or penalised):
                expected = 1
            if penalised and forbid and not corr:
                expected = 2
        if int(selected.split()[1]) != expected:
            raise ValueError("specialization disagrees with actual routing mode")
        counts[phase][str(expected)] += pops
    if next(records, None) is not None:
        raise ValueError("extra mode or ordered stream")
    return dict(counts)
