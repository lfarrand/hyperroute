# SPDX-License-Identifier: AGPL-3.0-or-later
"""Compare fresh, early-stopped coarse fields for repeated requests in a one-board trace."""
import argparse
from collections import Counter
from dataclasses import dataclass
import hashlib
import json
from pathlib import Path
import struct

import numpy as np


def take(stream, size):
    data = stream.read(size)
    if len(data) != size:
        raise ValueError("truncated distance trace")
    return data


def node_set(stream, size):
    raw = take(stream, size * 4)
    ids = np.frombuffer(raw, dtype="<u4")
    if np.any(ids[1:] <= ids[:-1]):
        raise ValueError("expected sorted distinct request nodes")
    return raw


@dataclass
class Field:
    row: int
    ids: np.ndarray
    bits: np.ndarray
    stamp: int
    order: str
    stop: tuple


def difference(old, new):
    common, a, b = np.intersect1d(old.ids, new.ids, assume_unique=True, return_indices=True)
    before, after = old.bits[a], new.bits[b]
    # Finite nonnegative IEEE-754 values compare in unsigned bit order.
    return dict(prior=old.row, prior_corners=len(old.ids), common=len(common),
                increased=int((after > before).sum()), decreased=int((after < before).sum()),
                identical=int((after == before).sum()), only_prior=len(old.ids)-len(common),
                only_current=len(new.ids)-len(common), different_stamp=old.stamp != new.stamp,
                same_order_and_distances=old.order == new.order, same_stop_flags=old.stop == new.stop)


def summarize(path):
    previous = {"layout": {}, "context": {}}
    rows = []
    with path.open("rb") as stream:
        while magic := stream.read(4):
            if magic != b"HRD1":
                raise ValueError("wrong distance trace header")
            net, x0, y0, x1, y1, layers, mode, pres, ng, ns = struct.unpack("<10I", take(stream, 40))
            stamp, own, corridor, forbid = struct.unpack("<4Q", take(stream, 32))
            goals, sources = node_set(stream, ng), node_set(stream, ns)
            count, ok, exhausted = struct.unpack("<3I", take(stream, 12))
            if ok > 1 or exhausted > 1 or x0 > x1 or y0 > y1:
                raise ValueError("invalid coarse build")
            raw = take(stream, count * 8)
            corners = np.frombuffer(raw, dtype="<u4").reshape(-1, 2)
            order = np.argsort(corners[:, 0], kind="stable")
            ids, bits = corners[order, 0], corners[order, 1]
            if np.any(bits >= 0x7f800000):
                raise ValueError("non-finite/negative settled distance")
            repeated = ids[1:] == ids[:-1]
            if np.any(repeated & (bits[1:] >= bits[:-1])):
                raise ValueError("reopened corner failed to improve")
            if repeated.any():
                # A relaxation can reopen a settled corner. Compare its last observed pop.
                last = np.append(~repeated, True)
                ids, bits = ids[last], bits[last]
            digest = hashlib.sha256(raw).hexdigest()
            field = Field(len(rows), ids, bits, stamp, digest, (ok, exhausted))
            layout = (net, x0, y0, x1, y1, goals)
            context = (layout, sources, layers, mode, pres, own, corridor, forbid)
            row = dict(build=field.row, net=net, bounds=[x0,y0,x1,y1], goals=ng, sources=ns,
                       goals_sha256=hashlib.sha256(goals).hexdigest(), sources_sha256=hashlib.sha256(sources).hexdigest(),
                       no_track_layers=layers, mode=mode, pres_bits=pres, own=own, corridor=corridor, forbid=forbid,
                       stamp=stamp, settled=count, distinct=len(ids), order_sha256=digest, ok=ok, exhausted=exhausted)
            for label, key in (("layout", layout), ("context", context)):
                prior = previous[label].get(key)
                if prior is not None:
                    row[label] = difference(prior, field)
                previous[label][key] = field
            rows.append(row)
    if not rows:
        raise ValueError("empty distance trace")
    totals = {}
    for label in previous:
        pairs = [r[label] for r in rows if label in r]
        for edits_only in (False, True):
            selected = [p for p in pairs if not edits_only or p["different_stamp"]]
            sums = Counter()
            for p in selected:
                sums.update({k:v for k,v in p.items() if k != "prior"})
            totals[label + ("_changed_stamp" if edits_only else "")] = dict(pairs=len(selected), **sums)
    return dict(builds=len(rows), settled=sum(r["settled"] for r in rows), totals=totals, rows=rows)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.write_text(json.dumps(summarize(args.trace), indent=2) + "\n")
