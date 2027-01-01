#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Seeded broken-board physical DRC defect-injection parity suite (Plan Item 849).

Injects one recorded physical defect or paired legal same-net negative control per
disposable routed copy, verifies exact readback and seed replay, and compares
HyperRoute's native C++ verifier (`kr_local_board_check --physical-drc`) against
live `kicad-cli pcb drc --refill-zones` (KiCad 10.0.9).

Also provides `--drift` for `.github/workflows/kicad-drift.yml` to compare pinned
KiCad 10.0.9 against an upstream KiCad image using Item 845 physical DRC diffing.
"""
import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from functools import lru_cache
import hashlib
import json
import math
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import uuid

import drc_physical_compare as physical_compare
import kicad_noswig as pcb

CONTROL = "preexisting_unrelated_defect_control"
LEGAL = "legal_same_net_crossing"

# Eleven physical defect classes (positive cases).
DEFECT_CLASSES = {
    "cut_track": "open",
    "shortened_link": "open",
    "floating_via": "via_dangling",
    "dangling_stub": "track_dangling",
    "track_touch_short": "short",
    "crossing_short": "short",
    "pad_short": "short",
    "via_short": "short",
    "zone_short": "short",
    "solder_mask_bridge": "solder_mask_bridge",
    "padless_island": "open",
}

# Paired legal same-net negative control for every supported defect class.
NEGATIVE_CONTROLS = {
    "legal_cut_track": "cut_track",
    "legal_shortened_link": "shortened_link",
    "legal_floating_via": "floating_via",
    "legal_dangling_stub": "dangling_stub",
    "legal_track_touch_short": "track_touch_short",
    LEGAL: "crossing_short",
    "legal_pad_short": "pad_short",
    "legal_via_short": "via_short",
    "legal_zone_short": "zone_short",
    "legal_solder_mask_bridge": "solder_mask_bridge",
    "legal_padless_island": "padless_island",
}

CLASSES = {
    **DEFECT_CLASSES,
    **{name: "legal" for name in NEGATIVE_CONTROLS},
    CONTROL: "short",
}

KINDS = {
    "open": {"unconnected_items"},
    "short": {"shorting_items", "clearance", "tracks_crossing"},
    "via_dangling": {"via_dangling"},
    "track_dangling": {"track_dangling"},
    "solder_mask_bridge": {"solder_mask_bridge"},
}

STATES = ("supported_agree", "disagree", "unsupported", "unobservable", "skipped")
CONFUSION_KEYS = ("tp", "fn", "tn", "fp", "unsupported", "unobservable", "skipped")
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


def base_class(kind):
    """Map a defect or paired legal negative control to its confusion-matrix class."""
    return NEGATIVE_CONTROLS.get(kind, kind)


def _outline_clear(board, point, margin_nm):
    ring = max(board["outers"], key=len, default=[])
    if not ring:
        return False
    if not pcb._point_in_ring(point, ring) or any(pcb._point_in_ring(point, h) for h in board["holes"]):
        return False
    return min(pcb._seg_seg_dist(point, point, a, b)
               for r in [ring, *board["holes"]]
               for a, b in zip(r, r[1:] + r[:1])) >= margin_nm


def free_point(board, seed):
    """An isolated point inside the board, away from pads, tracks and holes."""
    ring = max(board["outers"], key=len, default=[])
    if not ring:
        raise NoSite("no closed outline")
    x, y = zip(*ring)
    for i in range(seed, seed + 1024):
        point = (min(x) + (max(x) - min(x)) * (i * 37 % 97) // 97,
                 min(y) + (max(y) - min(y)) * (i * 53 % 101) // 101)
        if not _outline_clear(board, point, 2 * MM):
            continue
        if any(math.dist(point, p["pos_nm"]) < 2 * MM + max(p["shape"]["size_nm"]) / 2 for p in board["pads"]):
            continue
        if any(math.dist(point, v["pos_nm"]) < 2 * MM for v in board["vias"]):
            continue
        if all(pcb._seg_seg_dist(point, point, t["start_nm"], t["end_nm"]) > 2 * MM + t["width_nm"] / 2
               for t in board["tracks"]):
            return point
    raise NoSite("no isolated point")


def _dual_layer_via_site(board, seed):
    """Find a point where one net has copper on both F.Cu and B.Cu away from foreign copper and holes."""
    zones_by_net_layer = {}
    for z in board["zones"]:
        if z["is_rule_area"] or not z["net"]:
            continue
        for layer, ring in z["filled_polygons"]:
            if layer in ("F.Cu", "B.Cu"):
                zones_by_net_layer.setdefault((z["net"], layer), []).append(ring)

    tracks_by_net_layer = {}
    for t in board["tracks"]:
        if t["kind"] == "segment" and t["net"] and t["layer"] in ("F.Cu", "B.Cu"):
            tracks_by_net_layer.setdefault((t["net"], t["layer"]), []).append(t)

    candidates = []
    # Candidate 1: points along a track on one face over a same-net filled zone on the opposite face.
    for (net, layer), tracks in sorted(tracks_by_net_layer.items()):
        opp = "B.Cu" if layer == "F.Cu" else "F.Cu"
        rings = zones_by_net_layer.get((net, opp), ())
        if not rings:
            continue
        for t in tracks:
            if math.dist(t["start_nm"], t["end_nm"]) < MM:
                continue
            for frac in (0.3, 0.5, 0.7):
                pt = between(t["start_nm"], t["end_nm"], frac)
                if any(pcb._point_in_ring(pt, r) for r in rings):
                    candidates.append((pt, net))

    # Candidate 2: crossing points between same-net F.Cu and B.Cu tracks.
    for (net, layer), f_tracks in sorted(tracks_by_net_layer.items()):
        if layer != "F.Cu":
            continue
        b_tracks = tracks_by_net_layer.get((net, "B.Cu"), ())
        for ft in f_tracks:
            for bt in b_tracks:
                if pcb._seg_seg_dist(ft["start_nm"], ft["end_nm"], bt["start_nm"], bt["end_nm"]) == 0:
                    # Find approximate overlap/crossing by midpoint projection.
                    for frac in (0.25, 0.5, 0.75):
                        pt = between(ft["start_nm"], ft["end_nm"], frac)
                        if pcb._seg_seg_dist(pt, pt, bt["start_nm"], bt["end_nm"]) <= 0.2 * MM:
                            candidates.append((pt, net))

    valid = []
    seen = set()
    via_clearance = 1.2 * MM
    for pt, net in candidates:
        bucket = (pt[0] // 200_000, pt[1] // 200_000, net)
        if bucket in seen:
            continue
        seen.add(bucket)
        if not _outline_clear(board, pt, via_clearance):
            continue
        if any(math.dist(pt, p["pos_nm"]) < via_clearance + max(p["shape"]["size_nm"]) / 2
               for p in board["pads"]):
            continue
        if any(math.dist(pt, v["pos_nm"]) < via_clearance + v["size_nm"] / 2 for v in board["vias"]):
            continue
        if any(t["net"] != net and t["layer"] in ("F.Cu", "B.Cu") and
               pcb._seg_seg_dist(pt, pt, t["start_nm"], t["end_nm"]) < via_clearance + t["width_nm"] / 2
               for t in board["tracks"]):
            continue
        valid.append((pt, net))
        if len(valid) >= 32:
            break
    return select(valid, seed)


def _dangling_stub_site(board, tracks, zone_nets, seed):
    """Find a clean perpendicular dangling stub site that stays clear of other copper."""
    eligible = [t for t in tracks if t["net"] not in zone_nets]
    valid = []
    for t in eligible:
        a, b = t["start_nm"], t["end_nm"]
        seg_len = math.dist(a, b)
        if seg_len < MM:
            continue
        layer = t["layer"]
        w_nm = min(250_000, t["width_nm"])
        stub_len = max(round(0.35 * MM), round(1.5 * t["width_nm"]))
        nx, ny = (a[1] - b[1]) / seg_len, (b[0] - a[0]) / seg_len
        clr = w_nm / 2 + 0.20 * MM
        found_on_track = False
        for frac in (0.5, 0.35, 0.65):
            mid = between(a, b, frac)
            for sign in (1, -1):
                q = (round(mid[0] + sign * nx * stub_len), round(mid[1] + sign * ny * stub_len))
                if not _outline_clear(board, q, clr):
                    continue
                blocked = False
                for ot in board["tracks"]:
                    if ot is t or ot["kind"] != "segment" or ot["layer"] != layer:
                        continue
                    if ot["net"] != t["net"]:
                        if pcb._seg_seg_dist(mid, q, ot["start_nm"], ot["end_nm"]) < clr + ot["width_nm"] / 2:
                            blocked = True
                            break
                    elif pcb._seg_seg_dist(q, q, ot["start_nm"], ot["end_nm"]) < clr + ot["width_nm"] / 2:
                        blocked = True
                        break
                if blocked:
                    continue
                for p in board["pads"]:
                    if layer not in p["cu_layers"]:
                        continue
                    pr = math.hypot(*p["shape"]["size_nm"]) / 2
                    ref_dist = (pcb._seg_seg_dist(mid, q, p["pos_nm"], p["pos_nm"])
                                if p["net"] != t["net"] else math.dist(q, p["pos_nm"]))
                    if ref_dist < clr + pr:
                        blocked = True
                        break
                if blocked:
                    continue
                for v in board["vias"]:
                    if layer not in pcb.via_layers(board, v):
                        continue
                    ref_dist = (pcb._seg_seg_dist(mid, q, v["pos_nm"], v["pos_nm"])
                                if v["net"] != t["net"] else math.dist(q, v["pos_nm"]))
                    if ref_dist < clr + v["size_nm"] / 2:
                        blocked = True
                        break
                if not blocked:
                    valid.append((t, mid, q, w_nm / MM))
                    found_on_track = True
                    break
            if found_on_track:
                break
        if len(valid) >= 32:
            break
    return select(valid, seed)


def _pad_track_sites(pads, tracks):
    return [(t, p) for t in tracks for p in pads if t["net"] == p["net"]
            and p["pos_nm"] in (t["start_nm"], t["end_nm"])
            and t["layer"] in p["cu_layers"]
            and min(p["shape"]["size_nm"]) >= 400_000]


@lru_cache(maxsize=8)
def _parsed_board(clean):
    """Parse one immutable board snapshot once per unique text."""
    return pcb.parse_board(clean)


@lru_cache(maxsize=8)
def _board_clusters(clean):
    """Compute copper clusters once per immutable board text."""
    return pcb._copper_clusters(_parsed_board(clean))


def _zone_fed_pads(clean):
    sites = []
    for net, (_, items, _) in _board_clusters(clean).items():
        for fill in (i for i in items if i.kind == "fill"):
            for land in (i for i in items if "ref" in i.owner and i.layers & fill.layers):
                if not land.meets(fill, fill.layers) or any(
                        t.kind in ("round", "arc") and t.layers & land.layers
                        and land.meets(t, t.layers & land.layers) for t in items):
                    continue
                sites.append((net, land.owner, fill))
    return sites


def bridge(clean, board, pads, tracks, kind, seed):
    """Find a short branch from a real pad. Its source fixes the copper net on refill."""
    targets = {"via_short": board["vias"], "pad_short": pads, "solder_mask_bridge": pads}.get(kind, tracks)
    allow_bridge_refs = set()
    if kind == "solder_mask_bridge":
        for fp in board["root"].find_all("footprint"):
            attr = fp.find("attr")
            allow_node = fp.find("allow_soldermask_bridges")
            allows = (attr is not None and any(attr.atom(i) == "allow_soldermask_bridges"
                                               for i in range(1, len(attr.items)))) or (
                allow_node is not None and (len(allow_node.items) == 1 or allow_node.atom(1) in ("yes", "true"))
            )
            if allows:
                for prop in fp.find_all("property"):
                    if prop.atom(1) == "Reference" and prop.atom(2):
                        allow_bridge_refs.add(prop.atom(2))
    pairs = []
    for target in targets:
        mid = target.get("pos_nm")
        if mid is None:
            mid = between(target["start_nm"], target["end_nm"], .5)
        for pad in pads:
            if not target["net"] or target["net"] == pad["net"]:
                continue
            if kind == "solder_mask_bridge" and pad["ref"] == target["ref"] and pad["ref"] in allow_bridge_refs:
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
    copper = [item for _, items, _ in _board_clusters(clean).values()
              for item in items if item.kind != "fill"]
    # Do not cross a third net on the way to the target. A touch stops
    # inside the trace edge, a crossing continues past its centreline.
    valid = []
    for distance, pad, target, mid, layer in sites:
        a = pad["pos_nm"]
        if kind == "crossing_short":
            mid = between(a, mid, 1 + .3 * MM / distance)
        elif "width_nm" in target:
            mid = between(a, mid, 1 - target["width_nm"] / (4 * distance))
        if not any(layer in i.layers and i.owner["net"] not in (pad["net"], target["net"])
                   and pcb._copper_meets("round", (a, mid, .125 * MM), i.kind, i.shape) for i in copper):
            valid.append((pad, target, mid, layer))
    return select(valid, seed)


def _legal_mask_site(board, pads, seed):
    """Find a legal same-net solder-mask expansion that never exposes a foreign net."""
    mask_pads = [p for p in pads if p["mask_layers"]]
    pad_radius = {id(p): math.hypot(*p["shape"]["size_nm"]) / 2 for p in board["pads"]}
    foreign_by_layer = {}
    for p in board["pads"]:
        if not p["cu_layers"]:
            continue
        for ml in p["mask_layers"]:
            foreign_by_layer.setdefault(ml, []).append(p)
    tracks_by_cu = {}
    for t in board["tracks"]:
        if t["kind"] == "segment":
            tracks_by_cu.setdefault(t["layer"], []).append(t)

    fgap_cache = {}

    def min_foreign_gap_nm(pad, mask_layer):
        key = (id(pad), mask_layer)
        if key in fgap_cache:
            return fgap_cache[key]
        best = float("inf")
        px, py = pad["pos_nm"]
        pr = pad_radius[id(pad)]
        cu_layer = "F.Cu" if mask_layer == "F.Mask" else "B.Cu"
        for other in foreign_by_layer.get(mask_layer, ()):
            if other["net"] == pad["net"]:
                continue
            ox, oy = other["pos_nm"]
            lb = math.hypot(px - ox, py - oy) - pr - pad_radius[id(other)] - other["solder_mask_expansion_nm"]
            if lb < best:
                best = lb
        for t in tracks_by_cu.get(cu_layer, ()):
            if t["net"] == pad["net"]:
                continue
            lb = pcb._seg_seg_dist((px, py), (px, py), t["start_nm"], t["end_nm"]) - pr - t["width_nm"] / 2
            if lb < best:
                best = lb
        fgap_cache[key] = best
        return best

    same_net_sites = []
    safe_margin_sites = []
    for i, pad in enumerate(mask_pads):
        px, py = pad["pos_nm"]
        pr = pad_radius[id(pad)]
        for other in mask_pads[i + 1:]:
            if other["net"] != pad["net"]:
                continue
            shared = set(pad["mask_layers"]) & set(other["mask_layers"])
            if not shared:
                continue
            ox, oy = other["pos_nm"]
            center_d = math.hypot(px - ox, py - oy)
            if center_d > 8 * MM + pr + pad_radius[id(other)]:
                continue
            layer = min(shared)
            fgap = min_foreign_gap_nm(pad, layer)
            if center_d - pr - pad_radius[id(other)] + 0.35 * MM >= fgap:
                continue
            gap = min(pcb._poly_poly_dist_nm(p, q)
                      for p in pad["shape"]["polys"] for q in other["shape"]["polys"])
            need_margin = gap + 0.1 * MM
            if need_margin + 0.25 * MM < fgap:
                same_net_sites.append((gap, pad, other, layer, need_margin))
        layer = min(pad["mask_layers"])
        fgap = min_foreign_gap_nm(pad, layer)
        if fgap >= 0.45 * MM:
            safe_margin_sites.append((fgap, pad, pad, layer, 0.02 * MM))

    if same_net_sites:
        _, pad, target, layer, margin_nm = select(sorted(same_net_sites, key=lambda x: x[0])[:32], seed)
        return pad, target, layer, margin_nm
    if safe_margin_sites:
        _, pad, target, layer, margin_nm = select(sorted(safe_margin_sites, key=lambda x: -x[0])[:32], seed)
        return pad, target, layer, margin_nm
    raise NoSite("no safe same-net solder-mask site")


def mutate(clean, defect_class, seed):
    """Return (copy, JSON record, splice). Select sites in stable source order."""
    board = _parsed_board(clean)
    kind = defect_class
    uid = str(uuid.uuid5(uuid.NAMESPACE_OID, f"{digest(clean)}:{kind}:{seed}"))
    pads = [p for p in board["pads"] if p["net"] and p["cu_layers"]]
    tracks = [t for t in board["tracks"] if t["kind"] == "segment" and t["net"] and not t["locked"]
              and math.dist(t["start_nm"], t["end_nm"]) > max(3 * MM, 5 * t["width_nm"])]
    zone_nets = {z["net"] for z in board["zones"]}
    start = end = board["root"].end - 1
    ids = [uid]

    def segment(a, b, net, width=.25):
        return (f'(segment (start {xy(a)}) (end {xy(b)}) (width {width}) (layer "{layer}") '
                f'{pcb._net_expr_for_board(board, net)} (uuid "{uid}"))')

    if kind == LEGAL:
        # Both endpoints terminate inside the same pad and cross its incoming track.
        track, pad = select(_pad_track_sites(pads, tracks), seed)
        layer = track["layer"]
        a = pad["pos_nm"]
        b = track["end_nm"] if a == track["start_nm"] else track["start_nm"]
        d = min(pad["shape"]["size_nm"]) / (5 * math.dist(a, b))
        mid = between(a, b, d)
        normal = (a[1] - b[1], b[0] - a[0])
        points = [tuple(round(x + sign * d * y) for x, y in zip(mid, normal)) for sign in (-1, 1)]
        ids.append(identity(track))
        replacement = segment(*points, pad["net"])
    elif kind in ("legal_cut_track", "legal_shortened_link"):
        track = select([t for t in tracks if t["net"] not in zone_nets], seed)
        layer = track["layer"]
        a, b = track["start_nm"], track["end_nm"]
        mid = between(a, b, 0.5 if kind == "legal_cut_track" else 0.45)
        node = track["node"].find("end")
        start, end = node.start, track["node"].end
        replacement = (f"(end {xy(mid)})" + clean[node.end:end] +
                       segment(mid, b, track["net"], track["width_nm"] / MM))
        ids = [identity(track), uid] if kind == "legal_shortened_link" else [uid, identity(track)]
        points = [mid, a, b]
    elif kind == "legal_floating_via":
        p, net = _dual_layer_via_site(board, seed)
        layer = "F.Cu/B.Cu"
        points = [p]
        replacement = (f'(via (at {xy(p)}) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") '
                       f'{pcb._net_expr_for_board(board, net)} (uuid "{uid}"))')
    elif kind in ("legal_dangling_stub", "legal_track_touch_short", "legal_pad_short"):
        track, pad = select(_pad_track_sites(pads, tracks), seed)
        layer = track["layer"]
        a = pad["pos_nm"]
        b = track["end_nm"] if a == track["start_nm"] else track["start_nm"]
        frac = min(pad["shape"]["size_nm"]) / (4 * math.dist(a, b))
        q = between(a, b, frac)
        if kind == "legal_dangling_stub":
            normal = (a[1] - b[1], b[0] - a[0])
            r = tuple(round(x + frac * y) for x, y in zip(a, normal))
            points = [q, r]
            ids.append(identity(track))
            replacement = segment(q, r, pad["net"])
        elif kind == "legal_track_touch_short":
            points = [a, q]
            ids.append(identity(track))
            replacement = segment(a, q, pad["net"])
        else:
            points = [q, a]
            ids.append(identity(pad))
            replacement = segment(q, a, pad["net"])
    elif kind == "legal_via_short":
        sites = []
        for v in board["vias"]:
            if not v["net"]:
                continue
            vlayers = set(pcb.via_layers(board, v))
            for t in board["tracks"]:
                if t["kind"] != "segment" or t["net"] != v["net"] or t["layer"] not in vlayers:
                    continue
                if math.dist(t["start_nm"], t["end_nm"]) < 0.4 * MM:
                    continue
                if pcb._seg_seg_dist(v["pos_nm"], v["pos_nm"], t["start_nm"], t["end_nm"]) <= v["size_nm"] / 4:
                    sites.append((v, t))
        v, t = select(sites, seed)
        layer = t["layer"]
        vp = v["pos_nm"]
        far = t["end_nm"] if math.dist(vp, t["start_nm"]) <= math.dist(vp, t["end_nm"]) else t["start_nm"]
        d = max(100_000, min(v["size_nm"] // 4, round(math.dist(vp, far) / 4)))
        q = between(vp, far, d / max(1.0, math.dist(vp, far)))
        points = [q, vp]
        ids.append(identity(v))
        replacement = segment(q, vp, v["net"], min(0.25, t["width_nm"] / MM))
    elif kind == "legal_zone_short":
        zone_sites = [(net, land, fill) for net, land, fill in _zone_fed_pads(clean)
                      if min(land["shape"]["size_nm"]) >= 400_000]
        net, land, fill = select(zone_sites, seed)
        layer, = fill.layers
        cx, cy = land["pos_nm"]
        d = min(land["shape"]["size_nm"]) // 5
        points = [(cx - d, cy), (cx + d, cy)]
        ids.extend([identity(land), identity(fill.owner)])
        replacement = segment(*points, net)
    elif kind == "legal_solder_mask_bridge":
        pad, target, layer, margin_nm = _legal_mask_site(board, pads, seed)
        ids = [identity(pad), identity(target)]
        node = pad["node"]
        margin = node.find("solder_mask_margin")
        start, end = (margin.start, margin.end) if margin else (node.end - 1, node.end - 1)
        replacement = f"(solder_mask_margin {pcb._fmt_num(margin_nm / MM)})"
        points = [pad["pos_nm"], target["pos_nm"]]
    elif kind == "legal_padless_island":
        pad = select([p for p in pads if p["net"] not in zone_nets and min(p["shape"]["size_nm"]) >= 400_000], seed)
        layer = min(pad["cu_layers"])
        cx, cy = pad["pos_nm"]
        d = min(pad["shape"]["size_nm"]) // 5
        points = [(cx - d, cy), (cx + d, cy)]
        ids.append(identity(pad))
        replacement = segment(*points, pad["net"])
    elif kind in ("cut_track", "shortened_link"):
        track = select([t for t in tracks if t["net"] not in zone_nets], seed)
        layer = track["layer"]
        a, b = track["start_nm"], track["end_nm"]
        ids.append(identity(track))
        # Retain the original UUID on the first half.
        left = between(a, b, .31 if kind == "cut_track" else .45)
        right = between(a, b, .69) if kind == "cut_track" else b
        node = track["node"].find("end")
        start, end = node.start, node.end
        replacement = f"(end {xy(left)})"
        if kind == "cut_track":
            end = track["node"].end
            replacement += clean[node.end:end] + segment(right, b, track["net"], track["width_nm"] / MM)
        else:
            ids.remove(uid)
        points = [left, right, a]
    elif kind == "dangling_stub":
        track, p, q, stub_w_mm = _dangling_stub_site(board, tracks, zone_nets, seed)
        layer = track["layer"]
        ids.append(identity(track))
        points = [p, q]
        replacement = segment(p, q, track["net"], stub_w_mm)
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
            points.append((p[0] + MM, p[1]))
            replacement = segment(*points, net)
    elif kind == "zone_short":
        # Refill clears loose copper. Short a zone through a land fed only
        # by that pour, with no trace on the land to provide a second path.
        sites = []
        for net, land, fill in _zone_fed_pads(clean):
            for p in pads:
                if p["net"] != net and fill.layers.intersection(p["cu_layers"]):
                    a, b = p["pos_nm"], land["pos_nm"]
                    sites.append((math.dist(a, b), p, land, fill))
        _, pad, target, zone = select(sorted(sites, key=lambda s: s[0])[:12], seed)
        layer, = zone.layers
        points = [pad["pos_nm"], target["pos_nm"]]
        ids.extend([identity(target), identity(zone.owner)])
        replacement = segment(*points, pad["net"])
    else:
        pad, target, mid, layer = bridge(clean, board, pads, tracks, kind, seed)
        a = pad["pos_nm"]
        ids.append(identity(target))
        points = [a, mid]
        if kind == "solder_mask_bridge":
            ids[0] = identity(pad)
            node = pad["node"]
            margin = node.find("solder_mask_margin")
            start, end = (margin.start, margin.end) if margin else (node.end - 1, node.end - 1)
            gap = min(pcb._poly_poly_dist_nm(p, q)
                      for p in pad["shape"]["polys"] for q in target["shape"]["polys"])
            replacement = f"(solder_mask_margin {pcb._fmt_num(gap / MM + .1)})"
        else:
            replacement = segment(*points, pad["net"])
    changed = clean[:start] + replacement + clean[end:]
    record = dict(
        seed=seed,
        defect_class=kind,
        base_class=base_class(kind),
        is_negative_control=kind in NEGATIVE_CONTROLS,
        object_identities=ids,
        layer=layer,
        coordinates_mm=[[x / MM, y / MM] for x, y in points],
        expected_fault_class=CLASSES[kind],
        clean_sibling_hash=digest(clean),
    )
    return changed, record, (start, end, replacement)


def native_check(clean, changed, record):
    """Pure-Python HyperRoute geometry check fallback when no C++ checker binary is supplied."""
    board = pcb.parse_board(changed)
    kind = record["defect_class"]
    primary, *others = record["object_identities"]
    if kind in ("solder_mask_bridge", "legal_solder_mask_bridge"):
        pads = {identity(p): p for p in board["pads"]}
        a, b = pads[primary], pads[others[0]]
        margin = a["solder_mask_expansion_nm"] + b["solder_mask_expansion_nm"]
        return a["net"] != b["net"] and any(pcb._poly_poly_dist_nm(p, q) <= margin
                                            for p in a["shape"]["polys"] for q in b["shape"]["polys"])
    clusters = pcb._copper_clusters(board)
    objects = {identity(i.owner): i for _, items, _ in clusters.values() for i in items}
    site = objects[primary]
    net = site.owner["net"]
    if kind in ("cut_track", "shortened_link", "padless_island", "floating_via",
                "legal_cut_track", "legal_shortened_link", "legal_padless_island"):
        _, items, groups = clusters[net]
        if kind in ("padless_island", "floating_via", "legal_padless_island"):
            return any(len(g) == 1 and items[g[0]] is site for g in groups)
        old = pcb._copper_clusters(pcb.parse_board(clean))[net][2]
        return len(groups) > len(old) and (not others or all(
            not {primary, others[0]} <= {identity(items[i].owner) for i in g} for g in groups))
    if kind == "legal_floating_via":
        _, items, _ = clusters[net]
        touched = {l for l in site.layers
                   if any(i is not site and l in i.layers and site.meets(i, {l}) for i in items)}
        return len(touched) <= 1
    if kind in ("dangling_stub", "legal_dangling_stub"):
        for end in (site.owner["start_nm"], site.owner["end_nm"]):
            if not any(i is not site and site.layers & i.layers and
                       pcb._copper_meets("round", (end, end, 0), i.kind, i.shape)
                       for i in clusters[net][1]):
                return True
        return False
    if kind not in NEGATIVE_CONTROLS:
        target = objects[others[0]]
        shared = site.layers & target.layers
        return bool(shared and target.owner["net"] != net and site.meets(target, shared))
    return any(other != net and i.kind != "fill" and site.layers & i.layers
               and site.meets(i, site.layers & i.layers)
               for other, (_, items, _) in clusters.items() for i in items)


def find_native_checker(explicit=None):
    """Locate kr_local_board_check when supplied via CLI flag or KR_LOCAL_CHECK."""
    candidate = explicit or os.environ.get("KR_LOCAL_CHECK")
    if not candidate:
        return None
    path = Path(candidate)
    return path if path.is_file() else None


def run_cpp_drc(binary, path):
    """Run HyperRoute's native C++ physical DRC checker on one disposable board."""
    proc = subprocess.run([str(binary), "--physical-drc", str(path)],
                          check=True, capture_output=True, text=True, timeout=120)
    data = json.loads(proc.stdout)
    if data.get("schema_version") != 1 or data.get("coordinate_units") != "mm":
        raise ValueError("unexpected native C++ DRC report schema")
    return data


