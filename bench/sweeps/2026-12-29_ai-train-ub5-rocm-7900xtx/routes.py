"""New DSNs only. Freeze geometry before dispatch and join Item 626 outcomes by net."""
from concurrent.futures import ThreadPoolExecutor
import json
import os
import random
import re
import subprocess
import sys

import ai_route_trace as trace
from bases import ROOT, sha

FOLDER = ROOT / "routes"
SIZES = dict(train=[4, 6, 8, 10, 12, 14], valid=[7, 11], test=[5, 9, 13])


def design(n, seed):
    rng = random.Random(seed * 101 + n)
    pitch = rng.choice([850, 1000, 1200])
    h = 3000 + (n-1) * pitch
    right = list(range(n))
    if seed % 4:
        rng.shuffle(right)
    start = rng.randint(0, n-2)
    gap = h if seed % 3 == 0 else rng.randrange(1000, min(7500, h), 250)
    lo = min(h - gap, start * pitch)
    hi = lo + gap
    pos = [(1500 + i*pitch, 1500 + j*pitch) for i, j in enumerate(right)]
    blocks = ""
    for layer in ["F.Cu", "B.Cu"]:
        for a, b in [(0, lo), (hi, h)]:
            if b > a:
                blocks += f'(keepout "" (polygon {layer} 0 8500 {a} 9500 {a} 9500 {b} 8500 {b}))\n'
    places = "".join(f"(component P (place A{i} 1800 {a} front 0))"
                     f"(component P (place B{i} 16200 {b} front 0))" for i, (a, b) in enumerate(pos))
    nets = "".join(f"(net N{i} (pins A{i}-1 B{i}-1))" for i in range(n))
    dsn = f"""(pcb original.dsn (resolution um 10) (unit um)
    (structure (layer F.Cu (type signal)) (layer B.Cu (type signal))
      (boundary (path pcb 0 0 0 18000 0 18000 {h} 0 {h} 0 0))
      (via "Via[0-1]_600:300_um") (rule (width 250) (clearance 200)) {blocks})
    (placement {places}) (library (image P (pin Pad 1 0 0))
      (padstack Pad (shape (circle F.Cu 550)) (attach off))
      (padstack "Via[0-1]_600:300_um" (shape (circle F.Cu 600)) (shape (circle B.Cu 600)) (attach off)))
    (network {nets}) (wiring))"""
    return dict(pins=pos, height=h, gap=[lo, hi]), dsn


def run(job):
    part, n, seed = job
    geometry, dsn = design(n, seed)
    folder = FOLDER / part / trace.digest(dsn.encode())
    folder.mkdir(exist_ok=True, parents=True)
    (folder / "board.dsn").write_text(dsn)
    (folder / "placement.json").write_bytes(trace.encode(geometry))
    proc = subprocess.run([os.environ["KR_ROUTER"], "--input", "board.dsn", "--output", "board.ses",
                           "--threads", "1", "--grid-um", "200", "--max-iterations", "4",
                           "--profile-nets", "--report", "report.json", "--conflict-replay", "conflicts.json"],
                          cwd=folder, capture_output=True, timeout=60)
    if not (folder / "report.json").exists():
        raise RuntimeError(proc.stderr.decode())
    report, conflicts = [trace.read((folder / f).read_bytes()) for f in ("report.json", "conflicts.json")]
    t = report["route_trace"]
    assert t["board_sha256"] == folder.name and t["session_sha256"] == sha(folder / "board.ses")
    assert report["connections"] == n and not report["verifier_violations"] and not report["stopped_early"]
    rules = trace.digest(f"{t['options_sha256']}:{t['fingerprint']}".encode())
    frames, mapping = trace.graph(conflicts, dict(t, rules_sha256=rules))
    phases = {int(m[1]): p for p in report["phases"]
              if (m := re.fullmatch(r"negotiate ([1-9][0-9]*)", p["phase"]))}
    decisions = list(trace.decisions(t, phases, frames, mapping))
    first = {f["net"]: label["conflict_count"] for f, label in decisions if f["pass_number"] == 1}
    assert set(first) == set(range(n))
    if any(v is None for v in first.values()):
        return None
    return dict(sha256=folder.name, part=part, geometry=geometry, conflicts=[first[i] for i in range(n)],
                routed=report["connections_routed"], budget=[t["max_expansions"], t["pass_budget"]])


if __name__ == "__main__":
    jobs = [(part, n, seed) for part, sizes in SIZES.items() for n in sizes
            for seed in range(int(sys.argv[1]))]
    unique = {trace.digest(design(n, seed)[1].encode()): (p, n, seed) for p, n, seed in jobs}
    from pathlib import Path
    import ai_model_qualify as gate
    gate.ROOT = Path(__file__).resolve().parents[3]
    reserved, _ = gate._exclusions()
    assert reserved.isdisjoint(unique)
    with ThreadPoolExecutor(max_workers=4) as pool:
        rows = list(pool.map(run, unique.values()))
    path = FOLDER / "dataset.json"
    path.write_bytes(trace.encode([r for r in rows if r]))
    print(len(unique), "unique layouts", rows.count(None), "masked", sha(path))
