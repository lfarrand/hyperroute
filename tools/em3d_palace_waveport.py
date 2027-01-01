#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2027 Lee Farrand
"""Extract Palace modes from the exterior triangles of a layered mesh."""
import argparse
import cmath
import csv
import itertools
import json
import math
from pathlib import Path
import shutil
import subprocess

import em3d_palace as em
from em3d_palace import number, require
from em3d_palace_eigenmode import table


def check_mesh(mesh, faces, materials):
    """Check the actual aperture in the ASCII MSH 2.2 file before the solve."""
    domains = {attr for material in materials for attr in material["Attributes"]}
    nodes, triangles, owners = {}, {}, {}
    with mesh.open() as stream:
        require(stream.readline().strip() == "$MeshFormat" and stream.readline().split() == ["2.2", "0", "8"]
                and stream.readline().strip() == "$EndMeshFormat" and stream.readline().strip() == "$Nodes",
                "Expected a layered MSH 2.2 mesh in mm")
        for _ in range(int(stream.readline())):
            index, x, y, z = stream.readline().split()
            coords = [number(float(d)) * em.MM for d in (x, y, z)]
            require(int(index) not in nodes and all(abs(d - round(d)) < .001 for d in coords),
                    "Invalid node on the nm grid")
            nodes[int(index)] = tuple(map(round, coords))
        require(stream.readline().strip() == "$EndNodes" and stream.readline().strip() == "$Elements",
                "Missing elements")
        # Mesh::msh writes the surface triangles before the tetrahedra.
        volume = False
        for _ in range(int(stream.readline())):
            _, kind, count, tag, _, *ids = map(int, stream.readline().split())
            require(count == 2 and kind in (2, 4) and len(set(ids)) == len(ids) == (3 if kind == 2 else 4),
                    "Expected triangles and tetrahedra")
            if kind == 2:
                key = tuple(sorted(ids))
                require(not volume and key not in owners, "Duplicate or late surface triangle")
                triangles.setdefault(tag, []).append(key)
                owners[key] = []
            else:
                volume = True
                for key in itertools.combinations(sorted(ids), 3):
                    if key in owners:
                        owners[key].append(tag)
        require(stream.readline().strip() == "$EndElements", "Incomplete mesh")
    for face in faces:
        lo, hi = face["low_nm"], face["high_nm"]
        k, = [i for i in range(3) if lo[i] == hi[i]]
        u, v = (k+1) % 3, (k+2) % 3
        w, h = hi[u]-lo[u], hi[v]-lo[v]
        require(w >= 5*face["trace_width_nm"] > 0 and h >= 5*face["substrate_height_nm"] > 0,
                "Truncated aperture. The minimum size is 5W by 5H")
        require(lo[k] in (min(p[k] for p in nodes.values()), max(p[k] for p in nodes.values())),
                "The port must be on an external cutout face")
        tag, = face["Solver"]["BoundaryMode"]["Attributes"]
        area2, edges = 0, set()
        for key in triangles.get(tag, []):
            a, b, c = (nodes[i] for i in key)
            require(len(owners[key]) == 1 and owners[key][0] in domains,
                    "Each port triangle needs one adjacent tetrahedron with a material")
            require(all(lo[d] <= p[d] <= hi[d] for d in range(3) for p in (a, b, c)),
                    "Port triangle is outside the aperture")
            area = abs((b[u]-a[u])*(c[v]-a[v]) - (b[v]-a[v])*(c[u]-a[u]))
            require(area > 0, "Degenerate port triangle")
            area2 += area
            edges.update(itertools.combinations(key, 2))
        require(area2 == 2*w*h, "Truncated or incomplete port mesh")
        for attr in face["Boundaries"]["WavePort"][0]["PolarityAttributes"]:
            require(any(edge in edges for tri in triangles.get(attr, [])
                        for edge in itertools.combinations(tri, 2)), "Missing polarity edge")


