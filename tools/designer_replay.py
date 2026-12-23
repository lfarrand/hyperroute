#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Replay the designer's copper for each connection that a routed board leaves open.

Usage:
  python3 tools/designer_replay.py RUN_DIR NAME DESIGNER.kicad_pcb --verifier kr_verify_fixture [--json FILE]

RUN_DIR has the files that `kicad_roundtrip.py run` writes for the board NAME: NAME.kicad_pcb,
NAME.dsn, NAME.route.json, NAME.routed.kicad_pcb and NAME.routed.drc.json. DESIGNER is the same
board with the copper of its designer. The tool changes no route and needs no router.

For each open connection of the KiCad report the tool does these steps:
1. It finds the two pad groups that the routed copper leaves apart.
2. It finds the shortest path of the designer's tracks and vias between the two groups. If there is
   none, the path can also cross the filled area of a zone. The length in a fill is the straight
   distance. Pads are matched by position, so a net can have a different name.
3. It checks the path with the exact verifier and the rules that the router received.
4. It gives the path one or more classes. Each class is a property that the router's search cannot
   make. A short straight stub from a pad to a grid point can have any angle, because the router
   makes such stubs:
     off-grid       a track or a via that is not on the routing grid
     free-angle     a straight track that is not at a multiple of 45 degrees
     arc            a curved track
     narrow-track   a track that is narrower than the rules let the router make it there
     small-via      a via with a smaller pad or drill than the via of the net
     via-in-pad     a via that touches a through-hole pad of its net
     partial-via    a blind, buried or micro via
     pour           a filled zone, and no path of tracks and vias only
     unusable-layer a layer that the DSN does not have, or has as a power layer
     none           no class above applies
