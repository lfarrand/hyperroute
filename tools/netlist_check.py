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
from collections import defaultdict
import importlib
import json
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
            tie=ties.get(id(pad["node"])), optional=pad["type"] == "np_thru_hole")
    for track in board["tracks"]:
        if track["layer"] not in index:
            continue
        (x0, y0), (x1, y1) = track["start_nm"], track["end_nm"]
        point = track.get("mid_nm") or ((x0 + x1) // 2, (y0 + y1) // 2)
        add("track", track["node"], track["net"], {index[track["layer"]]: point},
            f"track on {track['layer']}")
    for via in board["vias"]:
        layers = [index[layer] for layer in ns.via_layers(board, via)]
        add("via", via["node"], via["net"], {i: via["pos_nm"] for i in layers}, "via",
            hole=via["pos_nm"], span=(min(layers), max(layers)))
    for zone in board["zones"]:
        if zone["is_rule_area"]:
            continue
        for layer, points in zone["filled_polygons"]:
            if layer in index:
                add("zone", zone["node"], zone["net"], {index[layer]: None}, f"zone on {layer}",
                    polygon=points)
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


class Resolver:
    """Find the items of the board that an entry of a KiCad report names."""

    def __init__(self, items):
        self.items = items
        self.by_uuid = defaultdict(list)
        for i, item in enumerate(items):
            if item["uuid"]:
                self.by_uuid[item["uuid"]].append(i)

    def find(self, entry):
        """Return item indices. Copied parts can share a UUID: the nearest one is meant. Each fill
        of a zone has the UUID of the zone, and the report does not say which one is meant."""
        found = self.by_uuid.get(entry.get("uuid"), [])
        if len(found) < 2 or self.items[found[0]]["kind"] == "zone":
            return found
        x, y = entry["pos"]["x"] * 1e6, entry["pos"]["y"] * 1e6

        def distance(i):
            points = list(self.items[i]["at"].values()) + [self.items[i]["hole"]]
            return min((p[0] - x) ** 2 + (p[1] - y) ** 2 for p in points if p)
        return [min(found, key=distance)]


def compare_opens(items, groups, opens, drc, resolver):
    """Compare the open connections of each net.

    The open connections of KiCad are a tree over the pieces of a net. Join the pieces that KLayout
    found along that tree. A connection between two pieces that are already joined is an open that
    only KiCad has. Pieces that stay apart are opens that only KLayout has.
    """
    entries = drc.get("unconnected_items", [])
    if len(entries) >= ns.DRC_UNCONNECTED_CAP:
        raise CheckError(f"KiCad stops its report at {ns.DRC_UNCONNECTED_CAP} open connections")
    joined = Groups()
    differences, edges = [], []
    for entry in entries:
        ends = [resolver.find(item) for item in entry["items"]]
        if len(ends) != 2 or not all(ends):
            raise CheckError("the DRC report names an item that the board does not have: "
                             + "; ".join(item["description"] for item in entry["items"]))
        edges.append(ends)
    matched = 0
    # An end that can be one of many zone fills goes last, when the other connections are known.
    for a, b in sorted(edges, key=lambda ends: len(ends[0]) * len(ends[1])):
        net = items[a[0]]["net"]
        pairs = [(net, g, h) for i in a for j in b
                 for g in sorted(groups[i] or {("none", i)}, key=str)
                 for h in sorted(groups[j] or {("none", j)}, key=str)]
        if any(joined.union((n, g), (n, h)) for n, g, h in pairs):
            matched += 1
        else:
            differences.append({"kind": "open", "only": "kicad", "net": net, "cause": None,
                                "between": [items[a[0]]["name"], items[b[0]]["name"]]})
    for net, parts in opens.items():
        apart = defaultdict(list)
        for key, members in parts.items():
            apart[joined.find((net, key))].extend(members)
        if len(apart) > 1:
            differences.append({"kind": "open", "only": "klayout", "net": net, "cause": None,
                                "missing_connections": len(apart) - 1,
                                "between": sorted(_pads(items, m) or [items[m[0]]["name"]]
                                                  for m in apart.values())})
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
