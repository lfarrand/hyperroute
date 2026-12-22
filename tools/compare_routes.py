#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Compare two routed copies of one board: who routed which connection, and what each net cost.

Usage:
  python3 tools/compare_routes.py A.kicad_pcb B.kicad_pcb [--labels ours,theirs] [--md FILE] [--json FILE]
      [--detours] [--detour-ratio 3] [--detour-vias 2]
      [--paths] [--gap-mm 0.2] [--vias] [--escape-mm 2.0] [--planes-from ORIGINAL.kicad_pcb]
  python3 tools/compare_routes.py survey ORIGINAL.kicad_pcb ROUTED.kicad_pcb
  python3 tools/compare_routes.py dump BOARD.kicad_pcb BOARD.routes.json
  python3 tools/compare_routes.py explain REPORT.json [--md FILE]

A and B are the same board routed by two routers (for example the `*.routed.kicad_pcb` files
`tools/kicad_roundtrip.py run` leaves behind). The comparison prints:

* per board: connections, connections routed, vias, track length, length per layer;
* per connection either router left unrouted: its two pads and whether the other router joined
  them. A router's unrouted connections are the shortest pad-to-pad links between the pieces
  ("islands") its copper leaves a net in: a net in k pieces has k - 1 of them, which is how
  KiCad's ratsnest counts. The tool prints KiCad's own count beside its own and says so when
  they differ (they can where a filled zone joins pads: zones are not followed);
* per net that differs: pads, connections routed, vias, track length and layers, for each router;
* with --detours, the shortest copper paths for the pad-centre tree of each net. JSON includes
  all pairs. Markdown shows flagged pairs first. A missing path has no length or via count.
  A zero airline has no ratio. The limits use the saved item 120 designer survey;
* with --paths, for each connection A misses and B makes: B's copper between the two pads (its
  length, vias and layers), and the nets of A whose copper lies within --gap-mm of it, with how
  each router routed those nets;
* with --vias, each router's vias by cause: beside a single-layer (SMD) pad of their net (within
  --escape-mm, an escape), or mid-route; and by kind of net: one the original board gave a copper
  zone (--planes-from, a plane net) or a signal net. A net whose pads are all through-hole needs
  no via to reach a pad, so its vias are listed apart.

`survey` prints the designer comparison as JSON. Supply two copies of the same board.
`dump` writes what was read from a board as JSON, and a `.json` path is accepted wherever a
board is: the comparison itself never needs KiCad. `explain` groups the unrouted connections of
a hyperroute `--report` written with `--explain-unrouted` by cause.

The Python reader finds direct copper contacts. KiCad CLI supplies the independent open count.
Lengths are millimetres, in KiCad's orientation (y down; `--explain-unrouted` prints y up).
"""
import argparse
import heapq
import json
import math
import os
import re
import sys

import route_quality


# ---------------------------------------------------------------------------------------------
# The data: {"board": name, "kicad_unconnected": N or None, "layers": [copper layer names, top
# first], "zone_nets": [...], "nets": {name: {"pads": [...], "tracks": [...], "vias": [...],
# "links": [[item, item], ...]}}}. An item is named "p3", "t0" or "v1": its kind and its index
# in the net's list. A link says two items touch, as KiCad's connectivity sees it.
# ---------------------------------------------------------------------------------------------

class UnionFind:
    def __init__(self):
        self.parent = {}

    def find(self, x):
        self.parent.setdefault(x, x)
        root = x
        while self.parent[root] != root:
            root = self.parent[root]
        while self.parent[x] != root:
            self.parent[x], x = root, self.parent[x]
        return root

    def union(self, a, b):
        ra, rb = self.find(a), self.find(b)
        if ra != rb:
            self.parent[max(ra, rb)] = min(ra, rb)


def pad_key(pad):
    return f"{pad['ref']}-{pad['pin']}"


def islands(net):
    """The net's pads grouped by the copper that joins them: a list of lists of pad indices,
    each sorted, the list ordered by its first pad."""
    uf = UnionFind()
    for a, b in net.get("links", []):
        uf.union(a, b)
    groups = {}
    for i in range(len(net["pads"])):
        groups.setdefault(uf.find(f"p{i}"), []).append(i)
    return sorted(groups.values())


def _dist(p, q):
    return math.hypot(p["x"] - q["x"], p["y"] - q["y"])


def missed_connections(net):
    """The connections a router left unrouted on this net: for k islands, the k - 1 shortest
    pad-to-pad links that would join them (Prim from the first island; ties to the lower pad
    indices). Each is (pad index, pad index, mm)."""
    isl = islands(net)
    if len(isl) < 2:
        return []
    pads = net["pads"]
    joined, rest, out = list(isl[0]), isl[1:], []
    while rest:
        best = None
        for g, group in enumerate(rest):
            for j in group:
                for i in joined:
                    cand = (_dist(pads[i], pads[j]), i, j, g)
                    if best is None or cand < best:
                        best = cand
        d, i, j, g = best
        out.append((i, j, d))
        joined.extend(rest.pop(g))
    return out


def joined(net, i, j):
    """Whether pads i and j of the net are joined by its copper."""
    return any(i in g and j in g for g in islands(net))


def net_stats(net):
    layers = {}
    for t in net["tracks"]:
        layers[t["layer"]] = layers.get(t["layer"], 0.0) + track_len(t)
    return {"pads": len(net["pads"]), "connections": max(0, len(net["pads"]) - 1),
            "routed": len(net["pads"]) - len(islands(net)) if net["pads"] else 0,
            "vias": len(net["vias"]), "track_mm": sum(layers.values()), "segments": len(net["tracks"]),
            "layers": layers}


def _arc_geom(x1, y1, mx, my, x2, y2):
    """Circle (cx, cy, r, ang1, sweep) for a 3-point arc from (x1, y1) through (mx, my) to
    (x2, y2), or None when the three points are collinear or degenerate."""
    d = 2.0 * (x1 * (my - y2) + mx * (y2 - y1) + x2 * (y1 - my))
    if abs(d) < 1e-12:
        return None
    a1, am, a2 = x1 * x1 + y1 * y1, mx * mx + my * my, x2 * x2 + y2 * y2
    cx = (a1 * (my - y2) + am * (y2 - y1) + a2 * (y1 - my)) / d
    cy = (a1 * (x2 - mx) + am * (x1 - x2) + a2 * (mx - x1)) / d
    r = math.hypot(x1 - cx, y1 - cy)
    if r <= 0.0:
        return None
    ang1 = math.atan2(y1 - cy, x1 - cx)
    angm = math.atan2(my - cy, mx - cx)
    ang2 = math.atan2(y2 - cy, x2 - cx)
    two_pi = 2.0 * math.pi
    dm = (angm - ang1) % two_pi
    d2 = (ang2 - ang1) % two_pi
    sweep = d2 if dm < d2 else -(two_pi - d2)
    return cx, cy, r, ang1, sweep


def _arc_points(x1, y1, mx, my, x2, y2, max_sagitta=0.005):
    """Approximate a 3-point circular arc as a polyline with sagitta <= max_sagitta mm."""
    g = _arc_geom(x1, y1, mx, my, x2, y2)
    if g is None:
        return [(x1, y1), (x2, y2)]
    cx, cy, r, ang1, sweep = g
    theta_sag = 2.0 * math.acos(max(-1.0, 1.0 - max_sagitta / r)) if r > max_sagitta else math.pi / 2.0
    step = min(theta_sag, math.radians(10.0))
    n = max(2, int(math.ceil(abs(sweep) / step)))
    return [(x1, y1)] + [
        (cx + r * math.cos(ang1 + sweep * k / n), cy + r * math.sin(ang1 + sweep * k / n))
        for k in range(1, n)
    ] + [(x2, y2)]


def track_len(t):
    if "length" in t:
        return t["length"]
    if t.get("mid") is not None:
        g = _arc_geom(t["x1"], t["y1"], t["mid"][0], t["mid"][1], t["x2"], t["y2"])
        if g is not None:
            return g[2] * abs(g[4])
    return math.hypot(t["x2"] - t["x1"], t["y2"] - t["y1"])


def board_stats(board):
    total = {"pads": 0, "connections": 0, "routed": 0, "vias": 0, "track_mm": 0.0, "segments": 0, "layers": {}}
    for net in board["nets"].values():
        s = net_stats(net)
        for k in ("pads", "connections", "routed", "vias", "track_mm", "segments"):
            total[k] += s[k]
        for layer, mm in s["layers"].items():
            total["layers"][layer] = total["layers"].get(layer, 0.0) + mm
    return total


def check_same_board(a, b):
    """Problems that make two boards not comparable, as text: nets or pads one has and the
    other lacks. Pads are matched by position in the net's list, so they must agree."""
    problems = []
    for name in sorted(set(a["nets"]) | set(b["nets"])):
        na, nb = a["nets"].get(name), b["nets"].get(name)
        if na is None or nb is None:
            if (na or nb)["pads"]:
                problems.append(f"net {name} is only in {'the first' if nb is None else 'the second'} board")
            continue
        ka, kb = [pad_key(p) for p in na["pads"]], [pad_key(p) for p in nb["pads"]]
        if ka != kb:
            problems.append(f"net {name}: the pads differ ({len(ka)} against {len(kb)})")
    return problems