A connection without a designer path has no class. Its `result` says why. The router puts vias in
surface pads by default, so that is not a class. `surface_pad_vias` has their number.
"""
import argparse
from collections import Counter, defaultdict
import heapq
import json
import math
import os
import subprocess
import sys

import compare_routes as cr
import kicad_noswig as ns
import kicad_roundtrip as rt

CLASSES = ("off-grid", "free-angle", "arc", "narrow-track", "small-via", "via-in-pad", "partial-via",
           "pour", "unusable-layer", "none")
MATCH_NM = 5000      # Two copies of one pad are at most this far apart.
TOLERANCE_UM = 1.0   # Limit for a grid, angle or size difference. Files round to 0.1 um or less.
NECKDOWN_UM = 1000.0  # RouterOptions::neckdown_um
STUB_GRIDS = 2       # A pad access stub of the router ends at most this many grid steps from its pad.
STEP_MM = 0.05
ROW_NM = 250_000


def read_pcb(path):
    with open(path, encoding="utf-8") as f:
        return ns.parse_board(f.read(), board_path=path)


def in_fixed_order(board):
    """The board with its tracks and vias in an order that does not depend on the file.

    `kicad-cli pcb upgrade` gives an old board new UUIDs, and KiCad writes the items in that order.
    The order selects one of two paths with the same length."""
    return dict(board, tracks=sorted(board["tracks"], key=lambda t: (
        t["net"], t["layer"], t["start_nm"], t["end_nm"], t.get("mid_nm") or (), t["width_nm"])),
                vias=sorted(board["vias"], key=lambda v: (
                    v["net"], v["pos_nm"], v["size_nm"], v["drill_nm"], v["layers"])))


# ---------------------------------------------------------------------------------------------
# The two pad groups, and the same pads on the designer's board.
# ---------------------------------------------------------------------------------------------

def _square(x, y, r):
    return [(x - r, y - r), (x + r, y - r), (x + r, y + r), (x - r, y + r)]


def _uuid(obj):
    node = obj["node"].find("uuid") or obj["node"].find("tstamp")
    return node.atom(1, "") if node is not None else ""


def open_groups(routed, items):
    """[(pads, pads)] for the `unconnected_items` of KiCad, as indices into routed["pads"]."""
    known = defaultdict(list)
    for index, pad in enumerate(routed["pads"]):
        known[pad["uuid"]].append(index)
    copper = {_uuid(o): o for o in routed["tracks"] + routed["vias"]}
    pads, ends = list(routed["pads"]), []
    for entry in items:
        pair = []
        for end in entry["items"]:
            uuid, at = end["uuid"], (end["pos"]["x"] * 1e6, end["pos"]["y"] * 1e6)
            if known.get(uuid):
                pair.append(min(known[uuid], key=lambda i: math.dist(pads[i]["pos_nm"], at)))
                continue
            if uuid not in copper:
                raise ValueError(f"the routed board does not have the item {end['description']!r}")
            # A track or via can be an end. A probe pad on its copper finds its group.
            obj = copper[uuid]
            via = "pos_nm" in obj
            x, y = obj["pos_nm"] if via else obj["start_nm"]
            r = (obj["size_nm"] if via else obj["width_nm"]) / 4
            pair.append(len(pads))
            sq = _square(x, y, r)
            pads.append({"net": obj["net"], "type": "smd", "cu_layers": ns.via_layers(routed, obj) if via else [obj["layer"]],
                         "shape": {"polys": [sq], "parts": [("polys", [sq])], "bbox": (x - r, y - r, x + r, y + r),
                                   "hole_seg": None}})
        ends.append(pair)
    group_of = {}
    for groups in ns.pad_components(dict(routed, pads=pads)).values():
        for group in groups:
            real = [i for i in group if i < len(routed["pads"])]
            group_of.update((i, real) for i in group)
    return [(group_of[a], group_of[b]) for a, b in ends]


def match_pads(routed, designer):
    """{index in routed["pads"]: index in designer["pads"]} by position and copper layer."""
    def sides(board, pad):
        return {board["copper_canonical"].index(l) for l in pad["cu_layers"]}

    cells = defaultdict(list)
    for index, pad in enumerate(designer["pads"]):
        if pad["cu_layers"]:
            cells[pad["pos_nm"][0] // MATCH_NM, pad["pos_nm"][1] // MATCH_NM].append(index)
    out = {}
    for index, pad in enumerate(routed["pads"]):
        if not pad["cu_layers"] or not pad["net"]:
            continue
        x, y = pad["pos_nm"]
        near = [i for cx in (-1, 0, 1) for cy in (-1, 0, 1)
                for i in cells.get((x // MATCH_NM + cx, y // MATCH_NM + cy), ())
                if math.dist(designer["pads"][i]["pos_nm"], (x, y)) <= MATCH_NM
                and sides(designer, designer["pads"][i]) & sides(routed, pad)]
        same = [i for i in near if (designer["pads"][i]["ref"], designer["pads"][i]["number"])
                == (pad["ref"], pad["number"])] or near
        if len({designer["pads"][i]["net"] for i in same}) == 1:
            out[index] = same[0]
    return out


# ---------------------------------------------------------------------------------------------
# The designer's copper as a graph. `compare_routes` gives the direct contacts. This adds fills.
# ---------------------------------------------------------------------------------------------

class Fill:
    """One filled polygon. The edges are in rows, because a fill can have many thousand."""

    def __init__(self, layer, ring):
        self.layer, self.ring = layer, ring
        self.box = ns._bbox_of_polys([ring])
        self.rows = defaultdict(list)
        for a, b in zip(ring, ring[1:] + ring[:1]):
            for row in range(int(min(a[1], b[1]) // ROW_NM), int(max(a[1], b[1]) // ROW_NM) + 1):
                self.rows[row].append((a, b))

    def has(self, p):
        inside = False
        for a, b in self.rows.get(int(p[1] // ROW_NM), ()):
            if (a[1] > p[1]) != (b[1] > p[1]) and p[0] < (b[0] - a[0]) * (p[1] - a[1]) / (b[1] - a[1]) + a[0]:
                inside = not inside
        return inside

    def _near(self, box):
        seen = set()
        for row in range(int(box[1] // ROW_NM), int(box[3] // ROW_NM) + 1):
            for a, b in self.rows.get(row, ()):
                if (a, b) not in seen and min(a[0], b[0]) <= box[2] and max(a[0], b[0]) >= box[0]:
                    seen.add((a, b))
                    yield a, b

    def touches_disk(self, p, r):
        return self.has(p) or any(ns._point_seg_dist_sq(*p, *a, *b) <= r * r
                                  for a, b in self._near((p[0] - r, p[1] - r, p[0] + r, p[1] + r)))

    def touches_poly(self, poly):
        return self.has(poly[0]) or any(ns._poly_poly_dist_nm(poly, [a, b]) == 0.0
                                        for a, b in self._near(ns._bbox_of_polys([poly])))


class DesignerCopper:
    """The copper of the named nets on the designer's board."""

    def __init__(self, board, wanted):
        def own(rows):
            return [r for r in rows if r["net"] in wanted]
        footprints = [dict(fp, pads=own(fp["pads"])) for fp in board["footprints"]]
        part = dict(board, footprints=footprints, zones=[], **{k: own(board[k]) for k in ("pads", "tracks", "vias")})
        graph = cr._graph("designer", part, None)
        self.board, self.nets, self.names = board, graph["nets"], {}
        count = Counter()
        # The same order as compare_routes._graph.
        for fp in sorted(footprints, key=lambda f: (f["ref"], f["pos_nm"])):
            for pad in sorted(fp["pads"], key=lambda p: (p["number"], p["pos_nm"])):
                if pad["cu_layers"]:
                    self.names[id(pad)] = f"p{count[pad['net']]}"
                    count[pad["net"]] += 1
        self.pads = defaultdict(list)
        for pad in board["pads"]:
            if id(pad) in self.names:
                self.pads[pad["net"]].append(pad)
        self.fills = defaultdict(list)
        self.probes = {}
        for zone in board["zones"]:
            if zone["net"] in wanted and not zone["is_rule_area"]:
                self.fills[zone["net"]] += [Fill(layer, ring) for layer, ring in zone["filled_polygons"]]
        self.contacts = {name: [self._contacts(name, fill) for fill in self.fills[name]] for name in self.nets}
        self.graphs = {name: cr._contact_graph(net) for name, net in self.nets.items()}

    def _contacts(self, name, fill):
        """[(item, (x, y) in mm)] where the net touches the fill. A track gets a probe via there."""
        net, layer, out = self.nets[name], self.board["canonical_to_dsn"][fill.layer], []
        for pad in self.pads[name]:
            if fill.layer in pad["cu_layers"] and any(fill.touches_poly(p) for p in pad["shape"]["polys"]):
                out.append((self.names[id(pad)], tuple(v * 1e-6 for v in pad["pos_nm"])))
        self.probes.setdefault(name, len(net["vias"]))
        for index, via in enumerate(net["vias"][:self.probes[name]]):
            if layer in via["layers"] and fill.touches_disk((via["x"] * 1e6, via["y"] * 1e6), via["diameter"] * 5e5):
                out.append((f"v{index}", (via["x"], via["y"])))
        for index, track in enumerate(net["tracks"]):
            if track["layer"] != layer:
                continue
            pts, cum = cr._track_poly(track)
            r = track["width"] * 5e5
            ends = [p for p in (pts[0], pts[-1]) if fill.touches_disk((p[0] * 1e6, p[1] * 1e6), r)]
            if not ends:
                inner = (cr._poly_at(pts, cum, cum[-1] * k / 10) for k in range(1, 10))
                ends = [p for p in inner if fill.touches_disk((p[0] * 1e6, p[1] * 1e6), r)][:1]
            for x, y in ends:
                probe = f"v{len(net['vias'])}"
                net["vias"].append({"x": x, "y": y, "layers": [layer], "diameter": 0.0, "drill": 0.0})
                net["links"].append([f"t{index}", probe])
                out.append((probe, (x, y)))
        return out

    def path(self, name, starts, goals, use_fills=True):
        """The shortest path from any start to any goal, or None. Pads are in the graph by name.

        The result has `mm` and `runs`. A run is a list of items in direct contact. A fill joins
        one run to the next one, and `fills` has its index.
        """
        adj, at = self.graphs[name], defaultdict(list)
        for index, contacts in enumerate(self.contacts[name] if use_fills else ()):
            for item, point in contacts:
                at[item].append((index, point))
        best = {(s, 0): (0.0, 0) for s in starts}
        prev, heap = {}, [(0.0, 0, (s, 0)) for s in sorted(starts)]
        while heap:
            d, hops, u = heapq.heappop(heap)
            if (d, hops) > best[u]:
                continue
            if u[0] in goals:
                return self._runs(d, u, prev)
            steps = [(v, w, hop, None) for v, w, hop in adj.get(u, ())]
            for index, point in at.get(u[0], ()):
                # The distances in one fill are straight. A second step in it cannot be shorter.
                if u in prev and prev[u][1] == index:
                    continue
                steps += [((item, 0), math.dist(point, p), 1, index)
                          for item, p in self.contacts[name][index] if item != u[0]]
            for v, w, hop, fill in steps:
                cand = (d + w, hops + hop)
                if cand < best.get(v, (math.inf, 0)):
                    best[v], prev[v] = cand, (u, fill)
                    heapq.heappush(heap, (*cand, v))
        return None

    @staticmethod
    def _runs(mm, node, prev):
        runs, fills = [[node[0]]], []
        while node in prev:
            node, fill = prev[node]
            if fill is not None:
                fills.append(fill)
                runs.append([node[0]])
            elif runs[-1][-1] != node[0]:
                runs[-1].append(node[0])
        return {"mm": mm, "runs": [r[::-1] for r in runs[::-1]], "fills": fills[::-1]}

    def geometry(self, name, path):
        """The tracks and vias of a path. A track has only the part that the path uses."""
        net, tracks, vias, polys = self.nets[name], [], [], {}
        for run in path["runs"]:
            spans = cr._path_track_spans(net, run, polys)
            for k, item in enumerate(run):
                if item[0] == "v" and int(item[1:]) < self.probes.get(name, len(net["vias"])):
                    vias.append(net["vias"][int(item[1:])])
                elif item[0] == "t":
                    pts, cum = cr._poly_of(net, item, polys)
                    part = cr._poly_slice(pts, cum, *spans[k])
                    if sum(math.dist(a, b) for a, b in zip(part, part[1:])) > TOLERANCE_UM * 1e-3:
                        tracks.append(dict(net["tracks"][int(item[1:])], pts=part))
        return tracks, vias


