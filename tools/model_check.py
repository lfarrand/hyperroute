#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check selected OBJ faces against one KiCad footprint. All report dimensions use mm."""
import argparse
from html import escape
import json
import math
from pathlib import Path
import sys

from kicad_noswig import _footprint_reference, kicad_rotate, parse_sexpr


EPS = 1e-9  # Round-off in mm or mm², below KiCad's coordinate resolution.


def require(condition, message):
    if not condition:
        raise ValueError(message)


def number(value):
    require(type(value) in (float, int) and math.isfinite(value), "Expected a finite number.")
    return value


def positive(value):
    require(number(value) > 0, "Expected a positive dimension.")
    return value


def unique(pairs):
    result = {}
    for key, value in pairs:
        require(key not in result, f"Duplicate field {key}.")
        result[key] = value
    return result


def read_obj(text):
    """Use one-based face numbers in file order. Do not follow material references."""
    vertices, faces = [], {}
    for line in text.splitlines():
        fields = line.partition("#")[0].split()
        if not fields:
            continue
        kind, *args = fields
        if kind == "v":
            require(len(args) == 3, "Expected three OBJ coordinates.")
            vertices.append(tuple(number(float(v)) for v in args))
        elif kind == "f":
            ids = [int(a.split("/")[0]) for a in args]
            require(len(ids) >= 3 and all(0 < i <= len(vertices) for i in ids),
                    "Expected positive OBJ vertex indices.")
            faces[len(faces) + 1] = [vertices[i - 1] for i in ids]
        else:
            require(kind in ("o", "g", "s", "vt", "vn", "usemtl", "mtllib"),
                    f"Unsupported OBJ record {kind}.")
    require(faces, "The model has no faces.")
    return faces


def coords(node, count):
    require(node is not None, "Missing board dimensions or position.")
    return tuple(number(float(node.atom(i))) for i in range(1, count + 1))


def at(node):
    pos = node.find("at")
    x, y = coords(pos, 2)
    return x, y, number(float(pos.atom(3, "0")))


def xyz(model, key, default):
    fields = model.find_all(key)
    if not fields:
        return (default,) * 3
    require(len(fields) == 1 and len(fields[0].find_all("xyz")) == 1, f"Ambiguous model {key}.")
    return coords(fields[0].find("xyz"), 3)


def footprint(board, ref):
    root, = parse_sexpr(board)
    require(root.head == "kicad_pcb", "Expected a KiCad board.")
    parts = [p for p in root.find_all("footprint") if _footprint_reference(p) == ref]
    require(len(parts) == 1, "Expected one footprint for the reference.")
    part = parts[0]
    layer = part.find("layer")
    require(layer and layer.atom(1) in ("F.Cu", "B.Cu"), "Unknown footprint side.")
    return root, part, layer


def placement(root, part, layer):
    side = 1 if layer.atom(1) == "F.Cu" else -1
    general = root.find("general")
    thickness, = coords(general and general.find("thickness"), 1)
    positive(thickness)
    surface = 0 if side == 1 else -thickness
    fx, fy, angle = at(part)

    def xy(x, y):
        dx, dy = kicad_rotate(x, y, angle)
        return fx + dx, fy + dy

    pads = {}
    for pad in part.find_all("pad"):
        pin = pad.atom(1)
        if not pin or pad.atom(2) == "np_thru_hole":
            continue
        require(pin not in pads, f"More than one pad has number {pin}.")
        x, y, rot = at(pad)
        center = xy(x, y)
        drill = pad.find("drill")
        if pad.atom(2) == "thru_hole":
            diameter, = coords(drill, 1)
            require(not drill.atom(2), "Use a round drill.")
            pads[pin] = dict(center=center, diameter=positive(diameter))
        else:
            layers = pad.find("layers")
            shape = pad.atom(3)
            require(pad.atom(2) == "smd" and shape in ("rect", "roundrect", "circle", "oval") and not drill
                    and layers and layer.atom(1) in [item.value for item in layers.items]
                    and not pad.find("padstack") and not pad.find("chamfer"),
                    "Use a standard SMD pad on the component side without a chamfer.")
            w, h = coords(pad.find("size"), 2)
            ratio = 0 if shape == "rect" else .5
            if shape == "roundrect":
                ratio, = coords(pad.find("roundrect_rratio"), 1)
                require(0 <= ratio <= .5, "Invalid corner radius.")
            require(shape != "circle" or w == h, "Invalid circular pad.")
            pads[pin] = dict(center=center, size=(positive(w), positive(h)), angle=rot, radius=ratio*min(w, h))
    require(pads, "No numbered pads.")
    return xy, pads, side, surface, thickness


