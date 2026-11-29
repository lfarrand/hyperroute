# SPDX-License-Identifier: AGPL-3.0-or-later
"""Exercise the cache through the normal route. One worker, one process at a time."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from time import perf_counter

p = argparse.ArgumentParser()
p.add_argument("repo", type=Path)
p.add_argument("capture", type=Path)
p.add_argument("out", type=Path)
p.add_argument("boards", nargs="+")
p.add_argument("--rounds", type=int, default=3)
args = p.parse_args()
sys.path.insert(0, str(args.repo / "tools"))
from ab_bench import session_hash

args.out.mkdir(exist_ok=False)
boards = json.loads((args.capture / "input-manifest.json").read_text(encoding="utf-8-sig"))["boards"]
control = {}
for rnd in range(args.rounds + 1):
    for name in (args.boards if rnd % 2 == 0 else reversed(args.boards)):
        dsn = args.capture / "ab/dsns" / (name + ".dsn")
        meta = boards[name]
        if hashlib.sha256(dsn.read_bytes()).hexdigest() != meta["dsn_sha256"]:
            raise ValueError(f"DSN differs from input manifest: {name}")
        for mode in (["verify"] if rnd == 0 else ["cpu", "gpu"] if rnd % 2 else ["gpu", "cpu"]):
            env = {k: v for k, v in os.environ.items() if not k.startswith("HR_EDGE_")}
            if mode != "cpu":
                env["HR_EDGE_SHADER"] = str(Path("edges.spv").resolve())
            if mode == "verify":
                env["HR_EDGE_VERIFY"] = "1"
            base = args.out / f"{name}-{rnd}-{mode}"
            cmd = [Path("build/hyperroute.exe").resolve(), "--input", dsn, "--output", base.with_suffix(".ses"),
                   "--report", base.with_suffix(".json"), "--threads", "1", "--large-pages", *meta["project_rules"]]
            start = perf_counter()
            run = subprocess.run(cmd, env=env, capture_output=True, text=True, timeout=1800)
            wall = perf_counter() - start
            if run.returncode not in (0, 2):
                raise RuntimeError(run.stderr)
            rep = json.loads(base.with_suffix(".json").read_text())
            row = {k: rep[k] for k in ("expansions", "searches", "connections", "connections_routed")}
            row["session"] = session_hash(base.with_suffix(".ses"))
            if row != control.setdefault(name, row.copy()):
                raise RuntimeError(f"route differs: {name} {rnd} {mode}")
            row.update(board=name, round=rnd, mode=mode, wall_s=wall, dsn_sha256=meta["dsn_sha256"],
                       cpu_edge_queries=rep["work"]["edge_cache_misses"], lookups=rep["work"]["edge_cache_lookups"])
            match = re.search(r"edge prefill (\d+) slots ([\d.e+\-]+) ms", run.stderr)
            row["prefill_ms"] = float(match[2]) if match else None
            if mode == "verify" and match:
                row["certified_queries"] = int(re.search(r"edge certificates verified (\d+)", run.stderr)[1])
            with (args.out / "runs.jsonl").open("a") as f:
                f.write(json.dumps(row) + "\n")
            print(name, rnd, mode, row["cpu_edge_queries"], row.get("certified_queries"), wall, flush=True)
