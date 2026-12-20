# SPDX-License-Identifier: AGPL-3.0-or-later
"""Compare per-window identities, counts and SHA-256 of every accepted full priority key."""
import argparse
import hashlib
import json
from pathlib import Path
import re


def windows(path):
    records = []
    for line in path.read_text().splitlines():
        if not line.startswith("hr_live_indexed "):
            continue
        _, net, x0, y0, x1, y1, count, digest = line.split()
        record = tuple(map(int, (net, x0, y0, x1, y1, count)))
        if record[-1] < 0 or not re.fullmatch("[a-f0-9]{64}", digest):
            raise ValueError("malformed window record")
        if record[-1] == 0 and digest != hashlib.sha256(b"").hexdigest():
            raise ValueError("wrong empty-window hash")
        records.append((*record, digest))
    return records


def fine_searches(report):
    # WorkSnap adds fine-window calls and coarse corridor searches. Only the former use this heap.
    corridors = 0
    for note in report["notes"]:
        if note.startswith("coarse-grid corridors:"):
            match = re.fullmatch(r"coarse-grid corridors: (\d+) of (\d+) searches found a path inside their corridor", note)
            if not match or int(match[1]) > int(match[2]):
                raise ValueError("malformed coarse corridor count")
            corridors += int(match[2])
    return report["searches"] - corridors


def check(control, candidate, board):
    name = board + "-0-metal"
    data = []
    for source in (control, candidate):
        report = json.loads((source / (name + ".json")).read_bytes())
        trace = windows(source / (name + ".log"))
        expected = sum(phase["expansions"] - phase["coarse_expansions"] for phase in report["phases"])
        if len(trace) != fine_searches(report) or sum(r[-2] for r in trace) != expected:
            raise ValueError(f"incomplete fine-search trace on {board}: {len(trace)} windows for {fine_searches(report)} fine searches")
        data.append(trace)
    first, second = data
    if first != second:
        mismatch = next((i for i, pair in enumerate(zip(first, second)) if pair[0] != pair[1]), min(len(first), len(second)))
        raise ValueError(f"{board}: ordered trace differs at search {mismatch + 1}: "
                         f"{first[mismatch:mismatch+1]} / {second[mismatch:mismatch+1]}")
    return dict(board=board, searches=len(first), populated=sum(r[-2] > 0 for r in first),
                accepted=sum(r[-2] for r in first), trace_sha256=hashlib.sha256(
                    json.dumps(first, separators=(",", ":")).encode("ascii")).hexdigest())


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("control", "candidate", "output"):
        p.add_argument(name, type=Path)
    p.add_argument("--boards", nargs="+", required=True)
    args = p.parse_args()
    rows = [check(args.control, args.candidate, b) for b in args.boards]
    args.output.write_text(json.dumps(rows, indent=2) + "\n")
