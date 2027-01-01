#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline Gmsh and Palace adapter for kr.em3d.cutout v1. See docs/ARCHITECTURE.md."""
import argparse
import cmath
import csv
import hashlib
import itertools
import json
import math
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time

LICENSES = {"gmsh": "GPL-2.0-or-later", "palace": "Apache-2.0"}
MODES = ("Driven", "Electrostatic", "Magnetostatic")
MM = 1_000_000  # nanometers
AIR = 1
OUTER = 1


def require(condition, message):
    if not condition:
        raise ValueError(message)


def number(value):
    require(type(value) in (float, int) and math.isfinite(value), "Expected a finite number")
    return value


def mm(value):
    require(type(value) is int, "Expected integer nanometers")
    return value / MM


def write_json(path, obj):
    path.write_bytes((json.dumps(obj, indent=2, allow_nan=False, sort_keys=True) + "\n").encode())


def rounded(center, w, h, r, angle):
    """Use the same circle chords on both meshes."""
    require(w > 0 and h > 0 and 0 <= r <= min(w, h) / 2, "Invalid pad or track size")
    points = []
    for i, (sx, sy) in enumerate(((1, 1), (-1, 1), (-1, -1), (1, -1))):
        for j in range(9 if r else 1):
            v = complex(sx * (w / 2 - r), sy * (h / 2 - r)) + cmath.rect(r, (8*i + j)*math.pi/16)
            p = center + v * cmath.rect(1, angle)
            if not points or abs(p - points[-1]) > 1e-10:
                points.append(p)
    if abs(points[-1] - points[0]) < 1e-10:
        points.pop()
    return points


def xy(pair):
    x, y = pair
    return complex(mm(x), mm(y))


def rings(points):
    """Split the doubled bridge that KiCad uses to connect a fill to a hole."""
    path = []
    for p in points + points[:1]:
        if p in path:
            k = path.index(p)
            if len(path) - k >= 3:
                yield path[k:]
            del path[k + 1:]
        else:
            path.append(p)


def inside(loop, p):
    odd = False
    for a, b in zip(loop, loop[1:] + loop[:1]):
        if (a.imag > p.imag) != (b.imag > p.imag):
            if p.real < a.real + (p.imag - a.imag)*(b.real - a.real)/(b.imag - a.imag):
                odd = not odd
    return odd


