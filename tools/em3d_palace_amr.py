#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline Palace Driven refinement, material sampling and discrete PROM validation."""
import cmath
import copy
import csv
import json
import math
import re
import shutil
import subprocess

import em3d_palace as em
from em3d_palace import number, require


def curved_geo(kind, outer_mm, height_mm, inner_mm=0):
    """Exact OCC cylinders. The annulus represents a via wall or a coax dielectric."""
    require(kind in ("via", "coax", "enclosure") and 0 <= number(inner_mm) < number(outer_mm)
            and number(height_mm) > 0 and (kind == "enclosure" or inner_mm > 0), "Invalid barrel")
    lines = ['SetFactory("OpenCASCADE");', 'Mesh.MshFileVersion = 2.2;',
             'Mesh.ElementOrder = 2;', 'Mesh.HighOrderOptimize = 2;',
             'Mesh.MinimumCirclePoints = 24;',
             f'Cylinder(1) = {{0,0,0,0,0,{height_mm},{outer_mm}}};']
    if inner_mm:
        lines += [f'Cylinder(2) = {{0,0,0,0,0,{height_mm},{inner_mm}}};',
                  'BooleanDifference{Volume{1}; Delete;}{Volume{2}; Delete;}']
    # Keep the two ends separate for terminals.
    lines += [f'r = {outer_mm}+1e-6; h = {height_mm};',
              'a() = Surface In BoundingBox {-r,-r,-1e-6,r,r,1e-6};',
              'b() = Surface In BoundingBox {-r,-r,h-1e-6,r,r,h+1e-6};',
              'wall() = Surface{:}; wall() -= a(); wall() -= b();',
              'Physical Volume(1) = Volume{:};', 'Physical Surface(2) = {wall()};',
              'Physical Surface(3) = {a()};', 'Physical Surface(4) = {b()};']
    return "\n".join(lines)+"\n"


def mesh_curved(root, kind, outer_mm, height_mm, inner_mm=0, *, memory_mib=2048, timeout=60):
    """Mesh a standalone barrel or enclosure in an isolated Gmsh subprocess."""
    if not shutil.which("gmsh"):
        return dict(status="unavailable")
    try:
        require(type(memory_mib) is int and memory_mib > 0, "Invalid memory limit")
        root.mkdir(parents=True)
        (root/"curve.geo").write_bytes(curved_geo(kind, outer_mm, height_mm, inner_mm).encode())
        em.invoke(["gmsh", "-3", "-nt", "1", "curve.geo", "-o", "mesh.msh"], root, timeout, memory_mib)
        with (root/"mesh.msh").open() as stream:
            for line in stream:
                if line.strip() == "$Elements":
                    count = int(next(stream))
                    types = {int(next(stream).split()[1]) for _ in range(count)}
                    require(types == {9, 11}, "Expected quadratic triangles and tetrahedra")
                    return dict(status="pass", elements=count, mesh="mesh.msh")
        raise ValueError("Missing elements")
    except (OSError, ValueError, IndexError, StopIteration, subprocess.TimeoutExpired) as exc:
        return dict(status="unresolved", diagnostic=str(exc))


def dielectric(hz, dk, df, reference_hz, low_hz, high_hz, model="DjordjevicSarkar"):
    """DjordjevicSarkar log-uniform relaxation spectrum, exp(+j omega t)."""
    require(model == "DjordjevicSarkar" and 0 < number(low_hz) < number(reference_hz) < number(high_hz)
            and number(hz) > 0 and number(dk) > 0 and number(df) >= 0, "Invalid dispersion")
    def spectrum(f):
        return cmath.log((high_hz+1j*f)/(low_hz+1j*f))
    ref = spectrum(reference_hz)
    strength = -dk*df/ref.imag
    infinity = dk-strength*ref.real
    require(infinity > 0, "Nonphysical high-frequency permittivity")
    eps = infinity+strength*spectrum(hz)
    return dict(Permittivity=eps.real, LossTan=-eps.imag/eps.real)