# ---------------------------------------------------------------------------------------------
# Classes.
# ---------------------------------------------------------------------------------------------

def lattice(routed, grid_um):
    """(grid, x, y) in um: the grid phase that most router vias and track ends have."""
    points = [v["pos_nm"] for v in routed["vias"]]
    points += [t[end] for t in routed["tracks"] for end in ("start_nm", "end_nm")]
    if not points:
        raise ValueError("the routed board has no copper, so it does not show the grid")
    residues = defaultdict(list)
    for x, y in points:
        rx, ry = x * 1e-3 % grid_um, y * 1e-3 % grid_um
        residues[round(rx) % round(grid_um), round(ry) % round(grid_um)].append((rx, ry))
    x, y = max(residues.items(), key=lambda kv: (len(kv[1]), kv[0]))[1][0]
    return grid_um, x, y


def _off(value, grid):
    r = value % grid
    return min(r, grid - r)


def off_grid_um(track, grid):
    """How far the line of a straight 45-degree track is from the nearest line of the grid."""
    g, px, py = grid
    x, y = track["x1"] * 1e3 - px, track["y1"] * 1e3 - py
    dx, dy = track["x2"] - track["x1"], track["y2"] - track["y1"]
    if min(abs(dx), abs(dy)) * 1e3 <= TOLERANCE_UM:
        return _off(y if abs(dx) > abs(dy) else x, g)
    return _off(x - y if dx * dy > 0 else x + y, g)