def quality(board):
    return route_quality.measure(board, islands, _arc_geom)


_GROUP_ORDER = ("ground", "power", "clock", "diff_pair", "bus", "signal")


def classify_net_group(net_name, plane_nets=(), custom_groups=None):
    """Classify a net name into a deterministic survey group."""
    if custom_groups and net_name in custom_groups:
        return custom_groups[net_name]
    upper = (net_name or "").upper()
    if any(tok in upper for tok in ("GND", "VSS", "0V")):
        return "ground"
    if (net_name in plane_nets or upper.startswith("+") or
            any(tok in upper for tok in ("VCC", "VDD", "VIN", "VBUS", "VBAT", "VSYS", "3V3", "5V", "PWR"))):
        return "power"
    if any(tok in upper for tok in ("CLK", "CLOCK", "SCK", "SCLK", "MCLK", "XTAL", "OSC")):
        return "clock"
    if re.search(r"(?:_P|_N|\+|-|_DP|_DN|_DP\d+|_DN\d+)$", upper) and len(upper) > 2:
        return "diff_pair"
    if re.search(r"(?:[A-Z_]+)\d+$", upper) and not upper.startswith("NET-("):
        return "bus"
    return "signal"


def net_group_table(result, plane_nets=(), custom_groups=None):
    """Aggregate before/after routed counts, track length (mm), and vias by net group."""
    planes = set(plane_nets or ())
    buckets = {}
    for row in result["nets"]:
        grp = classify_net_group(row["net"], planes, custom_groups)
        b = buckets.setdefault(grp, {
            "group": grp,
            "nets": 0,
            "connections": 0,
            "a_routed": 0,
            "b_routed": 0,
            "a_track_mm": 0.0,
            "b_track_mm": 0.0,
            "a_vias": 0,
            "b_vias": 0,
        })
        sa, sb = row["a"], row["b"]
        b["nets"] += 1
        b["connections"] += sa["connections"]
        b["a_routed"] += sa["routed"]
        b["b_routed"] += sb["routed"]
        b["a_track_mm"] += sa["track_mm"]
        b["b_track_mm"] += sb["track_mm"]
        b["a_vias"] += sa["vias"]
        b["b_vias"] += sb["vias"]

    order_idx = {name: i for i, name in enumerate(_GROUP_ORDER)}
    rows = []
    for grp in sorted(buckets, key=lambda g: (order_idx.get(g, len(_GROUP_ORDER)), g)):
        b = buckets[grp]
        b["a_track_mm"] = round(b["a_track_mm"], 3)
        b["b_track_mm"] = round(b["b_track_mm"], 3)
        b["delta_track_mm"] = round(b["b_track_mm"] - b["a_track_mm"], 3)
        b["delta_vias"] = b["b_vias"] - b["a_vias"]
        rows.append(b)
    return rows


def localize_zone_drc_violations(drc_report, board):
    """Localize KiCad DRC zone violations to the nearest pad of the net instead of the first zone corner."""
    nets = board.get("nets", {})
    localized = []
    for viol in drc_report.get("violations", []):
        vtype = viol.get("type", "")
        desc = viol.get("description", "")
        items = viol.get("items", []) or []
        is_zone_viol = ("zone" in vtype.lower() or "copper_sliver" in vtype.lower() or
                        any("zone" in (it.get("description", "") or "").lower() for it in items))
        entry = dict(viol)
        if not is_zone_viol or not items:
            localized.append(entry)
            continue

        pos = items[0].get("pos") or {}
        rx, ry = pos.get("x"), pos.get("y")
        if rx is None or ry is None:
            localized.append(entry)
            continue

        # Identify net name from violation metadata or item description (`[NET]`).
        net_name = viol.get("net") or ""
        if not net_name:
            for it in items:
                m = re.search(r"\[([^\]]+)\]", it.get("description", "") or "")
                if m and m.group(1) in nets:
                    net_name = m.group(1)
                    break
        if not net_name or net_name not in nets:
            localized.append(entry)
            continue

        pads = nets[net_name].get("pads", [])
        if not pads:
            localized.append(entry)
            continue

        layer = viol.get("layer") or ""
        best_same = None
        best_any = None
        for pad in sorted(pads, key=lambda p: (pad_key(p), p.get("x", 0.0), p.get("y", 0.0))):
            d = math.hypot(pad["x"] - rx, pad["y"] - ry)
            if best_any is None or d < best_any[0] - 1e-9:
                best_any = (d, pad)
            if layer and layer in (pad.get("layers") or []):
                if best_same is None or d < best_same[0] - 1e-9:
                    best_same = (d, pad)
        chosen = best_same or best_any
        if chosen is not None:
            dist_mm, pad = chosen
            entry["original_pos"] = {"x": rx, "y": ry}
            entry["localized_pos"] = {"x": pad["x"], "y": pad["y"]}
            entry["nearest_pad"] = pad_key(pad)
            entry["distance_from_reported_mm"] = round(dist_mm, 3)
            entry["localized_to_pad"] = True
            entry["net"] = net_name
            entry["description"] = desc
        localized.append(entry)
    return localized


def compare(a, b):
    """Per-net and per-connection comparison of two routed copies of one board.

    Returns {"problems", "totals": [A, B], "nets": [...], "net_groups": [...], "missed": [...],
    "quality": [A, B]}. Each quality report gives the board totals and the results for each net class.
    `nets` has a row for every net both boards have; `net_groups` aggregates before/after length
    and vias by net group; `missed` has one row per connection either router left unrouted,
    with `missed_by` (0 for A, 1 for B) and `other_routed`."""
    problems = check_same_board(a, b)
    nets, missed = [], []
    for name in sorted(set(a["nets"]) & set(b["nets"])):
        na, nb = a["nets"][name], b["nets"][name]
        if [pad_key(p) for p in na["pads"]] != [pad_key(p) for p in nb["pads"]]:
            continue
        sa, sb = net_stats(na), net_stats(nb)
        nets.append({"net": name, "a": sa, "b": sb})
        for who, (mine, other) in enumerate(((na, nb), (nb, na))):
            for i, j, d in missed_connections(mine):
                missed.append({"net": name, "missed_by": who, "pad_a": pad_key(mine["pads"][i]),
                               "pad_b": pad_key(mine["pads"][j]), "i": i, "j": j, "mm": d,
                               "at": [mine["pads"][i]["x"], mine["pads"][i]["y"]],
                               "other_routed": joined(other, i, j)})
    planes = set(a.get("zone_nets", [])) | set(b.get("zone_nets", []))
    res = {"problems": problems, "totals": [board_stats(a), board_stats(b)], "nets": nets, "missed": missed}
    res["net_groups"] = net_group_table(res, planes)
    res["quality"] = [quality(board) for board in (a, b)]
    return res