def conductivity(hz, sigma, model=None, radius_m=0, area_ratio=1):
    """Match the rough/smooth surface resistance ratio via effective conductivity."""
    require(number(hz) > 0 and number(sigma) > 0, "Invalid conductivity")
    if model is None:
        return sigma
    require(number(radius_m) > 0 and number(area_ratio) >= 0, "Invalid roughness")
    x = radius_m*math.sqrt(math.pi*hz*4e-7*math.pi*sigma)
    if model == "Hammerstad":
        factor = 1+2/math.pi*math.atan(1.4*x*x)
    elif model == "Groisse":
        factor = 1+math.exp(-(1/(2*x))**1.6)
    else:
        require(model == "Huray", "Unknown roughness")
        factor = 1+1.5*area_ratio/(1+1/x+.5/(x*x))
    return sigma/(factor*factor)


def sampled_materials(deck, hz, plies, conductors):
    """One discrete solve per frequency. Never freeze dispersive losses over a PROM band."""
    result = copy.deepcopy(deck)
    driven = result["Solver"]["Driven"]
    driven.update(MinFreq=number(hz)/1e9, MaxFreq=hz/1e9)
    driven.pop("AdaptiveTol", None)
    mats = {tuple(m["Attributes"]): m for m in result["Domains"]["Materials"]}
    for tag, parameters in plies.items():
        mats[(tag,)].update(dielectric(hz, **parameters))
    bc = result["Boundaries"]
    metal = set(bc.get("PEC", {}).get("Attributes", []))
    require(conductors.keys() <= metal and hz > 0, "Unknown metal")
    for tag, parameters in sorted(conductors.items()):
        bc.setdefault("Conductivity", []).append(dict(Attributes=[tag], Conductivity=conductivity(hz, **parameters)))
        metal.remove(tag)
    if metal:
        bc["PEC"] = dict(Attributes=sorted(metal))
    else:
        bc.pop("PEC", None)
    return result


def config(deck, *, tol, max_its, max_elements, memory_mib, adaptive_tol=None):
    require(deck["Problem"]["Type"] == "Driven" and number(tol) > 0 and
            all(type(x) is int and x > 0 for x in (max_elements, max_its, memory_mib)), "Invalid AMR")
    require(max_elements*2048 <= memory_mib*1024**2, "RAM admission denied")
    result = copy.deepcopy(deck)
    # Palace accepts MaxSize (unknowns), not MaxElements. Keep the element cap
    # independently for checking each mesh and enforce RLIMIT_AS at launch.
    result["Model"]["Refinement"] = dict(Tol=tol, MaxIts=max_its, MaxSize=max_elements,
                                         SaveAdaptIterations=True)
    driven = result["Solver"]["Driven"]
    driven.pop("AdaptiveTol", None)
    if adaptive_tol is not None:
        require(0 < number(adaptive_tol) < 1, "Invalid PROM tolerance")
        driven["AdaptiveTol"] = adaptive_tol
    driven["SaveStep"] = 0
    return result


def indicators(folder, max_elements):
    with (folder/"error-indicators.csv").open(newline="") as stream:
        header, *rows = csv.reader(stream)
    i = [v.strip() for v in header].index("Norm")
    require(all(len(row) == len(header) for row in rows), "Incomplete indicators")
    norms = [number(float(row[i])) for row in rows]
    count = json.loads((folder/"palace.json").read_text())["Problem"]["MeshElements"]
    require(norms and min(norms) >= 0 and 0 < count <= max_elements, "Invalid AMR indicators or element cap")
    return count, max(norms)


def column(folder, hz, drive, ports):
    """Read just the requested excitation. Validate the frequency grid before assembly."""
    with (folder/"port-S.csv").open(newline="") as stream:
        header, *rows = csv.reader(stream)
    require("GHz" in header[0] and len(rows) == len(hz), "Invalid frequency grid")
    indices = []
    for i in range(1, ports+1):
        key = f"S[{i}][{drive}]"
        db, = [k for k, name in enumerate(header) if key in name and "dB" in name]
        deg, = [k for k, name in enumerate(header) if key in name and "deg" in name]
        indices.append((db, deg))
    result = []
    previous = 0
    for row, f in zip(rows, hz):
        require(len(row) == len(header), "Incomplete S parameters")
        actual = float(row[0])*1e9
        require(actual > previous and math.isclose(actual, f, rel_tol=5e-9), "Wrong Palace frequency")
        previous = actual
        result.append([cmath.rect(10**(float(row[d])/20), math.radians(float(row[a]))) for d, a in indices])
    return result