def is_free_angle(track):
    dx, dy = abs(track["x2"] - track["x1"]) * 1e3, abs(track["y2"] - track["y1"]) * 1e3
    return min(dx, dy, abs(dx - dy)) > TOLERANCE_UM


def _samples(pts):
    """Points at most STEP_MM apart. The middle of a track can be far from the pads at its ends."""
    yield pts[0]
    for a, b in zip(pts, pts[1:]):
        steps = max(1, math.ceil(math.dist(a, b) / STEP_MM))
        for k in range(1, steps + 1):
            yield a[0] + (b[0] - a[0]) * k / steps, a[1] + (b[1] - a[1]) * k / steps


def pad_distance_um(point, pads, layer):
    p = [(point[0] * 1e6, point[1] * 1e6)]
    return min((ns._poly_poly_dist_nm(p, poly) * 1e-3 for pad in pads if layer in pad["cu_layers"]
                for poly in pad["shape"]["polys"]), default=math.inf)


def is_pad_stub(track, pads, layer, grid):
    """True for a straight track from a pad to a near grid point, as `plan_no_terminal_pad_access` makes."""
    g, px, py = grid
    return any(
        max(_off(b[0] * 1e3 - px, g), _off(b[1] * 1e3 - py, g)) <= TOLERANCE_UM
        and pad_distance_um(a, pads, layer) <= track["width"] * 500 + TOLERANCE_UM
        and pad_distance_um(b, pads, layer) <= STUB_GRIDS * g
        for a, b in (track["pts"], track["pts"][::-1]))


