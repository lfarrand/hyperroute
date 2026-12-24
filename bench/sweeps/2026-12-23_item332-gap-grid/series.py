#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Gap and grid series of plan item 332, with the functions of the item 178 runner."""
import argparse, json, os, stat, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
ap = argparse.ArgumentParser()
ap.add_argument("phase", choices=["place", "route"])
ap.add_argument("--root", required=True)
ap.add_argument("--router", required=True)
ap.add_argument("--out", required=True)
ap.add_argument("--trials", default="all,synthetic_missing,native_missing")
ap.add_argument("--settings", default="")
ap.add_argument("--boards", default="")
ap.add_argument("--seeds", default="1,2,3")
ap.add_argument("--workers", type=int, default=6)
a = ap.parse_args()
sys.path.insert(0, a.root + "/tools")
import bench, demo_placement_score as dps
out = Path(a.out); out.mkdir(parents=True, exist_ok=True)
SETTINGS = [tuple(map(int, s.split("x"))) for s in a.settings.split(",")] if a.settings else \
    [(g, r) for g in (250, 100, 0) for r in (250, 100, 50)]
labels = dps.load_demo_labels()
def router_for(gap, grid):
    # The runner has no arguments for the placer. The script adds them.
    p = out / f"router_{gap}_{grid}.sh"
    p.write_text(f'#!/bin/bash\nexec "{a.router}" "$@" --place-gap-um {gap} --place-grid-um {grid}\n')
    p.chmod(0o755)
    return str(p)
routers = {s: router_for(*s) for s in SETTINGS}
jobs = []
for bp in bench.demo_boards():
    stem = Path(bp).stem
    if a.boards and stem not in a.boards.split(","): continue
    text = Path(bp).read_text(encoding="utf-8")
    trials = [t for t in a.trials.split(",") if t != "native_missing" or dps.classify_native_off_board_refs(text)]
    for trial in trials:
        prep, _, meta = dps.prepare_withheld_trial_board(text, trial_mode=trial, fraction_step=10)
        for s in SETTINGS:
            for seed in map(int, a.seeds.split(",")):
                jobs.append((stem, bp, text, trial, prep, meta, s, seed))
def key(j): return f"{j[0]}|{j[3]}|{j[6][0]}x{j[6][1]}|s{j[7]}"
def board_file(k): return out / "boards" / (k.replace("|", "__") + ".kicad_pcb")
def store(name, k, row):
    p = out / name / (k.replace("|", "__") + ".json"); p.parent.mkdir(exist_ok=True)
    p.write_text(json.dumps(row, sort_keys=True)); return row
def place(j):
    k = key(j); p = out / "place" / (k.replace("|", "__") + ".json")
    if p.exists(): return
    stem, bp, text, trial, prep, meta, s, seed = j
    c, placed = dps.place_and_check_candidate(candidate_id=k, source_pcb_text=text, prepared_pcb_text=prep, prep_meta=meta,
        source_board_path=bp, router=routers[s], placer_mode="all" if trial == "all" else "missing", weights="inferred",
        seed=seed, label_entry=labels.get(stem, {}), place_timeout=900)
    board_file(k).parent.mkdir(exist_ok=True); board_file(k).write_text(placed or "", encoding="utf-8", newline="\n")
    sm = c["placer_summary"]
    store("place", k, dict(board=stem, trial=trial, gap=s[0], grid=s[1], seed=seed, legal=c["checks"]["all_legal"],
        placed=sm["placed_parts"], movable=sm["movable_parts"], unplaced=sm["unplaced_parts"], hpwl_mm=sm["final_weighted_hpwl_mm"],
        objective=sm["final_objective"], sha256=c["placed_pcb_sha256"], error=sm["error"],
        decoupling=c["decoupling"], power_loop=c["power_loop"]))
def route(j):
    k = key(j); p = out / "route" / (k.replace("|", "__") + ".json")
    if p.exists(): return
    r = dps.route_candidate_identical_rules(board_file(k).read_text(encoding="utf-8"), board_name=j[0], source_board_path=j[1],
        router=a.router, router_args=("--threads", "1"), route_timeout=1800)
    store("route", k, dict(board=j[0], trial=j[3], gap=j[6][0], grid=j[6][1], seed=j[7], **r))
t0 = time.time()
with ThreadPoolExecutor(a.workers) as pool:
    futs = [pool.submit(place if a.phase == "place" else route, j) for j in jobs]
    bad = 0
    for i, f in enumerate(futs):
        e = f.exception()
        if e: bad += 1; print(key(jobs[i]), repr(e)[:300], flush=True)
        if (i + 1) % 50 == 0: print(i + 1, len(jobs), int(time.time() - t0), flush=True)
print(f"DONE jobs={len(jobs)} bad={bad}"); sys.exit(1 if bad else 0)
