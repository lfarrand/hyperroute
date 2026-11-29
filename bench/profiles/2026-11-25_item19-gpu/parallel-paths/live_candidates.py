# SPDX-License-Identifier: AGPL-3.0-or-later
"""Drive a correctness-only whole-route trial with the GPU solving each live weighted window."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

from wavefront import Solver, Window


def main():
    p = argparse.ArgumentParser()
    p.add_argument("oracle", type=Path)
    p.add_argument("work", type=Path)
    p.add_argument("router", type=Path)
    p.add_argument("options", nargs=argparse.REMAINDER)
    args = p.parse_args()
    args.work.mkdir()
    solver = Solver(dominance=True, parked=True)
    prefix = "HR_CANDIDATE "
    journal = args.work / "decisions.jsonl"
    with (args.work / "router.log").open("w") as log, journal.open("w") as rows:
        with subprocess.Popen([args.router.resolve(), *args.options], cwd=args.work, stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE, stderr=log, text=True,
                              env=dict(os.environ, HR_PARALLEL_CANDIDATES="1")) as child:
            try:
                for line in child.stdout:
                    if not line.startswith(prefix):
                        log.write(line)
                        continue
                    serial = int(line[len(prefix):])
                    file = args.work / f"w-{serial}.bin"
                    window = Window(file, 4)
                    reference = window.job.path.tolist()
                    candidate, cost, generations, _, visits, _, expanded = solver.run(window, compact=True)
                    minimum = int(subprocess.check_output([args.oracle.resolve(), file.resolve()], text=True))
                    if cost != minimum:
                        raise ValueError(f"directional optimum mismatch on {serial}")
                    cpu_cost, cpu_spaced = window.audit(reference)
                    gpu_cost, gpu_spaced = window.audit(candidate)
                    if not cpu_spaced or gpu_cost != cost or cost > cpu_cost:
                        raise ValueError(f"replay disagrees with captured route or minimum on {serial}")
                    same = candidate == reference
                    accepted = gpu_spaced and len(set(candidate)) == len(candidate) and not same
                    row = dict(serial=serial, capture_sha256=hashlib.sha256(file.read_bytes()).hexdigest(),
                               cpu_cost=cpu_cost, gpu_cost=gpu_cost, gpu_spacing=gpu_spaced,
                               same_path=same, substituted=accepted, gpu_path=candidate,
                               expanded=expanded, generations=generations, visits=visits)
                    rows.write(json.dumps(row) + "\n")
                    rows.flush()
                    reply = candidate if accepted else []
                    print(serial, len(reply), *reply, file=child.stdin, flush=True)
            except BaseException:
                child.kill()
                raise
            child.stdin.close()
            code = child.wait()
            if code not in (0, 2):
                raise RuntimeError(f"router exited {code}, see {log.name}")
    if not journal.stat().st_size:
        raise ValueError("router supplied no candidate windows")


if __name__ == "__main__":
    main()
