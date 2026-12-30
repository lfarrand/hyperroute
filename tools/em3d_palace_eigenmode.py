#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline kr.em3d.eigenmode adapter. Mesh coordinates in mm, frequencies in Hz."""
import argparse
import csv
import json
import math
from pathlib import Path
import shutil
import subprocess

import em3d_palace as em
from em3d_palace import number, require


def config(target_hz, count, materials, walls, probes=(), order=2, fixed_wall=False, solver_tol=1e-9):
    """Nonmagnetic domains. Walls map boundary attributes to conductivity in S/m."""
    require(number(target_hz) > 0 and type(count) is int and count > 0 and materials and walls
            and 0 < number(solver_tol) <= 1e-6,
            "Invalid eigensolve")
    energy = []
    for i, mat in enumerate(materials, 1):
        require(mat.get("Permeability", 1) == 1 and number(mat["Permittivity"]) > 0
                and number(mat.get("LossTan", 0)) >= 0, "Invalid dielectric")
        energy.append(dict(Index=i, Attributes=mat["Attributes"]))
    surfaces = []
    for tag, sigma in sorted(walls.items()):
        require(number(sigma) > 0, "Invalid wall conductivity")
        surfaces.append(dict(Attributes=[tag], Conductivity=sigma))
    # Explicit narrowband approximation for difficult nonlinear eigenproblems.
    boundary = dict(Conductivity=surfaces)
    if fixed_wall:
        boundary = dict(Impedance=[dict(Attributes=s["Attributes"],
                                        Rs=math.sqrt(4e-7*math.pi**2*target_hz/s["Conductivity"]))
                                   for s in surfaces])
    post = dict(Energy=energy)
    if probes:
        require(all(len(p) == 3 and all(math.isfinite(x) for x in p) for p in probes), "Invalid probes")
        post["Probe"] = [dict(Index=i, Center=p) for i, p in enumerate(probes, 1)]
    return dict(Problem=dict(Type="Eigenmode", Output="eig"), Model=dict(Mesh="mesh.msh", L0=.001),
                Domains=dict(Materials=materials, Postprocessing=post),
                Boundaries=boundary,
                Solver=dict(Order=order, Eigenmode=dict(Target=target_hz/1e9, N=count, Tol=solver_tol, Save=0)))


def cavity_geo(shape, mesh_mm):
    """Qualification geometries. SIW has two rows of plated holes in a dielectric slab."""
    require(number(mesh_mm) > 0, "Invalid mesh size")
    lines = ['SetFactory("OpenCASCADE");', 'Mesh.MshFileVersion = 2.2;',
             f'Mesh.MeshSizeMax = {mesh_mm};']
    if shape == "box":
        lines.append("Box(1) = {0,0,0,30,19,40};")
    elif shape == "shield":
        # L-plan with a partition and a low aperture for the feed.
        lines += ["Box(1) = {0,0,0,30,19,8};", "Box(2) = {18,10,-1,13,10,10};",
                  "Box(3) = {10,0,-1,1,14,10};", "Box(4) = {9,2,0,3,3,2};",
                  "BooleanDifference{Volume{3}; Delete;}{Volume{4}; Delete;}",
                  "BooleanDifference{Volume{1}; Delete;}{Volume{2,3}; Delete;}"]
    else:
        require(shape == "siw", "Unknown cavity")
        lines += ["Mesh.MeshSizeExtendFromBoundary = 0;", "Box(1) = {0,0,0,24,16,1.6};"]
        for j, y in enumerate((1, 15)):
            for i in range(12):
                lines.append(f"Cylinder({2+12*j+i}) = {{{1+2*i},{y},-1,0,0,4,0.55}};")
        lines.append("BooleanDifference{Volume{1}; Delete;}{Volume{2:25}; Delete;}")
    lines += ["Physical Volume(1) = Volume{:};", "Physical Surface(2) = Surface{:};"]
    return "\n".join(lines) + "\n"


def table(path):
    with path.open(newline="") as stream:
        header, *rows = csv.reader(stream)
    names = [s.strip() for s in header]
    require(names[0] == "m" and len(set(names)) == len(names), "Expected unique modal columns")
    result = {}
    for row in rows:
        values = dict(zip(names, map(float, row), strict=True))
        index = number(values.pop("m"))
        require(index.is_integer() and index not in result, "Duplicate or invalid mode")
        result[int(index)] = values
    return result


