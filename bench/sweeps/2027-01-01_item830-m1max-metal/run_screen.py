# SPDX-License-Identifier: AGPL-3.0-or-later
"""Run from the repository root with KiCad Python and the screen executable."""
import json
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, "tools")
import ab_bench as ab


def environment():
    text = subprocess.check_output([sys.executable, "tools/bench.py", "--check-env"], text=True)
    print(text, file=sys.stderr)
    for required in ("exclusive=yes", "kicad-cli=10.0.9", "pcbnew_version=10.0.9"):
        if required not in text:
            raise RuntimeError("Cannot confirm " + required)
    return text.splitlines()


def run(executable, baseline):
    if baseline not in ("A", "F"):
        raise ValueError("Choose A for per-wave or F for batched fences")
    record = {"before_env": environment(), "runs": []}
    with ab._timing_guard(record):
        for iteration in range(6):
            for arm in (baseline + "B" if iteration % 2 else "B" + baseline):
                ab._check_slot([executable, "focus", "focus-final"])
                start = ab._clocks()
                line = subprocess.check_output([executable, arm], text=True)
                drift = ab._drift(start)
                ab._check_slot([executable, "focus", "focus-final"])
                name, ns, digest = line.split()
                if name != arm:
                    raise RuntimeError("Wrong arm")
                if iteration:
                    record["runs"].append(dict(arm=arm, round=iteration, ns=int(ns),
                                               sha256=digest, drift_s=drift))
    record["after_env"] = environment()
    if len({row["sha256"] for row in record["runs"]}) != 1:
        raise RuntimeError("Output mismatch")
    print(json.dumps(record, indent=2))


if __name__ == "__main__":
    run(str(Path(sys.argv[1]).resolve()), sys.argv[2])