def decks(job, *, curved=False):
    """Build one boundary solve per frequency and face, then one drive per channel."""
    faces, hz = job["faces"], job["hz"]
    require(faces and hz and all(number(f) > 0 for f in hz) and hz == sorted(set(hz)),
            "Expected faces and increasing frequencies")
    base = job["Boundaries"]
    require(not set(base).intersection(("WavePort", "LumpedPort", "FloquetPort", "Postprocessing")),
            "Conflicting source or postprocessing data")
    common = dict(Model=dict(Mesh="mesh.msh", L0=.001), Domains=job["Domains"])
    jobs, channels, tags = [], [], set()
    for face in faces:
        spec = face["Solver"]["BoundaryMode"]
        tag, = spec["Attributes"]
        ports = face["Boundaries"]["WavePort"]
        require(type(tag) is int and tag > 1 and tag not in tags and 0 < len(ports) == spec["N"] <= 256,
                "Duplicate face or invalid mode count")
        tags.add(tag)
        for m, port in enumerate(ports, 1):
            signal, ground = port["PolarityAttributes"]
            require(port["Mode"] == m and port["Attributes"] == [tag] and
                    port["PolarityAttributes"] == ports[0]["PolarityAttributes"] and
                    min(signal, ground) > 0 and len({tag, signal, ground}) == 3 and number(port["Offset"]) >= 0,
                    "Invalid mode, offset or polarity")
            channels.append(port)
        path = face["voltage_path_nm"]
        require(len(path) >= 2 and path[0] != path[-1] and all(len(p) == 3 and all(
            face["low_nm"][d] <= x <= face["high_nm"][d] for d, x in enumerate(p)) for p in path),
            "Invalid voltage path")
        # A rotated face can lie between nanometre grid points.
        impedance = dict(Index=1, VoltagePath=[[number(x)/em.MM if curved else em.mm(x)
                                                for x in p] for p in path])
        for i, f in enumerate(hz):
            jobs.append(dict(**common, Problem=dict(Type="BoundaryMode", Output=f"face-{tag}-{i}"),
                             Boundaries=dict(base, Postprocessing=dict(Impedance=[impedance])),
                             Solver=dict(Order=2, BoundaryMode=dict(spec, Freq=f/1e9, Tol=1e-9))))
    for drive in range(len(channels)):
        # Palace checks active ports in index order. Put the drive first.
        # Other modes on that face measure the projections without a second termination.
        # Terminate the same mode at the far end when it exists. A mode 1
        # termination reflects a mode 2 drive even in a uniform guide.
        mode = channels[drive]["Mode"]
        order = sorted(range(len(channels)), key=lambda i: (i != drive, channels[i]["Mode"] != mode))
        ports, active = [], set()
        for i in order:
            port = channels[i]
            tag, = port["Attributes"]
            ports.append(dict(port, Index=len(ports)+1, Active=tag not in active, Excitation=i == drive))
            active.add(tag)
        jobs.append(dict(**common, Problem=dict(Type="Driven", Output=f"drive-{drive+1}"),
                         Boundaries=dict(base, WavePort=ports), Solver=dict(Order=2, Driven=dict(
                             Samples=[dict(Type="Point", Freq=[f/1e9 for f in hz])]))))
    return jobs


def modes(folder, spec):
    """Palace uses exp(-j kn z). Thus gamma = j kn in inverse metres."""
    wave, impedance = (table(folder/name) for name in ("mode-kn.csv", "mode-Z.csv"))
    require(wave.keys() == impedance.keys() == set(range(1, spec["N"]+1)), "Incomplete mode set")
    result = []
    for m in sorted(wave):
        row, z = wave[m], impedance[m]
        kn = complex(number(row["Re{kn} (1/m)"]), number(row["Im{kn} (1/m)"]))
        index = complex(number(row["Re{n_eff}"]), number(row["Im{n_eff}"]))
        z0 = [number(z[f"{part}{{Z_PV[1]}} (Ohm)"]) for part in ("Re", "Im")]
        require(0 <= number(row["Error (Bkwd.)"]) <= 1e-7 and kn.imag <= 1e-9 and
                cmath.isclose(index, kn*299792458/(2*math.pi*spec["Freq"]*1e9), rel_tol=1e-7),
                "Unresolved mode or inconsistent frequency")
        require(z0[0] > 0 and kn.real > 0, "A power wave needs a propagating mode")
        result.append(dict(mode=m, gamma_per_m=[-kn.imag, kn.real], impedance_ohm=z0,
                           effective_eps=[number((index*index).real), number((index*index).imag)]))
    return result


