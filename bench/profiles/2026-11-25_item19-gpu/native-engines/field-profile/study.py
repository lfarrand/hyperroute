# SPDX-License-Identifier: AGPL-3.0-or-later
"""Collect a phase-labelled instruction sample of the field-enabled HIP video route."""
from pathlib import Path
import hashlib
import json
import os
import re
import subprocess
import sys

from resolve import attribute, symbolize

folder = Path(__file__).resolve().parent
root = folder.parent
saved = root / "native-deferred-all29/src"
sys.path.insert(0, str(saved / "tools"))
from ab_bench import session_hash


def read(path):
    return json.loads(path.read_bytes())


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run():
    inputs = saved / "inputs"
    refdir = saved / "bench/profiles/2026-11-25_item19-gpu/neighbour-packets"
    board = "video"
    meta = read(inputs / "input-manifest.json")["boards"][board]
    dsn = inputs / "ab/dsns/video.dsn"
    scalar, = (r for r in map(json.loads, (refdir / "current-verify.jsonl").read_bytes().splitlines())
               if r["board"] == board and r["mode"] == "trace-cpu" and r["round"] == 0)
    rules = read(refdir / "current-verify-settings.json")["rules"][board]
    ref = root / "native-deferred-61f99a9/timings/video-1-cpu"
    gold = read(ref.with_suffix(".json"))
    keys = ("expansions", "searches", "connections", "connections_routed")
    if (rules != meta["project_rules"] or sha(dsn) != meta["dsn_sha256"] or sha(dsn) != scalar["dsn_sha256"]
            or session_hash(ref.with_suffix(".ses")) != scalar["session"]
            or any(gold[k] != scalar[k] for k in keys)):
        raise ValueError("saved DSN, rules or scalar reference changed")
    exe = folder / "build/hyperroute.exe"
    sampler = folder / "sampler.exe"
    out = folder / "observations"
    out.mkdir(exist_ok=True)
    pins = {p.name: sha(p) for p in (exe, sampler, exe.with_suffix(".pdb"), exe.with_name("hr_gpu_hip.dll"))}
    pinpath = out / "settings.json"
    if pinpath.exists():
        if read(pinpath) != pins:
            raise ValueError("pinned profile binaries changed")
    else:
        if any(out.iterdir()):
            raise ValueError("existing profile has no binary pins")
        pinpath.write_text(json.dumps(pins, indent=2) + "\n")
    raw, log, ses, report = [out / ("video." + ext) for ext in ("raw", "log", "ses", "json")]
    if not any(p.exists() for p in (raw, log, ses, report)):
        env = {k:v for k,v in os.environ.items() if not k.startswith("HR_GPU_")}
        env["HR_GPU_ENGINE"] = "hip"
        cmd = [sampler, raw, exe, "--input", dsn, "--output", ses, "--report", report,
               "--threads", "1", "--large-pages", *rules]
        with log.open("xb") as stream:
            proc = subprocess.run(cmd, env=env, stdout=stream, stderr=stream)
        if proc.returncode not in (0, 2):
            raise RuntimeError(f"sampler exited {proc.returncode}")
    if not all(p.is_file() and p.stat().st_size for p in (raw, log, ses, report)):
        raise ValueError("interrupted profile; preserve and inspect the partial observation directory")
    actual = read(report)
    text = log.read_text()
    work = lambda r: {k:v for k,v in r["work"].items() if not k.endswith("_seconds")}
    if (session_hash(ses) != scalar["session"] or any(actual[k] != scalar[k] for k in keys)
            or work(actual) != work(gold) or actual["stopped_early"] or actual["workers"] != 1
            or actual["large_pages"]["status"] != "ok" or "HyperRoute GPU hip on AMD Radeon RX 9070 XT" not in text
            or not re.search(r"native GPU prices [1-9]\d* batches, [1-9]\d* consumed", text)):
        raise ValueError("profiled route or device differs from reference")
    tool = "C:/Program Files/LLVM/bin/llvm-symbolizer.exe"
    result = attribute(raw.read_text(), text, actual, lambda pcs: symbolize(pcs, exe, tool))
    result.update(dsn_sha256=sha(dsn), rules=rules, session=scalar["session"], binaries=pins,
                  evidence={p.name: sha(p) for p in (raw, log, ses, report)})
    (out / "checked.json").write_text(json.dumps(result, indent=2) + "\n")
    print(result["active_samples"], "phase-labelled observations on the exact video route")


if __name__ == "__main__":
    run()
