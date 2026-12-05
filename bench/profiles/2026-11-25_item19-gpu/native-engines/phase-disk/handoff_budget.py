# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check the full ordered video replay and calculate the host handoff payload."""
import argparse
from collections import defaultdict
import json
from pathlib import Path
from statistics import median
from zipfile import ZipFile
from long_windows import read_windows


def source_windows():
    fixture = Path(__file__).resolve().parent.parent / "indexed-search/m4-video-batches.zip"
    with ZipFile(fixture) as z:
        lines = z.read("checks/video-0-metal.log").decode().splitlines()
        report = json.loads(z.read("checks/video-0-metal.json"))
        grouped = read_windows(lines, report["phases"])
        cursor = defaultdict(int)
        rows = []
        for line in lines:
            if line.startswith("hr_window_phase\t"):
                phase = line.split("\t")[1]
                entry = grouped[phase][cursor[phase]]
                cursor[phase] += 1
                rows.append((phase, "hr_live_indexed " + " ".join(map(str, entry))))
        if len(rows) != json.loads(z.read("span.json"))["trace"]["searches"]:
            raise ValueError("incomplete reference trace")
    return rows, report["grid_nx"], report["grid_ny"]


def reconcile(lines, reference, width, height, layers):
    ordinal = 0
    event = None
    result = []
    for line in lines:
        if line.startswith("hr_frontier_handoff "):
            if event is not None:
                raise ValueError("duplicate handoff")
            event = list(map(int, line.split()[1:]))
        if not line.startswith("hr_live_indexed "):
            continue
        if ordinal >= len(reference) or line != reference[ordinal][1]:
            raise ValueError(f"ordered key stream or window differs at {ordinal}")
        phase = reference[ordinal][0]
        _, net, x0, y0, x1, y1, pops, _ = line.split()
        net, x0, y0, x1, y1, pops = map(int, (net, x0, y0, x1, y1, pops))
        target = phase.startswith("negotiate ") or phase == "second chance"
        if (event is not None) != (target and pops > 8192):
            raise ValueError(f"unexpected or missing handoff in window {ordinal}")
        if event is not None:
            sequence, nl, seen, flagged, pending, key = event
            cells = (x1-x0+1) * (y1-y0+1) * layers
            node = key & 0xffffffff
            layer, site = divmod(node, width * height)
            y, x = divmod(site, width)
            if (sequence != ordinal or nl != layers or not 0 < seen <= cells or not 0 <= flagged <= cells-seen
                    or pending < 0 or not 0 <= key < 2**64 or layer >= nl or not (x0 <= x <= x1 and y0 <= y <= y1)):
                raise ValueError(f"invalid state counts or current key in window {ordinal}")
            # Separate contiguous value and ID arrays have no per-entry padding.
            result.append(dict(ordinal=ordinal, phase=phase, net=net, bounds=[x0,y0,x1,y1],
                               remaining_pops=pops-8192, seen=seen, flags_only=flagged, pending=pending,
                               current_key=key, sparse_bytes=20*seen + 5*flagged + 8*(1+pending),
                               dense_bytes=16*cells + 8*(1+pending)))
        ordinal += 1
        event = None
    if ordinal != len(reference) or event is not None:
        raise ValueError("incomplete replay")
    return result


def summarize(rows):
    groups = defaultdict(list)
    for row in rows:
        label = "negotiation" if row["phase"].startswith("negotiate ") else row["phase"]
        groups[label].append(row)
    summary = {}
    for label, group in groups.items():
        metrics = {"windows": len(group)}
        for k in ("seen", "flags_only", "pending", "remaining_pops", "sparse_bytes", "dense_bytes"):
            values = [r[k] for r in group]
            metrics[k] = dict(total=sum(values), median=median(values), minimum=min(values), maximum=max(values))
        summary[label] = metrics
    return summary


def predict_at_entry(reference, checkpoints):
    """Start early if the latest completed window with the same phase family, net and bounds was long."""
    prior = {}
    payload = {r["ordinal"]: r["sparse_bytes"] for r in checkpoints}
    results = {}
    for ordinal, (phase, line) in enumerate(reference):
        family = "negotiation" if phase.startswith("negotiate ") else phase
        if family not in ("negotiation", "second chance"):
            continue
        _, net, x0, y0, x1, y1, pops, _ = line.split()
        key = (family, net, x0, y0, x1, y1)
        # Consult only earlier completed windows. Never reuse prices, paths or state.
        predicted = prior.get(key, 0) > 8192
        pops = int(pops)
        prior[key] = pops
        r = results.setdefault(family, dict(early_starts=0, correct_long=0, short_starts=0,
                                            late_starts=0, avoided_midsearch_bytes=0, short_pops=0))
        if predicted:
            r["early_starts"] += 1
            if pops > 8192:
                r["correct_long"] += 1
                r["avoided_midsearch_bytes"] += payload[ordinal]
            else:
                r["short_starts"] += 1
                r["short_pops"] += pops
        elif pops > 8192:
            r["late_starts"] += 1
    return results


def queue_policy(rows):
    """Use even net IDs to choose a queue threshold; measure the fixed rule on odd net IDs."""
    result = {}
    for phase in ("negotiation", "second chance"):
        phase_rows = [r for r in rows if ("negotiation" if r["phase"].startswith("negotiate ") else r["phase"]) == phase]
        train = [r for r in phase_rows if r["net"] % 2 == 0]
        holdout = [r for r in phase_rows if r["net"] % 2]
        if not train or not holdout:
            raise ValueError("both net partitions must contain continuing windows")

        def totals(records):
            return dict(windows=len(records), remaining_pops=sum(r["remaining_pops"] for r in records),
                        sparse_bytes=sum(r["sparse_bytes"] for r in records))

        required = 9 * totals(train)["remaining_pops"]
        threshold = 0
        for power in range(max(r["pending"] for r in train).bit_length()):
            candidate = 1 << power
            if 10 * sum(r["remaining_pops"] for r in train if r["pending"] >= candidate) < required:
                break
            threshold = candidate
        result[phase] = dict(threshold=threshold)
        for label, split in (("even_training", train), ("odd_holdout", holdout)):
            result[phase][label] = dict(all=totals(split), selected=totals([r for r in split if r["pending"] >= threshold]))
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    args = parser.parse_args()
    windows, width, height = source_windows()
    rows = reconcile(args.log.read_text().splitlines(), windows, width, height, 4)
    print(json.dumps(dict(summary=summarize(rows), entry_prediction=predict_at_entry(windows, rows), queue_policy=queue_policy(rows), windows=rows), indent=2))
