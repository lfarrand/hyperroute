# SPDX-License-Identifier: AGPL-3.0-or-later
"""Interleave resident-input searches with the selected exact GPU queue optimization."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import random
import shutil
import subprocess
import time

from screen import sha


def order(suites, candidate="private"):
    rng = random.Random(19032)
    result = []
    for trial in range(1, 8):
        batch = [(trial, suite, arm) for suite in suites for arm in ("control", candidate)]
        rng.shuffle(batch)
        result.extend(batch)
    return result


def measurements(output, suite, modes=("resident", "resident")):
    header, *lines = output.splitlines()
    if header != "ready AMD Radeon RX 9070 XT" or len(lines) != 2:
        raise ValueError("expected two complete Radeon passes")
    times = []
    for line, expected_mode in zip(lines, modes):
        mode, ms, windows, paths = line.split()
        if (mode != expected_mode or int(windows) != suite["rows"] or int(paths) != suite["path_nodes"]
                or not math.isfinite(float(ms)) or float(ms) <= 0):
            raise ValueError("incomplete resident search or invalid time")
        times.append(float(ms))
    return times


def trace_sha(path):
    # The C++ text stream writes CRLF on Windows.
    return hashlib.sha256(path.read_text(encoding="ascii").encode("ascii")).hexdigest()


def run(root, inputs, expected, out, candidate="private", control_audit=None):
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
    if control_audit is not None:
        old = json.loads((control_audit / "settings.json").read_bytes())
        old_arm = "control" if candidate == "fence" else "lazy"
        if (old["windows"] != manifest or old["oracle"] != settings["oracle"] or
                old["images"][old_arm + ".exe"] != settings["images"]["control.exe"] or
                any(old["images"][n] != settings["images"][n] for n in ("amdhip64_7.dll", "amd_comgr.dll"))):
            raise ValueError("prior control audit belongs to another input or binary")
        for suite, gold in suites.items():
            source = control_audit / f"{suite}-{old_arm}.trace"
            if trace_sha(source) != gold["trace"]:
                raise ValueError("prior control audit differs from oracle")
            if candidate == "fence":
                log = source.with_suffix(".log")
                header, line = log.read_text().splitlines()
                mode, _, windows, paths = line.split()
                if (header != "ready AMD Radeon RX 9070 XT" or mode != "audit" or
                        (int(windows), int(paths)) != (gold["rows"], gold["path_nodes"])):
                    raise ValueError("invalid prior control audit log")
                shutil.copyfile(log, out / f"{suite}-control.log")
            dest = out / f"{suite}-control.trace"
            if not dest.exists():
                pending = dest.with_suffix(".pending")
                shutil.copyfile(source, pending)
                pending.replace(dest)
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
        seed_study = candidate == "seeds"
        modes = ("resident", "upload") if seed_study else ("resident", "resident")
        if seed_study and trial % 2 == 0:
            modes = tuple(reversed(modes))
        if row_path.exists():
            row = json.loads(row_path.read_bytes())
            output = row["stdout"]
        else:
            start = time.perf_counter()
            proc = subprocess.run([root / (arm + ".exe"), out / f"{suite}-{arm}.trace", *files[suite]],
                                  input="\n".join(modes) + "\n", text=True, capture_output=True, timeout=600, check=True)
            process_ms = (time.perf_counter() - start) * 1000
            output = proc.stdout
        first, second = measurements(output, suites[suite], modes)
        checked = dict(round=trial, suite=suite, arm=arm, stdout=output)
        if seed_study:
            if row_path.exists():
                process_ms = row["process_ms"]
            if not math.isfinite(process_ms) or process_ms < first + second:
                raise ValueError("invalid complete process duration")
            checked.update(order=list(modes), process_ms=process_ms)
            checked.update({mode + "_ms": ms for mode, ms in zip(modes, (first, second))})
        else:
            checked.update(warm_ms=first, ms=second)
        if row_path.exists():
            if row != checked:
                raise ValueError("saved trial differs from its output")
        else:
            write(row_path, checked)
            print(trial, suite, arm, second, flush=True)


def write(path, data):
    tmp = path.with_suffix(".tmp")
    tmp.write_text(json.dumps(data, indent=2) + "\n")
    tmp.replace(path)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("root", "first_pass", "congested", "expected", "out"):
        p.add_argument(name, type=Path)
    p.add_argument("--candidate", choices=("private", "packed", "lazy", "seeds", "predict", "fence"), default="private")
    p.add_argument("--control-audit", type=Path)
    args = p.parse_args()
    run(args.root.resolve(), {"first_pass": args.first_pass, "congested": args.congested}, args.expected, args.out, args.candidate, args.control_audit)