class Model:
    """Preserve the KiCad x and y axes. Depth increases from the top of the board."""

    def __init__(self, data):
        require((data["schema"], data["schema_version"], data["units"], data["y_axis"]) ==
                ("kr.em3d.cutout", 1, "nm", "down"), "Expected kr.em3d.cutout v1")
        self.request = data["request"]
        self.clip = x, y, X, Y = tuple(map(mm, data["clip_nm"]))
        self.air = mm(self.request["boundary_padding_nm"])
        require(x < X and y < Y and self.air > 0, "Invalid clip or missing air padding")
        self.layers, self.plies, self.solids, self.pads = {}, [], [], []
        z = 0
        for ply in data["stackup"]:
            if "copper" in ply:
                require(ply["copper"] not in self.layers, "Duplicate copper layer")
                end = z + mm(ply["thickness_nm"])
                self.layers[ply["copper"]] = (z, end)
            else:
                end = z + mm(ply["height_nm"])
                require(number(ply["dk"]) >= 1 and number(ply["df"]) >= 0, "Invalid dielectric")
                self.plies.append((z, end, ply))
            require(end > z, "Invalid layer thickness")
            z = end
        self.depth = z
        require(len(self.layers) >= 2 and self.plies, "Incomplete stackup")
        seen = set()
        for idx in data["included"]:
            require(type(idx) is int and 0 <= idx < len(data["geometry"]), "Invalid geometry index")
            require(idx not in seen, "Duplicate geometry index")
            seen.add(idx)
            self.shape(data["geometry"][idx])
        self.nets = sorted({net for net, *_ in self.solids if net is not None})
        self.extra_materials = []
        self.layered = data.get("mesh")
        require(("layered" in self.request) == (self.layered is not None), "Incomplete layered cutout")
        if self.layered is not None:
            names = self.request["layered"]["nets"]
            require(len(set(names)) == len(names) and set(self.nets) <= set(names)
                    and all(isinstance(n, str) and n.strip() for n in names), "Invalid layered nets")
            self.nets = names
            self.extra_materials = self.request["layered"]["materials"]
            for ply in self.extra_materials:
                require(number(ply["dk"]) >= 1 and number(ply["df"]) >= 0, "Invalid component dielectric")
            x0, y0, x1, y1 = data["clip_nm"]
            d = self.request["boundary_padding_nm"]
            depth = sum(p.get("height_nm", p.get("thickness_nm")) for p in data["stackup"])
            self.box_nm = [(x0-d, x1+d), (y0-d, y1+d), (-d, depth+d)]
        self.ports = [self.port(p, i) for i, p in enumerate(self.request["ports"], 1)]
        names = {p["name"] for p in self.ports}
        require(names and len(names) == len(self.ports) and all(n.strip() for n in names),
                "Missing or duplicate port name")

    def shape(self, g):
        kind, net = g["kind"], g["net"]
        require(isinstance(net, str), "Invalid net")
        if kind == "zone":
            require(g["fills"], "Missing zone fill")
            for fill in g["fills"]:
                loops = list(rings(list(map(xy, fill["points"]))))
                require(loops, "Invalid zone fill")
                # The fill already excludes the outline cutouts and the copper clearances.
                self.solids.append((net, *self.layers[fill["layer"]], loops))
            return
        if kind == "segment":
            a, b = xy(g["start"]), xy(g["end"])
            w = mm(g["width_nm"])
            poly = rounded((a+b)/2, abs(b-a)+w, w, w/2, cmath.phase(b-a))
            self.solids.append((net, *self.layers[g["layer"]], [poly]))
            return
        require(kind in ("via", "pad"), f"Unsupported geometry {kind}")
        at = xy(g["at"])
        via = kind == "via"
        span = [self.layers[layer] for layer in g["layers"]]
        if via:
            center, angle = at, 0
            w = h = mm(g["diameter_nm"])
            dw = dh = mm(g["drill_nm"])
            require(w > dw > 0 and len(set(span)) >= 2, "Invalid via diameter, drill or layer span")
            r = w / 2
        else:
            angle = -math.radians(number(g["rotation_deg"]))
            dw, dh = map(mm, g["drill"])
            if g["type"] == "np_thru_hole":
                self.solids.append((None, 0, self.depth, [rounded(at, dw, dh, min(dw, dh)/2, angle)]))
                return
            center = at + xy(g["offset"]) * cmath.rect(1, angle)
            w, h = map(mm, g["size"])
            require(g["shape"] in ("circle", "oval", "rect", "roundrect"), "Unsupported pad")
            r = 0 if g["shape"] == "rect" else min(w, h)/2
            if g["shape"] == "roundrect":
                r = min(w, h) * number(g["corner_ratio"])
            self.pads.append((g, center, w, h, angle))
        for a, b in span:
            self.solids.append((net, a, b, [rounded(center, w, h, r, angle)]))
        if dw or dh:
            a, b = (min(span)[0], max(span)[1]) if via else (0, self.depth)
            if via or g["type"] == "thru_hole":
                t = mm(self.request["plating_nm"])
                require(t > 0, "Invalid plating")
                barrel = rounded(at, dw+2*t, dh+2*t, min(dw, dh)/2+t, angle)
                self.solids.append((net, a, b, [barrel]))
            self.solids.append((None, a, b, [rounded(at, dw, dh, min(dw, dh)/2, angle)]))

    def port(self, p, index):
        ends = []
        for term in (p["signal"], p["return"]):
            matches = [(c, w, h, angle, g) for g, c, w, h, angle in self.pads
                       if g["pad"] == term["pad"] and term["layer"] in g["layers"] and g["net"] == term["net"]]
            require(len(matches) == 1, "Missing or ambiguous terminal pad")
            c, w, h, angle, g = matches[0]
            require(not any(g["drill"]) and angle % (math.pi/2) == 0,
                    "Port requires an axis-aligned surface pad without a drill")
            if angle % math.pi:
                w, h = h, w
            a, b = self.layers[term["layer"]]
            ends.append(((c.real, c.imag, (a+b)/2), (w, h, b-a)))
        (u, du), (v, dv) = ends
        axes = [i for i in range(3) if abs(u[i]-v[i]) > 1e-10]
        require(len(axes) == 1 and p["signal"]["net"] != p["return"]["net"], "Invalid port axis or return")
        axis = axes[0]
        width = 1 if axis == 2 else 2
        sign = 1 if u[axis] < v[axis] else -1
        lo, hi = list(u), list(u)
        lo[axis], hi[axis] = sorted((u[axis] + sign*du[axis]/2, v[axis] - sign*dv[axis]/2))
        require(abs(u[axis]-v[axis]) > (du[axis]+dv[axis])/2, "Port pads overlap")
        lo[width] -= min(du[width], dv[width])/2
        hi[width] += min(du[width], dv[width])/2
        x, y, X, Y = self.clip
        require(x <= lo[0] <= hi[0] <= X and y <= lo[1] <= hi[1] <= Y, "Port outside clip")
        return dict(p, index=index, attribute=1+len(self.nets)+index, lo_mm=lo, hi_mm=hi,
                    direction=("+" if sign > 0 else "-") + "XYZ"[axis])

    def material(self, x, y, z):
        require(self.layered is None, "Use the layered material tags")
        x0, y0, x1, y1 = self.clip
        if not (x0 < x < x1 and y0 < y < y1):
            return AIR
        nets = {net for net, a, b, loops in self.solids if a < z < b
                and sum(inside(loop, complex(x, y)) for loop in loops) % 2}
        if None in nets:
            return AIR
        require(len(nets) <= 1, "Copper short in mesh")
        if nets:
            return -(2 + self.nets.index(nets.pop()))  # Remove PEC volumes after meshing.
        for i, (a, b, _) in enumerate(self.plies, 2):
            if a < z < b:
                return i
        return AIR

    def geo(self, size, edge_mesh=None):
        """Fragment all solids and port sheets together. Tag the conformal cells in mesh()."""
        require(self.layered is None, "Use the layered mesh")
        x, y, X, Y = self.clip
        d = self.air
        lines = ['SetFactory("OpenCASCADE");', 'Mesh.MshFileVersion = 2.2;', 'Mesh.Binary = 0;',
                 'Mesh.SaveAll = 1;', 'Mesh.ElementOrder = 1;', f'Mesh.MeshSizeMax = {size};',
                 f'Box(1) = {{{x-d},{y-d},{-d},{X-x+2*d},{Y-y+2*d},{self.depth+2*d}}};']
        emit = lines.append

        def surface(points):
            emit("pts() = {};")
            for xx, yy, zz in points:
                emit(f"p = newp; Point(p) = {{{xx},{yy},{zz}}}; pts() += {{p}};")
            emit("edges() = {};")
            for k in range(len(points)):
                emit(f"l = newl; Line(l) = {{pts({k}),pts({(k+1)%len(points)})}}; edges() += {{l}};")
            emit("c = newll; Curve Loop(c) = {edges()}; s = news; Plane Surface(s) = {c};")

        emit("vols() = {}; sheets() = {};")
        for a, b, _ in self.plies:
            emit(f"v = newv; Box(v) = {{{x},{y},{a},{X-x},{Y-y},{b-a}}}; vols() += {{v}};")
        for _, a, b, loops in self.solids:
            for loop in loops:
                surface([(p.real, p.imag, a) for p in loop])
                emit(f"e() = Extrude {{0,0,{b-a}}} {{ Surface{{s}}; }};")
                emit(f"v = newv; Box(v) = {{{x},{y},{a},{X-x},{Y-y},{b-a}}};")
                emit("cut() = BooleanIntersection{ Volume{e(1)}; Delete; }{ Volume{v}; Delete; };")
                emit("vols() += {cut()};")
        for port in self.ports:
            a, b = port["lo_mm"], port["hi_mm"]
            i = next(i for i in range(3) if a[i] != b[i])
            u, v = a.copy(), b.copy()
            u[i], v[i] = b[i], a[i]
            surface([a, u, b, v])
            emit("sheets() += {s};")
        emit("BooleanFragments{ Volume{1}; Delete; }{ Volume{vols()}; Surface{sheets()}; Delete; }")
        if edge_mesh:
            # Keep a common edge target while refining the surrounding volume.
            edge, reach = edge_mesh
            gap = mm(self.request.get("plating_nm") or 0)
            require(0 < edge <= size and 0 <= gap < reach, "Invalid edge mesh size or range")
            emit("Mesh.MeshSizeExtendFromBoundary = 0;")
            emit(f"edges() = Curve In BoundingBox {{{x-.001},{y-.001},-0.001,"
                 f"{X+.001},{Y+.001},{self.depth+.001}}};")
            emit("Field[1] = Distance; Field[1].CurvesList = {edges()}; Field[1].Sampling = 100;")
            emit("Field[2] = Threshold; Field[2].InField = 1;")
            emit(f"Field[2].SizeMin = {edge}; Field[2].SizeMax = {size};")
            emit(f"Field[2].DistMin = {gap}; Field[2].DistMax = {reach}; Background Field = 2;")
        return "\n".join(lines) + "\n"