def drc(path):
    report = path.with_suffix(".json")
    report.unlink(missing_ok=True)
    subprocess.run(["kicad-cli", "pcb", "drc", "--refill-zones", "--format", "json",
                    "--all-track-errors", "--units", "mm", "--severity-all", "-o", report.name, path.name],
                   cwd=path.parent, check=True, capture_output=True, timeout=300)
    return json.loads(report.read_bytes())


def findings(report, *, check_caps=True):
    if report.get("coordinate_units") != "mm":
        raise ValueError("unknown coordinate units")
    if check_caps:
        if len(report["unconnected_items"]) >= physical_compare.OPEN_CAP:
            raise ValueError("truncated unconnected_items at cap")
        counts = Counter(v["type"] for v in report["violations"] if not v.get("excluded"))
        for kind, count in counts.items():
            if count >= physical_compare.DRC_TYPE_CAP:
                raise ValueError(f"saturated DRC type {kind} ({count})")
    return Counter((v["type"], tuple(sorted((i["uuid"], i["pos"]["x"], i["pos"]["y"])
                                            for i in v["items"])))
                   for v in report["violations"] + report["unconnected_items"] if not v.get("excluded"))


def _checked_kinds(record):
    fault = record["expected_fault_class"]
    if fault == "legal":
        parent = base_class(record["defect_class"])
        parent_fault = DEFECT_CLASSES.get(parent, "short")
        kinds = set(KINDS.get(parent_fault, {parent_fault})) | set(KINDS["short"])
        if parent == "floating_via":
            kinds |= {"hole_clearance", "hole_to_hole", "copper_edge_clearance"}
        return kinds
    return set(KINDS.get(fault, {fault}))


