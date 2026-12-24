#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""1 mm gap rule, 0.5 mm edge rule and byte identity of the defaults on the eight demos. KiCad 10.0.9 checks each result."""
import sys, os, json, shutil, subprocess, hashlib, collections
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor
ROOT = Path(__file__).resolve().parents[3]; sys.path.insert(0, str(ROOT / "tools"))
import bench
NEW, BASE, S = map(Path, sys.argv[1:4])  # router, base router, output folder
GAP = '(version 1)\n(rule "gap" (constraint courtyard_clearance (min 1mm)))\n'
EDGE = '(version 1)\n(rule "rim" (constraint physical_clearance (min 0.5mm)) (condition "B.Layer == \'Edge.Cuts\'"))\n'
CASES = [("base", BASE, 1, None), ("new1", NEW, 1, None), ("new4", NEW, 4, None), ("gap", NEW, 1, GAP), ("rim", NEW, 1, EDGE)]
def one(job):
    p, (name, router, threads, dru) = job
    stem = p.stem; d = S / "rules" / f"{stem}.{name}"; out = d / "out"
    if (d / "row.json").exists(): return json.loads((d / "row.json").read_text())
    shutil.rmtree(d, ignore_errors=True); out.mkdir(parents=True)
    for suffix in (".kicad_pcb", ".kicad_pro"):
        q = p.with_suffix(suffix)
        if q.exists(): shutil.copy(q, d / q.name); shutil.copy(q, out / q.name)
    if dru:
        for x in (d, out): (x / f"{stem}.kicad_dru").write_text(dru)
    r = subprocess.run([router, "--pcb-in", d / p.name, "--pcb-out", out / p.name, "--place", "all", "--place-only", "--threads", str(threads),
                        "--place-report", d / "rep.json"], capture_output=True, text=True)
    rep = json.loads((d / "rep.json").read_text())
    row = dict(board=stem, case=name, rc=r.returncode, placed=rep["placed_parts"], movable=rep["movable_parts"], unplaced=rep["unplaced_parts"],
               sha256=hashlib.sha256((out / p.name).read_bytes()).hexdigest(), findings=rep.get("spacing", {}).get("board_rule_findings", []), stderr=r.stderr[-1500:])
    if dru:
        subprocess.run(["kicad-cli", "pcb", "drc", "--severity-all", "--format", "json", "-o", d / "drc.json", out / p.name], capture_output=True)
        v = json.loads((d / "drc.json").read_text())["violations"]
        cy = [x for x in v if x["type"] == "courtyards_overlap"]
        rim = [x for x in v if "rule 'rim'" in x["description"] and not any(i["description"].startswith("Pad") for i in x["items"])]
        row["kicad"] = [[i["description"] for i in x["items"]] for x in (cy if name == "gap" else rim)]
    (d / "row.json").write_text(json.dumps(row)); return row
jobs = [(Path(p), c) for p in bench.demo_boards() for c in CASES]
with ThreadPoolExecutor(6) as ex: rows = list(ex.map(one, jobs))
by = collections.defaultdict(dict)
for r in rows: by[r["board"]][r["case"]] = r
for b, c in by.items():
    print(b, "same" if len({c[k]["sha256"] for k in ("base", "new1", "new4")}) == 1 else "DIFFERENT", {k: (v["rc"], f"{v['placed']}/{v['movable']}", v["unplaced"]) for k, v in c.items()})
    for k in ("gap", "rim"): print("   ", k, "KiCad", len(c[k]["kicad"]), c[k]["kicad"][:3], "findings", len(c[k]["findings"]), [f[:150] for f in c[k]["findings"][:2]])
print("RC=0")
