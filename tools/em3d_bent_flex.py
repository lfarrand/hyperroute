#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2027 Lee Farrand
"""Solve a version 3 bent strip with Gmsh and Palace WavePorts."""
import argparse
from collections import defaultdict
import itertools
import json
import math
from pathlib import Path

import em3d_palace as em
import em3d_palace_waveport as wp
from em3d_palace import require

# Gmsh type 11 uses the last two edges in this order.
EDGES = ((0, 1), (1, 2), (2, 0), (0, 3), (2, 3), (1, 3))


def det(a, b, c):
    return (a[0]*(b[1]*c[2]-b[2]*c[1]) + a[1]*(b[2]*c[0]-b[0]*c[2])
            + a[2]*(b[0]*c[1]-b[1]*c[0]))


def delta(a, b):
    return tuple(x-y for x, y in zip(a, b, strict=True))


def certify(points):
    """Bound the cubic determinant in the Bernstein basis over the entire tet."""
    # The quadratic map is sum(l_i p_i) + sum(l_i l_j q_ij).
    q = {}
    for (i, j), m in zip(EDGES, points[4:], strict=True):
        q[i, j] = q[j, i] = tuple(4*x-2*(a+b) for x, a, b in zip(m, points[i], points[j]))
    columns = []
    for j in (1, 2, 3):
        col = delta(points[j], points[0])
        columns.append([tuple(a+b-c for a, b, c in zip(col, q.get((i, j), (0,)*3),
                                                       q.get((i, 0), (0,)*3))) for i in range(4)])
    # Each column is affine. Average the mixed products for each monomial.
    terms = defaultdict(list)
    for i, j, k in itertools.product(range(4), repeat=3):
        terms[tuple(sorted((i, j, k)))].append(det(columns[0][i], columns[1][j], columns[2][k]))
    bound = min(math.fsum(values)/len(values) for values in terms.values())
    require(bound > 0, "Inverted or uncertified quadratic tetrahedron")
    return bound


def bridge(data, interval):
    """Join two facing air surfaces. Keep separate shielded launches at the ports."""
    bend, = data["bends"]
    lo, hi = interval
    length = data["length_nm"]
    start = bend["start_nm"]
    end = start + bend["neutral_arc_nm"]
    require(bend["angle_deg"] == 180 and 0 < lo < hi <= min(start, length-end),
            "Air window must lie between straight facing arms")
    ref = data["reference_nm"]
    # The exit grid runs backwards. Mirror its diagonals at the tangent station.
    stations = {}
    for cell in data["geometry"]["hex27"]:
        i, j = cell[0], cell[8]
        x, y, z = ref[i]
        X, Y, _ = ref[j]
        if z != -data["air_below_nm"]:
            continue
        side = x >= end
        a, b = (length-X, length-x) if side else (x, X)
        if lo <= a < b <= hi:
            stations.setdefault((a, b, y, Y), {})[side] = [cell[k] for k in (
                (2, 0, 8, 6) if side else (0, 2, 6, 8))]
    require(sum((b-a)*(Y-y) for a, b, y, Y in stations) == (hi-lo)*data["width_nm"]
            and all(len(pair) == 2 for pair in stations.values()), "Unmatched arm grids")
    return [pair[True]+pair[False] for pair in stations.values()]


