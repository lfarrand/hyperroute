# SPDX-License-Identifier: AGPL-3.0-or-later
"""Compare the baseline and experimental CPU heap on identical saved video windows."""
import argparse
import hashlib
import json
from pathlib import Path
import random
import subprocess


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    p = argparse.ArgumentParser()
    p.add_argument("baseline", type=Path)
    p.add_argument("refill", type=Path)
    p.add_argument("first_pass", type=Path)
    p.add_argument("congested", type=Path)
    p.add_argument("output", type=Path)
    args = p.parse_args()
    captures = {"first_pass": sorted(args.first_pass.glob("forward-*.bin")),
                "congested": sorted(args.congested.glob("w-*.bin"))}
    if [len(v) for v in captures.values()] != [30, 160]:
        p.error("expected the 30 first-pass and 160 congested captures")
    programs = {"baseline": args.baseline.resolve(), "refill": args.refill.resolve()}
    result = {"executables": {k: sha(v) for k, v in programs.items()},
              "inputs": {s: {f.name: sha(f) for f in files} for s, files in captures.items()},
              "rows": []}
    if args.output.exists():
        p.error("output exists")
    rng = random.Random(19)
    for rnd in range(7):
        for suite, paths in captures.items():
            order = list(programs)
            rng.shuffle(order)
            for name in order:
                # Each invocation preloads the graphs, warms the heap once and checks both
                # passes against the original CPU traces, edge flags and full paths.
                proc = subprocess.run([programs[name], *paths], input="run\nrun\n", capture_output=True,
                                      text=True, check=True, timeout=300)
                ready, warm, measured = proc.stdout.splitlines()
                if ready != "ready":
                    raise RuntimeError(proc.stdout)
                result["rows"].append(dict(round=rnd + 1, suite=suite, variant=name,
                                           warmup_ms=float(warm), ms=float(measured)))
    args.output.write_text(json.dumps(result, indent=2) + "\n")


if __name__ == "__main__":
    main()