# ---------------------------------------------------------------------------------------------
# A router's copper between two pads, and whose copper lies on it in the other board.
# ---------------------------------------------------------------------------------------------

def item(net, name):
    kind, idx = name[0], int(name[1:])
    return net[{"p": "pads", "t": "tracks", "v": "vias"}[kind]][idx]


def _track_poly(t):
    """(points, cumulative_lengths) along a track's centre line. Arcs must carry `mid`."""
    if t.get("mid") is not None:
        pts = _arc_points(t["x1"], t["y1"], t["mid"][0], t["mid"][1], t["x2"], t["y2"])
    else:
        chord = math.hypot(t["x2"] - t["x1"], t["y2"] - t["y1"])
        if t.get("arc") or ("length" in t and t["length"] > chord + 1e-3):
            raise ValueError("arc track lacks 'mid' geometry for spatial comparison")
        pts = [(t["x1"], t["y1"]), (t["x2"], t["y2"])]
    cum = [0.0]
    for a, b in zip(pts, pts[1:]):
        cum.append(cum[-1] + math.hypot(b[0] - a[0], b[1] - a[1]))
    return pts, cum


def _poly_of(net, name, cache):
    if name not in cache:
        cache[name] = _track_poly(item(net, name))
    return cache[name]


def _poly_scale(t, cum):
    return (track_len(t) / cum[-1]) if cum[-1] > 0.0 else 1.0


def _point_on_seg(px, py, x1, y1, x2, y2):
    dx, dy = x2 - x1, y2 - y1
    den = dx * dx + dy * dy
    u = 0.0 if den == 0.0 else max(0.0, min(1.0, ((px - x1) * dx + (py - y1) * dy) / den))
    qx, qy = x1 + u * dx, y1 + u * dy
    return math.hypot(px - qx, py - qy), u, qx, qy


def _seg_point(px, py, x1, y1, x2, y2):
    return _point_on_seg(px, py, x1, y1, x2, y2)[0]


def _seg_closest(s, t):
    """(dist, u_s, u_t) for the closest pair of points on segments s and t (parameters in [0, 1])."""
    sx1, sy1, sx2, sy2 = s
    tx1, ty1, tx2, ty2 = t
    sdx, sdy = sx2 - sx1, sy2 - sy1
    tdx, tdy = tx2 - tx1, ty2 - ty1
    denom = sdx * tdy - sdy * tdx
    if abs(denom) > 1e-12:
        rx, ry = tx1 - sx1, ty1 - sy1
        u = (rx * tdy - ry * tdx) / denom
        v = (rx * sdy - ry * sdx) / denom
        if -1e-9 <= u <= 1.0 + 1e-9 and -1e-9 <= v <= 1.0 + 1e-9:
            u = max(0.0, min(1.0, u))
            v = max(0.0, min(1.0, v))
            d = math.hypot((sx1 + u * sdx) - (tx1 + v * tdx), (sy1 + u * sdy) - (ty1 + v * tdy))
            if d <= 1e-6:
                return d, u, v
    else:
        slen2 = sdx * sdx + sdy * sdy
        tlen2 = tdx * tdx + tdy * tdy
        if slen2 > 0.0 and tlen2 > 0.0:
            line_d = abs((tx1 - sx1) * sdy - (ty1 - sy1) * sdx) / math.sqrt(slen2)
            if line_d <= 1e-7:
                u0 = ((tx1 - sx1) * sdx + (ty1 - sy1) * sdy) / slen2
                u1 = ((tx2 - sx1) * sdx + (ty2 - sy1) * sdy) / slen2
                lo, hi = max(0.0, min(u0, u1)), min(1.0, max(u0, u1))
                if lo <= hi + 1e-9:
                    u = max(0.0, min(1.0, 0.5 * (lo + hi)))
                    d, v, _, _ = _point_on_seg(sx1 + u * sdx, sy1 + u * sdy, tx1, ty1, tx2, ty2)
                    return d, u, v
    cands = []
    d, v, _, _ = _point_on_seg(sx1, sy1, *t)
    cands.append((d, 0.0, v))
    d, v, _, _ = _point_on_seg(sx2, sy2, *t)
    cands.append((d, 1.0, v))
    d, u, _, _ = _point_on_seg(tx1, ty1, *s)
    cands.append((d, u, 0.0))
    d, u, _, _ = _point_on_seg(tx2, ty2, *s)
    cands.append((d, u, 1.0))
    return min(cands)


def _poly_project_point_dist(pts, cum, px, py):
    """Return (dist, s, qx, qy) for the closest point on polyline (pts, cum) to (px, py)."""
    best = None
    for k in range(len(pts) - 1):
        d, u, qx, qy = _point_on_seg(px, py, pts[k][0], pts[k][1], pts[k + 1][0], pts[k + 1][1])
        cand = (d, round(qx, 6), round(qy, 6), cum[k] + u * (cum[k + 1] - cum[k]), qx, qy)
        if best is None or cand < best:
            best = cand
    return (best[0], best[3], best[4], best[5]) if best is not None else (math.inf, 0.0, 0.0, 0.0)


def _poly_project_point(pts, cum, px, py):
    return _poly_project_point_dist(pts, cum, px, py)[1]


def _chords_nearly_parallel(sa, sb):
    sdx, sdy = sa[2] - sa[0], sa[3] - sa[1]
    tdx, tdy = sb[2] - sb[0], sb[3] - sb[1]
    slen, tlen = math.hypot(sdx, sdy), math.hypot(tdx, tdy)
    return slen > 0.0 and tlen > 0.0 and abs(sdx * tdx + sdy * tdy) > 0.85 * slen * tlen


def _dedup_contacts(entries):
    """Sort contact entries (px, py, qx, qy, s_a, s_b) by world coordinates so ordering is
    invariant to reversing either track, deduplicate within 1e-5 mm, and return [(s_a, s_b)]."""
    entries.sort(key=lambda e: (round(e[0], 6), round(e[1], 6), round(e[2], 6), round(e[3], 6)))
    uniq = []
    for _, _, _, _, s_a, s_b in entries:
        if not any(abs(s_a - u[0]) <= 1e-5 and abs(s_b - u[1]) <= 1e-5 for u in uniq):
            uniq.append((s_a, s_b))
    return uniq


def _has_parallel_overlap(ptsa, ptsb, reach):
    """True when any nearly-parallel chord pair (|cos| > 0.85, i.e. < ~32 deg, excluding 45/90 deg
    corners) comes within copper-overlap distance `reach`."""
    for ia in range(len(ptsa) - 1):
        sa = (ptsa[ia][0], ptsa[ia][1], ptsa[ia + 1][0], ptsa[ia + 1][1])
        for ib in range(len(ptsb) - 1):
            sb = (ptsb[ib][0], ptsb[ib][1], ptsb[ib + 1][0], ptsb[ib + 1][1])
            if _chords_nearly_parallel(sa, sb) and _seg_closest(sa, sb)[0] <= reach:
                return True
    return False