def determinant(nodes, ids):
    a, b, c, d = (nodes[i] for i in ids)
    u, v, w = ([x-y for x, y in zip(pt, a)] for pt in (b, c, d))
    return sum(u[i]*(v[i-2]*w[i-1] - w[i-2]*v[i-1]) for i in range(3))


def layered_cells(model, max_elements, memory_mib, fine):
    """Check all interface pairs on the nm grid before removal of the PEC cells."""
    mesh = model.layered
    require((mesh["schema"], mesh["schema_version"], mesh["units"], mesh["y_axis"]) ==
            ("kr.em3d.mesh", 1, "nm", "down"), "Invalid layered mesh schema")
    rows = mesh["tetrahedra"]
    total = len(rows) * (8 if fine else 1)
    require(0 < total <= max_elements, "Layered mesh exceeds element cap")
    if memory_mib:
        require(total * 4096 <= memory_mib * 1024**2, "Layered mesh exceeds memory cap")
    # Use the field order of Mesh::json even if a JSON writer sorted the keys.
    fields = ("schema", "schema_version", "units", "y_axis", "nodes", "tetrahedra",
              "boundary", "interfaces", "antipads")
    payload = json.dumps({k: mesh[k] for k in fields}, separators=(",", ":")).encode()
    require(hashlib.sha256(payload).hexdigest() == model.request["layered"]["mesh_sha256"],
            "Layered mesh hash mismatch")
    nodes = [tuple(q) for q in mesh["nodes"]]
    require(len(nodes) == len(set(nodes)), "Duplicate interface node")
    for q in nodes:
        require(len(q) == 3 and all(type(x) is int and lo <= x <= hi
                                    for x, (lo, hi) in zip(q, model.box_nm)), "Invalid layered node")
    faces, metal, parents = {}, {}, {}
    volume = interfaces = 0

    def root(i):
        while parents[i] != i:
            parents[i] = parents[parents[i]]
            i = parents[i]
        return i

    for j, row in enumerate(rows):
        require(len(row) == 6 and all(type(i) is int for i in row), "Invalid layered element")
        *ids, material, net = row
        require(all(0 <= i < len(nodes) for i in ids) and 0 <= net <= len(model.nets)
                and material > 0 and (net or material <= 1+len(model.plies)+len(model.extra_materials)), "Invalid layered binding")
        det = determinant(nodes, ids)
        require(det > 0, "Degenerate or inverted tetrahedron")
        volume += det
        if net:
            parents[j] = j
            for i in ids:
                require(metal.setdefault(i, net) == net, "Conductor short")
        for k in range(4):
            face = ids[k+1:] + ids[:k]
            if k % 2:
                face.reverse()
            key = tuple(sorted(face))
            positive = (face[1]-face[0])*(face[2]-face[1])*(face[0]-face[2]) > 0
            if key not in faces:
                faces[key] = (j, positive)
                continue
            other, sign = faces[key]
            require(other >= 0 and sign != positive, "Non-manifold or folded interface")
            faces[key] = (-1, sign)
            interfaces += rows[other][4] != material
            if net and rows[other][5] == net:
                parents[root(j)] = root(other)
    exterior = set()
    for face, (owner, _) in faces.items():
        if owner >= 0:
            require(any(all(nodes[i][k] == side for i in face)
                        for k, pair in enumerate(model.box_nm) for side in pair), "Unmatched interior face")
            exterior.add(face)
    boundary = mesh["boundary"]
    require(len(exterior) == len(boundary) and exterior == {tuple(sorted(f[:3])) for f in boundary
            if len(f) == 4 and f[3] == OUTER}, "Incomplete layered boundary")
    require(volume == 6 * math.prod(b-a for a, b in model.box_nm), "Incomplete layered volume")
    require(interfaces == mesh["interfaces"], "Material interface count mismatch")
    require(len({root(i) for i in parents}) == len(set(metal.values())) == len(model.nets), "Conductor open")
    return nodes, rows


def layered_mesh(folder, model, max_elements=1000000, memory_mib=None, fine=False):
    points, rows = layered_cells(model, max_elements, memory_mib, fine)
    nodes = {i: tuple(map(mm, q)) for i, q in enumerate(points)}
    cells, faces, midpoints = [], {}, {}

    def midpoint(i, j):
        edge = tuple(sorted((i, j)))
        if edge not in midpoints:
            midpoints[edge] = len(nodes)
            nodes[len(nodes)] = tuple((x+y)/(2*MM) for x, y in zip(points[i], points[j]))
        return midpoints[edge]

    for a, b, c, d, material, net in rows:
        tag = -(net+1) if net else material
        pieces = [(a, b, c, d)]
        if fine:
            # Split the six shared edges once. Use the same four triangles on each face.
            e, f, g, h, i, j = (midpoint(*edge) for edge in itertools.combinations(pieces[0], 2))
            pieces = [(a, e, f, g), (e, b, h, i), (f, h, c, j), (g, i, j, d),
                      (e, f, g, j), (e, g, i, j), (e, i, h, j), (e, h, f, j)]
        for ids in pieces:
            require(determinant(nodes, ids) > 0, "Invalid millimeter Jacobian")
            if tag > 0:
                cells.append((4, tag, ids))
            for face in itertools.combinations(sorted(ids), 3):
                faces.setdefault(face, []).append(tag)
    return write_mesh(folder, model, nodes, cells, faces, len(rows) * (8 if fine else 1))