def assemble(hz, columns):
    return [(f, [list(row) for row in zip(*(col[k] for col in columns), strict=True)])
            for k, f in enumerate(hz)]


def delta(a, b):
    require(len(a) == len(b) > 0 and all(len(x) == len(a) for x in a+b), "Wrong matrix shape")
    return max(number(abs(x-y)) for row, other in zip(a, b) for x, y in zip(row, other))


def holdouts(samples, training_hz):
    """All local magnitude extrema plus a guard point in each gap between training samples."""
    require(training_hz and all(number(f) > 0 for f in training_hz), "Missing PROM training data")
    chosen = set()
    for (left, a), (f, b), (right, c) in zip(samples, samples[1:], samples[2:]):
        if any((abs(x)-abs(y))*(abs(z)-abs(y)) > 0 for ra, rb, rc in zip(a, b, c)
               for x, y, z in zip(ra, rb, rc)):
            chosen.update([left, f, right])
    # Palace prints sampled frequencies with four significant digits.
    unseen = {f for f, _ in samples if not any(math.isclose(f, t, rel_tol=5e-4) for t in training_hz)}
    require(unseen, "No out-of-sample frequency")
    ordered = sorted(training_hz)
    for a, b in zip(ordered, ordered[1:]):
        gap = [f for f in unseen if a < f < b]
        if gap:
            chosen.add(min(gap, key=lambda f: (abs(f-(a+b)/2), f)))
    # Uniform guards protect featureless regions without solving the entire dense grid.
    guards = sorted(unseen)
    chosen.update(guards[round((len(guards)-1)*k/4)] for k in range(5))
    return sorted(chosen)


def verify(passes, norms, tol, delta_s_max, training_hz=None, discrete=None):
    report = dict(status="unresolved", delta_s=[], indicator_norms=norms)
    try:
        require(0 <= number(delta_s_max) < 1 and 0 < number(tol) and len(passes) == len(norms) >= 2
                and all(number(v) >= 0 for v in norms), "Missing AMR evidence")
        grid = [f for f, _ in passes[0]]
        for k, samples in enumerate(passes):
            require(grid and [f for f, _ in samples] == grid, "Changed grid")
            report.update(em.audit(samples, .001))
            if k:
                report["delta_s"].append(max(delta(a, b) for (_, a), (_, b) in zip(passes[k-1], samples)))
        report["pass_converged"] = [norm <= tol and ds <= delta_s_max
                                    for norm, ds in zip(norms[1:], report["delta_s"])]
        if training_hz is not None:
            required = holdouts(passes[-1], training_hz)
            require(discrete, "Missing independent discrete solves")
            em.audit(discrete, .001)
            reference = dict(discrete)
            predicted = dict(passes[-1])
            require(set(required) <= reference.keys() <= predicted.keys(), "Missing holdouts")
            report["holdouts_hz"] = required
            report["max_holdout_error"] = max(delta(predicted[f], s) for f, s in discrete)
            require(report["max_holdout_error"] <= .005, "PROM holdout mismatch")
        require(report["pass_converged"][-1], "AMR not converged")
        report["status"] = "pass"
    except (ValueError, IndexError, OverflowError) as exc:
        report["diagnostic"] = str(exc)
    return report


