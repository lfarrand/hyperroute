# SPDX-License-Identifier: AGPL-3.0-or-later
"""Count useful and excess outputs of issuing a whole aligned tile at first demand."""
import argparse
import json
from pathlib import Path
import struct

SIZES = {161: 122, 530: 542, 540: 8266, 560: 1926, 1121: 8192, 1164: 2060}


def grouped(cells, side, capacity):
    # Issue after serving the triggering request on the CPU. A partial tail has no later use.
    pending = set()
    issued = {}
    dispatches = 0
    leads = []
    for index, (layer, x, y) in enumerate(cells):
        tile = (layer, x // side, y // side)
        if tile in issued:
            leads.append(index - issued[tile])
        else:
            pending.add(tile)
            if len(pending) == capacity:
                issued.update(dict.fromkeys(pending, index))
                pending.clear()
                dispatches += 1
    return dict(dispatches=dispatches, unissued_tail_tiles=len(pending),
                at_least_requests_since_submission={lag: sum(lead >= lag for lead in leads)
                                                    for lag in (1, 4, 16, 64, 256, 1024)})


def analyze(path):
    raw = path.read_bytes()
    magic, version, build, net, hard, pressure, x0, y0, x1, y1, layers = struct.unpack_from("<11I", raw)
    if (magic, version) != (0x51535248, 1) or build not in SIZES:
        raise ValueError("unrecognized capture")
    cells = [r[:3] for r in struct.iter_unpack("<54I", raw[44:])]
    if len(cells) != SIZES[build] or len(set(cells)) != len(cells):
        raise ValueError("coarse demand differs from the verified build")
    x0, y0, x1, y1 = x0 // 4, y0 // 4, x1 // 4, y1 // 4
    if any(l >= layers or not x0 <= x <= x1 or not y0 <= y <= y1 for l, x, y in cells):
        raise ValueError("square outside original window")
    totals = {}
    for side in (1, 2, 4, 8):
        tiles = {}
        leads = []
        for index, (layer, x, y) in enumerate(cells):
            tile = (layer, x // side, y // side)
            first = tiles.setdefault(tile, index)
            leads.append(index - first)
        outputs = sum((min((tx+1)*side-1, x1)-max(tx*side, x0)+1) *
                      (min((ty+1)*side-1, y1)-max(ty*side, y0)+1) for _, tx, ty in tiles)
        totals[side] = dict(tiles=len(tiles), outputs=outputs, requested=len(cells),
                            later_requests_in_issued_tiles=len(cells)-len(tiles),
                            at_least_requests_since_issue={lag: sum(lead >= lag for lead in leads)
                                                          for lag in (1, 4, 16, 64, 256, 1024)})
    return dict(build=build, hard=bool(hard), window_squares=layers*(x1-x0+1)*(y1-y0+1), sides=totals,
                grouped_four_by_four={capacity: grouped(cells, 4, capacity) for capacity in (1, 4, 16, 64)})


if __name__ == "__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("captures", type=Path, nargs="+")
    print(json.dumps([analyze(path) for path in p.parse_args().captures], indent=2))