def mesh(folder, model, max_elements=1000000, memory_mib=None):
    """Convert Gmsh ASCII MSH2 to a Palace mesh with explicit domain and face attributes."""
    raw = folder / "raw.msh"
    if memory_mib:
        require(raw.stat().st_size * 8 <= memory_mib * 1024**2, "Raw mesh exceeds memory cap")
    lines = raw.read_text().splitlines()
    start = lines.index("$Elements") + 1
    # Budget all raw elements, including discarded copper and lower dimensions.
    total = int(lines[start])
    require(total <= max_elements, f"Mesh has {total} elements, cap is {max_elements}")
    if memory_mib:
        # Allow 2 KiB per raw element for Python objects, nodes and face adjacency.
        require(total * 2048 <= memory_mib * 1024**2, "Mesh exceeds memory cap")
    node_start = lines.index("$Nodes") + 1
    nodes = {}
    for line in lines[node_start+1:node_start+1+int(lines[node_start])]:
        i, x, y, z = line.split()
        nodes[int(i)] = tuple(number(float(t)) for t in (x, y, z))
    cells, faces = [], {}
    for line in lines[start+1:start+1+total]:
        _, kind, n, *data = map(int, line.split())
        if kind != 4:
            require(kind in (1, 2, 15), "Expected first-order tetrahedra")
            continue
        ids = tuple(data[n:])
        pts = [nodes[k] for k in ids]
        det = determinant(nodes, ids)
        require(number(det) > 0, "Degenerate or inverted tetrahedron")
        tag = model.material(*(sum(col)/4 for col in zip(*pts)))
        if tag > 0:
            cells.append((4, tag, ids))
        for face in itertools.combinations(sorted(ids), 3):
            faces.setdefault(face, []).append(tag)
    return write_mesh(folder, model, nodes, cells, faces, total)


def write_mesh(folder, model, nodes, cells, faces, total):
    count = len(cells)
    require(count > 0, "Empty mesh")
    x, y, X, Y = model.clip
    d = model.air
    box = [(x-d, X+d), (y-d, Y+d), (-d, model.depth+d)]
    areas = [0.0] * len(model.ports)
    contacts = [set() for _ in model.ports]
    metal = {name: set() for name in model.nets}
    for ids, tags in faces.items():
        require(len(tags) <= 2, "Non-manifold mesh")
        if max(tags) < 0:
            require(min(tags) == max(tags), "Short between conductors")
            continue
        if len(tags) == 1:
            require(any(all(abs(nodes[k][axis]-side) < 1e-8 for k in ids)
                        for axis, pair in enumerate(box) for side in pair), "Open face inside the air box")
            tag = OUTER
        elif min(tags) < 0:
            tag = -min(tags)
            metal[model.nets[tag-2]].update(ids)
        else:
            pts = [nodes[k] for k in ids]
            matches = [i for i, p in enumerate(model.ports) if all(
                lo-1e-9 <= x <= hi+1e-9 for pt in pts
                for lo, x, hi in zip(p["lo_mm"], pt, p["hi_mm"]))]
            if not matches:
                continue
            require(len(matches) == 1, "Port sheets overlap")
            i = matches[0]
            tag = model.ports[i]["attribute"]
            contacts[i].update(ids)
            a, b, c = pts
            areas[i] += math.hypot(*[(b[k]-a[k])*(c[k-1]-a[k-1]) -
                                     (c[k]-a[k])*(b[k-1]-a[k-1]) for k in range(3)]) / 2
        cells.append((2, tag, ids))
    for i, p in enumerate(model.ports):
        area = math.prod(b-a for a, b in zip(p["lo_mm"], p["hi_mm"]) if a != b)
        require(math.isclose(areas[i], area, rel_tol=1e-6), f"Incomplete mesh at port {i+1}")
        touched = {net for net, ids in metal.items() if ids & contacts[i]}
        require(touched == {p["signal"]["net"], p["return"]["net"]}, f"Bad contacts at port {i+1}")
    used = sorted({i for _, _, ids in cells for i in ids})
    remap = {k: i for i, k in enumerate(used, 1)}
    with (folder / "mesh.msh").open("w", newline="\n") as out:
        print("$MeshFormat\n2.2 0 8\n$EndMeshFormat\n$Nodes", len(used), sep="\n", file=out)
        for k in used:
            print(remap[k], *nodes[k], file=out)
        print("$EndNodes\n$Elements", len(cells), sep="\n", file=out)
        for i, (kind, tag, ids) in enumerate(cells, 1):
            print(i, kind, 2, tag, tag, *(remap[k] for k in ids), file=out)
        print("$EndElements", file=out)
    return dict(elements=count, raw_elements=total, invalid_elements=0, nodes=len(used), port_area_mm2=areas)


def slice_grid(model, count):
    """Sample the first dielectric at cell centers, with y varying fastest."""
    x, y, X, Y = model.clip
    a, b, _ = model.plies[0]
    return ({"x": [x+(i+.5)*(X-x)/count for i in range(count)],
             "y": [y+(i+.5)*(Y-y)/count for i in range(count)]}, (a+b)/2)


def export_slice(folder, model, count, hz):
    axes, z = slice_grid(model, count)
    with (folder / "out1/probe-E.csv").open(newline="") as stream:
        header, *rows = csv.reader(stream)
    require("GHz" in header[0] and rows and math.isclose(float(rows[-1][0])*1e9, hz, rel_tol=5e-9),
            "Wrong field frequency")
    names = [f"{part}{{E_{axis}[{i}]}} (V/m)" for i in range(1, count**2+1)
             for axis in "xyz" for part in ("Re", "Im")]
    require(names == [col.strip() for col in header[1:]] and len(rows[-1]) == len(header),
            "Invalid Palace electric field probes")
    values = list(map(float, rows[-1][1:]))
    write_json(folder / "out1/E.field.json",
               dict(field="|E|", units="V/m", hz=hz, drive=1, axes_mm=axes, z_mm=z,
                    values=[math.hypot(*values[k:k+6]) for k in range(0, len(values), 6)]))


