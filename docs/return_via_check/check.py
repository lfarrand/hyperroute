# SPDX-License-Identifier: AGPL-3.0-or-later
"""Compare the item 140 advisory with KiCad on copies of the 29 saved boards."""

import argparse
import ast
from collections import Counter, defaultdict
import hashlib
import json
import math
from pathlib import Path
import shutil
import subprocess
import tempfile

import pcbnew as k


ROOT = Path(__file__).resolve().parents[2]


def boards(demos):
    module = ast.parse((ROOT / "tools/bench.py").read_text(encoding="utf-8"))
    names = next(ast.literal_eval(stmt.value) for stmt in module.body
                 if isinstance(stmt, ast.Assign) and getattr(stmt.targets[0], "id", "") == "DEMOS")
    corpus = sorted((ROOT / "bench/corpus/krt").glob("*.kicad_pcb"))
    if (len(names), len(corpus)) != (8, 21):
        raise ValueError("Expected 8 demos and 21 KRT boards")
    return [demos / (name + ".kicad_pcb") for name in names] + corpus


def reference(name):
    name = name.lower()
    return ("gnd" in name or "vss" in name or name == "0v" or
            name.startswith(("vcc", "vdd", "+1", "+2", "+3", "+5")))


def row_key(row):
    return (row["net"], *(round(v * 1e6) for v in row["pos_mm"]),
            row["from_layer"], row["to_layer"])


def check_distances(board, rows):
    """Check the reported geometry, without inferring island connectivity."""
    def position(item):
        p = item.GetPosition()
        return p.x / 1e6, p.y / 1e6

    caps = {fp.GetReference(): list(fp.Pads()) for fp in board.GetFootprints()
            if fp.GetReference().startswith("C")}
    barrels = [t for t in board.GetTracks() if isinstance(t, k.PCB_VIA)]
    barrels.extend(p for p in board.GetPads() if p.GetAttribute() == k.PAD_ATTRIB_PTH)
    for row in rows:
        distance = row["nearest_return_mm"]
        if distance is None:
            continue
        net = row["from_ref_net"]
        if row["capacitor_ref"]:
            a, b = caps[row["capacitor_ref"]]
            if {a.GetNetname(), b.GetNetname()} != {net, row["to_ref_net"]}:
                raise ValueError(f"Wrong pad nets at {row_key(row)}")
            midpoint = [(x + y) / 2 for x, y in zip(position(a), position(b))]
            expected = math.dist(row["pos_mm"], midpoint)
        else:
            # Compare with the closest same-net barrel on StickHub.
            expected = min(math.dist(row["pos_mm"], position(v)) for v in barrels if v.GetNetname() == net)
        if abs(distance - expected) > 1e-6 or (row["status"] == "pass") != (expected <= row["max_allowed_mm"]):
            raise ValueError(f"Wrong return distance or verdict at {row_key(row)}")


