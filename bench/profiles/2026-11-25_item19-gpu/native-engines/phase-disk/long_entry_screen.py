# SPDX-License-Identifier: AGPL-3.0-or-later
"""Four full-key checks and interleaved scalar, resident and upload measurements on long video windows."""
import hashlib
import json
import math
from pathlib import Path
import random
import subprocess
import time


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run():
    root = Path.cwd()
    out = root / "runs"
    out.mkdir(exist_ok=True)
    cpu = root / "cpu.exe"
    gpu = root.parent / "native-indexed-seed-list-v1/seeds.exe"
    spec = json.loads((root / "expected.json").read_bytes())
    settings = dict(cpu=digest(cpu), gpu=digest(gpu), expected=digest(root/"expected.json"),
                    rounds=7, modes=["cpu", "resident", "upload"])
    path = out / "settings.json"
    if path.exists() and json.loads(path.read_bytes()) != settings:
        raise ValueError("changed timing settings")
    if not path.exists():
        path.write_text(json.dumps(settings, indent=2)+"\n")
    items = []
    for w in spec:
        name = f"w-{w['ordinal']}"
        capture = root/(name+".bin")
        if digest(capture) != w["sha256"]:
            raise ValueError("changed capture")
        trace = out/(name+".trace")
        audit = out/(name+".audit.log")
        if not audit.exists():
            if trace.exists():
                raise ValueError("orphaned trace requires inspection")
            proc = subprocess.run([gpu, trace, capture], input="audit\n", capture_output=True, text=True)
            audit.write_text(proc.stdout+proc.stderr)
            proc.check_returncode()
        audit_lines = audit.read_text().splitlines()
        if (len(audit_lines) != 2 or audit_lines[0] != "ready AMD Radeon RX 9070 XT"
                or audit_lines[1].split()[0] != "audit" or audit_lines[1].split()[2:] != ["1",str(w["path_nodes"])]
                or hashlib.sha256(trace.read_text().encode()).hexdigest() != w["trace_sha256"]):
            raise ValueError("device, full ordered trace or recovered path differs")
        for mode in settings["modes"]:
            items.append((name, mode, w["path_nodes"]))
    journal = out/"runs.jsonl"
    saved = [json.loads(line) for line in journal.read_bytes().splitlines()] if journal.exists() else []
    plan = []
    for rnd in range(1, 8):
        order = items.copy()
        random.Random(46802+rnd).shuffle(order)
        plan.extend((rnd,*row) for row in order)
    if len(saved) > len(plan):
        raise ValueError("too many timing rows")
    for index,(rnd,name,mode,npath) in enumerate(plan):
        stem = f"{rnd}-{name}-{mode}"
        raw = out/(stem+".log")
        if index < len(saved):
            prev = saved[index]
            if (prev["round"],prev["window"],prev["mode"],prev["stdout_sha256"]) != (rnd,name,mode,digest(raw)):
                raise ValueError("saved row or raw output differs")
            continue
        if raw.exists():
            raise ValueError("orphaned timing output requires inspection")
        exe = [cpu] if mode == "cpu" else [gpu, out/(stem+".unused-trace")]
        command = "run" if mode == "cpu" else mode
        start = time.perf_counter()
        proc = subprocess.run([*exe,root/(name+".bin")], input=((command+"\n")*2).encode(), capture_output=True)
        elapsed = (time.perf_counter()-start)*1000
        raw.write_bytes(proc.stdout+proc.stderr)
        proc.check_returncode()
        lines = raw.read_text().splitlines()
        if len(lines) != 3 or lines[0] != ("ready" if mode=="cpu" else "ready AMD Radeon RX 9070 XT"):
            raise ValueError("unexpected replay output")
        times = []
        for line in lines[1:]:
            fields = line.split()
            if mode != "cpu":
                if len(fields)!=4 or fields[0]!=mode or fields[2:]!=["1",str(npath)]:
                    raise ValueError("invalid GPU result")
                fields = fields[1:2]
            if len(fields)!=1:
                raise ValueError("invalid timing field")
            value = float(fields[0])
            if not math.isfinite(value) or value <= 0:
                raise ValueError("invalid elapsed time")
            times.append(value)
        row = dict(round=rnd,window=name,mode=mode,warm_ms=times[0],repeat_ms=times[1],
                   process_ms=elapsed,stdout_sha256=digest(raw))
        with journal.open("a") as f:
            f.write(json.dumps(row)+"\n")
        print(stem, times, flush=True)


if __name__ == "__main__":
    run()
