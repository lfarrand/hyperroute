# SPDX-License-Identifier: AGPL-3.0-or-later
"""Time the native GPU router against the CPU path in the same executable."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from time import perf_counter

repo = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(repo / "tools"))
from ab_bench import rotate_variants, session_hash


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    p = argparse.ArgumentParser()
    p.add_argument("router", type=Path)
    p.add_argument("inputs", type=Path)
    p.add_argument("out", type=Path)
    p.add_argument("engine", choices=["hip", "metal", "cuda", "level-zero"])
    p.add_argument("boards", nargs="+")
    args = p.parse_args()
    args.out.mkdir()
    manifest = json.loads((args.inputs / "input-manifest.json").read_text(encoding="utf-8-sig"))["boards"]
    if len(set(args.boards)) != len(args.boards) or any(name not in manifest for name in args.boards):
        p.error("repeated or unknown board")
    ext = ".dll" if os.name == "nt" else ".so"
    module = args.router.parent / ("hr_gpu_" + args.engine + ext)
    settings = dict(router=digest(args.router), module=digest(module), engine=args.engine,
                    boards={b: manifest[b] for b in args.boards})
    (args.out / "settings.json").write_text(json.dumps(settings, indent=2) + "\n")
    gold = {}
    for rnd in range(1, 4):
        for name in (args.boards if rnd % 2 else reversed(args.boards)):
            meta = manifest[name]
            dsn = args.inputs / "ab/dsns" / (name + ".dsn")
            if digest(dsn) != meta["dsn_sha256"]:
                raise ValueError(f"DSN changed for {name}")
            for mode in rotate_variants(["cpu", args.engine], rnd + args.boards.index(name)):
                stem = args.out / f"{name}-{rnd}-{mode}"
                ses, report = stem.with_suffix(".ses"), stem.with_suffix(".json")
                cmd = [args.router.resolve(), "--input", dsn, "--output", ses, "--report", report,
                       "--threads", "1", "--large-pages", *meta["project_rules"]]
                env = {k: v for k, v in os.environ.items() if not k.startswith("HR_GPU_")}
                env["HR_GPU_ENGINE"] = mode
                start = perf_counter()
                proc = subprocess.run(cmd, capture_output=True, text=True, env=env, timeout=3600)
                wall = perf_counter() - start
                if proc.returncode not in (0, 2):
                    raise RuntimeError(proc.stderr)
                stats = json.loads(report.read_text())
                metrics = {k: stats[k] for k in ["connections", "connections_routed", "expansions", "searches"]}
                metrics["session"] = session_hash(ses)
                if metrics != gold.setdefault(name, metrics):
                    raise ValueError(f"route or work changed for {name}/{mode}")
                matched = re.search(r"native GPU prices (\d+) batches, (\d+) consumed", proc.stderr)
                if not matched or (mode != "cpu" and f"HyperRoute GPU {mode} on " not in proc.stderr):
                    raise ValueError(f"missing native engine evidence for {name}/{mode}")
                batches, consumed = map(int, matched.groups())
                row = dict(board=name, round=rnd, mode=mode, wall_s=wall, batches=batches, consumed=consumed,
                           dsn_sha256=meta["dsn_sha256"], large_pages=stats["large_pages"]["status"], **metrics)
                with (args.out / "runs.jsonl").open("a") as log:
                    print(json.dumps(row), file=log)
                print(name, rnd, mode, round(wall, 3), consumed, flush=True)


if __name__ == "__main__":
    main()
