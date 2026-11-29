# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reconcile on-route bulk rekeys with the previously measured scalar frontier."""
import argparse
import json
from pathlib import Path


def summarize(checks, engine):
    boards = ["ecc83-pp", "StickHub", "video"]
    journal = list(map(json.loads, (checks / "runs.jsonl").read_bytes().splitlines()))
    if [(r["board"], r["mode"], r["device_opened"]) for r in journal] != [(b, engine, True) for b in boards]:
        raise ValueError("incomplete native verification")
    rows = []
    for board in boards:
        log = (checks / f"{board}-0-{engine}.log").read_text()
        entries = [tuple(map(int, line.split()[1:])) for line in log.splitlines() if line.startswith("hr_rekey_scan ")]
        if any(old < 0 or kept < 0 or kept > old for old, kept in entries):
            raise ValueError("invalid rekey counters")
        rows.append(dict(board=board, rekeys=len(entries), entries=sum(n for n, _ in entries),
                         survivors_with_duplicates=sum(n for _, n in entries)))
    # Independent complete-video observation archived in indexed-search/m4-live-band-video.zip.
    if (rows[-1]["rekeys"], rows[-1]["entries"]) != (991, 22_578_966):
        raise ValueError("video rekey count differs from the original queue")
    return rows


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("checks", type=Path)
    parser.add_argument("engine", choices=["metal", "hip"])
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.write_text(json.dumps(summarize(args.checks, args.engine), indent=2) + "\n")
