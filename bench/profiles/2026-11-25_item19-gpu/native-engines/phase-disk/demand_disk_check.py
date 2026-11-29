# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reopen the live occupancy dispatches and test the coverage of their existing input tiles."""
import argparse
import json
from array import array
from pathlib import Path
import struct
import sys
from zipfile import ZipFile

from demand_disk import pairs
from handoff_budget import source_windows
from mode_coverage import checked_windows


def words(raw, kind):
    values = array(kind)
    values.frombytes(raw)
    if sys.byteorder != "little":
        values.byteswap()
    return values


def verify_batch(read, group, grid, bounds, train, batch, test):
    def raw(ext):
        return read(f"forecast-{group}.{ext}")

    nx, ny, radius, epoch, ns, nt, nv, disk = batch
    previous_epoch, previous_count = train
    demand_count, expected_hits = test
    if (nx, ny) != grid or epoch <= previous_epoch or min(ns, nt, nv, disk) <= 0:
        raise ValueError("invalid grid, epoch or dispatch length")
    side = 8
    width = side + 2 * radius
    sites = words(raw("sites"), "I")
    centres = words(raw("centres"), "I")
    tiles = words(raw("tiles"), "I")
    values = words(raw("values"), "H")
    answers = words(raw("answers"), "H")
    offsets = words(raw("offsets"), "i")
    prior = dict(struct.iter_unpack("<II", raw("previous")))
    if (len(prior) != previous_count or list(sites) != sorted(prior)
            or [len(a) for a in (sites, centres, answers, tiles, values, offsets)] != [ns, ns, ns, nt, nv, disk]
            or nv != nt * width**2):
        raise ValueError("predecessor or buffer lengths differ")

    # disk_offsets emits a complete Euclidean disk in row-major order. Select its nearest
    # lattice points independently from the recorded count, including all equally distant points.
    points = [(dx*dx + dy*dy, dy, dx) for dy in range(-radius, radius+1) for dx in range(-radius, radius+1)]
    limit = sorted(points)[disk-1][0]
    shape = [dy*width + dx for distance, dy, dx in points if distance <= limit]
    if list(offsets) != shape:
        raise ValueError("disk footprint differs")

    x0, y0, x1, y1 = bounds
    def locate(site):
        y, x = divmod(site, nx)
        if not (max(radius, x0) <= x <= min(nx-radius-1, x1)
                and max(radius, y0) <= y <= min(ny-radius-1, y1)):
            raise ValueError("demand outside interior search bounds")
        tile = (y//side) * ((nx+side-1)//side) + x//side
        return tile, (radius+y%side)*width + radius+x%side

    def maximum(index):
        return max(values[index+k] for k in offsets)

    bases = {}
    forecast = {}
    changed = 0
    for site, centre, answer in zip(sites, centres, answers, strict=True):
        tile, local = locate(site)
        base = bases.setdefault(tile, len(bases)*width**2)
        if base + local != centre or maximum(centre) != answer:
            raise ValueError("device maximum or centre differs")
        forecast[site] = answer
        changed += prior[site] != answer
    if list(bases) != list(tiles):
        raise ValueError("tile order differs")

    hits = tile_only = changed_hits = actual = 0
    consumed = set()
    for site, scalar in struct.iter_unpack("<II", raw("actual")):
        tile, local = locate(site)
        actual += 1
        if site in forecast:
            if forecast[site] != scalar:
                raise ValueError("consumed answer differs from current scalar")
            consumed.add(site)
            changed_hits += scalar != prior[site]
            hits += 1
        elif tile in bases:
            if maximum(bases[tile] + local) != scalar:
                raise ValueError("tile-only replay differs from current scalar")
            tile_only += 1
    if (actual, hits) != (demand_count, expected_hits):
        raise ValueError("live hit or demand count differs")
    return dict(predicted=ns, actual=actual, hits=hits, unused=ns-len(consumed), changed=changed,
                changed_hits=changed_hits, tiles=nt, tile_only=tile_only, values=nv,
                buffer_bytes=2*nv + 4*ns + 4*disk + 8 + 2*ns)


def verify(read):
    reference, nx, ny = source_windows()
    lines = read("checks/video-0-metal.log").decode().splitlines()
    rows = list(checked_windows(lines, reference))
    selected = pairs(rows, reference)
    if (selected != json.loads(read("audit/source/forecast-pairs.json"))
            or lines.count("hr_forecast_device Apple M4 Pro") != 1):
        raise ValueError("forecast selection or device differs")
    events = {}
    ordinal = 0
    for line in lines:
        if line.startswith("hr_live_indexed "):
            ordinal += 1
        if line.startswith(("hr_forecast_train ", "hr_forecast_batch ", "hr_forecast_test ")):
            tag, group, at, *data = line.split()
            key = (int(group), tag.removeprefix("hr_forecast_"))
            if key in events or int(at) != ordinal:
                raise ValueError("misplaced or repeated forecast event")
            events[key] = (ordinal, list(map(int, data)))
    output = []
    for case in selected:
        group = case["group"]
        previous, (prior_net, *train) = events.pop((group, "train"))
        current, (net, *batch) = events.pop((group, "batch"))
        end, test = events.pop((group, "test"))
        if not (previous == case["previous"] < current == end == case["current"] and net == prior_net == case["net"]):
            raise ValueError("forecast pair differs")
        result = verify_batch(read, group, (nx, ny), case["bounds"], train, batch, test)
        output.append({**case, **result, "train_epoch": train[0], "test_epoch": batch[3]})
    if events:
        raise ValueError("extra forecast events")
    return output


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    with ZipFile(parser.parse_args().archive) as archive:
        print(json.dumps(verify(archive.read), indent=2))