def check_strip(data):
    """Verify the analytic strip before using the exported high-order nodes."""
    geo, ref = data["geometry"], data["reference_nm"]
    require(len(ref) == len(geo["nodes"]) and len(set(map(tuple, ref))) == len(ref),
            "Invalid reference nodes")
    ux, uy = data["axis"]
    x0, y0 = data["origin_nm"]
    require(abs(math.hypot(ux, uy)-1) < 1e-12, "Invalid strip axis")
    require(len(data["bends"]) <= 1, "The solver accepts one cylindrical bend")
    if data["bends"]:
        bend, = data["bends"]
        start, span = bend["start_nm"], bend["neutral_arc_nm"]
        angle, radius = math.radians(bend["angle_deg"]), bend["radius_nm"]
        neutral = data["thickness_nm"]*bend["neutral_axis_ratio"]
        require(abs(angle) <= math.pi and 0 <= neutral <= data["thickness_nm"] and radius > 0
                and math.isclose(span, radius*abs(angle), rel_tol=1e-13)
                and (not angle or (0 < start < start+span < data["length_nm"] and radius >
                     (neutral+data["air_below_nm"] if angle > 0 else data["thickness_nm"]-neutral))),
                "Invalid cylinder or missing straight launch")
    else:
        angle = 0
    tangent = (uy*math.cos(angle), -ux*math.cos(angle), -math.sin(angle))
    require(math.dist(geo["exit_tangent"], tangent) < 1e-12, "Invalid exit normal")
    for (s, y, z), mapped in zip(ref, geo["nodes"], strict=True):
        if angle and s > start:
            used = min(span, s-start)
            theta = math.copysign(used/radius, angle)
            r = math.copysign(radius, angle)+z-neutral
            tail = s-start-used
            s = start+tail*math.cos(theta)+r*math.sin(theta)
            z += r*(math.cos(theta)-1)-tail*math.sin(theta)
        require(math.dist(mapped, (x0+uy*s+ux*y, y0-ux*s+uy*y, z)) < .001,
                "Flattened or inconsistent cylindrical geometry")

    # Every reference cell must occur once. Missing cells can seal a hatch with PEC.
    axes = [sorted({ref[cell[i]][d] for cell in geo["hex27"] for i in (0, 26)}) for d in range(3)]
    for axis, lo, hi in zip(axes, (0, 0, -data["air_below_nm"]),
                            (data["length_nm"], data["width_nm"], data["thickness_nm"])):
        require(axis[0] == lo < hi == axis[-1], "Truncated strip")
    intervals = [list(itertools.pairwise(axis)) for axis in axes]
    for cell, bounds in zip(geo["hex27"], itertools.product(*intervals), strict=True):
        grid = [(a, (a+b)/2, b) for a, b in reversed(bounds)]
        require(len(cell) == 29 and all(0 <= i < len(ref) and ref[i] == [x, y, z]
                for i, (z, y, x) in zip(cell[:27], itertools.product(*grid))), "Invalid quadratic cell")


