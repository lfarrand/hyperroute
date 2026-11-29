# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check every recovered native path, including every timed trial, against its qualified capture."""
import argparse
import hashlib
from collections import Counter
from contextlib import ExitStack
from itertools import groupby
import json
import math
from pathlib import Path
import random
import struct
import subprocess
import sys


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def first_pass_groups(paths):
    # The first-pass recorder saves only the first eligible window per net.
    identities = set()
    layout = []
    for i, path in enumerate(paths):
        with path.open("rb") as capture:
            magic, _, _, _, batch, net = struct.unpack("<6I", capture.read(24))
        if magic != 0x46574431 or not batch or (batch, net) in identities:
            raise ValueError(f"missing first-pass batch identity or repeated net in {path}")
        identities.add((batch, net))
        layout.append((batch, net, i))
    layout.sort()
    groups = [(batch, len(list(members))) for batch, members in groupby(layout, key=lambda item: item[0])]
    return [i for _, _, i in layout], groups


def weighted_groups(paths, sidecar):
    # Each net's requests form a chain. Distinct concurrent nets in the same
    # run_batch can present at most one next request each before resuming.
    index = {path.name: i for i, path in enumerate(paths)}
    rows = sidecar.read_text().splitlines()
    if len(rows) != len(index):
        raise ValueError("weighted batch log and reference count differ")
    seen_per_net = Counter()
    layout = []
    for ordinal, row in enumerate(rows, 1):
        sample, phase, batch_id, net_id, concurrent = row.split("\t")
        batch, net = int(batch_id), int(net_id)
        i = index[f"w-{ordinal}.bin"]
        with paths[i].open("rb") as capture:
            magic, _, _, _, _, saved_net = struct.unpack("<6I", capture.read(24))
        if (int(sample) != ordinal or magic != 0x46574432 or saved_net != net
                or phase not in ("negotiate 2", "negotiate 3") or batch < 1 or concurrent not in ("0", "1")):
            raise ValueError(f"invalid batch metadata for {paths[i]}")
        if concurrent == "1":
            key = (batch, 0, seen_per_net[batch, net])
            seen_per_net[batch, net] += 1
        else:
            key = (batch, 1, ordinal)
        layout.append((key, i))
    layout.sort()
    groups = [(key, len(list(members))) for key, members in groupby(layout, key=lambda item: item[0])]
    return [i for _, i in layout], groups