def model_transform(part, xy, side, surface, unit):
    models = part.find_all("model")
    require(len(models) == 1 and not models[0].find("at"), "Expected one model with modern KiCad transforms.")
    model = models[0]
    scale = xyz(model, "scale", 1)
    require(all(v != 0 for v in scale), "Zero model scale.")
    rx, ry, rz = xyz(model, "rotate", 0)
    dx, dy, dz = xyz(model, "offset", 0)

    def transform(vertex):
        # KiCad applies negative X, Y, Z rotations in the right-handed model frame.
        x, y, z = (v * s * unit for v, s in zip(vertex, scale))
        y, z = kicad_rotate(y, z, rx)
        z, x = kicad_rotate(z, x, ry)
        x, y = kicad_rotate(x, y, rz)
        # Back-side pads already contain the flip. Only the model needs it here.
        return (*xy(x + dx, -side * (y + dy)), surface + side * (z + dz))

    return transform, any(s < 0 for s in scale)


def cross(a, b, p):
    return (b[0] - a[0]) * (p[1] - a[1]) - (b[1] - a[1]) * (p[0] - a[0])


def area_center(points):
    """Signed projected area and area centroid. Work relative to the first vertex."""
    origin = points[0]
    triangles = [(a, b, cross(origin, a, b)) for a, b in zip(points[1:], points[2:])]
    twice = math.fsum(t for _, _, t in triangles)
    if abs(twice) <= EPS:
        return 0, tuple(sum(axis) / len(points) for axis in zip(*points))[:2]
    center = tuple(origin[i] + math.fsum((a[i] + b[i] - 2*origin[i]) * t
                                       for a, b, t in triangles) / (3*twice) for i in (0, 1))
    return twice / 2, center


def simple_outline(points):
    """Reject repeated vertices, backtracking and crossings in the XY projection."""
    xy = [p[:2] for p in points]
    if len(set(xy)) != len(xy):
        return False
    edges = list(zip(xy, xy[1:] + xy[:1]))
    for i, (a, b) in enumerate(edges):
        prev = xy[i-1]
        if abs(cross(prev, a, b)) <= EPS and sum((u-v)*(w-v) for u, v, w in zip(prev, a, b)) > 0:
            return False
        for c, d in edges[i+2:]:
            if d == a or any(max(a[k], b[k]) < min(c[k], d[k]) or max(c[k], d[k]) < min(a[k], b[k])
                             for k in (0, 1)):
                continue
            if cross(a, b, c)*cross(a, b, d) <= 0 and cross(c, d, a)*cross(c, d, b) <= 0:
                return False
    return True


def area_vector(points):
    """Sum signed triangles before taking the length, including for concave faces."""
    origin = points[0]
    local = [tuple(v-u for u, v in zip(origin, p)) for p in points]
    return [math.fsum(a[i]*b[j] - a[j]*b[i] for a, b in zip(local, local[1:])) / 2
            for i, j in ((1, 2), (2, 0), (0, 1))]


def face_area(points):
    """Length of the area vector of a simple planar face in board coordinates."""
    vector = area_vector(points)
    area = math.hypot(*vector)
    if abs(vector[2]) <= EPS or not simple_outline(points):
        return None
    if any(abs(math.fsum((v-u)*n for u, v, n in zip(points[0], p, vector))) > EPS*area for p in points):
        return None
    return area


def clip(poly, axis, sign, edge):
    """Keep the half-plane sign * coordinate <= edge."""
    clipped = []
    for a, b in zip(poly[-1:] + poly, poly):
        da, db = (edge - sign*p[axis] for p in (a, b))
        if (da < 0) != (db < 0):
            clipped.append(tuple(u + (v-u)*da/(da-db) for u, v in zip(a, b)))
        if db >= 0:
            clipped.append(b)
    return clipped


def disk_area(poly, radius):
    """Split each directed edge at the circle. Sum triangles inside and sectors outside."""
    total = 0
    for a, b in zip(poly[-1:] + poly, poly):
        dx, dy = b[0]-a[0], b[1]-a[1]
        length = dx*dx + dy*dy
        if not length:
            continue
        dot = a[0]*dx + a[1]*dy
        disc = length*radius**2 - (a[0]*dy - a[1]*dx)**2
        cuts = [a]
        if disc > 0:
            for root in (-math.sqrt(disc), math.sqrt(disc)):
                t = (root-dot)/length
                if 0 < t < 1:
                    cuts.append((a[0]+t*dx, a[1]+t*dy))
        cuts.append(b)
        for u, v in zip(cuts, cuts[1:]):
            det = u[0]*v[1] - u[1]*v[0]
            if math.hypot(u[0]+v[0], u[1]+v[1]) < 2*radius:
                total += det
            else:
                total += radius**2 * math.atan2(det, u[0]*v[0] + u[1]*v[1])
    return abs(total)/2


