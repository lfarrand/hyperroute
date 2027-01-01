#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2027 Lee Farrand
"""Run one prepare_floquet request on a Gmsh 2.2 ASCII mesh in metres."""

import argparse
import cmath
import csv
import itertools
import json
import math
from pathlib import Path
import shutil
import subprocess
import tempfile


def require(condition, message):
    if not condition:
        raise ValueError(message)


def mesh_faces(text):
    lines = text.splitlines()
    require(lines[:3] == ["$MeshFormat", "2.2 0 8", "$EndMeshFormat"], "Use Gmsh 2.2 ASCII")

    def records(section):
        require(lines.count("$" + section) == 1, "Missing or repeated mesh section")
        i = lines.index("$" + section) + 1
        end = lines.index("$End" + section)
        require(end - i - 1 == int(lines[i]), "Wrong mesh record count")
        return lines[i + 1:end]

    nodes, faces = {}, {}
    for line in records("Nodes"):
        index, x, y, z = line.split()
        point = tuple(map(float, (x, y, z)))
        require(int(index) not in nodes and all(map(math.isfinite, point)), "Invalid mesh node")
        nodes[int(index)] = point
    for line in records("Elements"):
        _, kind, count, *data = map(int, line.split())
        require(kind in (1, 2, 3, 4, 5, 15), "Use linear tetrahedra or hexahedra")
        if kind in (2, 3):
            ids = data[count:]
            require(count >= 1 and len(ids) == len(set(ids)) == kind + 1, "Invalid face")
            for triple in itertools.combinations(ids, 3):
                a, b, c = (nodes[i] for i in triple)
                require(any((b[i] - a[i]) * (c[j] - a[j]) != (c[i] - a[i]) * (b[j] - a[j])
                            for i, j in ((0, 1), (1, 2), (2, 0))), "Degenerate face")
            faces.setdefault(data[0], []).append(ids)
    return nodes, faces


def match_faces(nodes, donor, receiver, shift):
    """Find a bijection by translation. Reject ambiguous or split nodes."""
    tol = math.hypot(*shift) * 1e-12

    def bucket(point):
        return tuple(math.floor(x / tol) for x in point)

    target = set(itertools.chain.from_iterable(receiver))
    bins = {}
    for index in target:
        bins.setdefault(bucket(nodes[index]), []).append(index)
    mapping = {}
    for index in set(itertools.chain.from_iterable(donor)):
        point = tuple(x + dx for x, dx in zip(nodes[index], shift))
        nearby = itertools.product(*(range(i - 1, i + 2) for i in bucket(point)))
        matches = [j for key in nearby for j in bins.get(key, ()) if math.dist(point, nodes[j]) <= tol]
        require(len(matches) == 1, "Unmatched periodic node")
        mapping[index] = matches[0]
    require(len(mapping) == len(target) and set(mapping.values()) == target, "Split periodic node")

    def edges(face):
        # Keep the edge connections of a quadrilateral even if the winding changes.
        return frozenset(tuple(sorted((x, y))) for x, y in zip(face, face[1:] + face[:1]))

    translated = {edges([mapping[i] for i in face]) for face in donor}
    actual = {edges(face) for face in receiver}
    require(translated == actual and len(translated) == len(donor) == len(receiver),
            "Periodic meshes differ or contain duplicate facets")


def configuration(fragment, mesh, domains, pec=()):
    """Validate the same mesh bytes that Palace will read."""
    boundaries = json.loads(fragment)["Boundaries"]
    periodic = boundaries["Periodic"]
    first, second = periodic["BoundaryPairs"]
    dx, y, z = first["Translation"]
    offset, dy, height = second["Translation"]
    kx, ky, kz = periodic["FloquetWaveVector"]
    ghz = periodic["FloquetReferenceFrequency"]
    require(dx > 0 and dy > 0 and ghz > 0 and y == z == height == kz == 0 and
            all(map(math.isfinite, (dx, dy, offset, ghz, kx, ky))), "Invalid lattice or scan")
    top, bottom = boundaries["FloquetPort"]
    order = top["MaxOrder"]
    require(top["Index"] == 1 and bottom["Index"] == 2 and top["Excitation"] is True and
            not bottom.get("Excitation") and top["IncidentPolarization"] in ("TE", "TM", "RHC", "LHC")
            and type(order) is int and 0 <= order <= 64 and order == bottom["MaxOrder"],
            "Invalid Floquet ports")
    nodes, faces = mesh_faces(mesh)
    top_id, = top["Attributes"]
    bottom_id, = bottom["Attributes"]
    labels = [top_id, bottom_id]
    for pair in (first, second):
        require(set(pair) == {"DonorAttributes", "ReceiverAttributes", "Translation"},
                "Use only a translation for periodic faces")
        donor, = pair["DonorAttributes"]
        receiver, = pair["ReceiverAttributes"]
        labels.extend((donor, receiver))
        match_faces(nodes, faces[donor], faces[receiver], pair["Translation"])
    require(len(set(labels)) == len(labels) == 6 and min(labels) > 0 and
            set(labels).issubset(faces) and not set(labels).intersection(pec), "Invalid boundary labels")
    if pec:
        boundaries["PEC"] = {"Attributes": list(pec)}
    return {"Problem": {"Type": "Driven", "Output": "out"},
            "Model": {"Mesh": "cell.msh", "L0": 1.0}, "Domains": domains,
            "Boundaries": boundaries,
            # Resolve the fields more accurately than the outgoing power check.
            "Solver": {"Order": 2, "Linear": {"Tol": 1e-11, "MaxIts": 300, "MaxSize": 100},
                       "Driven": {"Samples": [{"Type": "Point", "Freq": [ghz]}]}}}


