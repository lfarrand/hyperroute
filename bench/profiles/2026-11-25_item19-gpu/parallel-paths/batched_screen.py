# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check every recovered native path, including every timed trial, against its qualified capture."""
import argparse
import hashlib
import json
from pathlib import Path
import random
import struct
import subprocess
import sys


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("exe", type=Path)
    parser.add_argument("inputs", type=Path)
    parser.add_argument("reference", type=Path)
    parser.add_argument("journal", type=Path)
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--compare-parked", action="store_true", help="compare grouped search, rescanning and parking deferred headings")
    group.add_argument("--compare-hops", action="store_true", help="compare grouping, a priority band, a reverse move bound and both")
    args = parser.parse_args()
    refs = json.loads(args.reference.read_text())["rows"]
    paths = [args.inputs / r["file"] for r in refs]
    if not refs or len(set(paths)) != len(paths):
        parser.error("empty or duplicate captures")
    for path, r in zip(paths, refs):
        if sha(path) != r["sha256"] or not r["gpu_spacing"]:
            raise ValueError(f"unqualified capture {path}")
    subprocess.run([sys.executable, Path(__file__).with_name("check_recovery.py"), "--native", args.exe],
                   check=True)
    rng = random.Random(19)
    with args.journal.open("x") as log, subprocess.Popen([args.exe.resolve(), *paths], stdin=subprocess.PIPE,
                                                         stdout=subprocess.PIPE, text=True) as proc:
        try:
            ready = proc.stdout.readline().strip().split(maxsplit=2)
            if len(ready) != 3 or ready[:2] != ["ready", str(len(refs))]:
                raise RuntimeError("native solver initialization failed")
            print(json.dumps(dict(device=ready[2], executable=sha(args.exe), reference=sha(args.reference),
                                  files=[p.name for p in paths])), file=log, flush=True)
            for rnd in range(6):
                modes = (["grouped", "band4", "grouped-hops", "band4-hops"] if args.compare_hops
                         else ["individual", "grouped", "serial-grouped"])
                if args.compare_parked:
                    modes = ["grouped", "band4-hops", "parked-hops"]
                if rnd:
                    rng.shuffle(modes)
                for mode in modes:
                    proc.stdin.write(mode + "\n")
                    proc.stdin.flush()
                    elapsed = float(proc.stdout.readline())
                    windows = []
                    for ref in refs:
                        cost, rounds, cells, offers, size, *path = map(int, proc.stdout.readline().split())
                        digest = hashlib.sha256(struct.pack(f"<{len(path)}I", *path)).hexdigest()
                        if (cost != ref["gpu_cost_bits"] or len(path) != size or digest != ref["path_sha256"]):
                            raise ValueError(f"{ref['file']} {mode} cost {cost} path {digest} length {size}")
                        windows.append(dict(rounds=rounds, cells=cells, offers=offers, length=size, cost_bits=cost,
                                            path_sha256=digest))
                    print(json.dumps(dict(round=rnd, mode=mode, ms=elapsed, windows=windows)), file=log, flush=True)
        finally:
            proc.stdin.close()
        if proc.wait():
            raise RuntimeError("native solver failed")


if __name__ == "__main__":
    main()
