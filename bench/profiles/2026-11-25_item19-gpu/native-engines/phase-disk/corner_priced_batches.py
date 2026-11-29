# SPDX-License-Identifier: AGPL-3.0-or-later
"""Use observed binary32 planar prices and optimistic via offers to bound exact backward batches."""
import csv
from collections import defaultdict
import hashlib
import json
import math
import struct
import sys
from zipfile import ZipFile

from corner_batch_bound import ROOT, activation_trace, as_csv, block_time, clock_trials, verified_trace


def f32(value):
    return struct.unpack("<f", struct.pack("<f", value))[0]


def partition(producers, width):
    start = 0
    sizes = []
    for i, available_after in enumerate(producers):
        if available_after >= i:
            raise ValueError("settlement has no earlier matching offer")
        if available_after >= start or i-start >= width:
            sizes.append(i-start)
            start = i
    if producers:
        sizes.append(len(producers)-start)
    return sizes


def earliest_producers(capture, trace):
    header, goal_bytes, corner_bytes = trace
    magic, version, _, net, hard, pressure, x0, y0, x1, y1, layers = struct.unpack_from("<11I", capture)
    if ((magic, version, layers) != (0x51535248, 1, 4)
            or (net, x0, y0, x1, y1, hard, pressure) != (*header[:5], header[6] & 1, header[7])):
        raise ValueError("square prices and settlement trace refer to different builds")
    nx, ny = 3445, 1181
    vx, vy = (nx+3)//4+1, (ny+3)//4+1
    plane = vx*vy
    squares = {}
    for row in struct.iter_unpack("<54I", capture[44:]):
        key = row[:3]
        if key in squares:
            raise ValueError("duplicate demanded square")
        value = struct.unpack("<f", struct.pack("<I", row[5]))[0]
        if not value >= 1:
            raise ValueError("invalid track price")
        squares[key] = value

    offers = {}
    for goal, in struct.iter_unpack("<I", goal_bytes):
        l, cell = divmod(goal, nx*ny)
        y, x = divmod(cell, nx)
        if x0 <= x <= x1 and y0 <= y <= y1:
            base = l*plane + y//4*vx + x//4
            for offset in (0, 1, vx, vx+1):
                offers[base+offset, 0.0] = -1

    pops = list(struct.iter_unpack("<If", corner_bytes))
    observed = defaultdict(set)
    for v, cost in pops:
        observed[v].add(cost)
    producers = []
    for index, (v, cost) in enumerate(pops):
        if (v,cost) not in offers:
            raise ValueError(f"no matching planar, seed or optimistic via offer at pop {index}")
        producers.append(offers[v,cost])
        layer, local = divmod(v, plane)
        y, x = divmod(local, vx)
        # Via prices were not captured. Admit every nonnegative price on every other layer.
        for dest_layer in range(layers):
            if dest_layer != layer:
                dest = dest_layer*plane + local
                for target in observed.get(dest, ()):
                    if cost <= target:
                        offers.setdefault((dest,target), index)
        if header[5] & (1 << layer):
            continue
        for sy in range(max(y0//4,y-1), min(y1//4,y)+1):
            for sx in range(max(x0//4,x-1), min(x1//4,x)+1):
                price = squares[layer, sx, sy]
                if not math.isfinite(price):
                    continue
                bw = min(x1,4*sx+3)-max(x0,4*sx)+1
                bh = min(y1,4*sy+3)-max(y0,4*sy)+1
                dx = 1 if x == sx else -1
                dy = vx if y == sy else -vx
                # Default direction penalty is zero. Match coarse_diag_len_dir and disabled contraction.
                diagonal = f32(f32(abs(bw-bh) + f32((min(bw,bh)-1)*f32(math.sqrt(2)))) + 1)
                for dest, length in ((v+dx,bw), (v+dy,bh), (v+dx+dy,diagonal)):
                    target = f32(cost + f32(length*price))
                    if target in observed.get(dest, ()):
                        offers.setdefault((dest,target), index)
    return producers


def study():
    with ZipFile(ROOT / "m4-corner-via-offers.zip") as archive:
        phases = json.loads(archive.read("counts.json"))
    with ZipFile(ROOT.parent / "field-profile/m4-distance-comparison.zip") as archive:
        expected = json.loads(archive.read("comparison.json"))["rows"]
    with ZipFile(ROOT.parent / "coarse-square-replay/video-squares.zip") as archive:
        pins = json.loads(archive.read("inputs.json"))
        captures = {}
        for name in archive.namelist():
            if name.startswith("captures/"):
                data = archive.read(name)
                if hashlib.sha256(data).hexdigest() != pins[name.removeprefix("captures/")]:
                    raise ValueError("square capture digest differs")
                build = struct.unpack_from("<I", data, 8)[0]
                if name != f"captures/build-{build}.bin":
                    raise ValueError("square build label differs")
                captures[build] = data
    traces = verified_trace(None, expected, phases["matched_corner_trace_sha256"], captures)
    raw = list(csv.DictReader((ROOT / "corner-batch-bound.csv").read_text().splitlines()))
    result = []
    for build, data in sorted(captures.items()):
        producers = earliest_producers(data, traces[build])
        row = raw[build-1]
        if int(row["settled"]) != len(producers) or int(row["window"]) != phases["builds"][build-1]["window"]:
            raise ValueError("corner build or count differs")
        limited = partition(producers, 32)
        unlimited = partition(producers, len(producers))
        if len(limited) < int(row["batches_32"]) or len(unlimited) < int(row["batches_unlimited"]):
            raise ValueError("exact prices relaxed a dependency")
        result.append(dict(build=build, window=row["window"], phase=row["phase"], settled=len(producers),
                           track_squares=(len(data)-44)//216, geometry_batches_32=row["batches_32"],
                           priced_batches_32=len(limited), full_32=limited.count(32), singleton_32=limited.count(1),
                           geometry_batches_unlimited=row["batches_unlimited"], priced_batches_unlimited=len(unlimited)))
    return result


def measured_windows(rows):
    modes, calls = activation_trace()
    results = []
    for trial, records in clock_trials():
        for row in rows:
            i = int(row["window"])
            counts = [expanded for _, fine, _, expanded in calls[i] if not fine]
            if counts != [row["settled"]] or modes[i]["phase"] != row["phase"]:
                raise ValueError("clock does not isolate the selected build")
            ns = block_time(calls[i], records[i])
            if not ns:
                raise ValueError("block stage has no independent time")
            results.append(dict(build=row["build"], window=i, **trial, block_ns=ns, min_batches=row["priced_batches_32"],
                                ns_per_batch_at_2x=ns/(2*row["priced_batches_32"])))
    return results


if __name__ == "__main__":
    rows = study()
    if sys.argv[1:] == ["--clocks"]:
        rows = measured_windows(rows)
    elif sys.argv[1:]:
        raise SystemExit("usage: corner_priced_batches.py [--clocks]")
    print(as_csv(rows), end="")