def _contacts_s(net, a_name, b_name, cache):
    """All base contact arc-lengths [(s_a, s_b), ...] where linked items a_name and b_name touch
    (None for non-tracks): every crossing between curved/straight tracks, both overlap endpoints
    for nearly-parallel width-overlapping tracks, or the single closest contact otherwise."""
    ka, kb = a_name[0], b_name[0]
    if ka == "t" and kb != "t":
        pts, cum = _poly_of(net, a_name, cache)
        p = item(net, b_name)
        return [(_poly_project_point(pts, cum, p["x"], p["y"]), None)]
    if ka != "t" and kb == "t":
        pts, cum = _poly_of(net, b_name, cache)
        p = item(net, a_name)
        return [(None, _poly_project_point(pts, cum, p["x"], p["y"]))]
    if ka == "t" and kb == "t":
        ta, tb = item(net, a_name), item(net, b_name)
        reach = (ta["width"] + tb["width"]) / 2.0 + 1e-6
        ptsa, cuma = _poly_of(net, a_name, cache)
        ptsb, cumb = _poly_of(net, b_name, cache)
        hits = []
        best = None
        for ia in range(len(ptsa) - 1):
            sa = (ptsa[ia][0], ptsa[ia][1], ptsa[ia + 1][0], ptsa[ia + 1][1])
            la = cuma[ia + 1] - cuma[ia]
            for ib in range(len(ptsb) - 1):
                sb = (ptsb[ib][0], ptsb[ib][1], ptsb[ib + 1][0], ptsb[ib + 1][1])
                lb = cumb[ib + 1] - cumb[ib]
                d, ua, ub = _seg_closest(sa, sb)
                s_a, s_b = cuma[ia] + ua * la, cumb[ib] + ub * lb
                px, py = sa[0] + ua * (sa[2] - sa[0]), sa[1] + ua * (sa[3] - sa[1])
                qx, qy = sb[0] + ub * (sb[2] - sb[0]), sb[1] + ub * (sb[3] - sb[1])
                if d <= 1e-6:
                    hits.append((px, py, qx, qy, s_a, s_b))
                if _chords_nearly_parallel(sa, sb):
                    for ep_u, (ex, ey) in ((0.0, (sa[0], sa[1])), (1.0, (sa[2], sa[3]))):
                        de, vb, qex, qey = _point_on_seg(ex, ey, *sb)
                        if de <= reach:
                            hits.append((ex, ey, qex, qey, cuma[ia] + ep_u * la, cumb[ib] + vb * lb))
                    for ep_v, (ex, ey) in ((0.0, (sb[0], sb[1])), (1.0, (sb[2], sb[3]))):
                        de, va, pex, pey = _point_on_seg(ex, ey, *sa)
                        if de <= reach:
                            hits.append((pex, pey, ex, ey, cuma[ia] + va * la, cumb[ib] + ep_v * lb))
                cand = (d, round(px, 6), round(py, 6), round(qx, 6), round(qy, 6), s_a, s_b)
                if best is None or cand < best:
                    best = cand
        if hits:
            return _dedup_contacts(hits)
        return [(best[5], best[6])] if best is not None else [(0.0, 0.0)]
    return [(None, None)]


def _merge_overlap_projections(net, a_name, b_name, cache, base_pairs, s_list_a, s_list_b):
    """Project known contact positions on two nearly-parallel width-overlapping tracks across
    their copper-overlap interval, returning the updated world-coordinate-sorted contact list."""
    ta, tb = item(net, a_name), item(net, b_name)
    reach = (ta["width"] + tb["width"]) / 2.0 + 1e-6
    ptsa, cuma = _poly_of(net, a_name, cache)
    ptsb, cumb = _poly_of(net, b_name, cache)
    if not _has_parallel_overlap(ptsa, ptsb, reach):
        return base_pairs
    entries = []
    for s_a, s_b in base_pairs:
        px, py = _poly_at(ptsa, cuma, s_a)
        qx, qy = _poly_at(ptsb, cumb, s_b)
        entries.append((px, py, qx, qy, s_a, s_b))
    for s_a in s_list_a:
        px, py = _poly_at(ptsa, cuma, s_a)
        d, s_b, qx, qy = _poly_project_point_dist(ptsb, cumb, px, py)
        if d <= reach:
            entries.append((px, py, qx, qy, s_a, s_b))
    for s_b in s_list_b:
        qx, qy = _poly_at(ptsb, cumb, s_b)
        d, s_a, px, py = _poly_project_point_dist(ptsa, cuma, qx, qy)
        if d <= reach:
            entries.append((px, py, qx, qy, s_a, s_b))
    return _dedup_contacts(entries)


def _add_unique_s(vals, s):
    if any(abs(s - u) <= 1e-5 for u in vals):
        return False
    vals.append(s)
    return True


def _path_track_spans(net, path, polys):
    """For each track at index k (0 < k < len(path) - 1) in `path`, pick the contact pair
    (s_in, s_out) that minimizes total traversed track length along the item sequence."""
    if len(path) < 3:
        return {}
    edges = [_contacts_s(net, path[k], path[k + 1], polys) for k in range(len(path) - 1)]
    pos_s = {}
    for k in range(1, len(path) - 1):
        if path[k][0] == "t":
            vals = []
            for _, s_in in edges[k - 1]:
                _add_unique_s(vals, s_in)
            for s_out, _ in edges[k]:
                _add_unique_s(vals, s_out)
            pos_s[k] = vals
    tt_steps = [k for k in range(1, len(path) - 2) if path[k][0] == "t" and path[k + 1][0] == "t"]
    for _ in range(min(8, len(tt_steps))):
        changed = False
        for k in tt_steps:
            merged = _merge_overlap_projections(
                net, path[k], path[k + 1], polys, edges[k], pos_s[k], pos_s[k + 1]
            )
            if len(merged) != len(edges[k]):
                edges[k] = merged
                for s_a, s_b in merged:
                    changed |= _add_unique_s(pos_s[k], s_a)
                    changed |= _add_unique_s(pos_s[k + 1], s_b)
        if not changed:
            break
    scales = {}
    for k in range(1, len(path) - 1):
        if path[k][0] == "t" and path[k] not in scales:
            _, cum = _poly_of(net, path[k], polys)
            scales[path[k]] = _poly_scale(item(net, path[k]), cum)
    dp = [(0.0, None) for _ in edges[0]]
    back = []
    for k in range(1, len(edges)):
        mid = path[k]
        cur = []
        row_back = []
        for j, (s_out, _) in enumerate(edges[k]):
            best_cost, best_i = math.inf, 0
            for i, (_, s_in) in enumerate(edges[k - 1]):
                step = abs(s_out - s_in) * scales[mid] if mid[0] == "t" else 0.0
                c = dp[i][0] + step
                if c < best_cost - 1e-12:
                    best_cost, best_i = c, i
            cur.append((best_cost, best_i))
            row_back.append(best_i)
        dp = cur
        back.append(row_back)
    chosen = [0] * len(edges)
    best_end, best_j = math.inf, 0
    for j, (cost_j, _) in enumerate(dp):
        if cost_j < best_end - 1e-12:
            best_end, best_j = cost_j, j
    chosen[-1] = best_j
    for k in range(len(edges) - 2, -1, -1):
        chosen[k] = back[k][chosen[k + 1]]
    spans = {}
    for k in range(1, len(path) - 1):
        if path[k][0] == "t":
            s_in = edges[k - 1][chosen[k - 1]][1]
            s_out = edges[k][chosen[k]][0]
            spans[k] = (s_in, s_out)
    return spans


def _poly_at(pts, cum, s):
    if s <= 0.0 or len(pts) < 2:
        return pts[0]
    if s >= cum[-1]:
        return pts[-1]
    for k in range(len(pts) - 1):
        if cum[k + 1] >= s:
            seg = cum[k + 1] - cum[k]
            u = 0.0 if seg == 0.0 else (s - cum[k]) / seg
            return (pts[k][0] + u * (pts[k + 1][0] - pts[k][0]),
                    pts[k][1] + u * (pts[k + 1][1] - pts[k][1]))
    return pts[-1]


def _poly_slice(pts, cum, s_a, s_b):
    lo, hi = (s_a, s_b) if s_a <= s_b else (s_b, s_a)
    if hi - lo <= 1e-12:
        p = _poly_at(pts, cum, lo)
        return [p, p]
    out = [_poly_at(pts, cum, lo)]
    for k in range(1, len(pts) - 1):
        if lo + 1e-12 < cum[k] < hi - 1e-12:
            out.append(pts[k])
    out.append(_poly_at(pts, cum, hi))
    return out


DETOUR_RATIO = 3.0
DETOUR_VIAS = 2


