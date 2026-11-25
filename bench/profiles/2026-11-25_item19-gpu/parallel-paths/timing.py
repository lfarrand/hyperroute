# SPDX-License-Identifier: AGPL-3.0-or-later
"""Interleave CPU and GPU replay of the same frozen first-pass requests on StudyPC."""
import argparse
import hashlib
import json
from pathlib import Path
import random
import subprocess
from time import perf_counter

import numpy as np

from wavefront import Solver, Window


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("inputs", type=Path)
    parser.add_argument("cpu", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    paths = sorted(args.inputs.glob("forward-*.bin"))
    if not paths:
        parser.error("no forward captures")
    start = perf_counter()
    gpu = Solver()
    result = dict(adapter=dict(gpu.dev.adapter.info), setup_ms=(perf_counter()-start)*1000,
                  inputs=[dict(file=p.name, sha256=hashlib.sha256(p.read_bytes()).hexdigest())
                          for p in paths], samples=[])
    start = perf_counter()
    pruned = Solver(dominance=True)
    result["dominance_setup_ms"] = (perf_counter() - start) * 1000
    wide = [Window(p, float("inf")) for p in paths]
    band = [Window(p, 4) for p in paths]
    gold = [w.reference_minimum() for w in wide]
    modes = ["cpu", "wide", "band4", "band4-compact", "band4-dominance"]
    randomizer = random.Random(19)
    reference_paths = []
    with subprocess.Popen([args.cpu.resolve(), *paths], stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, text=True) as cpu:
        if cpu.stdout.readline().strip() != "ready":
            raise RuntimeError("CPU load failed")
        for rnd in range(6):
            order = modes.copy()
            if rnd:
                randomizer.shuffle(order)
            row = dict(round=rnd, order=order)
            for mode in order:
                if mode == "cpu":
                    cpu.stdin.write("run\n")
                    cpu.stdin.flush()
                    row[mode] = float(cpu.stdout.readline())
                    continue
                windows = wide if mode == "wide" else band
                solver = pruned if mode == "band4-dominance" else gpu
                compact = mode in ("band4-compact", "band4-dominance")
                start = perf_counter()
                answers = [solver.run(w, compact=compact) for w in windows]
                row[mode] = 1000 * (perf_counter() - start)
                hashes = []
                for p, w, answer, expected in zip(paths, windows, answers, gold):
                    path, cost = answer[:2]
                    actual, spaced = w.audit(path)
                    if actual != cost or cost != expected or not spaced:
                        raise ValueError(f"{mode}: cost or spacing mismatch on {p.name}")
                    hashes.append(hashlib.sha256(np.asarray(path, dtype="<u4").tobytes()).hexdigest())
                if reference_paths and hashes != reference_paths:
                    raise ValueError(f"{mode}: recovered paths differ from full readback")
                reference_paths = hashes
            result["samples"].append(row)
            result["path_sha256"] = reference_paths
            checkpoint = args.output.with_suffix(".tmp")
            checkpoint.write_text(json.dumps(result, indent=2) + "\n")
            checkpoint.replace(args.output)
            print(row, flush=True)
        cpu.stdin.close()
        if cpu.wait():
            raise RuntimeError("CPU check failed")


if __name__ == "__main__":
    main()
