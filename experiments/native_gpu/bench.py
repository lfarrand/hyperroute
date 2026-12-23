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
sys.path.insert(0, str(repo / "bench/profiles/2026-11-25_item19-gpu"))
from ab_bench import rotate_variants, session_hash
from route_checkpoint import recover


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    p = argparse.ArgumentParser()
    p.add_argument("router", type=Path)
    p.add_argument("inputs", type=Path)
    p.add_argument("out", type=Path)
    p.add_argument("engine", choices=["hip", "metal", "cuda", "level-zero"])
    p.add_argument("boards", nargs="+")
    p.add_argument("--resume", action="store_true", help="verify saved sessions and continue an incomplete screen")
    p.add_argument("--save-stderr", action="store_true", help="retain per-trial device diagnostics after timing")
    group = p.add_mutually_exclusive_group()
    group.add_argument("--compare-deferred", action="store_true", help="rotate CPU, eager GPU and deferred GPU")
    group.add_argument("--compare-hip-memory", action="store_true", help="rotate CPU, staged HIP and mapped HIP")
    group.add_argument("--compare-router", type=Path, help="rotate CPU and GPU routes for two host executables sharing a native module")
    args = p.parse_args()
    modes = ["cpu", args.engine]
    if args.compare_hip_memory:
        if args.engine != "hip":
            p.error("--compare-hip-memory requires the hip engine")
        modes.append("hip-mapped")
    if args.compare_deferred:
        modes.append(args.engine + "-deferred")
    manifest = json.loads((args.inputs / "input-manifest.json").read_text(encoding="utf-8-sig"))["boards"]
    if len(set(args.boards)) != len(args.boards) or any(name not in manifest for name in args.boards):
        p.error("repeated or unknown board")
    ext = ".dll" if os.name == "nt" else ".so"
    module = args.router.parent / ("hr_gpu_" + args.engine + ext)
    settings = dict(router=digest(args.router), module=digest(module), engine=args.engine,
                    boards={b: manifest[b] for b in args.boards})
    if args.save_stderr:
        settings["save_stderr"] = True
    if args.compare_router:
        if digest(args.compare_router.with_name(module.name)) != settings["module"]:
            p.error("--compare-router requires identical GPU modules")
        settings["candidate_router"] = digest(args.compare_router)
        modes.extend(["candidate-cpu", "candidate-" + args.engine])
    if args.compare_hip_memory or args.compare_deferred or args.compare_router:
        settings["modes"] = modes
    config = args.out / "settings.json"
    if config.exists():
        saved = json.loads(config.read_text())
        if saved != settings or list(saved["boards"]) != args.boards:
            raise ValueError("saved executable, module or input settings differ")
    elif args.out.is_dir() and any(args.out.iterdir()):
        raise ValueError("existing results have no settings file")
    gold, completed = recover(args.out, manifest, "session", session_hash, args.resume)
    if args.save_stderr and completed:
        for line in (args.out / "runs.jsonl").read_bytes().splitlines():
            row = json.loads(line)
            diagnostic = args.out / f"{row['board']}-{row['round']}-{row['mode']}.stderr"
            if not diagnostic.is_file() or digest(diagnostic) != row["stderr_sha256"]:
                raise ValueError(f"saved device diagnostic differs: {diagnostic}")
    config.write_text(json.dumps(settings, indent=2) + "\n")
    for rnd in range(1, 4):
        for name in (args.boards if rnd % 2 else reversed(args.boards)):
            meta = manifest[name]
            dsn = args.inputs / "ab/dsns" / (name + ".dsn")
            if digest(dsn) != meta["dsn_sha256"]:
                raise ValueError(f"DSN changed for {name}")
            for mode in rotate_variants(modes, rnd + args.boards.index(name)):
                if (name, rnd, mode) in completed:
                    continue
                stem = args.out / f"{name}-{rnd}-{mode}"
                ses, report = stem.with_suffix(".ses"), stem.with_suffix(".json")
                # An interrupted child can leave files for a trial that never committed a row.
                for path in (ses, report):
                    path.unlink(missing_ok=True)
                candidate = mode.startswith("candidate-")
                router = args.compare_router if candidate else args.router
                cmd = [router.resolve(), "--input", dsn, "--output", ses, "--report", report,
                       "--threads", "1", "--large-pages", *meta["project_rules"]]
                env = {k: v for k, v in os.environ.items() if not k.startswith("HR_GPU_")}
                engine = "cpu" if mode in ("cpu", "candidate-cpu") else args.engine
                env["HR_GPU_ENGINE"] = engine
                # Without a name, the module selects the variant by calibration.
                variant = None
                if args.compare_hip_memory and engine == "hip":
                    variant = env["HR_GPU_VARIANT"] = "hip-mapped" if mode == "hip-mapped" else "hip-staged"
                deferred = mode.endswith("-deferred")
                if deferred:
                    env["HR_GPU_DEFER_INIT"] = "1"
                start = perf_counter()
                proc = subprocess.run(cmd, capture_output=True, text=True, env=env, timeout=3600)
                wall = perf_counter() - start
                if args.save_stderr:
                    stem.with_suffix(".stderr").write_text(proc.stderr, encoding="utf-8")
                if proc.returncode not in (0, 2):
                    raise RuntimeError(proc.stderr)
                stats = json.loads(report.read_text())
                metrics = {k: stats[k] for k in ["connections", "connections_routed", "expansions", "searches"]}
                metrics["session"] = session_hash(ses)
                if metrics != gold.setdefault(name, metrics):
                    raise ValueError(f"route or work changed for {name}/{mode}")
                matched = re.search(r"native GPU prices (\d+) batches, (\d+) consumed", proc.stderr)
                opened = f"HyperRoute GPU {engine} on " in proc.stderr
                if ("native GPU activation deferred to 10000000 fine expansions" in proc.stderr) != deferred:
                    raise ValueError(f"unexpected activation policy for {name}/{mode}")
                if not matched or (engine != "cpu" and not deferred and not opened):
                    raise ValueError(f"missing native engine evidence for {name}/{mode}")
                if variant and f" (variant {variant})" not in proc.stderr:
                    raise ValueError(f"unexpected variant for {name}/{mode}")
                batches, consumed = map(int, matched.groups())
                if not opened and (batches or consumed):
                    raise ValueError(f"GPU work without an open engine for {name}/{mode}")
                row = dict(board=name, round=rnd, mode=mode, wall_s=wall, batches=batches, consumed=consumed,
                           dsn_sha256=meta["dsn_sha256"], large_pages=stats["large_pages"]["status"], **metrics)
                if args.compare_deferred or args.compare_router:
                    row["device_opened"] = opened
                if args.save_stderr:
                    row["stderr_sha256"] = digest(stem.with_suffix(".stderr"))
                with (args.out / "runs.jsonl").open("a") as log:
                    print(json.dumps(row), file=log)
                print(name, rnd, mode, round(wall, 3), consumed, flush=True)


if __name__ == "__main__":
    main()