def check_board(board, rows):
    layers = list(board.GetEnabledLayers().CuStack())
    stack = board.GetDesignSettings().m_HasStackup
    refs = set()
    fills = defaultdict(list)
    for zone in board.Zones():
        net = zone.GetNetname()
        if not net or zone.GetIsRuleArea():
            continue
        if reference(net) or any(zone.IsOnLayer(layer) and board.GetLayerType(layer) == k.LT_POWER
                                 for layer in layers):
            refs.add(net)
            for layer in layers:
                if zone.IsOnLayer(layer):
                    poly = zone.GetFilledPolysList(layer)
                    if poly and poly.OutlineCount():
                        fills[layer].append((net, poly))

    by_key = {row_key(row): row for row in rows}
    if len(by_key) != len(rows):
        raise ValueError("Duplicate advisory row")
    tracks = defaultdict(list)
    pads = defaultdict(list)
    vias = []
    for track in board.GetTracks():
        if isinstance(track, k.PCB_VIA):
            vias.append(track)
        else:
            tracks[track.GetNetname()].append(track)
    for pad in board.GetPads():
        if pad.GetAttribute() != k.PAD_ATTRIB_NPTH:
            pads[pad.GetNetname()].append(pad)

    def sample(layer, pos, width, contacts):
        points = [pos]
        for track in contacts:
            if isinstance(track, k.PCB_ARC):
                return None  # The audit approximates arcs with chords.
            a, b = track.GetStart(), track.GetEnd()
            if a == b:
                continue
            origin = k.SEG(a, b).NearestPoint(pos)
            reach = max(500000, width + 250000)
            for end in (a, b):
                delta = end - origin
                if delta.EuclideanNorm() > reach:
                    points.append(origin + delta.Resize(reach))
                elif end != origin:
                    points.append(end)
        index = layers.index(layer)
        hits = set()
        for other in layers:
            if abs(index - layers.index(other)) != 1:
                continue
            for zone, (net, poly) in enumerate(fills[other]):
                for outline in range(poly.OutlineCount()):
                    if any(poly.Contains(pt, outline) for pt in points):
                        hits.add((k.LayerName(other), net, zone, outline))
        return hits

    stats = Counter()
    differences = []
    for via in vias:
        net = via.GetNetname()
        if not net or net in refs or reference(net):
            continue
        pos = via.GetPosition()
        width = via.GetFrontWidth()
        radius = width // 2 + 5000
        contacts = defaultdict(list)
        for t in tracks[net]:
            if via.IsOnLayer(t.GetLayer()) and t.HitTest(pos, radius):
                contacts[t.GetLayer()].append(t)
        touched = [l for l in layers if via.IsOnLayer(l) and
                   (l in contacts or any(p.IsOnLayer(l) and p.HitTest(pos, radius, l)
                                         for p in pads[net]))]
        for a, b in zip(touched, touched[1:]):
            key = (net, pos.x, pos.y, k.LayerName(a), k.LayerName(b))
            row = by_key.pop(key, None)
            if not stack:
                expected = "stack"
            else:
                sides = [sample(l, pos, width, contacts[l]) for l in (a, b)]
                if None in sides:
                    stats["arc"] += 1
                    continue
                outlines = sides
                sides = [{hit[:2] for hit in side} for side in outlines]
                if any(len(side) > 1 for side in sides):
                    expected = "ambiguous"
                elif not all(sides):
                    expected = "missing"
                elif sides[0] == sides[1]:
                    if outlines[0] == outlines[1] and len(outlines[0]) == 1:
                        stats["shared_outline"] += 1
                        if row is not None:
                            differences.append([key, "shared outline", row["status"]])
                    else:
                        stats["island_unchecked"] += 1
                    continue
                else:
                    expected = "identified"
            stats[expected] += 1
            if row is None:
                differences.append([key, expected, "omitted"])
            elif expected == "identified":
                actual = [{(row[s + "_ref_layer"], row[s + "_ref_net"])} for s in ("from", "to")]
                if actual != sides or row["status"] == "unknown":
                    differences.append([key, expected, [sorted(s) for s in sides], row])
            elif (row["status"] != "unknown" or expected not in row["reason"]
                  or row["nearest_return_mm"] is not None):
                differences.append([key, expected, row["reason"]])
    for key, row in by_key.items():
        net, x, y, first, last = key
        pos = k.VECTOR2I(x, y)
        if any(v.GetNetname() == net and v.GetPosition() == pos for v in vias):
            differences.append([key, "no via transition", "reported"])
            continue
        pins = [p for p in pads[net] if p.GetAttribute() == k.PAD_ATTRIB_PTH and p.GetPosition() == pos]
        if len(pins) != 1:
            stats["unmatched"] += 1
            continue
        # Check the local fill on reported pins. Do not infer the contact
        # layers of a non-circular pin from its bounding circle.
        width = max(pins[0].GetSizeX(), pins[0].GetSizeY())
        for side, name in (("from", first), ("to", last)):
            layer = next(l for l in layers if k.LayerName(l) == name)
            nearby = [t for t in tracks[net] if t.GetLayer() == layer and t.HitTest(pos, width // 2 + 5000)]
            hits = sample(layer, pos, width, nearby)
            if hits is None:
                stats["pin_arc"] += 1
                break
            actual = {(row[side + "_ref_layer"], row[side + "_ref_net"])} if row[side + "_ref_net"] else set()
            if actual != {hit[:2] for hit in hits}:
                differences.append([key, side, "pin fill mismatch"])
        else:
            stats["pin_rows"] += 1
    return dict(stats), differences


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("audit", type=Path)
    parser.add_argument("demos", type=Path)
    args = parser.parse_args()
    if k.GetBuildVersion() != "10.0.9":
        raise RuntimeError("Use pcbnew 10.0.9")
    errors = 0
    with tempfile.TemporaryDirectory() as tmp:
        for path in boards(args.demos):
            copy = Path(tmp) / path.name
            shutil.copyfile(path, copy)
            digest = hashlib.sha256(copy.read_bytes()).hexdigest()
            rows = json.loads(subprocess.check_output([args.audit.resolve(), copy]))
            board = k.LoadBoard(str(copy))
            counts = Counter(r["reason"] if r["status"] == "unknown" else r["status"] for r in rows)
            stats, diffs = check_board(board, rows)
            check_distances(board, rows)
            if hashlib.sha256(copy.read_bytes()).hexdigest() != digest:
                raise RuntimeError(f"Board changed: {path}")
            print(json.dumps(dict(board=path.stem, sha256=digest, counts=counts,
                                  via_checks=stats, differences=diffs), sort_keys=True), flush=True)
            errors += len(diffs)
    if errors:
        raise SystemExit(f"{errors} via differences")


if __name__ == "__main__":
    main()