def topology(data, interval):
    check_strip(data)
    ref = data["reference_nm"]
    geo = data["geometry"]
    points = [tuple(em.number(x)/em.MM for x in point) for point in geo["nodes"]]
    require(len(set(points)) == len(points), "Folded nodes coincide")
    shared = bridge(data, interval) if interval else []
    turn = math.inf
    if data["bends"] and data["bends"][0]["angle_deg"] == 180:
        bend = data["bends"][0]
        turn = bend["start_nm"]+bend["neutral_arc_nm"]
    owners, mids, elements = defaultdict(list), {}, []
    ports = {7: set(), 8: set()}
    contacts = defaultdict(set)
    copper = {}
    materials = {a for material in data["materials"] for a in material["Attributes"]}

    def split(corners, material, net, tensor=None):
        # Six tetrahedra share a body diagonal. Orient each in world space.
        if tensor:
            # Half the tensor index at each corner. A sum gives the midpoint.
            indices = dict(zip(corners, (0, 1, 3, 4, 9, 10, 12, 13)))
        for a, b, _ in itertools.permutations((1, 2, 4)):
            tet = [corners[k] for k in (0, a, a+b, 7)]
            if det(*(delta(points[i], points[tet[0]]) for i in tet[1:])) < 0:
                tet[1], tet[2] = tet[2], tet[1]
            for tri in itertools.combinations(tet, 3):
                owners[tuple(sorted(tri))].append(net)
            if net:
                # Certify the copper before replacing its volume with PEC faces.
                certify([points[i] for i in tet] +
                        [points[tensor[indices[tet[i]]+indices[tet[j]]]] for i, j in EDGES])
                continue
            elements.append((4, material, tet))
            for i, j in itertools.combinations(tet, 2):
                if tensor:
                    mid = points[tensor[indices[i]+indices[j]]]
                else:
                    mid = tuple((x+y)/2 for x, y in zip(points[i], points[j]))
                edge = tuple(sorted((i, j)))
                require(math.dist(mids.setdefault(edge, mid), mid) < 1e-10, "Nonconformal edge")

    for cell in geo["hex27"]:
        *nodes, material, net = cell
        require(net in (0, 1, 2) and (net or material in materials), "Unknown conductor or material")
        if net:
            require(all(copper.setdefault(i, net) == net for i in nodes), "Shorted conductors")
        # Use the same exit diagonals for open and shielded U-folds.
        if ref[nodes[0]][0] >= turn:
            nodes = [i for k in range(0, 27, 3) for i in reversed(nodes[k:k+3])]
        corners = [nodes[k] for k in (0, 2, 6, 8, 18, 20, 24, 26)]
        split(corners, material, net, nodes)
    for corners in shared:
        split(corners, 1, 0)
    boundary = []
    for tri, nets in owners.items():
        require(len(nets) <= 2 and not {1, 2}.issubset(nets), "Invalid volume interface")
        if nets.count(0) != 1:
            continue
        tag = 1 + max(nets)
        if tag == 1:
            for x, attr in ((0, 7), (data["length_nm"], 8)):
                if all(ref[i][0] == x for i in tri):
                    ports[attr].update(tri)
                    tag = attr
        else:
            contacts[tag].update(tri)
        boundary.append((2, tag, tri))
    faces = []
    for tag, ids in ports.items():
        middle = data["width_nm"]/2
        path = []
        for attr, select in ((2, max), (3, min)):
            line = [i for i in ids & contacts[attr] if ref[i][1] == middle]
            require(line, "Missing centreline signal or return at port")
            path.append(geo["nodes"][select(line, key=lambda i: ref[i][2])])
        ux, uy = data["axis"]
        normal = geo["exit_tangent"] if tag == 8 else [-uy, ux, 0.]
        width = [ref[i][1] for i in ids & contacts[2]]
        height = [ref[i][2] for i in ids]
        require(data["width_nm"] >= 5*(max(width)-min(width)) > 0 and
                max(height)-min(height) >= 5*math.dist(*path) > 0, "Truncated WavePort")
        require(all(abs(sum(x*y for x, y in zip(delta(geo["nodes"][i], path[0]), normal))) < .001
                    for i in ids), "Misaligned WavePort")
        aperture = [geo["nodes"][i] for i in ids]
        faces.append(dict(normal=normal, voltage_path_nm=path, low_nm=list(map(min, zip(*aperture))),
                          high_nm=list(map(max, zip(*aperture))), Solver=dict(BoundaryMode=dict(
                              Attributes=[tag], N=1, Save=1)), Boundaries=dict(WavePort=[dict(
                                  Index=1, Mode=1, Offset=0, Attributes=[tag], PolarityAttributes=[2, 3])])))
    return points, boundary+elements, mids, faces


def write_mesh(path, nodes, elements):
    lines = ["$MeshFormat", "2.2 0 8", "$EndMeshFormat", "$Nodes", str(len(nodes))]
    lines.extend(f"{i} {x} {y} {z}" for i, (x, y, z) in nodes.items())
    lines.extend(["$EndNodes", "$Elements", str(len(elements))])
    lines.extend(f"{i} {kind} 2 {tag} {tag} " + " ".join(map(str, ids))
                 for i, (kind, tag, ids) in enumerate(elements, 1))
    path.write_bytes(("\n".join(lines+["$EndElements", ""])).encode())