def classify(tracks, vias, fills, rules, grid, pads, layers):
    """The classes of one path, and the numbers behind them.

    `rules` has the width, narrow width, via and drill of the net in um. `pads` has the pads of the
    net, and `layers` maps each usable layer to its KiCad name.
    """
    found, facts = set(), {"off_grid_um": 0.0, "surface_pad_vias": 0}
    for track in tracks:
        layer = track["layer"]
        if layer not in layers:
            found.add("unusable-layer")
        if track.get("mid") is not None:
            found.add("arc")
        elif is_pad_stub(track, pads, layers.get(layer), grid):
            pass
        elif is_free_angle(track):
            found.add("free-angle")
        else:
            facts["off_grid_um"] = max(facts["off_grid_um"], off_grid_um(track, grid))
        width = track["width"] * 1e3
        if width < rules["width"] - TOLERANCE_UM:
            neck = width >= rules["narrow"] - TOLERANCE_UM and all(
                pad_distance_um(p, pads, layers.get(layer)) <= NECKDOWN_UM for p in _samples(track["pts"]))
            if not neck:
                found.add("narrow-track")
    for via in vias:
        x, y = via["x"], via["y"]
        facts["off_grid_um"] = max(facts["off_grid_um"], _off(x * 1e3 - grid[1], grid[0]),
                                   _off(y * 1e3 - grid[2], grid[0]))
        if via["diameter"] * 1e3 < rules["via"] - TOLERANCE_UM or via["drill"] * 1e3 < rules["drill"] - TOLERANCE_UM:
            found.add("small-via")
        if set(via["layers"]) < set(layers):
            found.add("partial-via")
        copper = {layers.get(l) for l in via["layers"]}
        touched = [pad for pad in pads if any(pad_distance_um((x, y), [pad], l) <= via["diameter"] * 500
                                              for l in copper)]
        if any(len(pad["cu_layers"]) > 1 for pad in touched):
            found.add("via-in-pad")
        elif touched:
            facts["surface_pad_vias"] += 1
    if facts["off_grid_um"] > TOLERANCE_UM:
        found.add("off-grid")
    if fills:
        found.add("pour")
    return [c for c in CLASSES if c in (found or {"none"})], facts


# ---------------------------------------------------------------------------------------------
# The exact verifier.
# ---------------------------------------------------------------------------------------------

def _request(path, net, tracks, vias):
    for t in tracks:
        xy = (f"{v:.4f}" for x, y in t["pts"] for v in (x * 1e3, -y * 1e3))
        yield "\t".join(["wire", str(path), net, t["layer"], f"{t['width'] * 1e3:.4f}", *xy])
    for v in vias:
        yield "\t".join(["via", str(path), net, f"{v['diameter'] * 1e3:.4f}", f"{v['drill'] * 1e3:.4f}",
                         v["layers"][0], v["layers"][-1], f"{v['x'] * 1e3:.4f}", f"{-v['y'] * 1e3:.4f}"])


def run_verifier(exe, dsn, rules, requests):
    """(layers, nets, {path: {check: violations}}) from `kr_verify_fixture DSN replay`."""
    done = rt.run_hidden([exe, dsn, "replay", *rules], input="".join(r + "\n" for r in requests),
                         stdout=subprocess.PIPE, stderr=subprocess.PIPE, encoding="utf-8")
    if done.returncode:
        raise RuntimeError(f"the verifier failed on {dsn}: {done.stderr.strip()}")
    layers, nets, checks = {}, {}, defaultdict(dict)
    for line in done.stdout.splitlines():
        kind, key, *rest = line.split("\t")
        if kind == "layer":
            layers[key] = rest[0] == "1"
        elif kind == "net":
            nets[key] = dict(zip(("width", "min_width", "via", "drill", "pads"), map(float, rest)))
        else:
            checks[int(key)][kind] = json.loads(rest[0])
    return layers, nets, checks


# ---------------------------------------------------------------------------------------------
# One board.
# ---------------------------------------------------------------------------------------------

