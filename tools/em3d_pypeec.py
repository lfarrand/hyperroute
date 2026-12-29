#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Extract conductor impedance and current density with an offline PyPEEC worker.

Use a version 1 cutout and a separate JSON analysis request. See item 562 in
docs/ARCHITECTURE.md for units, limits and the required domain declarations.
"""

from __future__ import annotations

import argparse
import cmath
import json
import math
import os
from pathlib import Path
import subprocess
import sys
import tempfile

import kicad_noswig as pcb


class Escalate(ValueError):
    """This question needs a full-wave solver."""


def positive(x):
    if type(x) not in (float, int) or not math.isfinite(x) or x <= 0:
        raise ValueError("expected a positive finite number")
    return x


def included(cutout):
    seen = set()
    for i in cutout["included"]:
        if type(i) is not int or not 0 <= i < len(cutout["geometry"]):
            raise ValueError("invalid included index")
        if i in seen:
            raise ValueError("duplicate included index")
        seen.add(i)
        yield cutout["geometry"][i]


def track_points(g):
    if g["kind"] == "arc":
        return pcb._arc_points_nm(g["start"], g["mid"], g["end"])
    return [g["start"], g["end"]]


def bounds(cutout, analysis):
    if not isinstance(analysis, dict):
        raise ValueError("expected an analysis object")
    if (cutout["schema"], cutout["schema_version"], cutout["units"], cutout["y_axis"]) != (
            "kr.em3d.cutout", 1, "nm", "down"):
        raise ValueError("expected kr.em3d.cutout version 1 in nm")
    flags = {"radiation", "capacitive", "displacement_dominates"}
    for flag in sorted(flags):
        if analysis.get(flag) is not False:
            raise Escalate(f"{flag} must be explicitly false")
    unknown = analysis.keys() - flags - {"frequencies_hz", "path_length_nm", "xy_nm", "z_nm",
                                        "rho_ohm_m", "bridges"}
    if unknown:
        raise ValueError(f"unknown analysis fields: {sorted(unknown)}")
    if not isinstance(analysis["frequencies_hz"], list):
        raise ValueError("expected an array of frequencies")
    frequencies = [positive(f) for f in analysis["frequencies_hz"]]
    if not frequencies or sorted(set(frequencies)) != frequencies:
        raise ValueError("give strictly increasing frequencies in Hz")
    x0, y0, x1, y1 = cutout["clip_nm"]
    stack = cutout["stackup"]
    constants = [positive(p["dk"]) for p in stack if "dielectric" in p]
    if not constants or min(constants) < 1:
        raise ValueError("invalid dielectric constant")
    dk = max(constants)
    height = sum(positive(p["thickness_nm"] if "copper" in p else p["height_nm"]) for p in stack)
    diagonal = math.hypot(positive(x1 - x0), positive(y1 - y0), height)
    # Count all branches on each net, including the full length of a track
    # across the clip. A folded line must not pass on its diagonal alone.
    lengths = {}
    for g in included(cutout):
        if g["kind"] in ("segment", "arc"):
            points = track_points(g)
            distance = sum(math.dist(a, b) for a, b in zip(points, points[1:]))
            lengths[g["net"]] = lengths.get(g["net"], 0) + distance
    length = max(diagonal, positive(analysis["path_length_nm"]), *lengths.values())
    limit = 299792458e9 / (20 * frequencies[-1] * math.sqrt(dk))
    if not math.isfinite(limit):
        raise ValueError("frequency outside the numeric range")
    if length > limit:
        raise Escalate(f"{length:g} nm exceeds lambda/20 ({limit:g} nm)")
    return {"length_nm": length, "lambda_over_20_nm": limit, "max_dk": dk}


def nm_to_m(value):
    # Match item 307's millimeter-to-meter rounding. A one-ulp change on
    # a voxel center can add a whole row of copper during rasterization.
    return (value / 1e6) * 1e-3


def polygon(layers, points):
    return {"shape_layer": layers, "shape_operation": "add", "shape_type": "polygon",
            "shape_data": {"buffer": 0.0, "coord_holes": [],
                           "coord_shell": [[nm_to_m(x), nm_to_m(y)] for x, y in points]}}


def square(at, half_width):
    x, y = at
    return [(x + i * half_width, y + j * half_width) for i, j in ((-1, -1), (1, -1), (1, 1), (-1, 1))]


def geometry(cutout, analysis):
    xy, dz = positive(analysis["xy_nm"]), positive(analysis["z_nm"])
    x0, y0, x1, y1 = cutout["clip_nm"]
    plies = []
    layers = {}
    warnings = set()
    for i, p in enumerate(reversed(cutout["stackup"])):
        if "copper" in p:
            if p["copper"] in layers:
                raise ValueError("duplicate copper layer")
            layers[p["copper"]] = i
            thickness = p["thickness_nm"]
        else:
            thickness = p["height_nm"]
        count = round(thickness / dz)
        if count < 1:
            raise ValueError("z_nm is too large for the stackup")
        if count * dz != thickness:
            warnings.add("Ply thickness rounded to the nearest z cell.")
        plies.append({"n_layer": count, "tag_layer": f"z{i}"})

    def tags(names):
        return [plies[layers[name]]["tag_layer"] for name in names]

    copper = []
    pads = []
    holes = []
    for g in included(cutout):
        kind = g["kind"]
        if kind == "zone":
            for fill in g["fills"]:
                copper.append(polygon(tags([fill["layer"]]), fill["points"]))
        elif kind in ("segment", "arc"):
            points = track_points(g)
            for a, b in zip(points, points[1:]):
                outline = pcb._capsule_polygon_nm(a, b, positive(g["width_nm"]) / 2)
                copper.append(polygon(tags([g["layer"]]), outline))
        elif kind == "pad":
            if any(g["drill"]) or any(g["offset"]):
                raise ValueError("drilled or offset pads need a separate hole mesh")
            w, h = map(positive, g["size"])
            if g["shape"] in ("circle", "oval"):
                outline = pcb._oval_local_nm(w, h)
            elif g["shape"] in ("rect", "roundrect"):
                ratio = g["corner_ratio"] if g["shape"] == "roundrect" else 0
                outline = pcb._roundrect_local_nm(w, h, ratio)
            else:
                raise ValueError("unsupported pad shape")
            world = pcb._transform_local_pts_nm(outline, *g["at"], g["rotation_deg"])
            copper.append(polygon(tags(g["layers"]), world))
            pads.append(g)
        elif kind == "via":
            indices = {layers[name] for name in g["layers"]}
            if len(indices) < 2:
                raise ValueError("expected at least two distinct via layers")
            lo, hi = min(indices), max(indices)
            span = [p["tag_layer"] for p in plies[lo:hi + 1]]
            drill = positive(g["drill_nm"])
            diameter = positive(g["diameter_nm"])
            if diameter <= drill:
                raise ValueError("via diameter must exceed drill diameter")
            wall = positive(cutout["request"]["plating_nm"])
            if xy > wall:
                # Item 307 used one solid cell through the stack for each via.
                if xy < drill:
                    raise ValueError("resolve the via wall or use the coarse one-cell model")
                copper.append(polygon(span, square(g["at"], 0.45 * xy)))
                warnings.add("Solid one-cell via model. Refine xy_nm to resolve plating.")
            else:
                outer = pcb._circle_polygon_nm(*g["at"], drill / 2 + wall)
                hole = pcb._circle_polygon_nm(*g["at"], drill / 2)
                copper.append(polygon(span, outer))
                ring = pcb._circle_polygon_nm(*g["at"], diameter / 2)
                copper.append(polygon(tags(g["layers"]), ring))
                # Cut through every overlapping fill, pad and track.
                holes.append(dict(polygon(span, hole), shape_operation="sub"))
        else:
            raise ValueError(f"unsupported geometry: {kind}")
    for bridge in analysis.get("bridges", []):
        copper.append(polygon(tags([bridge["layer"]]), bridge["points"]))
    copper.extend(holes)

    shapes = {"copper": copper}
    terminals = {}
    pairs = []
    ports = cutout["request"]["ports"]
    if not ports or len({p["name"] for p in ports}) != len(ports):
        raise ValueError("expected distinct ports")
    for port in ports:
        pair = []
        for side in ("signal", "return"):
            t = port[side]
            matches = [p for p in pads if p["pad"] == t["pad"] and p["net"] == t["net"]
                       and t["layer"] in p["layers"]]
            if len(matches) != 1:
                raise ValueError(f"missing or ambiguous {side} pad")
            pad = matches[0]
            if xy > min(pad["size"]):
                raise ValueError("xy_nm exceeds a terminal pad dimension")
            key = (t["layer"], *pad["at"])
            if key not in terminals:
                name = f"t{len(terminals)}"
                terminals[key] = name
                shapes[name] = [polygon(tags([t["layer"]]), square(pad["at"], 0.45 * xy))]
            pair.append(terminals[key])
        if pair[0] == pair[1] or port["signal"]["net"] == port["return"]["net"]:
            raise ValueError("invalid return")
        pairs.append(pair)
    param = {"dx": nm_to_m(xy), "dy": nm_to_m(xy), "dz": nm_to_m(dz), "cz": 0.0,
             "simplify": 1e-6, "construct": None, "xy_min": [nm_to_m(x0), nm_to_m(y0)],
             "xy_max": [nm_to_m(x1), nm_to_m(y1)]}
    mesh = {
        "mesh_type": "shape",
        "data_voxelize": {"param": param, "layer_stack": plies, "geometry_shape": shapes},
        "data_point": {"check_cloud": True, "filter_cloud": True, "pts_cloud": []},
        "data_resampling": {"use_reduce": False, "use_resample": False, "resampling_factor": [1, 1, 1]},
        "data_conflict": {"resolve_rules": True, "resolve_random": False, "conflict_rules": [
            {"domain_resolve": ["copper"], "domain_keep": [t]} for t in terminals.values()]},
        "data_integrity": {"check_integrity": True, "domain_connected": {
            f"p{i}": {"domain_group": [[a], [b]], "connected": True} for i, (a, b) in enumerate(pairs)},
            "domain_adjacent": {
                f"p{i}": {"domain_group": [[a], [b]], "connected": False} for i, (a, b) in enumerate(pairs)}},
    }
    return mesh, pairs, sorted(warnings)


def problem(pairs, drive, analysis):
    src, sink = pairs[drive]
    names = list(dict.fromkeys(t for pair in pairs for t in pair))
    definitions = {}
    values = {}
    for name in names:
        # Ground only the driven return. Grounding the other returns would
        # short them together and corrupt mutual impedance.
        if name == sink:
            kind = "voltage"
            values[name] = {"V_re": 0.0, "V_im": 0.0, "Z_re": 1e-6, "Z_im": 0.0}
        else:
            kind = "current"
            values[name] = {"I_re": float(name == src), "I_im": 0.0,
                            "Y_re": 1e-6 if name == src else 1e-12, "Y_im": 0.0}
        definitions[name] = {"domain_list": [name], "source_type": kind, "var_type": "lumped"}
    material = {"cu": {"rho_re": positive(analysis["rho_ohm_m"]), "rho_im": 0.0}}
    return {
        "material_def": {"cu": {"domain_list": ["copper", *names], "material_type": "electric",
                                "orientation_type": "isotropic", "var_type": "lumped"}},
        "source_def": definitions,
        "sweep_solver": {f"f{i}": {"init": None, "param": {
            "freq": hz, "material_val": material, "source_val": values}}
            for i, hz in enumerate(analysis["frequencies_hz"])},
    }


# PyPEEC 5.8 requires both coupling configurations, even for direct solves.
ITERATION = {"solver": "gmres", "rel_tol": 1e-6, "abs_tol": 1e-12, "n_inner": 20, "n_outer": 20}
TOLERANCE = {
    "parallel_sweep": {"n_jobs": 0, "n_threads": None},
    "integral_simplify": 20.0,
    "biot_savart": "face",
    "dense_options": {"method": "fft", "split": True, "fft_options": {
        "library": "SciPy", "scipy_worker": 1, "fftw_thread": 1, "fftw_cache": True,
        "fftw_timeout": 100.0, "fftw_byte_align": 16}},
    "factorization_options": {"schur": True, "library": "SuperLU",
                              "pyamg_options": {"tol": 1e-6, "solver": "root", "krylov": None},
                              "pardiso_options": {"thread_pardiso": 1, "thread_mkl": 1}},
    "condition_options": {"check": False, "tolerance_electric": 1e15, "tolerance_magnetic": 1e15,
                          "norm_options": {"t_accuracy": 2, "n_iter_max": 25}},
    "solver_options": {
        "coupling": "direct",
        "status_options": {"ignore_status": False, "ignore_res": True, "rel_tol": 1e-3, "abs_tol": 1e-9},
        "power_options": {"stop": True, "n_min": 4, "n_cmp": 3, "rel_tol": 1e-4, "abs_tol": 1e-10},
        "direct_options": ITERATION,
        "segregated_options": {"rel_tol": 1e-6, "abs_tol": 1e-12, "n_min": 2, "n_max": 20,
                               "relax_electric": 1.0, "relax_magnetic": 1.0,
                               "iter_electric_options": ITERATION, "iter_magnetic_options": ITERATION},
    },
}


def write(path, data):
    path.write_bytes((json.dumps(data, allow_nan=False, separators=(",", ":")) + "\n").encode())


def read(path):
    return json.loads(path.read_bytes())


def overlay(init, sweep, current):
    """Return the norm of the complex conductor current density per ampere."""
    vectors = sweep["field_values"]["J_c"]
    if isinstance(vectors, dict):
        vectors = vectors["var"]
    indices = init["idx_vc"]
    if len(indices) != len(vectors) or not len(indices):
        raise ValueError("current density does not cover the conductor mesh")
    n = [positive(int(v)) for v in init["n"]]
    d = [positive(float(v)) for v in init["d"]]
    c = list(map(float, init["c"]))
    origin = [c[i] - 0.5 * (n[i] - 1) * d[i] for i in range(3)]
    cells = []
    for index, vector in zip(indices, vectors):
        if len(vector) != 3 or not 0 <= index < math.prod(n):
            raise ValueError("invalid conductor voxel")
        cells.append([int(index), math.hypot(*(abs(j / current) for j in vector))])
    cells.sort()
    if any(a[0] == b[0] for a, b in zip(cells, cells[1:])):
        raise ValueError("duplicate conductor voxel")
    return {"unit": "A/m^2", "drive_A": 1.0, "scale": [0.0, max(v for _, v in cells)],
            "n": n, "pitch_m": d, "first_center_m": origin, "index_order": "x-fastest",
            "y_axis": "down", "cells": cells}


def solve_files(folder, solver):
    """Only the child process sees the optional solver and its array objects."""
    voxel = solver.run_mesher_data(read(folder / "geometry.json"))
    tolerance = read(folder / "tolerance.json")
    pairs = read(folder / "pairs.json")
    drives = []
    for drive, (src, _) in enumerate(pairs):
        deck = read(folder / f"problem-{drive}.json")
        solution = solver.run_solver_data(voxel, deck, tolerance)
        if not solution["status"]:
            raise ValueError("PyPEEC did not converge")
        if solution["data_sweep"].keys() != deck["sweep_solver"].keys():
            raise ValueError("unexpected PyPEEC sweep keys")
        samples = []
        for key, case in deck["sweep_solver"].items():
            sweep = solution["data_sweep"][key]
            if sweep["freq"] != case["param"]["freq"]:
                raise ValueError("unexpected PyPEEC frequency")
            values = sweep["source_values"]
            current = complex(values[src]["I"])
            if not cmath.isfinite(current) or current == 0:
                raise ValueError("invalid drive current")
            column = []
            for a, b in pairs:
                z = complex(values[a]["V"] - values[b]["V"]) / current
                column.append([z.real, z.imag])
            samples.append({"hz": case["param"]["freq"], "z": column,
                            "overlay": overlay(solution["data_init"], sweep, current)})
        drives.append(samples)
    write(folder / "response.json", drives)


def matrices(drives, hz, index, ports):
    count = len(ports)
    if len(drives) != count:
        raise ValueError("wrong number of drive cases")
    cases = [drive[index] for drive in drives]
    if any(case["hz"] != hz or len(case["z"]) != count for case in cases):
        raise ValueError("wrong frequency or port count")
    z = [[complex(*case["z"][row]) for case in cases] for row in range(count)]
    resistance = [[v.real for v in row] for row in z]
    inductance = [[v.imag / (math.tau * hz) for v in row] for row in z]
    diag = [positive(row[i]) for i, row in enumerate(inductance)]
    if any(row[i] < 0 for i, row in enumerate(resistance)):
        raise ValueError("negative driving resistance")
    coupling = [[v / (math.sqrt(diag[i]) * math.sqrt(diag[j])) if i != j else 1.0
                 for j, v in enumerate(row)]
                for i, row in enumerate(inductance)]
    if any(not math.isfinite(v) for matrix in (resistance, inductance, coupling)
           for row in matrix for v in row):
        raise ValueError("non-finite matrix entry")
    return {"frequency_hz": hz, "R_ohm": resistance, "L_H": inductance, "K": coupling,
            "overlays": [{"drive": port["name"], "frequency_hz": hz, **case["overlay"]}
                         for port, case in zip(ports, cases)]}


def extract(cutout, analysis, folder, python=sys.executable):
    report = {"schema": "kr.em3d.pypeec", "schema_version": 1}
    try:
        report["bounds"] = bounds(cutout, analysis)
        mesh, pairs, warnings = geometry(cutout, analysis)
        folder.mkdir(parents=True, exist_ok=True)
        write(folder / "geometry.json", mesh)
        write(folder / "tolerance.json", TOLERANCE)
        write(folder / "pairs.json", pairs)
        for i in range(len(pairs)):
            write(folder / f"problem-{i}.json", problem(pairs, i, analysis))
        response = folder / "response.json"
        response.unlink(missing_ok=True)
        try:
            child = subprocess.run([python, str(Path(__file__).resolve()), "--worker", str(folder)],
                                   env=dict(os.environ, OPENBLAS_NUM_THREADS="1", MKL_NUM_THREADS="1",
                                            OMP_NUM_THREADS="1"),
                                   capture_output=True, timeout=1800)
        except FileNotFoundError:
            return dict(report, status="unavailable", reason="solver Python executable not found")
        if child.returncode:
            reason = child.stderr.decode(errors="replace").strip()
            return dict(report, status="unavailable" if child.returncode == 3 else "unresolved", reason=reason)
        drives = read(response)
        frequencies = analysis["frequencies_hz"]
        if any(len(drive) != len(frequencies) for drive in drives):
            raise ValueError("wrong sweep sample count")
        ports = cutout["request"]["ports"]
        samples = [matrices(drives, hz, i, ports) for i, hz in enumerate(frequencies)]
        return dict(report, status="extracted", ports=ports, samples=samples, warnings=warnings,
                    board_sha256=cutout["board_sha256"], request_sha256=cutout["request_sha256"])
    except Escalate as exc:
        return dict(report, status="escalate", solvers=["palace", "openems"], reason=str(exc))
    except (ValueError, KeyError, TypeError, IndexError, ArithmeticError, OSError, subprocess.TimeoutExpired) as exc:
        return dict(report, status="unresolved", reason=str(exc))


def main(argv):
    if argv[:1] == ["--worker"]:
        try:
            import pypeec
        except ModuleNotFoundError as exc:
            if exc.name != "pypeec":
                raise
            print("PyPEEC is not installed in the solver interpreter", file=sys.stderr)
            return 3
        solve_files(Path(argv[1]), pypeec)
        return 0
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--em-solver", choices=["pypeec"], default="pypeec")
    parser.add_argument("cutout", type=Path)
    parser.add_argument("analysis", type=Path)
    parser.add_argument("--python", default=sys.executable, help="local Python with PyPEEC")
    parser.add_argument("--work-dir", type=Path, help="keep the solver input files here")
    args = parser.parse_args(argv)
    try:
        with tempfile.TemporaryDirectory() as tmp:
            result = extract(read(args.cutout), read(args.analysis), args.work_dir or Path(tmp), args.python)
    except (ValueError, OSError) as exc:
        result = {"schema": "kr.em3d.pypeec", "schema_version": 1,
                  "status": "unresolved", "reason": str(exc)}
    print(json.dumps(result, allow_nan=False))
    return 0 if result["status"] == "extracted" else 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