def site_local_hit(before_report, after_report, record, *, check_caps=True):
    """Evaluate whether a physical DRC diff contains a matching fault at the mutated site."""
    before = findings(before_report, check_caps=check_caps)
    after = findings(after_report, check_caps=check_caps)
    fault = record["expected_fault_class"]
    kinds = _checked_kinds(record)
    if fault == "legal":
        required = record["object_identities"][:1]
    else:
        required = record["object_identities"][:2 if fault in ("short", "solder_mask_bridge") else 1]

    # KiCad gives the item's origin (track start), not the intersection.
    # Require that origin at this site as well as the involved object IDs.
    def at_site(items):
        near = any(uid == required[0] and any(math.dist((x, y), p) <= .0002
                                              for p in record["coordinates_mm"])
                   for uid, x, y in items)
        return near and set(required).issubset(uid for uid, _, _ in items)

    return any(k in kinds and at_site(items) for k, items in after - before)


def compare(record, baseline, report, native):
    fault = record["expected_fault_class"]
    if report is None or baseline is None:
        return "unobservable"
    before, after = findings(baseline), findings(report)
    if record["defect_class"] == CONTROL and not all(
            after[k] >= n for k, n in before.items() if k[0] == "via_dangling"):
        return "disagree"
    kinds = _checked_kinds(record)
    if fault == "legal" and any(c["key"] in kinds for c in report.get("ignored_checks", [])):
        return "unobservable"
    local = site_local_hit(baseline, report, record)
    if native is None:
        return "unsupported"
    if fault == "legal":
        return "disagree" if native or local else "supported_agree"
    if not local:
        return "unobservable"
    return "supported_agree" if native else "disagree"


