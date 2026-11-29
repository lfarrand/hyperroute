# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check each frozen long-window trial against its original output and full-route oracle."""
import hashlib
import json
import math
from pathlib import Path
import random
from zipfile import ZipFile

from entry_evidence import verify_graph


def times(lines, mode, nodes):
    device = "ready" if mode == "cpu" else "ready AMD Radeon RX 9070 XT"
    if len(lines) != 3 or lines[0] != device:
        raise ValueError("wrong device or incomplete trial")
    values = []
    for line in lines[1:]:
        fields = line.split()
        if mode != "cpu":
            if len(fields) != 4 or fields[0] != mode or fields[2:] != ["1", str(nodes)]:
                raise ValueError("window count, path length or mode differs")
            fields = fields[1:2]
        if len(fields) != 1:
            raise ValueError("expected one elapsed time")
        elapsed = float(fields[0])
        if not math.isfinite(elapsed) or elapsed <= 0:
            raise ValueError("invalid replay time")
        values.append(elapsed)
    return values


def verify(root, original):
    runs = root / "runs"
    expected = json.loads((root / "expected.json").read_bytes())
    modes = ["cpu", "resident", "upload"]
    if [w["ordinal"] for w in expected] != [1477, 1517, 1646, 2412]:
        raise ValueError("original window list differs")
    items = []
    with ZipFile(original) as archive:
        for window in expected:
            name = f"w-{window['ordinal']}"
            capture = (root / (name+".bin")).read_bytes()
            trace = (runs / (name+".trace")).read_text()
            if (capture != archive.read(name+".bin") or trace != archive.read(name+".trace").decode()
                    or hashlib.sha256(capture).hexdigest() != window["sha256"]
                    or hashlib.sha256(trace.encode()).hexdigest() != window["trace_sha256"]):
                raise ValueError("original graph or normalized ordered trace differs")
            checked = verify_graph(window["ordinal"], capture, trace.splitlines())
            if any(window[key] != value for key, value in checked.items()):
                raise ValueError("board keys, bounds or CPU path trailer differs")
            audit = (runs / (name+".audit.log")).read_text().splitlines()
            if len(audit) != 2 or audit[0] != "ready AMD Radeon RX 9070 XT":
                raise ValueError("incomplete Radeon audit")
            fields = audit[1].split()
            if (len(fields) != 4 or fields[0] != "audit" or fields[2:] != ["1", str(window["path_nodes"])]
                    or not math.isfinite(float(fields[1])) or float(fields[1]) <= 0):
                raise ValueError("unexpected Radeon audit result")
            items.extend((name, mode, window["path_nodes"]) for mode in modes)

    rows = [json.loads(s) for s in (runs/"runs.jsonl").read_bytes().splitlines()]
    plan = []
    for rnd in range(1, 8):
        order = items.copy()
        random.Random(46802+rnd).shuffle(order)
        plan.extend((rnd, *item) for item in order)
    for row, (rnd, name, mode, nodes) in zip(rows, plan, strict=True):
        if (row["round"], row["window"], row["mode"]) != (rnd, name, mode):
            raise ValueError("journal order differs")
        stdout = (runs / f"{rnd}-{name}-{mode}.log").read_bytes()
        if hashlib.sha256(stdout).hexdigest() != row["stdout_sha256"]:
            raise ValueError("trial output hash differs")
        if times(stdout.decode().splitlines(), mode, nodes) != [row["warm_ms"], row["repeat_ms"]]:
            raise ValueError("journal and raw elapsed intervals differ")
        if not math.isfinite(row["process_ms"]) or row["process_ms"] <= 0:
            raise ValueError("invalid process time")
    return rows


if __name__ == "__main__":
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("study", type=Path)
    args = parser.parse_args()
    print(len(verify(args.study, Path(__file__).with_name("m4-long-entry-replay.zip"))), "verified trials")
