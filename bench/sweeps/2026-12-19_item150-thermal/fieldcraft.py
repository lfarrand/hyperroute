# SPDX-License-Identifier: AGPL-3.0-or-later
"""Generate and solve the item 150 FieldCraft 0.9.1 trace, in SI units."""

import csv
import json
import math
from pathlib import Path
import subprocess
import sys


def make_model(scale):
    # The strip fills the width. With insulated sides the solution is uniform across y.
    nx = 80 * scale
    nz = 4 * scale
    dx = 0.020 / nx
    z = [0.0002 * i / nz for i in range(nz + 1)]
    z.extend(0.0002 + 35e-6 * i / (2 * scale) for i in range(1, 2 * scale + 1))
    script = []

    def add(command, **params):
        script.append(dict(command=command, params=params))

    def node(x, level):
        return 1 + 2 * (x + level * (nx + 1))

    add("model.units", system="m-kg-s-N-Pa", temperature="K")
    for level, height in enumerate(z):
        for i in range(nx + 1):
            for j in range(2):
                add("mesh.node.add", label=node(i, level) + j, xyz=[dx * i, j * 0.001, height])

    cells = {"copper": [], "laminate": []}
    faces = []
    for level in range(len(z) - 1):
        for i in range(nx):
            label = 1 + level * nx + i
            lo = node(i, level)
            hi = node(i, level + 1)
            add("mesh.element.add", label=label, kind="hex8",
                nodes=[lo, lo + 2, lo + 3, lo + 1, hi, hi + 2, hi + 3, hi + 1])
            copper = level >= nz and nx // 4 <= i < 3 * nx // 4
            cells["copper" if copper else "laminate"].append(label)
            if level == 0:
                faces.append(dict(element=label, face=1))
            if level == len(z) - 2:
                faces.append(dict(element=label, face=2))

    for name, k in [("laminate", [0.81, 0.81, 0.29]), ("copper", 400)]:
        add("model.set.create", name=name, elements=cells[name])
        add("model.material.create", name=name, thermal=dict(conductivity=k))
        add("model.section.create", name=name, set=name, material=name, kind=dict(type="solid"))
    add("model.set.create", name="outer", faces=faces)
    add("model.load.create", name="film", type="convection", set="outer", film=10, sink=298.15)
    watts = 2**2 * 1.724e-8 * 0.010 / (0.001 * 35e-6)
    add("model.load.create", name="joule", type="heat_source", set="copper",
        power=watts / (0.010 * 0.001 * 35e-6))
    add("model.step.create", name="Heat", procedure=dict(type="heat_transfer"), loads=["film", "joule"])
    add("solve.heat", step="Heat", threads=1)
    probes = [node(i, level) + j for level in (0, nz + scale, len(z) - 1)
              for i in range(nx + 1) for j in range(2)]
    add("results.export.csv", what="probe", path=f"trace-{scale}.csv", step="Heat", nodes=probes)
    path = Path(f"trace-{scale}.json")
    path.write_text(json.dumps(script), encoding="utf-8")
    subprocess.run([sys.argv[1], "run", str(path)], check=True, stdout=subprocess.DEVNULL)
    return watts, nx, len(z) - 1


def compare(scale):
    watts, nx, nz = make_model(scale)
    with open(f"trace-{scale}.csv", newline="", encoding="utf-8-sig") as file:
        rows = list(csv.DictReader(file))
    # Average the two side nodes. The linear element gives this value at mid-width.
    temps = {}
    for row in rows:
        label = int(row["node"])
        level, offset = divmod(label - 1, 2 * (nx + 1))
        i, j = divmod(offset, 2)
        height = {0: 0, 5 * scale: 0.0002175, nz: 0.000235}[level]
        expected = (0.020 * i / nx, j * 0.001, height)
        position = tuple(float(row[f"{axis} [m]"]) for axis in "xyz")
        rise_k = float(row["temperature [K]"]) - 298.15
        if label in temps or not math.dist(position, expected) < 1e-12 or not math.isfinite(rise_k):
            raise ValueError(f"Invalid probe at node {label}")
        temps[label] = rise_k
    if len(temps) != 6 * (nx + 1):
        raise ValueError("Incomplete probe set")

    def rise(i, level):
        node = 1 + 2 * (i + level * (nx + 1))
        return (temps[node] + temps[node + 1]) / 2

    # Integrate each exposed face with the trapezoidal rule (exact for a bilinear face).
    loss = sum((rise(i, level) + rise(i + 1, level)) / 2
               for level in (0, nz) for i in range(nx)) * 10 * 0.001 * 0.020 / nx
    if not abs(loss / watts - 1) < 1e-7:
        raise ValueError(f"Heat imbalance: {watts} W in, {loss} W out")
    probes = [rise(i * scale, 5 * scale) for i in range(22, 59, 4)]
    if min(probes) <= 1e-6:
        raise ValueError("Reference too small for a relative comparison. Report kelvin only.")
    print(f"{nx} x 1 x {nz}, {watts:.12f} W in, {loss:.12f} W out")
    print(", ".join(f"{r:.8f}" for r in probes))


if __name__ == "__main__":
    for refinement in (1, 2, 4):
        compare(refinement)
