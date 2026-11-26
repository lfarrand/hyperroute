# SPDX-License-Identifier: AGPL-3.0-or-later
"""Interleave resident-input searches with the selected exact GPU queue optimization."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import random
import subprocess

from screen import sha


def order(suites, candidate="private"):
    rng = random.Random(19032)
    result = []
    for trial in range(1, 8):
        batch = [(trial, suite, arm) for suite in suites for arm in ("control", candidate)]
        rng.shuffle(batch)
        result.extend(batch)
    return result


def measurements(output, suite):
    header, *lines = output.splitlines()
    if header != "ready AMD Radeon RX 9070 XT" or len(lines) != 2:
        raise ValueError("expected a Radeon warm-up and measured pass")
    times = []
    for line in lines:
        mode, ms, windows, paths = line.split()
        if (mode != "resident" or int(windows) != suite["rows"] or int(paths) != suite["path_nodes"]
                or not math.isfinite(float(ms)) or float(ms) <= 0):
            raise ValueError("incomplete resident search or invalid time")
        times.append(float(ms))
    return times


def trace_sha(path):
    # The C++ text stream writes CRLF on Windows.
    return hashlib.sha256(path.read_text(encoding="ascii").encode("ascii")).hexdigest()


def run(root, inputs, expected, out, candidate="private"):
    suites = json.loads(expected.read_bytes())["suites"]
    manifest = json.loads((root / "pc-refill-replay.json").read_bytes())["inputs"]
    if set(suites) != set(manifest) or set(suites) != {"first_pass", "congested"}:
        raise ValueError("both pinned input suites are required")
    files = {}
    for suite, folder in inputs.items():
        files[suite] = [folder / n for n in sorted(manifest[suite])]
        if ({f.name: sha(f) for f in files[suite]} != manifest[suite]
                or len(files[suite]) != suites[suite]["rows"]):
            raise ValueError("window input changed")
    jobs = order(suites, candidate)
    settings = dict(windows=manifest, oracle=sha(expected), order=[list(job) for job in jobs],
                    images={n: sha(root / n) for n in ("control.exe", candidate + ".exe", "amdhip64_7.dll", "amd_comgr.dll")})
    out.mkdir(exist_ok=True)
    config = out / "settings.json"
    if config.exists():
        if json.loads(config.read_bytes()) != settings:
            raise ValueError("pinned study changed")
    elif any(out.iterdir()):
        raise ValueError("study files without settings")
    else:
        write(config, settings)
    for suite, gold in suites.items():
        for arm in ("control", candidate):
            trace = out / f"{suite}-{arm}.trace"
            if not trace.exists():
                pending = trace.with_suffix(".pending")
                result = subprocess.run([root / (arm + ".exe"), pending, *files[suite]], input="audit\n",
                                        capture_output=True, text=True, timeout=600, check=True)
                header, line = result.stdout.splitlines()
                mode, _, windows, paths = line.split()
                if (header != "ready AMD Radeon RX 9070 XT" or mode != "audit" or int(windows) != gold["rows"]
                        or int(paths) != gold["path_nodes"] or trace_sha(pending) != gold["trace"]):
                    raise ValueError("audit differs from pinned window paths or key stream")
                (out / f"{suite}-{arm}.log").write_text(result.stdout + result.stderr)
                pending.replace(trace)
            if trace_sha(trace) != gold["trace"]:
                raise ValueError("saved audit differs")
    for trial, suite, arm in jobs:
        row_path = out / f"{trial}-{suite}-{arm}.json"
        if row_path.exists():
            row = json.loads(row_path.read_bytes())
            output = row["stdout"]
        else:
            proc = subprocess.run([root / (arm + ".exe"), out / f"{suite}-{arm}.trace", *files[suite]],
                                  input="resident\nresident\n", text=True, capture_output=True, timeout=600, check=True)
            output = proc.stdout
        warm, measured = measurements(output, suites[suite])
        checked = dict(round=trial, suite=suite, arm=arm, warm_ms=warm, ms=measured, stdout=output)
        if row_path.exists():
            if row != checked:
                raise ValueError("saved trial differs from its output")
        else:
            write(row_path, checked)
            print(trial, suite, arm, measured, flush=True)


def write(path, data):
    tmp = path.with_suffix(".tmp")
    tmp.write_text(json.dumps(data, indent=2) + "\n")
    tmp.replace(path)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("root", "first_pass", "congested", "expected", "out"):
        p.add_argument(name, type=Path)
    p.add_argument("--candidate", choices=("private", "packed", "lazy"), default="private")
    args = p.parse_args()
    run(args.root.resolve(), {"first_pass": args.first_pass, "congested": args.congested}, args.expected, args.out, args.candidate)
