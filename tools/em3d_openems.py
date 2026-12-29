#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Run two local openEMS grids from a version 1 EM cutout. See docs/ARCHITECTURE.md."""

import argparse
import cmath
import hashlib
import json
import math
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time


def require(condition, message):
    if not condition:
        raise ValueError(message)


def save(path, data):
    path.write_bytes((json.dumps(data, sort_keys=True, allow_nan=False, indent=2) + "\n").encode())


def outline(at, size, angle, radius):
    """Use eight chords per quadrant for a pad or the round ends of a track."""
    a, b = (v / 2 for v in size)
    require(0 <= radius <= min(a, b) and min(a, b) > 0, "invalid copper dimensions")
    turn = cmath.rect(1, -math.radians(angle))
    points = []
    for i, (sx, sy) in enumerate(((1, 1), (-1, 1), (-1, -1), (1, -1))):
        center = complex(sx * (a - radius), sy * (b - radius))
        for j in range(9 if radius else 1):
            p = turn * (center + cmath.rect(radius, (8 * i + j) * math.pi / 16))
            point = [round(at[0] + p.real, 5), round(at[1] + p.imag, 5)]
            if not points or point != points[-1]:
                points.append(point)
    return points[:-1] if points[0] == points[-1] else points


def clip_polygon(points, box):
    for face, limit in enumerate(box):
        axis = face % 2
        result = []
        for a, b in zip(points[-1:] + points, points):
            x, y = a[axis], b[axis]
            if min(x, y) < limit < max(x, y):
                p = list(a)
                p[axis] = limit
                p[1-axis] += (limit - x) / (y - x) * (b[1-axis] - a[1-axis])
                result.append(p)
            inside = y >= limit if face < 2 else y <= limit
            if inside:
                result.append(b)
        points = result
    return points


