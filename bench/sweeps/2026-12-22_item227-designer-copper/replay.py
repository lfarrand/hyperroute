#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Replay Plan item 227 on the 778 open connections of the default router.

Usage: python3 replay.py RUNS REFERENCES VERIFIER [--output DIR] [--jobs N]

RUNS has the saved default runs (the `--out` folder of `bench.py`). REFERENCES is a folder for the boards that
`references.csv` names. The script downloads a board that is not there. It stops if the SHA-256 of
a board or of a router session is different. No router run is necessary.
"""
import argparse
from collections import Counter
from concurrent.futures import ProcessPoolExecutor
import csv
import gzip
import hashlib
import io
import json
from pathlib import Path
import shutil
import sys
import urllib.parse
import urllib.request

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
SWEEPS = HERE.parent
sys.path.insert(0, str(ROOT / "tools"))
import bench  # noqa: E402
import designer_replay as dr  # noqa: E402

COLUMNS = ("board edge net cause ends result classes length_mm tracks vias fills surface_pad_vias off_grid_um "
           "min_width_um net_width_um min_via_um net_via_um margin rule copper").split()
CHECKS = ("margin", "rule", "copper")


def digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def read_csv(path):
    with open(path, encoding="utf-8", newline="") as f:
        return list(csv.DictReader(f))


def write_csv(path, columns, rows):
    text = io.StringIO(newline="")
    out = csv.DictWriter(text, columns, lineterminator="\n", restval="", extrasaction="ignore")
    out.writeheader()
    out.writerows(rows)
    data = text.getvalue().encode()
    path.write_bytes(gzip.compress(data, mtime=0) if path.suffix == ".gz" else data)


def reference(row, folder):
    """The designer's board for one row of references.csv, in a format that KiCad 10 writes."""
    if row["source"] == "corpus":
        path = ROOT / row["path"]
    elif row["source"] == "kicad-demos":
        path, = (Path(p) for p in bench.demo_boards() if Path(p).name == Path(row["path"]).name)
    else:
        path = folder / f"{row['board']}.kicad_pcb"
        if not path.exists():
            url = f"https://raw.githubusercontent.com/{row['source']}/{row['commit']}/{urllib.parse.quote(row['path'])}"
            with urllib.request.urlopen(url, timeout=60) as reply:
                path.write_bytes(reply.read())
    if digest(path) != row["sha256"]:
        raise ValueError(f"{path} is not the board that references.csv names")
    if row["board"] != "orangecrab_ext_pll":
        return path
    # This board has the KiCad 5 format. Upgrade a copy.
    new = folder / "orangecrab_ext_pll.k10.kicad_pcb"
    shutil.copyfile(path, new)
    dr.rt.run_hidden(["kicad-cli", "pcb", "upgrade", "--force", str(new)], check=True, capture_output=True)
    return new


def replay(job):
    row, runs, folder, verifier, session = job
    if digest(runs / f"{row['board']}.ses") != session:
        raise ValueError(f"{row['board']}: the session is not the default session of item 94")
    return dr.replay_board(str(runs), row["board"], str(reference(row, folder)), str(verifier))


def table(boards, rows):
    """Counts by board. One connection can have more than one class."""
    out = []
    for name in [*boards, "all"]:
        mine = [r for r in rows if name in (r["board"], "all")]
        classes = Counter(c for r in mine for c in r["classes"])
        found = [r for r in mine if r["result"] == "path"]
        out.append({"board": name, "open": len(mine), "path": len(found), "no path": len(mine) - len(found),
                    **{c: classes[c] for c in dr.CLASSES},
                    "off-grid only": sum(r["classes"] == ["off-grid"] for r in found),
                    "none, no violation": sum(r["classes"] == ["none"] and not any(r["checks"].values())
                                              for r in found),
                    **{f"{k} violation": sum(bool(r["checks"][k]) for r in found) for k in CHECKS}})
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("runs", type=Path)
    ap.add_argument("references", type=Path)
    ap.add_argument("verifier", type=Path)
    ap.add_argument("--output", type=Path, default=HERE)
    ap.add_argument("--jobs", type=int, default=2)
    args = ap.parse_args(argv)
    for folder in (args.references, args.output):
        folder.mkdir(parents=True, exist_ok=True)
    with open(SWEEPS / "2026-12-19_item94-escape-lanes/results.json", encoding="utf-8") as f:
        sessions = {r["board"]: r["ses_sha256"] for r in json.load(f)}
    old = {(r["board"], int(r["edge"])): r for r in read_csv(SWEEPS / "2026-12-19_item127-pad-access/ledger.csv")}
    boards = read_csv(HERE / "references.csv")
    jobs = [(b, args.runs, args.references, args.verifier.resolve(), sessions[b["board"]]) for b in boards]
    with ProcessPoolExecutor(args.jobs) as pool:
        rows = [row for part in pool.map(replay, jobs) for row in part]
    if [(r["board"], r["edge"]) for r in rows] != [(b["board"], e) for b in boards for n, e in old if n == b["board"]]:
        raise ValueError("the open connections are not the connections of item 127")
    lines = []
    for row in rows:
        before = old[row["board"], row["edge"]]
        if dr.rt.plain_net_name(row["net"]) != before["net"]:
            raise ValueError(f"{row['board']} {row['edge']}: net {row['net']} is {before['net']} in item 127")
        checks = row.get("checks", {})
        lines.append({**row, "cause": before["cause"], "classes": "|".join(row["classes"]),
                      **{k: len(checks[k]) for k in CHECKS if checks},
                      **{k: f"{row[k]:.2f}" for k in COLUMNS if isinstance(row.get(k), float)}})
    write_csv(args.output / "ledger.csv", COLUMNS, lines)
    write_csv(args.output / "violations.csv.gz", ["board", "edge", "check", "what", "x_mm", "y_mm"],
              [{"board": r["board"], "edge": r["edge"], "check": k, "what": v["what"],
                "x_mm": round(v["x_mm"], 4), "y_mm": round(v["y_mm"], 4)}
               for r in rows for k in CHECKS for v in r.get("checks", {}).get(k, ())])
    counts = table([b["board"] for b in boards], rows)
    write_csv(args.output / "counts.csv", list(counts[0]), counts)
    print(json.dumps(counts[-1], indent=1))
    return 0


if __name__ == "__main__":
    sys.exit(main())
