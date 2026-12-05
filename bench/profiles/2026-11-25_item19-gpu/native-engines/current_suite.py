# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check one native engine against the current 29-board scalar references without timing."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys

here = Path(__file__).resolve().parent
sys.path.insert(0, str(here.parents[3] / "tools"))
sys.path.insert(0, str(here.parent))
from ab_bench import session_hash
from route_checkpoint import recover


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("router", type=Path)
    parser.add_argument("engine", choices=("metal", "hip", "cuda", "level-zero"))
    parser.add_argument("inputs", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument("--deferred", action="store_true")
    parser.add_argument("--boards", nargs="+", help="subset of the current suite, in iteration order")
    parser.add_argument("--resume", action="store_true")
    args = parser.parse_args()
    ref_dir = here.parent / "neighbour-packets"
    records = ref_dir / "current-verify.jsonl"
    references = [json.loads(s) for s in records.read_text().splitlines()]
    scalar = {r["board"]: r for r in references if r["mode"] == "trace-cpu" and r["round"] == 0}
    rules = json.loads((ref_dir / "current-verify-settings.json").read_text())["rules"]
    manifest = json.loads((args.inputs / "input-manifest.json").read_text(encoding="utf-8-sig"))["boards"]
    boards = args.boards or list(manifest)
    if len(boards) != len(set(boards)) or not set(boards) <= scalar.keys() & manifest.keys() & rules.keys():
        parser.error("repeated board or missing reference")
    exe = args.router.resolve()
    module = exe.with_name("hr_gpu_" + args.engine + (".dll" if os.name == "nt" else ".so"))
    mode = args.engine + ("-deferred" if args.deferred else "")
    settings = dict(router=digest(exe), module=digest(module), mode=mode, boards=boards,
                    reference=digest(records), inputs=digest(args.inputs / "input-manifest.json"))
    config_file = args.out / "settings.json"
    if config_file.exists():
        if json.loads(config_file.read_text()) != settings:
            raise ValueError("saved executable, module, reference, boards or inputs changed")
    elif args.out.is_dir() and any(args.out.iterdir()):
        raise ValueError("nonempty suite without settings")
    gold, completed = recover(args.out, manifest, "session", session_hash, args.resume)
    config_file.write_text(json.dumps(settings, indent=2) + "\n")
    keys = ("connections", "connections_routed", "searches", "expansions", "session")
    env = {k: v for k, v in os.environ.items() if not k.startswith("HR_GPU_")}
    env.update(HR_GPU_ENGINE=args.engine, HR_GPU_VERIFY="1")
    if args.deferred:
        env["HR_GPU_DEFER_INIT"] = "1"
    for board in boards:
        ref, meta = scalar[board], manifest[board]
        dsn = args.inputs / "ab/dsns" / (board + ".dsn")
        if digest(dsn) != ref["dsn_sha256"] or meta["dsn_sha256"] != ref["dsn_sha256"] or meta["project_rules"] != rules[board]:
            raise ValueError(f"{board}: input or rules differ from scalar")
        expected = {k: ref[k] for k in keys}
        if (board, 0, mode) in completed:
            if gold[board] != expected:
                raise ValueError(f"{board}: saved route differs from scalar")
            continue
        stem = args.out / f"{board}-0-{mode}"
        report, ses = stem.with_suffix(".json"), stem.with_suffix(".ses")
        for path in (report, ses):
            path.unlink(missing_ok=True)
        cmd = [exe, "--input", dsn, "--output", ses, "--report", report, "--threads", "1",
               "--large-pages", *meta["project_rules"]]
        with stem.with_suffix(".log").open("w") as log:
            proc = subprocess.run(cmd, env=env, stdout=log, stderr=log, timeout=3600)
        if proc.returncode not in (0, 2):
            raise RuntimeError(f"{stem}: router exit {proc.returncode}")
        stats = json.loads(report.read_text())
        metrics = {k: stats[k] for k in keys[:-1]}
        metrics["session"] = session_hash(ses)
        if metrics != expected:
            raise ValueError(f"{board}: route or work differs from scalar")
        log = stem.with_suffix(".log").read_text()
        opened = f"HyperRoute GPU {args.engine} on " in log
        matched = re.search(r"native GPU prices (\d+) batches, (\d+) consumed", log)
        if not matched or ("native GPU activation deferred" in log) != args.deferred:
            raise ValueError(f"{board}: missing native activation evidence")
        batches, consumed = map(int, matched.groups())
        if not opened and (not args.deferred or batches or consumed):
            raise ValueError(f"{board}: unexpected device fallback")
        row = dict(board=board, mode=mode, round=0, device_opened=opened, batches=batches, consumed=consumed,
                   dsn_sha256=meta["dsn_sha256"], large_pages=stats["large_pages"]["status"], **metrics)
        with (args.out / "runs.jsonl").open("a") as journal:
            print(json.dumps(row), file=journal)
        print(board, opened, consumed, flush=True)


if __name__ == "__main__":
    main()
