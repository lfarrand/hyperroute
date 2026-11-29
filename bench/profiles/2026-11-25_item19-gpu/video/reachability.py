# SPDX-License-Identifier: AGPL-3.0-or-later
"""Measure relaxed reverse BFS frontier widths on recorded fine backward windows."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
from zipfile import ZipFile

import numpy as np


def flood(sites, w, h, layers, disabled, vias, edge_checks):
    plane = w * h
    flags = sites[:, 2]
    source = (flags & 256) != 0
    passable = np.isfinite(sites[:, 0].view("<f4"))
    via_ok = np.isfinite(sites[:, 1].view("<f4"))
    allowed = passable | source
    frontier = np.flatnonzero(flags & 512)
    seen = np.zeros(len(flags), dtype=bool)
    seen[frontier] = True
    widths = []
    while frontier.size:
        widths.append(int(frontier.size))
        if np.any(source[frontier]):
            return True, widths, seen
        nxt = []
        layer = frontier // plane
        track = frontier[passable[frontier] & (((disabled >> layer) & 1) == 0)]
        x, y = track % w, (track // w) % h
        for direction, (dx, dy) in enumerate(((1,0),(1,1),(0,1),(-1,1),(-1,0),(-1,-1),(0,-1),(1,-1))):
            mask = (x+dx >= 0) & (x+dx < w) & (y+dy >= 0) & (y+dy < h)
            if edge_checks:
                mask &= (flags[track] & (1 << direction)) != 0
            nxt.append(track[mask] + dy*w + dx)
        if vias:
            origins = frontier[via_ok[frontier]]
            for dest in range(layers):
                nxt.append(origins[origins // plane != dest] % plane + dest*plane)
        nodes = np.concatenate(nxt)
        frontier = np.unique(nodes[allowed[nodes] & ~seen[nodes]])
        seen[frontier] = True
    return False, widths, seen


def screen(blob):
    w,h,layers,disabled,vias,expanded,ok,exhausted,_,_ = struct.unpack_from("<10I", blob)
    sites = np.frombuffer(blob, dtype="<u4", offset=40+32*layers).reshape(-1,4)
    if len(sites) != w*h*layers or layers > 32:
        raise ValueError("invalid capture shape")
    result = dict(input_sha256=hashlib.sha256(blob).hexdigest(), cpu_expansions=expanded,
                  cpu_ok=ok, cpu_exhausted=exhausted)
    for label, edges in (("captured_edges", True), ("omit_edge_clearance", False)):
        reached, widths, seen = flood(sites, w, h, layers, disabled, vias, edges)
        if label == "captured_edges" and exhausted:
            if reached != bool(ok):
                raise ValueError("reference reachability differs")
            if not reached and not np.array_equal(seen, np.isfinite(sites[:, 3].view("<f4"))):
                raise ValueError("reference exhausted field differs")
        result[label] = dict(source_reached=reached, discovered=int(seen.sum()), widths=widths)
    if result["captured_edges"]["source_reached"] and not result["omit_edge_clearance"]["source_reached"]:
        raise ValueError("relaxation lost a connection")
    return result


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("captures", type=Path)
    p.add_argument("output", type=Path)
    a = p.parse_args()
    with ZipFile(a.captures) as z:
        results = {n: screen(z.read(n)) for n in sorted(z.namelist())}
    a.output.write_text(json.dumps(results, indent=2) + "\n")