def scattering(root, drives, hz, channels):
    """Restore face and mode order for each drive. Palace has applied Offset."""
    n = len(channels)
    matrices = [[[0j]*n for _ in range(n)] for _ in hz]
    for j, deck in enumerate(drives):
        with (root/deck["Problem"]["Output"]/"port-S.csv").open(newline="") as stream:
            header, *rows = csv.reader(stream)
        labels = [s.strip() for s in header]
        require(len(rows) == len(hz) and len(set(labels)) == len(labels), "Incomplete driven sweep")
        prior = 0.
        for f, matrix, values in zip(hz, matrices, rows, strict=True):
            row = dict(zip(labels, map(float, values), strict=True))
            actual = row["f (GHz)"]*1e9
            require(actual > prior and math.isclose(actual, f, rel_tol=5e-9), "Wrong driven frequency")
            prior = actual
            for port in deck["Boundaries"]["WavePort"]:
                i = channels.index((port["Attributes"][0], port["Mode"]))
                key = f'S[{port["Index"]}][1]'
                db, deg = row[f"|{key}| (dB)"], number(row[f"arg({key}) (deg.)"])
                require(db <= 1, "Invalid modal gain")
                matrix[i][j] = cmath.rect(10**(db/20), math.radians(deg))
    require(all(em.spectral_bound(s) <= 1+1e-12 for s in matrices),
            "Passivity failed after Palace de-embedding")
    return [[[[z.real, z.imag] for z in row] for row in s] for s in matrices]


def run(root, mesh, job, timeout=300):
    report = dict(schema="kr.em3d.waveport", schema_version=1, basis="Driven Modal", status="unavailable")
    try:
        jobs = decks(job)
        root.mkdir(parents=True)
        shutil.copyfile(mesh, root/"mesh.msh")
        check_mesh(root/"mesh.msh", job["faces"], job["Domains"]["Materials"])
        for deck in jobs:
            em.write_json(root/(deck["Problem"]["Output"]+".json"), deck)
        palace = shutil.which("palace")
        if not palace:
            return dict(report, diagnostic="Palace is unavailable")
        hz = job["hz"]
        by_frequency = [[] for _ in hz]
        offsets = {(p["Attributes"][0], p["Mode"]): p["Offset"]
                   for face in job["faces"] for p in face["Boundaries"]["WavePort"]}
        for i, deck in enumerate(jobs):
            name = deck["Problem"]["Output"]
            em.invoke([palace, "-np", "1", name+".json"], root, timeout)
            if deck["Problem"]["Type"] == "BoundaryMode":
                spec = deck["Solver"]["BoundaryMode"]
                for mode in modes(root/name, spec):
                    tag = spec["Attributes"][0]
                    length = offsets[tag, mode["mode"]] * .001
                    require(abs(mode["gamma_per_m"][0]*length) < 13.8, "Ill-conditioned port offset")
                    by_frequency[i % len(hz)].append(dict(mode, port=tag, offset_m=length))
        values = scattering(root, jobs[-len(offsets):], hz, list(offsets))
        return dict(report, status="pass", samples=[dict(hz=f, channels=c, s=s)
                    for f, c, s in zip(hz, by_frequency, values, strict=True)])
    except (ValueError, TypeError, KeyError, IndexError, OSError, ArithmeticError, subprocess.TimeoutExpired) as exc:
        return dict(report, status="unresolved", diagnostic=str(exc))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("job", type=Path)
    parser.add_argument("mesh", type=Path)
    parser.add_argument("output", type=Path, help="New directory for the mesh and solver files")
    args = parser.parse_args(argv)
    result = run(args.output, args.mesh, json.loads(args.job.read_text()))
    print(json.dumps(result, allow_nan=False, sort_keys=True))
    return 0 if result["status"] == "pass" else 1


if __name__ == "__main__":
    raise SystemExit(main())