def overlap(points, pad):
    """Clip to the rectangle, then remove the area outside each rounded corner."""
    x, y = pad["center"]
    poly = [kicad_rotate(px - x, py - y, -pad["angle"]) for px, py, _ in points]
    for axis, width in enumerate(pad["size"]):
        for sign in (-1, 1):
            poly = clip(poly, axis, sign, width/2)
    if not poly:
        return 0
    area = abs(area_center(poly)[0])
    r = pad["radius"]
    if r:
        dx, dy = (width/2-r for width in pad["size"])
        for i in (-1, 1):
            for j in (-1, 1):
                corner = clip(clip(poly, 0, -i, -dx), 1, -j, -dy)
                if corner:
                    local = [(a-i*dx, b-j*dy) for a, b in corner]
                    area -= abs(area_center(local)[0]) - disk_area(local, r)
    return max(0, area)


def check_terminal(row, pad, terminal, face, side, surface, thickness, tol):
    row["face"] = terminal["face"]
    points = face(row["face"])
    errors = row["errors"]
    if not points:
        errors.append("missing face")
        return
    row["points"] = points
    row["z_mm"] = [min(p[2] for p in points), max(p[2] for p in points)]
    projected, center = area_center(points)
    row["center"] = center
    row["area_mm2"] = face_area(points)
    row["projected_area_mm2"] = abs(projected)
    row["offset_mm"] = math.dist(center, pad["center"])
    expected = positive(terminal["area_mm2"])
    row["expected_mm2"] = expected
    hole = "diameter" in pad
    # Outward winding at the solder face points into the board. A pin entry
    # face points out of the board and its opposite end points into the board.
    if projected * side * (-1 if hole else 1) <= EPS:
        errors.append("mirror or wrong face orientation")
    if row["area_mm2"] is None:
        errors.append("invalid terminal face")
    elif abs(row["area_mm2"] - expected) > tol["area_mm2"] + EPS:
        errors.append("terminal area")
    if not hole:
        if row["offset_mm"] > tol["position_mm"] + EPS:
            errors.append("contact center")
        if row["area_mm2"] is not None:
            contact = overlap(points, pad)
            row["overlap_mm2"] = contact
            # Compare like areas. Project the nominal face at the measured tilt.
            nominal = expected * abs(projected) / row["area_mm2"]
            if contact <= EPS or max(nominal, abs(projected)) - contact > tol["area_mm2"] + EPS:
                errors.append("contact overlap")
        if max(abs(z - surface) for _, _, z in points) > tol["seat_mm"] + EPS:
            errors.append("contact height")
        return

    row["tip_face"] = terminal["tip"]
    tip = face(row["tip_face"])
    if not tip:
        errors.append("missing pin tip")
        return
    row["tip"] = tip
    row["tip_z_mm"] = [min(p[2] for p in tip), max(p[2] for p in tip)]
    tip_projected, end = area_center(tip)
    row["tip_center"] = end
    row["tip_area_mm2"] = face_area(tip)
    row["tip_projected_area_mm2"] = abs(tip_projected)
    if tip_projected * side <= EPS:
        errors.append("pin tip orientation")
    if row["tip_area_mm2"] is None:
        errors.append("invalid pin tip")
    elif abs(row["tip_area_mm2"] - expected) > tol["area_mm2"] + EPS:
        errors.append("pin tip area")
    if (min(side*(z - surface) for _, _, z in points) < -tol["seat_mm"] - EPS
            or max(side*(z - surface) for _, _, z in tip) > -thickness + tol["seat_mm"] + EPS):
        errors.append("pin depth")
    if max(row["offset_mm"], math.dist(end, pad["center"])) > tol["axis_mm"] + EPS:
        errors.append("drill axis")
    if max(math.dist(p[:2], pad["center"]) for p in points + tip) > pad["diameter"]/2 + EPS:
        errors.append("pin outside drill")


