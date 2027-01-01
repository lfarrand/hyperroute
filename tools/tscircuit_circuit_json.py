#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline Circuit JSON <-> KiCad 10 interchange. Both library calls return (output, losses).

  tscircuit_circuit_json.py --circuit-json-in board.json board.kicad_pcb --loss-report in.json
  tscircuit_circuit_json.py board.kicad_pcb --circuit-json-out board.json --loss-report out.json

Coordinates are millimetres. Reflect Y at the origin, with positive angles CCW
in both formats. Rebuild source connectivity by net, independently of element
order. KiCad stores local pad centres and absolute pad orientations.
"""
import argparse
from collections import defaultdict
import json
import math
from pathlib import Path
import sys

if __package__:
    sys.path.insert(0, str(Path(__file__).resolve().parent))
import kicad_noswig as pcb


def number(x):
    x = float(x)
    if not math.isfinite(x):
        raise ValueError("non-finite coordinate")
    return pcb._fmt_num(x)


def quote(x):
    return pcb._quote_kicad_str(str(x))


def xy(p):
    return number(p["x"]) + " " + number(-p["y"])


def rect(center, w, h):
    return [dict(x=center["x"] + i*w/2, y=center["y"] + j*h/2)
            for i, j in ((-1, -1), (1, -1), (1, 1), (-1, 1))]


def polygon(points):
    if len(points) < 3:
        raise ValueError("polygon needs three vertices")
    return "(pts " + " ".join(f"(xy {xy(p)})" for p in points) + ")"


def loss(kind, identity, reason, applied="skipped"):
    return dict(element_type=kind, element_id=str(identity), reason=reason, approximation_applied=applied)


def identity(e):
    return e.get(e["type"] + "_id", e.get("id", "?"))


class Connectivity:
    """Union source and physical endpoints, keeping ID namespaces distinct."""

    @staticmethod
    def links(e):
        yield e["type"], identity(e)
        for key in ("source_net", "source_trace", "source_port", "pcb_port", "pcb_trace", "net"):
            if e.get(key + "_id"):
                yield key, e[key + "_id"]
        if e["type"] == "source_trace":
            for key in ("source_net", "source_port"):
                for value in e.get("connected_" + key + "_ids", []):
                    yield key, value
        if e["type"] == "pcb_trace":
            for p in e.get("route", []):
                for field in ("start_pcb_port_id", "end_pcb_port_id"):
                    if p.get(field):
                        yield "pcb_port", p[field]

    def __init__(self, rows, report):
        self.parents = {}
        self.names = {}
        for e in rows:
            for link in self.links(e):
                self.parents[self.root(link)] = self.key(e)
        for e in rows:
            name = e.get("net_name") or e.get("net")
            if e["type"] == "source_net":
                name = e.get("name") or identity(e)
            if name:
                key = self.key(e)
                if key in self.names and self.names[key] != name:
                    report(e, "Conflicting net names", "used " + self.names[key])
                else:
                    self.names[key] = name
        for e in rows:
            if e.get("source_net_id"):
                self.names.setdefault(self.key(e), e["source_net_id"])
        for kind in ("source_trace", "pcb_trace"):
            for e in rows:
                if e["type"] == kind:
                    self.names.setdefault(self.key(e), identity(e))

    def root(self, key):
        while self.parents.get(key, key) != key:
            parent = self.parents[key]
            self.parents[key] = self.parents.get(parent, parent)
            key = self.parents[key]
        return key

    def key(self, e):
        return self.root((e["type"], identity(e)))

    def net(self, e):
        return self.names.get(self.key(e), "")


FIELDS = {
    "pcb_board": "center width height outline thickness num_layers",
    "pcb_component": "source_component_id center rotation layer footprint name",
    "source_component": "name value footprint",
    "source_net": "name",
    "source_port": "source_component_id name pin_number",
    "source_trace": "connected_source_port_ids connected_source_net_ids",
    "pcb_port": "source_port_id pcb_component_id x y layers",
    "pcb_smtpad": "pcb_component_id pcb_port_id source_port_id x y shape width height radius layer ccw_rotation rotation port_hints pad_number",
    "pcb_plated_hole": "pcb_component_id pcb_port_id source_port_id x y shape outer_diameter hole_diameter layers port_hints pad_number",
    "pcb_trace": "route",
    "pcb_via": "x y outer_diameter hole_diameter layers from_layer to_layer pcb_trace_id",
    "pcb_silkscreen_text": "text anchor_position anchor_alignment font_size layer ccw_rotation x y",
    "pcb_copper_pour": "shape layer points polygon center width height clearance",
}
NET_FIELDS = "source_net_id source_trace_id net net_name net_id".split()


class Writer:
    def __init__(self, rows):
        self.losses = []
        self.rows = defaultdict(list)
        self.index = {}
        for i, e in enumerate(rows):
            kind = e.get("type", "unknown")
            e = dict(e, type=kind)
            if identity(e) == "?":
                e["id"] = f"{kind}_{i}"
            if kind not in FIELDS:
                self.report(e, "Unsupported Circuit JSON element")
                continue
            key = (kind, identity(e))
            if key in self.index:
                raise ValueError(f"duplicate ID {key}")
            self.index[key] = e
            self.rows[kind].append(e)
            self.check(e, e, FIELDS[kind].split() + ["type", "id", kind + "_id"] + NET_FIELDS)
            for field in ("center", "anchor_position"):
                if isinstance(e.get(field), dict):
                    self.check(e, e[field], ("x", "y"))
            for field in ("outline", "points", "polygon"):
                for point in e.get(field) or []:
                    if isinstance(point, dict):
                        self.check(e, point, ("x", "y"))
        self.graph = Connectivity(self.index.values(), self.report)
        self.used = set()
        self.copper = {"top": "F.Cu", "bottom": "B.Cu"}
        self.lines = []
        self.vias = {}

    def check(self, owner, obj, keys):
        for key in sorted(obj.keys() - set(keys)):
            self.report(owner, f"Unsupported field {key}")

    def report(self, e, reason, applied="skipped"):
        self.losses.append(loss(e["type"], identity(e), reason, applied))

    def layer(self, e, layer):
        if layer not in self.copper:
            self.report(e, f"Unknown copper layer {layer}", "used top")
        return self.copper.get(layer, "F.Cu")

    def net(self, e):
        name = self.graph.net(e)
        if not name and e["type"] in ("pcb_via", "pcb_copper_pour"):
            self.report(e, "No net association", "unconnected copper")
        return f"(net {quote(name)})" if name else ""

    def board(self, b):
        count = b.get("num_layers", 2)
        if count not in range(2, 33, 2):
            self.report(b, "Unsupported layer count", "two copper layers")
            count = 2
        layers = ['(0 "F.Cu" signal)']
        for i in range(1, count-1):
            self.copper[f"inner{i}"] = f"In{i}.Cu"
            layers.append(f'({2*i+2} "In{i}.Cu" signal)')
        layers += ['(2 "B.Cu" signal)', '(5 "F.SilkS" user)', '(7 "B.SilkS" user)',
                   '(1 "F.Mask" user)', '(3 "B.Mask" user)', '(13 "F.Paste" user)',
                   '(15 "B.Paste" user)', '(25 "Edge.Cuts" user)']
        self.lines += ['(kicad_pcb (version 20260206) (generator "circuit_json")',
                       f'(general (thickness {number(b.get("thickness", 1.6))}))',
                       "(layers " + " ".join(layers) + ")"]
        points = b.get("outline") or rect(b["center"], b["width"], b["height"])
        self.lines.append(f'(gr_poly {polygon(points)} (stroke (width 0.05) (type solid)) '
                          '(fill no) (layer "Edge.Cuts"))')
        names = set(self.graph.names.values()) | {self.graph.net(e) for e in self.index.values()}
        for index, name in enumerate(sorted(names - {""}), 1):
            self.lines.append(f"(net {index} {quote(name)})")

    def pad(self, e, center, angle, index):
        x, y = pcb.kicad_rotate(e["x"]-center["x"], center["y"]-e["y"], -angle)
        port = self.index.get(("pcb_port", e.get("pcb_port_id")), {})
        if any(port.get(axis, e[axis]) != e[axis] for axis in "xy"):
            self.report(port, "Port position differs from pad", "pad centre")
        source = self.index.get(("source_port", e.get("source_port_id") or port.get("source_port_id")), {})
        for item in (port, source):
            if item:
                self.used.add((item["type"], identity(item)))
        hints = e.get("port_hints") or []
        if len(hints) > 1:
            self.report(e, "Multiple port hints", "single pad number")
        pin = e.get("pad_number") or source.get("pin_number") or (hints[0] if hints else source.get("name"))
        if pin is None:
            self.report(e, "No pin number", f"assigned {index}")
            pin = index
        if source.get("name") and str(pin) != source["name"]:
            self.report(source, "Logical pin name", "pad number only")
        rot = e.get("ccw_rotation", e.get("rotation", 0))
        at = f"(at {number(x)} {number(y)} {number(rot)})"
        if e["type"] == "pcb_plated_hole":
            if e.get("shape", "circle") != "circle":
                self.report(e, "Non-circular plated hole", "circular hole")
            if "layers" in e and set(e["layers"]) != set(self.copper):
                self.report(e, "Partial plated hole span", "all copper layers")
            d = number(e["outer_diameter"])
            spec = (f'thru_hole circle {at} (size {d} {d}) (drill {number(e["hole_diameter"])}) '
                    '(layers "*.Cu" "*.Mask")')
        else:
            side = self.layer(e, e["layer"]).split(".")[0]
            shape = e["shape"]
            if shape == "circle":
                w = h = 2*e["radius"]
            else:
                w, h = e["width"], e["height"]
                if shape not in ("rect", "rotated_rect", "oval"):
                    self.report(e, "Unsupported pad shape", "bounding rectangle")
                shape = "oval" if shape == "oval" else "rect"
            layers = f'"{side}.Cu"'
            if side in ("F", "B"):
                layers += f' "{side}.Paste" "{side}.Mask"'
            spec = f'smd {shape} {at} (size {number(w)} {number(h)}) (layers {layers})'
        return f"(pad {quote(pin)} {spec} {self.net(e)})"

    def footprints(self):
        grouped = defaultdict(list)
        for e in self.rows["pcb_smtpad"] + self.rows["pcb_plated_hole"]:
            grouped[e.get("pcb_component_id")].append(e)
        for i, e in enumerate(self.rows["pcb_component"], 1):
            src = self.index.get(("source_component", e.get("source_component_id")), {})
            if src:
                self.used.add(("source_component", identity(src)))
            ref = src.get("name") or e.get("name") or f"U{i}"
            name = e.get("footprint") or src.get("footprint") or ref
            center, angle = e["center"], e.get("rotation", 0)
            layer = self.layer(e, e.get("layer", "top"))
            self.lines.append(f'(footprint {quote(name)} (layer "{layer}") (at {xy(center)} {number(angle)})')
            for field, val in (("Reference", ref), ("Value", src.get("value", name))):
                self.lines.append(f'(property "{field}" {quote(val)} (at 0 0) (layer "F.SilkS") (hide yes))')
            for j, pad in enumerate(grouped.pop(identity(e), []), 1):
                try:
                    self.lines.append(self.pad(pad, center, angle, j))
                except (KeyError, ValueError, TypeError) as exc:
                    self.report(pad, f"Unsupported pad geometry: {exc}")
            self.lines.append(")")
        for key, item in self.index.items():
            if key[0] in ("source_component", "source_port", "pcb_port") and key not in self.used:
                self.report(item, "No matching physical footprint or pad")
            if key[0] == "source_trace":
                if not item.get("connected_source_port_ids"):
                    self.report(item, "No source ports", "net only")
                for port in item.get("connected_source_port_ids", []):
                    if ("source_port", port) not in self.index:
                        self.report(item, f"Missing source port {port}", "net only")
        for group in grouped.values():
            for pad in group:
                self.report(pad, "Missing PCB component")

    def via(self, e, point):
        layers = point.get("layers") or [point.get("from_layer", "top"), point.get("to_layer", "bottom")]
        span = [self.layer(e, k) for k in (layers[0], layers[-1])]
        if set(span) != {"F.Cu", "B.Cu"}:
            self.report(e, "Blind or buried via", "through via")
        if "outer_diameter" not in point or "hole_diameter" not in point:
            self.report(e, "Missing via dimensions", "default diameter 0.8 mm, drill 0.4 mm where absent")
        via = (f'(via (at {xy(point)}) (size {number(point.get("outer_diameter", 0.8))}) '
               f'(drill {number(point.get("hole_diameter", 0.4))}) (layers "F.Cu" "B.Cu") {self.net(e)})')
        # A route transition may reference a separately dimensioned PCB via.
        # Emit one physical drill, preferring the explicit via record.
        key = (xy(point), self.graph.net(e))
        if key in self.vias:
            if self.vias[key] != via or e["type"] == "pcb_via":
                self.report(e, "Coincident via", "kept first via at this location")
        else:
            self.vias[key] = via
            self.lines.append(via)

    def trace(self, e):
        last = None
        if len(e["route"]) < 2:
            self.report(e, "Route has fewer than two points")
        for point in e["route"]:
            self.check(e, point, ("route_type x y width layer start_pcb_port_id end_pcb_port_id "
                                  "from_layer to_layer outer_diameter hole_diameter").split())
            kind = point.get("route_type", "wire")
            if kind not in ("wire", "via"):
                self.report(e, f"Unsupported route element {kind}")
                last = None
                continue
            try:
                end = xy(point)
                if last and last.get("width") and point.get("width") and last["width"] != point["width"]:
                    self.report(e, "Variable wire width", "constant width per segment")
                if last and xy(last) == end and kind == "wire" and last.get("route_type", "wire") == "wire":
                    self.report(e, "Zero-length wire")
                if last and xy(last) != end:
                    wire = point if kind == "wire" else last
                    layer = self.layer(e, wire["layer"])
                    if last.get("layer", wire["layer"]) != wire["layer"]:
                        self.report(e, "Layer change without via", "segment on destination layer")
                    self.lines.append(f'(segment (start {xy(last)}) (end {end}) '
                                      f'(width {number(wire["width"])}) (layer "{layer}") {self.net(e)})')
                if kind == "via":
                    self.via(e, point)
                last = point
            except (KeyError, TypeError, ValueError) as exc:
                self.report(e, f"Incomplete route point: {exc}")
                last = None

    def graphic(self, e):
        if e["type"] == "pcb_silkscreen_text":
            if e.get("anchor_alignment", "center") != "center":
                self.report(e, "Text alignment", "centered at anchor")
            if e["layer"] not in ("top", "bottom"):
                self.report(e, "Unknown silkscreen layer", "used top")
            side = "B" if e["layer"] == "bottom" else "F"
            mirror = "(justify mirror)" if side == "B" else ""
            size = number(e.get("font_size", 1))
            self.lines.append(f'(gr_text {quote(e["text"])} (at {xy(e.get("anchor_position", e))} '
                              f'{number(e.get("ccw_rotation", 0))}) (layer "{side}.SilkS") '
                              f'(effects (font (size {size} {size}) (thickness 0.15)) {mirror}))')
        else:
            points = e.get("points") or e.get("polygon")
            if points and e.get("shape", "polygon") != "polygon":
                self.report(e, "Non-polygon pour with points", "used polygon points")
            if not points and e.get("shape") == "rect":
                points = rect(e["center"], e["width"], e["height"])
            if not points:
                self.report(e, "Unsupported pour shape")
                return
            layer = self.layer(e, e["layer"])
            self.lines.append(f'(zone {self.net(e)} (layer "{layer}") (hatch edge 0.5) '
                              f'(connect_pads yes (clearance {number(e.get("clearance", 0.3))})) '
                              f'(min_thickness 0.2) (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.3)) '
                              f'(polygon {polygon(points)}))')

    def write(self):
        if len(self.rows["pcb_board"]) != 1:
            raise ValueError("expected one pcb_board")
        self.board(self.rows["pcb_board"][0])
        self.footprints()
        for kind in ("pcb_via", "pcb_trace", "pcb_silkscreen_text", "pcb_copper_pour"):
            for e in self.rows[kind]:
                try:
                    if kind == "pcb_trace":
                        self.trace(e)
                    elif kind == "pcb_via":
                        self.via(e, e)
                    else:
                        self.graphic(e)
                except (KeyError, TypeError, ValueError) as exc:
                    self.report(e, f"Incomplete geometry: {exc}")
        return "\n".join(self.lines + [")", ""]), self.losses


def circuit_json_to_kicad(elements):
    return Writer(elements).write()


def atom(n, key, default=""):
    child = n.find(key)
    return child.atom(1, default) if child else default


def position(n):
    return dict(x=n.num(1), y=-n.num(2))


class Reader:
    def __init__(self, root):
        self.root = root
        self.rows = []
        self.losses = []
        self.count = defaultdict(int)
        self.nets = {}
        self.by_id = {}
        self.traces = {}
        self.layers = {"F.Cu": "top", "B.Cu": "bottom"}
        for net in root.find_all("net"):
            name = pcb.read_net(net, self.by_id)
            if len(net.items) == 3:
                self.by_id[int(net.atom(1))] = name
            if name:
                self.register(name)

    def add(self, kind, **fields):
        self.count[kind] += 1
        key = f"{kind}_{self.count[kind]}"
        self.rows.append({"type": kind, kind + "_id": key, **fields})
        return key

    def report(self, n, reason, applied="skipped"):
        uid = atom(n, "uuid") or atom(n, "tstamp") or f"offset:{n.start}"
        self.losses.append(loss(n.head, uid, reason, applied))

    def audit(self, n, known):
        for child in n.items[1:]:
            if not child.is_list:
                continue
            if child.head not in known.split() + ["uuid", "tstamp"]:
                self.report(child, f"Unsupported {n.head} field")
            elif child.head in ("at", "center", "size", "start", "end", "mid", "xy", "width",
                                "layer", "layers", "net", "net_name", "clearance", "thickness"):
                self.audit(child, "")

    def register(self, name):
        if name not in self.nets:
            self.nets[name] = self.add("source_net", name=name)
        return self.nets[name]

    def connection(self, n, port=None):
        name = pcb.read_net(n.find("net"), self.by_id, net_name=atom(n, "net_name") or None)
        if not name:
            if n.find("net") and atom(n, "net") not in ("", "0"):
                self.report(n, "Unresolved net", "unconnected")
            return {}
        if name not in self.traces:
            ports = []
            trace = self.add("source_trace", connected_source_net_ids=[self.register(name)],
                             connected_source_port_ids=ports)
            self.traces[name] = trace, ports
        trace, ports = self.traces[name]
        if port:
            ports.append(port)
        return dict(source_trace_id=trace, source_net_id=self.nets[name])

    def outline(self):
        layers = self.root.find("layers")
        if layers:
            for layer in layers.items[1:]:
                if not layer.head.isdecimal():
                    self.report(layer, "Unsupported layer entry")
                    continue
                name = layer.atom(1)
                if name.startswith("In") and name.endswith(".Cu"):
                    self.layers[name] = "inner" + name[2:-3]
                if layer.atom(3):
                    self.report(layer, "Layer alias", "canonical name")
        outer, holes, skipped, gaps = pcb._collect_edge_cuts(self.root)
        self.skipped_edges = set(skipped)
        for i, _ in enumerate(holes + outer[1:]):
            self.losses.append(loss("Edge.Cuts", i, "Additional ring unsupported"))
        if gaps:
            self.report(self.root, "Open outline", "bounding rectangle where necessary")
        if not outer:
            self.report(self.root, "No closed outline")
            return
        points = [dict(x=x/1e6, y=-y/1e6) for x, y in outer[0]]
        x, y = zip(*[(p["x"], p["y"]) for p in points])
        general = self.root.find("general")
        if general:
            self.audit(general, "thickness")
        self.add("pcb_board", outline=points, width=max(x)-min(x), height=max(y)-min(y),
                 center=dict(x=(min(x)+max(x))/2, y=(min(y)+max(y))/2),
                 thickness=float(atom(general, "thickness", 1.6)) if general else 1.6,
                 num_layers=len(self.layers))

    def edge(self, n):
        if atom(n, "layer") != "Edge.Cuts" or not n.head.startswith(("fp_", "gr_")):
            return False
        if n.head in self.skipped_edges or n.head in ("gr_text", "fp_text"):
            self.report(n, "Unsupported outline")
            return True
        self.audit(n, "start end center mid pts stroke width fill layer")
        if n.find("stroke"):
            self.audit(n.find("stroke"), "width type")
        if n.find("pts"):
            self.audit(n.find("pts"), "xy arc")
        if n.head.endswith(("arc", "curve", "circle")) or (n.find("pts") and n.find("pts").find("arc")):
            self.report(n, "Curved edge", "polygonal outline")
        return True

    def pad(self, n, at, component, source):
        mode, shape = n.atom(2), n.atom(3)
        if mode not in ("smd", "thru_hole"):
            self.report(n, f"Unsupported pad type {mode}")
            return
        if mode == "smd" and atom(n, "layers") not in self.layers:
            self.report(n, "No supported SMD copper layer")
            return
        self.audit(n, "at size layers drill net")
        if mode == "thru_hole" and not n.find("drill"):
            self.report(n, "Missing plated drill")
            return
        loc, size = n.find("at"), n.find("size")
        dx, dy = pcb.kicad_rotate(loc.num(1), loc.num(2), at.num(3))
        coords = dict(x=round(at.num(1)+dx, 6), y=round(-at.num(2)-dy, 6))
        w, h = size.num(1), size.num(2)
        pin = n.atom(1)
        sp = self.add("source_port", name=pin, source_component_id=source,
                      **({"pin_number": int(pin)} if pin.isdecimal() and str(int(pin)) == pin else {}))
        self.connection(n, sp)
        layers = list(self.layers.values()) if mode == "thru_hole" else [self.layers[atom(n, "layers")]]
        pp = self.add("pcb_port", **coords, layers=layers, pcb_component_id=component, source_port_id=sp)
        common = dict(**coords, pcb_component_id=component, pcb_port_id=pp, port_hints=[pin])
        if mode == "thru_hole":
            drill = n.find("drill")
            oval = drill.atom(1) == "oval"
            if shape != "circle" or oval or w != h:
                self.report(n, "Non-round through pad or slot", "circular annulus")
            self.audit(drill, "")
            self.add("pcb_plated_hole", **common, shape="circle", layers=layers,
                     outer_diameter=min(w, h), hole_diameter=drill.num(2 if oval else 1))
        else:
            if shape == "circle":
                geometry = dict(shape="circle", radius=w/2)
            else:
                if shape not in ("rect", "oval"):
                    self.report(n, f"Unsupported SMD shape {shape}", "bounding rectangle")
                rotation = loc.num(3)
                geometry = dict(width=w, height=h, shape="oval" if shape == "oval" else
                                ("rotated_rect" if rotation else "rect"), ccw_rotation=rotation)
            self.add("pcb_smtpad", **common, layer=layers[0], **geometry)

    def footprint(self, n):
        at = n.find("at")
        props = {p.atom(1): p.atom(2) for p in n.find_all("property")}
        ref = pcb._footprint_reference(n) or n.atom(1)
        self.report(n, "Component type and body dimensions unavailable",
                    "generic chip with pad envelope")
        pads = [p for p in n.find_all("pad") if p.find("at") and p.find("size")]

        def extent(axis):
            starts = [p.find("at").num(axis) - p.find("size").num(axis)/2 for p in pads]
            ends = [p.find("at").num(axis) + p.find("size").num(axis)/2 for p in pads]
            return max(ends, default=0) - min(starts, default=0)

        source = self.add("source_component", name=ref, value=props.get("Value", n.atom(1)),
                          footprint=n.atom(1), ftype="simple_chip")
        component = self.add("pcb_component", source_component_id=source, center=position(at),
                             rotation=at.num(3), layer=self.layers[atom(n, "layer")],
                             width=extent(1), height=extent(2))
        for child in n.items[2:]:
            if not child.is_list or child.head in ("uuid", "at", "layer", "tstamp") or self.edge(child):
                continue
            if child.head == "pad":
                try:
                    self.pad(child, at, component, source)
                except (KeyError, AttributeError, ValueError) as exc:
                    self.report(child, f"Unsupported pad: {exc}")
            elif child.head == "property" and child.atom(1) in ("Reference", "Value"):
                self.audit(child, "at layer hide")
                if atom(child, "hide") != "yes":
                    self.report(child, "Visible property", "value only")
            else:
                self.report(child, "Unsupported footprint element")

    def copper(self, n):
        net = self.connection(n)
        if n.head == "via":
            self.audit(n, "at size drill layers net")
            layers = [self.layers[p.value] for p in n.find("layers").items[1:]]
            if n.atom(1):
                self.report(n, f"Via type {n.atom(1)}", "diameters and layers only")
            if set(layers) != {"top", "bottom"}:
                self.report(n, "Nonstandard via span", "layer names only")
            self.add("pcb_via", **position(n.find("at")), **net, layers=layers,
                     outer_diameter=float(atom(n, "size")), hole_diameter=float(atom(n, "drill")))
            return
        layer = self.layers[atom(n, "layer")]
        if n.head == "segment":
            self.audit(n, "start end width layer net")
            route = [dict(route_type="wire", **position(n.find(k)), layer=layer,
                          width=float(atom(n, "width"))) for k in ("start", "end")]
            self.add("pcb_trace", route=route, **net)
        else:
            self.audit(n, "net net_name layer polygon connect_pads")
            connect = n.find("connect_pads")
            if connect:
                self.audit(connect, "clearance")
                if connect.atom(1) != "yes":
                    self.report(connect, "Pad connection policy", "solid connections")
            if not n.find("polygon"):
                self.report(n, "Zone has no editable polygon")
            # KiCad treats later rings as holes. Never turn a void into copper.
            if len(n.find_all("polygon")) > 1:
                self.report(n, "Zone with cutouts")
                return
            for poly in n.find_all("polygon"):
                self.audit(poly, "pts")
                pts = poly.find("pts")
                self.audit(pts, "xy")
                if pts.find("arc"):
                    self.report(poly, "Curved zone boundary")
                    continue
                points = [position(p) for p in pts.find_all("xy")]
                if len(points) < 3:
                    self.report(poly, "Too few polygon vertices")
                    continue
                self.add("pcb_copper_pour", shape="polygon", points=points, layer=layer, **net,
                         clearance=float(atom(connect, "clearance", 0.3)) if connect else 0.3)

    def text(self, n):
        self.audit(n, "at layer effects")
        at, effects = n.find("at"), n.find("effects")
        size = 1
        if effects:
            self.audit(effects, "font")
            if effects.find("font"):
                font = effects.find("font")
                self.audit(font, "size")
                size = float(atom(font, "size", 1))
                if font.find("size") and font.find("size").num(2) != size:
                    self.report(font, "Non-square font", "uniform size")
        self.add("pcb_silkscreen_text", text=n.atom(1), anchor_position=position(at), ccw_rotation=at.num(3),
                 font_size=size, anchor_alignment="center", layer="top" if atom(n, "layer") == "F.SilkS" else "bottom")

    def read(self):
        self.outline()
        for n in self.root.items[1:]:
            if n.head in ("version", "generator", "generator_version", "layers", "general", "net") or self.edge(n):
                continue
            try:
                if n.head == "footprint":
                    self.footprint(n)
                elif n.head in ("segment", "via", "zone") and not n.find("keepout"):
                    self.copper(n)
                elif n.head == "gr_text" and atom(n, "layer") in ("F.SilkS", "B.SilkS"):
                    self.text(n)
                else:
                    self.report(n, "Unsupported KiCad element")
            except (KeyError, ValueError, AttributeError) as exc:
                self.report(n, f"Unsupported geometry or layer: {exc}")
        return self.rows, self.losses


def kicad_to_circuit_json(text):
    roots = pcb.parse_sexpr(text)
    if len(roots) != 1 or roots[0].head != "kicad_pcb":
        raise ValueError("expected one kicad_pcb")
    return Reader(roots[0]).read()


def main(argv=None, *, structured=False):
    parser = argparse.ArgumentParser(description=__doc__)
    direction = parser.add_mutually_exclusive_group(required=True)
    direction.add_argument("--circuit-json-in", type=Path)
    direction.add_argument("--circuit-json-out", type=Path)
    parser.add_argument("board", nargs="?", type=Path, help="KiCad output for import, input for export")
    parser.add_argument("--pcb-in", type=Path)
    parser.add_argument("--pcb-out", type=Path)
    parser.add_argument("--loss-report", "--report", required=not structured, type=Path)
    args = parser.parse_args(argv)
    circuit = args.circuit_json_in or args.circuit_json_out
    board, wrong = (args.pcb_out, args.pcb_in) if args.circuit_json_in else (args.pcb_in, args.pcb_out)
    if wrong or bool(args.board) == bool(board):
        parser.error("select one KiCad board in the correct direction")
    args.board = args.board or board
    paths = [p for p in (circuit, args.board, args.loss_report) if p]
    if any(a.resolve() == b.resolve() or (a.exists() and b.exists() and a.samefile(b))
           for i, a in enumerate(paths) for b in paths[:i]):
        parser.error("input, output and loss report must be distinct files")
    if args.circuit_json_in:
        data, losses = circuit_json_to_kicad(json.loads(circuit.read_text(encoding="utf8")))
        target = args.board
    else:
        rows, losses = kicad_to_circuit_json(args.board.read_text(encoding="utf8"))
        data = json.dumps(rows, indent=2, allow_nan=False) + "\n"
        target = circuit
    report = losses
    if structured:
        skipped = sum(item["approximation_applied"] == "skipped" for item in losses)
        report = dict(lossless=not losses, skipped=skipped, approximated=len(losses)-skipped, losses=losses)
    payload = json.dumps(report, indent=2) + "\n"
    if args.loss_report:
        args.loss_report.write_bytes(payload.encode("utf8"))
    else:
        print(payload, end="")
    target.write_bytes(data.encode("utf8"))
    return 0


if __name__ == "__main__":
    main()
