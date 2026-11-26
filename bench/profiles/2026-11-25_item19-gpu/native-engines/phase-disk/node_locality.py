# SPDX-License-Identifier: AGPL-3.0-or-later
"""Compare fixed node layouts on the same ordered slice of each long search."""
import argparse
from array import array
import json
from pathlib import Path
import sys


LAYOUTS = ("layer-major", "stripe-1", "stripe-4", "stripe-16", "stripe-64", "tile-8x8",
           "layer-2x2", "tile-2x2")


def address(node, width, height, layers, layout):
    if layout == "layer-major":
        return node
    layer, site = divmod(node, width * height)
    if layout in ("layer-2x2", "tile-2x2"):
        y, x = divmod(site, width)
        pitch = (width + 1) // 2
        tile = (y // 2) * pitch + x // 2
        group = layer * pitch * ((height + 1) // 2) + tile if layout == "layer-2x2" else tile * layers + layer
        return group * 4 + (y % 2) * 2 + x % 2
    if layout == "tile-8x8":
        y, x = divmod(site, width)
        tile = (y // 8) * ((width + 7) // 8) + x // 8
        return (tile * layers + layer) * 64 + (y % 8) * 8 + x % 8
    stripe = int(layout.removeprefix("stripe-"))
    return (site // stripe * layers + layer) * stripe + site % stripe


def simulate(lines, split, sets, ways):
    """Independently warm and measure a set-associative, exact-LRU node-only model."""
    cache = [{} for _ in range(sets)]
    misses = 0
    for i, line in enumerate(lines):
        bucket = cache[line % sets]
        if line in bucket:
            del bucket[line]
        else:
            misses += i >= split
            if len(bucket) == ways:
                del bucket[next(iter(bucket))]
        bucket[line] = None
    return misses


def analyze(root, holdout=False):
    selected = json.loads((root / "audit/source/node-windows.json").read_bytes())
    log = (root / "audit/checks/video-0-metal.log").read_text().splitlines()
    records = [list(map(int, line.split()[1:])) for line in log if line.startswith("hr_nodes ")]
    traces = [line.split()[1:] for line in log if line.startswith("hr_live_indexed ")]
    if not len(selected) == len(records) == len(traces) == (12 if holdout else 6):
        raise ValueError("incomplete node access traces")
    results = []
    for w, (ordinal, width, height, layers, split, total), trace in zip(selected, records, traces):
        expected = [w["net"], *w["bounds"], w["pops"], w["digest"]]
        if w["ordinal"] != ordinal or trace != list(map(str, expected)) or not 0 < split < total:
            raise ValueError("window identity, ordered key digest or split differs")
        nodes = array("I")
        nodes.frombytes((root / f"nodes-{ordinal}.bin").read_bytes())
        if sys.byteorder != "little":
            nodes.byteswap()
        if nodes.itemsize != 4 or len(nodes) != total or max(nodes) >= width * height * layers:
            raise ValueError("invalid logical node stream")
        row = dict(**w, width=width, height=height, layers=layers, warm_refs=split, measured_refs=total-split, layouts={})
        for layout in (("layer-major", "layer-2x2") if holdout else LAYOUTS):
            # A node is 16 bytes. Every synthetic node array starts at a 64-byte boundary.
            lines = [address(n, width, height, layers, layout) // 4 for n in nodes]
            row["layouts"][layout] = dict(l1=simulate(lines, split, 64, 12),
                                           l2=simulate(lines, split, 2048, 8),
                                           pages_4k=len({line // 64 for line in lines[split:]}))
        results.append(row)
    return results


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("--holdout", action="store_true")
    args = parser.parse_args()
    print(json.dumps(analyze(args.root, args.holdout), indent=2))