def audit(board, ref, obj, spec):
    root, part, layer = footprint(board, ref)
    report = dict(reference=ref, side="front" if layer.atom(1) == "F.Cu" else "back",
                  status="unknown", checks=[])
    if spec is None or spec.get("terminals") in (None, {}):
        report["reason"] = "No terminal map."
        return report
    xy, pads, side, surface, thickness = placement(root, part, layer)
    report.update(surface_mm=surface, thickness_mm=thickness)
    terminals = spec["terminals"]
    require(isinstance(terminals, dict), "Expected a terminal map.")
    require("1" in pads or "1" in terminals, "Identify pad 1.")
    require(spec["units"] in ("mm", "in"), "Specify OBJ units in mm or in.")
    transform, mirror = model_transform(part, xy, side, surface, 1 if spec["units"] == "mm" else 25.4)
    faces = read_obj(obj)
    used = set()

    def face(index):
        require(type(index) is int and index > 0 and index not in used,
                "Use a different positive face number for each selection.")
        used.add(index)
        return [transform(v) for v in faces.get(index, [])]

    limits = spec["tolerances"]
    required = {"position_mm", "seat_mm", "axis_mm", "height_mm", "area_mm2"}
    require(isinstance(limits, dict) and set(limits) == required,
            "Specify all five tolerances.")
    tol = {}
    for name, limit in limits.items():
        source = limit["source"]
        require(isinstance(source, str) and source.strip() and number(limit["value"]) >= 0,
                f"Specify a source and a nonnegative value for {name}.")
        tol[name] = limit["value"]
    report["tolerances"] = limits
    pin_one = spec["pin_one"]
    require(type(pin_one) is int and pin_one > 0, "Specify the face for pin one.")
    report["pin_one"] = pin_one
    for pin in sorted(pads.keys() | terminals.keys()):
        row = dict(pad=pin, target=pads.get(pin), errors=[])
        report["checks"].append(row)
        if pin not in terminals:
            row["errors"].append("missing terminal")
        elif pin not in pads:
            row["face"] = terminals[pin]["face"]
            row["points"] = face(row["face"])
            row["errors"].append("missing pad")
        else:
            check_terminal(row, pads[pin], terminals[pin], face, side, surface, thickness, tol)
        wrong_face = (pin == "1") != (row.get("face") == pin_one)
        if wrong_face or (pin == "1" and row.get("offset_mm", math.inf) > tol["position_mm"] + EPS):
            row["errors"].append("pin one")
        if mirror:
            row["errors"].append("negative scale (mirror)")

    top = face(spec["body_top"])
    expected = positive(spec["height_mm"])
    body = dict(face=spec["body_top"], points=top, expected_z=surface + side * expected, errors=[])
    report["checks"].append(body)
    if top:
        height = max(side * (z - surface) for _, _, z in top)
        body["height_mm"] = height
        if face_area(top) is None:
            body["errors"].append("invalid body face")
        elif area_center(top)[0] * side >= -EPS:
            body["errors"].append("wrong body face orientation")
        if abs(height - expected) > tol["height_mm"] + EPS:
            body["errors"].append("body height")
    else:
        body["errors"].append("missing body face")
    report["status"] = "mismatch" if any(r["errors"] for r in report["checks"]) else "match"
    return report


def section(row, report, axis):
    """Project the measured face and its target at the same scale in each view."""
    pad = row.get("target")
    points, tip = row.get("points", []), row.get("tip", [])
    surface = report["surface_mm"]
    side_view = axis is not None
    depth = -report["thickness_mm"] if report["side"] == "front" else 0
    target = []
    if pad:
        x, y = pad["center"]
        if "diameter" in pad:
            radius = pad["diameter"]/2
            target = [(x + radius*math.cos(i*math.pi/48), y + radius*math.sin(i*math.pi/48), surface)
                      for i in range(96)]
        else:
            w, h = pad["size"]
            r = pad["radius"]
            for k, (i, j) in enumerate(((1, 1), (-1, 1), (-1, -1), (1, -1))):
                for step in range(25 if r else 1):
                    angle = (24*k+step)*math.pi/48
                    dx, dy = kicad_rotate(i*(w/2-r) + r*math.cos(angle),
                                          j*(h/2-r) + r*math.sin(angle), pad["angle"])
                    target.append((x + dx, y + dy, surface))
    elif "expected_z" in row:
        target = [(x, y, row["expected_z"]) for x, y, _ in points]

    def project(vertices):
        if side_view:
            return [(v[axis], -v[2]) for v in vertices]
        return [(x, y) for x, y, _ in vertices]

    shapes = [("pad", project(target)), ("face", project(points)), ("face", project(tip))]
    if side_view and pad and "diameter" in pad:
        mid = pad["center"][axis]
        shapes[0] = ("pad", [(mid-radius, -surface), (mid+radius, -surface),
                             (mid+radius, -depth), (mid-radius, -depth)])
        if tip:
            shapes.append(("axis", [(row["center"][axis], -sum(row["z_mm"])/2),
                                    (row["tip_center"][axis], -sum(row["tip_z_mm"])/2)]))
    cloud = [p for _, poly in shapes for p in poly]
    if not cloud:
        return '<svg viewBox="0 0 360 200"><text x="20" y="100">No face geometry.</text></svg>'
    xs, ys = zip(*cloud)
    left, right, low, high = min(xs), max(xs), min(ys), max(ys)
    scale = min(320/max(right-left, .01), 160/max(high-low, .01))
    if side_view and pad:
        shapes.append(("surface", [(left-.05, -surface), (right+.05, -surface)]))
    svg = ['<svg viewBox="0 0 360 200" role="img">']
    for kind, poly in reversed(shapes):
        if poly:
            coords = " ".join(f"{180+(x-(left+right)/2)*scale:.3f},{100+(y-(low+high)/2)*scale:.3f}"
                              for x, y in poly)
            svg.append(f'<polygon class="{kind}" points="{coords}"/>')
    svg.append("</svg>")
    return "".join(svg)


