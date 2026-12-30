#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Replay physical defects on temporary siblings. No board or rule files are exported.

Run e.g. python3 tools/drc_defect_parity.py routed.kicad_pcb --count 104.
A checker receives (clean_text, changed_text, record) and returns a site-local
boolean or None for unsupported. No oracle output is passed to the checker.
"""
import argparse
from collections import Counter
import hashlib
import json
import math
from pathlib import Path
import shutil
import subprocess
import tempfile
import uuid

import kicad_noswig as pcb

CONTROL = "preexisting_unrelated_defect_control"
LEGAL = "legal_same_net_crossing"
CLASSES = {
    "cut_track": "open", "shortened_link": "open", "floating_via": "via_dangling",
    "dangling_stub": "track_dangling", "track_touch_short": "short",
    "crossing_short": "short", "pad_short": "short", "via_short": "short",
    "zone_short": "short", "solder_mask_bridge": "solder_mask_bridge",
    "padless_island": "open", LEGAL: "legal", CONTROL: "short",
}
KINDS = {"open": {"unconnected_items"}, "short": {"shorting_items", "clearance", "tracks_crossing"}}
STATES = ("supported_agree", "disagree", "unsupported", "unobservable", "skipped")
MM = 1_000_000


class NoSite(ValueError):
    """This board lacks an eligible physical site."""


def digest(text):
    return hashlib.sha256(text.encode()).hexdigest()


def identity(item):
    node = item["node"]
    key = node.find("uuid") or node.find("tstamp")
    return key.atom(1) if key else f"{node.head}@{node.start}"


def xy(point):
    return " ".join(pcb._fmt_num(x / MM) for x in point)


def between(a, b, f):
    return tuple(round(x + f * (y - x)) for x, y in zip(a, b))


def select(sites, seed):
    if not sites:
        raise NoSite("no eligible object on this board")
    return sites[seed % len(sites)]


def verify_site(clean, changed, start, end, replacement):
    """Check the exact splice, including trivia, after re-reading the disposable file."""
    if changed == clean or changed != clean[:start] + replacement + clean[end:]:
        raise ValueError("unrelated edit or missing mutation")
    root, = pcb.parse_sexpr(changed)
    if root.head != "kicad_pcb":
        raise ValueError("invalid board")


def free_point(board, seed):
    """An isolated point inside the board, away from pads, tracks and holes."""
    ring = max(board["outers"], key=len, default=[])
    if not ring:
        raise NoSite("no closed outline")
    x, y = zip(*ring)
    for i in range(seed, seed + 1024):
        point = (min(x) + (max(x)-min(x)) * (i * 37 % 97) // 97,
                 min(y) + (max(y)-min(y)) * (i * 53 % 101) // 101)
        if not pcb._point_in_ring(point, ring) or any(pcb._point_in_ring(point, h) for h in board["holes"]):
            continue
        if min(pcb._seg_seg_dist(point, point, a, b)
               for r in [ring, *board["holes"]] for a, b in zip(r, r[1:] + r[:1])) < 2*MM:
            continue
        if any(math.dist(point, p["pos_nm"]) < 2*MM + max(p["shape"]["size_nm"])/2 for p in board["pads"]):
            continue
        if any(math.dist(point, v["pos_nm"]) < 2*MM for v in board["vias"]):
            continue
        if all(pcb._seg_seg_dist(point, point, t["start_nm"], t["end_nm"]) > 2*MM + t["width_nm"]/2
               for t in board["tracks"]):
            return point
    raise NoSite("no isolated point")


def bridge(board, pads, tracks, kind, seed):
    """Find a short branch from a real pad. Its source fixes the copper net on refill."""
    targets = {"via_short": board["vias"], "pad_short": pads, "solder_mask_bridge": pads}.get(kind, tracks)
    pairs = []
    for target in targets:
        mid = target.get("pos_nm")
        if mid is None:
            mid = between(target["start_nm"], target["end_nm"], .5)
        for pad in pads:
            if not target["net"] or target["net"] == pad["net"]:
                continue
            layers = set(pad["cu_layers"]) & set(target.get("cu_layers", target.get("layers", [target.get("layer")])))
            if kind == "solder_mask_bridge":
                layers = set(pad["mask_layers"]) & set(target["mask_layers"])
            if not layers:
                continue
            a = pad["pos_nm"]
            if "start_nm" in target and pcb._seg_seg_dist(a, a, target["start_nm"], target["end_nm"]) < MM:
                continue
            pairs.append((math.dist(a, mid), pad, target, mid, min(layers)))
    sites = sorted(pairs, key=lambda pair: pair[0])[:32]
    if kind == "solder_mask_bridge":
        _, pad, target, mid, layer = select(sites, seed)
        return pad, target, mid, layer
    copper = [item for _, items, _ in pcb._copper_clusters(board).values()
              for item in items if item.kind != "fill"]
    # Do not cross a third net on the way to the target. A touch stops
    # inside the trace edge, a crossing continues past its centreline.
    valid = []
    for distance, pad, target, mid, layer in sites:
        a = pad["pos_nm"]
        if kind == "crossing_short":
            mid = between(a, mid, 1 + .3*MM/distance)
        elif "width_nm" in target:
            mid = between(a, mid, 1 - target["width_nm"]/(4*distance))
        if not any(layer in i.layers and i.owner["net"] not in (pad["net"], target["net"])
                   and pcb._copper_meets("round", (a, mid, .125*MM), i.kind, i.shape) for i in copper):
            valid.append((pad, target, mid, layer))
    return select(valid, seed)


def mutate(clean, defect_class, seed):
    """Return (copy, JSON record, splice). Select sites in stable source order."""
    board = pcb.parse_board(clean)
    kind = defect_class
    uid = str(uuid.uuid5(uuid.NAMESPACE_OID, f"{digest(clean)}:{kind}:{seed}"))
    pads = [p for p in board["pads"] if p["net"] and p["cu_layers"]]
    tracks = [t for t in board["tracks"] if t["kind"] == "segment" and t["net"] and not t["locked"]
              and math.dist(t["start_nm"], t["end_nm"]) > max(3*MM, 5*t["width_nm"])]
    zone_nets = {z["net"] for z in board["zones"]}
    start = end = board["root"].end - 1
    ids = [uid]

    def segment(a, b, net, width=.25):
        return (f'(segment (start {xy(a)}) (end {xy(b)}) (width {width}) (layer "{layer}") '
                f'{pcb._net_expr_for_board(board, net)} (uuid "{uid}"))')

    if kind == LEGAL:
        # Both endpoints terminate inside the same pad and cross its incoming track.
        track, pad = select([(t, p) for t in tracks for p in pads if t["net"] == p["net"]
                             and p["pos_nm"] in (t["start_nm"], t["end_nm"])
                             and t["layer"] in p["cu_layers"]], seed)
        layer = track["layer"]
        a = pad["pos_nm"]
        b = track["end_nm"] if a == track["start_nm"] else track["start_nm"]
        d = min(pad["shape"]["size_nm"]) / (5*math.dist(a, b))
        mid = between(a, b, d)
        normal = (a[1]-b[1], b[0]-a[0])
        points = [tuple(round(x + sign*d*y) for x, y in zip(mid, normal)) for sign in (-1, 1)]
        ids.append(identity(track))
        replacement = segment(*points, pad["net"])
    elif kind in ("cut_track", "shortened_link", "dangling_stub"):
        track = select([t for t in tracks if t["net"] not in zone_nets], seed)
        layer = track["layer"]
        a, b = track["start_nm"], track["end_nm"]
        ids.append(identity(track))
        if kind in ("cut_track", "shortened_link"):
            # Retain the original UUID on the first half.
            left = between(a, b, .31 if kind == "cut_track" else .45)
            right = between(a, b, .69) if kind == "cut_track" else b
            node = track["node"].find("end")
            start, end = node.start, node.end
            replacement = f"(end {xy(left)})"
            if kind == "cut_track":
                end = track["node"].end
                replacement += clean[node.end:end] + segment(right, b, track["net"], track["width_nm"]/MM)
            else:
                ids.remove(uid)
            points = [left, right, a]
        else:
            mid = between(a, b, .5)
            normal = (a[1]-b[1], b[0]-a[0])
            delta = between((0, 0), normal, track["width_nm"] / (4*math.dist(a, b)))
            p = mid
            q = tuple(x + y * 5 for x, y in zip(mid, delta))
            points = [p, q]
            replacement = segment(p, q, track["net"])
    elif kind in ("floating_via", "padless_island"):
        p = free_point(board, seed)
        net = select([pad for pad in pads if pad["net"] not in zone_nets], seed)["net"]
        layer = "F.Cu"
        points = [p]
        if kind == "floating_via":
            layer = "F.Cu/B.Cu"
            replacement = (f'(via (at {xy(p)}) (size 1) (drill 0.5) (layers "F.Cu" "B.Cu") '
                           f'{pcb._net_expr_for_board(board, net)} (uuid "{uid}"))')
        else:
            points.append((p[0]+MM, p[1]))
            replacement = segment(*points, net)
    elif kind == "zone_short":
        # Refill clears loose copper. Short a zone through a land fed only
        # by that pour, with no trace on the land to provide a second path.
        sites = []
        for net, (_, items, _) in pcb._copper_clusters(board).items():
            for fill in (i for i in items if i.kind == "fill"):
                for land in (i for i in items if "ref" in i.owner and i.layers & fill.layers):
                    if not land.meets(fill, fill.layers) or any(
                            t.kind in ("round", "arc") and t.layers & land.layers
                            and land.meets(t, t.layers & land.layers) for t in items):
                        continue
                    for p in pads:
                        if p["net"] != net and fill.layers.intersection(p["cu_layers"]):
                            a, b = p["pos_nm"], land.owner["pos_nm"]
                            sites.append((math.dist(a, b), p, land.owner, fill))
        _, pad, target, zone = select(sorted(sites, key=lambda s: s[0])[:12], seed)
        layer, = zone.layers
        points = [pad["pos_nm"], target["pos_nm"]]
        ids.extend([identity(target), identity(zone.owner)])
        replacement = segment(*points, pad["net"])
    else:
        pad, target, mid, layer = bridge(board, pads, tracks, kind, seed)
        a = pad["pos_nm"]
        ids.append(identity(target))
        points = [a, mid]
        if kind == "solder_mask_bridge":
            ids[0] = identity(pad)
            node = pad["node"]
            margin = node.find("solder_mask_margin")
            start, end = (margin.start, margin.end) if margin else (node.end-1, node.end-1)
            gap = min(pcb._poly_poly_dist_nm(p, q) for p in pad["shape"]["polys"] for q in target["shape"]["polys"])
            replacement = f"(solder_mask_margin {pcb._fmt_num(gap/MM + .1)})"
        else:
            replacement = segment(*points, pad["net"])
    changed = clean[:start] + replacement + clean[end:]
    record = dict(seed=seed, defect_class=kind, object_identities=ids, layer=layer,
                  coordinates_mm=[[x/MM, y/MM] for x, y in points],
                  expected_fault_class=CLASSES[kind], clean_sibling_hash=digest(clean))
    return changed, record, (start, end, replacement)


def native_check(clean, changed, record):
    """Query HyperRoute geometry at the changed object, independently of DRC."""
    board = pcb.parse_board(changed)
    kind = record["defect_class"]
    primary, *others = record["object_identities"]
    if kind == "solder_mask_bridge":
        pads = {identity(p): p for p in board["pads"]}
        a, b = pads[primary], pads[others[0]]
        margin = a["solder_mask_expansion_nm"] + b["solder_mask_expansion_nm"]
        return a["net"] != b["net"] and any(pcb._poly_poly_dist_nm(p, q) <= margin
                                           for p in a["shape"]["polys"] for q in b["shape"]["polys"])
    clusters = pcb._copper_clusters(board)
    objects = {identity(i.owner): i for _, items, _ in clusters.values() for i in items}
    site = objects[primary]
    net = site.owner["net"]
    if kind in ("cut_track", "shortened_link", "padless_island", "floating_via"):
        _, items, groups = clusters[net]
        if kind in ("padless_island", "floating_via"):
            return any(len(g) == 1 and items[g[0]] is site for g in groups)
        old = pcb._copper_clusters(pcb.parse_board(clean))[net][2]
        return len(groups) > len(old) and (not others or all(
            not {primary, others[0]} <= {identity(items[i].owner) for i in g} for g in groups))
    if kind == "dangling_stub":
        end = site.owner["end_nm"]
        return not any(i is not site and site.layers & i.layers and
                       pcb._copper_meets("round", (end, end, 0), i.kind, i.shape) for i in clusters[net][1])
    # Refill clears foreign traces out of the saved fill, which is stale here.
    if kind != LEGAL:
        target = objects[others[0]]
        shared = site.layers & target.layers
        return bool(shared and target.owner["net"] != net and site.meets(target, shared))
    return any(other != net and i.kind != "fill" and site.layers & i.layers
               and site.meets(i, site.layers & i.layers)
               for other, (_, items, _) in clusters.items() for i in items)


def drc(path):
    report = path.with_suffix(".json")
    report.unlink(missing_ok=True)
    subprocess.run(["kicad-cli", "pcb", "drc", "--refill-zones", "--format", "json",
                    "--all-track-errors", "--units", "mm", "--severity-all", "-o", report.name, path.name],
                   cwd=path.parent, check=True, capture_output=True, timeout=300)
    return json.loads(report.read_bytes())


def findings(report):
    if report.get("coordinate_units") != "mm" or len(report["unconnected_items"]) >= pcb.DRC_UNCONNECTED_CAP:
        raise ValueError("unknown units or truncated DRC")
    return Counter((v["type"], tuple(sorted((i["uuid"], i["pos"]["x"], i["pos"]["y"])
                                            for i in v["items"])))
                   for v in report["violations"] + report["unconnected_items"] if not v.get("excluded"))


def compare(record, baseline, report, native):
    fault = record["expected_fault_class"]
    if report is None or baseline is None:
        return "unobservable"
    before, after = findings(baseline), findings(report)
    if record["defect_class"] == CONTROL and not all(
            after[k] >= n for k, n in before.items() if k[0] == "via_dangling"):
        return "disagree"
    kinds = KINDS["short"] if fault == "legal" else KINDS.get(fault, {fault})
    if fault == "legal" and any(c["key"] in kinds for c in report.get("ignored_checks", [])):
        return "unobservable"
    required = record["object_identities"][:2 if fault in ("short", "solder_mask_bridge") else 1]
    # KiCad gives the item's origin (track start), not the intersection.
    # Require that origin at this site as well as the involved object IDs.
    def at_site(items):
        near = any(uid == required[0] and any(math.dist((x, y), p) <= .0001
                                              for p in record["coordinates_mm"])
                   for uid, x, y in items)
        return near and set(required).issubset(uid for uid, _, _ in items)

    local = any(k in kinds and at_site(items) for k, items in after - before)
    if native is None:
        return "unsupported"
    if fault == "legal":
        return "disagree" if native or local else "supported_agree"
    if not local:
        return "unobservable"
    return "supported_agree" if native else "disagree"


def run(source, cases, checker=native_check, oracle=drc):
    source = Path(source)
    original = source.read_bytes()
    rows, matrix = [], {}
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / source.name
        for suffix in (".kicad_pro", ".kicad_dru"):
            sibling = source.with_suffix(suffix)
            if sibling.exists():
                shutil.copyfile(sibling, path.with_suffix(suffix))

        def observe(text):
            path.write_bytes(text.encode())
            try:
                report = oracle(path)
            except (OSError, subprocess.SubprocessError, ValueError):
                return None
            if path.read_bytes() != text.encode():
                raise ValueError("oracle changed disposable board")
            if report and report.get("kicad_version") == "10.0.9":
                try:
                    findings(report)
                except (ValueError, TypeError, KeyError):
                    return None
                return report
            return None

        baseline = observe(original.decode())
        for kind, seed in cases:
            clean = original.decode()
            before = baseline
            row = dict(seed=seed, defect_class=kind)
            try:
                if kind == CONTROL:
                    clean, prior, _ = mutate(clean, "floating_via", seed)
                    before = observe(clean)
                    if not before or not any(k == "via_dangling" and any(
                            i[0] == prior["object_identities"][0] for i in items)
                            for k, items in findings(before)):
                        before = None
                changed, record, splice = mutate(clean, kind, seed)
                if (changed, record, splice) != mutate(clean, kind, seed):
                    raise ValueError("non-deterministic replay")
                row.update(record)
                report = observe(changed)
                verify_site(clean, path.read_bytes().decode(), *splice)
                native = checker(clean, changed, record)
                state = compare(record, before, report, native)
                row.update(native=native, mutation_sha256=digest(changed))
                if before and report:
                    row["new_findings"] = sorted(k for k, _ in (findings(report) - findings(before)).elements())
            except NoSite as exc:
                state = "skipped"
                row.update(reason=str(exc))
            if state != "supported_agree":
                row["reproducer"] = dict(board=source.name, sha256=hashlib.sha256(original).hexdigest(),
                                         seed=seed, defect_class=kind, kicad="10.0.9")
            row["state"] = state
            rows.append(row)
            matrix.setdefault(kind, dict.fromkeys(STATES, 0))[state] += 1
    if source.read_bytes() != original:
        raise ValueError("input changed")
    return dict(matrix=matrix, rows=rows, passed=bool(rows) and all(
        row["state"] == "supported_agree" for row in rows))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("board", type=Path)
    parser.add_argument("--seed", type=int, default=0)
    parser.add_argument("--count", type=int, default=len(CLASSES))
    parser.add_argument("--defect", choices=CLASSES)
    args = parser.parse_args(argv)
    result = run(args.board, [(args.defect or select(list(CLASSES), i), args.seed+i)
                              for i in range(args.count)])
    print(json.dumps(result, sort_keys=True, indent=2))
    return int(not result["passed"])


if __name__ == "__main__":
    raise SystemExit(main())
