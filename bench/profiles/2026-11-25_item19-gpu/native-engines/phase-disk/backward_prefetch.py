# SPDX-License-Identifier: AGPL-3.0-or-later
"""Price causal spatial prefetch from the ordered keys already in the backward heap."""
import csv
from hashlib import sha256
import struct
from heapq import nsmallest
import json
from zipfile import ZipFile

from backward_global_evidence import ROOT, WINDOWS, keys, replay
from block_dictionary import pinned
from corner_batch_bound import as_csv


class Prefetch:
    def __init__(self, heap, ahead, radius):
        self.heap = heap
        self.ahead = ahead
        self.radius = radius
        self.vertices = set()
        self.squares = set()
        self.occupancy = set()
        self.visits = self.settled = 0
        self.rows = []

    def visit(self, entry, stale, cfg):
        _, node = entry
        width, height = cfg[5], cfg[23]
        x0, y0, x1, y1 = cfg[6:10]

        def xy(n):
            return n % width, n // width % height

        def squares_at(x, y):
            return ((i, j) for j in range(max(y-1, y0), min(y, y1)+1)
                    for i in range(max(x-1, x0), min(x, x1)+1))

        def covered(x, y, need_squares):
            return (x, y) in self.vertices and (
                not need_squares or all(site in self.squares for site in squares_at(x, y)))

        x, y = xy(node)
        if not covered(x, y, not stale):
            # replay has removed just the current key. No offers from its expansion exist yet.
            sizes = [len(s) for s in (self.vertices, self.squares, self.occupancy)]
            candidates = [entry] + nsmallest(self.ahead, self.heap)
            rank = b"".join(struct.pack("<2I", n, key) for key, n in candidates)
            rectangles = bytearray()
            regions = 0
            for i, (_, candidate) in enumerate(candidates):
                cx, cy = xy(candidate)
                if i and covered(cx, cy, True):
                    continue
                # The required miss retains the established radius-four shape. Speculative
                # operands use their own radius. Clip all layers to the same build bounds.
                radius = self.radius if i else 4
                left = max(x0, 2*(cx//2-radius))
                top = max(y0, 2*(cy//2-radius))
                right = min(x1+1, 2*(cx//2+radius+1))
                bottom = min(y1+1, 2*(cy//2+radius+1))
                def load(table, l, t, r, b):
                    table.update((col, row) for row in range(t, b) for col in range(l, r))
                load(self.vertices, left, top, right+1, bottom+1)
                load(self.squares, left, top, right, bottom)
                halo = (cfg[18]-1)//2
                load(self.occupancy, max(0, 4*left-halo), max(0, 4*top-halo),
                     min(3445, 4*right+halo), min(1181, 4*bottom+halo))
                regions += 1
                rectangles.extend(struct.pack("<4I", left, top, right-left, bottom-top))
            if not covered(x, y, not stale):
                raise ValueError("refill failed to cover its live minimum")
            v, s, o = [len(t)-old for t, old in zip(
                (self.vertices, self.squares, self.occupancy), sizes, strict=True)]
            layers = cfg[4]
            self.rows.append(dict(dispatch=len(self.rows)+1, settled_before=self.settled, raw_keys_before=self.visits,
                                  rank_sha256=sha256(rank).hexdigest(), regions_sha256=sha256(rectangles).hexdigest(),
                                  current_node=node, stale=int(stale), scanned=len(candidates), regions=regions,
                                  new_vertices=v, new_squares=s, new_occupancy=o,
                                  # Includes all field records, before packing, excluding validity/configuration.
                                  spatial_bytes=v*20*layers + s*(32*layers+16*12*(layers+1)) + o*2))
        self.visits += 1
        self.settled += int(not stale)


def study():
    result = []
    with ZipFile(ROOT/"m4-backward-global-queue.zip") as archive:
        pins = json.loads(archive.read("archive-sha256.json"))
        previous = list(csv.DictReader(pinned(archive, pins, "prefixes.csv").decode().splitlines()))
        for build, window in WINDOWS.items():
            heap = keys(pinned(archive, pins, f"global-{build}-initial.bin"))
            caches = [Prefetch(heap, ahead, radius) for ahead, radius in (
                (0, 4), (16, 1), (64, 1), (256, 1), (16, 4), (64, 4), (256, 4))]
            class Observers:
                def visit(self, node, stale, cfg):
                    for cache in caches:
                        cache.visit(node, stale, cfg)
            for row in previous:
                if int(row["build"]) == build:
                    name = f"global-{build}-part-{row['dispatch']}.bin"
                    pushes, retired = replay(heap, pinned(archive, pins, name), int(row["start"]), Observers())
                    if (pushes, retired) != (int(row["pushes"]), int(row["stale_pops"])):
                        raise ValueError("ordered heap work differs")
            if sorted(heap) != keys(pinned(archive, pins, f"global-{build}-final.bin")):
                raise ValueError("final pending key multiset differs")
            for cache in caches:
                if cache.settled != 256:
                    raise ValueError("incomplete settlement sequence")
                for i, row in enumerate(cache.rows):
                    end = cache.rows[i+1]["settled_before"] if i+1 < len(cache.rows) else cache.settled
                    result.append(dict(window=window, ahead=cache.ahead, radius=cache.radius, **row,
                                       settled=end-row["settled_before"]))
    return result


if __name__ == "__main__":
    print(as_csv(study()), end="")