def config(model, mode, hz, ohm, drive, order=1, short_last=False, grid=0):
    materials = [{"Attributes": [AIR], "Permittivity": 1.0, "Permeability": 1.0}]
    for i, ply in enumerate([p for _, _, p in model.plies] + model.extra_materials, 2):
        materials.append(dict(Attributes=[i], Permittivity=ply["dk"], Permeability=1.0,
                              LossTan=ply["df"]))
    metal = list(range(2, 2+len(model.nets)))
    ports = [dict(Index=p["index"], Attributes=[p["attribute"]], Direction=p["direction"])
             for p in model.ports]
    solver = {"Order": order}
    domains = {"Materials": materials}
    if grid and drive == 1:
        axes, z = slice_grid(model, grid)
        probes = []
        for x, y in itertools.product(*axes.values()):
            require(model.material(x, y, z) > 0, "Field probe in copper")
            probes.append(dict(Index=len(probes)+1, Center=[x, y, z]))
        domains["Postprocessing"] = {"Probe": probes}
    if mode == "Driven":
        boundary = {"PEC": {"Attributes": metal}, "Absorbing": {"Attributes": [OUTER], "Order": 1},
                    "LumpedPort": [dict(p, R=ohm, Excitation=p["Index"] == drive) for p in ports]}
        solver[mode] = dict(MinFreq=hz[0]/1e9, MaxFreq=hz[-1]/1e9, FreqStep=(hz[1]-hz[0])/1e9, SaveStep=1)
    elif mode == "Electrostatic":
        signals = [p["signal"]["net"] for p in model.ports]
        require(len(set(signals)) == len(signals) and all(p["return"]["net"] not in signals for p in model.ports),
                "Electrostatic terminals need distinct signal nets and a common ground")
        boundary = {"Ground": {"Attributes": [OUTER] + [i for i, n in enumerate(model.nets, 2) if n not in signals]},
                    "Terminal": [dict(Index=i, Attributes=[2 + model.nets.index(net)])
                                 for i, net in enumerate(signals, 1)]}
        solver[mode] = {"Save": len(ports)}
    else:
        if short_last:
            # The PEC sheet closes the current loop at the far end of a through line.
            metal.extend(ports.pop()["Attributes"])
        boundary = {"PEC": {"Attributes": [OUTER] + metal}, "SurfaceCurrent": ports}
        solver[mode] = {"Save": len(ports)}
    return {"Problem": {"Type": mode, "Output": f"out{drive}"},
            "Model": {"Mesh": "mesh.msh", "L0": 0.001},
            "Domains": domains, "Boundaries": boundary, "Solver": solver}


def order(n):
    # Touchstone v1 uses column order for two ports only.
    return [(j, i) if n == 2 else (i, j) for i in range(n) for j in range(n)]


def touchstone(path, n, ohm):
    tokens, option = [], None
    for line in path.read_text().splitlines():
        line = line.partition("!")[0].strip()
        if line.startswith("#"):
            require(option is None and not tokens, "Unexpected Touchstone option line")
            unit, s, option, r, ref = line[1:].upper().split()
            scale = {"HZ": 1, "KHZ": 1e3, "MHZ": 1e6, "GHZ": 1e9}[unit]
            require(s == "S" and r == "R" and float(ref) == ohm and option in ("RI", "DB", "MA"),
                    "Wrong Touchstone format or port reference")
        else:
            tokens.extend(map(float, line.split()))
    width = 1 + 2*n*n
    require(option and tokens and len(tokens) % width == 0, "Incomplete Touchstone file")
    samples = []
    for k in range(0, len(tokens), width):
        matrix = [[None]*n for _ in range(n)]
        for m, (i, j) in enumerate(order(n)):
            a, b = tokens[k+2*m+1:k+2*m+3]
            matrix[i][j] = complex(a, b) if option == "RI" else cmath.rect(
                10**(a/20) if option == "DB" else a, math.radians(b))
        samples.append((tokens[k]*scale, matrix))
    return samples


def write_touchstone(path, samples, ohm):
    lines = [f"# Hz S RI R {ohm:.17g}"]
    for f, s in samples:
        row = [f"{f:.17g}"]
        for k, (i, j) in enumerate(order(len(s))):
            if k and len(s) > 2 and (k % len(s)) % 4 == 0:
                lines.append(" ".join(row))
                row = []
            row.extend((f"{s[i][j].real:.17g}", f"{s[i][j].imag:.17g}"))
        lines.append(" ".join(row))
    path.write_bytes(("\n".join(lines)+"\n").encode())


def driven(folder, n, ohm, hz):
    # A complete Touchstone file already contains all source columns.
    files = list(folder.glob(f"out1/*.s{n}p"))
    if files:
        require(len(files) == 1, "Ambiguous Touchstone output")
        samples = touchstone(files[0], n, ohm)
    else:
        samples = [(f, [[None]*n for _ in range(n)]) for f in hz]
        for j in range(n):
            with (folder / f"out{j+1}/port-S.csv").open(newline="") as stream:
                header, *rows = csv.reader(stream)
            require("GHz" in header[0] and len(rows) == len(hz), "Wrong Palace frequency grid")
            # Palace prints nine significant digits. Never accept repeated rounded rows.
            previous = 0
            for (f, matrix), row in zip(samples, rows):
                actual = float(row[0])*1e9
                require(actual > previous and math.isclose(actual, f, rel_tol=5e-9), "Wrong Palace frequency")
                previous = actual
                for i in range(n):
                    key = f"S[{i+1}][{j+1}]"
                    db, = [float(row[k]) for k, name in enumerate(header) if key in name and "dB" in name]
                    deg, = [float(row[k]) for k, name in enumerate(header) if key in name and "deg" in name]
                    matrix[i][j] = cmath.rect(10**(db/20), math.radians(deg))
    require(len(samples) == len(hz) and all(math.isclose(f, t) for (f, _), t in zip(samples, hz)),
            "Wrong Touchstone frequency grid")
    return samples


