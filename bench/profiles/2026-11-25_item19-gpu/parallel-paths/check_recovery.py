# SPDX-License-Identifier: AGPL-3.0-or-later
"""Exercise the compact GPU result protocol on boundaries absent from successful captures."""
from pathlib import Path
from tempfile import TemporaryDirectory

import numpy as np

from wavefront import Solver, Window, bits, inf


def capture(path, width, layers, flags, seeds, penalties=(), estimates=()):
    # Track, via and destination costs are all one.
    estimates = estimates or [0] * len(flags)
    graph = [(f, bits(h), bits(1), bits(1)) for f, h in zip(flags, estimates)]
    bends = [0] * 72
    for incoming, outgoing, penalty in penalties:
        bends[8*incoming + outgoing] = bits(penalty)
    height = len(flags) // (width * layers)
    words = [0x46574432, width, height, layers, 0, 0, bits(1), 0, 0xffffffff,
             *bends, *([bits(1)] * (layers * 8)), len(seeds)]
    for node, cost in seeds:
        words.extend((node, bits(cost)))
    words.extend(word for cell in graph for word in cell)
    words.extend((0, 0, 0, 0))
    np.array(words, dtype="<u4").tofile(path)


def main():
    solvers = [Solver(), Solver(dominance=True), Solver(dominance=True, parked=True)]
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
    with TemporaryDirectory() as scratch:
        for name, width, layers, flags, seeds, expected, cost, *penalties in cases:
            path = Path(scratch) / "window.bin"
            capture(path, width, layers, flags, seeds, *penalties)
            window = Window(path, 4)
            assert window.reference_minimum() == cost, name
            for gpu in solvers:
                for compact in (False, True):
                    assert gpu.run(window, compact)[:2] == (expected, cost), name
            if expected:
                assert window.audit(expected) == (cost, True), name
    print(f"{len(cases)} dense and compact recovery cases passed")


if __name__ == "__main__":
    main()
