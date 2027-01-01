#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline kr.em3d.eigenmode adapter. Mesh coordinates in mm, frequencies in Hz."""
import argparse
import copy
import csv
import itertools
import json
import math
from pathlib import Path
import shutil
import subprocess

import em3d_palace as em
from em3d_palace import number, require


def config(target_hz, count, materials, walls, probes=(), order=2, fixed_wall=False,
           solver_tol=1e-9, interfaces=()):
    """Nonmagnetic domains. Walls map boundary attributes to conductivity in S/m."""
    require(number(target_hz) > 0 and type(count) is int and count > 0 and materials and walls
            and 0 < number(solver_tol) <= 1e-6,
            "Invalid eigensolve")
    energy = []
    for i, mat in enumerate(materials, 1):
        require(isinstance(mat, dict) and mat.get("Permeability", 1) == 1 and number(mat["Permittivity"]) > 0
                and number(mat.get("LossTan", 0)) >= 0 and mat.get("Conductivity", 0) == 0,
                "Specify bulk loss with LossTan")
        energy.append(dict(Index=i, Attributes=mat["Attributes"]))
    surfaces = []
    for tag, sigma in sorted(walls.items()):
        require(type(tag) is int and tag > 0 and number(sigma) > 0, "Invalid wall conductivity")
        surfaces.append(dict(Attributes=[tag], Conductivity=sigma))
    # Explicit narrowband approximation for difficult nonlinear eigenproblems.
    boundary = dict(Conductivity=surfaces)
    if fixed_wall:
        boundary = dict(Impedance=[dict(Attributes=s["Attributes"],
                                        Rs=math.sqrt(4e-7*math.pi**2*target_hz/s["Conductivity"]))
                                   for s in surfaces])
    # Palace reports the outward power for each group of walls.
    boundary["Postprocessing"] = dict(SurfaceFlux=[
        dict(Index=tag, Attributes=[tag], Type="Power") for tag in sorted(walls)])
    if interfaces:
        boundary["Postprocessing"]["Dielectric"] = interfaces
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


def slice_grid(shape, size):
    """Return two XY planes in the interior. X changes first."""
    require(type(size) is int and 2 <= size <= 32, "Invalid grid size")
    # The shield grid covers the feed compartment. The SIW grid stops at the vias.
    x, y, bottom, height = {"box": (30, 19, 0, 40), "shield": (10, 19, 0, 8),
                            "siw": (24, 12, 2, 1.6)}[shape]
    return [[(i+.5)*x/size, bottom+(j+.5)*y/size, z*height]
            for z, j, i in itertools.product((.25, .75), range(size), range(size))]


def table(path):
    with path.open(newline="", encoding="utf-8") as stream:
        header, *rows = csv.reader(stream)
    names = [s.strip() for s in header]
    require(names and names[0] == "m" and len(set(names)) == len(names), "Expected unique modal columns")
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


def wall_losses(deck, q, bulk, surface, flux):
    """Keep interface energy separate from the fraction of power lost at each wall."""
    remaining = max(0, 1-sum(bulk.values()))
    boundary = deck["Boundaries"]
    post = boundary.get("Postprocessing", {})
    if surface is not None and "Dielectric" not in post:
        # Some exports give both energy and partial Q for the same surface.
        # Use partial Q once. A standalone p column gives the loss fraction.
        wall = {}
        for key, value in surface.items():
            if key.startswith(("Q[", "Q_surf[")):
                require(number(value) > 0, "Invalid partial Q")
                wall[key] = q/value
            elif key.startswith(("p[", "p_surf[")) and "Q"+key[1:] not in surface:
                wall[key] = number(value)
        require(wall, "Missing surface loss data")
        return wall, "surface-Q.csv"
    # Only a closed cavity with no other loss channels permits this balance.
    require(set(boundary)-{"Postprocessing"} in ({"Conductivity"}, {"Impedance"})
            and not any(m.get("Conductivity") for m in deck["Domains"]["Materials"]),
            "Cannot infer wall loss")
    if flux is not None:
        powers = {str(s["Index"]): number(flux[f"Φ_pow[{s['Index']}] (W)"])
                  for s in post["SurfaceFlux"]}
        total = number(sum(powers.values()))
        require(total > 0 and min(powers.values()) >= 0, "Invalid wall power")
        return {k: remaining*(p/total) for k, p in powers.items()}, "surface-F.csv"
    return {"all": remaining}, "closed_cavity_balance"


