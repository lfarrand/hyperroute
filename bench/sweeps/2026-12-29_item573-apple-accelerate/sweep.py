# SPDX-License-Identifier: AGPL-3.0-or-later
"""Run from the repo root under caffeinate with KiCad Python and a Release kr_tests."""
import csv
from datetime import datetime, timezone
import hashlib
import os
from pathlib import Path
from statistics import median
import struct
import subprocess
import sys
import time

OUT = Path(__file__).resolve().parent
ORDERS = ["automatic", "AMD", "METIS", "MT-METIS"]
SCALINGS = ["standard", "Hungarian", "Hungarian+order"]
MATRICES = ["milliohm"] * 12 + ["batch", "rhs1", "rhs2", "transpose1", "transpose2", "recurrence"]


def command(*args, **kwargs):
    return subprocess.check_output(args, text=True, **kwargs).strip()


def environment(label):
    state = command(sys.executable, "tools/bench.py", "--check-env")
    power = command("pmset", "-g", "batt")
    mode = next(s.strip() for s in command("pmset", "-g").splitlines() if "powermode" in s)
    if not all(t in state for t in ("exclusive=yes", "source=ac", "low_power=off",
                                    "throttled=no", "caffeinate", "pcbnew_version=10.0.9")):
        raise RuntimeError(state)
    if "AC Power" not in power or mode.split()[-1] != "0" or "state=nominal" not in state:
        raise RuntimeError(power + mode + state)
    return "\n".join((label, datetime.now(timezone.utc).isoformat(), state, power, mode,
                      command("pmset", "-g", "therm")))


def decode(line):
    if not line.startswith("LU trial "):
        raise ValueError(line)
    words = [int(x) for x in line.split()[2:]]
    return struct.pack(f"<{len(words)}Q", *words)


def read(log):
    lines = iter(line for line in log.splitlines() if line.startswith("LU "))
    matrix = iter(MATRICES)
    for line in lines:
        _, kind, data = line.split(maxsplit=2)
        row = dict(item.split("=") for item in data.split())
        if kind == "stats":
            row["name"] = next(matrix)
        else:
            row["order"] = ORDERS[int(row["order"])]
            row["scaling"] = SCALINGS[int(row["scaling"])]
        portable, trial = decode(next(lines)), decode(next(lines))
        if not portable or len(portable) != len(trial):
            raise ValueError("Missing or partial result")
        row["portable_sha256"] = hashlib.sha256(portable).hexdigest()
        row["trial_sha256"] = hashlib.sha256(trial).hexdigest()
        yield row, (portable, trial)


def save(name, rows):
    with (OUT / name).open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=list(dict.fromkeys(k for row in rows for k in row)),
                                lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)


def main(exe):
    checks = [command("git", "rev-parse", "HEAD"), command("xcrun", "--show-sdk-version"),
              command("clang++", "--version").splitlines()[0]]
    rows, summary, reference = [], [], {}
    for threads in ("1", "default"):
        env = dict(os.environ, KR_ACCELERATE_REPORT="1")
        env.pop("VECLIB_MAXIMUM_THREADS", None)
        if threads == "1":
            env["VECLIB_MAXIMUM_THREADS"] = threads
        groups = {}
        first = {}
        for index in range(5):
            label = f"threads={threads} round={index}"
            checks.append(environment(label + " before"))
            env.pop("KR_ACCELERATE_FIRST", None)
            if index % 2 == 0:
                env["KR_ACCELERATE_FIRST"] = "1"
            wall, steady = time.time(), time.monotonic()
            log = command(exe, "[lu_parity]", "--order", "decl", env=env)
            drift = abs((time.time()-wall) - (time.monotonic()-steady))
            checks.append(environment(label + " after") + f"\ndrift_s={drift:.6f}")
            if drift > 1 or "All tests passed" not in log:
                raise RuntimeError(label)
            if not index:
                continue
            seen = set()
            for row, bits in read(log):
                key = (row["name"], row.get("rows", ""), row["order"], row["scaling"])
                baseline = reference.setdefault(key, bits)
                if key in seen or bits[0] != baseline[0] or (threads == "1" and bits[1] != baseline[1]):
                    raise RuntimeError(f"Duplicate case or different reference bytes {label} {key}")
                row["same_as_single"] = int(bits[1] == baseline[1])
                row["same_as_first"] = int(bits[1] == first.setdefault(key, bits[1]))
                seen.add(key)
                # The matrix harness always replays portable LU after the trial.
                first_arm = "portable" if "rows" in row and index % 2 else "Accelerate"
                rows.append(dict(threads=threads, round=index, first=first_arm, **row))
                groups.setdefault(key, []).append(row)
            if len(seen) != 52:
                raise RuntimeError(f"Expected 34 circuits and 18 matrices, got {len(seen)}")
        for (name, size, order, scaling), group in groups.items():
            for field in group[0]:
                if not field.endswith("_s"):
                    continue
                values = [float(r[field]) for r in group]
                low, mid, high = min(values), median(values), max(values)
                summary.append(dict(threads=threads, name=name, rows=size, order=order, scaling=scaling,
                                    phase=field, min=low, median=mid, max=high,
                                    spread=(high-low)/mid if mid else ""))
    save("runs.csv", rows)
    save("ranges.csv", summary)
    (OUT / "environment.txt").write_text("\n\n".join(checks) + "\n")


if __name__ == "__main__":
    main(sys.argv[1])