def read_ports(stream, boundaries):
    header, row = csv.reader(stream)
    labels = [field.strip() for field in header]
    require(len(labels) == len(set(labels)) == len(row) and labels[0] == "f (GHz)",
            "Invalid Palace columns")
    values = dict(zip(labels, row))
    periodic = boundaries["Periodic"]
    ghz = periodic["FloquetReferenceFrequency"]
    require(math.isclose(float(row[0]), ghz, rel_tol=5e-9), "Wrong Palace frequency")
    k = math.tau * ghz * 1e9 / 299792458
    kx, ky, _ = periodic["FloquetWaveVector"]
    first, second = periodic["BoundaryPairs"]
    dx = first["Translation"][0]
    offset, dy, _ = second["Translation"]
    top = boundaries["FloquetPort"][0]
    limit = top["MaxOrder"]
    basis = ("TE", "TM") if top["IncidentPolarization"] in ("TE", "TM") else ("RHC", "LHC")
    waves = []
    power = 0.
    for m, n in itertools.product(range(-limit, limit + 1), repeat=2):
        gx = math.tau * m / dx
        gy = (math.tau * n - gx * offset) / dy
        if k*k - (kx + gx)**2 - (ky + gy)**2 <= 1e-12 * k*k:
            require(m or n, "Grazing excitation")
            continue  # Palace reports NaN for closed orders. Do not normalize them.
        for pol in basis:
            parts = []
            for port in (1, 2):
                # Palace uses G - k_t. HyperRoute uses k_t + G.
                key = f"S[P{port}({-m};{-n}){pol}][1]"
                db = float(values[f"|{key}| (dB)"])
                deg = float(values[f"arg({key}) (deg.)"])
                require(db < 1 and math.isfinite(deg), "Invalid propagating wave")
                wave = cmath.rect(10 ** (db / 20), math.radians(deg))
                # Opposite port normals reverse the oblique TE basis in Palace.
                # Use the same transverse electric field direction at both ports.
                if port == 2 and pol == "TE" and (kx + gx or ky + gy):
                    wave = -wave
                power += abs(wave)**2
                parts.extend((wave.real, wave.imag))
            waves.append((m, n, pol, *parts))
    require(power <= 1 + 1e-8, "Nonpassive Floquet response")
    return waves, power


def run(fragment, mesh, domains, palace="palace", pec=()):
    config = configuration(fragment, mesh, domains, pec)
    binary = shutil.which(palace)
    if not binary:
        return {"status": "unavailable", "reason": "Palace executable not found"}
    with tempfile.TemporaryDirectory() as directory:
        folder = Path(directory)
        (folder / "cell.msh").write_text(mesh, encoding="ascii", newline="\n")
        (folder / "cell.json").write_text(json.dumps(config, allow_nan=False), encoding="ascii")
        proc = subprocess.run([str(Path(binary).resolve()), "cell.json"], cwd=folder, check=True,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=1800)
        # Palace can write a complete table and exit with code zero after a failed solve.
        require(b"did not converge" not in proc.stdout.lower(), "Palace did not converge")
        with (folder / "out/port-floquet-S.csv").open(newline="") as stream:
            waves, power = read_ports(stream, config["Boundaries"])
    return {"status": "ok", "outgoing_power": power, "waves": waves}


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("request", type=Path, help="Use FloquetRequest.palace_json")
    parser.add_argument("mesh", type=Path)
    parser.add_argument("domains", type=Path, help="Use the Palace Domains object")
    parser.add_argument("--pec", type=int, nargs="+", default=[])
    parser.add_argument("--palace", default="palace")
    parser.add_argument("--waves", type=Path, help="Write the input for read_floquet_waves")
    args = parser.parse_args(argv)
    try:
        fragment = args.request.read_text().strip()
        result = run(fragment, args.mesh.read_text(), json.loads(args.domains.read_text()),
                     args.palace, args.pec)
        if args.waves and result["status"] == "ok":
            with args.waves.open("w", newline="\n") as out:
                print(fragment, file=out)
                for wave in result["waves"]:
                    print(*wave, file=out)
    except (ValueError, OSError, KeyError, IndexError, TypeError, ArithmeticError,
            csv.Error, subprocess.SubprocessError) as exc:
        result = {"status": "error", "reason": str(exc)}
    print(json.dumps(result, allow_nan=False))
    return {"ok": 0, "unavailable": 2, "error": 1}[result["status"]]


if __name__ == "__main__":
    raise SystemExit(main())