def geometry(cut):
    require((cut["schema"], cut["schema_version"], cut["units"], cut["y_axis"]) ==
            ("kr.em3d.cutout", 1, "nm", "down"), "expected kr.em3d.cutout v1 in nm, y down")
    request, box = cut["request"], cut["clip_nm"]
    x0, y0, x1, y1 = box
    air = request["boundary_padding_nm"]
    require(x1 > x0 and y1 > y0 and air > 0, "need a box and positive air padding")
    axes = [{x0, x1, x0-air, x1+air}, {y0, y1, y0-air, y1+air}, {-air, 0}]
    layers, plies, shapes, pads = {}, [], [], []
    z = 0
    for ply in cut["stackup"]:
        if "copper" in ply:
            end = z + ply["thickness_nm"]
            require(ply["copper"] not in layers, "duplicate copper layer")
            layers[ply["copper"]] = [z, end]
        else:
            end = z + ply["height_nm"]
            require(ply["dk"] >= 1 and ply["df"] >= 0, "invalid dielectric")
            plies.append(dict(start=[x0, y0, z], stop=[x1, y1, end], dk=ply["dk"], df=ply["df"]))
            axes[2].add((z + end) / 2)
        require(end > z, "invalid stackup thickness")
        axes[2].add(end)
        z = end
    require(len(layers) >= 2 and plies, "incomplete stackup")
    axes[2].add(z + air)

    def polygon(points, layer, zone=False):
        points = clip_polygon(points, box)
        if len(points) < 3:
            return
        shapes.append(dict(points=points, z=layers[layer]))
        for axis, values in zip(axes, zip(*points)):
            axis.update(values if zone else [min(values), max(values)])

    def cylinder(at, radius, span, hole=False):
        for i, value in enumerate(at):
            require(box[i] <= value-radius and value+radius <= box[i+2], "clipped hole or via")
            axes[i].update([value-radius, value, value+radius])
        shapes.append(dict(at=at, radius=radius, z=span, hole=hole))

    require(len(set(cut["included"])) == len(cut["included"]), "duplicate geometry index")
    for index in cut["included"]:
        require(0 <= index < len(cut["geometry"]), "bad geometry index")
        g = cut["geometry"][index]
        kind = g["kind"]
        if kind == "zone":
            require(g["fills"], "missing zone fill")
            for fill in g["fills"]:
                require(len(fill["points"]) >= 3, "invalid zone fill")
                polygon(fill["points"], fill["layer"], True)
        elif kind == "segment":
            p, q = complex(*g["start"]), complex(*g["end"])
            w = g["width_nm"]
            center = (p + q) / 2
            polygon(outline([center.real, center.imag], [abs(q-p)+w, w],
                            -math.degrees(cmath.phase(q-p)), w/2), g["layer"])
        elif kind in ("pad", "via"):
            at, names = g["at"], g["layers"]
            if kind == "via":
                drill = g["drill_nm"]
                require(g["diameter_nm"] > drill > 0 and len(names) >= 2, "invalid via")
                for name in names:
                    cylinder(at, g["diameter_nm"]/2, layers[name])
            else:
                drill, dy = g["drill"]
                require(drill >= 0, "invalid drill")
                require(drill == dy and g["offset"] == [0, 0], "slot or offset pad unsupported")
                if g["type"] != "np_thru_hole":
                    size = g["size"]
                    radius = {"rect": 0, "roundrect": g["corner_ratio"], "circle": .5, "oval": .5}
                    points = outline(at, size, g["rotation_deg"], min(size)*radius[g["shape"]])
                    for name in names:
                        polygon(points, name)
                    pads.append((g, points))
            if drill:
                span = [0, z]
                if kind == "via":
                    span = [min(layers[n][0] for n in names), max(layers[n][1] for n in names)]
                if kind == "via" or g["type"] == "thru_hole":
                    plating = request["plating_nm"]
                    require(plating and plating > 0, "missing plating")
                    cylinder(at, drill/2 + plating, span)
                cylinder(at, drill/2, span, True)
        else:
            raise ValueError(f"unsupported copper: {kind}")

    def terminal(t):
        matches = [(g, pts) for g, pts in pads if g["pad"] == t["pad"]
                   and g["net"] == t["net"] and t["layer"] in g["layers"]]
        require(len(matches) == 1, "missing or ambiguous terminal")
        g, pts = matches[0]
        require(x0 <= g["at"][0] <= x1 and y0 <= g["at"][1] <= y1, "terminal outside cutout")
        require(not any(g["drill"]) and g["rotation_deg"] % 90 == 0, "need axis-aligned solid launch pads")
        span = layers[t["layer"]]
        return [*g["at"], span[0]], [*zip(*pts), span]

    ports = []
    for port in request["ports"]:
        name = port["name"]
        require(isinstance(name, str) and name.strip() and all(p["name"] != name for p in ports),
                "invalid port name")
        require(port["signal"]["net"] != port["return"]["net"], "invalid return")
        start, a = terminal(port["return"])
        stop, b = terminal(port["signal"])
        directions = [i for i in range(3) if start[i] != stop[i]]
        require(len(directions) == 1, "need a Cartesian port")
        d = directions[0]
        forward = start[d] < stop[d]
        start[d] = max(a[d]) if forward else min(a[d])
        stop[d] = min(b[d]) if forward else max(b[d])
        require(start[d] < stop[d] if forward else start[d] > stop[d], "overlapping terminals")
        for axis, lo, hi in zip(axes, start, stop):
            axis.update([lo, hi])
        # Resolve the transverse launch even when the pitch exceeds its width.
        for i in range(2):
            if i != d:
                quarter = min(max(a[i])-min(a[i]), max(b[i])-min(b[i])) / 4
                for sign in (-1, 1):
                    for offset in (quarter, 2.5*quarter):
                        line = start[i] + sign*offset
                        if box[i] < line < box[i+2]:
                            axes[i].add(line)
        ports.append(dict(name=name, start=start, stop=stop, direction="xyz"[d], ohm=50))
    require(ports, "missing ports")
    return dict(plies=plies, shapes=shapes, ports=ports), axes


def grade(knots, pitch, limit):
    """Keep each interface. Halve cells at edges and limit adjacent widths to 2:1."""
    edges = sorted(knots)
    grid = [edges[0]]
    for a, b in zip(edges, edges[1:]):
        # Leave air between the four absorbing layers and the model.
        n = math.ceil((b-a) / pitch)
        if a == edges[0] or b == edges[-1]:
            n = max(n, 5)
        require(len(grid)+n+2*(n > 1) <= limit, "mesh exceeds cell or memory cap")
        step = (b-a)/n
        if n > 1:
            grid.append(a + step/2)
        grid.extend(a + i*step for i in range(1, n))
        if n > 1:
            grid.append(b - step/2)
        grid.append(b)
    while True:
        require(len(grid) <= limit, "graded mesh exceeds cell or memory cap")
        widths = [b-a for a, b in zip(grid, grid[1:])]
        require(min(widths) > 0, "degenerate cell")
        finer = [grid[0]]
        for i, w in enumerate(widths):
            if w > 2.000001 * min(widths[max(0, i-1):i+2]):
                finer.append(grid[i] + w/2)
            finer.append(grid[i+1])
        if len(finer) == len(grid):
            return grid
        grid = finer