def _airlines(pads):
    """Prim tree. Resolve equal lengths by the source and destination indices."""
    rest = set(range(1, len(pads)))
    best = {}
    i = 0
    while rest:
        for j in rest:
            edge = (_dist(pads[i], pads[j]), i, j)
            if j not in best or edge < best[j]:
                best[j] = edge
        edge = min(best.values())
        yield edge
        i = edge[2]
        rest.remove(i)
        del best[i]


def detours(board, ratio_limit, via_limit):
    """Build the tree from this copy's pad positions. A missing path has no cost."""
    rows = []
    for name, net in sorted(board["nets"].items()):
        pads = net["pads"]
        if len(pads) < 2:
            continue
        adj = _contact_graph(net)
        for airline, i, j in _airlines(pads):
            path = _walk(adj, i, j)
            length, vias = path if path is not None else (None, None)
            ratio = length / airline if airline > 0 and length is not None else None
            rows.append({"net": name, "from": pad_key(pads[i]), "to": pad_key(pads[j]),
                         "from_index": i, "to_index": j, "airline_mm": airline,
                         "routed_mm": length, "ratio": ratio, "vias": vias,
                         "flagged": (ratio is not None and ratio > ratio_limit) or
                                    (vias is not None and vias > via_limit)})
    return rows


def copper_path(net, i, j):
    """The items of the net's copper from pad i to pad j, shortest by traversed track length
    (tracks are split at connectivity contact points so unused tails are not charged): a list of
    item names starting "p<i>" and ending "p<j>", or None when they are not joined. Other pads
    may lie on it."""
    return _walk(_contact_graph(net), i, j, items=True)


def _contact_graph(net):
    links = net.get("links", [])
    polys, track_s, per_link = {}, {}, []
    for a, b in links:
        pairs = _contacts_s(net, a, b, polys)
        per_link.append((a, b, pairs))
        for sa, sb in pairs:
            if sa is not None:
                _add_unique_s(track_s.setdefault(a, []), sa)
            if sb is not None:
                _add_unique_s(track_s.setdefault(b, []), sb)
    tt_indices = [idx for idx, (a, b, _) in enumerate(per_link) if a[0] == "t" and b[0] == "t"]
    for _ in range(min(8, len(tt_indices))):
        changed = False
        for idx in tt_indices:
            a, b, pairs = per_link[idx]
            merged = _merge_overlap_projections(
                net, a, b, polys, pairs, track_s.get(a, ()), track_s.get(b, ())
            )
            if len(merged) != len(pairs):
                per_link[idx] = (a, b, merged)
                for sa, sb in merged:
                    changed |= _add_unique_s(track_s.setdefault(a, []), sa)
                    changed |= _add_unique_s(track_s.setdefault(b, []), sb)
        if not changed:
            break

    adj = {}

    def add_edge(u, v, w, hop):
        adj.setdefault(u, []).append((v, w, hop))
        adj.setdefault(v, []).append((u, w, hop))

    sorted_s = {}
    for name, vals in track_s.items():
        vals = sorted(vals)
        uniq = [vals[0]]
        for s in vals[1:]:
            if s - uniq[-1] > 1e-9:
                uniq.append(s)
        sorted_s[name] = uniq
        scale = _poly_scale(item(net, name), polys[name][1])
        for k in range(len(uniq) - 1):
            add_edge((name, k), (name, k + 1), (uniq[k + 1] - uniq[k]) * scale, 0)

    def node_for(name, s):
        if s is None:
            return (name, 0)
        uniq = sorted_s[name]
        best_k = min(range(len(uniq)), key=lambda k: abs(uniq[k] - s))
        return (name, best_k)

    for a, b, pairs in per_link:
        for sa, sb in pairs:
            add_edge(node_for(a, sa), node_for(b, sb), 0.0, 1)

    for u in adj:
        adj[u].sort()

    return adj


def _walk(adj, i, j, items=False):
    start, goal = (f"p{i}", 0), (f"p{j}", 0)
    best = {start: (0.0, 0)}
    prev = {}
    heap = [(0.0, 0, start)]
    while heap:
        d, h, u = heapq.heappop(heap)
        if u == goal:
            if not items:
                return d, h
            nodes = [u]
            while nodes[-1] != start:
                nodes.append(prev[nodes[-1]])
            nodes.reverse()
            out = []
            for name, _ in nodes:
                if not out or out[-1] != name:
                    out.append(name)
            return out
        if (d, h) > best.get(u, (math.inf, 0)):
            continue
        for v, w, hop in adj.get(u, ()):
            cand = (d + w, h + (hop if items else int(v[0].startswith("v"))))
            if cand < best.get(v, (math.inf, 0)):
                best[v], prev[v] = cand, u
                heapq.heappush(heap, (cand[0], cand[1], v))
    return None


def path_stats(net, path):
    layers, polys = {}, {}
    spans = _path_track_spans(net, path, polys)
    for k, name in enumerate(path):
        if name[0] == "t":
            t = item(net, name)
            if k in spans:
                _, cum = _poly_of(net, name, polys)
                s_in, s_out = spans[k]
                mm = abs(s_out - s_in) * _poly_scale(t, cum)
            else:
                mm = track_len(t)
            layers[t["layer"]] = layers.get(t["layer"], 0.0) + mm
    return {"track_mm": sum(layers.values()), "vias": sum(1 for n in path if n[0] == "v"), "layers": layers,
            "pads_on_path": [pad_key(item(net, n)) for n in path[1:-1] if n[0] == "p"]}


def _cross(ox, oy, ax, ay, bx, by):
    return (ax - ox) * (by - oy) - (ay - oy) * (bx - ox)


def seg_dist(s, t):
    """Distance between the centre lines of two segments (x1, y1, x2, y2); 0 when they cross."""
    d1, d2 = _cross(*t[:2], *t[2:], *s[:2]), _cross(*t[:2], *t[2:], *s[2:])
    d3, d4 = _cross(*s[:2], *s[2:], *t[:2]), _cross(*s[:2], *s[2:], *t[2:])
    if ((d1 > 0 > d2) or (d1 < 0 < d2)) and ((d3 > 0 > d4) or (d3 < 0 < d4)):
        return 0.0
    return min(_seg_point(s[0], s[1], *t), _seg_point(s[2], s[3], *t),
               _seg_point(t[0], t[1], *s), _seg_point(t[2], t[3], *s))


def _is_linked_path(net, names):
    if len(names) < 3:
        return False
    links = {tuple(sorted(pair)) for pair in net.get("links", [])}
    return all(tuple(sorted((names[k], names[k + 1]))) in links for k in range(len(names) - 1))


def shapes(net, names=None):
    """(layer, segment, half width, item name) for each copper item of a net on each layer it
    is on; a via is a point on every layer it spans. Pads are left out. `names` picks items;
    when `names` is a linked path, each track is trimmed to the portion between its contacts."""
    trim = names is not None and _is_linked_path(net, names)
    if names is None:
        names = [f"t{k}" for k in range(len(net["tracks"]))] + [f"v{k}" for k in range(len(net["vias"]))]
    out, polys = [], {}
    spans = _path_track_spans(net, names, polys) if trim else {}
    for k, name in enumerate(names):
        it = item(net, name)
        if name[0] == "t":
            pts, cum = _poly_of(net, name, polys)
            if k in spans:
                s_in, s_out = spans[k]
                pts = _poly_slice(pts, cum, s_in, s_out)
            half = it["width"] / 2.0
            for a, b in zip(pts, pts[1:]):
                out.append((it["layer"], (a[0], a[1], b[0], b[1]), half, name))
        elif name[0] == "v":
            for layer in it["layers"]:
                out.append((layer, (it["x"], it["y"], it["x"], it["y"]), it["diameter"] / 2.0, name))
    return out