def sections(report):
    result = ["""<!doctype html><meta charset="utf-8"><title>Model check</title>
<style>body{font:16px system-ui;color:#172937;max-width:900px;margin:auto;padding:1em}
figure{display:inline-block;width:48%;margin:0}svg{background:#f4f7fa;width:98%}
polygon{stroke-width:2;fill-opacity:.16}.face,.axis{stroke:#ba4218;fill:#ba4218}
.pad{stroke:#006a85;fill:#006a85;stroke-dasharray:6 3}.surface{stroke:#8598a3;stroke-width:1}
article{border-top:1px solid #ccd5dc;margin-top:1em}pre{white-space:pre-wrap}</style>""",
              f'<h1>{escape(report["reference"])} · {report["side"]} · {report["status"]}</h1>',
              escape(report.get("reason", ""))]
    for row in report["checks"]:
        if not row["errors"]:
            continue
        label = "Pad " + row["pad"] if "pad" in row else "Body"
        result.append(f'<article><h2>{escape(label)} · {escape(", ".join(row["errors"]))}</h2>')
        result.append("<p>Dashed blue = target. Orange = model. Dimensions in mm and mm².</p>")
        axis = 0
        if row.get("target") and "center" in row:
            center = row["target"]["center"]
            ends = [row["center"], row.get("tip_center", row["center"])]
            delta = [max(abs(p[i]-center[i]) for p in ends) for i in (0, 1)]
            if max(delta) <= EPS:
                # A centered face can still tilt. Show its greatest change in Z.
                faces = [row["points"]] + ([row["tip"]] if "tip" in row else [])
                face = max(faces, key=lambda pts: max(p[2] for p in pts) - min(p[2] for p in pts))
                nx, ny, _ = area_vector(face)
                delta = [abs(nx), abs(ny)]
            axis = int(delta[1] > delta[0])
        for view, title in ((None, "Top · X / Y"), (axis, f"Side · {'XY'[axis]} / Z")):
            result.append(f"<figure><figcaption>{title}</figcaption>{section(row, report, view)}</figure>")
        data = {k: v for k, v in row.items() if k not in ("errors", "points", "tip")}
        result.append("<pre>" + escape(json.dumps(data, indent=2)) + "</pre></article>")
    return "\n".join(result)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("board", type=Path)
    parser.add_argument("reference")
    parser.add_argument("model", type=Path, help="Local OBJ mesh")
    parser.add_argument("--map", type=Path, help="JSON face map and tolerances")
    parser.add_argument("--sections", type=Path, required=True, help="New HTML file")
    args = parser.parse_args(argv)
    try:
        spec = json.loads(args.map.read_text(encoding="utf-8"), object_pairs_hook=unique) if args.map else None
        require(spec is None or isinstance(spec, dict), "Expected a JSON object.")
        obj = args.model.read_text(encoding="utf-8") if spec and spec.get("terminals") else ""
        result = audit(args.board.read_text(encoding="utf-8"), args.reference, obj, spec)
        output = json.dumps(result, allow_nan=False, indent=2)
        html = sections(result)
        with args.sections.open("x", encoding="utf-8") as file:
            file.write(html)
        print(output)
        return 0 if result["status"] == "match" else 1
    except (OSError, ValueError, TypeError, KeyError, OverflowError) as error:
        print(f"Model check failed. {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