def read_submission(proc, command, refs):
    proc.stdin.write(command + "\n")
    proc.stdin.flush()
    elapsed = float(proc.stdout.readline())
    if not math.isfinite(elapsed) or elapsed < 0:
        raise ValueError(f"invalid native timing {elapsed}")
    windows = []
    for ref in refs:
        cost, rounds, cells, offers, size, *path = map(int, proc.stdout.readline().split())
        digest = hashlib.sha256(struct.pack(f"<{len(path)}I", *path)).hexdigest()
        if cost != ref["gpu_cost_bits"] or len(path) != size or digest != ref["path_sha256"]:
            raise ValueError(f"{ref['file']} {command} cost {cost} path {digest} length {size}")
        windows.append(dict(rounds=rounds, cells=cells, offers=offers, length=size, cost_bits=cost,
                            path_sha256=digest))
    return elapsed, windows


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("exe", type=Path)
    parser.add_argument("inputs", type=Path)
    parser.add_argument("reference", type=Path)
    parser.add_argument("journal", type=Path)
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--compare-parked", action="store_true", help="compare grouped search, rescanning and parking deferred headings")
    group.add_argument("--compare-hops", action="store_true", help="compare grouping, a priority band, a reverse move bound and both")
    group.add_argument("--compare-capture-batches", action="store_true",
                       help="return parked paths per window, per captured group, or once for all")
    group.add_argument("--compare-window-bounds", action="store_true",
                       help="compare parked search with directed, geometric and no bound at captured group sizes")
    group.add_argument("--compare-preparation", action="store_true",
                       help="compare on-demand geometry with one paid field batch before the captured submissions")
    group.add_argument("--compare-seed-bounds", action="store_true",
                       help="compare each hop bound with and without parallel seed walks")
    group.add_argument("--compare-cpu", type=Path, metavar="ORACLE", help="compare one CPU worker with HIP at captured group boundaries")
    parser.add_argument("--gpu-bound", choices=("directed", "geometric", "band-only"),
                        help="parked HIP solver to use with --compare-cpu")
    parser.add_argument("--weighted-batches", type=Path, help="weighted capture batch log for the grouping screen")
    args = parser.parse_args()
    if bool(args.compare_cpu) != bool(args.gpu_bound):
        parser.error("--compare-cpu and --gpu-bound must be supplied together")
    compare_groups = args.compare_capture_batches or args.compare_window_bounds or args.compare_seed_bounds or args.compare_preparation or args.compare_cpu
    if args.weighted_batches and not compare_groups:
        parser.error("--weighted-batches requires a captured grouping screen")
    refs = json.loads(args.reference.read_text())["rows"]
    paths = [args.inputs / r["file"] for r in refs]
    if not refs or len(set(paths)) != len(paths):
        parser.error("empty or duplicate captures")
    for path, r in zip(paths, refs):
        if sha(path) != r["sha256"] or not r["gpu_spacing"]:
            raise ValueError(f"unqualified capture {path}")
    captures = {}
    if compare_groups:
        order, groups = (weighted_groups(paths, args.weighted_batches) if args.weighted_batches
                         else first_pass_groups(paths))
        paths = [paths[i] for i in order]
        refs = [refs[i] for i in order]
        captures = dict(batch_sizes=groups)
        if args.weighted_batches:
            captures["batch_log_sha256"] = sha(args.weighted_batches)
    fixtures = [sys.executable, Path(__file__).with_name("check_recovery.py"), "--native", args.exe]
    if args.compare_seed_bounds:
        fixtures.append("--seed-bounds")
    if args.compare_preparation:
        fixtures.append("--preparation")
    subprocess.run(fixtures, check=True)
    if args.compare_cpu:
        subprocess.run([sys.executable, Path(__file__).with_name("check_recovery.py"), "--cpu", args.compare_cpu], check=True)
        captures.update(cpu_executable=sha(args.compare_cpu), gpu_bound=args.gpu_bound)
    rng = random.Random(19)
    with args.journal.open("x") as log, ExitStack() as processes:
        def open_solver(command):
            solver = processes.enter_context(subprocess.Popen([*command, *paths], stdin=subprocess.PIPE,
                                                             stdout=subprocess.PIPE, text=True))
            processes.callback(solver.stdin.close)
            return solver

        proc = open_solver([args.exe.resolve()])
        if args.compare_cpu:
            cpu = open_solver([args.compare_cpu.resolve(), "--resident"])
            if cpu.stdout.readline().strip() != f"ready {len(refs)} CPU directional Dijkstra":
                raise RuntimeError("CPU solver initialization failed")
        ready = proc.stdout.readline().strip().split(maxsplit=2)
        if len(ready) != 3 or ready[:2] != ["ready", str(len(refs))]:
            raise RuntimeError("native solver initialization failed")
        print(json.dumps(dict(device=ready[2], executable=sha(args.exe), reference=sha(args.reference),
                              files=[p.name for p in paths], **captures)), file=log, flush=True)
        if args.compare_window_bounds or args.compare_seed_bounds or args.compare_preparation or args.gpu_bound == "geometric":
            proc.stdin.write("verify-goal-field\n")
            proc.stdin.flush()
            expected = sum(ref["cells"] for ref in refs)
            if proc.stdout.readline().strip() != f"verified {expected}":
                raise ValueError("incomplete GPU goal-field verification")
            print(json.dumps(dict(verified_goal_cells=expected)), file=log, flush=True)
        for rnd in range(6):
            modes = (["grouped", "band4", "grouped-hops", "band4-hops"] if args.compare_hops
                     else ["individual", "grouped", "serial-grouped"])
            if args.compare_parked:
                modes = ["grouped", "band4-hops", "parked-hops"]
            if args.compare_capture_batches:
                modes = ["single", "recorded", "aggregate"]
            if args.compare_window_bounds:
                modes = ["directed", "geometric", "band-only"]
            if args.compare_preparation:
                modes = ["geometric", "prepared"]
            if args.compare_seed_bounds:
                modes = ["directed", "seed-directed", "geometric", "seed-geometric"]
            if args.compare_cpu:
                modes = ["cpu", "cpu-astar", args.gpu_bound]
            if rnd:
                rng.shuffle(modes)
            for mode in modes:
                if not compare_groups:
                    ms, windows = read_submission(proc, mode, refs)
                    row = dict(ms=ms, windows=windows)
                else:
                    sizes = [n for _, n in groups]
                    if mode == "single":
                        sizes = [1] * len(refs)
                    elif mode == "aggregate":
                        sizes = [len(refs)]
                    commands = {"geometric": "geometry-range", "band-only": "band-range", "cpu": "cpu-range",
                                "cpu-astar": "astar-range", "seed-directed": "seed-directed-range",
                                "seed-geometric": "seed-geometry-range"}
                    command = commands.get(mode, "parked-range")
                    preparation = 0.0
                    if mode == "prepared":
                        proc.stdin.write("prepare-fields\n")
                        proc.stdin.flush()
                        result = proc.stdout.readline().split()
                        if len(result) != 3 or result[:2] != ["prepared", str(expected)]:
                            raise ValueError("incomplete upfront geometry preparation")
                        preparation = float(result[2])
                        if not math.isfinite(preparation) or preparation <= 0:
                            raise ValueError("invalid upfront preparation timing")
                        command = "prepared-range"
                    start = 0
                    timings, windows = [], []
                    for size in sizes:
                        solver = cpu if mode.startswith("cpu") else proc
                        ms, part = read_submission(solver, f"{command} {start} {size}", refs[start:start+size])
                        if mode.startswith("cpu"):
                            for row in part:
                                row["heap_pops"] = row.pop("rounds")
                                row["settled"] = row.pop("cells")
                        timings.append(ms)
                        windows.extend(part)
                        start += size
                    row = dict(ms=sum(timings) + preparation, submission_ms=timings, windows=windows)
                    if args.compare_preparation:
                        row["preparation_ms"] = preparation
                print(json.dumps(dict(round=rnd, mode=mode, **row)), file=log, flush=True)

        for solver in ([proc, cpu] if args.compare_cpu else [proc]):
            solver.stdin.close()
            if solver.wait():
                raise RuntimeError("solver failed")



if __name__ == "__main__":
    main()