def nets_on_path(path_shapes, board, skip_net, gap_mm):
    """Nets of `board`, other than skip_net, with copper nearer than gap_mm (edge to edge) to
    the given shapes on the same layer: {net: {"items": n, "min_gap_mm": d, "layers": [...]}}.
    A negative gap means the copper overlaps."""
    by_layer = {}
    for layer, seg, half, _ in path_shapes:
        by_layer.setdefault(layer, []).append((seg, half))
    out = {}
    for name, net in board["nets"].items():
        if name == skip_net:
            continue
        hit, layers, closest = set(), set(), math.inf
        for layer, seg, half, item_name in shapes(net):
            for pseg, phalf in by_layer.get(layer, ()):
                reach = half + phalf + gap_mm
                if (min(seg[0], seg[2]) - reach > max(pseg[0], pseg[2]) or max(seg[0], seg[2]) + reach < min(pseg[0], pseg[2])
                        or min(seg[1], seg[3]) - reach > max(pseg[1], pseg[3]) or max(seg[1], seg[3]) + reach < min(pseg[1], pseg[3])):
                    continue
                gap = seg_dist(seg, pseg) - half - phalf
                if gap < gap_mm:
                    hit.add(item_name)
                    layers.add(layer)
                    closest = min(closest, gap)
        if hit:
            out[name] = {"items": len(hit), "min_gap_mm": closest, "layers": sorted(layers)}
    return out


def paths_report(a, b, result, gap_mm):
    """For each connection A misses and B makes: B's copper between the pads and the nets of A
    that lie on it. Adds `path` and `in_the_way` to those rows of result["missed"]; returns them."""
    rows = []
    for m in result["missed"]:
        if m["missed_by"] != 0 or not m["other_routed"]:
            continue
        nb = b["nets"][m["net"]]
        path = copper_path(nb, m["i"], m["j"])
        if path is None:  # joined according to the islands, so only a damaged dump gets here
            continue
        m["path"] = path_stats(nb, path)
        m["in_the_way"] = nets_on_path(shapes(nb, path), a, m["net"], gap_mm)
        rows.append(m)
    return rows


# ---------------------------------------------------------------------------------------------
# Vias by cause.
# ---------------------------------------------------------------------------------------------

def via_causes(board, plane_nets=(), escape_mm=2.0):
    """Each via of the board put in one group. {"groups": {(kind, cause): count}, "per_net":
    {net: {"vias": n, "kind": k, "escape": n, "mid_route": n, "th_only": bool}}}.

    kind: "plane" for a net in plane_nets, else "signal". cause: "th_only" when every pad of the
    net is on more than one copper layer (no pad needs a via to be reached); otherwise "escape"
    when the via's centre is within escape_mm of the centre of a single-layer pad of its net,
    else "mid_route"."""
    plane = set(plane_nets)
    groups, per_net = {}, {}
    for name, net in board["nets"].items():
        if not net["vias"]:
            continue
        kind = "plane" if name in plane else "signal"
        smd = [p for p in net["pads"] if len(p.get("layers", [])) == 1]
        row = {"vias": len(net["vias"]), "kind": kind, "escape": 0, "mid_route": 0, "th_only": not smd}
        for v in net["vias"]:
            if not smd:
                cause = "th_only"
            elif min(_dist(v, p) for p in smd) <= escape_mm:
                cause = "escape"
            else:
                cause = "mid_route"
            if cause != "th_only":
                row[cause] += 1
            groups[(kind, cause)] = groups.get((kind, cause), 0) + 1
        per_net[name] = row
    return {"groups": groups, "per_net": per_net}


# ---------------------------------------------------------------------------------------------
# hyperroute's --explain-unrouted, grouped.
# ---------------------------------------------------------------------------------------------

def explain_groups(report):
    """Group the unrouted pads of a hyperroute report by cause. Returns (rows, pads): rows are
    {"cause", "pads", "nets", "median_conflicts", "median_blockers"} sorted by pads, most first.

    cause is the explain entry's kind, split for "blocked by other nets" by how many nets its
    cheapest path crosses or disturbs (1, 2 to 3, 4 or more), and the stage that lost the pad.
    A report written without --explain-unrouted groups by the net's reasons instead."""
    groups = {}
    for d in report.get("unrouted_details", []):
        entries = d.get("explain")
        if entries is None:
            entries = [{"kind": "; ".join(d.get("reasons", [])) or "no reason given", "blockers": []}
                       for _ in range(d.get("missing", 0))]
        for e in entries:
            n = len(e.get("blockers", []))
            cause = e.get("kind", "unknown")
            if cause == "blocked by other nets":
                if e.get("conflict_cells", 0) == 0 and e.get("reverse_cells", 0) > 0:
                    cause += " (reverse only)"
                cause += ": " + ("no net named" if n == 0 else "1 net" if n == 1 else "2 to 3 nets" if n <= 3 else "4 or more nets")
            if e.get("stage"):
                cause += f" (lost: {e['stage']})"
            g = groups.setdefault(cause, {"cause": cause, "pads": 0, "nets": set(), "conflicts": [], "blockers": []})
            g["pads"] += 1
            g["nets"].add(d.get("net", ""))
            g["conflicts"].append(e.get("conflict_cells", 0))
            g["blockers"].append(n)
    rows = []
    for g in groups.values():
        rows.append({"cause": g["cause"], "pads": g["pads"], "nets": len(g["nets"]),
                     "median_conflicts": _median(g["conflicts"]), "median_blockers": _median(g["blockers"])})
    rows.sort(key=lambda r: (-r["pads"], r["cause"]))
    return rows, sum(r["pads"] for r in rows)


def _median(values):
    s = sorted(values)
    if not s:
        return 0
    mid = len(s) // 2
    return s[mid] if len(s) % 2 else (s[mid - 1] + s[mid]) / 2.0


# ---------------------------------------------------------------------------------------------
# Reading boards. Only load_board touches KiCad.
# ---------------------------------------------------------------------------------------------

def _survey_board(path):
    """Measure tracks on all nets. Use the actual arc length and the canonical layer names."""
    import kicad_noswig as ns

    with open(path, encoding="utf-8") as f:
        board = ns.parse_board(f.read())
    widths = []
    by_net = {}
    total = wide = inner = 0.0
    for t in board["tracks"]:
        start, end = t["start_nm"], t["end_nm"]
        if t["kind"] == "arc":
            length = track_len({"x1": start[0], "y1": start[1], "mid": t["mid_nm"],
                                "x2": end[0], "y2": end[1]})
        else:
            length = math.dist(start, end)
        if not length:
            continue
        width = t["width_nm"]
        widths.append(width)
        if t["net"]:
            by_net.setdefault(t["net"], []).append(width)
        total += length
        if width >= 400000:
            wide += length
        if t["layer"] not in ("F.Cu", "B.Cu"):
            inner += length
    stats = {
        "width_mm": [v / 1e6 for v in (min(widths), _median(widths), max(widths))] if widths else None,
        "wide_share": wide / total if total else None,
        "inner_share": inner / total if total else None,
        "vias": len(board["vias"]),
    }
    return stats, {net: _median(values) for net, values in by_net.items()}


def designer_parity(original, routed):
    """Compare two copies of one board. A net needs track on both copies to have a width change."""
    designer, before = _survey_board(original)
    result, after = _survey_board(routed)
    common = before.keys() & after.keys()
    return {"designer": designer, "routed": result, "common_nets": len(common),
            "narrower_nets": sum(after[n] < before[n] for n in common) if common else None,
            "via_ratio": result["vias"] / designer["vias"] if designer["vias"] else None}


def load_board(path):
    """Read the copper graph, with one vertex per pad, via or track."""
    import kicad_noswig as ns
    counts = ns.read_for_scoring(path)
    return _graph(path, counts["board"], counts["unconnected_all"])


def designer_quality(path):
    """Read the saved copper without a second DRC run or a zone refill."""
    import kicad_noswig as ns
    with open(path, encoding="utf-8") as f:
        board = ns.parse_board(f.read(), board_path=path)
    return quality(_graph(path, board, None))