def elevate(root, points, elements, mids):
    used = sorted({i for _, _, ids in elements for i in ids})
    ids = {i: j for j, i in enumerate(used, 1)}
    write_mesh(root/"linear.msh", {ids[i]: points[i] for i in used},
               [(kind, tag, [ids[i] for i in cell]) for kind, tag, cell in elements])
    (root/"order.geo").write_text('Merge "linear.msh";\nSetOrder 2;\n')
    em.invoke(["gmsh", "-nt", "1", "-save", "-format", "msh2", "order.geo", "-o", "order.msh"], root, 60)
    # Gmsh can renumber the vertices. Recover the original edge keys.
    def key(p):
        return tuple(round(x, 9) for x in p)
    lookup = {key(points[i]): i for i in used}
    require(len(lookup) == len(used), "Unresolved vertices")
    expected = {(kind, tag, tuple(sorted(cell))) for kind, tag, cell in elements}
    nodes, original, edges, output, bounds = {}, {}, {}, [], []
    with (root/"order.msh").open() as stream:
        for line in stream:
            if line.strip() == "$Nodes":
                break
        for _ in range(int(next(stream))):
            i, *p = next(stream).split()
            original[int(i)] = lookup.get(key(map(float, p)))
        require(next(stream).strip() == "$EndNodes" and next(stream).strip() == "$Elements", "Invalid MSH")
        for _ in range(int(next(stream))):
            _, kind, count, tag, _, *cell = map(int, next(stream).split())
            n = 4 if kind == 11 else 3
            require(count == 2 and (kind, len(cell)) in ((9, 6), (11, 10)), "Expected quadratic mesh")
            expected.remove((4 if n == 4 else 2, tag, tuple(sorted(original[i] for i in cell[:n]))))
            for i in cell[:n]:
                nodes[i] = points[original[i]]
            for (a, b), i in zip(EDGES, cell[n:]):
                edge = tuple(sorted((original[cell[a]], original[cell[b]])))
                require(edges.setdefault(edge, i) == i, "Split Gmsh edge")
                nodes[i] = mids[edge]
            if n == 4:
                bounds.append(certify([nodes[i] for i in cell]))
            output.append((kind, tag, cell))
    require(not expected and edges.keys() == mids.keys() and len(set(edges.values())) == len(edges),
            "Incomplete Gmsh mesh")
    write_mesh(root/"mesh.msh", nodes, output)
    return dict(tetrahedra=len(bounds), jacobian_lower_bound_mm3=min(bounds))


def run(root, data, hz, window=None):
    require((data["schema"], data["schema_version"], data["units"]) == ("kr.em3d.cutout", 3, "nm"),
            "Expected a bent strip")
    points, elements, mids, faces = topology(data, window)
    root.mkdir(parents=True)
    audit = elevate(root, points, elements, mids)
    job = dict(faces=faces, hz=[hz], Domains=dict(Materials=data["materials"]),
               Boundaries=dict(PEC=dict(Attributes=[1, 2, 3])))
    decks = wp.decks(job, curved=True)
    modes = []
    for deck in decks:
        deck["Model"]["RemoveCurvature"] = False
        name = deck["Problem"]["Output"]
        em.write_json(root/(name+".json"), deck)
        em.invoke(["palace", "-np", "1", name+".json"], root, 300)
        if "BoundaryMode" in deck["Solver"]:
            modes.extend(wp.modes(root/name, deck["Solver"]["BoundaryMode"]))
    s, = wp.scattering(root, decks[-2:], [hz], [(7, 1), (8, 1)])
    reflection = complex(*s[0][0])
    z = complex(*modes[0]["impedance_ohm"])*(1+reflection)/(1-reflection)
    return dict(**audit, hz=hz, modes=modes, s=s, input_ohm=[z.real, z.imag], window_nm=window,
                exit_normal=faces[1]["normal"], diagnostics=data["geometry"]["diagnostics"])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cutout", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--hz", type=float, required=True)
    parser.add_argument("--window-nm", nargs=2, type=int)
    args = parser.parse_args()
    print(json.dumps(run(args.output, json.loads(args.cutout.read_text()), args.hz, args.window_nm),
                     allow_nan=False, sort_keys=True))


if __name__ == "__main__":
    main()
