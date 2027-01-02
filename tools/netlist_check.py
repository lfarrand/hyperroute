#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Find the opens and shorts of a routed board with KLayout, and compare them with KiCad (Plan item 310).

KiCad is the referee for the connections of each routed board. This tool is a second referee.
It does not use the connection code or the clearance code of KiCad or of HyperRoute:

1. Plot the board to Gerber and Excellon files, or read a folder that has them.
2. KLayout reads the files and extracts the copper nets. A plated hole connects the copper that it
   touches on the layers of its span. KLayout gets points to name, and no net names.
3. Compare the extracted nets with the netlist of the board file: each open and each short, by pad.
4. Compare the opens and the shorts with the DRC report of KiCad, by the UUID of each item.

The board file supplies the netlist and the position of each pad, track, via and zone fill.
Plotting uses `kicad-cli`. With `--gerber-dir` the tool does not start KiCad, and it compares with
KiCad only if `--saved-drc` gives a report.

Usage:
  python3 -m pip install klayout==0.30.14
  python3 tools/netlist_check.py ROUTED.kicad_pcb... [--saved-drc] [--json out.json] [--md out.md]
  python3 tools/netlist_check.py ROUTED.kicad_pcb --gerber-dir DIR

`--saved-drc` reads `ROUTED.drc.json` beside each board, which `tools/bench.py` writes.

Exit code: 0 when the two tools agree or each difference has a stated cause, 1 when a difference has
no cause or the files have no copper at an item, 2 when a check could not run. Without a KiCad
report, 1 also means that the files have an open or a short.
"""
import argparse
from collections import Counter, defaultdict
from decimal import Decimal
import importlib
import itertools
import json
import math
import os
import re
import shutil
import sys
import tempfile
from xml.sax.saxutils import escape

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import fab_output_check as fab  # noqa: E402
import kicad_noswig as ns  # noqa: E402

SCHEMA_VERSION = 1
CIRCLE_POINTS = 128  # KLayout draws a round aperture as a polygon inside the circle
DRILL_LAYER = 1000  # first KLayout layer number of the drill files; copper starts at 1
LABEL_DATATYPE = 1

CAUSE_SAME_PAD = "same_pad_number"
CAUSE_ZERO_GAP = "zero_gap_clearance"
CAUSE_CHAIN = "chain_of_copper_without_a_net"
CAUSE_NET_TIE = "net_tie"
CAUSES = {
    CAUSE_SAME_PAD: "The pads have the same number on the same part. KiCad gives each one its own "
                    "'unconnected' net and permits their overlap.",
    CAUSE_ZERO_GAP: "Copper without a net on a part touches these nets. KiCad reports a clearance "
                    "of 0 mm to that copper and not a short.",
    CAUSE_CHAIN: "Polygons without a net touch each other between these nets. KiCad reports the "
                 "contact at each end, and no contact between the polygons.",
    CAUSE_NET_TIE: "A net tie of a part joins these nets. The footprint permits it, so KiCad reports no "
                   "short.",
}

_ZERO_GAP = re.compile(r"\bactual\s+0(?:\.0+)?\s*mm\b")
_COORD_SCALE = {"mm": 1_000_000, "mils": 25_400, "in": 25_400_000, "nm": 1}
_DESC_NET = re.compile(r"\[([^\]]+)\]")
_DESC_LAYERS = re.compile(r"\bon\s+(.+)$")
_DESC_LAYER_TAIL = re.compile(r",\s*(?:priority|length)\b.*$")
_DESC_INCOMPLETE_LAYERS = re.compile(r"\b(?:more|other|others|all)\b|\*", re.I)
_ITEM_LAYER_NAME = re.compile(r"^(?:zone|track)\s+on\s+(.+)$")
_MAX_OBJECT_ASSIGNMENTS = 64
_ONLY_ORDER = {"kicad": 0, "klayout": 1, "ambiguous": 2}


class CheckError(Exception):
    """The check could not run, so there is no result."""


def load_klayout():
    """Return KLayout's database module. It needs no display."""
    try:
        return importlib.import_module("klayout.db")
    except ImportError as exc:
        raise CheckError(f"KLayout's Python module is not installed ({exc}); "
                         "run python3 -m pip install klayout") from exc


class Groups:
    """Union-find over hashable keys."""

    def __init__(self):
        self.parent = {}

    def find(self, key):
        self.parent.setdefault(key, key)
        while self.parent[key] != key:
            self.parent[key] = self.parent[self.parent[key]]
            key = self.parent[key]
        return key

    def union(self, a, b):
        a, b = self.find(a), self.find(b)
        if a == b:
            return False
        self.parent[b] = a
        return True


# ---------------------------------------------------------------------------
# The netlist: what the board file says must be connected
# ---------------------------------------------------------------------------

def _uuid(node):
    uid = node.find("uuid") or node.find("tstamp")
    return uid.atom(1, "") if uid is not None else ""


def plot_origin(board):
    """The drill/place origin, from which the Gerber and drill files are plotted."""
    setup = board["root"].find("setup")
    origin = setup.find("aux_axis_origin") if setup is not None else None
    if origin is None:
        return 0, 0
    return round(origin.num(1) * 1e6), round(origin.num(2) * 1e6)


