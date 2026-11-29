# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check every live bitmap rebuild against the scan audit on the same board and device."""
import argparse
import json
from pathlib import Path


def events(path, marker):
    return [list(map(int, line.split()[1:])) for line in path.read_text().splitlines()
            if line.startswith(marker + " ")]


def compare(candidate, control, mode):
    boards = ["ecc83-pp", "StickHub", "video"]
    journals = []
    for folder in (candidate, control):
        journal = [json.loads(line) for line in (folder / "runs.jsonl").read_bytes().splitlines()]
        if [(r["board"], r["mode"], r["device_opened"]) for r in journal] != [(b, mode, True) for b in boards]:
            raise ValueError("incomplete native suite")
        journals.append(journal)
    result = []
    for a, b in zip(*journals):
        if any(a[k] != b[k] for k in ("session", "dsn_sha256", "searches", "expansions")):
            raise ValueError("route or logical work differs")
        name = f"{a['board']}-0-{mode}.log"
        bitmap = events(candidate / name, "hr_rekey_bits")
        scan = events(control / name, "hr_rekey_scan")
        if [r[:2] for r in bitmap] != scan:
            raise ValueError("different input frontier at a rekey")
        for old, kept, unique, groups, words in bitmap:
            if not (0 <= groups <= unique <= kept <= old and unique <= 64 * groups and groups <= words):
                raise ValueError("inconsistent bitmap counters")
        totals = [sum(r[i] for r in bitmap) for i in range(4)]
        result.append(dict(board=a["board"], rekeys=len(bitmap), entries=totals[0], survivors=totals[1],
                           unique=totals[2], occupied_words=totals[3],
                           bitmap_bytes=max((8 * r[4] for r in bitmap), default=0)))
    return result


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("candidate", "control"):
        p.add_argument(name, type=Path)
    p.add_argument("mode", choices=("hip", "metal"))
    p.add_argument("output", type=Path)
    args = p.parse_args()
    args.output.write_text(json.dumps(compare(args.candidate, args.control, args.mode), indent=2) + "\n")
