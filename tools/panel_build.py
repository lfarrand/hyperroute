#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Make a single row of rectangular KiCad 10 boards. All internal lengths are nm."""
import argparse
import copy
from dataclasses import dataclass
import json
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


def protect(source, shop):
    left, top, right, bottom = source.bounds
    # Cover the full width of the V groove, or both rows of perforations.
    extra = shop.get("score_width", shop.get("drill")) // 2

    def check(x, y, rx, ry, kind):
        gap = shop[kind + "_gap"]
        require(min(x - left, right - x) >= rx + gap + extra
                and min(y - top, bottom - y) >= ry + gap, f"{kind} too near a cut or break line")

    for obj in source.circuit:
        if obj.head == "segment":
            width = nm(one(obj, "width"))
            require(width > 0, "Invalid track width")
            for key in ("start", "end"):
                check(*xy(one(obj, key)), (width + 1) // 2, (width + 1) // 2, "copper")
        elif obj.head == "via":
            size = nm(one(obj, "size"))
            require(0 < nm(one(obj, "drill")) <= size and not obj.find("padstack"), "Unsupported via")
            check(*xy(one(obj, "at")), (size + 1) // 2, (size + 1) // 2, "copper")
        else:
            at = one(obj, "at")
            x, y = xy(at)
            rot = turn(at)
            pads = obj.find_all("pad")
            require(pads, "Missing pads")
            parts = [(x, y, 0, 0)]
            for pad in pads:
                require(pad.atom(3) in ("rect", "circle", "oval", "roundrect")
                        and not any(pad.find(k) for k in ("padstack", "primitives", "rect_delta", "offset")),
                        "Unsupported pad")
                local = one(pad, "at")
                dx, dy = rotate(xy(local), rot)
                w, h = xy(one(pad, "size"))
                require(min(w, h) > 0, "Invalid pad size")
                require(pad.atom(3) != "circle" or w == h, "Invalid circular copper pad")
                if turn(local) % 2:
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
                        for key in ("start", "end"):
                            dx, dy = rotate(xy(one(child, key)), rot)
                            parts.append((x + dx, y + dy, radius, radius))
            for box in parts:
                check(*box, "part")


def turn(at):
    angle = nm(at, 3) if len(at.items) > 3 else 0
    require(angle % 90_000_000 == 0, "Only orthogonal rotations are supported")
    return angle // 90_000_000 % 4


def rotate(point, turns):
    x, y = point
    return ((x, y), (y, -x), (-x, -y), (-y, x))[turns]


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
    return source


def uid(name):
    return str(uuid.uuid5(uuid.NAMESPACE_URL, "hyperroute/panel/" + name))


def transform(circuit, index, offset, inverse=None):
    """Only board coordinates move. Pad and graphic coordinates stay local."""
    result = copy.deepcopy(circuit)
    restore = {}
    for obj in result:
        for key in (("start", "end") if obj.head == "segment" else ("at",)):
            point = one(obj, key)
            for atom, value, delta in zip(point.items[1:3], xy(point), offset):
                atom.value = mm(value + delta)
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
    """Read the actual panel text. Undo the translation and each identity change."""
    root, = ns.parse_sexpr(text)
    ids = [uuid.UUID(n.atom(1)) for n in walk(root) if n.head == "uuid"]
    require(len(ids) == len(set(ids)), "Duplicate panel UUID")
    sources = {uuid.UUID(old) for _, _, restore in copies for old in restore.values()}
    require(sources.isdisjoint(ids), "Panel reuses a source UUID")
    objects = [n for n in root.items[1:] if n.head in ("footprint", "segment", "via")]
    start = 0
    for i, (src, offset, restore) in enumerate(copies, 1):
        end = start + len(src.circuit)
        original, _ = transform(objects[start:end], i, tuple(-v for v in offset), restore)
        require(list(map(render, original)) == list(map(render, src.circuit)), "Copy differs from source")
        start = end
    for feature in objects[start:]:
        require(feature.head == "footprint" and feature.atom(1) == "Panel"
                and not any(n.head == "net" for n in walk(feature)), "Unexpected panel circuit")


def machinery(width, height, cuts, shop):
    rail, fid, hole = shop["rail"], shop["fiducial"], shop["tool_hole"]
    gap = shop["copper_gap"]
    score = shop.get("score_width", 0)
    require(rail >= max(fid, hole) + 2 * gap + (score or shop["drill"])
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

    def mark(ref, x, y, diameter, copper=False):
        d = mm(diameter)
        pad = 'smd circle' if copper else 'np_thru_hole circle'
        layers = '"F.Cu" "F.Mask"' if copper else '"*.Cu" "*.Mask"'
        drill = "" if copper else f"(drill {d})"
        features.append(f'(footprint "Panel" (layer "F.Cu") (uuid "{uid(ref)}") (at {mm(x)} {mm(y)}) '
                        f'(property "Reference" "{ref}" (at 0 0) (layer "F.Fab") (hide yes) '
                        f'(uuid "{uid(ref + "/ref")}")) (attr board_only exclude_from_pos_files exclude_from_bom) '
                        f'(pad "" {pad} (at 0 0) (size {d} {d}) {drill} (layers {layers}) '
                        f'(uuid "{uid(ref + "/pad")}")))')

    for i, x in enumerate((rail // 2, width - rail // 2)):
        mark(f"H{i+1}", x, height // 2, hole)
        for j in (1, 3):
            mark(f"FID{2*i + (j+1)//2}", x, j * height // 4, fid, True)
    graphic((0, 0), (0, height))
    graphic((width, 0), (width, height))
    if score:
        for y in (0, height):
            graphic((0, y), (width, y))
        for x in cuts:
            graphic((x, 0), (x, height), layer="Dwgs.User", stroke=score)
        return features

    radius = shop["cutter"] // 2
    tab, drill, pitch = shop["tab"], shop["drill"], shop["pitch"]
    require(pitch > drill and tab >= 3 * pitch + drill and shop["cutter"] >= pitch,
            "Invalid tab, cutter or drill clearance")
    first = height // 4
    last = height - first
    require(first > tab // 2 + radius, "Insufficient cutter access")
    # Open slots from both ends. One internal slot leaves two bridges.
    previous = 0
    for x in cuts:
        right = x + 2 * radius
        center = x + radius
        for y, sign in ((0, 1), (height, -1)):
            depth = y + sign * (first - tab // 2 - radius)
            graphic((previous, y), (x, y))
            graphic((x, y), (x, depth))
            graphic((x, depth), (right, depth), (center, depth + sign * radius))
            graphic((right, depth), (right, y))
        previous = right
        a, b = first + tab // 2 + radius, last - tab // 2 - radius
        graphic((x, a), (right, a), (center, a - radius))
        graphic((x, b), (right, b), (center, b + radius))
        for side in (x, right):
            graphic((side, a), (side, b))
            for y in (first, last):
                for dy in (-pitch, 0, pitch):
                    mark(f"MB{len(features)}", side, y + dy, drill)
    for y in (0, height):
        graphic((previous, y), (width, y))
    return features


def construct(texts, profile):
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


def export(paths, profile, output):
    require(output.suffix == ".kicad_pcb" and not output.exists(), "Use a new .kicad_pcb file")
    for path in [*paths, output]:
        require(not any(path.with_suffix(ext).exists() for ext in (".kicad_pro", ".kicad_dru")),
                "Use standalone boards without project rules")
    originals = {path: path.read_bytes() for path in paths}
    texts = [originals[p].decode("utf-8") for p in paths]
    panel = construct(texts, profile).encode("utf-8")
    with tempfile.TemporaryDirectory() as tmp:
        for i, data in enumerate([*originals.values(), panel]):
            path = Path(tmp) / f"board{i}.kicad_pcb"
            path.write_bytes(data)
            check_drc(path)
    require(all(p.read_bytes() == data for p, data in originals.items()), "Source changed during DRC")
    with output.open("xb") as file:
        file.write(panel)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--limits", required=True, type=Path, help="Shop limits in JSON")
    parser.add_argument("--output", required=True, type=Path, help="New .kicad_pcb file")
    parser.add_argument("boards", nargs="+", type=Path, help="One source per copy, from left to right")
    args = parser.parse_args(argv)
    try:
        profile = json.loads(args.limits.read_text(encoding="utf-8"), object_pairs_hook=unique_fields)
        export(args.boards, profile, args.output)
    except (OSError, ValueError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
