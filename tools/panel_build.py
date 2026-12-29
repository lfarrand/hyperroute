#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Make a row or a two-dimensional panel of rectangular KiCad 10 boards. All internal lengths are nm."""
import argparse
import copy
import csv
import html
import io
from dataclasses import dataclass
import hashlib
import json
import math
from pathlib import Path
import re
import tempfile
import uuid

import kicad_noswig as ns
from kicad_roundtrip import run_hidden


def require(ok, message):
    if not ok:
        raise ValueError(message)


def one(node, key):
    fields = node.find_all(key)
    require(len(fields) == 1, f"Expected one {key} in {node.head}")
    return fields[0]


def walk(node):
    yield node
    for child in node.items[1:]:
        if child.is_list:
            yield from walk(child)


def render(node):
    if node.is_list:
        return "(" + " ".join(map(render, node.items)) + ")"
    return ns._quote_kicad_str(node.value) if node.quoted else node.value


def nm(node, index=1):
    value = node.atom(index)
    require(re.fullmatch(r"-?\d{1,4}(?:\.\d{1,6})?", value), f"Invalid dimension in {node.head}")
    return round(float(value) * 1_000_000)


def mm(x):
    return ns._fmt_num(x / 1_000_000)


def xy(node):
    return nm(node), nm(node, 2)


def unique_fields(pairs):
    data = dict(pairs)
    require(len(data) == len(pairs), "Duplicate shop limit")
    return data


def settings(profile):
    require(isinstance(profile, dict) and profile.get("method") in ("score", "tabs"),
            "Specify score or tabs")
    keys = {"rail_um", "fiducial_um", "tool_hole_um", "copper_gap_um", "part_gap_um"}
    keys |= ({"score_width_um"} if profile["method"] == "score"
             else {"cutter_um", "tab_um", "drill_um", "pitch_um"})
    require(set(profile) == keys | {"method"}, "Expected method and " + ", ".join(sorted(keys)))
    for k in sorted(keys):
        require(type(profile[k]) is int and 0 < profile[k] <= 1_000_000,
                f"Expected a positive integer in um for {k}")
    return {k[:-3]: profile[k] * 1000 for k in keys}


@dataclass
class Source:
    header: list
    circuit: list
    bounds: tuple


def edge_points(edge):
    """Only reduce a drawing to two points if no other field changes its shape."""
    allowed = {"start", "end", "layer", "uuid", "locked", "stroke"}
    if edge.head == "gr_rect":
        allowed.update(("radius", "fill"))
    for field in edge.items[1:]:
        require(field.head in allowed, f"Unsupported rectangular outline field {field.head}")
        allowed.remove(field.head)
        if field.head == "stroke":
            width = one(field, "width")
            style = one(field, "type")
            require(len(field.items) == 3 and len(width.items) == len(style.items) == 2
                    and nm(width) >= 0 and style.atom(1) in ("solid", "default"),
                    "Unsupported outline stroke")
            continue
        count = 3 if field.head in ("start", "end") else 2
        require(len(field.items) == count, f"Invalid outline {field.head}")
        if field.head == "radius":
            require(nm(field) == 0, "The outline radius must be zero")
        elif field.head == "fill":
            require(field.atom(1) in ("no", "none"), "Unsupported outline fill")
        elif field.head == "locked":
            require(field.atom(1) in ("yes", "no"), "Invalid outline lock")
    require(one(edge, "layer").atom(1) == "Edge.Cuts", "Supply the outline on Edge.Cuts")
    return xy(one(edge, "start")), xy(one(edge, "end"))


def rectangle(edges):
    require(edges, "Supply one rectangular outline on Edge.Cuts")
    pairs = [edge_points(edge) for edge in edges]
    xs, ys = zip(*(point for pair in pairs for point in pair))
    left, right, top, bottom = min(xs), max(xs), min(ys), max(ys)
    require(left < right and top < bottom, "Empty outline")
    if len(edges) != 1 or edges[0].head != "gr_rect":
        corners = [(left, top), (right, top), (right, bottom), (left, bottom)]
        expected = {frozenset((corners[i - 1], corners[i])) for i in range(4)}
        require(len(edges) == 4 and all(e.head == "gr_line" for e in edges)
                and set(map(frozenset, pairs)) == expected, "Expected four rectangular edges")
    return left, top, right, bottom