def parse(folder, deck, dc_hz=1):
    """Read only the lowest requested physical modes above the Palace target."""
    require(number(dc_hz) >= 0, "Invalid DC cutoff")
    solver = deck["Solver"]["Eigenmode"]
    f_min_hz = number(solver["Target"]*1e9)
    domains = deck["Domains"]
    points = [p["Center"] for p in domains["Postprocessing"].get("Probe", [])]
    energy = table(folder/"domain-E.csv")
    surface = table(folder/"surface-Q.csv") if (folder/"surface-Q.csv").exists() else None
    flux = table(folder/"surface-F.csv") if (folder/"surface-F.csv").exists() else None
    magnetic = "H" if (folder/"probe-H.csv").exists() else "B"
    fields = {k: table(folder/f"probe-{k}.csv") for k in ("E", magnetic)} if points else {}
    modes, rejected, candidates = {}, [], []
    poles = table(folder/"eig.csv")
    for index, row in poles.items():
        f = number(row["Re{f} (GHz)"]*1e9)
        if abs(f) <= dc_hz:
            rejected.append(index)
            continue
        require(f > 0, "Negative frequency")
        if f > f_min_hz:
            candidates.append((f, index, row))
    for f, index, row in sorted(candidates)[:solver["N"]]:
        gamma = number(row["Im{f} (GHz)"]*1e9)
        require(index > 0 and gamma > 0, "Non-decaying or invalid pole")
        q = number(.5*f/gamma)
        require(q > 0, "Invalid unloaded Q")
        bulk, electric = {}, {}
        for i, mat in enumerate(domains["Materials"], 1):
            p = number(energy[index][f"p_elec[{i}]"])
            require(0 <= p <= 1.000001, "Invalid electric participation")
            electric[str(i)] = p
            bulk[str(i)] = p * mat.get("LossTan", 0) * q
        require(abs(sum(electric.values())-1) <= 1e-6, "Incomplete electric participation")
        partial = surface[index] if surface is not None else None
        wall, source = wall_losses(deck, q, bulk, partial, flux[index] if flux is not None else None)
        total = sum(bulk.values()) + sum(wall.values())
        require(all(v >= 0 for v in wall.values()) and total <= 1.000001, "Invalid loss budget")
        modes[index] = dict(index=index, frequency_hz=f, gamma_hz=gamma, unloaded_q=q,
                            electric_participation=electric, dielectric_fraction=bulk,
                            conductor_fraction=wall, conductor_source=source,
                            unattributed_fraction=max(0, 1-total), slice=normalized(index, points, fields),
                            residual=abs(number(row.get("Error (Bkwd.)", 0))))
        interfaces = deck["Boundaries"].get("Postprocessing", {}).get("Dielectric", [])
        if interfaces:
            require(partial, "Missing interface data")
            data = {}
            for interface in interfaces:
                tag = interface["Index"]
                p_key, q_key = f"p_surf[{tag}]", f"Q_surf[{tag}]"
                data[p_key] = number(partial[p_key])
                require(data[p_key] >= 0 and partial[q_key] > 0, "Invalid interface data")
                # A lossless interface has infinite Q. JSON has no infinity.
                data[q_key] = None if math.isinf(partial[q_key]) else partial[q_key]
            modes[index]["interface"] = data
    return dict(modes=modes, rejected_dc=sorted(rejected), f_min_hz=f_min_hz,
                excluded=len(poles)-len(candidates))


def evaluate(coarse, fine, bands=(), f_tol=.002, q_tol=.02, expected=None):
    require(number(f_tol) >= 0 and number(q_tol) >= 0, "Invalid convergence limits")
    for name, low, high, harmonics in bands:
        require(name and 0 < number(low) <= number(high) and type(harmonics) is int
                and 1 <= harmonics <= 10000 and math.isfinite(high*harmonics), "Invalid RF band")
    require(expected is None or type(expected) is int and expected > 0, "Invalid mode count")

    def select(level):
        order = sorted(level["modes"].items(), key=lambda pair: (pair[1]["frequency_hz"], pair[0]))
        return dict(order[:expected])

    old, new = select(coarse), select(fine)
    if coarse.get("f_min_hz") != fine.get("f_min_hz"):
        old = {}
    resolved = bool(new) and old.keys() == new.keys() and (expected is None or len(new) >= expected)
    records = []
    for i, m in new.items():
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
                f_min_hz=fine.get("f_min_hz", 0), modes=records, status="pass" if resolved else "unresolved")


def solve_level(folder, deck, timeout, memory_mib):
    """Replace excluded poles once. Keep both outputs for inspection."""
    request = copy.deepcopy(deck)
    count = deck["Solver"]["Eigenmode"]["N"]
    for attempt in range(2):
        name = "extra" if attempt else "palace"
        output = folder/request["Problem"]["Output"]
        em.write_json(folder/f"{name}.json", request)
        em.invoke(["palace", "-np", "1", f"{name}.json"], folder, timeout, memory_mib)
        level = parse(output, deck)
        if attempt or len(level["modes"]) >= count or not level["excluded"]:
            elements = json.loads((output/"palace.json").read_bytes())["Problem"]["MeshElements"]
            require(type(elements) is int and elements > 0, "Invalid mesh count")
            return level, elements
        request["Problem"]["Output"] = "extra"
        request["Solver"]["Eigenmode"]["N"] = count + level["excluded"]


