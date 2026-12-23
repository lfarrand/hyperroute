# SPDX-License-Identifier: AGPL-3.0-or-later
"""Make the tables of README.md from ab.json (tools/ab_bench.py) and post.json (post.py)."""
import json
from pathlib import Path

here = Path(__file__).resolve().parent
ab = json.loads((here / "ab.json").read_text())
post = json.loads((here / "post.json").read_text())
extra = {(r["board"], r["arm"]): r for r in post}


def cell(st):
    return f"{st['wall_median']:.3f} [{st['wall_min']:.3f}..{st['wall_max']:.3f}]"


def overlap(a, b):
    return a["wall_min"] <= b["wall_max"] and b["wall_min"] <= a["wall_max"]


print("| Board | CPU, s | Metal, s | CPU spread | Metal spread | Ranges | Same route | Batches | Prices used |")
print("|---|---:|---:|---:|---:|---|---|---:|---:|")
total = {"cpu": 0.0, "metal": 0.0}
counts = {"overlap": 0, "metal lower": 0, "metal higher": 0}
for name, board in ab["boards"].items():
    cpu, metal = board["variants"]["cpu"], board["variants"]["metal"]
    same = (cpu["session_sha256"] == metal["session_sha256"] and cpu["expansions"] == metal["expansions"]
            and cpu["self_consistent"] and metal["self_consistent"])
    if overlap(cpu, metal):
        verdict = "overlap"
    else:
        verdict = "metal lower" if metal["wall_max"] < cpu["wall_min"] else "metal higher"
    counts[verdict] += 1
    for key, st in (("cpu", cpu), ("metal", metal)):
        total[key] += st["wall_median"]
    row = extra[(name, "metal-verify")]
    print(f"| {name} | {cell(cpu)} | {cell(metal)} | {cpu['wall_spread']:.1%} | {metal['wall_spread']:.1%} | "
          f"{verdict} | {'yes' if same else 'NO'} | {row.get('batches', 0):,} | {row.get('consumed', 0):,} |")
print()
print("Sum of the medians:", {k: round(v, 3) for k, v in total.items()})
print("Ranges:", counts)
print("Timing block valid:", ab["timing"].get("valid"), "| failures:", ab["failures"], "| differences:", ab["differences"])
ref = {name: board["variants"]["cpu"] for name, board in ab["boards"].items()}
for arm in ("default", "metal-verify"):
    rows = [r for r in post if r["arm"] == arm]
    bad = [r["board"] for r in rows if r.get("session_sha256") != ref[r["board"]]["session_sha256"]
           or r.get("expansions") != ref[r["board"]]["expansions"]]
    print(arm, "boards:", len(rows), "| different from the CPU arm:", bad,
          "| prices used:", sum(r.get("consumed", 0) for r in rows),
          "| boards with prices used:", sum(1 for r in rows if r.get("consumed", 0)))