def board_items(board):
    """List each copper item of a parsed board with the points at which to look for its copper.

    `at` maps a copper layer index to a point in KiCad nm. `hole` is the centre of a plated hole and
    `span` the first and the last layer that it joins.
    """
    copper = board["copper_canonical"]
    index = {name: i for i, name in enumerate(copper)}
    items = []

    def add(kind, node, net, at, name, hole=None, span=None, **extra):
        items.append({"kind": kind, "uuid": _uuid(node), "net": net or "", "at": at, "name": name,
                      "hole": hole, "span": span, **extra})

    ties = {}  # the pads that a footprint permits to touch: net_tie_pad_groups "1, 2" "3, 4"
    for n, footprint in enumerate(board["footprints"]):
        for node in footprint["node"].find_all("net_tie_pad_groups"):
            for k, group in enumerate(node.items[1:]):
                numbers = {number.strip() for number in group.value.split(",")}
                ties.update({id(pad["node"]): (n, k) for pad in footprint["pads"]
                             if pad["number"] in numbers})

    for pad in board["pads"]:
        layers = sorted(index[layer] for layer in pad["cu_layers"])
        if not layers:
            continue
        x, y = pad["pos_nm"]
        offset = None
        drill = pad["node"].find("drill")
        if drill is not None:
            offset = drill.find("offset")
        centre = (x, y)
        if offset is not None:
            dx, dy = ns.kicad_rotate(offset.num(1) * 1e6, offset.num(2) * 1e6, pad["rot_deg"])
            centre = (round(x + dx), round(y + dy))
        plated = pad["type"] == "thru_hole"
        add("pad", pad["node"], pad["net"], {i: centre for i in layers}, f"{pad['ref']}-{pad['number']}",
            hole=(x, y) if plated else None, span=(0, len(copper) - 1) if plated else None,
            tie=ties.get(id(pad["node"])), optional=pad["type"] == "np_thru_hole",
            layers=tuple(sorted(pad["cu_layers"])))
    for track in board["tracks"]:
        if track["layer"] not in index:
            continue
        (x0, y0), (x1, y1) = track["start_nm"], track["end_nm"]
        point = track.get("mid_nm") or ((x0 + x1) // 2, (y0 + y1) // 2)
        add("track", track["node"], track["net"], {index[track["layer"]]: point},
            f"track on {track['layer']}", layers=(track["layer"],))
    for via in board["vias"]:
        vlayers = ns.via_layers(board, via)
        layers = [index[layer] for layer in vlayers]
        add("via", via["node"], via["net"], {i: via["pos_nm"] for i in layers}, "via",
            hole=via["pos_nm"], span=(min(layers), max(layers)), layers=tuple(sorted(vlayers)))
    for zone in board["zones"]:
        if zone["is_rule_area"]:
            continue
        outline_pos = zone["outline"][0] if zone.get("outline") else None
        for layer, points in zone["filled_polygons"]:
            if layer in index:
                add("zone", zone["node"], zone["net"], {index[layer]: None}, f"zone on {layer}",
                    polygon=points, layers=(layer,), outline_pos=outline_pos)
    return items


# ---------------------------------------------------------------------------
# The copper: what KLayout extracts from the fabrication files
# ---------------------------------------------------------------------------

def project_xml(manifest):
    """Write the Gerber and drill files of a manifest as a KLayout PCB project."""
    layers, files = [], []

    def add(name, number):
        files.append(f"<free-file><filename>{escape(name)}</filename><layout-layers>"
                     f"<index>{len(layers)}</index></layout-layers></free-file>")
        layers.append(f"<layout-layer>{number}/0</layout-layer>")

    copper = [f for f in manifest["files"] if f["role"] == "copper"]
    drills = [f for f in manifest["files"] if f["role"] == "drill" and f["plating"] != "non_plated"]
    for entry in copper:
        add(entry["path"], entry["copper_index"] + 1)
    for i, entry in enumerate(drills):
        add(entry["path"], DRILL_LAYER + i)
    xml = ('<?xml version="1.0" encoding="utf-8"?>\n<pcb-project>'
           "<free-layer-mapping>true</free-layer-mapping>"
           f"<layout-layers>{''.join(layers)}</layout-layers>"
           f"<free-files>{''.join(files)}</free-files>"
           f"<num-circle-points>{CIRCLE_POINTS}</num-circle-points>"
           "<merge-flag>true</merge-flag><dbu>0.001</dbu><cell-name>PCB</cell-name></pcb-project>\n")
    return xml, copper, drills


def _inside(kdb, points):
    """A point inside a zone fill: the middle of its largest trapezoid."""
    parts = kdb.Polygon([kdb.Point(x, y) for x, y in points]).decompose_trapezoids()
    if not parts:
        return None
    hull = list(max(parts, key=lambda part: part.area()).each_point())
    return sum(p.x for p in hull) // len(hull), sum(p.y for p in hull) // len(hull)


def extract_groups(kdb, manifest_path, items, origin, layer_count, *, work_dir=None):
    """Return, for each item, the set of extracted copper nets that its points are on.

    An empty set means that the files have no copper at any point of the item.
    """
    with open(manifest_path, encoding="utf-8") as f:
        manifest = json.load(f)
    directory = os.path.dirname(os.path.abspath(manifest_path))
    if work_dir:
        # A package may have its own manifest. Never write a project into that package.
        for index, entry in enumerate(manifest["files"]):
            if entry["role"] in ("copper", "drill"):
                source = os.path.join(directory, entry["path"])
                entry["path"] = f"layer-{index}{os.path.splitext(source)[1]}"
                shutil.copyfile(source, os.path.join(work_dir, entry["path"]))
    xml, copper, drills = project_xml(manifest)
    found = sorted(entry["copper_index"] for entry in copper)
    if found != list(range(layer_count)):
        raise CheckError(f"the board has {layer_count} copper layers, the files have {found}")
    project = os.path.join(work_dir or directory, "klayout.pcb")
    with open(project, "w", encoding="utf-8", newline="\n") as f:
        f.write(xml)
    layout = kdb.Layout()
    layout.read(project)
    top = layout.top_cell()

    def label(number, point, text):
        x, y = point[0] - origin[0], origin[1] - point[1]  # Gerber y points up
        top.shapes(layout.layer(number, LABEL_DATATYPE)).insert(kdb.Text(text, x, y))

    for i, item in enumerate(items):
        for layer, point in item["at"].items():
            if point is None:
                point = _inside(kdb, item["polygon"])
            if point is not None:
                label(layer + 1, point, f"i{i}")
        for k, entry in enumerate(drills):
            if item["hole"] and tuple(entry["span"]) == item["span"]:
                label(DRILL_LAYER + k, item["hole"], f"i{i}")

    netlist = kdb.LayoutToNetlist(kdb.RecursiveShapeIterator(layout, top, []))
    regions = {}
    for number in [i + 1 for i in range(layer_count)] + [DRILL_LAYER + k for k in range(len(drills))]:
        region = netlist.make_polygon_layer(layout.layer(number, 0), f"m{number}")
        texts = netlist.make_text_layer(layout.layer(number, LABEL_DATATYPE), f"t{number}")
        netlist.connect(region)
        netlist.connect(region, texts)
        regions[number] = region
    for k, entry in enumerate(drills):
        first, last = entry["span"]
        for layer in range(first, last + 1):
            netlist.connect(regions[layer + 1], regions[DRILL_LAYER + k])
    netlist.extract_netlist()

    groups = [set() for _ in items]
    number = 0
    for circuit in netlist.netlist().each_circuit():
        for net in circuit.each_net():
            for text in filter(None, net.name.split(",")):
                groups[int(text[1:])].add(number)
            number += 1
    return groups


def check_ipc_package(kdb, gerber_dir, ipc_path, work_dir):
    """Compare the plotted copper with IPC-D-356, without a board or a KiCad DRC report."""
    manifest = fab.prepare_gerber_manifest(gerber_dir, work_dir)
    with open(manifest, encoding="utf-8") as f:
        layers = len(json.load(f)["copper_layers"])
    with open(ipc_path, encoding="utf-8") as f:
        points = fab.parse_ipcd356_netlist(f.read())["test_points"]
    if not layers or not any(tp.net and tp.net != "N/C" for tp in points):
        raise CheckError("A copper layer and a named IPC-D-356 net are required.")

    items = []
    for tp in points:
        access = range(layers) if tp.layer_index is None else [tp.layer_index]
        if any(layer >= layers for layer in access):
            raise CheckError(f"{tp.pad_id()} has an invalid layer {tp.access_code}")
        # IPC and Gerber have the same Y axis. extract_groups takes board coordinates.
        point = (round(tp.x_um * 1000), -round(tp.y_um * 1000))
        net = tp.net
        if not net or net == "N/C":
            net = "" if tp.is_via else f"N/C {tp.pad_id()}"
        items.append({"kind": "via" if tp.is_via else "pad", "name": tp.pad_id(),
                      "net": net, "at": dict.fromkeys(access, point), "hole": None})

    direct = os.path.dirname(manifest) == os.path.abspath(gerber_dir)
    groups = extract_groups(kdb, manifest, items, (0, 0), layers, work_dir=work_dir if direct else None)
    return {"test_points": len(items), "extracted_nets": len(set().union(*groups)),
            **report_faults(items, *find_faults(items, groups))}


# ---------------------------------------------------------------------------
# Opens and shorts
# ---------------------------------------------------------------------------

def _pads(items, members):
    return sorted({items[i]["name"] for i in members if items[i]["kind"] == "pad"})


def find_faults(items, groups):
    """Compare the extracted nets with the netlist. Return the opens, the shorts and the items
    without copper.

    An open is one net on more than one piece of copper. A short is one piece of copper with more
    than one net. Copper without a net makes no short of its own.
    """
    pieces = defaultdict(lambda: defaultdict(list))  # net -> piece of copper -> items
    nets_on = defaultdict(lambda: defaultdict(list))  # piece of copper -> net -> items
    no_copper = []
    for i, item in enumerate(items):
        keys = groups[i]
        if not keys and not item.get("optional"):
            no_copper.append(i)
            keys = {("none", i)}  # a pad that the files do not have is an open of its net
        for key in keys:
            if item["net"]:
                pieces[item["net"]][key].append(i)
                nets_on[key][item["net"]].append(i)
    opens = {net: dict(parts) for net, parts in sorted(pieces.items()) if len(parts) > 1}
    shorts = [dict(nets) for _, nets in sorted(nets_on.items(), key=lambda kv: min(map(min, kv[1].values())))
              if len(nets) > 1]
    return opens, shorts, no_copper


def report_faults(items, opens, shorts, no_copper):
    """The faults with the names of the pads, for the JSON report."""
    return {
        "opens": [{"net": net, "missing_connections": len(parts) - 1,
                   "pieces": sorted(({"pads": _pads(items, members), "items": len(members)}
                                     for members in parts.values()),
                                    key=lambda piece: (piece["pads"], piece["items"]))}
                  for net, parts in opens.items()],
        "shorts": [{"nets": sorted(nets), "pads": {net: _pads(items, nets[net]) for net in sorted(nets)}}
                   for nets in shorts],
        "no_copper": [{"item": items[i]["name"], "net": items[i]["net"]} for i in no_copper],
    }


def _to_nm(value, scale):
    if isinstance(value, bool) or not isinstance(value, (int, float, Decimal)):
        raise CheckError(f"invalid DRC coordinate: {value!r}")
    number = Decimal(str(value))
    if not number.is_finite():
        raise CheckError(f"invalid DRC coordinate: {value!r}")
    a, b = number.as_integer_ratio()
    return (-1 if a < 0 else 1) * ((2 * abs(a) * scale + b) // (2 * b))


def _entry_pos_nm(entry, scale):
    pos = entry.get("pos")
    if isinstance(pos, dict) and "x" in pos and "y" in pos:
        return _to_nm(pos["x"], scale), _to_nm(pos["y"], scale)
    return None


def _entry_net(entry):
    match = _DESC_NET.search(entry.get("description") or "")
    if not match:
        return None
    net = match.group(1).strip()
    return None if not net or net == "<no net>" else net


def _entry_layers(entry):
    explicit = []
    raw_layers = entry.get("layers")
    if isinstance(raw_layers, str):
        explicit.append(raw_layers)
    elif isinstance(raw_layers, (list, tuple, set, frozenset)):
        explicit.extend(raw_layers)
    if isinstance(entry.get("layer"), str):
        explicit.append(entry["layer"])
    cleaned = [layer.strip() for layer in explicit if isinstance(layer, str) and layer.strip()]
    if cleaned:
        if any("*" in layer for layer in cleaned):
            return frozenset()
        return frozenset(cleaned)
    desc = _DESC_NET.sub("", entry.get("description") or "")
    desc = _DESC_LAYER_TAIL.sub("", desc).strip()
    match = _DESC_LAYERS.search(desc)
    if not match:
        return frozenset()
    tail = match.group(1).strip()
    if _DESC_INCOMPLETE_LAYERS.search(tail):
        return frozenset()
    parts = [part.strip() for part in re.split(r"\s*(?:,|\band\b)\s*", tail) if part.strip()]
    return frozenset(parts)


def _item_layers(item):
    raw = item.get("layers")
    if isinstance(raw, str):
        return frozenset([raw]) if raw else frozenset()
    if raw:
        return frozenset(raw)
    if item.get("layer"):
        return frozenset([item["layer"]])
    match = _ITEM_LAYER_NAME.match(item.get("name", ""))
    if match:
        return frozenset([match.group(1)])
    return frozenset()


def _item_points_nm(item):
    if item["kind"] == "zone":
        pos = item.get("outline_pos")
        return [pos] if pos is not None else []
    pts = [p for p in item.get("at", {}).values() if p is not None]
    if item.get("hole") is not None:
        pts.append(item["hole"])
    return pts


def _item_groups(items, groups, idx):
    keys = groups[idx]
    if keys:
        return set(keys)
    if items[idx].get("optional"):
        return set()
    return {("none", idx)}


def _item_sig(item):
    pts = tuple(sorted(
        (k, tuple(v) if v is not None else None)
        for k, v in item.get("at", {}).items()
    ))
    return (
        item["kind"],
        item["name"],
        item["uuid"],
        item["net"],
        tuple(sorted(_item_layers(item))),
        item.get("outline_pos"),
        item.get("hole"),
        pts,
    )


def _endpoint_objects(items, indices):
    grouped = defaultdict(list)
    for i in indices:
        it = items[i]
        key = ("zone", it["uuid"], it["net"], it.get("outline_pos")) if it["kind"] == "zone" else ("item", i)
        grouped[key].append(i)
    return list(grouped.values())


def _max_rainbow_forest(n_vertices, edges_by_color):
    """Exact maximum-cardinality rainbow forest (Graphic intersect Partition matroid).

    `edges_by_color[c]` is a canonically sorted list of `(u, v)` with `0 <= u < v < n_vertices`.
    Returns `(selected_edges, comp, ambiguous_partition)` where `selected_edges` is a list of
    `(color, u, v)`, `comp` maps each vertex to its canonical component id, and
    `ambiguous_partition` is True iff another maximum-cardinality rainbow forest induces a
    different connected-component partition of the vertices.
    """
    ground = [(c, u, v) for c, es in enumerate(edges_by_color) for u, v in es]
    m = len(edges_by_color)
    if n_vertices < 2 or not ground:
        return [], list(range(n_vertices)), False

    uf = list(range(n_vertices))

    def uf_find(x):
        while uf[x] != x:
            uf[x] = uf[uf[x]]
            x = uf[x]
        return x

    selected = set()
    color_used = [None] * m
    for idx, (c, u, v) in enumerate(ground):
        if color_used[c] is not None:
            continue
        ru, rv = uf_find(u), uf_find(v)
        if ru != rv:
            uf[rv] = ru
            selected.add(idx)
            color_used[c] = idx

    max_possible = min(n_vertices - 1, sum(1 for es in edges_by_color if es))
    while len(selected) < max_possible:
        adj = [[] for _ in range(n_vertices)]
        for idx in selected:
            _, u, v = ground[idx]
            adj[u].append((v, idx))
            adj[v].append((u, idx))
        comp = [-1] * n_vertices
        tin = [0] * n_vertices
        tout = [0] * n_vertices
        edge_child = {}
        timer = 0
        cid = 0
        for root in range(n_vertices):
            if comp[root] != -1:
                continue
            stack = [(root, -1, -1, 0)]
            while stack:
                node, parent, pe, state = stack.pop()
                if state == 0:
                    comp[node] = cid
                    tin[node] = timer
                    timer += 1
                    if pe != -1:
                        edge_child[pe] = node
                    stack.append((node, parent, pe, 1))
                    for nxt, eidx in adj[node]:
                        if nxt != parent:
                            stack.append((nxt, node, eidx, 0))
                else:
                    tout[node] = timer
            cid += 1

        in_x1 = []
        x2 = set()
        non_x1_unselected = []
        for idx, (c, u, v) in enumerate(ground):
            if idx in selected:
                continue
            is_x2 = color_used[c] is None
            if is_x2:
                x2.add(idx)
            if comp[u] != comp[v]:
                in_x1.append(idx)
            else:
                non_x1_unselected.append(idx)

        if not in_x1 or not x2:
            break

        parent_map = {idx: None for idx in in_x1}
        queue = list(in_x1)
        head = 0
        target = None
        unvisited_cycle = list(non_x1_unselected)
        while head < len(queue):
            cur = queue[head]
            head += 1
            if cur not in selected:
                y = color_used[ground[cur][0]]
                if y is not None and y not in parent_map:
                    parent_map[y] = cur
                    queue.append(y)
            else:
                ch = edge_child[cur]
                t_in, t_out = tin[ch], tout[ch]
                remaining = []
                for x in unvisited_cycle:
                    _, u, v = ground[x]
                    if (t_in <= tin[u] < t_out) != (t_in <= tin[v] < t_out):
                        parent_map[x] = cur
                        if x in x2:
                            target = x
                            break
                        queue.append(x)
                    else:
                        remaining.append(x)
                if target is not None:
                    break
                unvisited_cycle = remaining

        if target is None:
            break

        cur = target
        while cur is not None:
            if cur in selected:
                selected.remove(cur)
            else:
                selected.add(cur)
            cur = parent_map[cur]
        color_used = [None] * m
        for idx in selected:
            color_used[ground[idx][0]] = idx

    # Compute final component partition of `selected`
    uf = list(range(n_vertices))
    for idx in selected:
        _, u, v = ground[idx]
        ru, rv = uf_find(u), uf_find(v)
        if ru != rv:
            uf[rv] = ru
    comp = [uf_find(v) for v in range(n_vertices)]
    ambiguous_partition = any(
        idx not in selected and comp[u] != comp[v]
        for idx, (_, u, v) in enumerate(ground)
    )
    selected_edges = [ground[idx] for idx in sorted(selected)]
    return selected_edges, comp, ambiguous_partition


def _freeze_between(between):
    if isinstance(between, list):
        return tuple(_freeze_between(x) for x in between)
    return between


def _diff_key(diff):
    return (
        _ONLY_ORDER.get(diff["only"], 9),
        diff.get("net", ""),
        diff.get("missing_connections", 0),
        _freeze_between(diff.get("between", [])),
        diff.get("reason", ""),
    )


class Resolver:
    """Find the items of the board that an entry of a KiCad report names."""

    def __init__(self, items):
        self.items = items
        self.by_uuid = defaultdict(list)
        for i, item in enumerate(items):
            if item["uuid"]:
                self.by_uuid[item["uuid"]].append(i)

    def find(self, entry, *, scale=1_000_000):
        """Return candidate item indices using UUID, net, layer and coordinate evidence.

        All fills of one zone share its UUID and outline origin, so all matching fills are returned.
        Copied non-zone items that tie on layer and distance are all returned so callers can detect
        genuine ambiguity independently of item order.
        """
        found = list(self.by_uuid.get(entry.get("uuid"), []))
        if len(found) < 2:
            return found
        net = _entry_net(entry)
        if net:
            by_net = [i for i in found if self.items[i]["net"] == net]
            if by_net:
                found = by_net
        if len(found) < 2:
            return found
        layers = _entry_layers(entry)
        if layers and all(_item_layers(self.items[i]) for i in found):
            by_layer = [i for i in found if _item_layers(self.items[i]) & layers]
            if by_layer:
                found = by_layer
        if len(found) < 2:
            return found
        pos = _entry_pos_nm(entry, scale)
        if pos is not None:
            x, y = pos
            dists = []
            for i in found:
                pts = _item_points_nm(self.items[i])
                if not pts:
                    dists = None
                    break
                dists.append((min((p[0] - x) ** 2 + (p[1] - y) ** 2 for p in pts), i))
            if dists is not None:
                best = min(d for d, _ in dists)
                found = [i for d, i in dists if d == best]
        return found


def _solve_net_opens(net, items, opens_net, vertex_of, n_vertices, net_entries):
    """Match KiCad opens on one net to KLayout copper pieces independently of input order."""
    ordered = sorted(net_entries, key=lambda e: e["sig"])
    edges_by_color = [e["edges"] for e in ordered]
    selected_edges, comp, ambiguous_partition = _max_rainbow_forest(n_vertices, edges_by_color)
    matched_colors = {c for c, _, _ in selected_edges}
    diffs = []
    for c, entry in enumerate(ordered):
        if c not in matched_colors:
            diffs.append({"kind": "open", "only": "kicad", "net": net, "cause": None,
                          "between": list(entry["between"])})
    if opens_net:
        apart = defaultdict(list)
        for key, members in opens_net.items():
            apart[comp[vertex_of[key]]].extend(members)
        if len(apart) > 1:
            diffs.append({"kind": "open", "only": "klayout", "net": net, "cause": None,
                          "missing_connections": len(apart) - 1,
                          "between": sorted(_pads(items, m) or sorted({items[i]["name"] for i in m})
                                            for m in apart.values())})
    if ambiguous_partition:
        ambig_between = sorted({
            tuple(ordered[c]["between"])
            for c, es in enumerate(edges_by_color)
            for u, v in es
            if comp[u] != comp[v]
        })
        diffs.append({"kind": "open", "only": "ambiguous", "net": net, "cause": None,
                      "between": [list(pair) for pair in ambig_between],
                      "reason": "multiple open assignments match equally well with different remaining opens"})
    diffs.sort(key=_diff_key)
    return len(selected_edges), diffs, ambiguous_partition


def compare_opens(items, groups, opens, drc, resolver):
    """Compare the open connections of each net independently of fill and entry order.

    The open connections of KiCad are a tree over the copper pieces of a net. Each net is matched
    globally via exact maximum-cardinality rainbow forest matching (Graphic intersect Partition
    matroid) over canonically ordered pieces and entries. When endpoint evidence cannot distinguish
    conflicting results, ambiguity is reported explicitly and a pass is withheld.
    """
    entries = drc.get("unconnected_items", [])
    if not isinstance(entries, list):
        raise CheckError("the DRC report has an invalid unconnected_items list")
    if len(entries) >= ns.DRC_UNCONNECTED_CAP or drc.get("unconnected_truncated"):
        raise CheckError(f"KiCad stops its report at {ns.DRC_UNCONNECTED_CAP} open connections")
    units = drc.get("coordinate_units", "mm")
    if units not in _COORD_SCALE:
        raise CheckError(f"unsupported DRC coordinate_units: {units!r}")
    scale = _COORD_SCALE[units]

    # Collect canonical copper-group vertices per net from all board items (independent of order).
    net_members = defaultdict(lambda: defaultdict(list))
    for i, it in enumerate(items):
        if it["net"]:
            for g in _item_groups(items, groups, i):
                net_members[it["net"]][g].append(i)
    for net, parts in opens.items():
        for g, members in parts.items():
            if g not in net_members[net]:
                net_members[net][g].extend(members)

    vertex_of_net = {}
    for net, members_by_g in net_members.items():
        ordered_g = sorted(
            members_by_g,
            key=lambda g: (tuple(sorted(_item_sig(items[i]) for i in members_by_g[g])), str(g)),
        )
        vertex_of_net[net] = {g: idx for idx, g in enumerate(ordered_g)}

    differences = []
    entries_by_net = defaultdict(list)

    for entry in entries:
        raw_items = entry.get("items") if isinstance(entry, dict) else None
        if not isinstance(raw_items, list) or len(raw_items) != 2 or not all(isinstance(r, dict) for r in raw_items):
            raise CheckError("the DRC report has an unconnected_items entry without two items")
        ends = [resolver.find(raw, scale=scale) for raw in raw_items]
        if not all(ends):
            raise CheckError("the DRC report names an item that the board does not have: "
                             + "; ".join((raw.get("description") or raw.get("uuid") or "") for raw in raw_items))

        objs0 = _endpoint_objects(items, ends[0])
        objs1 = _endpoint_objects(items, ends[1])
        raw_pairs = []
        for o0 in objs0:
            n0 = items[o0[0]]["net"]
            g0 = frozenset().union(*(_item_groups(items, groups, i) for i in o0))
            l0 = " / ".join(sorted({items[i]["name"] for i in o0}))
            for o1 in objs1:
                n1 = items[o1[0]]["net"]
                g1 = frozenset().union(*(_item_groups(items, groups, i) for i in o1))
                l1 = " / ".join(sorted({items[i]["name"] for i in o1}))
                raw_pairs.append((n0, n1, g0, g1, l0, l1))

        same_named = [p for p in raw_pairs if p[0] == p[1] and p[0]]
        if same_named:
            raw_pairs = same_named
        else:
            same_any = [p for p in raw_pairs if p[0] == p[1]]
            if same_any:
                raw_pairs = same_any

        entry_meta = tuple(sorted(
            (raw.get("uuid") or "", raw.get("description") or "",
             _entry_pos_nm(raw, scale), tuple(sorted(_entry_layers(raw))))
            for raw in raw_items
        ))
        cand_nets = sorted({p[0] for p in raw_pairs} | {p[1] for p in raw_pairs})
        if len(cand_nets) != 1 or any(p[0] != p[1] for p in raw_pairs):
            label0 = " / ".join(sorted({items[i]["name"] for i in ends[0]}))
            label1 = " / ".join(sorted({items[i]["name"] for i in ends[1]}))
            differences.append({
                "kind": "open", "only": "ambiguous",
                "net": ", ".join(n or "<no net>" for n in cand_nets),
                "cause": None,
                "between": [sorted([label0, label1])],
                "reason": "endpoint evidence cannot distinguish which net the open belongs to",
            })
            continue

        net = cand_nets[0]
        vmap = vertex_of_net.get(net, {})
        # Collapse choices that share the exact same unordered copper-group pair on this net.
        by_groups = defaultdict(set)
        for _, _, g0, g1, l0, l1 in raw_pairs:
            v0 = tuple(sorted(vmap[g] for g in g0 if g in vmap))
            v1 = tuple(sorted(vmap[g] for g in g1 if g in vmap))
            gkey = (v0, v1) if v0 <= v1 else (v1, v0)
            by_groups[gkey].add((l0, l1) if l0 <= l1 else (l1, l0))

        choices = []
        for (v0, v1), label_pairs in sorted(by_groups.items()):
            edges = sorted({(min(u, v), max(u, v)) for u in v0 for v in v1 if u != v})
            between = list(min(label_pairs))
            sig = (tuple(between), tuple(edges), entry_meta)
            choices.append({"between": between, "edges": edges, "sig": sig})
        all_label0 = " / ".join(sorted({p[4] for p in raw_pairs}))
        all_label1 = " / ".join(sorted({p[5] for p in raw_pairs}))
        entries_by_net[net].append({
            "choices": choices,
            "ambiguous_between": sorted([all_label0, all_label1]),
            "entry_meta": entry_meta,
        })

    matched = 0
    for net in sorted(set(opens) | set(entries_by_net)):
        vmap = vertex_of_net.get(net, {})
        n_vertices = len(vmap)
        opens_net = opens.get(net, {})
        net_specs = sorted(
            entries_by_net.get(net, []),
            key=lambda s: (tuple(c["sig"] for c in s["choices"]), tuple(s["ambiguous_between"]), s["entry_meta"]),
        )
        choice_lists = [s["choices"] for s in net_specs]
        total = math.prod((len(cl) for cl in choice_lists), start=1)
        if total == 1:
            same_n, diffs_n, _ = _solve_net_opens(
                net, items, opens_net, vmap, n_vertices, [cl[0] for cl in choice_lists])
            matched += same_n
            differences.extend(diffs_n)
            continue

        if total <= _MAX_OBJECT_ASSIGNMENTS:
            assignments = list(itertools.product(*choice_lists))
        else:
            first = tuple(cl[0] for cl in choice_lists)
            last = tuple(cl[-1] for cl in choice_lists)
            assignments = [first, last]
            for pos, cl in enumerate(choice_lists):
                if len(cl) > 1:
                    for alt in cl[1:]:
                        assignments.append(first[:pos] + (alt,) + first[pos + 1:])

        outcomes = []
        for assignment in assignments:
            same_n, diffs_n, amb_p = _solve_net_opens(net, items, opens_net, vmap, n_vertices, list(assignment))
            outcome_sig = (same_n, tuple(_diff_key(d) for d in diffs_n), amb_p)
            outcomes.append((same_n, diffs_n, outcome_sig))

        unique_sigs = {o[2] for o in outcomes}
        if total <= _MAX_OBJECT_ASSIGNMENTS and len(unique_sigs) == 1:
            matched += outcomes[0][0]
            differences.extend(outcomes[0][1])
        else:
            matched += min(o[0] for o in outcomes)
            common_counts = Counter(_diff_key(d) for d in outcomes[0][1] if d["only"] != "ambiguous")
            for o in outcomes[1:]:
                common_counts &= Counter(_diff_key(d) for d in o[1] if d["only"] != "ambiguous")
            for d in outcomes[0][1]:
                k = _diff_key(d)
                if common_counts[k] > 0:
                    common_counts[k] -= 1
                    differences.append(d)
            ambig_between = sorted({
                tuple(s["ambiguous_between"]) for s in net_specs if len(s["choices"]) > 1
            })
            differences.append({
                "kind": "open", "only": "ambiguous", "net": net, "cause": None,
                "between": [list(pair) for pair in ambig_between],
                "reason": "endpoint evidence cannot distinguish conflicting open assignments",
            })

    differences.sort(key=_diff_key)
    return {"kicad": len(entries), "klayout": sum(len(parts) - 1 for parts in opens.values()),
            "same": matched}, differences


def compare_shorts(items, shorts, drc, resolver):
    """Compare each short. KiCad names two items; copper without a net can be between two nets."""
    contacts = []  # (violation, True for a short, the two ends)
    for violation in drc.get("violations", []):
        is_short = violation["type"] == "shorting_items"
        if is_short or (violation["type"] == "clearance" and _ZERO_GAP.search(violation["description"])):
            ends = [(resolver.find(entry) or [entry["uuid"]])[0] for entry in violation["items"]]
            contacts.append((violation, is_short, ends))

    def chain(nets, only_shorts, net_ties=False):
        """True when the contacts of KiCad join all the nets of this piece of copper."""
        joined = Groups()
        for members in nets.values():
            for i in members:
                joined.union(members[0], i)
                if net_ties and items[i].get("tie"):
                    joined.union(items[i]["tie"], i)
        for _, is_short, ends in contacts:
            if is_short or not only_shorts:
                for end in ends[1:]:
                    joined.union(ends[0], end)
        return len({joined.find(members[0]) for members in nets.values()}) == 1

    def cause(nets, members):
        pads = [items[i] for i in members]
        if (all(p["kind"] == "pad" and p["net"].startswith("unconnected-(") for p in pads)
                and len({p["name"] for p in pads}) == 1):
            return CAUSE_SAME_PAD
        if chain(nets, only_shorts=False):
            return CAUSE_ZERO_GAP
        if chain(nets, only_shorts=False, net_ties=True):
            return CAUSE_NET_TIE
        to_no_net = {items[end]["net"] for violation, _, ends in contacts for end in ends
                     if end in members and any("[<no net>]" in entry["description"]
                                               for entry in violation["items"])}
        return CAUSE_CHAIN if to_no_net >= set(nets) else None

    differences, same, seen = [], 0, set()
    for nets in shorts:
        members = {i for group in nets.values() for i in group}
        named = {n for n, (_, is_short, ends) in enumerate(contacts) if is_short and members & set(ends)}
        seen |= named
        if chain(nets, only_shorts=True) or (named and chain(nets, only_shorts=False)):
            same += 1
        else:
            differences.append({"kind": "short", "only": "klayout", "nets": sorted(nets),
                                "cause": cause(nets, members), "pads": _pads(items, members)})
    for n, (violation, is_short, _) in enumerate(contacts):
        if is_short and n not in seen:
            differences.append({"kind": "short", "only": "kicad", "cause": None,
                                "nets": violation["description"],
                                "pads": [entry["description"] for entry in violation["items"]]})
    return {"kicad": sum(is_short for _, is_short, _ in contacts), "klayout": len(shorts),
            "same": same}, differences


# ---------------------------------------------------------------------------
# One board, and the command line
# ---------------------------------------------------------------------------

def _run(cmd, what):
    proc = fab._run_cmd(cmd)
    if proc.returncode != 0:
        raise CheckError(f"{what} failed ({proc.returncode}): {(proc.stderr or proc.stdout).strip()[-500:]}")


def board_name(path):
    return os.path.basename(path).removesuffix(".kicad_pcb").removesuffix(".routed")


def check_board(kdb, board_path, *, gerber_dir=None, drc_path=None, kicad_cli="kicad-cli"):
    """Check one board. With `gerber_dir` KiCad does not start: without `drc_path` there is then no
    comparison with it."""
    with open(board_path, encoding="utf-8") as f:
        board = ns.parse_board(f.read(), board_path=board_path)
    items = board_items(board)
    layers = len(board["copper_canonical"])
    with tempfile.TemporaryDirectory(prefix="hr-netlist-") as tmp:
        plots = gerber_dir
        if not plots:
            plots = fab.plot_board_fab_outputs(board_path, os.path.join(tmp, "plots"), kicad_cli)
        manifest = fab.prepare_gerber_manifest(plots, tmp)
        if os.path.dirname(manifest) == os.path.abspath(plots):
            raise CheckError(f"{plots} has its own manifest.json; give a folder with a .gbrjob file")
        groups = extract_groups(kdb, manifest, items, plot_origin(board), layers)
        if not gerber_dir and not drc_path:
            drc_path = os.path.join(tmp, "drc.json")
            _run([kicad_cli, "pcb", "drc", "--format", "json", "--severity-error",
                  "--output", drc_path, board_path], "kicad-cli pcb drc")
        drc = None
        if drc_path:
            with open(drc_path, encoding="utf-8") as f:
                drc = json.load(f)
    opens, shorts, no_copper = find_faults(items, groups)
    result = {"board": board_name(board_path), "copper_layers": layers,
              "pads": sum(item["kind"] == "pad" for item in items),
              "extracted_nets": len(set().union(*groups)) if groups else 0,
              **report_faults(items, opens, shorts, no_copper)}
    if drc is not None:
        resolver = Resolver(items)
        open_counts, differences = compare_opens(items, groups, opens, drc, resolver)
        short_counts, more = compare_shorts(items, shorts, drc, resolver)
        result["kicad"] = {"version": drc.get("kicad_version", ""), "opens": open_counts,
                           "shorts": short_counts, "differences": differences + more}
    return result


def failed(row):
    """True when a row has an open question: see the exit codes above."""
    if row["no_copper"]:
        return True
    if "kicad" in row:
        return any(d["cause"] is None for d in row["kicad"]["differences"])
    return bool(row["opens"] or row["shorts"])


def table(report):
    """The Markdown page of a report."""
    out = [f"Second tool: KLayout {report['klayout_version']}. "
           "Each cell of opens and shorts has: same / KiCad / KLayout. "
           "KiCad counts pairs of items that make a short. KLayout counts pieces of copper with "
           "more than one net, and one piece can have many pairs.", "",
           "| Board | Copper layers | Pads | Opens | Shorts | Differences with a cause | Without a cause |",
           "| --- | ---: | ---: | --- | --- | ---: | ---: |"]
    notes = []
    for row in report["boards"]:
        if "error" in row:
            out.append(f"| `{row['board']}` | | | not checked: {row['error']} | | | |")
            continue
        for entry in row["no_copper"]:
            notes.append(f"- `{row['board']}`: the files have no copper at `{entry['item']}` "
                         f"(net `{entry['net'] or '-'}`).")
        if "kicad" not in row:
            count = sum(entry["missing_connections"] for entry in row["opens"])
            out.append(f"| `{row['board']}` | {row['copper_layers']} | {row['pads']} | - / - / {count} | "
                       f"- / - / {len(row['shorts'])} | | |")
            continue
        kicad = row["kicad"]
        cells = [" / ".join(str(kicad[kind][k]) for k in ("same", "kicad", "klayout"))
                 for kind in ("opens", "shorts")]
        known = sum(d["cause"] is not None for d in kicad["differences"])
        out.append(f"| `{row['board']}` | {row['copper_layers']} | {row['pads']} | {cells[0]} | {cells[1]} | "
                   f"{known} | {len(kicad['differences']) - known} |")
        for d in kicad["differences"]:
            what = d["net"] if d["kind"] == "open" else d["nets"]
            what = what if isinstance(what, str) else ", ".join(what)
            if d["only"] == "ambiguous":
                detail = d.get("reason") or "Endpoint evidence cannot distinguish conflicting assignments."
                notes.append(f"- `{row['board']}`: {d['kind']}, ambiguous: `{what}`. {detail}")
            else:
                notes.append(f"- `{row['board']}`: {d['kind']}, only in {d['only']}: `{what}`. "
                             f"{CAUSES.get(d['cause'], 'No cause is known.')}")
    return "\n".join(out + ([""] + notes if notes else [])) + "\n"


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("boards", nargs="+", metavar="ROUTED.kicad_pcb")
    ap.add_argument("--gerber-dir", help="read the Gerber and drill files of the one board from this folder")
    ap.add_argument("--saved-drc", action="store_true", help="read ROUTED.drc.json beside each board")
    ap.add_argument("--kicad-cli", default="kicad-cli")
    ap.add_argument("--json", help="write the report to this file")
    ap.add_argument("--md", help="write the table to this file")
    args = ap.parse_args(argv)
    if args.gerber_dir and len(args.boards) != 1:
        ap.error("--gerber-dir takes one board")
    try:
        kdb = load_klayout()
    except CheckError as exc:
        print(f"netlist_check: {exc}", file=sys.stderr)
        return 2
    report = {"schema_version": SCHEMA_VERSION, "tool": "klayout", "klayout_version": kdb.__version__,
              "boards": []}
    for path in args.boards:
        drc_path = os.path.splitext(path)[0] + ".drc.json" if args.saved_drc else None
        try:
            row = check_board(kdb, path, gerber_dir=args.gerber_dir, drc_path=drc_path,
                              kicad_cli=args.kicad_cli)
        except (CheckError, OSError, RuntimeError, ValueError) as exc:
            row = {"board": board_name(path), "error": str(exc)}
            print(f"netlist_check: {path}: {exc}", file=sys.stderr)
        report["boards"].append(row)
    if args.json:
        with open(args.json, "w", encoding="utf-8", newline="\n") as f:
            json.dump(report, f, indent=1, sort_keys=True)
            f.write("\n")
    page = table(report)
    if args.md:
        with open(args.md, "w", encoding="utf-8", newline="\n") as f:
            f.write(page)
    print(page, end="")
    if any("error" in row for row in report["boards"]):
        return 2
    return int(any(failed(row) for row in report["boards"]))


if __name__ == "__main__":
    sys.exit(main())