def _confusion_bucket(record, state):
    if state in ("unsupported", "unobservable", "skipped"):
        return state
    if record.get("expected_fault_class") == "legal":
        return "tn" if state == "supported_agree" else "fp"
    return "tp" if state == "supported_agree" else "fn"


def _write_reproducer(reproducer_dir, source, clean, changed, row):
    out = Path(reproducer_dir) / f"{source.stem}_{row['defect_class']}_seed{row['seed']}"
    out.mkdir(parents=True, exist_ok=True)
    (out / "clean.kicad_pcb").write_bytes(clean.encode())
    if changed is not None:
        (out / "mutated.kicad_pcb").write_bytes(changed.encode())
    for suffix in (".kicad_pro", ".kicad_dru"):
        sibling = source.with_suffix(suffix)
        if sibling.exists():
            shutil.copyfile(sibling, out / ("clean" + suffix))
            if changed is not None:
                shutil.copyfile(sibling, out / ("mutated" + suffix))
    (out / "reproducer.json").write_text(json.dumps(row, sort_keys=True, indent=2) + "\n",
                                         encoding="utf-8", newline="\n")
    return str(out)


def run(source, cases, checker=None, oracle=drc, *, native_checker_bin=None,
        require_native_cpp=False, jobs=1, reproducer_dir=None):
    source = Path(source)
    original = source.read_bytes()
    original_sha = hashlib.sha256(original).hexdigest()
    cpp_bin = find_native_checker(native_checker_bin) if checker is None else None
    if require_native_cpp and checker is None and cpp_bin is None:
        raise ValueError("native C++ checker binary (KR_LOCAL_CHECK) is required")
    if checker is None and cpp_bin is None:
        checker = native_check
    checker_mode = "native_cpp" if cpp_bin is not None else "callable"

    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder:
        base_dir = Path(folder) / "baseline"
        base_dir.mkdir()
        base_path = base_dir / source.name
        for suffix in (".kicad_pro", ".kicad_dru"):
            sibling = source.with_suffix(suffix)
            if sibling.exists():
                shutil.copyfile(sibling, base_path.with_suffix(suffix))

        def observe(work_path, text):
            work_path.write_bytes(text.encode())
            try:
                report = oracle(work_path)
            except (OSError, subprocess.SubprocessError, ValueError):
                return None
            if work_path.read_bytes() != text.encode():
                raise ValueError("oracle changed disposable board")
            if report and report.get("kicad_version") == "10.0.9":
                try:
                    findings(report)
                except (ValueError, TypeError, KeyError):
                    return None
                return report
            return None

        def observe_cpp(work_path, text):
            work_path.write_bytes(text.encode())
            try:
                report = run_cpp_drc(cpp_bin, work_path)
            except (OSError, subprocess.SubprocessError, ValueError):
                return None
            if work_path.read_bytes() != text.encode():
                raise ValueError("native C++ checker changed disposable board")
            return report

        clean_orig = original.decode()
        _parsed_board(clean_orig)
        _board_clusters(clean_orig)
        baseline = observe(base_path, clean_orig)
        cpp_baseline = observe_cpp(base_path, clean_orig) if cpp_bin is not None else None

        def eval_case(index, kind, seed):
            case_dir = Path(folder) / f"case_{index:04d}"
            case_dir.mkdir()
            path = case_dir / source.name
            for suffix in (".kicad_pro", ".kicad_dru"):
                sibling = source.with_suffix(suffix)
                if sibling.exists():
                    shutil.copyfile(sibling, path.with_suffix(suffix))
            clean = clean_orig
            before = baseline
            cpp_before = cpp_baseline
            changed = None
            row = dict(seed=seed, defect_class=kind, base_class=base_class(kind),
                       is_negative_control=kind in NEGATIVE_CONTROLS)
            try:
                if kind == CONTROL:
                    clean, prior, _ = mutate(clean, "floating_via", seed)
                    before = observe(path, clean)
                    if not before or not any(k == "via_dangling" and any(
                            i[0] == prior["object_identities"][0] for i in items)
                            for k, items in findings(before)):
                        before = None
                    if cpp_bin is not None:
                        cpp_before = observe_cpp(path, clean)
                changed, record, splice = mutate(clean, kind, seed)
                if (changed, record, splice) != mutate(clean, kind, seed):
                    raise ValueError("non-deterministic replay")
                row.update(record)
                report = observe(path, changed)
                verify_site(clean, path.read_bytes().decode(), *splice)
                if cpp_bin is not None:
                    cpp_after = observe_cpp(path, changed)
                    if cpp_before is None or cpp_after is None:
                        native = None
                    else:
                        if kind == CONTROL:
                            b_f, a_f = findings(cpp_before, check_caps=False), findings(cpp_after, check_caps=False)
                            kept = all(a_f[k] >= n for k, n in b_f.items() if k[0] == "via_dangling")
                            native = kept and site_local_hit(cpp_before, cpp_after, record, check_caps=False)
                        else:
                            native = site_local_hit(cpp_before, cpp_after, record, check_caps=False)
                        row["native_new_findings"] = sorted(
                            k for k, _ in (findings(cpp_after, check_caps=False) -
                                           findings(cpp_before, check_caps=False)).elements())
                        row["verify_routes_foreign_delta"] = (
                            cpp_after.get("verify_routes_foreign_violations", 0) -
                            cpp_before.get("verify_routes_foreign_violations", 0)
                        )
                else:
                    native = checker(clean, changed, record)
                state = compare(record, before, report, native)
                row.update(native=native, mutation_sha256=digest(changed))
                if before and report:
                    row["new_findings"] = sorted(k for k, _ in (findings(report) - findings(before)).elements())
            except NoSite as exc:
                state = "skipped"
                row.update(reason=str(exc))
            row["state"] = state
            row["confusion_bucket"] = _confusion_bucket(row, state)
            if state != "supported_agree":
                row["reproducer"] = dict(
                    board=source.name,
                    sha256=original_sha,
                    seed=seed,
                    defect_class=kind,
                    kicad="10.0.9",
                )
                if reproducer_dir is not None:
                    row["reproducer"]["path"] = _write_reproducer(reproducer_dir, source, clean, changed, row)
            return row

        indexed = list(enumerate(cases))
        if jobs > 1 and len(indexed) > 1:
            with ThreadPoolExecutor(max_workers=jobs) as pool:
                rows = list(pool.map(lambda item: eval_case(item[0], item[1][0], item[1][1]), indexed))
        else:
            rows = [eval_case(i, kind, seed) for i, (kind, seed) in indexed]

    if source.read_bytes() != original:
        raise ValueError("input changed")

    matrix = {}
    confusion = {}
    for row in rows:
        matrix.setdefault(row["defect_class"], dict.fromkeys(STATES, 0))[row["state"]] += 1
        confusion.setdefault(row["base_class"], dict.fromkeys(CONFUSION_KEYS, 0))[row["confusion_bucket"]] += 1
    return dict(
        checker=checker_mode,
        matrix=matrix,
        confusion_matrix=confusion,
        rows=rows,
        passed=bool(rows) and all(row["state"] == "supported_agree" for row in rows),
    )