def mesh(axes, pitch, max_cells, max_mib):
    cells, lines = 1, []
    # Budget fields, material coefficients, and solver scratch storage per cell.
    cap = min(max_cells, max_mib * 2**20 // 256)
    # openEMS counts one field site per grid line on each axis, including
    # the outer boundary. Reserve space for the remaining axes before grading.
    lower = math.prod(max(len(a), 1+math.ceil((max(a)-min(a))/pitch)) for a in axes)
    require(lower <= cap, f"mesh needs at least {lower} cells, cell or memory cap allows {cap}")
    for i, axis in enumerate(axes):
        remaining = math.prod(len(a) for a in axes[i+1:])
        grid = grade(axis, pitch, cap // (cells * remaining))
        cells *= len(grid)
        lines.append(grid)
    widths = [min(b-a for a, b in zip(g, g[1:])) * 1e-9 for g in lines]
    dt = .95 / (299792458 * math.sqrt(sum(w**-2 for w in widths)))
    return lines, dict(elements=cells, invalid_elements=0, cells_xyz=[len(g) for g in lines],
                       estimated_bytes=cells*256, estimated_dt_s=dt, pitch_nm=pitch)


# Only the generated child process loads the solver and its libraries.
SCRIPT = '''from importlib.metadata import version as package_version
from pathlib import Path
import json
import sys
try:
    import numpy as np
    from CSXCAD import ContinuousStructure
    import openEMS
    from openEMS import openEMS as Solver
except (ImportError, OSError) as error:
    print(error, file=sys.stderr)
    sys.exit(3)

version = "openEMS " + (getattr(openEMS, "__version__", None) or package_version("openEMS"))
if sys.argv[1] == "probe":
    print(version)
    sys.exit(0)

drive = int(sys.argv[1])
job = json.loads(Path("model.json").read_bytes())
pulse = job["pulse"]
fdtd = Solver(NrTS=job["steps"], EndCriteria=job["end_criteria"]["final"])
fdtd.SetGaussExcite(pulse["f0_hz"], pulse["fc_hz"])
fdtd.SetBoundaryCond(["PML_4"] * 6)
csx = ContinuousStructure()
fdtd.SetCSX(csx)
grid = csx.GetGrid()
grid.SetDeltaUnit(1e-9)
for axis, lines in zip("xyz", job["lines_nm"]):
    grid.AddLine(axis, np.array(lines, dtype=float))
for i, p in enumerate(job["plies"]):
    mat = csx.AddMaterial("ply" + str(i))
    conductivity = 2*np.pi*job["frequencies_hz"][-1]/2 * 8.8541878128e-12*p["dk"]*p["df"]
    mat.SetMaterialProperty(epsilon=p["dk"], kappa=conductivity)
    mat.AddBox(p["start"], p["stop"], priority=1)
metal = csx.AddMetal("copper")
air = csx.AddMaterial("drill") if any(g.get("hole") for g in job["shapes"]) else None
for g in job["shapes"]:
    top, bottom = g["z"]
    if "points" in g:
        metal.AddLinPoly(np.array(g["points"], dtype=float).T, 2, top, bottom-top, priority=5)
    else:
        material = air if g["hole"] else metal
        material.AddCylinder([*g["at"], top], [*g["at"], bottom], g["radius"],
                             priority=10 if g["hole"] else 5)
ports = []
for i, p in enumerate(job["ports"]):
    ports.append(fdtd.AddLumpedPort(i+1, p["ohm"], p["start"], p["stop"], p["direction"],
                                    excite=int(i == drive), priority=6))
folder = str(Path("drive-" + str(drive)).resolve())
if sys.argv[2] == "write":
    for name, limit in job["end_criteria"].items():
        fdtd.SetEndCriteria(limit)
        if not fdtd.Write2XML(str(Path(folder) / (name + ".xml"))):
            raise RuntimeError("could not write solver input")
    sys.exit(0)
freq = np.array(job["frequencies_hz"])
for port in ports:
    port.CalcPort(str(Path(folder) / "final"), freq, ref_impedance=50)
waves = []
for port in ports:
    wave = port.uf_ref / ports[drive].uf_inc
    waves.append([[float(v.real), float(v.imag)] for v in wave])
Path("waves-" + str(drive) + ".json").write_text(json.dumps(dict(
    solver_version=version, drive=drive, ports=job["ports"], frequencies_hz=freq.tolist(),
    s=waves), allow_nan=False), encoding="utf-8")
'''


def endpoint(log, level, threads):
    """Read the fixed-step total field energy. Progress lines depend on host load."""
    size = re.search(r"FDTD simulation size: (\d+)x(\d+)x(\d+) --> (\S+) FDTD cells", log)
    require(size and list(map(int, size.groups()[:3])) == level["cells_xyz"] and
            math.isclose(float(size[4]), level["elements"], rel_tol=1e-5), "solver grid changed")
    dt = re.search(r"FDTD timestep is: (\S+) s", log)
    require(dt and 0 < float(dt[1]) < math.inf, "invalid solver timestep")
    require(level.setdefault("dt_s", float(dt[1])) == float(dt[1]), "solver timestep changed")
    count = re.search(r"fixed number of threads:\s*(\d+)", log)
    require(count and int(count[1]) == threads, "solver thread count changed")
    version = re.search(r"openEMS .*? -- version (\S+)", log)
    require(version, "missing binary version")
    require(level.setdefault("binary_version", version[1]) == version[1], "binary version changed")
    pulse = re.search(r"Excitation signal length is:\s*(\d+) timesteps", log)
    stop = re.search(r"RunFDTD: end-criteria of -\S+dB reached after (\d+) timesteps \(-([\d.eE+-]+)dB\)", log)
    require(pulse and stop and "Exact-endcriteria:" in log, "missing fixed-step energy endpoint")
    require(int(stop[1]) >= int(pulse[1]) > 0, "energy endpoint precedes pulse end")
    # openEMS prints two decimal places after its first progress message.
    decay = round(float(stop[2]), 2)
    require(math.isfinite(decay) and decay >= 0, "invalid energy endpoint")
    return dict(pulse_steps=int(pulse[1]), step=int(stop[1]), decay_db=decay)


def energy(readings, limit):
    """Compare two post-drive energies on the same grid, relative to the pulse peak."""
    first, last = readings
    require(first["pulse_steps"] == last["pulse_steps"] and first["step"] < last["step"],
            "unordered energy samples")
    samples = [10**(-r["decay_db"]/10) for r in readings]
    require(all(math.isfinite(x) and 0 < x <= 1 for x in samples), "invalid post-drive energy")
    require(samples[-1] <= samples[0], "post-drive energy rose")
    # Allow for half a displayed unit of rounding in each endpoint.
    upper = samples[-1]/samples[0] * 10**(.01/10)
    require(upper <= limit, f"end-energy fraction upper bound {upper} > {limit}")
    return samples


def spectral_bound(s):
    """Item 559 one-sided complex Jacobi rotations with residual row sums."""
    rows = [row[:] for row in s]
    for _ in range(64):
        rotated = False
        bound = [0.] * len(s)
        for i in range(len(s)):
            bound[i] += sum(abs(r[i])**2 for r in rows)
            for j in range(i+1, len(s)):
                x, y = (sum(abs(r[k])**2 for r in rows) for k in (i, j))
                dot = sum(r[i].conjugate()*r[j] for r in rows)
                mag = abs(dot)
                bound[i] += mag
                bound[j] += mag
                if mag <= sys.float_info.epsilon * max(1., x, y):
                    continue
                tau = (y-x)/(2*mag)
                t = math.copysign(1, tau)/(abs(tau) + math.hypot(1, tau))
                c = 1/math.hypot(1, t)
                sn = c*t*dot/mag
                for row in rows:
                    a, b = row[i], row[j]
                    row[i], row[j] = c*a-sn.conjugate()*b, sn*a+c*b
                rotated = True
        if not rotated:
            return math.sqrt(max(bound))
    raise ValueError("no converged singular value bound")


def impedance(s):
    """Solve (I-S) Z = 50 (I+S) for equal real port references."""
    n = len(s)
    a = [[(i == j)-v for j, v in enumerate(row)] +
         [50*((i == j)+v) for j, v in enumerate(row)] for i, row in enumerate(s)]
    for i in range(n):
        k = max(range(i, n), key=lambda k: abs(a[k][i]))
        a[i], a[k] = a[k], a[i]
        require(abs(a[i][i]) > 1e-14, "singular impedance conversion")
        a[i] = [v/a[i][i] for v in a[i]]
        for j in range(n):
            if j != i:
                a[j] = [v-a[j][i]*b for v, b in zip(a[j], a[i])]
    return [row[n:] for row in a]


def tdr(reflections, df):
    """Integrate the real inverse DFT of Sii to get a band-limited step response."""
    length = 2*len(reflections)+1
    rho = 0.
    profile = []
    for i in range(length):
        ac = sum((v * cmath.rect(1, math.tau*i*k/length)).real
                 for k, v in enumerate(reflections, 1))
        rho += (reflections[0].real + 2*ac)/length
        require(abs(1-rho) > 1e-14, "singular TDR impedance")
        profile.append([i/(length*df), 50*(1+rho)/(1-rho)])
    return profile


def extract(folder, job, matrices, level, tol, want_tdr):
    n = len(job["ports"])
    ports = range(n)
    samples = []
    touchstone = ["# Hz S RI R 50"]
    sigma = reciprocity = 0.
    for hz, s in zip(job["frequencies_hz"], matrices):
        require(all(math.isfinite(abs(v)) and abs(v) <= 2 for row in s for v in row),
                "invalid or active S parameter")
        sigma = max(sigma, spectral_bound(s))
        reciprocity = max(reciprocity, max(abs(s[i][j]-s[j][i]) for i in ports for j in ports))
        require(sigma <= 1+tol, f"{hz} Hz: passivity failed, spectral bound {sigma} > {1+tol}")
        require(reciprocity <= tol, f"{hz} Hz: reciprocity error {reciprocity} > {tol}")
        z = impedance(s)
        samples.append(dict(hz=hz, r_ohm=[[v.real for v in row] for row in z],
                            x_ohm=[[v.imag for v in row] for row in z],
                            l_h=[[v.imag/(math.tau*hz) for v in row] for row in z],
                            return_loss_db=[-20*math.log10(abs(s[i][i])) if s[i][i] else None
                                            for i in ports]))
        # Touchstone 1.0 uses column order only for two ports. Wrap after four pairs.
        rows = [[s[0][0], s[1][0], s[0][1], s[1][1]]] if n == 2 else s
        for i, row in enumerate(rows):
            for j in range(0, len(row), 4):
                prefix = str(hz) if i == j == 0 else ""
                touchstone.append(prefix+"".join(f" {v.real:.17g} {v.imag:.17g}" for v in row[j:j+4]))
    dc = min(samples[0]["r_ohm"][i][i] for i in ports)
    require(dc >= 0, "negative low-frequency resistance")
    # Use the peak matched-load input impedance of port 1 on this frequency grid.
    require(all(abs(1 - s[0][0]) > 1e-14 for s in matrices), "singular input impedance")
    metric = max(abs(50*(1+s[0][0])/(1-s[0][0])) for s in matrices)
    level.update(metric=metric, min_dc_resistance_ohm=dc, max_sigma_upper=sigma,
                 max_reciprocity_error=reciprocity, touchstone=f"ports.s{n}p", rl="rl.json")
    (folder / level["touchstone"]).write_bytes(("\n".join(touchstone)+"\n").encode())
    common = dict(schema_version=1, ports=job["ports"], cutout_sha256=job["cutout_sha256"])
    save(folder / "rl.json", dict(common, schema="kr.em3d.rl", samples=samples))
    if want_tdr:
        profiles = [tdr([s[i][i] for s in matrices], job["frequencies_hz"][0]) for i in ports]
        level["tdr"] = "tdr.json"
        save(folder / "tdr.json", dict(common, schema="kr.em3d.tdr", dc="real first bin",
                                       time_s_impedance_ohm=profiles))


def solve(folder, job, level, args, version, executable):
    start = time.monotonic()
    n = len(job["ports"])
    grid = job["frequencies_hz"]
    matrices = [[[0j]*n for _ in range(n)] for _ in grid]
    traces = []
    level["energy_endpoints"] = []
    for drive in range(n):
        directory = folder / f"drive-{drive}"
        directory.mkdir()
        deadline = time.monotonic() + args.timeout

        def execute(cmd, cwd, log):
            proc = subprocess.run(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                  timeout=deadline-time.monotonic())
            (directory / log).write_bytes(proc.stdout)
            output = proc.stdout.decode(errors="replace")
            require(proc.returncode == 0, f"drive {drive} {log} failed: {output[-1200:]}")
            return output

        script = [args.python, "solve.py", str(drive)]
        execute([*script, "write"], folder, "write.log")
        readings = []
        for name in ("reference", "final"):
            work = directory / name
            work.mkdir()
            cmd = [executable, str(directory / (name+".xml")), f"--numThreads={args.threads}", "--exact-endcriteria"]
            log = execute(cmd, work, name+".log")
            readings.append(endpoint(log, level, args.threads))
        level["energy_endpoints"].append(readings)
        traces.append(energy(readings, args.end_energy))
        execute([*script, "read"], folder, "read.log")
        data = json.loads((folder / f"waves-{drive}.json").read_bytes())
        require(data["solver_version"] == version, "solver version changed")
        require(data["drive"] == drive and data["ports"] == job["ports"], "port order or reference changed")
        require(data["frequencies_hz"] == grid, "frequency grid changed")
        waves = data["s"]
        require(len(waves) == n and all(len(row) == len(grid) for row in waves), "wrong S dimensions")
        for i, row in enumerate(waves):
            for matrix, pair in zip(matrices, row):
                real, imag = pair
                matrix[i][drive] = complex(real, imag)
    level.update(solver_version=version, threads=args.threads, runtime_s=time.monotonic()-start, energy=traces,
                 end_energy_fraction=max(t[-1]/t[0] for t in traces))
    extract(folder, job, matrices, level, args.scattering_tolerance, args.tdr)


def run(args):
    folder = args.output.resolve()
    folder.mkdir(parents=True, exist_ok=True)
    require(not any(folder.iterdir()), "output folder must be empty")
    report = dict(schema="kr.em3d.openems", schema_version=1, verdict="unresolved",
                  solver="openEMS", license="GPL-3.0", isolation="subprocess", diagnostics=[],
                  metric="peak matched-load |Zin| (ohm), first port", relative_delta=None)
    stage = "cutout"
    try:
        require(0 <= args.scattering_tolerance < 1 and 0 < args.end_energy < 1 and args.end_energy * .06 > 0 and
                math.isfinite(args.relative_tolerance) and args.relative_tolerance >= 0,
                "invalid verification limits")
        require(min(args.max_cells, args.max_mib, args.pitch_nm, args.threads, args.steps,
                    args.timeout, args.bandwidth_hz) > 0 and 2 <= args.bins <= 1024, "invalid run limits")
        raw = args.cutout.read_bytes()
        cut = json.loads(raw)
        # Reject NaN and overflow before any input enters the run manifest.
        json.dumps(cut, allow_nan=False)
        model, axes = geometry(cut)
        digest = hashlib.sha256(raw).hexdigest()
        (folder / "cutout.json").write_bytes(raw)
        freqs = [args.bandwidth_hz*i/args.bins for i in range(1, args.bins+1)]
        # Keep the measurement band inside the pulse spectrum. The short
        # drive also leaves a useful reference after the source switches off.
        pulse = dict(type="Gaussian", f0_hz=0, fc_hz=2.5*args.bandwidth_hz)
        report.update(cutout_sha256=digest, pulse=pulse, boundary="PML_4", threads=args.threads, steps=args.steps,
                      max_cells=args.max_cells, max_mib=args.max_mib, ports=model["ports"],
                      relative_tolerance=args.relative_tolerance, scattering_tolerance=args.scattering_tolerance,
                      max_end_energy_fraction=args.end_energy, frequencies_hz=freqs)
        # A short replay gives a post-pulse reference. Leave margin for the
        # discrete interval between energy checks and rounded dB readings.
        criteria = dict(reference=.4, final=args.end_energy * .06)
        report["end_criteria"] = criteria
        jobs = {}
        for stage, pitch in (("coarse", args.pitch_nm), ("fine", args.pitch_nm/2)):
            lines, level = mesh(axes, pitch, args.max_cells, args.max_mib)
            air = cut["request"]["boundary_padding_nm"]
            for axis in lines:
                require(axis[4] < axis[0]+air and axis[-5] > axis[-1]-air,
                        "need more than four air cells on each face for PML")
            report[stage] = level
            job = dict(model, lines_nm=lines, threads=args.threads, pulse=pulse, frequencies_hz=freqs,
                       cutout_sha256=digest, steps=args.steps, end_criteria=criteria)
            jobs[stage] = job
            (folder / stage).mkdir()
            save(folder / stage / "model.json", job)
            (folder / stage / "solve.py").write_bytes(SCRIPT.encode())
        require(report["fine"]["elements"] > report["coarse"]["elements"], "fine mesh did not grow")
        if args.prepare:
            report["verdict"] = "prepared"
            return report
        stage = "probe"
        report["executable"] = shutil.which("openEMS")
        if not report["executable"]:
            report["verdict"] = "unavailable"
            raise ValueError("openEMS not found on PATH")
        report["executable"] = str(Path(report["executable"]).resolve())
        probe = subprocess.run([args.python, "solve.py", "probe"], cwd=folder / "coarse",
                               capture_output=True, timeout=args.timeout)
        if probe.returncode:
            if probe.returncode == 3:
                report["verdict"] = "unavailable"
            raise ValueError(probe.stderr.decode(errors="replace").strip() or "bindings failed to load")
        lines = probe.stdout.decode().strip().splitlines()
        require(lines, "missing solver version")
        version = lines[-1]
        require(version.startswith("openEMS ") and version[8:].strip(), "missing solver version")
        report["solver_version"] = version
        for stage, job in jobs.items():
            solve(folder / stage, job, report[stage], args, version, report["executable"])
        stage = "refinement"
        require(report["fine"]["binary_version"] == report["coarse"]["binary_version"],
                "binary version changed between meshes")
        a, b = report["coarse"]["metric"], report["fine"]["metric"]
        require(math.isfinite(a) and math.isfinite(b) and (a == b or b != 0), "undefined relative delta")
        delta = 0 if a == b else abs(a-b)/abs(b)
        require(math.isfinite(delta), "non-finite relative delta")
        report["relative_delta"] = delta
        require(delta <= args.relative_tolerance, f"relative delta {delta} > {args.relative_tolerance}")
        report["verdict"] = "pass"
    except (ValueError, TypeError, KeyError, IndexError, ArithmeticError, OSError,
            subprocess.TimeoutExpired) as error:
        if stage == "probe" and isinstance(error, OSError):
            report["verdict"] = "unavailable"
        report["diagnostics"].append(f"{stage}: {error}")
    finally:
        save(folder / "run.json", report)
    return report


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cutout", type=Path)
    parser.add_argument("output", type=Path, help="New or empty run folder")
    parser.add_argument("--em-solver", choices=["openems"], default="openems")
    parser.add_argument("--python", default=sys.executable, help="Local Python with openEMS and CSXCAD")
    parser.add_argument("--prepare", action="store_true", help="Write both grids and scripts only")
    parser.add_argument("--tdr", action="store_true")
    parser.add_argument("--max-cells", type=int, default=8_000_000)
    parser.add_argument("--max-mib", type=int, default=2048)
    parser.add_argument("--pitch-nm", type=int, default=800_000)
    parser.add_argument("--threads", type=int, default=1)
    parser.add_argument("--steps", type=int, default=100_000)
    parser.add_argument("--timeout", type=int, default=1800, help="Seconds per drive")
    parser.add_argument("--bandwidth-hz", type=int, default=10_000_000_000)
    parser.add_argument("--bins", type=int, default=64)
    parser.add_argument("--end-energy", type=float, default=1e-5)
    parser.add_argument("--scattering-tolerance", type=float, default=.01)
    parser.add_argument("--relative-tolerance", type=float, default=.05)
    args = parser.parse_args(argv)
    try:
        report = run(args)
    except (OSError, ValueError) as error:
        parser.error(str(error))
    print(json.dumps(report, sort_keys=True, allow_nan=False))
    return 0 if report["verdict"] in ("pass", "prepared") else 2


if __name__ == "__main__":
    sys.exit(main())
