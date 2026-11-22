#!/usr/bin/env python3
"""Plan item 10: a numerical search for a counterexample to the free-disk skip.

The claim (src/router_internal.hpp, free_skip_): on a unit grid, let every cell centre closer
than r to an obstacle be marked, and let the padded disk of a net be the centres within
e + 2m of a cell (m = half a cell's diagonal). If no centre in the disk of either end of a grid
edge AB is marked, no point of the obstacle is closer than r + e to the segment AB, which is
what the exact check asks.

A point obstacle is the worst case: any larger obstacle marks at least the cells each of its
points marks. So the search is over point obstacles Q on a fine lattice (step given below),
for an axis edge and a diagonal edge, and over r and e.

It is a search, not a proof. It finds counterexamples whenever r < m (an obstacle can then sit
between cell centres and mark nothing), which is why the router takes the skip only when every
obstacle was rasterised at r >= m; it finds none for r >= m.

Usage: python3 free_disk_scan.py [draws] [step]     (defaults 300 and 0.02, which takes hours;
       the figures on this folder's page are from `free_disk_scan.py 40 0.03`, about 90 s)
"""
import math
import random
import sys

import numpy as np

M = math.sqrt(2) / 2


def violations(r, e, edge, step, pad=2.0):
    """Points Q that the exact check rejects (closer than r + e to the edge) although neither
    end's disk holds a marked centre. Returns (count, largest shortfall in cells)."""
    radius = e + pad * M
    lim = r + e + 1
    xs = np.arange(-lim, lim + 1, step)
    qx, qy = np.meshgrid(xs, xs)
    vx, vy = edge
    t = np.clip((qx * vx + qy * vy) / (vx * vx + vy * vy), 0, 1)
    dist = np.hypot(qx - t * vx, qy - t * vy)
    rejected = dist < r + e - 1e-6
    k = int(math.ceil(radius)) + 1
    seen = np.zeros_like(rejected)
    for cx in range(-k, k + 2):
        for cy in range(-k, k + 2):
            if math.hypot(cx, cy) <= radius + 1e-9 or math.hypot(cx - vx, cy - vy) <= radius + 1e-9:
                seen |= np.hypot(qx - cx, qy - cy) < r
    bad = rejected & ~seen
    return (int(bad.sum()), float((r + e - dist)[bad].max())) if bad.any() else (0, 0.0)


def main():
    draws = int(sys.argv[1]) if len(sys.argv) > 1 else 300
    step = float(sys.argv[2]) if len(sys.argv) > 2 else 0.02
    random.seed(10)
    below = above = 0
    cases = [(r, e) for r in (M + 1e-3, 0.75, 1.0, 1.5, 2.0, 3.0) for e in (0.0, 0.3, 1.0, 2.1, 5.0, 9.4)]
    cases += [(random.uniform(M + 1e-3, 4.0), random.uniform(0.0, 12.0)) for _ in range(draws)]
    for r, e in cases:
        for edge in ((1, 0), (1, 1)):
            n, worst = violations(r, e, edge, step)
            if n:
                above += 1
                print("COUNTEREXAMPLE r=%.4f e=%.4f edge=%s points=%d shortfall=%.3f cells" % (r, e, edge, n, worst))
    for r in (0.5, 0.6, 0.7):
        for e in (0.3, 2.0):
            n, _ = violations(r, e, (1, 1), step)
            below += 1 if n else 0
    print("r >= m: %d cases, %d with a counterexample" % (2 * len(cases), above))
    print("r < m: 6 cases, %d with a counterexample (expected: all)" % below)
    return 1 if above else 0


if __name__ == "__main__":
    sys.exit(main())