def verify_seed_replay(source, cases, **kwargs):
    """Run the same seeded cases twice and confirm byte-identical mutation digests and verdicts."""
    first = run(source, cases, **kwargs)
    second = run(source, cases, **kwargs)
    if first != second:
        raise ValueError("seed replay produced different results")
    return first


def _summarize_drift_pair(pinned_raw, upstream_raw):
    """Compare pinned KiCad 10.0.9 DRC JSON against upstream KiCad JSON using Item 845."""
    comp = physical_compare.compare_reports(pinned_raw, upstream_raw)
    pinned_counts = Counter(f"{v['severity']}/{v['type']}"
                            for v in pinned_raw["violations"] + pinned_raw["unconnected_items"])
    upstream_counts = Counter(f"{v['severity']}/{v['type']}"
                              for v in upstream_raw["violations"] + upstream_raw["unconnected_items"])
    delta = upstream_counts.copy()
    delta.subtract(pinned_counts)
    count_delta = {k: v for k, v in sorted(delta.items()) if v}
    return dict(
        pinned=dict(version=pinned_raw.get("kicad_version", "unknown"),
                    total=sum(pinned_counts.values()), kinds=dict(sorted(pinned_counts.items()))),
        upstream=dict(version=upstream_raw.get("kicad_version", "unknown"),
                      total=sum(upstream_counts.values()), kinds=dict(sorted(upstream_counts.items()))),
        count_delta=count_delta,
        physical_verdict=comp.new_physical_verdict.value,
        new_physical_findings=len(comp.new_violations),
        reasons=list(comp.reasons),
        drifted=bool(count_delta) or comp.new_physical_verdict != physical_compare.Verdict.CLEAN,
    )