def inverse(a):
    n = len(a)
    rows = [list(row) + [int(i == j) for j in range(n)] for i, row in enumerate(a)]
    for i in range(n):
        k = max(range(i, n), key=lambda j: abs(rows[j][i]))
        rows[i], rows[k] = rows[k], rows[i]
        require(abs(rows[i][i]) > 1e-14, "Singular network matrix")
        rows[i] = [v/rows[i][i] for v in rows[i]]
        for j in range(n):
            if j != i:
                rows[j] = [v-rows[j][i]*w for v, w in zip(rows[j], rows[i])]
    return [r[n:] for r in rows]


def transform(a, scale):
    """Return 2 (I + scale A)^-1 - I."""
    inv = inverse([[int(i == j)+scale*x for j, x in enumerate(row)] for i, row in enumerate(a)])
    return [[2*x-int(i == j) for j, x in enumerate(row)] for i, row in enumerate(inv)]


def static(folder, mode, n, ohm, f):
    cap = mode == "Electrostatic"
    key = "C_F" if cap else "L_H"
    path = folder / "out1" / ("terminal-C.csv" if cap else "terminal-M.csv")
    with path.open(newline="") as stream:
        header, *rows = csv.reader(stream)
    require(len(rows) == n and len(header) == n+1, "Wrong static matrix dimensions")
    for j, column in enumerate(header[1:], 1):
        index = re.search(r"\d+", column)
        require(index and int(index.group()) == j, "Wrong static column order")
    matrix = []
    for i, row in enumerate(rows, 1):
        require(float(row[0]) == i and len(row) == n+1, "Wrong static port order")
        matrix.append([number(float(x)) for x in row[1:]])
    # Check positive definiteness before conversion. A negative reactance can also be lossless.
    reduced = [r.copy() for r in matrix]
    for i in range(n):
        require(reduced[i][i] > 0, "Nonpositive static matrix")
        for j in range(i+1, n):
            require(math.isclose(matrix[i][j], matrix[j][i], rel_tol=1e-6), "Asymmetric static matrix")
            for k in range(i+1, n):
                reduced[j][k] -= reduced[j][i]*reduced[i][k]/reduced[i][i]
    # Ideal lossless static equivalent. Its series DC loss is zero by construction.
    s = transform(matrix, 2j*math.pi*f*(ohm if cap else 1/ohm))
    if not cap:
        s = [[-x for x in row] for row in s]
    return [(f, s)], {key: matrix, "model": "lossless static equivalent"}, matrix[0][0], 0.0


def rlgc(folder, samples, ohm):
    """Use port equivalents if the solver has no independent RLGC export."""
    result = []
    for f, s in samples:
        z, y = transform(s, -1), transform(s, 1)
        for i in range(len(s)):
            a, b = z[i][i]*ohm, y[i][i]/ohm
            result.append(dict(hz=f, port=i+1, R_ohm=number(a.real), L_H=number(a.imag/(2*math.pi*f)),
                               G_S=number(b.real), C_F=number(b.imag/(2*math.pi*f))))
    low = min(row["R_ohm"] for row in result if row["hz"] == samples[0][0])
    data = {"model": "series Zii and parallel Yii port equivalents", "rows": result}
    for ext in ("csv", "json"):
        path = folder / f"out1/rlgc.{ext}"
        if path.exists():
            with path.open(newline="") as stream:
                rows = list(csv.DictReader(stream)) if ext == "csv" else json.load(stream)
            require(len(rows) == len(result), "Incomplete RLGC output")
            for row, expected in zip(rows, result):
                values = {k: number(float(row[k])) for k in expected}
                require(values["port"] == expected["port"] and values["hz"] == expected["hz"],
                        "Wrong RLGC port or frequency")
                require(values["R_ohm"] >= 0 and values["G_S"] >= 0, "Negative RLGC loss")
                expected.update(values)
            data["model"] = path.name
            low = min(low, *(r["R_ohm"] for r in result[:len(samples[0][1])]))
            break
    return data, low


def spectral_bound(s):
    """Item 559 one-sided Jacobi rotations and residual row sums for S* S."""
    a = [row.copy() for row in s]
    n = len(a)
    for _ in range(64):
        bounds = [0.0]*n
        rotated = False
        for i in range(n):
            bounds[i] += sum(abs(r[i])**2 for r in a)
            for j in range(i+1, n):
                dot = sum(r[i].conjugate()*r[j] for r in a)
                size = abs(dot)
                bounds[i] += size
                bounds[j] += size
                x, y = (sum(abs(r[k])**2 for r in a) for k in (i, j))
                if size <= sys.float_info.epsilon * max(1, x, y):
                    continue
                tau = (y-x)/(2*size)
                t = math.copysign(1, tau)/(abs(tau)+math.hypot(1, tau))
                c = 1/math.hypot(1, t)
                u = c*t*(dot/size)
                for row in a:
                    p, q = row[i], row[j]
                    row[i], row[j] = c*p-u.conjugate()*q, u*p+c*q
                rotated = True
        if not rotated:
            return math.sqrt(max(bounds))
    raise ValueError("No converged singular value bound")


def audit(samples, tol):
    sigma = error = 0
    prior = -1
    for f, s in samples:
        require(number(f) > prior and f >= 0, "Invalid frequency order")
        prior = f
        for i, row in enumerate(s):
            for j, v in enumerate(row):
                require(number(abs(v)) <= 2, "S parameter fails passivity")
                require(f or abs(v.imag) <= tol, "Imaginary DC term")
                error = max(error, abs(v-s[j][i]))
        sigma = max(sigma, spectral_bound(s))
        require(error <= tol, f"Reciprocity error {error} at {f} Hz")
        require(sigma <= 1+tol, f"Passivity failure at {f} Hz, norm {sigma}")
    return dict(max_sigma_upper=sigma, max_reciprocity_error=error)


def compare(a, b):
    require(b["elements"] > a["elements"], "Fine mesh needs more elements")
    for key in ("solver_version", "threads", "ports", "frequencies_hz"):
        require(a[key] == b[key], f"{key} changed between meshes")
    x, y = a["metric"], b["metric"]
    require(x == y or y != 0, "Undefined relative delta")
    return 0 if x == y else number(abs(x-y)/abs(y))


