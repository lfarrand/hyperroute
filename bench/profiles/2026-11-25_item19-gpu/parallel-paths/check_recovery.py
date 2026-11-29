# SPDX-License-Identifier: AGPL-3.0-or-later
"""Exercise the compact GPU result protocol on boundaries absent from successful captures."""
import argparse
from pathlib import Path
import struct
import subprocess
from tempfile import TemporaryDirectory

inf = 0x7f800000


def bits(x):
    return struct.unpack("<I", struct.pack("<f", x))[0]


def capture(path, width, layers, flags, seeds, penalties=(), estimates=(), step=1):
    estimates = estimates or [0] * len(flags)
    graph = [(f, bits(h), bits(1), bits(1)) for f, h in zip(flags, estimates)]
    bends = [0] * 72
    for incoming, outgoing, penalty in penalties:
        bends[8*incoming + outgoing] = bits(penalty)
    height = len(flags) // (width * layers)
    words = [0x46574432, width, height, layers, 0, 0, bits(1), 0, 0xffffffff,
             *bends, *([bits(step)] * (layers * 8)), len(seeds)]
    for node, cost in seeds:
        words.extend((node, bits(cost)))
    words.extend(word for cell in graph for word in cell)
    words.extend((0, 0, 0, 0))
    path.write_bytes(struct.pack(f"<{len(words)}I", *words))


def main():
    parser = argparse.ArgumentParser()
    backend = parser.add_mutually_exclusive_group()
    backend.add_argument("--cpu", type=Path, help="check the resident directional CPU control")
    backend.add_argument("--native", type=Path, help="check the HIP batch solver on all fixtures together")
    parser.add_argument("--seed-bounds", action="store_true", help="also exercise native parallel seed walks")
    parser.add_argument("--preparation", action="store_true", help="also check upfront goal-field lifetime")
    args = parser.parse_args()
    if args.preparation and not args.native:
        parser.error("--preparation requires --native")
    if args.seed_bounds and not args.native:
        parser.error("--seed-bounds requires --native")
    cases = [
        ("charged seed on goal", 1, 1, [256], [(0, 3)], [0], bits(3)),
        ("unreachable", 2, 1, [0, 256], [(0, 0)], [], inf),
        ("equal goals", 3, 1, [256, 17, 256], [(1, 0)], [1, 0], bits(1)),
        ("deferred only route", 4, 1, [1, 1, 1, 256], [(0, 0)], [0, 1, 2, 3],
         bits(3), [], [0, 10, 30, 0]),
        ("costlier arrival saves a bend", 3, 1, [2, 0, 0, 1, 1, 256],
         [(0, 0), (3, 1)], [3, 4, 5], bits(3), [(1, 0, 9)]),
        ("equal via predecessors", 2, 3, [1024, 0, 1024, 0, 513, 256],
         [(0, 2), (2, 2)], [0, 4, 5], bits(4)),
    ]
    if args.cpu:
        cases.extend([
            ("subunit shortcut", 5, 1, [1, 1, 1, 1, 256], [(0, 0), (4, 2)], [0, 1, 2, 3, 4],
             bits(1), [], [], 0.25),
            ("cross float floor guard", 3, 1, [1, 1, 256], [(0, 8388607.5)], [0, 1, 2], bits(8388609)),
            ("no goal", 2, 1, [1, 0], [(0, 0)], [], inf),
        ])
    with TemporaryDirectory() as scratch:
        paths = []
        exe = args.native or args.cpu
        if not exe:
            from wavefront import Solver, Window
            solvers = [Solver(), Solver(dominance=True), Solver(dominance=True, parked=True)]
        for name, width, layers, flags, seeds, expected, cost, *penalties in cases:
            path = Path(scratch) / (name + ".bin")
            paths.append(path)
            capture(path, width, layers, flags, seeds, *penalties)
            if exe:
                continue
            window = Window(path, 4)
            assert window.reference_minimum() == cost, name
            for gpu in solvers:
                for compact in (False, True):
                    assert gpu.run(window, compact)[:2] == (expected, cost), name
            if expected:
                assert window.audit(expected) == (cost, True), name
        if exe:
            modes = ("grouped", "individual", "serial-grouped", "band4", "grouped-hops", "band4-hops", "parked-hops")
            checks = [(mode, cases) for mode in modes]
            checks.extend([("parked-range 1 3", cases[1:4]), ("parked-range 5 1", cases[-1:]),
                           ("geometry-range 0 6", cases), ("geometry-range 2 3", cases[2:5]),
                           ("band-range 0 6", cases)])
            if args.seed_bounds:
                checks.extend([("seed-directed-range 0 6", cases), ("seed-geometry-range 0 6", cases),
                               ("seed-directed-range 1 2", cases[1:3])])
            if args.cpu:
                checks = [(f"{mode} 0 {len(cases)}", cases) for mode in ("cpu-range", "astar-range")]
                checks.extend([("cpu-range 1 3", cases[1:4]), ("astar-range 5 1", cases[5:6])])
            command = [exe.resolve(), *(["--resident"] if args.cpu else []), *paths]
            if args.preparation:
                with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as proc:
                    if not proc.stdout.readline().startswith(f"ready {len(cases)} "):
                        raise ValueError("preparation fixture initialization failed")
                    proc.stdin.write("prepare-fields\n")
                    proc.stdin.flush()
                    status = proc.stdout.readline().split()
                    if len(status) != 3 or status[:2] != ["prepared", str(sum(len(case[3]) for case in cases))]:
                        raise ValueError("wrong prepared cell count")
                    for index in (4, 0, 2, 1, 3, 5):
                        proc.stdin.write(f"prepared-range {index} 1\n")
                        proc.stdin.flush()
                        float(proc.stdout.readline())
                        cost, _, _, _, length, *nodes = map(int, proc.stdout.readline().split())
                        if (cost, length, nodes) != (cases[index][6], len(cases[index][5]), cases[index][5]):
                            raise ValueError(f"wrong prepared path for {cases[index][0]}")
                    proc.stdin.close()
                    if proc.wait(timeout=60):
                        raise RuntimeError("prepared solver failed")
                for prefix in ("", "prepare-fields\nparked-range 0 1\n"):
                    stale = subprocess.run(command, input=prefix + "prepared-range 0 1\n", text=True,
                                           capture_output=True, timeout=60)
                    if not stale.returncode or "goal fields have not been prepared" not in stale.stderr:
                        raise ValueError("unprepared field accepted")
            for mode, expected_cases in checks:
                run = subprocess.run(command, input=mode + "\n", text=True,
                                     capture_output=True, check=True, timeout=60)
                ready, _, *rows = run.stdout.splitlines()
                if not ready.startswith(f"ready {len(cases)} ") or len(rows) != len(expected_cases):
                    raise ValueError("incomplete fixture results")
                for case, row in zip(expected_cases, rows):
                    cost, _, _, _, length, *path = map(int, row.split())
                    if cost != case[6] or path != case[5] or length != len(path):
                        raise ValueError(f"{case[0]} disagrees in {mode}")
    print(f"{len(cases)} recovery cases passed")


if __name__ == "__main__":
    main()
