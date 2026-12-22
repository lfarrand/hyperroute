"""Make two local gridless collision replays with KiCad 10's pcbnew Python.

Density counts straight track midpoints per equal-area tile. Tiles need four
segments so we can hold out a connected pair and still keep local obstacles.
Prefer tiles containing vias when at least two such tiles have distinct densities.
Coordinates are integer micrometres relative to the tile origin. A via uses
its largest copper diameter across its physical layer span. All obstacle
IDs are distinct from the held-out IDs, including for translated probes.

This measures capsule overlap only. It omits arcs, pads, pours, edges, holes,
net exemptions, and board-specific DRC rules. A real same-net joint may hit.
"""

import argparse
import hashlib
from collections import Counter, defaultdict
from dataclasses import dataclass
from pathlib import Path
from random import Random


@dataclass(frozen=True)
class Copper:
    uid: str
    net: int
    ax: int
    ay: int
    bx: int
    by: int
    radius: int
    lo: int
    hi: int
    via: bool

    def bounds(self, margin=0):
        r = self.radius + margin
        return (min(self.ax, self.bx) - r, min(self.ay, self.by) - r,
                max(self.ax, self.bx) + r, max(self.ay, self.by) + r)

    def line(self, tag, x, y, extra=0):
        return (f"{tag} {self.ax + x} {self.ay + y} {self.bx + x} {self.by + y} "
                f"{self.radius + extra} {self.lo} {self.hi}\n")


def read_board(path):
    import pcbnew

    board = pcbnew.LoadBoard(str(path))
    stack = list(board.GetEnabledLayers().CuStack())
    copper = []
    omitted = Counter()
    for track in board.GetTracks():
        via = isinstance(track, pcbnew.PCB_VIA)
        if via:
            lo, hi = sorted((stack.index(track.TopLayer()), stack.index(track.BottomLayer())))
            width = max(track.GetWidth(layer) for layer in stack[lo:hi + 1])
        elif type(track) is pcbnew.PCB_TRACK:
            lo = hi = stack.index(track.GetLayer())
            width = track.GetWidth()
        else:
            omitted[type(track).__name__] += 1
            continue
        start, end = track.GetStart(), track.GetEnd()
        # Round coordinates to nearest um. Round the copper radius up.
        xy = [(v + 500) // 1000 for v in (start.x, start.y, end.x, end.y)]
        copper.append(Copper(track.m_Uuid.AsString(), track.GetNetCode(), *xy,
                             (width + 1999) // 2000, lo, hi, via))
    if len({c.uid for c in copper}) != len(copper):
        raise ValueError("duplicate track or via ID")
    copper.sort(key=lambda c: (c.ax, c.ay, c.bx, c.by, c.lo, c.hi, c.radius, c.net, c.uid))
    return copper, omitted, [board.GetLayerName(layer) for layer in stack]


def choose_windows(copper, size):
    tiles = defaultdict(list)
    for c in copper:
        tile = ((c.ax + c.bx) // (2 * size), (c.ay + c.by) // (2 * size))
        tiles[tile].append(c)
    eligible = []
    for tile, items in tiles.items():
        tracks = sum(not c.via for c in items)
        if tracks >= 4:
            eligible.append((tracks, tile, items))
    eligible.sort(key=lambda row: row[:2])
    mixed = [row for row in eligible if any(c.via for c in row[2])]
    if mixed and mixed[0][0] < mixed[-1][0]:
        eligible = mixed
    if not eligible or eligible[0][0] == eligible[-1][0]:
        raise ValueError("need two tiles with different track densities and >=4 segments each")
    return eligible[0], eligible[-1]


def held_out(items):
    tracks = [c for c in items if not c.via]
    ends = {}
    pair = []
    for c in tracks:
        keys = {(c.net, c.lo, x, y) for x, y in ((c.ax, c.ay), (c.bx, c.by))}
        matches = [ends[k] for k in sorted(keys) if k in ends]
        if c.net > 0 and matches:
            pair = [matches[0], c]
            break
        ends.update(dict.fromkeys(keys, c))
    seeds = list(pair)
    vias = [c for c in items if c.via]
    if vias:
        seeds.append(vias[0])
    # Include one of each five additional sources, keeping the pair adjacent.
    used = {c.uid for c in seeds}
    seeds.extend(c for c in items[::5] if c.uid not in used)
    if not any(not c.via for c in seeds):
        seeds.append(tracks[0])
    return seeds, bool(pair)


def obstacles(copper, seeds, margin):
    # Include anything that can reach any translated seed, even across tiles.
    boxes = [c.bounds(margin) for c in seeds]
    x0, y0 = min(b[0] for b in boxes), min(b[1] for b in boxes)
    x1, y1 = max(b[2] for b in boxes), max(b[3] for b in boxes)
    skip = {c.uid for c in seeds}
    result = []
    for c in copper:
        a, b, d, e = c.bounds()
        if c.uid not in skip and a <= x1 and b <= y1 and d >= x0 and e >= y0:
            result.append(c)
    return result


def write_replay(path, window, copper, args, provenance):
    density, (tx, ty), items = window
    ox, oy = tx * args.window_um, ty * args.window_um
    seeds, joint = held_out(items)
    shift = max(1, args.window_um // 4)
    fixed = obstacles(copper, seeds, shift + args.clearance_um)
    if not fixed:
        raise ValueError("window has no obstacles within probe range")
    kind = lambda items: sum(c.via for c in items)
    info = (f"origin_um={ox},{oy} size_um={args.window_um} track_midpoints={density} "
            f"held_out={len(seeds)} held_out_vias={kind(seeds)} connected_pair={int(joint)} "
            f"obstacles={len(fixed)} obstacle_vias={kind(fixed)} queries={args.queries} "
            f"clearance_um={args.clearance_um} max_shift_um={shift}")
    rng = Random(0)
    with path.open("w", encoding="utf-8", newline="\n") as out:
        out.write(f"# {provenance}\n# {info}\n")
        for c in fixed:
            out.write(c.line("O", -ox, -oy))
        for i in range(args.queries):
            j = i % len(seeds)
            if j == 0:
                # The first pass replays the original geometry. Each later
                # pass shifts the full set, preserving connected track pairs.
                dx, dy = (0, 0) if i == 0 else (rng.randint(-shift, shift), rng.randint(-shift, shift))
            out.write(seeds[j].line("Q", dx - ox, dy - oy, args.clearance_um))
    return info


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("board", type=Path)
    parser.add_argument("--sparse", required=True, type=Path)
    parser.add_argument("--dense", required=True, type=Path)
    parser.add_argument("--queries", type=int, default=4096)
    parser.add_argument("--window-um", type=int, default=10000)
    parser.add_argument("--clearance-um", type=int, default=150)
    args = parser.parse_args()
    if len({p.resolve() for p in (args.board, args.sparse, args.dense)}) != 3:
        parser.error("board and output paths must differ")
    if args.queries <= 0 or args.window_um <= 0 or args.clearance_um < 0:
        parser.error("queries and window size must be positive and clearance nonnegative")
    try:
        digest = hashlib.sha256(args.board.read_bytes()).hexdigest()
        copper, omitted, layers = read_board(args.board)
        meta = (f"board={args.board.name} sha256={digest} stack={','.join(layers)} "
                f"omitted_track_types={dict(omitted)}")
        windows = choose_windows(copper, args.window_um)
        for path, window in zip((args.sparse, args.dense), windows):
            print(path, write_replay(path, window, copper, args, meta))
    except (ImportError, OSError, ValueError) as exc:
        parser.exit(1, f"{exc}\n")


if __name__ == "__main__":
    main()