def fields(folder):
    files = []
    for path in sorted(folder.glob("out*/**/*")):
        ext = path.suffix.lower()
        if not path.is_file():
            continue
        if path.name.endswith(".field.json"):
            # Optional point samples from a local postprocessor. Keep large arrays on disk.
            data = json.loads(path.read_bytes())
            axes = data["axes_mm"]
            require(len(axes) in (2, 3) and set(axes) <= {"x", "y", "z"}, "Invalid field axes")
            for axis in axes.values():
                require(axis and all(number(b) > number(a) for a, b in zip(axis, axis[1:])),
                        "Invalid field coordinates")
                number(axis[0])
            values = data["values"]
            require(len(values) == math.prod(map(len, axes.values())), "Incomplete field slice")
            files.append(dict(path=path.relative_to(folder.parent).as_posix(), dimension=len(axes),
                              axes=list(axes), units=data["units"], field=data["field"],
                              minimum=min(map(number, values)), maximum=max(map(number, values))))
            continue
        if ext not in (".vtu", ".pvtu", ".pvd", ".vti", ".png", ".vtk"):
            continue
        require(path.stat().st_size > 0, "Empty field export")
        files.append(dict(path=path.relative_to(folder.parent).as_posix(),
                          dimension=2 if ext == ".png" else 3, bytes=path.stat().st_size))
    return files


def invoke(argv, cwd, timeout, memory_mib=None):
    kwargs = {}
    if memory_mib:
        import resource
        limit = memory_mib * 1024**2

        def set_limit():
            resource.setrlimit(resource.RLIMIT_AS, (limit, limit))

        kwargs["preexec_fn"] = set_limit
    proc = subprocess.run(argv, cwd=cwd, **kwargs,
                          env=dict(os.environ, OMP_NUM_THREADS="1", OPENBLAS_NUM_THREADS="1", LC_ALL="C"),
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout,
                          text=True, errors="replace", check=False)
    cap = f" (memory cap {memory_mib} MiB)" if memory_mib else ""
    require(proc.returncode == 0, f"{Path(argv[0]).name} exit {proc.returncode}{cap}: {proc.stdout[-1500:]}")
    for line in proc.stdout.splitlines():
        require("did not converge" not in line.lower() and not re.match(r"^Error\s*:", line), line)
    return proc.stdout.strip()


def solve(folder, model, configs, binaries, options, hz):
    start = time.monotonic()
    if model.layered is None:
        invoke([binaries["gmsh"], "-3", "-nt", "1", "model.geo", "-o", "raw.msh"],
               folder, options.timeout, options.memory_mib)
        stats = mesh(folder, model, options.max_elements, options.memory_mib)
    else:
        stats = model.mesh_stats[folder.name]
    for name in configs:
        invoke([binaries["palace"], "-np", "1", name], folder, options.timeout, options.memory_mib)
    active = model.ports[:-1] if options.short_last_port else model.ports
    n = len(active)
    if options.slice_grid:
        export_slice(folder, model, options.slice_grid, hz[-1])
    if options.mode == "Driven":
        samples = driven(folder, n, options.ohm, hz)
        checks = audit(samples, options.scattering_tolerance)
        data, low = rlgc(folder, samples, options.ohm)
        metric = abs(samples[-1][1][n-1][0])
        file = folder / f"network.s{n}p"
        write_touchstone(file, samples, options.ohm)
        stats["touchstone"] = file.relative_to(folder.parent).as_posix()
        stats["touchstone_sha256"] = hashlib.sha256(file.read_bytes()).hexdigest()
    else:
        samples, data, metric, low = static(folder, options.mode, n, options.ohm, hz[0])
        checks = audit(samples, options.scattering_tolerance)
    require(number(low) >= 0, "Negative low-frequency resistance")
    write_json(folder / "rlgc.json", data)
    return dict(stats, **checks, metric=number(metric), min_dc_resistance_ohm=low,
                runtime_s=time.monotonic()-start, threads=1, end_energy_fraction=None,
                solver_version="Palace " + invoke([binaries["palace"], "--version"], folder, 15),
                ports=[dict(name=p["name"], ohm=options.ohm) for p in active],
                frequencies_hz=[f for f, _ in samples], fields=fields(folder), rlgc=f"{folder.name}/rlgc.json")


