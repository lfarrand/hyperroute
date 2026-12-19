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


def arc_probes(track, pos, reach):
    """Move from the closest centreline point along the signed KiCad sweep."""
    a, b, c = track.GetStart(), track.GetEnd(), track.GetCenter()
    sweep, radius = track.GetAngle().AsRadians(), track.GetRadius()
    if not sweep or radius <= 0:
        raise ValueError(f"Invalid arc at {a}")
    start = math.atan2(a.y - c.y, a.x - c.x)
    direction = math.copysign(1, sweep)
    at = (direction * (math.atan2(pos.y - c.y, pos.x - c.x) - start)) % math.tau
    if at > abs(sweep):
        at = 0 if (pos - a).EuclideanNorm() <= (pos - b).EuclideanNorm() else abs(sweep)

    def point(angle):
        if angle <= 0:
            return a
        if angle >= abs(sweep):
            return b
        theta = start + direction * angle
        return k.VECTOR2I(round(c.x + radius * math.cos(theta)), round(c.y + radius * math.sin(theta)))

    if at > 0:
        yield point(at - reach / radius)
    if at < abs(sweep):
        yield point(at + reach / radius)


def pin_groups(pads, layers):
    """Join plated pads only where their copper shapes touch on a shared layer."""
    remaining = [p for p in pads if p.GetAttribute() == k.PAD_ATTRIB_PTH]
    while remaining:
        group = [remaining.pop()]
        for pad in group:
            for i in reversed(range(len(remaining))):
                other = remaining[i]
                if any(pad.IsOnLayer(l) and other.IsOnLayer(l) and
                       pad.GetEffectiveShape(l).Collide(other.GetEffectiveShape(l), 0) for l in layers):
                    group.append(remaining.pop(i))
        yield group


def pin_centre(group):
    positions = [p.GetPosition() for p in group]
    return (round(sum(p.x for p in positions) / len(group)),
            round(sum(p.y for p in positions) / len(group)))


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
        reach = max(500000, width + 250000)
        for track in contacts:
            if isinstance(track, k.PCB_ARC):
                points.extend(arc_probes(track, pos, reach))
                continue
            a, b = track.GetStart(), track.GetEnd()
            if a == b:
                continue
            origin = k.SEG(a, b).NearestPoint(pos)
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
            layer = t.GetLayer()
            if not via.IsOnLayer(layer):
                continue
            if isinstance(t, k.PCB_ARC):
                if via.GetEffectiveShape(layer).Collide(t.GetEffectiveShape(layer), 0):
                    contacts[layer].append(t)
            elif t.HitTest(pos, radius):
                contacts[layer].append(t)
        touched = [l for l in layers if via.IsOnLayer(l) and
                   (l in contacts or any(p.IsOnLayer(l) and p.HitTest(pos, radius, l)
                                         for p in pads[net]))]
        for a, b in zip(touched, touched[1:]):
            key = (net, pos.x, pos.y, k.LayerName(a), k.LayerName(b))
            row = by_key.pop(key, None)
            if any(isinstance(t, k.PCB_ARC) for l in (a, b) for t in contacts[l]):
                stats["arc_transitions"] += 1
            if not stack:
                expected = "stack"
            else:
                outlines = [sample(l, pos, width, contacts[l]) for l in (a, b)]
                sides = [{hit[:2] for hit in side} for side in outlines]
                if row and not all(sides):
                    for prefix, side in zip(("from", "to"), sides):
                        actual = (row[prefix + "_ref_layer"], row[prefix + "_ref_net"])
                        if (len(side) == 1 and actual not in side) or (not side and actual[1]):
                            differences.append([key, prefix, "reference mismatch", sorted(side), actual])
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
        groups = [g for g in pin_groups(pads[net], layers) if pin_centre(g) == (x, y)]
        if len(groups) != 1:
            differences.append([key, "expected one pin group", len(groups)])
            continue
        group = groups[0]
        contacts = defaultdict(list)
        for t in tracks[net]:
            layer = t.GetLayer()
            if any(p.IsOnLayer(layer) and p.GetEffectiveShape(layer).Collide(t.GetEffectiveShape(layer), 0)
                   for p in group):
                contacts[layer].append(t)
        touched = [l for l in layers if contacts[l]]
        if (first, last) not in [(k.LayerName(a), k.LayerName(b)) for a, b in zip(touched, touched[1:])]:
            differences.append([key, "pin contacts", [k.LayerName(l) for l in touched]])
            continue
        width = max(max(p.GetSizeX(), p.GetSizeY()) for p in group)
        missing = False
        for side, name in (("from", first), ("to", last)):
            layer = next(l for l in layers if k.LayerName(l) == name)
            hits = sample(layer, pos, width, contacts[layer])
            missing |= not hits
            actual = {(row[side + "_ref_layer"], row[side + "_ref_net"])} if row[side + "_ref_net"] else set()
            if actual != {hit[:2] for hit in hits}:
                differences.append([key, side, "pin fill mismatch"])
        if missing and (row["status"] != "unknown" or "missing" not in row["reason"]
                        or row["nearest_return_mm"] is not None):
            differences.append([key, "missing pin reference", row["status"]])
        stats["grouped_pins" if len(group) > 1 else "pin_rows"] += 1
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
        raise SystemExit(f"{errors} transition differences")


if __name__ == "__main__":
    main()
