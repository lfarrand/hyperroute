# SPDX-License-Identifier: AGPL-3.0-or-later
"""Locate the first unavailable input using the saved queue, tiles and independent CPU rows."""
import argparse
import json
from pathlib import Path
from zipfile import ZipFile

from patch_frontier_evidence import decode_rows, words


def missing_input(raw, device, oracle):
    data = words(raw)
    count, stop, *returned = words(device)
    rows = decode_rows(words(oracle))
    if stop not in (1, 4) or count >= len(rows):
        raise ValueError("expected a spatial exit before the reference prefix ends")
    if decode_rows(tuple(returned)) != rows[:count]:
        raise ValueError("committed prefix differs from the independent reference")
    nx, ny, layers = data[3:6]
    xmin, ymin, xmax, ymax = data[8:12]
    steps, no_tracks, radius, spans, keys = data[20], data[23], data[24], data[25], data[26]
    span_base = 30 + 2 * keys + 72 + 8 * layers
    directory = span_base + 3 * spans + (2 * steps + 1) ** 2
    tile_count = data[15] // 8
    tiles = {tile: i for i, tile in enumerate(data[directory:directory + tile_count])}
    sites = directory + tile_count
    area = 64 * tile_count
    labels = sites + 6 * area
    bx = (nx + 7) // 8

    def tile(x, y):
        return (y // 8) * bx + x // 8

    def slot(x, y):
        return 64 * tiles[tile(x, y)] + 8 * (y % 8) + x % 8

    node = rows[count][0]
    layer, offset = divmod(node, nx * ny)
    y, x = divmod(offset, nx)
    if tile(x, y) not in tiles:
        raise ValueError("next reference minimum is outside the supplied tiles")

    def fault(kind, xx, yy):
        return dict(kind=kind, node=node, x=x, y=y, missing_x=xx, missing_y=yy,
                    missing_tile=tile(xx, yy))

    # A completed relaxation updates the parent of its destination. The
    # interrupted pop can only give other nodes itself as their new parent.
    if stop == 4:
        parents = {row[i]: row[i + 3] for row in rows[:count] for i in range(7, len(row), 6)}
        parent = node
        for _ in range(steps):
            if parent == 0xffffffff:
                break
            level, cell = divmod(parent, nx * ny)
            yy, xx = divmod(cell, nx)
            if tile(xx, yy) not in tiles:
                return fault("parent", xx, yy)
            address = labels + 9 * (level * area + slot(xx, yy))
            parent = parents.get(parent, data[address + 1])
        raise ValueError("parent walk never left resident data")

    # In the device code each in-bounds planar slot is read before any via
    # work. A geometry callback would have returned a distinct stop code.
    if not no_tracks & (1 << layer):
        for dx, dy in ((1, 0), (1, 1), (0, 1), (-1, 1), (-1, 0), (-1, -1), (0, -1), (1, -1)):
            xx, yy = x + dx, y + dy
            if xmin <= xx <= xmax and ymin <= yy <= ymax and tile(xx, yy) not in tiles:
                return fault("planar neighbour", xx, yy)

    occupied = False
    for by in range(max(0, y - radius) // 8, min(ny - 1, y + radius) // 8 + 1):
        for block_x in range(max(0, x - radius) // 8, min(nx - 1, x + radius) // 8 + 1):
            xx, yy = 8 * block_x, 8 * by
            if tile(xx, yy) not in tiles:
                return fault("via block occupancy", xx, yy)
            if data[sites + 6 * slot(xx, yy) + 4]:
                occupied = True
                break
        if occupied:
            break
    if occupied:
        def signed(w):
            return w - 2**32 if w >= 2**31 else w

        for i in range(spans):
            dy, lo, hi = map(signed, data[span_base + 3*i:span_base + 3*i + 3])
            yy = y + dy
            if not 0 <= yy < ny:
                continue
            for xx in range(max(0, x + lo), min(nx - 1, x + hi) + 1):
                if tile(xx, yy) not in tiles:
                    return fault("via disk occupancy", xx, yy)
                if data[16] and data[sites + 6 * slot(xx, yy) + 3]:
                    raise ValueError("hard via was already rejected by a resident cell")
    raise ValueError("no missing slot for recorded spatial exit")


def halo_directory(data):
    """Additional tiles required to cover the via radius around every writable tile."""
    nx, ny, layers = data[3:6]
    steps, radius, spans, keys = data[20], data[24], data[25], data[26]
    bx = (nx + 7) // 8
    offset = 30 + 2 * keys + 72 + 8 * layers + 3 * spans + (2 * steps + 1) ** 2
    resident = set(data[offset:offset + data[15] // 8])
    halo = set()
    for site in resident:
        ty, tx = divmod(site, bx)
        x0, y0 = max(0, 8*tx - radius), max(0, 8*ty - radius)
        x1, y1 = min(nx - 1, 8*tx + 7 + radius), min(ny - 1, 8*ty + 7 + radius)
        halo.update(y * bx + x for y in range(y0//8, y1//8 + 1) for x in range(x0//8, x1//8 + 1))
    halo.difference_update(resident)
    return sorted(halo)


def occupancy_halo(raw):
    """Byte cost of supplying read-only occupancy in all neighbouring via tiles."""
    data = words(raw)
    halo = halo_directory(data)
    layers = data[5]
    # Tile ID, block occupancy word, then all 64 aggregate occupancy words
    # (per-layer counts in a soft-margin search). Pad boundary tiles.
    per_tile = 8 + 64 * 4 * (layers if data[17] and not data[16] else 1)
    return dict(tiles=len(halo), bytes=len(halo) * per_tile)


def collect(root):
    with ZipFile(root / "m4-priority-patch-tiles.zip") as sparse, ZipFile(root / "m4-patch-frontier.zip") as fixed:
        misses, halos = [], []
        for s in json.loads(sparse.read("summary.json"))["samples"]:
            suffix = f"{s['ordinal']}-{s['part']}"
            raw = sparse.read(f"tiles-{suffix}.bin")
            sample = {k: s[k] for k in ("ordinal", "part", "phase", "holdout", "committed")}
            halos.append(sample | occupancy_halo(raw))
            if s["stop"] not in (1, 4):
                continue
            miss = missing_input(raw, sparse.read(f"tiles-{suffix}.device"),
                                 fixed.read(f"capture/patch-{suffix}.oracle"))
            misses.append(sample | miss)
        return dict(first_misses=misses, occupancy_halos=halos)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--archives", type=Path, default=Path(__file__).resolve().parent)
    print(json.dumps(collect(parser.parse_args().archives), indent=2))