def run(options):
    root = options.output
    root.mkdir(parents=True, exist_ok=True)
    require(not any(root.iterdir()), "Use an empty output directory")
    report = dict(schema="kr.em3d.verify", schema_version=1, verdict="unresolved", diagnostics=[],
                  relative_tolerance=None, scattering_tolerance=None, metric=None, cutout_sha256=None,
                  max_end_energy_fraction=None, relative_delta=None, coarse=None, fine=None)
    manifest = dict(schema="kr.em3d.palace", schema_version=1, mode=options.mode,
                    tools={}, verification=report, status="unresolved")
    stage = "cutout"
    try:
        raw = options.cutout.read_bytes()
        report["cutout_sha256"] = hashlib.sha256(raw).hexdigest()
        data = json.loads(raw)
        model = Model(data)
        manifest["ports"] = model.ports
        require(number(options.ohm) > 0 and number(options.mesh_mm) > 0 and number(options.timeout) > 0,
                "Invalid impedance, mesh size or timeout")
        require(math.isfinite(options.relative_tolerance) and options.relative_tolerance >= 0
                and 0 <= options.scattering_tolerance < 1,
                "Invalid verification tolerance")
        report.update(relative_tolerance=options.relative_tolerance, scattering_tolerance=options.scattering_tolerance)
        require(2 <= options.points <= 100000 and 0 < number(options.start_hz) < number(options.stop_hz),
                "Invalid sweep")
        step = (options.stop_hz-options.start_hz)/(options.points-1)
        hz = [options.start_hz+i*step for i in range(options.points)]
        driven_mode = options.mode == "Driven"
        report["metric"] = (f"|S[{len(model.ports)}][1]| at {hz[-1]} Hz" if driven_mode else
                            ("C11 (F)" if options.mode == "Electrostatic" else "L11 (H)"))
        stage = "deck"
        require(options.max_elements > 0, "Invalid element cap")
        if options.memory_mib is not None:
            require(sys.platform.startswith("linux") and options.memory_mib > 0,
                    "Memory cap requires Linux and a positive MiB value")
        if options.short_last_port:
            require(options.mode == "Magnetostatic" and len(model.ports) == 2 and
                    all(model.ports[0][k]["net"] == model.ports[1][k]["net"] for k in ("signal", "return")),
                    "Short requires a two-port magnetostatic through line")
            manifest["shorted_port"] = model.ports[-1]["name"]
        if options.slice_grid:
            require(driven_mode and 2 <= options.slice_grid <= 64, "Driven slice needs 2 to 64 points per axis")
        if options.edge_mesh_mm:
            for v in options.edge_mesh_mm:
                number(v)
        manifest["mesh"] = dict(max_mm=options.mesh_mm, edge_mesh_mm=options.edge_mesh_mm,
                                order=options.order, max_elements=options.max_elements,
                                memory_mib=options.memory_mib)
        if model.layered is not None:
            require(not options.edge_mesh_mm and not options.slice_grid,
                    "Layered meshes do not support edge targets or field probes")
            model.mesh_stats = {}
            manifest["mesh"] = dict(method="layered", refinement=8, cache_hits=data["cache_hits"],
                                    order=options.order, max_elements=options.max_elements,
                                    memory_mib=options.memory_mib)
        configs = {}
        for drive in range(1, 1+(len(model.ports) if driven_mode else 1)):
            name = "palace.json" if drive == 1 else f"palace-{drive}.json"
            configs[name] = config(model, options.mode, hz, options.ohm, drive, options.order,
                                   options.short_last_port, options.slice_grid)
        for level, factor in (("coarse", 1), ("fine", 0.5)):
            folder = root / level
            folder.mkdir()
            if model.layered is None:
                (folder / "model.geo").write_bytes(model.geo(options.mesh_mm*factor, options.edge_mesh_mm).encode())
            else:
                model.mesh_stats[level] = layered_mesh(folder, model, options.max_elements,
                                                       options.memory_mib, level == "fine")
            for name, deck in configs.items():
                write_json(folder / name, deck)
        stage = "tools"
        binaries = {key: shutil.which(key) for key in LICENSES if key != "gmsh" or model.layered is None}
        missing = [k for k, v in binaries.items() if not v]
        manifest["tools"] = {name: dict(license=LICENSES[name], available=bool(binary), version=None)
                             for name, binary in binaries.items()}
        if missing:
            manifest["status"] = "unavailable"
            report["diagnostics"].append("Missing local executable: " + ", ".join(missing))
        for name, binary in binaries.items():
            if binary:
                version = invoke([binary, "--version"], root, 15)
                require(version, f"Missing {name} version")
                manifest["tools"][name]["version"] = version
        if not missing:
            stage = "mesh budget"
            x, y, X, Y = model.clip
            d = 2*model.air
            volume = (X-x+d)*(Y-y+d)*(model.depth+d)
            require(model.layered is not None or volume <= options.max_elements*(options.mesh_mm/2)**3,
                    "Fine mesh estimate exceeds element cap")
            for stage in ("coarse", "fine"):
                level = solve(root / stage, model, configs, binaries, options, hz)
                require(level["solver_version"] == "Palace " + manifest["tools"]["palace"]["version"],
                        "Solver version changed")
                report[stage] = level
            stage = "verification"
            delta = compare(report["coarse"], report["fine"])
            report["relative_delta"] = delta
            require(delta <= options.relative_tolerance, f"Relative delta {delta} exceeds {options.relative_tolerance}")
            manifest["status"] = report["verdict"] = "pass"
    except (ValueError, KeyError, IndexError, TypeError, AttributeError, ArithmeticError,
            OSError, subprocess.SubprocessError, csv.Error) as exc:
        report["diagnostics"].append(f"{stage}: {exc}")
    write_json(root / "manifest.json", manifest)
    return manifest


def main(argv=None):
    selector = argparse.ArgumentParser(add_help=False, allow_abbrev=False)
    selector.add_argument("--mode")
    if selector.parse_known_args(argv)[0].mode == "Eigenmode":
        import em3d_palace_eigenmode
        return em3d_palace_eigenmode.main(argv)
    parser = argparse.ArgumentParser(description=__doc__, epilog="Use --mode Eigenmode --help for cavities.")
    parser.add_argument("cutout", type=Path)
    parser.add_argument("output", type=Path, help="New or empty directory")
    parser.add_argument("--em-solver", choices=["palace"], default="palace")
    parser.add_argument("--mode", choices=MODES, default="Driven")
    parser.add_argument("--start-hz", type=float, default=1e6)
    parser.add_argument("--stop-hz", type=float, default=1e9)
    parser.add_argument("--points", type=int, default=11)
    parser.add_argument("--ohm", type=float, default=50)
    parser.add_argument("--mesh-mm", type=float, default=0.25)
    parser.add_argument("--edge-mesh-mm", type=float, nargs=2, metavar=("SIZE", "RANGE"),
                        help="Target size at board edges and distance to the bulk size, in mm")
    parser.add_argument("--order", type=int, choices=(1, 2), default=1, help="Palace finite element order")
    parser.add_argument("--short-last-port", action="store_true",
                        help="Close a magnetostatic through line with a PEC sheet at port 2")
    parser.add_argument("--slice-grid", type=int, default=0,
                        help="Sample |E| on an N by N grid at the last driven frequency (requires GSLIB)")
    parser.add_argument("--max-elements", type=int, default=1000000, help="Cap on raw Gmsh elements")
    parser.add_argument("--memory-mib", type=int, help="Linux address space cap per solver process in MiB")
    parser.add_argument("--relative-tolerance", type=float, default=0.05)
    parser.add_argument("--scattering-tolerance", type=float, default=0.001)
    parser.add_argument("--timeout", type=float, default=1800)
    options = parser.parse_args(argv)
    try:
        result = run(options)
    except (ValueError, OSError) as exc:
        parser.error(str(exc))
    print(json.dumps(result, allow_nan=False))
    return {"pass": 0, "unavailable": 2, "unresolved": 1}[result["status"]]


if __name__ == "__main__":
    sys.exit(main())