def _graph(path, board, unconnected):
    import kicad_noswig as ns
    names = board["canonical_to_dsn"]
    mm = 1e-6
    nets, ids = {}, {}

    def add(obj, kind, row):
        net = nets.setdefault(obj["net"], {"pads": [], "tracks": [], "vias": [], "links": []})
        ids[id(obj)] = kind[0] + str(len(net[kind]))
        net[kind].append(row)

    for fp in sorted(board["footprints"], key=lambda f: (f["ref"], f["pos_nm"])):
        for pad in sorted(fp["pads"], key=lambda p: (p["number"], p["pos_nm"])):
            if not pad["net"] or not pad["cu_layers"]:
                continue
            x, y = pad["pos_nm"]
            x1, y1, x2, y2 = pad["shape"]["bbox"]
            add(pad, "pads", {"ref": fp["ref"], "pin": pad["number"], "x": x * mm, "y": y * mm,
                              "layers": [names[l] for l in board["copper_canonical"] if l in pad["cu_layers"]],
                              "w": (x2 - x1) * mm, "h": (y2 - y1) * mm})
    for via in board["vias"]:
        if via["net"]:
            x, y = via["pos_nm"]
            add(via, "vias", {"x": x * mm, "y": y * mm, "layers": [names[l] for l in ns.via_layers(board, via)],
                              "diameter": via["size_nm"] * mm, "drill": via["drill_nm"] * mm})
    for track in board["tracks"]:
        if not track["net"]:
            continue
        x1, y1 = track["start_nm"]
        x2, y2 = track["end_nm"]
        row = {"layer": names[track["layer"]], "x1": x1 * mm, "y1": y1 * mm,
               "x2": x2 * mm, "y2": y2 * mm, "width": track["width_nm"] * mm}
        if track["kind"] == "arc":
            row["mid"] = [v * mm for v in track["mid_nm"]]
        row["length"] = track_len(row)
        add(track, "tracks", row)
    for name, net in nets.items():
        classes = board["net_to_classes"].get(name, ["Default"])
        net["class_name"] = ",".join(sorted(classes, key=lambda c: (board["classes_by_name"][c]["priority"], c)))
    links = []
    ns.pad_components(board, links=links)
    pairs = {(a["net"], *sorted((ids[id(a)], ids[id(b)]))) for a, b in links}
    for name, x, y in sorted(pairs):
        nets[name]["links"].append([x, y])
    zones = sorted({z["net"] for z in board["zones"] if not z["is_rule_area"] and z["net"]})
    return {"board": os.path.splitext(os.path.basename(path))[0],
            "layers": [names[layer] for layer in board["copper_canonical"]], "zone_nets": zones,
            "kicad_unconnected": unconnected, "nets": nets}


def read_board(path):
    if path.endswith(".json"):
        with open(path, encoding="utf-8") as f:
            return json.load(f)
    return load_board(path)  # pragma: no cover - needs KiCad


# ---------------------------------------------------------------------------------------------
# Text.
# ---------------------------------------------------------------------------------------------

def _layers_text(layers):
    return ", ".join(f"{name} {mm:.0f}" for name, mm in sorted(layers.items()) if mm >= 0.05) or "none"


def _layer_diff_mm(la, lb):
    return max((abs(la.get(layer, 0.0) - lb.get(layer, 0.0)) for layer in set(la) | set(lb)), default=0.0)


def _unrouted_own(board):
    return sum(len(islands(n)) - 1 for n in board["nets"].values() if n["pads"])


def render(a, b, result, labels, show_paths=False, via_rows=None, top=40):
    """The comparison as Markdown."""
    la, lb = labels
    out = [f"# {a.get('board', 'board')}: {la} against {lb}", ""]
    for p in result["problems"]:
        out.append(f"**Not comparable there:** {p}")
    out += ["| | " + la + " | " + lb + " |", "|---|---|---|"]
    ta, tb = result["totals"]
    out.append(f"| connections routed | {ta['routed']}/{ta['connections']} | {tb['routed']}/{tb['connections']} |")
    ka, kb = a.get("kicad_unconnected"), b.get("kicad_unconnected")
    out.append("| unrouted, KiCad's count | " + " | ".join("not read" if k is None else str(k) for k in (ka, kb)) + " |")
    out.append(f"| unrouted, by this tool | {_unrouted_own(a)} | {_unrouted_own(b)} |")
    out.append(f"| vias | {ta['vias']} | {tb['vias']} |")
    out.append(f"| track (mm) | {ta['track_mm']:.0f} | {tb['track_mm']:.0f} |")
    out.append(f"| track segments | {ta['segments']} | {tb['segments']} |")
    out.append(f"| track per layer (mm) | {_layers_text(ta['layers'])} | {_layers_text(tb['layers'])} |")
    if result.get("quality"):
        out += [""] + route_quality.table(zip(labels, result["quality"]))
    for board, label in ((a, la), (b, lb)):
        k = board.get("kicad_unconnected")
        if k is not None and k != _unrouted_own(board):
            out += ["", f"**{label}: KiCad counts {k} unrouted and this tool {_unrouted_own(board)}.** "
                        "The lists below are this tool's; a zone or overlapping pads may explain the difference."]
    out += ["", "## Connections left unrouted", ""]
    if not result["missed"]:
        out.append("None by either router.")
    else:
        out += ["| net | pads | apart (mm) | left by | the other router |", "|---|---|---|---|---|"]
        for m in result["missed"]:
            out.append(f"| {m['net']} | {m['pad_a']} to {m['pad_b']} | {m['mm']:.1f} | {labels[m['missed_by']]} | "
                       f"{'routed it' if m['other_routed'] else 'left it too'} |")
        for who in (0, 1):
            mine = [m for m in result["missed"] if m["missed_by"] == who]
            out += ["", f"{labels[who]} leaves {len(mine)}; {labels[1 - who]} routes "
                        f"{sum(1 for m in mine if m['other_routed'])} of them."]
    if show_paths:
        out += ["", f"## Where {lb} runs the connections {la} misses", ""]
        rows = [m for m in result["missed"] if "path" in m]
        if not rows:
            out.append("No such connection.")
        nets_a, nets_b = a["nets"], b["nets"]
        for m in rows:
            p = m["path"]
            out += [f"**{m['net']}, {m['pad_a']} to {m['pad_b']}** ({m['mm']:.1f} mm apart): {lb} uses "
                    f"{p['track_mm']:.1f} mm of track, {p['vias']} vias, on {_layers_text(p['layers'])}"
                    + (f", through {', '.join(p['pads_on_path'])}" if p["pads_on_path"] else "") + ".", ""]
            if not m["in_the_way"]:
                out += [f"No copper of {la} lies on it.", ""]
                continue
            out += [f"| net of {la} on that path | its items there | nearest (mm) | layers there | {la}: vias, mm, layers | {lb}: vias, mm, layers |",
                    "|---|---|---|---|---|---|"]
            for name, w in sorted(m["in_the_way"].items(), key=lambda kv: (-kv[1]["items"], kv[0])):
                sa = net_stats(nets_a[name])
                sb = net_stats(nets_b[name]) if name in nets_b else None
                out.append(f"| {name} | {w['items']} | {w['min_gap_mm']:.3f} | {', '.join(w['layers'])} | "
                           f"{sa['vias']}, {sa['track_mm']:.1f}, {_layers_text(sa['layers'])} | "
                           + (f"{sb['vias']}, {sb['track_mm']:.1f}, {_layers_text(sb['layers'])}" if sb else "not in that board") + " |")
            out.append("")
    if via_rows is not None:
        out += ["", "## Vias by cause", "", f"| kind of net | cause | {la} | {lb} |", "|---|---|---|---|"]
        va, vb = via_rows
        for key in sorted(set(va["groups"]) | set(vb["groups"])):
            out.append(f"| {key[0]} | {key[1]} | {va['groups'].get(key, 0)} | {vb['groups'].get(key, 0)} |")
        out.append(f"| all | | {sum(va['groups'].values())} | {sum(vb['groups'].values())} |")
        names = sorted(set(va["per_net"]) | set(vb["per_net"]),
                       key=lambda n: (-abs(va["per_net"].get(n, {}).get("vias", 0) - vb["per_net"].get(n, {}).get("vias", 0)), n))
        out += ["", f"Nets with the largest difference in vias (first {top}):", "",
                f"| net | kind | {la}: vias (escape, mid-route) | {lb}: vias (escape, mid-route) |", "|---|---|---|---|"]
        for n in names[:top]:
            ra, rb = va["per_net"].get(n), vb["per_net"].get(n)
            cell = lambda r: "0" if r is None else f"{r['vias']} ({r['escape']}, {r['mid_route']})" + (" th only" if r["th_only"] else "")  # noqa: E731
            out.append(f"| {n} | {(ra or rb)['kind']} | {cell(ra)} | {cell(rb)} |")
    groups = result.get("net_groups") or net_group_table(
        result, set(a.get("zone_nets", [])) | set(b.get("zone_nets", []))
    )
    if groups:
        out += ["", "## Per-net-group length and vias", "",
                f"| net group | nets | {la} mm | {lb} mm | delta mm | {la} vias | {lb} vias | delta vias |",
                "|---|---|---|---|---|---|---|---|"]
        for g in groups:
            out.append(
                f"| {g['group']} | {g['nets']} | {g['a_track_mm']:.1f} | {g['b_track_mm']:.1f} | "
                f"{g['delta_track_mm']:+.1f} | {g['a_vias']} | {g['b_vias']} | {g['delta_vias']:+d} |"
            )
    diff = [n for n in result["nets"] if n["a"]["routed"] != n["b"]["routed"] or n["a"]["vias"] != n["b"]["vias"]
            or abs(n["a"]["track_mm"] - n["b"]["track_mm"]) >= 0.05
            or _layer_diff_mm(n["a"]["layers"], n["b"]["layers"]) >= 0.05]
    diff.sort(key=lambda n: (-abs(n["a"]["routed"] - n["b"]["routed"]),
                             -abs(n["a"]["track_mm"] - n["b"]["track_mm"]),
                             -_layer_diff_mm(n["a"]["layers"], n["b"]["layers"]), n["net"]))
    out += ["", f"## Nets routed differently ({len(diff)} of {len(result['nets'])}; first {min(top, len(diff))} by difference)", "",
            f"| net | pads | {la}: routed, vias, mm, layers | {lb}: routed, vias, mm, layers |", "|---|---|---|---|"]
    for n in diff[:top]:
        cells = [f"{s['routed']}/{s['connections']}, {s['vias']}, {s['track_mm']:.1f}, {_layers_text(s['layers'])}" for s in (n["a"], n["b"])]
        out.append(f"| {n['net']} | {n['a']['pads']} | {cells[0]} | {cells[1]} |")
    if "detours" in result:
        limits = result["detours"]
        out += ["", "## Connection detours", "",
                f"Flag paths above ratio {limits['ratio_limit']:g} or {limits['via_limit']} vias.",
                "Numbers in parentheses are zero-based pad indices within each net.",
                "Each board uses its own pad positions. A dash means no measurement. JSON includes all pairs.", ""]
        for label, rows in zip(labels, limits["connections"]):
            out += [f"### {label} ({sum(r['flagged'] for r in rows)} flagged)", "",
                    "| net | from | to | track mm | airline mm | ratio | vias | flagged |",
                    "|---|---|---|---:|---:|---:|---:|---|"]
            for row in sorted(rows, key=lambda r: not r["flagged"])[:top]:
                values = ["-" if row[k] is None else f"{row[k]:.6g}"
                          for k in ("routed_mm", "airline_mm", "ratio", "vias")]
                out.append(f"| {row['net']} | {row['from']} ({row['from_index']}) | "
                           f"{row['to']} ({row['to_index']}) | " + " | ".join(values)
                           + (" | yes |" if row["flagged"] else " | no |"))
            out.append("")
    return "\n".join(out) + "\n"


