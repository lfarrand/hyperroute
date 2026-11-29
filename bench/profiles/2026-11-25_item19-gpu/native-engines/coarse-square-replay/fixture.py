# SPDX-License-Identifier: AGPL-3.0-or-later
"""Two synthetic nine-square packets covering partial SIMD groups and masked cells."""
from pathlib import Path
from struct import pack, unpack
import sys


def bits(x):
    return unpack("<I", pack("<f", x))[0]


def write(out, hard):
    rows = []
    for i in range(9):
        lane = (2 * i + 7) % 16
        m = 1 << lane
        active = 0 if i == 0 else m
        term = m if i == 1 else 0
        static = [0xffffffe] * 16
        occ = [55] * 16
        hist = [bits(9)] * 16
        static[lane] = (0x10000008 if i in (1, 2) else 7 if i == 3 else 8 if i == 4 else 0xfffffff)
        occ[lane] = 0 if i < 6 else i
        hist[lane] = bits(0 if i < 7 else 2)
        expected = float("inf") if i in (0, 2, 4) or (hard and i >= 6) else (
            (1.0 if i < 7 else 3.0) * (1 if hard else 1.0 + 0.5 * occ[lane]))
        rows.append([0, i, 0, active, term, bits(expected), *static, *occ, *hist])
    with out.open("xb") as f:
        f.write(pack("<11I", 0x51535248, 1, 0, 7, hard, bits(0.5), 0, 0, 35, 3, 1))
        for row in rows:
            f.write(pack("<54I", *row))


if __name__ == "__main__":
    for mode in (0, 1):
        write(Path(sys.argv[1]) / f"fixture-{mode}.bin", mode)
