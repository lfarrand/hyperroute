#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline Palace Driven refinement, material sampling and discrete PROM validation."""
import bisect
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


def curved_geo(kind, outer_mm, height_mm, inner_mm=0, *, order=2, circle_points=24):
    """Exact OCC cylinders. The annulus represents a via wall or a coax dielectric."""
    require(kind in ("via", "coax", "enclosure") and 0 <= number(inner_mm) < number(outer_mm)
            and number(height_mm) > 0 and (kind == "enclosure" or inner_mm > 0), "Invalid barrel")
    require(type(order) is int and order in (1, 2) and type(circle_points) is int and circle_points >= 8,
            "Invalid mesh order or circle resolution")
    lines = ['SetFactory("OpenCASCADE");', 'Mesh.MshFileVersion = 2.2;',
             f'Mesh.ElementOrder = {order};', f'Mesh.HighOrderOptimize = {2 if order == 2 else 0};',
             f'Mesh.MinimumCirclePoints = {circle_points};',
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


def mesh_info(mesh, max_elements):
    """Count volume cells in the ASCII MSH2 file that Palace will read."""
    with mesh.open("rb") as source:
        require(next(source).strip() == b"$MeshFormat" and next(source).split()[:2] == [b"2.2", b"0"],
                "Expected ASCII MSH 2.2")
        for line in source:
            if line.strip() == b"$Elements":
                break
        else:
            raise ValueError("Missing MSH2 elements")
        types, count = set(), 0
        for _ in range(int(next(source))):
            kind = int(next(source).split()[1])
            types.add(kind)
            if kind in (4, 11):
                count += 1
                require(count <= max_elements, "Initial element cap exceeded")
        require(count and next(source).strip() == b"$EndElements" and types in ({2, 4}, {9, 11}),
                "Expected triangles and tetrahedra of the same order")
        return count, 2 if 11 in types else 1


def mesh_curved(root, kind, outer_mm, height_mm, inner_mm=0, *, memory_mib=2048, timeout=60,
                order=2, circle_points=24, max_elements=500000):
    """Run Gmsh in a separate process. Use order 1 for the faceted reference."""
    if not shutil.which("gmsh"):
        return dict(status="unavailable")
    try:
        require(all(type(v) is int and v > 0 for v in (memory_mib, max_elements)), "Invalid mesh limits")
        root.mkdir(parents=True)
        geo = curved_geo(kind, outer_mm, height_mm, inner_mm, order=order, circle_points=circle_points)
        (root/"curve.geo").write_bytes(geo.encode())
        em.invoke(["gmsh", "-3", "-nt", "1", "curve.geo", "-o", "mesh.msh"], root, timeout, memory_mib)
        count, actual = mesh_info(root/"mesh.msh", max_elements)
        require(order == actual, "Wrong tetrahedron order")
        return dict(status="pass", elements=count, mesh="mesh.msh", order=actual)
    except (OSError, ValueError, IndexError, StopIteration, subprocess.SubprocessError) as exc:
        return dict(status="unresolved", diagnostic=str(exc))


def dielectric(hz, dk, df, reference_hz, low_hz=None, high_hz=None, model="DjordjevicSarkar",
               *, pole_low_hz=1e3, pole_high_hz=1e13, min_hz=1e6, max_hz=1e11,
               glass_style=0, resin_percent=0):
    """DjordjevicSarkar log-uniform relaxation spectrum, exp(+j omega t)."""
    # Item 650 stores the pole limits and the measured frequency range separately.
    low_hz = pole_low_hz if low_hz is None else low_hz
    high_hz = pole_high_hz if high_hz is None else high_hz
    require(1e6 <= number(min_hz) <= number(hz) <= number(max_hz) <= 1e11
            and min_hz <= number(reference_hz) <= max_hz, "Outside laminate range")
    require(model == "DjordjevicSarkar" and 0 < number(low_hz) < number(reference_hz) < number(high_hz)
            and number(dk) >= 1 and number(df) >= 0, "Invalid dispersion")
    def spectrum(f):
        return cmath.log((high_hz+1j*f)/(low_hz+1j*f))
    ref = spectrum(reference_hz)
    strength = -dk*df/ref.imag
    infinity = dk-strength*ref.real
    require(number(infinity) >= 1, "Nonphysical high-frequency permittivity")
    eps = infinity+strength*spectrum(hz)
    return dict(Permittivity=eps.real, LossTan=-eps.imag/eps.real)


def conductivity(hz, sigma, model=None, radius_m=0, area_ratio=1, *, rms_um=0, radius_um=0):
    """Match the rough/smooth surface resistance ratio via effective conductivity."""
    require(number(hz) > 0 and number(sigma) > 0, "Invalid conductivity")
    if model in (None, "smooth"):
        return sigma
    if model == "hammerstad_bekkadal":
        model, radius_m = "Hammerstad", number(rms_um)*1e-6
        if not radius_m:
            return sigma
    if model == "cannonball_huray":
        model, radius_m = "Huray", number(radius_um)*1e-6
    require(number(radius_m) > 0 and number(area_ratio) >= 0, "Invalid roughness")
    x = radius_m*math.sqrt(math.pi*hz*4e-7*math.pi*sigma)
    if model == "Hammerstad":
        factor = 1+2/math.pi*math.atan(1.4*x*x)
    elif model == "Groisse":
        factor = 1+math.exp(-(1/(2*x))**1.6)
    else:
        require(model == "Huray" and area_ratio > 0, "Invalid roughness model or area ratio")
        factor = 1+1.5*area_ratio/(1+1/x+.5/(x*x))
    effective = sigma/(factor*factor)
    require(number(effective) > 0, "Invalid effective conductivity")
    return effective


def sampled_materials(deck, hz, plies, conductors):
    """One discrete solve per frequency. Never freeze dispersive losses over a PROM band."""
    result = copy.deepcopy(deck)
    driven = result["Solver"]["Driven"]
    driven.update(MinFreq=number(hz)/1e9, MaxFreq=hz/1e9)
    driven.pop("AdaptiveTol", None)
    materials = result["Domains"]["Materials"]
    for tag, parameters in sorted(plies.items()):
        mat, = [m for m in materials if tag in m["Attributes"]]
        if len(mat["Attributes"]) > 1:
            mat["Attributes"].remove(tag)
            mat = dict(mat, Attributes=[tag])
            materials.append(mat)
        mat.update(dielectric(hz, **parameters))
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
    # Palace counts unknowns in MaxSize. Check the element limit separately.
    # The launcher sets RLIMIT_AS for the single rank.
    result["Model"]["Refinement"] = dict(Tol=tol, MaxIts=max_its, MaxSize=max_elements,
                                         Nonconformal=True, SaveAdaptIterations=True)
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
    require(norms and min(norms) >= 0 and type(count) is int and 0 < count <= max_elements, "Invalid AMR indicators or element cap")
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


def holdouts(samples, training_hz, seeds=()):
    """Check extrema, known resonances and guards between PROM samples."""
    grid = [f for f, _ in samples]
    require(grid and training_hz and all(number(t) > 0 and grid[0]*(1-5e-4) <= t <= grid[-1]*(1+5e-4)
                                        for t in training_hz), "Missing or invalid PROM training data")
    # Palace prints four significant digits. Exclude every possible match.
    unseen = [f for f in grid if not any(math.isclose(f, t, rel_tol=5e-4) for t in training_hz)]
    require(unseen, "No out-of-sample frequency")
    chosen = set(seeds)
    require(chosen.issubset(unseen), "Resonance seed must be outside the training set and on the grid")
    # Track the last nonzero slope for each entry. Include both edges of a flat peak.
    turns = set()
    slopes = {}
    for (left, a), (right, b) in zip(samples, samples[1:]):
        for i, (ra, rb) in enumerate(zip(a, b)):
            for j, (x, y) in enumerate(zip(ra, rb)):
                slope = abs(y)-abs(x)
                if slope:
                    previous, start = slopes.get((i, j), (0, left))
                    if previous*slope < 0:
                        turns.update((start, left))
                    slopes[i, j] = slope, right
    for f in turns:
        # A trained peak still needs independent points on its flanks.
        lo = bisect.bisect_left(unseen, f)
        hi = bisect.bisect_right(unseen, f)
        chosen.update(unseen[max(0, lo-1):hi+1])
    ordered = sorted(training_hz)
    for a, b in zip(ordered, ordered[1:]):
        gap = [f for f in unseen if a < f < b]
        if gap:
            chosen.add(min(gap, key=lambda f: (abs(f-(a+b)/2), f)))
    chosen.update(unseen[round((len(unseen)-1)*k/4)] for k in range(5))
    return sorted(chosen)


def audit(samples, ports):
    require(ports and samples and all(len(s) == ports and all(len(row) == ports for row in s)
                                      for _, s in samples), "Wrong S matrix shape")
    return em.audit(samples, .001)


def verify(passes, norms, tol, delta_s_max, training_hz=None, discrete=None, *, seeds=()):
    report = dict(status="unresolved", delta_s=[], indicator_norms=norms)
    try:
        require(0 <= number(delta_s_max) < 1 and 0 < number(tol) and len(passes) == len(norms) >= 2
                and all(number(v) >= 0 for v in norms), "Missing AMR evidence")
        grid = [f for f, _ in passes[0]]
        require(grid and grid[0] > 0, "Missing positive frequencies")
        ports = len(passes[0][0][1])
        for k, samples in enumerate(passes):
            require([f for f, _ in samples] == grid, "Changed grid")
            for key, value in audit(samples, ports).items():
                report[key] = max(report.get(key, 0), value)
            if k:
                report["delta_s"].append(max(delta(a, b) for (_, a), (_, b) in zip(passes[k-1], samples)))
        report["pass_converged"] = [norm <= tol and ds <= delta_s_max
                                    for norm, ds in zip(norms[1:], report["delta_s"])]
        require(report["pass_converged"][-1], "AMR not converged")
        if training_hz is not None or discrete is not None or seeds:
            required = holdouts(passes[-1], training_hz, seeds)
            require(discrete, "Missing independent discrete solves")
            audit(discrete, ports)
            reference = dict(discrete)
            predicted = dict(passes[-1])
            require(set(required) <= reference.keys() <= predicted.keys(), "Missing holdouts")
            report["holdouts_hz"] = required
            report["max_holdout_error"] = max(delta(predicted[f], s) for f, s in discrete)
            require(report["max_holdout_error"] <= .005, "PROM holdout mismatch")
        report["status"] = "pass"
    except (ValueError, IndexError, ArithmeticError, TypeError) as exc:
        report["diagnostic"] = str(exc)
    return report


def common_deck(decks):
    """Use independent excitation indices on one mesh for every column."""
    result = None
    for j, base in enumerate(decks, 1):
        deck = copy.deepcopy(base)
        deck["Problem"].pop("Output", None)
        ports = deck["Boundaries"].get("LumpedPort", [])
        if ports or len(decks) > 1:
            require([p["Index"] for p in ports] == list(range(1, len(decks)+1))
                    and [p["Index"] for p in ports if p["Excitation"]] == [j],
                    "Expected one ordered lumped port drive per deck")
            for p in ports:
                p["Excitation"] = p["Index"]
        require(result is None or deck == result, "Drive decks differ outside the excitation")
        result = deck
    return result


def sweep(root, decks, hz, prefix, limits, timeout, delta_s_max, adaptive_tol=None):
    """Solve all drives on each mesh and check the complete matrix at each step."""
    deck = config(common_deck(decks), **limits, adaptive_tol=adaptive_tol)
    name = prefix+"1"
    output = "out1" if prefix == "drive" else name
    deck["Problem"]["Output"] = output
    deck["Model"]["Mesh"] = "mesh.msh"
    if len(hz) == 1:
        deck["Solver"]["Driven"].update(MinFreq=hz[0]/1e9, MaxFreq=hz[0]/1e9)
    em.write_json(root/(name+".json"), deck)
    log = em.invoke(["palace", "-np", "1", name+".json"], root, timeout, limits["memory_mib"])
    folder = root/output
    steps = sorted(folder.glob("iteration*"), key=lambda p: int(p.name[9:]))
    require(len(steps) <= limits["max_its"] and all(p.name == f"iteration{i}" for i, p in enumerate(steps, 1)),
            "Inconsistent refinement levels")
    passes, norms, elements = [], [], []
    ports = len(decks)
    for path in steps+[folder]:
        count, norm = indicators(path, limits["max_elements"])
        require(not elements or count > elements[-1], "Mesh did not refine")
        elements.append(count)
        norms.append(norm)
        passes.append(assemble(hz, [column(path, hz, j, ports) for j in range(1, ports+1)]))
    report = verify(passes, norms, limits["tol"], delta_s_max)
    report["elements"] = elements
    training = set()
    if adaptive_tol is not None:
        # Palace wraps long traces after a comma. Keep every drive on the final mesh.
        log = re.sub(r",\n[ \t]+(?=\d)", ", ", log)
        lines = re.findall(r"Sampled frequencies \(GHz\): ([^\n]+)", log)
        require(len(lines) == ports*len(passes), "Missing PROM trace")
        training.update(float(s)*1e9 for line in lines[-ports:] for s in line.split(","))
    return report, passes, sorted(training)


def run(root, mesh, decks, hz, *, tol=.01, max_its=3, max_elements=500000, memory_mib=8192,
        adaptive_tol=None, delta_s_max=.01, timeout=300, plies=None, conductors=None, seeds=()):
    """Run all sources on one adaptive mesh. Use independent solves for PROM holdouts.

    Set plies and conductors by Palace attribute for frequency-specific discrete jobs.
    Use seeds for known resonances that a smooth PROM prediction could hide.
    """
    if not shutil.which("palace"):
        return dict(status="unavailable")
    try:
        require(decks and hz and number(hz[0]) > 0 and all(number(b) > a for a, b in zip(hz, hz[1:])),
                "Missing drives or invalid grid")
        require(all(type(x) is int and x > 0 for x in (memory_mib, max_elements, max_its))
                and mesh.stat().st_size <= memory_mib*1024**2, "Invalid limits or mesh exceeds RAM cap")
        require(not seeds or adaptive_tol is not None, "Resonance seeds require PROM")
        require(not (plies or conductors) or adaptive_tol is None, "Sampled materials require discrete solves")
        root.mkdir(parents=True)
        shutil.copyfile(mesh, root/"mesh.msh")
        cells, order = mesh_info(root/"mesh.msh", max_elements)
        # One nonconforming isotropic split has eight children. Bound the worst case
        # before launch because Palace checks its unknown count only between passes.
        allowed = 0
        while allowed < max_its and cells <= max_elements//8:
            allowed += 1
            cells *= 8
        require(allowed, "Element cap cannot admit one refinement")
        limits = dict(tol=tol, max_its=allowed, max_elements=max_elements, memory_mib=memory_mib)
        em.write_json(root/"limits.json", limits)
        if order == 2:
            decks = copy.deepcopy(decks)
            for deck in decks:
                deck["Model"]["RemoveCurvature"] = False
                deck["Solver"]["Order"] = max(2, deck["Solver"].get("Order", 1))
        if plies or conductors:
            jobs = []
            for k, f in enumerate(hz):
                sampled = [sampled_materials(d, f, plies or {}, conductors or {}) for d in decks]
                check, _, _ = sweep(root, sampled, [f], f"sample{k}-", limits, timeout, delta_s_max)
                jobs.append(dict(hz=f, **check))
                if check["status"] != "pass":
                    return dict(status="unresolved", samples=jobs, diagnostic=check["diagnostic"])
            return dict(status="pass", samples=jobs)
        report, passes, training = sweep(root, decks, hz, "drive", limits, timeout, delta_s_max, adaptive_tol)
        if adaptive_tol is None or report["status"] != "pass":
            return report
        references, checks = [], []
        for k, f in enumerate(holdouts(passes[-1], training, seeds)):
            check, levels, _ = sweep(root, decks, [f], f"check{k}-", limits, timeout, delta_s_max)
            checks.append(dict(hz=f, **check))
            if check["status"] != "pass":
                return dict(status="unresolved", diagnostic="Holdout: "+check["diagnostic"], checks=checks)
            references.extend(levels[-1])
        result = verify(passes, report["indicator_norms"], tol, delta_s_max, training, references, seeds=seeds)
        result.update(elements=report["elements"], training_hz=training, checks=checks)
        return result
    except (OSError, ValueError, IndexError, KeyError, ArithmeticError, TypeError,
            StopIteration, subprocess.SubprocessError) as exc:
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