def run(root, mesh, decks, hz, *, tol=.01, max_its=3, max_elements=500000, memory_mib=8192,
        adaptive_tol=None, delta_s_max=.01, timeout=300):
    """Run one Palace deck per source, then new non-PROM jobs at extrema and guard points."""
    if not shutil.which("palace"):
        return dict(status="unavailable")
    try:
        root.mkdir(parents=True)
        require(type(memory_mib) is int and memory_mib > 0 and type(max_elements) is int
                and max_elements > 0 and mesh.stat().st_size <= memory_mib*1024**2, "Mesh exceeds RAM cap")
        # Admit ASCII MSH2 (the pinned adapter's format) before launching any solver.
        with mesh.open("rb") as source, (root/"mesh.msh").open("wb") as dest:
            for line in source:
                dest.write(line)
                if line.strip() == b"$Elements":
                    line = source.readline()
                    require(0 < int(line) <= max_elements, "Initial element cap exceeded")
                    dest.write(line)
                    break
            else:
                raise ValueError("Missing MSH2 elements")
            shutil.copyfileobj(source, dest)
        em.write_json(root/"limits.json", dict(MaxElements=max_elements, memory_mib=memory_mib))
        levels, training, references = [], set(), []
        def solve(deck, name):
            em.write_json(root/name, deck)
            return em.invoke(["palace", "-np", "1", name], root, timeout, memory_mib)
        for j, base in enumerate(decks, 1):
            deck = config(base, tol=tol, max_its=max_its, max_elements=max_elements,
                          memory_mib=memory_mib, adaptive_tol=adaptive_tol)
            deck["Problem"]["Output"] = f"out{j}"
            deck["Model"]["Mesh"] = "mesh.msh"
            log = solve(deck, f"drive{j}.json")
            folder = root/f"out{j}"
            steps = sorted(folder.glob("iteration*"), key=lambda p: int(p.name[9:])) + [folder]
            require(len(steps) <= max_its+1 and (not levels or len(steps) == len(levels[0])),
                    "Inconsistent refinement levels")
            data = [(*indicators(p, max_elements), column(p, hz, j, len(decks))) for p in steps]
            require(all(a[0] < b[0] for a, b in zip(data, data[1:])), "Mesh did not refine")
            levels.append(data)
            if adaptive_tol is not None:
                lines = re.findall(r"Sampled frequencies \(GHz\): ([^\n]+)", log)
                require(lines, "Missing PROM trace")
                training.update(float(s)*1e9 for s in lines[-1].split(","))
        passes, norms = [], []
        for level in zip(*levels):
            passes.append(assemble(hz, [row[2] for row in level]))
            norms.append(max(row[1] for row in level))
        require(passes, "Missing excitations")
        if adaptive_tol is not None:
            points = holdouts(passes[-1], sorted(training))
            for k, f in enumerate(points):
                columns = []
                for j, base in enumerate(decks, 1):
                    check = config(base, tol=tol, max_its=max_its, max_elements=max_elements,
                                   memory_mib=memory_mib)
                    output = f"check{k}-{j}"
                    check["Problem"]["Output"] = output
                    check["Model"]["Mesh"] = "mesh.msh"
                    check["Solver"]["Driven"].update(MinFreq=f/1e9, MaxFreq=f/1e9)
                    solve(check, output+".json")
                    require(indicators(root/output, max_elements)[1] <= tol, "Unconverged holdout mesh")
                    columns.append(column(root/output, [f], j, len(decks)))
                references.extend(assemble([f], columns))
        return verify(passes, norms, tol, delta_s_max, sorted(training) if adaptive_tol is not None else None,
                      references)
    except (OSError, ValueError, IndexError, KeyError, OverflowError, subprocess.TimeoutExpired) as exc:
        return dict(status="unresolved", diagnostic=str(exc))


def reference(kind, hz, length_m=.003, dk=4, q=1000, center_hz=1e9):
    """Lossless closed forms for regression. Pair ports are near 1,2 and far 3,4."""
    require(min(map(number, (hz, length_m, dk, q, center_hz))) > 0, "Invalid reference")
    theta = 2*math.pi*hz*length_m/299792458
    if kind == "stub":
        # Narrowband shunt resonator equivalent at the stub's fundamental.
        x = q*(hz/center_hz-center_hz/hz)
        t = 1/(1+1j*x)
        return [[t-1, t], [t, t-1]]
    if kind == "pair":
        even, odd = (cmath.exp(-1j*theta*math.sqrt(e)) for e in (dk, (dk+1)/2))
        t, c = (even+odd)/2, (even-odd)/2
        return [[0, 0, t, c], [0, 0, c, t], [t, c, 0, 0], [c, t, 0, 0]]
    if kind == "microstrip":
        # Quasi-static, width/height = 2, referenced to 50 ohms.
        dk = (dk+1)/2+(dk-1)/(2*math.sqrt(7))
        z = 120*math.pi/(math.sqrt(dk)*(2+1.393+.667*math.log(3.444)))
    else:
        require(kind == "coax", "Unknown reference")
        z = 60*math.log(2.3)/math.sqrt(dk)
    a = theta*math.sqrt(dk)
    b, c = 1j*math.sin(a)*z/50, 1j*math.sin(a)*50/z
    d = 2*math.cos(a)+b+c
    r, t = (b-c)/d, 2/d
    return [[r, t], [t, r]]
