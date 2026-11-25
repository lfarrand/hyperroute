# SPDX-License-Identifier: AGPL-3.0-or-later
"""Compare complete CPU and asynchronous packet routes, including process start and all transfers."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from time import perf_counter

parser = argparse.ArgumentParser()
parser.add_argument("repo", type=Path)
parser.add_argument("capture", type=Path)
parser.add_argument("out", type=Path)
parser.add_argument("boards", nargs="+")
parser.add_argument("--backend", choices=["async","cells-async"], default="cells-async")
parser.add_argument("--interval", type=int, default=4096)
parser.add_argument("--resume", action="store_true")
parser.add_argument("--verify-only", action="store_true", help="compare ordered traces without timing either process")
parser.add_argument("--router", type=Path, default=Path("build/hyperroute.exe"))
parser.add_argument("--shader", type=Path, default=Path("costs.spv"))
args = parser.parse_args()
sys.path.insert(0, str(args.repo / "tools"))
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from ab_bench import rotate_variants, session_hash
from route_checkpoint import recover

def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

manifest = json.loads((args.capture / "input-manifest.json").read_text(encoding="utf-8-sig"))["boards"]
boards = list(manifest) if args.boards == ["all"] else args.boards
if len(boards) != len(set(boards)) or not set(boards) <= manifest.keys() or args.interval < 512:
    parser.error("unknown or repeated board, or interval below 512")
exe = args.router.resolve()
shader = args.shader.resolve()
config = dict(boards=boards, backend=args.backend, interval=args.interval, executable=digest(exe), shader=digest(shader),
              rules={b: manifest[b]["project_rules"] for b in boards})
if args.verify_only:
    config["verify_only"] = True
settings = args.out / "settings.json"
if settings.exists() and config != json.loads(settings.read_text()):
    raise ValueError("saved settings differ")
if args.out.exists() and not settings.exists() and any(args.out.iterdir()):
    raise ValueError("existing results have no settings file")
expected, completed = recover(args.out, manifest, "session", session_hash, args.resume)
settings.write_text(json.dumps(config, indent=2) + "\n")
log = args.out / "runs.jsonl"
traces = {}
for row in (map(json.loads, log.read_text().splitlines()) if log.exists() else []):
    if row["round"] == 0 and traces.setdefault(row["board"], row["trace"]) != row["trace"]:
        raise ValueError("saved expansion traces differ")
for rnd in range(1 if args.verify_only else 4):
    for board in (boards if rnd % 2 == 0 else reversed(boards)):
        meta = manifest[board]
        dsn = args.capture / "ab/dsns" / (board + ".dsn")
        if digest(dsn) != meta["dsn_sha256"]:
            raise ValueError(f"changed DSN for {board}")
        modes = ("trace-cpu", "verify-"+args.backend) if rnd == 0 else rotate_variants(["scalar",args.backend],rnd + boards.index(board))
        for mode in modes:
            if (board, rnd, mode) in completed:
                continue
            stem = args.out / f"{board}-{rnd}-{mode}"
            ses, report = stem.with_suffix(".ses"), stem.with_suffix(".json")
            for path in (ses, report):
                path.unlink(missing_ok=True)
            env = {k:v for k,v in os.environ.items() if not k.startswith("HR_PACKET_")}
            gpu = mode in ("verify-"+args.backend, args.backend)
            if gpu:
                env.update(HR_PACKET_MODE=args.backend, HR_PACKET_SHADER=str(shader), HR_PACKET_INTERVAL=str(args.interval))
            if rnd == 0:
                env["HR_PACKET_TRACE"] = "1"
            if mode.startswith("verify-"):
                env["HR_PACKET_VERIFY"] = "1"
            cmd = [exe, "--input", dsn, "--output", ses, "--report", report, "--threads", "1", "--large-pages",
                   *meta["project_rules"]]
            start = None if args.verify_only else perf_counter()
            run = subprocess.run(cmd, env=env, capture_output=True, text=True, timeout=3600)
            wall = None if start is None else perf_counter() - start
            if run.returncode not in (0,2):
                raise RuntimeError(f"{stem}: {run.stderr}")
            data = json.loads(report.read_text())
            metrics = {k:data[k] for k in ("connections","connections_routed","expansions","searches")}
            metrics["session"] = session_hash(ses)
            if metrics != expected.setdefault(board, metrics):
                raise ValueError(f"route or work differs for {stem}")
            row = dict(metrics, board=board, round=rnd, mode=mode, dsn_sha256=meta["dsn_sha256"],
                       large_pages=data["large_pages"]["status"])
            if wall is not None:
                row["wall_s"] = wall
            if rnd == 0:
                match = re.search(r"packet trace (\d+) (\d+) (\d+)", run.stderr)
                if not match:
                    raise ValueError(f"missing trace for {stem}")
                row["trace"] = list(map(int, match.groups()))
                if row["trace"] != traces.setdefault(board, row["trace"]):
                    raise ValueError(f"expansion trace differs for {stem}")
            if gpu:
                match = re.search(r"neighbour packets (\d+) pops (\d+) batches (\d+) candidates (\d+) matches "
                                  r"(\d+) costs (\d+) pushes (\d+) busy (\d+) outputs (\d+) ready (\d+) ready512 (\d+) late", run.stderr)
                if not match:
                    raise ValueError(f"missing packet counters for {stem}")
                row["packet"] = dict(zip(("pops","batches","candidates","matched","costs","pushes","busy","outputs","ready","ready512","late"),
                                         map(int, match.groups())))
            with log.open("a") as output:
                output.write(json.dumps(row) + "\n")
            print(board, rnd, mode, round(wall,3) if wall is not None else "verified", row.get("packet",{}).get("pushes",0), flush=True)
