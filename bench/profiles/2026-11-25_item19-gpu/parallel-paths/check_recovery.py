# SPDX-License-Identifier: AGPL-3.0-or-later
"""Exercise the compact GPU result protocol on boundaries absent from successful captures."""
from pathlib import Path
from tempfile import TemporaryDirectory

import numpy as np

from wavefront import Solver, Window, bits, inf


def capture(path, width, layers, flags, seeds):
    # One row per layer. Track, via and destination costs are all one.
    graph = [(f, 0, bits(1), bits(1)) for f in flags]
    words = [0x46574432, width, 1, layers, 0, 0, bits(1), 0, 0xffffffff,
             *([0] * 72), *([bits(1)] * (layers * 8)), len(seeds)]
    for node, cost in seeds:
        words.extend((node, bits(cost)))
    words.extend(word for cell in graph for word in cell)
    words.extend((0, 0, 0, 0))
    np.array(words, dtype="<u4").tofile(path)


def main():
    gpu = Solver()
    cases = [
        ("charged seed on goal", 1, 1, [256], [(0, 3)], [0], bits(3)),
        ("unreachable", 2, 1, [0, 256], [(0, 0)], [], inf),
        ("equal goals", 3, 1, [256, 17, 256], [(1, 0)], [1, 0], bits(1)),
        ("equal via predecessors", 2, 3, [1024, 0, 1024, 0, 513, 256],
         [(0, 2), (2, 2)], [0, 4, 5], bits(4)),
    ]
    with TemporaryDirectory() as scratch:
        for name, width, layers, flags, seeds, expected, cost in cases:
            path = Path(scratch) / "window.bin"
            capture(path, width, layers, flags, seeds)
            window = Window(path, 4)
            assert window.reference_minimum() == cost, name
            for compact in (False, True):
                assert gpu.run(window, compact)[:2] == (expected, cost), name
                if expected:
                    assert window.audit(expected) == (cost, True), name
    print(f"{len(cases)} dense and compact recovery cases passed")


if __name__ == "__main__":
    main()
