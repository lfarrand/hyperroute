# SPDX-License-Identifier: AGPL-3.0-or-later
"""Measure default-class cache miss locality by tile from one complete routed board."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import struct


def summarize(raw, report, sizes=(4, 8, 16), certificates=None):
    magic, width, height, layers = struct.unpack_from("<4I", raw)
    cells = width * height * layers
    if magic != 0x31444548 or width != report["grid_nx"] or height != report["grid_ny"] or not cells:
        raise ValueError("wrong grid header")
    bitmap = memoryview(raw)[16:16 + (cells + 7) // 8]
    events = memoryview(raw)[16 + len(bitmap):]
    misses = report["work"]["edge_cache_misses"]
    if len(events) != misses * 12:
        raise ValueError("incomplete cache miss trace")
    if certificates is not None and len(certificates) != misses * 4:
        raise ValueError("incomplete GPU certificates")
    near = sum(bin(v).count("1") for v in bitmap)
    result = []
    owners = Counter()
    for size, directional in ((s, directed) for s in sizes for directed in (False, True)):
        tiles_x = (width + size - 1) // size
        tiles_y = (height + size - 1) // size

        def tile(node):
            row, x = divmod(node, width)
            layer, y = divmod(row, height)
            return (layer * tiles_y + y // size) * tiles_x + x // size

        first = {}
        seen = bytearray(cells)
        unique = repeated = uncached = 0
        future = [0, 0, 0, 0]
        certified = 0
        certified_future = [0, 0, 0, 0]
        for order, (n, flags, owner) in enumerate(struct.iter_unpack("<IIi", events)):
            if n >= cells or flags >= 16 or bool(bitmap[n // 8] & (1 << (n % 8))) != bool(flags & 8):
                raise ValueError("edge location disagrees with input slot map")
            usable = False
            if certificates is not None:
                value, = struct.unpack_from("<i", certificates, 4 * order)
                usable = value != -(1 << 31)
                if usable and value != owner:
                    raise ValueError("GPU owner differs from exact geometry")
                certified += usable
            if size == sizes[0] and not directional:
                owners[owner] += 1
            if not (flags & 8):
                uncached += 1
                continue
            bit = 1 << (flags & 7)
            if seen[n] & bit:
                repeated += 1
                continue
            seen[n] |= bit
            unique += 1
            region = tile(n)
            t = 8 * region + (flags & 7) if directional else region
            if t not in first:
                first[t] = order
            else:
                lag = order - first[t]
                for i, threshold in enumerate((1, 64, 256, 1024)):
                    if lag >= threshold:
                        future[i] += 1
                        certified_future[i] += usable
        possible = 0
        directions_per_region = Counter(t // 8 for t in first) if directional else {}
        for i, byte in enumerate(bitmap):
            while byte:
                bit = byte & -byte
                n = 8 * i + bit.bit_length() - 1
                if n >= cells:
                    raise ValueError("unexpected padding bit")
                region = tile(n)
                if directional:
                    possible += directions_per_region.get(region, 0)
                elif region in first:
                    possible += 8
                byte -= bit
        if not (unique <= possible <= near * 8 and unique - len(first) == future[0]
                and misses == unique + repeated + uncached):
            raise ValueError("inconsistent tile coverage")
        result.append(dict(size=size, directional=directional, submissions_if_unbatched=len(first), possible_slots=possible, unique=unique,
                           repeated=repeated, uncached=uncached, future_by_lag=dict(zip((1,64,256,1024),future))))
        if certificates is not None:
            result[-1].update(certified=certified, certified_future_by_lag=dict(zip((1,64,256,1024),certified_future)))
    return dict(width=width,height=height,layers=layers,near_cells=near,misses=misses,
                owners=dict(sorted(owners.items())),tiles=result,trace_sha256=hashlib.sha256(raw).hexdigest())


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    for name in ("trace","report","output"):
        p.add_argument(name,type=Path)
    p.add_argument("--certificates", type=Path)
    a=p.parse_args()
    a.output.write_text(json.dumps(summarize(a.trace.read_bytes(),json.loads(a.report.read_bytes()),
                                                   certificates=a.certificates.read_bytes() if a.certificates else None),indent=2)+"\n")
