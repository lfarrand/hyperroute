# SPDX-License-Identifier: AGPL-3.0-or-later
"""Time native exact search on two batches; check the device's initial full trace."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import random
import subprocess


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("suite", choices=("first_pass", "congested"))
    for name in ("inputs", "manifest", "expected", "cpu", "gpu", "out"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    inputs = json.loads(args.manifest.read_text())["inputs"][args.suite]
    files = [args.inputs / f for f in sorted(inputs)]
    if any(sha(f) != inputs[f.name] for f in files):
        raise ValueError("window input differs from the CPU capture")
    expected = json.loads(args.expected.read_text())
    if [r["file"] for r in expected["windows"]] != sorted(inputs):
        raise ValueError("audit suite differs from input manifest")
    args.out.mkdir(exist_ok=True)
    pins = dict(suite=args.suite, windows=inputs, cpu=sha(args.cpu), gpu=sha(args.gpu),
                trace=expected["device_trace_sha256"])
    settings = args.out / "settings.json"
    if settings.exists():
        if json.loads(settings.read_text()) != pins:
            raise ValueError("timing configuration changed")
    else:
        if any(args.out.iterdir()):
            raise ValueError("existing trials without pins")
        settings.write_text(json.dumps(pins, indent=2) + "\n")
    trace = args.out / "audit.txt"
    if not trace.exists():
        audit = trace.with_suffix(".pending")
        result = subprocess.run([args.gpu.resolve(), audit, *files], input="audit\n", text=True,
                                capture_output=True, check=True, timeout=600)
        if "AMD Radeon RX 9070 XT" not in result.stdout:
            raise ValueError("missing Radeon device evidence")
        if hashlib.sha256(audit.read_text().encode()).hexdigest() != pins["trace"]:
            raise ValueError("Radeon differs from the checked accepted pop sequence")
        (args.out / "audit.log").write_text(result.stdout + result.stderr)
        audit.replace(trace)
    if hashlib.sha256(trace.read_text().encode()).hexdigest() != pins["trace"]:
        raise ValueError("saved Radeon pop stream changed")
    journal = args.out / "runs.jsonl"
    prior = {}
    if journal.exists():
        raw = journal.read_bytes()
        if raw and not raw.endswith(b"\n"):
            raise ValueError("incomplete final row; preserve it before recovering the committed prefix")
        for row in map(json.loads, raw.splitlines()):
            key = (row["round"], row["mode"])
            if (key in prior or row["round"] not in range(1, 8) or row["mode"] not in ("cpu", "resident", "upload")
                    or row["windows"] != len(files) or not math.isfinite(row["ms"]) or row["ms"] <= 0):
                raise ValueError("invalid or duplicate completed timing")
            prior[key] = row
    for rnd in range(1, 8):
        modes = ["cpu", "resident", "upload"]
        random.Random(90210 + rnd).shuffle(modes)
        for mode in modes:
            if (rnd, mode) in prior:
                continue
            cpu = mode == "cpu"
            cmd = [args.cpu.resolve(), *files] if cpu else [args.gpu.resolve(), trace, *files]
            # Warm that same process once. All trials use fresh allocations;
            # their timed intervals begin after startup, packing and allocation.
            command = "run" if cpu else mode
            run = subprocess.run(cmd, input=(command + "\n") * 2, capture_output=True,
                                 text=True, check=True, timeout=600)
            header, warm, measured = run.stdout.strip().splitlines()
            if cpu:
                if header != "ready":
                    raise ValueError("missing CPU handshake")
                warm_ms, ms = float(warm), float(measured)
                path_nodes = None
            else:
                if "AMD Radeon RX 9070 XT" not in header:
                    raise ValueError("unexpected timed device")
                a, b = warm.split(), measured.split()
                if a[0] != mode or b[0] != mode or a[2:] != b[2:] or int(b[2]) != len(files):
                    raise ValueError("inconsistent GPU return")
                warm_ms, ms, path_nodes = float(a[1]), float(b[1]), int(b[3])
            if not all(math.isfinite(n) and n > 0 for n in (warm_ms, ms)):
                raise ValueError("invalid elapsed time")
            row = dict(round=rnd, mode=mode, ms=ms, warmup_ms=warm_ms, windows=len(files), path_nodes=path_nodes)
            with journal.open("a") as log:
                print(json.dumps(row), file=log)
            print(row, flush=True)


if __name__ == "__main__":
    main()