def render_explain(rows, pads, name):
    out = [f"# {name}: unrouted pads by cause ({pads})", "",
           "| cause | pads | nets | conflicting vertices (median) | blocking nets (median) |", "|---|---|---|---|---|"]
    for r in rows:
        out.append(f"| {r['cause']} | {r['pads']} | {r['nets']} | {r['median_conflicts']:g} | {r['median_blockers']:g} |")
    return "\n".join(out) + "\n"


def _write(path, text):
    if path:
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    if argv and argv[0] == "survey":
        if len(argv) != 3:
            print(__doc__)
            return 2
        print(json.dumps(designer_parity(argv[1], argv[2])))
        return 0
    if argv and argv[0] == "dump":
        if len(argv) != 3:
            print(__doc__)
            return 2
        _write(argv[2], json.dumps(read_board(argv[1])))
        return 0
    if argv and argv[0] == "explain":
        ap = argparse.ArgumentParser(prog="compare_routes.py explain")
        ap.add_argument("report")
        ap.add_argument("--md")
        args = ap.parse_args(argv[1:])
        with open(args.report, encoding="utf-8") as f:
            report = json.load(f)
        rows, pads = explain_groups(report)
        text = render_explain(rows, pads, os.path.basename(args.report))
        print(text, end="")
        _write(args.md, text)
        return 0
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("a")
    ap.add_argument("b")
    ap.add_argument("--labels", default="A,B", help="names of the two routers, comma-separated")
    ap.add_argument("--md", help="also write the comparison to this file")
    ap.add_argument("--json", help="write the comparison as JSON")
    ap.add_argument("--detours", action="store_true", help="measure the shortest copper path for each airline")
    ap.add_argument("--detour-ratio", type=float, default=DETOUR_RATIO, help="flag ratios above this limit")
    ap.add_argument("--detour-vias", type=int, default=DETOUR_VIAS, help="flag via counts above this limit")
    ap.add_argument("--paths", action="store_true", help="where B runs the connections A misses, and A's nets there")
    ap.add_argument("--gap-mm", type=float, default=0.2, help="how near (edge to edge) counts as on a path (default 0.2)")
    ap.add_argument("--vias", action="store_true", help="vias by cause")
    ap.add_argument("--escape-mm", type=float, default=2.0, help="a via this near an SMD pad of its net is an escape (default 2.0)")
    ap.add_argument("--planes-from", help="a board (or dump) whose copper zones name the plane nets")
    ap.add_argument("--top", type=int, default=40, help="rows in the per-net tables (default 40)")
    args = ap.parse_args(argv)
    labels = args.labels.split(",")
    if len(labels) != 2 or not all(labels):
        ap.error("--labels takes two names")
    if not (0 <= args.detour_ratio <= 1e6 and 0 <= args.detour_vias <= 1_000_000):
        ap.error("detour limits must be between 0 and 1000000")
    a, b = read_board(args.a), read_board(args.b)
    result = compare(a, b)
    if args.detours:
        result["detours"] = {"ratio_limit": args.detour_ratio, "via_limit": args.detour_vias,
                             "connections": [detours(board, args.detour_ratio, args.detour_vias)
                                             for board in (a, b)]}
    if args.paths:
        paths_report(a, b, result, args.gap_mm)
    via_rows = None
    if args.vias:
        planes = read_board(args.planes_from)["zone_nets"] if args.planes_from else []
        via_rows = (via_causes(a, planes, args.escape_mm), via_causes(b, planes, args.escape_mm))
    text = render(a, b, result, labels, show_paths=args.paths, via_rows=via_rows, top=args.top)
    print(text, end="")
    _write(args.md, text)
    if args.json:
        data = dict(result, labels=labels)
        if via_rows is not None:
            data["vias"] = [{"groups": {f"{k[0]}/{k[1]}": n for k, n in v["groups"].items()}, "per_net": v["per_net"]} for v in via_rows]
        _write(args.json, json.dumps(data, indent=1))
    return 1 if result["problems"] else 0


if __name__ == "__main__":
    sys.exit(main())