def normalized(index, points, tables):
    if not points:
        return []
    fields = {}
    for name, rows in tables.items():
        row = {key.split()[0]: number(v) for key, v in rows[index].items()}
        vectors = []
        for i in range(1, len(points)+1):
            def component(axis):
                key = "{" + f"{name}_{axis}[{i}]" + "}"
                return complex(row["Re"+key], row["Im"+key]) / (4e-7*math.pi if name == "B" else 1)
            vectors.append([component(axis) for axis in "xyz"])
        peak = max(math.hypot(*map(abs, v)) for v in vectors)
        require(number(peak) > 0, "Empty modal field")
        fields["H" if name == "B" else name] = [[z/peak for z in v] for v in vectors]
    pivot = max((z for v in fields["E"] for z in v), key=abs)
    phase = pivot.conjugate()/abs(pivot)
    return [dict(xyz_mm=p, **{key: [[z.real, z.imag] for z in (x*phase for x in vecs[i])]
                              for key, vecs in fields.items()}) for i, p in enumerate(points)]


def parse(folder, deck, dc_hz=1):
    """Convert electric participation and surface partial Q into loss fractions."""
    require(number(dc_hz) >= 0, "Invalid DC cutoff")
    domains = deck["Domains"]
    points = [p["Center"] for p in domains["Postprocessing"].get("Probe", [])]
    energy = table(folder/"domain-E.csv")
    surface = table(folder/"surface-Q.csv") if (folder/"surface-Q.csv").exists() else None
    magnetic = "H" if (folder/"probe-H.csv").exists() else "B"
    fields = {k: table(folder/f"probe-{k}.csv") for k in ("E", magnetic)} if points else {}
    modes, rejected = {}, []
    for index, row in sorted(table(folder/"eig.csv").items()):
        f = number(row["Re{f} (GHz)"]*1e9)
        if abs(f) <= dc_hz:
            rejected.append(index)
            continue
        gamma = number(row["Im{f} (GHz)"]*1e9)
        require(index > 0 and f > 0 and gamma > 0, "Non-decaying or invalid pole")
        q = number(.5*f/gamma)
        bulk = {}
        for i, mat in enumerate(domains["Materials"], 1):
            p = number(energy[index][f"p_elec[{i}]"])
            require(0 <= p <= 1.000001, "Invalid electric participation")
            bulk[str(i)] = p * mat.get("LossTan", 0) * q
        wall = {}
        source = "surface-Q.csv" if surface is not None else "unavailable"
        if surface is not None:
            for key, value in surface[index].items():
                if key.startswith(("Q[", "Q_surf[")):
                    require(number(value) > 0, "Invalid partial Q")
                    wall[key] = q/value
                elif key.startswith(("p[", "p_surf[")):
                    wall[key] = number(value)
            require(wall, "Missing surface loss data")
        elif (set(deck["Boundaries"]) in ({"Conductivity"}, {"Impedance"})
              and not any(m.get("Conductivity") for m in domains["Materials"])):
            # A closed cavity with only dielectric and wall losses has one remaining channel.
            # This is an aggregate budget, never a measured per-surface partial Q.
            wall["all"] = max(0, 1-sum(bulk.values()))
            source = "closed_cavity_balance"
        total = sum(bulk.values()) + sum(wall.values())
        require(all(v >= 0 for v in wall.values()) and total <= 1.000001, "Invalid loss budget")
        modes[index] = dict(index=index, frequency_hz=f, gamma_hz=gamma, unloaded_q=q,
                            dielectric_fraction=bulk, conductor_fraction=wall, conductor_source=source,
                            unattributed_fraction=max(0, 1-total), slice=normalized(index, points, fields),
                            residual=abs(number(row.get("Error (Bkwd.)", 0))))
    return dict(modes=modes, rejected_dc=rejected)