def run(root, deck, geometries, bands=(), memory_mib=8192, timeout=300, f_tol=.002, q_tol=.02):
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
            em.invoke(["gmsh", "-3", "-nt", "1", "model.geo", "-o", "mesh.msh"], folder, timeout, memory_mib)
            level, count = solve_level(folder, deck, timeout, memory_mib)
            counts.append(count)
            levels.append(level)
        require(counts[1] > counts[0], "Mesh did not refine")
        result = evaluate(*levels, bands, f_tol, q_tol, expected=deck["Solver"]["Eigenmode"]["N"])
        result["mesh_elements"] = counts
        result["wall_model"] = "fixed_Rs" if "Impedance" in deck["Boundaries"] else "conductivity"
        return result
    except (ValueError, KeyError, TypeError, OSError, OverflowError, subprocess.TimeoutExpired) as exc:
        return dict(report, status="unresolved", diagnostic=str(exc))


def export_grid(root, report):
    """Write the normalized vector magnitudes in the Palace field file format."""
    folder = root/"fine/out-fields"
    folder.mkdir()
    for mode in report["modes"]:
        points = mode["slice"]
        axes = {key: sorted({p["xyz_mm"][i] for p in points}) for i, key in enumerate("xyz")}
        for field in ("E", "H"):
            values = [math.hypot(*(v for pair in p[field] for v in pair)) for p in points]
            path = folder/f"mode-{mode['index']}-{field}.field.json"
            em.write_json(path, dict(field=f"|{field}|", units="1", hz=mode["frequency_hz"],
                                     axes_mm=axes, values=values, order="x-fastest"))
    report["fields"] = em.fields(root/"fine")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mode", choices=["Eigenmode"], default="Eigenmode")
    model = parser.add_mutually_exclusive_group()
    model.add_argument("--model", type=Path, help="Local JSON with two Gmsh paths, materials, walls and probes")
    model.add_argument("--shape", choices=["box", "shield", "siw"], default="box")
    parser.add_argument("--dk", type=float, default=1)
    parser.add_argument("--fixed-wall", action="store_true", help="Freeze surface resistance at target Hz")
    parser.add_argument("--band", nargs=4, action="append", default=[],
                        metavar=("NAME", "LOW_HZ", "HIGH_HZ", "HARMONICS"))
    parser.add_argument("--count", type=int, default=4)
    parser.add_argument("--solver-tol", type=float, default=1e-9)
    parser.add_argument("--f-min-hz", "--target-hz", type=float, default=2e9,
                        help="Search above this frequency in Hz")
    parser.add_argument("--f-tol", type=float, default=.002)
    parser.add_argument("--q-tol", type=float, default=.02)
    parser.add_argument("--slice-grid", type=int, help="Samples per side on two XY planes for a built-in shape")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args(argv)
    try:
        interfaces = []
        if args.model:
            require(args.slice_grid is None, "Use probes_mm for a custom model")
            data = json.loads(args.model.read_bytes())
            geo = [(args.model.parent/data[key]).read_text(encoding="utf-8")
                   for key in ("coarse_geo", "fine_geo")]
            materials = data["materials"]
            interfaces = data.get("interfaces", [])
            require(isinstance(data["walls"], dict), "Expected a wall map")
            walls = {int(tag): sigma for tag, sigma in data["walls"].items()}
            require(len(walls) == len(data["walls"]), "Duplicate wall tag")
            probes = data["probes_mm"]
            require(probes, "Specify at least one probe")
        else:
            sizes = {"box": (5, 4), "shield": (3.5, 2.6), "siw": (2.4, 1.6)}
            geo = [cavity_geo(args.shape, s) for s in sizes[args.shape]]
            materials = [dict(Attributes=[1], Permittivity=args.dk)]
            walls = {2: 5.8e7}
            probes = (slice_grid(args.shape, args.slice_grid) if args.slice_grid is not None
                      else [[8, 7, .8], [14, 7, .8]])
        deck = config(args.f_min_hz, args.count, materials, walls, probes, fixed_wall=args.fixed_wall,
                      solver_tol=args.solver_tol, interfaces=interfaces)
        bands = [(name, float(a), float(b), int(n)) for name, a, b, n in args.band]
        args.output.mkdir(parents=True, exist_ok=True)
        report = run(args.output, deck, geo, bands, f_tol=args.f_tol, q_tol=args.q_tol)
        if args.slice_grid and report["modes"]:
            export_grid(args.output, report)
        em.write_json(args.output/"eigenmode.json", report)
    except (ValueError, KeyError, TypeError, OSError, OverflowError) as exc:
        parser.error(str(exc))
    print(json.dumps(report, allow_nan=False))
    return {"pass": 0, "unresolved": 1, "unavailable": 2}[report["status"]]


if __name__ == "__main__":
    raise SystemExit(main())