def protect(source, shop, marks=()):
    left, top, right, bottom = source.bounds
    # Cover the full width of the V groove, or both rows of perforations.
    extra = max(shop.get("score_width", 0), shop.get("drill", 0)) // 2
    vertical = extra if shop.get("layout") else 0

    def check(x, y, rx, ry, kind):
        gap = shop[kind + "_gap"]
        require(min(x - left, right - x) >= rx + gap + extra
                and min(y - top, bottom - y) >= ry + gap + vertical, f"{kind} too near a cut or break line")

        for fx, fy in marks:
            require(abs(x - fx) >= rx + gap + shop["fiducial"] // 2
                    or abs(y - fy) >= ry + gap + shop["fiducial"] // 2, "Local fiducial conflict")

    for i, (fx, fy) in enumerate(marks):
        margin = shop["fiducial"] // 2 + shop["copper_gap"] + extra
        require(min(fx - left, right - fx, fy - top, bottom - fy) >= margin, "Fiducial near cut")
        for x, y in marks[:i]:
            require(max(abs(x - fx), abs(y - fy)) >= shop["fiducial"] + shop["copper_gap"],
                    "Overlapping fiducials")

    for obj in source.circuit:
        if obj.head == "segment":
            width = nm(one(obj, "width"))
            require(width > 0, "Invalid track width")
            x, y = xy(one(obj, "start"))
            dx, dy = xy(one(obj, "end"))
            check((x + dx) // 2, (y + dy) // 2, (abs(x - dx) + width + 1) // 2,
                  (abs(y - dy) + width + 1) // 2, "copper")
        elif obj.head == "via":
            size = nm(one(obj, "size"))
            require(0 < nm(one(obj, "drill")) <= size and not obj.find("padstack"), "Unsupported via")
            check(*xy(one(obj, "at")), (size + 1) // 2, (size + 1) // 2, "copper")
        else:
            at = one(obj, "at")
            x, y = xy(at)
            rot = angle(at) if shop.get("layout") else turn(at) * 90_000_000
            pads = obj.find_all("pad")
            require(pads, "Missing pads")
            parts = [(x, y, 0, 0)]
            for pad in pads:
                require(pad.atom(3) in ("rect", "circle", "oval", "roundrect")
                        and not any(pad.find(k) for k in ("padstack", "primitives", "rect_delta", "offset")),
                        "Unsupported pad")
                local = one(pad, "at")
                dx, dy = spin(xy(local), rot)
                w, h = xy(one(pad, "size"))
                require(min(w, h) > 0, "Invalid pad size")
                require(pad.atom(3) != "circle" or w == h, "Invalid circular copper pad")
                pad_angle = angle(local) if shop.get("layout") else turn(local) * 90_000_000
                if pad_angle % 90_000_000:
                    r = math.radians(pad_angle / 1e6)
                    c, s = abs(math.cos(r)), abs(math.sin(r))
                    w, h = math.ceil(w * c + h * s) + 2, math.ceil(w * s + h * c) + 2
                elif pad_angle % 180_000_000:
                    w, h = h, w
                if pad.find("drill"):
                    drill = one(pad, "drill")
                    require(len(drill.items) == 2 and nm(drill) > 0, "Unsupported pad drill")
                    w, h = max(w, nm(drill)), max(h, nm(drill))
                box = x + dx, y + dy, (w + 1) // 2, (h + 1) // 2
                check(*box, "copper")
                parts.append(box)
            for child in obj.items[2:]:
                require(child.head in {"at", "layer", "uuid", "property", "pad", "attr", "locked",
                                       "descr", "tags", "fp_line", "fp_rect", "model",
                                       "embedded_fonts", "allow_soldermask_bridges",
                                       "duplicate_pad_numbers_are_jumpers"},
                        f"Unsupported footprint field {child.head}")
                if child.head in ("property", "fp_line", "fp_rect"):
                    layer = one(child, "layer").atom(1)
                    require(layer in {"F.Fab", "B.Fab", "F.SilkS", "B.SilkS", "F.CrtYd", "B.CrtYd"},
                            "Unsupported copper or mechanical graphic")
                    if child.head != "property":
                        radius = (nm(one(one(child, "stroke"), "width")) + 1) // 2
                        require(radius >= 0, "Invalid stroke")
                        a, b = xy(one(child, "start")), xy(one(child, "end"))
                        points = [a, b]
                        if child.head == "fp_rect":
                            points.extend(((a[0], b[1]), (b[0], a[1])))
                        for point in points:
                            dx, dy = spin(point, rot)
                            parts.append((x + dx, y + dy, radius, radius))
            if marks:
                # Keep the body interior clear too, including disconnected graphics.
                x0 = min(cx - rx for cx, cy, rx, ry in parts)
                x1 = max(cx + rx for cx, cy, rx, ry in parts)
                y0 = min(cy - ry for cx, cy, rx, ry in parts)
                y1 = max(cy + ry for cx, cy, rx, ry in parts)
                check((x0 + x1) // 2, (y0 + y1) // 2, (x1 - x0 + 1) // 2, (y1 - y0 + 1) // 2, "part")
            for box in parts:
                check(*box, "part")


def turn(at):
    angle = nm(at, 3) if len(at.items) > 3 else 0
    require(angle % 90_000_000 == 0, "Only orthogonal rotations are supported")
    return angle // 90_000_000 % 4


def rotate(point, turns):
    x, y = point
    return ((x, y), (y, -x), (-x, -y), (-y, x))[turns]


def angle(at):
    require(len(at.items) in (3, 4), "Invalid anchor")
    return (nm(at, 3) if len(at.items) == 4 else 0) % 360_000_000


def spin(point, degrees):
    if degrees % 90_000_000 == 0:
        return rotate(point, degrees // 90_000_000 % 4)
    r = math.radians(degrees / 1e6)
    c, s = math.cos(r), math.sin(r)
    x, y = point
    return round(x * c + y * s), round(y * c - x * s)


def read_source(text, shop):
    root, = ns.parse_sexpr(text)
    require(root.head == "kicad_pcb" and one(root, "version").atom(1) == "20260206",
            "Supply a KiCad 10 board with inline net names")
    require(nm(one(one(root, "general"), "thickness")) > 0, "Invalid stack thickness")
    layers = {n.atom(1) for n in one(root, "layers").items[1:]}
    require({"F.Cu", "B.Cu", "F.Mask", "Edge.Cuts", "Dwgs.User", "F.Fab"} <= layers,
            "Missing panel layers")
    header, circuit, edges = [], [], []
    for node in root.items[1:]:
        if node.head in {"version", "generator", "generator_version", "general", "paper", "layers",
                         "setup", "embedded_fonts"}:
            one(root, node.head)
            header.append(node)
        elif node.head in ("gr_rect", "gr_line"):
            edges.append(node)
        elif node.head in ("footprint", "segment", "via"):
            circuit.append(node)
        else:
            raise ValueError(f"Unsupported board field {node.head}")
    require(any(n.head == "footprint" for n in circuit), "Missing circuit")
    ids = set()
    refs = set()
    for obj in circuit + edges:
        if obj.head in ("segment", "via", "footprint"):
            # Normalize positions once so that inverse copies compare directly.
            for key in (("start", "end") if obj.head == "segment" else ("at",)):
                point = one(obj, key)
                for atom, value in zip(point.items[1:3], xy(point)):
                    atom.value = mm(value)
        for node in walk(obj):
            if node.head in ("footprint", "segment", "via", "pad", "property", "fp_line", "fp_rect",
                             "gr_line", "gr_rect"):
                one(node, "uuid")
            if node.head == "uuid":
                key = uuid.UUID(node.atom(1))
                require(key.int and key not in ids, "Invalid or duplicate UUID")
                ids.add(key)
            if node.head == "net":
                require(len(node.items) == 2 and node.items[1].quoted, "Expected a named net")
            if node.head in ("pad", "via", "segment"):
                require(len(node.find_all("net")) <= 1, "Duplicate net")
        if obj.head == "footprint":
            ref, = [p.atom(2) for p in obj.find_all("property") if p.atom(1) == "Reference"]
            require(ref and ref not in refs, "Missing or duplicate reference")
            refs.add(ref)
    source = Source(header, circuit, rectangle(edges))
    protect(source, shop)
    if shop.get("layout"):
        for fp in circuit:
            if fp.head == "footprint":
                for obj in [fp, *fp.find_all("pad")]:
                    at = one(obj, "at")
                    set_angle(at, angle(at))
                    set_xy(at, xy(at))
                for obj in fp.find_all("fp_line") + fp.find_all("fp_rect"):
                    for key in ("start", "end"):
                        set_xy(one(obj, key), xy(one(obj, key)))
                for prop in fp.find_all("property"):
                    at = one(prop, "at")
                    set_xy(at, xy(at))
                    set_angle(at, angle(at))
    return source


def uid(name):
    return str(uuid.uuid5(uuid.NAMESPACE_URL, "hyperroute/panel/" + name))


def set_xy(node, point):
    for atom, value in zip(node.items[1:3], point):
        atom.value = mm(value)


def set_angle(at, value):
    at.items[3:] = [ns.SExpr(False, mm(value % 360_000_000), [], 0, 0)]


def mirror_text(prop):
    effects = prop.find("effects")
    if effects is None:
        effects, = ns.parse_sexpr("(effects)")
        prop.items.append(effects)
    justify = effects.find("justify")
    if justify is None:
        justify, = ns.parse_sexpr("(justify)")
        effects.items.append(justify)
    flag = next((n for n in justify.items[1:] if n.value == "mirror"), None)
    if flag is None:
        justify.items.append(ns.SExpr(False, "mirror", [], 0, 0))
    else:
        justify.items.remove(flag)
        if len(justify.items) == 1:
            effects.items.remove(justify)
        if len(effects.items) == 1:
            prop.items.remove(effects)


@dataclass(frozen=True)
class Frame:
    offset: tuple
    turns: int
    flip: bool

    def point(self, point, undo=False):
        dx, dy = self.offset
        x, y = point
        if undo:
            x, y = rotate((x - dx, y - dy), -self.turns % 4)
            return x, -y if self.flip else y
        x, y = rotate((x, -y if self.flip else y), self.turns)
        return x + dx, y + dy

    def direction(self, value, undo=False):
        delta = self.turns * 90_000_000
        if self.flip:
            return (delta - value) % 360_000_000
        return (value - delta if undo else value + delta) % 360_000_000

    def move(self, obj, undo):
        for key in (("start", "end") if obj.head == "segment" else ("at",)):
            at = one(obj, key)
            set_xy(at, self.point(xy(at), undo))
        if obj.head == "footprint":
            # Pad positions are local. Pad angles are absolute.
            for child in [obj, *obj.find_all("pad")]:
                at = one(child, "at")
                set_angle(at, self.direction(angle(at), undo))
        if not self.flip:
            return
        for node in walk(obj):
            if node.head in ("layer", "layers"):
                for atom in node.items[1:]:
                    if atom.value.startswith(("F.", "B.")):
                        atom.value = ("B" if atom.value[0] == "F" else "F") + atom.value[1:]
            elif node.head in ("pad", "property", "fp_line", "fp_rect"):
                for key in (("at",) if node.head in ("pad", "property") else ("start", "end")):
                    at = one(node, key)
                    x, y = xy(at)
                    set_xy(at, (x, -y))
                    if node.head == "property":
                        set_angle(at, -angle(at))
                        mirror_text(node)
            elif node.head == "model":
                raise ValueError("Cannot mirror a 3D model")


def transform(circuit, index, offset, inverse=None):
    """Move a circuit and give it an independent set of names and UUIDs."""
    result = copy.deepcopy(circuit)
    restore = {}
    for obj in result:
        if isinstance(offset, Frame):
            offset.move(obj, inverse is not None)
        else:
            for key in (("start", "end") if obj.head == "segment" else ("at",)):
                point = one(obj, key)
                set_xy(point, tuple(a + b for a, b in zip(xy(point), offset)))
        for node in walk(obj):
            if node.head == "uuid":
                atom = node.items[1]
                if inverse is None:
                    new = uid(f"{index}/{atom.value}")
                    restore[new] = atom.value
                    atom.value = new
                else:
                    require(atom.value in inverse, "Unknown copy UUID")
                    atom.value = inverse[atom.value]
            elif node.head == "net" or (node.head == "property" and node.atom(1) == "Reference"):
                net = node.head == "net"
                atom = node.items[1 if net else 2]
                prefix = f"P{index}" + ("/" if net else "_")
                if atom.value:
                    if inverse is None:
                        atom.value = prefix + atom.value
                    else:
                        require(atom.value.startswith(prefix), "Shared net or reference")
                        atom.value = atom.value[len(prefix):]
    return result, restore


def verify(text, copies):
    """Read the panel text and reverse each placement and identity change."""
    root, = ns.parse_sexpr(text)
    ids = [uuid.UUID(n.atom(1)) for n in walk(root) if n.head == "uuid"]
    require(len(ids) == len(set(ids)), "Duplicate panel UUID")
    sources = {uuid.UUID(old) for _, _, restore in copies for old in restore.values()}
    require(sources.isdisjoint(ids), "Panel reuses a source UUID")
    objects = [n for n in root.items[1:] if n.head in ("footprint", "segment", "via")]
    start = 0
    for i, (src, offset, restore) in enumerate(copies, 1):
        end = start + len(src.circuit)
        undo = offset if isinstance(offset, Frame) else tuple(-v for v in offset)
        original, _ = transform(objects[start:end], i, undo, restore)
        require(list(map(render, original)) == list(map(render, src.circuit)), "Copy differs from source")
        start = end
    for feature in objects[start:]:
        require(feature.head == "footprint" and feature.atom(1) == "Panel"
                and not any(n.head == "net" for n in walk(feature)), "Unexpected panel circuit")


def machinery(width, height, cuts, shop, rows=(), slots=(), local=()):
    rail, fid, hole = shop["rail"], shop["fiducial"], shop["tool_hole"]
    gap = shop["copper_gap"]
    score = shop.get("score_width", 0)
    require(rail >= max(fid, hole) + 2 * gap + max(score, shop.get("drill", 0))
            and height // 4 >= (fid + hole) // 2 + gap,
            "Insufficient rail or tool clearance")
    features = []

    def graphic(a, b, mid=None, layer="Edge.Cuts", stroke=50000):
        def point(key, p):
            return f"({key} {mm(p[0])} {mm(p[1])})"
        kind = "gr_arc" if mid else "gr_line"
        curve = point("mid", mid) if mid else ""
        features.append(f'({kind} {point("start", a)} {curve} {point("end", b)} '
                        f'(stroke (width {mm(stroke)}) (type solid)) (layer "{layer}") '
                        f'(uuid "{uid(str(len(features)))}"))')

    def mark(ref, x, y, diameter, copper=False, back=False):
        d = mm(diameter)
        pad = 'smd circle' if copper else 'np_thru_hole circle'
        face = "B" if back else "F"
        layers = f'"{face}.Cu" "{face}.Mask"' if copper else '"*.Cu" "*.Mask"'
        effects = "(effects (font (size 1 1)) (justify mirror))" if back else ""
        drill = "" if copper else f"(drill {d})"
        features.append(f'(footprint "Panel" (layer "{face}.Cu") (uuid "{uid(ref)}") (at {mm(x)} {mm(y)}) '
                        f'(property "Reference" "{ref}" (at 0 0) (layer "{face}.Fab") (hide yes) {effects} '
                        f'(uuid "{uid(ref + "/ref")}")) (attr board_only exclude_from_pos_files exclude_from_bom) '
                        f'(pad "" {pad} (at 0 0) (size {d} {d}) {drill} (layers {layers}) '
                        f'(uuid "{uid(ref + "/pad")}")))')

    bands = [0, *rows, height]
    for i, x in enumerate((rail // 2, width - rail // 2)):
        first, last = bands[1] // 4, height - (height - bands[-2]) // 4
        mid = height // 2
        if rows:
            mid = bands[1] // 2
            require(min(mid - first, last - mid) >= (hole + fid) // 2 + gap
                    and min(first, height - last) >= (fid + score) // 2 + gap
                    and bands[1] - mid >= (hole + score) // 2 + gap, "Rail mark near score")
        mark(f"H{i+1}", x, mid, hole)
        for j, y in enumerate((first, last), 1):
            mark(f"FID{2*i + j}", x, y, fid, True)
    for i, (x, y, back) in enumerate(local, 1):
        mark(f"LOCAL{i}", x, y, fid, True, back)
    graphic((0, 0), (0, height))
    graphic((width, 0), (width, height))
    if score:
        for y in rows:
            graphic((0, y), (width, y), layer="Dwgs.User", stroke=score)
        for x in cuts:
            graphic((x, 0), (x, height), layer="Dwgs.User", stroke=score)
        if not slots:
            for y in (0, height):
                graphic((0, y), (width, y))
            return features
        cuts = slots

    radius = shop["cutter"] // 2
    tab, drill, pitch = shop["tab"], shop["drill"], shop["pitch"]
    require(pitch > drill and tab >= 3 * pitch + drill and shop["cutter"] >= pitch,
            "Invalid tab, cutter or drill clearance")
    bridges = []
    for lo, hi in zip(bands, bands[1:]):
        inset = (hi - lo) // 4
        require(inset > tab // 2 + radius + score // 2, "Insufficient cutter access near score")
        bridges.extend((lo + inset, hi - inset))
    # Open slots at both ends and leave two bridges per row.
    previous = 0
    for x in cuts:
        right = x + 2 * radius
        center = x + radius
        for y, sign in ((0, 1), (height, -1)):
            end = bridges[0] if y == 0 else bridges[-1]
            depth = end - sign * (tab // 2 + radius)
            graphic((previous, y), (x, y))
            graphic((x, y), (x, depth))
            graphic((x, depth), (right, depth), (center, depth + sign * radius))
            graphic((right, depth), (right, y))
        previous = right
        for start, end in zip(bridges, bridges[1:]):
            a, b = start + tab // 2 + radius, end - tab // 2 - radius
            graphic((x, a), (right, a), (center, a - radius))
            graphic((x, b), (right, b), (center, b + radius))
            for side in (x, right):
                graphic((side, a), (side, b))
        for side in (x, right):
            for y in bridges:
                for dy in (-pitch, 0, pitch):
                    mark(f"MB{len(features)}", side, y + dy, drill)
    for y in (0, height):
        graphic((previous, y), (width, y))
    return features


def construct(texts, profile):
    if isinstance(profile, dict) and profile.get("method") == "production":
        return production(texts, profile, None, list(range(len(texts))))[0]
    shop = settings(profile)
    require(1 <= len(set(texts)) <= 2, "Supply one or two board designs")
    designs = {text: read_source(text, shop) for text in dict.fromkeys(texts)}
    first = designs[texts[0]]
    height = first.bounds[3] - first.bounds[1]
    row = list(map(render, first.header))
    x = shop["rail"]
    cuts = [x]
    copies = []
    for i, text in enumerate(texts, 1):
        src = designs[text]
        left, top, right, bottom = src.bounds
        require(bottom - top == height, "Incompatible outline heights")
        for key in ("general", "layers", "setup"):
            require([render(n) for n in src.header if n.head == key] ==
                    [render(n) for n in first.header if n.head == key], "Incompatible stack or setup")
        x += shop.get("cutter", 0)
        offset = x - left, -top
        circuit, restore = transform(src.circuit, i, offset)
        copies.append((src, offset, restore))
        row.extend(map(render, circuit))
        x += right - left
        cuts.append(x)
    width = x + shop.get("cutter", 0) + shop["rail"]
    require(max(width, height) <= 1_000_000_000, "Panel exceeds 1 m")
    row.extend(machinery(width, height, cuts, shop))
    text = "(kicad_pcb\n  " + "\n  ".join(row) + ")\n"
    verify(text, copies)
    return text


def length(value):
    require(type(value) is int and 0 <= value <= 1_000_000, "Invalid layout dimension in um")
    return value * 1000


def check_flip(src):
    # Only two external copper layers and symmetric face treatments are supported.
    layers = next(n for n in src.header if n.head == "layers")
    names = {n.atom(1) for n in layers.items[1:]}
    require({n for n in names if n.endswith(".Cu")} == {"F.Cu", "B.Cu"}, "Cannot mirror inner layers")
    for node in src.header:
        if node.head == "setup":
            if node.find("stackup"):
                stack = one(node, "stackup").find_all("layer")
                require(len(stack) >= 3 and len(stack) % 2 == 1
                        and stack[len(stack) // 2].atom(1).startswith("dielectric ")
                        and sum(layer.atom(1) == "F.Cu" for layer in stack) == 1,
                        "Cannot prove stackup symmetry")
                for front, back in zip(stack[:len(stack) // 2], reversed(stack)):
                    require(front.atom(1).startswith("F.") and back.atom(1) == "B." + front.atom(1)[2:]
                            and list(map(render, front.items[2:])) == list(map(render, back.items[2:])),
                            "Asymmetric stackup")
            for field in node.items[1:]:
                if field.find("front") or field.find("back"):
                    require(one(field, "front").atom(1) == one(field, "back").atom(1),
                            "Cannot mirror asymmetric setup")


def instances(designs, layout, slots, shop):
    specs = layout["instances"]
    require(isinstance(specs, list) and specs, "Supply panel instances")
    index = 0
    for spec in specs:
        keys = {"source", "revision", "x_um", "y_um", "rotation", "flip"}
        require(isinstance(spec, dict) and keys <= spec.keys() <= keys | {"rows", "columns", "marks_um"},
                "Invalid panel instance")
        source, revision = spec["source"], spec["revision"]
        require(type(source) is int and 0 <= source < len(designs)
                and isinstance(revision, str) and revision.strip(), "Missing board or revision")
        src = designs[source]
        rotation, flip = spec["rotation"], spec["flip"]
        require(type(rotation) is int and rotation in (0, 90, 180, 270) and type(flip) is bool,
                "Use quarter turns and a Boolean flip")
        if flip:
            check_flip(src)
        linear = Frame((0, 0), rotation // 90, flip)
        left, top, right, bottom = src.bounds
        a, b = linear.point((left, top))
        c, d = linear.point((right, bottom))
        w, h = abs(c - a), abs(d - b)
        nx, ny = spec.get("columns", 1), spec.get("rows", 1)
        require(type(nx) is int and type(ny) is int and min(nx, ny) >= 1
                and index + nx * ny <= 4096, "Invalid grid count")
        marks = spec.get("marks_um", [])
        require(isinstance(marks, list) and all(isinstance(p, list) and len(p) == 2 for p in marks),
                "Invalid local fiducials")
        points = [(left + length(x), top + length(y)) for x, y in marks]
        if points:
            protect(src, shop, points)
        for j in range(ny):
            x, y = length(spec["x_um"]), length(spec["y_um"]) + j * h
            for _ in range(nx):
                frame = Frame((x - min(a, c), y - min(b, d)), linear.turns, flip)
                index += 1
                yield (source, revision, frame, (x, y, x + w, y + h), [frame.point(p) for p in points])
                x += w
                if x in slots:
                    x += shop["cutter"]


def cut_plan(boxes, width, height, slots, shop):
    """Full V cuts cannot cross a board. Slots run parallel to the rails."""
    rail, cutter = shop["rail"], shop["cutter"]
    require(0 < 2 * rail < width and height > 0, "Invalid rail or panel boundary")
    edges = {rail, width - rail}
    rows = {0, height}
    area = 0
    previous = None
    for slot in slots:
        require(rail <= slot and slot + cutter <= width - rail and
                (previous is None or slot > previous + cutter), "Invalid mouse-bite slot")
        previous = slot
        edges.update((slot, slot + cutter))
    for i, (x, y, r, b) in enumerate(boxes):
        require(rail <= x < r <= width - rail and 0 <= y < b <= height, "Rail or boundary conflict")
        require(all(r <= s or x >= s + cutter for s in slots), "Mouse-bite slot crosses board")
        require(all(r <= l or x >= u or b <= t or y >= v for l, t, u, v in boxes[:i]), "Boards overlap")
        edges.update((x, r))
        rows.update((y, b))
        area += (r - x) * (b - y)
    require(area == (width - 2 * rail - cutter * len(slots)) * height, "Unassigned panel area")
    scores = sorted(edges - set(slots) - {s + cutter for s in slots})
    rows = sorted(rows - {0, height})
    for x, y, r, b in boxes:
        require(not any(x < s < r for s in scores) and not any(y < s < b for s in rows),
                "V-score crosses board")
    return scores, rows


def production(texts, profile, table, names):
    layout = profile.get("layout")
    require(isinstance(layout, dict) and set(layout) == {"width_um", "height_um", "slots_um", "instances"},
            "Invalid production layout")
    base = {k: v for k, v in profile.items() if k != "layout"}
    require(base.get("method") == "production", "Expected production method")
    score = base.pop("score_width_um", None)
    require(length(score) > 0, "Missing score width")
    shop = dict(settings(dict(base, method="tabs")), layout=True, score_width=length(score))
    width, height = length(layout["width_um"]), length(layout["height_um"])
    require(isinstance(layout["slots_um"], list), "Expected a list of slots")
    slots = sorted(length(s) for s in layout["slots_um"])
    designs = [read_source(text, shop) for text in texts]
    require(designs and len(names) == len(designs), "Missing board sources")
    for key in ("general", "layers", "setup"):
        require(len({tuple(render(n) for n in src.header if n.head == key) for src in designs}) == 1,
                "Incompatible stack or setup")
    jobs = list(instances(designs, layout, set(slots), shop))
    scores, rows = cut_plan([j[3] for j in jobs], width, height, slots, shop)
    panel = list(map(render, designs[0].header))
    copies, marks, records = [], [], []
    hashes = [hashlib.sha256(t.encode()).hexdigest() for t in texts]
    for i, (source, revision, frame, bounds, points) in enumerate(jobs, 1):
        src = designs[source]
        circuit, restore = transform(src.circuit, i, frame)
        copies.append((src, frame, restore))
        marks.extend((x, y, frame.flip) for x, y in points)
        panel.extend(map(render, circuit))
        records.append(dict(instance=i, source=names[source], source_sha256=hashes[source],
                            revision=revision, bounds_nm=bounds, offset_nm=frame.offset,
                            rotation=frame.turns * 90, flip=frame.flip))
    panel.extend(machinery(width, height, scores, shop, rows, slots, marks))
    text = "(kicad_pcb\n  " + "\n  ".join(panel) + ")\n"
    verify(text, copies)
    return text, assembly_files(text, copies, records, table)


def orientations(table):
    if table is None:
        return {}, {}, False
    data = json.loads(table, object_pairs_hook=unique_fields)
    require(isinstance(data, dict) and set(data) == {"schema_version", "assembler", "bottom", "entries"}
            and type(data["schema_version"]) is int and data["schema_version"] == 1
            and isinstance(data["assembler"], str) and data["assembler"].strip()
            and data["bottom"] in ("normal", "negate") and isinstance(data["entries"], list),
            "Invalid CPL orientation table")
    mapping = {}
    for entry in data["entries"]:
        require(isinstance(entry, dict) and set(entry) == {"family", "mpn", "pin", "ipc_zero_deg", "offset_deg"}
                and all(isinstance(entry[k], str) and entry[k].strip() for k in ("family", "mpn", "pin"))
                and all(type(entry[k]) is int and entry[k] in (0, 90, 180, 270)
                        for k in ("ipc_zero_deg", "offset_deg")), "Invalid orientation entry")
        key = entry["family"], entry["mpn"]
        require(key not in mapping, "Duplicate orientation entry")
        mapping[key] = entry
    meta = dict(schema_version=1, assembler=data["assembler"], bottom=data["bottom"],
                sha256=hashlib.sha256(table).hexdigest())
    return meta, mapping, data["bottom"] == "negate"


def csv_text(rows):
    stream = io.StringIO(newline="")
    csv.writer(stream, lineterminator="\n").writerows(rows)
    return stream.getvalue()


def verify_cpl(text, expected):
    rows = list(csv.reader(io.StringIO(text, newline=""), strict=True))
    require(rows and rows[0] == ["Ref", "Val", "Package", "PosX", "PosY", "Rot", "Side"]
            and len(rows) == len(expected) + 1, "Invalid CPL rows")
    for row, (ref, original, frame, entry, mirror) in zip(rows[1:], expected):
        require(len(row) == 7 and row[0] == ref, "Invalid CPL reference")
        at = one(original, "at")
        back = (one(original, "layer").atom(1) == "B.Cu") != frame.flip
        require(row[6] == ("bottom" if back else "top"), "CPL side mismatch")
        require(all(re.fullmatch(r"-?\d{1,4}(?:\.\d{1,6})?", v) for v in row[3:5]), "Invalid CPL coordinates")
        x, y = (round(float(v) * 1e6) for v in row[3:5])
        require(frame.point((-x if mirror else x, -y), True) == xy(at), "CPL coordinate mismatch")
        if entry is None:
            require(not row[5], "Unexpected unverified CPL rotation")
            continue
        require(re.fullmatch(r"\d{1,3}(?:\.\d{1,6})?", row[5]), "Invalid CPL angle")
        corrected = round(float(row[5]) * 1e6) - entry["offset_deg"] * 1_000_000
        native = (180_000_000 - corrected if mirror else corrected) + entry["ipc_zero_deg"] * 1_000_000
        require(frame.direction(native, True) == angle(at), "CPL rotation mismatch")


def assembly_files(text, copies, records, table):
    """Use the serialized board for placement and the source for the inverse check."""
    root, = ns.parse_sexpr(text)
    footprints = iter(root.find_all("footprint"))
    meta, mapping, negate = orientations(table)
    header = ["Ref", "Val", "Package", "PosX", "PosY", "Rot", "Side"]
    cpl, expected, audit, proof = [], [], [], []
    bom = {}
    for i, (src, frame, _) in enumerate(copies, 1):
        for original in src.circuit:
            if original.head != "footprint":
                continue
            fp = next(footprints)
            fields = unique_fields([(p.atom(1), p.atom(2)) for p in fp.find_all("property")])
            ref, family = fields["Reference"], fp.atom(1)
            value = fields.get("Value", "")
            mpn = fields.get("MPN", "").strip() or fields.get("Manufacturer Part Number", "").strip()
            flags = {n.value for attr in fp.find_all("attr") for n in attr.items[1:]}
            if "dnp" in flags:
                continue
            layer = one(fp, "layer").atom(1)
            require(layer in ("F.Cu", "B.Cu"), "Unknown component side")
            back = layer == "B.Cu"
            side = "bottom" if back else "top"
            if "exclude_from_bom" not in flags:
                key = fields.get("Manufacturer", ""), mpn, family, value, side
                bom.setdefault(key, []).append(ref)
            if "exclude_from_pos_files" in flags:
                continue
            at = one(fp, "at")
            x, y = xy(at)
            mirror = back and negate
            entry = mapping.get((family, mpn))
            pads = fp.find_all("pad")
            pins = [p for p in pads if entry and p.atom(1) == entry["pin"]]
            record = dict(instance=i, reference=ref, family=family, mpn=mpn, side=side,
                          board_deg=mm(angle(at)), status="orientation_unverified")
            rotation = ""
            if len(pins) == 1:
                relative = angle(at) - entry["ipc_zero_deg"] * 1_000_000
                target = (180_000_000 - relative if mirror else relative) + entry["offset_deg"] * 1_000_000
                rotation = mm(target % 360_000_000)
                dx, dy = spin(xy(one(pins[0], "at")), angle(at))
                record.update(status="verified", rule=entry, rotation_deg=rotation, pin_nm=[x + dx, y + dy])
                label = html.escape(f'{ref} {side} pin {entry["pin"]} {rotation} deg')
                proof.append(f'<g><title>{label}</title>')
                for pad in pads:
                    u, v = spin(xy(one(pad, "at")), angle(at))
                    proof.append(f'<circle cx="{mm(x+u)}" cy="{mm(y+v)}" r=".15" fill="#789"/>')
                proof.append(f'<path d="M {mm(x)} {mm(y)} L {mm(x+dx)} {mm(y+dy)}" stroke="#b30" stroke-width=".1"/>'
                             f'<circle cx="{mm(x+dx)}" cy="{mm(y+dy)}" r=".32" fill="#b30"/>'
                             f'<text x="{mm(x)}" y="{mm(y)}" font-size=".65">{label}</text></g>')
            else:
                entry = None
            audit.append(record)
            cpl.append([ref, value, family.split(":")[-1], mm(-x if mirror else x), mm(-y), rotation, side])
            expected.append((ref, original, frame, entry, mirror))
    files = {}
    for suffix, side in ((".cpl.csv", None), (".top.csv", "top"), (".bottom.csv", "bottom")):
        subset = [(r, check) for r, check in zip(cpl, expected) if side is None or r[-1] == side]
        files[suffix] = csv_text([header] + [r for r, _ in subset])
        verify_cpl(files[suffix], [check for _, check in subset])
    files[".bom.csv"] = csv_text([["Manufacturer", "MPN", "Family", "Value", "Side", "Quantity", "References"]]
                                 + [[*key, len(refs), ",".join(refs)] for key, refs in sorted(bom.items())])
    edges = [xy(one(line, "start")) for line in root.find_all("gr_line")]
    width, height = (mm(max(axis)) for axis in zip(*edges))
    for record in records:
        x, y, r, b = record["bounds_nm"]
        proof.append(f'<rect x="{mm(x)}" y="{mm(y)}" width="{mm(r-x)}" height="{mm(b-y)}" '
                     'stroke="#555" stroke-width=".08" fill="none"/>')
    files[".pins.svg"] = "\n".join([f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {width} {height}">',
                                     *proof, "</svg>", ""])
    files[".assembly.json"] = json.dumps(dict(instances=records, orientations=meta, parts=audit,
                                            panel_sha256=hashlib.sha256(text.encode()).hexdigest()),
                                         indent=2, sort_keys=True) + "\n"
    return files


def check_drc(path):
    report = path.with_suffix(".json")
    proc = run_hidden(["kicad-cli", "pcb", "drc", "--format", "json", "--all-track-errors",
                       "--severity-all", "--output", str(report), str(path)],
                      capture_output=True, text=True)
    require(proc.returncode == 0 and report.is_file(), f"KiCad DRC failed: {proc.stderr.strip()}")
    data = json.loads(report.read_text(encoding="utf-8"))
    require(isinstance(data, dict) and data.get("kicad_version") == "10.0.9", "Use KiCad 10.0.9")
    for key in ("violations", "unconnected_items"):
        require(data.get(key) == [], f"KiCad DRC {key}: {str(data.get(key))[:500]}")


def export(paths, profile, output, table=None):
    require(output.suffix == ".kicad_pcb" and not output.exists(), "Use a new .kicad_pcb file")
    for path in [*paths, output]:
        require(not any(path.with_suffix(ext).exists() for ext in (".kicad_pro", ".kicad_dru")),
                "Use standalone boards without project rules")
    originals = {path: path.read_bytes() for path in paths}
    texts = [originals[p].decode("utf-8") for p in paths]
    files = {}
    if isinstance(profile, dict) and profile.get("method") == "production":
        text, assembly = production(texts, profile, table, [p.name for p in paths])
        panel = text.encode("utf-8")
        files = {output.with_suffix(suffix): data.encode("utf-8") for suffix, data in assembly.items()}
        require(not any(p.exists() for p in files), "Use new assembly output names")
    else:
        panel = construct(texts, profile).encode("utf-8")
    with tempfile.TemporaryDirectory() as tmp:
        for i, data in enumerate([*originals.values(), panel]):
            path = Path(tmp) / f"board{i}.kicad_pcb"
            path.write_bytes(data)
            check_drc(path)
    require(all(p.read_bytes() == data for p, data in originals.items()), "Source changed during DRC")
    written = []
    try:
        for path, data in [*files.items(), (output, panel)]:
            with path.open("xb") as file:
                written.append(path)
                file.write(data)
    except OSError:
        for path in written:
            path.unlink()
        raise


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--limits", required=True, type=Path, help="Shop limits in JSON")
    parser.add_argument("--output", required=True, type=Path, help="New .kicad_pcb file")
    parser.add_argument("boards", nargs="+", type=Path, help="One source per copy, from left to right")
    args = parser.parse_args(argv)
    try:
        profile = json.loads(args.limits.read_text(encoding="utf-8"), object_pairs_hook=unique_fields)
        database = args.limits.with_name("kr_cpl_orientations.json")
        table = None
        if isinstance(profile, dict) and profile.get("method") == "production" and database.exists():
            table = database.read_bytes()
        export(args.boards, profile, args.output, table)
    except (OSError, ValueError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