def evaluate(coarse, fine, bands=(), f_tol=.002, q_tol=.02, expected=None):
    require(number(f_tol) >= 0 and number(q_tol) >= 0, "Invalid convergence limits")
    for name, low, high, harmonics in bands:
        require(name and 0 < number(low) <= number(high) and type(harmonics) is int
                and 1 <= harmonics <= 10000, "Invalid RF band")
    old, new = coarse["modes"], fine["modes"]
    resolved = bool(new) and old.keys() == new.keys() and (expected is None or len(new) >= expected)
    records = []
    for i, m in sorted(new.items()):
        f = m["frequency_hz"]
        alerts = [dict(band=name, harmonic=h) for name, low, high, n in bands
                  for h in range(1, n+1) if low*h <= f <= high*h]
        df = dq = None
        if i in old:
            df = abs(old[i]["frequency_hz"]-f)/f
            dq = abs(old[i]["unloaded_q"]-m["unloaded_q"])/m["unloaded_q"]
        ok = i in old and df <= f_tol and dq <= q_tol and max(m["residual"], old[i]["residual"]) <= 1e-6
        resolved &= ok
        records.append(dict(m, alerts=alerts, relative_f=df, relative_q=dq,
                            status="pass" if ok else "unresolved"))
    return dict(schema="kr.em3d.eigenmode", schema_version=1, rejected_dc=fine["rejected_dc"],
                modes=records, status="pass" if resolved else "unresolved")


def run(root, deck, geometries, bands=(), memory_mib=8192, timeout=300):
    report = dict(schema="kr.em3d.eigenmode", schema_version=1, status="unavailable", modes=[])
    if not all(shutil.which(k) for k in ("gmsh", "palace")):
        return report
    try:
        require(len(geometries) == 2 and number(memory_mib) > 0, "Need two meshes and a RAM cap")
        levels, counts = [], []
        for name, geo in zip(("coarse", "fine"), geometries):
            folder = root/name
            folder.mkdir(parents=True)
            (folder/"model.geo").write_bytes(geo.encode())
            em.write_json(folder/"palace.json", deck)
            em.invoke(["gmsh", "-3", "-nt", "1", "model.geo", "-o", "mesh.msh"], folder, timeout, memory_mib)
            em.invoke(["palace", "-np", "1", "palace.json"], folder, timeout, memory_mib)
            counts.append(json.loads((folder/"eig/palace.json").read_text())["Problem"]["MeshElements"])
            levels.append(parse(folder/"eig", deck))
        require(counts[1] > counts[0], "Mesh did not refine")
        result = evaluate(*levels, bands, expected=deck["Solver"]["Eigenmode"]["N"])
        result["mesh_elements"] = counts
        result["wall_model"] = "fixed_Rs" if "Impedance" in deck["Boundaries"] else "conductivity"
        return result
    except (ValueError, KeyError, OSError, OverflowError, subprocess.TimeoutExpired) as exc:
        return dict(report, status="unresolved", diagnostic=str(exc))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mode", choices=["Eigenmode"], default="Eigenmode")
    parser.add_argument("--shape", choices=["box", "shield", "siw"], default="box")
    parser.add_argument("--dk", type=float, default=1)
    parser.add_argument("--fixed-wall", action="store_true", help="Freeze surface resistance at target Hz")
    parser.add_argument("--band", nargs=4, action="append", default=[], metavar=("NAME", "LOW_HZ", "HIGH_HZ", "HARMONICS"))
    parser.add_argument("--count", type=int, default=4)
    parser.add_argument("--solver-tol", type=float, default=1e-9)
    parser.add_argument("--target-hz", type=float, default=2e9)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args(argv)
    deck = config(args.target_hz, args.count, [dict(Attributes=[1], Permittivity=args.dk)],
                  {2: 5.8e7}, [[8, 7, .8], [14, 7, .8]], fixed_wall=args.fixed_wall,
                  solver_tol=args.solver_tol)
    sizes = {"box": (5, 4), "shield": (3.5, 2.6), "siw": (2.4, 1.6)}
    geo = [cavity_geo(args.shape, s) for s in sizes[args.shape]]
    args.output.mkdir(parents=True, exist_ok=True)
    bands = [(name, float(a), float(b), int(n)) for name, a, b, n in args.band]
    report = run(args.output, deck, geo, bands)
    em.write_json(args.output/"eigenmode.json", report)
    return 0 if report["status"] == "pass" else 1


if __name__ == "__main__":
    raise SystemExit(main())