def replay_board(run_dir, name, designer_path, verifier):
    """One row for each open connection of the board, in the order of the KiCad report."""
    base = os.path.join(run_dir, name)
    routed = read_pcb(base + ".routed.kicad_pcb")
    with open(base + ".routed.drc.json", encoding="utf-8") as f:
        items = json.load(f)["unconnected_items"]
    with open(base + ".route.json", encoding="utf-8") as f:
        grid = lattice(routed, json.load(f)["grid_um"])
    groups = open_groups(routed, items)
    rows = []
    for edge, (item, pair) in enumerate(zip(items, groups), 1):
        rows.append({"board": name, "edge": edge, "net": routed["pads"][next(i for g in pair for i in g)]["net"],
                     "ends": " <-> ".join(e["description"] for e in item["items"]), "result": "no designer board",
                     "classes": []})
    if designer_path is None:
        return rows
    designer = in_fixed_order(read_pcb(designer_path))
    if len(designer["copper_canonical"]) != len(routed["copper_canonical"]):
        raise ValueError(f"{designer_path} has a different number of copper layers")
    match = match_pads(routed, designer)
    ends, wanted = [], set()
    for row, pair in zip(rows, groups):
        found = [[designer["pads"][match[i]] for i in g if i in match] for g in pair]
        nets = {p["net"] for side in found for p in side}
        ends.append((nets, found))
        wanted |= nets
    copper = DesignerCopper(designer, wanted)
    to_dsn = dict(zip((designer["canonical_to_dsn"][l] for l in designer["copper_canonical"]),
                      (routed["canonical_to_dsn"][l] for l in routed["copper_canonical"])))
    requests, paths = [], {}

    def renamed(rows):
        return [dict(r, layers=[to_dsn[l] for l in r["layers"]]) if "layers" in r else dict(r, layer=to_dsn[r["layer"]])
                for r in rows]

    for row, (nets, found) in zip(rows, ends):
        if not all(found):
            row["result"] = "pads not on the designer board"
            continue
        if len(nets) != 1:
            row["result"] = "pads on different designer nets"
            continue
        net = next(iter(nets))
        starts, goals = ({copper.names[id(p)] for p in side} for side in found)
        # A pour is a class only if no path of tracks and vias joins the groups.
        path = copper.path(net, starts, goals, use_fills=False) or copper.path(net, starts, goals)
        if path is None:
            row["result"] = "not joined on the designer board"
            continue
        tracks, vias = map(renamed, copper.geometry(net, path))
        row.update(result="path", length_mm=round(path["mm"], 3), fills=len(path["fills"]))
        paths[row["edge"]] = net, path, tracks, vias
        requests += _request(row["edge"], ns._dsn_net_name(row["net"]), tracks, vias)
    # The other copper of the designer, with the net names of the DSN.
    dsn_name = {designer["pads"][d]["net"]: ns._dsn_net_name(routed["pads"][r]["net"]) for r, d in match.items()}
    for net, data in cr._graph("designer", dict(designer, zones=[]), None)["nets"].items():
        if net in dsn_name:
            tracks = [dict(t, pts=cr._track_poly(t)[0]) for t in renamed(data["tracks"])]
            requests += _request("*", dsn_name[net], tracks, renamed(data["vias"]))
    layers, rules, checks = run_verifier(verifier, base + ".dsn", rt.project_rules(base + ".kicad_pcb"), requests)
    usable = {l: designer["dsn_to_canonical"][d] for d, l in to_dsn.items() if layers.get(l) is False}
    narrow = min(r["width"] for r in rules.values() if r["pads"] >= 2)
    for row in rows:
        if row["edge"] not in paths:
            continue
        net, path, tracks, vias = paths[row["edge"]]
        rule = rules[ns._dsn_net_name(row["net"])]
        rule["narrow"] = max(narrow, rule["min_width"])
        row["classes"], facts = classify(tracks, vias, path["fills"], rule, grid, copper.pads[net], usable)
        row.update(facts, tracks=len(tracks), vias=len(vias), net_width_um=rule["width"], net_via_um=rule["via"],
                   min_width_um=min((t["width"] * 1e3 for t in tracks), default=None),
                   min_via_um=min((v["diameter"] * 1e3 for v in vias), default=None),
                   checks=checks.get(row["edge"], {"margin": [], "rule": [], "copper": []}))
    return rows


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("run_dir")
    ap.add_argument("name")
    ap.add_argument("designer")
    ap.add_argument("--verifier", required=True, help="the kr_verify_fixture program of the build")
    ap.add_argument("--json", help="write all rows, with each violation, to this file")
    args = ap.parse_args(argv)
    rows = replay_board(args.run_dir, args.name, args.designer, args.verifier)
    results = Counter(r["result"] for r in rows)
    classes = Counter(c for r in rows for c in r["classes"])
    print(f"{args.name}: {len(rows)} open connections")
    for text, count in [*results.most_common(), *((c, classes[c]) for c in CLASSES if classes[c])]:
        print(f"  {text}: {count}")
    if args.json:
        with open(args.json, "w", encoding="utf-8", newline="\n") as f:
            json.dump(rows, f, indent=1)
            f.write("\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
