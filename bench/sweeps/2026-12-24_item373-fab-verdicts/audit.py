# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Audit the 29 boards with two programs, with and without --fab-profile, and write results.json.

Usage: python3 audit.py BASE_PROGRAM NEW_PROGRAM KICAD_DEMOS WORK_FOLDER
"""
import collections
import concurrent.futures as cf
import json
import subprocess
import sys
from pathlib import Path

here = Path(__file__).resolve().parent
programs = {"before": sys.argv[1], "after": sys.argv[2]}
demos, work = Path(sys.argv[3]), Path(sys.argv[4])
NAMES = ["ecc83-pp", "interf_u", "pic_programmer", "StickHub", "multichannel_mixer-unrouted", "complex_hierarchy",
         "kit-dev-coldfire-xilinx_5213", "video"]
boards = [next(demos.rglob(n + ".kicad_pcb")) for n in NAMES] + sorted((here.parents[1] / "corpus/krt").glob("*.kicad_pcb"))


def audit(exe, board, out, args):
    out.parent.mkdir(parents=True, exist_ok=True)
    r = subprocess.run([exe, "--pcb-in", board, "--audit-board", "--audit-json", out, *args], capture_output=True, text=True)
    j = json.loads(out.read_text())
    fab = j["fab_profile"]
    return {"verdict": j["verdict"]["verdict"], "exit_code": r.returncode, "profile": fab["profile"]["id"],
            "findings": [{k: f[k] for k in ("code", "layer", "subject", "other", "measured_um", "limit_um")}
                         for f in fab["hard_limit_findings"]]}


def run(board):
    row = {"board": board.stem}
    for when, exe in programs.items():
        folder = work / when / board.stem
        row[when] = {"without": audit(exe, board, folder / "without.json", [])}
        row["profile"] = row[when]["without"]["profile"]
        row[when]["with"] = audit(exe, board, folder / "with.json", ["--fab-profile", row["profile"]])
    return row


assert len(boards) == 29
with cf.ThreadPoolExecutor(3) as pool:
    rows = list(pool.map(run, boards))
(here / "results.json").write_text(json.dumps(rows, indent=1) + "\n")
print("| Board | Profile | Without the option | With it, before | With it, after | Findings before / after | Findings after |")
print("|---|---|---|---|---|---:|---|")
for r in rows:
    b, a = r["before"], r["after"]
    show = lambda x: f"{x['verdict']} ({x['exit_code']})"
    assert show(b["without"]) == show(a["without"]), r["board"]
    codes = collections.Counter(f["code"] for f in a["with"]["findings"])
    after = show(a["with"])
    if show(b["with"]) != after:
        after = f"**{after}**"
    print(f"| `{r['board']}` | `{r['profile']}` | {show(a['without'])} | {show(b['with'])} | {after} | "
          f"{len(b['with']['findings'])} / {len(a['with']['findings'])} | {', '.join(f'`{c}`: {n}' for c, n in sorted(codes.items())) or 'none'} |")
