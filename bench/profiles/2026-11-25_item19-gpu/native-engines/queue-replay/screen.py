# SPDX-License-Identifier: AGPL-3.0-or-later
"""Replay exact priority operations with one CPU worker or one HIP block per window."""
import argparse
import hashlib
import json
from pathlib import Path
import random
import subprocess


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("executable", type=Path)
    parser.add_argument("trace", type=Path)
    parser.add_argument("journal", type=Path)
    parser.add_argument("--local-memory", action="store_true",
                        help="compare the CPU and wave controls with 32 and 256 on-chip entries per lane")
    args = parser.parse_args()
    if args.journal.exists():
        parser.error("choose a new journal for an independent screen")
    rng = random.Random(19)
    with subprocess.Popen([args.executable.resolve(), args.trace.resolve()], stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, text=True) as process:
        try:
            header = process.stdout.readline().strip().split(maxsplit=4)
            if len(header) != 5 or header[0] != "ready":
                raise RuntimeError("replay initialization failed")
            with args.journal.open("x") as log:
                print(json.dumps(dict(device=header[4], windows=int(header[1]), pushes=int(header[2]),
                                      pops=int(header[3]), trace=digest(args.trace), exe=digest(args.executable))),
                      file=log, flush=True)
                for rnd in range(8):
                    order = ["cpu", "lane", "wave"]
                    if args.local_memory:
                        order = ["cpu", "wave", "local32", "local256"]
                    if rnd:
                        rng.shuffle(order)
                    for mode in order:
                        process.stdin.write(mode + "\n")
                        process.stdin.flush()
                        line = process.stdout.readline()
                        if not line:
                            raise RuntimeError(f"{mode} failed before finishing round {rnd}")
                        print(json.dumps(dict(round=rnd, mode=mode, ms=float(line))), file=log, flush=True)
        finally:
            process.stdin.close()
        if process.wait():
            raise RuntimeError("queue replay failed")


if __name__ == "__main__":
    main()