def compare_drift(boards, out_dir, *, pinned_cmd=("kicad-cli",), upstream_cmd=None,
                  upstream_image="kicad/kicad:nightly", runner=None):
    """Compare pinned KiCad 10.0.9 against upstream KiCad across identical board copies."""
    run_fn = subprocess.run if runner is None else runner
    out_dir = Path(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    rows = {}
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as root:
        for board_path in boards:
            src = Path(board_path)
            raw = {}
            for label in ("pinned", "upstream"):
                work = Path(root) / label / src.stem
                work.mkdir(parents=True, exist_ok=True)
                for suffix in (".kicad_pcb", ".kicad_pro", ".kicad_dru"):
                    if src.with_suffix(suffix).is_file():
                        shutil.copyfile(src.with_suffix(suffix), work / (src.stem + suffix))
                if label == "pinned":
                    cmd = list(pinned_cmd)
                elif upstream_cmd is not None:
                    cmd = list(upstream_cmd)
                else:
                    cmd = ["docker", "run", "--rm", "--network=none", "--user", "0:0",
                           "--volume", f"{work}:/work", "--workdir", "/work",
                           "--entrypoint", "kicad-cli", upstream_image]
                run_fn(cmd + ["pcb", "drc", "--refill-zones", "--format", "json",
                              "--units", "mm", "--severity-error", "--severity-warning",
                              "-o", "report.json", src.stem + ".kicad_pcb"],
                       cwd=work, check=True)
                raw[label] = json.loads((work / "report.json").read_bytes())
            rows[src.stem] = _summarize_drift_pair(raw["pinned"], raw["upstream"])
    report = dict(boards=rows, any_drift=any(r["drifted"] for r in rows.values()))
    (out_dir / "report.json").write_text(json.dumps(report, sort_keys=True, indent=2) + "\n",
                                         encoding="utf-8", newline="\n")
    return report


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("board", nargs="?", type=Path)
    parser.add_argument("--seed", type=int, default=0)
    parser.add_argument("--count", type=int, default=len(CLASSES))
    parser.add_argument("--defect", choices=CLASSES)
    parser.add_argument("--native-checker", type=Path, default=None)
    parser.add_argument("--require-native-cpp", action="store_true")
    parser.add_argument("--jobs", type=int, default=1)
    parser.add_argument("--reproducer-dir", type=Path, default=None)
    parser.add_argument("--drift", action="store_true",
                        help="Compare pinned KiCad 10.0.9 against upstream KiCad on --boards.")
    parser.add_argument("--boards", nargs="*", type=Path, default=[])
    parser.add_argument("--out", type=Path, default=Path("drift"))
    parser.add_argument("--upstream-image", default="kicad/kicad:nightly")
    parser.add_argument("--upstream-cmd", default=None)
    args = parser.parse_args(argv)
    if args.drift:
        if not args.boards:
            parser.error("--drift requires --boards")
        ucmd = shlex.split(args.upstream_cmd) if args.upstream_cmd else None
        report = compare_drift(args.boards, args.out, upstream_cmd=ucmd, upstream_image=args.upstream_image)
        print(json.dumps(report, sort_keys=True, indent=2))
        return 0
    if args.board is None:
        parser.error("board is required unless --drift is set")
    pool = list(CLASSES)
    cases = [(args.defect or select(pool, i), args.seed + i) for i in range(args.count)]
    result = run(
        args.board,
        cases,
        native_checker_bin=args.native_checker,
        require_native_cpp=args.require_native_cpp,
        jobs=max(1, args.jobs),
        reproducer_dir=args.reproducer_dir,
    )
    print(json.dumps(result, sort_keys=True, indent=2))
    return int(not result["passed"])


if __name__ == "__main__":
    raise SystemExit(main())
