#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline v2 antenna jobs. All solver bindings stay in this Python process."""
import argparse
import cmath
import copy
import csv
import itertools
import json
import math
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

import em3d_openems as time_domain
import em3d_palace as fem
from em3d_palace import inside, mm, number, require, write_json, xy

C = 299792458
Z0 = 1.25663706212e-6 * C


def pair(z):
    return [number(float(z.real)), number(float(z.imag))]


def polygon(points):
    ring = list(map(xy, points))
    if ring and ring[0] == ring[-1]:
        ring.pop()
    require(len(set(ring)) >= 3, "empty contour")
    return ring


class Model(fem.Model):
    """Share the v1 solid conversion and tetrahedral contact audit, never its clipping."""

    def __init__(self, scene):
        require((scene["schema"], scene["schema_version"], scene["units"]) ==
                ("kr.em3d.cutout", 2, "nm"), "expected kr.em3d.cutout v2")
        self.scene = scene
        self.hz = scene["hz"]
        require(self.hz and all(number(f) > prev for prev, f in zip([0] + self.hz, self.hz)),
                "invalid frequency sweep")
        coarse, fine = map(mm, scene["pitch_nm"])
        require(coarse > fine > 0 and number(scene["copper_s_m"]) > 0, "invalid mesh or conductor")
        cut = scene["board"]
        require(not cut["excluded"] and sorted(cut["included"]) == list(range(len(cut["geometry"]))),
                "clipped or missing conductor")
        require(len(scene["ports"]) == len(cut["request"]["ports"]), "missing port")
        self.contours = [polygon(r) for r in scene["contours_nm"]]
        require(self.contours, "missing board outline")
        self.media = []
        self.sigma = {}
        self.low, self.high = [list(map(mm, p)) for p in scene["airbox_nm"]]
        self.origin = [mm(v) * 1e-3 for v in scene["origin_nm"]]
        require(len(self.origin) == len(self.low) == len(self.high) == 3, "expected three axes")
        super().__init__(cut)
        require(self.air >= C * 250 / self.hz[0], "air padding below quarter wavelength")
        points = sum(self.contours, [])
        require((min(p.real for p in points), min(p.imag for p in points),
                 max(p.real for p in points), max(p.imag for p in points)) == self.clip,
                "outline and cut disagree")
        for mask in scene["mask"]:
            h = mm(mask["height_nm"])
            require(h > 0 and mask["side"] in ("F.Mask", "B.Mask"), "bad mask")
            a = -h if mask["side"] == "F.Mask" else self.depth
            self.plies.append((a, a+h, mask))
        for a, b, ply in self.plies:
            require(number(ply["dk"]) >= 1 and number(ply["df"]) >= 0, "invalid ply")
            self.media.append((a, b, self.contours))
        self.sigma = dict.fromkeys(self.nets, scene["copper_s_m"])
        self.board_solids = len(self.solids)
        for obj in scene["objects"]:
            a, b, z = map(mm, obj["low_nm"])
            u, v, end = map(mm, obj["high_nm"])
            require(a < u and b < v and z < end, "empty object " + obj["name"])
            loops = [[complex(a, b), complex(u, b), complex(u, v), complex(a, v)]]
            net, sigma = obj["net"], number(obj["conductivity_s_m"])
            if net:
                require(sigma > 0 and self.sigma.setdefault(net, sigma) == sigma,
                        "mixed conductivity on " + net)
                self.solids.append((net, z, end, loops))
            else:
                require(sigma == 0 and number(obj["dk"]) >= 1 and number(obj["df"]) >= 0,
                        "bad medium " + obj["name"])
                self.plies.append((z, end, obj))
                self.media.append((z, end, loops))
        self.nets = sorted(self.sigma)
        for i, port in enumerate(self.ports, 1):
            port["attribute"] = 1 + len(self.nets) + i
        self.drives = [i for i, p in enumerate(self.ports) if not p["passive"]]
        require(self.drives, "no driven port")
        # Work in the original coordinates for phasors. Translate only the
        # mesher's depth so the shared mesh checker sees z=0 at the top.
        self.shift = self.low[2] + self.air
        self.depth = self.high[2] - self.air - self.shift
        self.clip = (self.low[0]+self.air, self.low[1]+self.air,
                     self.high[0]-self.air, self.high[1]-self.air)
        for a, b, loops in self.media + [s[1:] for s in self.solids]:
            require(a >= self.shift-1e-9 and b <= self.shift+self.depth+1e-9 and all(
                self.clip[0]-1e-9 <= p.real <= self.clip[2]+1e-9 and
                self.clip[1]-1e-9 <= p.imag <= self.clip[3]+1e-9 for ring in loops for p in ring),
                "solid intersects air margin")
        for p in self.ports:
            p["lo_mm"][2] -= self.shift
            p["hi_mm"][2] -= self.shift

    def shape(self, g):
        if g.get("shape") == "custom":
            require(g["anchor"] == "circle" and g["polygons"], "unsupported pad " + g["net"])
            super().shape(dict(g, shape="circle"))
            for layer in g["layers"]:
                for poly in g["polygons"]:
                    self.solids.append((g["net"], *self.layers[layer], [polygon(poly)]))
        else:
            super().shape(g)

    def port(self, p, index):
        feed = self.scene["ports"][index-1]
        s, r = (list(map(mm, feed[k+"_nm"])) for k in ("signal", "return"))
        normal, width = feed["normal"], mm(feed["width_nm"])
        axes = [d for d in range(3) if s[d] != r[d]]
        branches = [number(feed.get(key, 0)) for key in ("ohm", "henry", "farad")]
        require(min(branches) >= 0 and max(branches) > 0 and
                (feed["passive"] and feed["kind"] == "lumped" or
                 not feed["passive"] and branches[0] > 0 and not any(branches[1:])), "invalid load")
        require(len(axes) == 1 and abs(normal) in (1, 2, 3) and abs(normal)-1 not in axes and
                width > 0 and p["signal"]["net"] != p["return"]["net"],
                "bad reference plane " + p["name"])
        axis = axes[0]
        transverse = 3 - axis - (abs(normal)-1)
        lo, hi = list(map(min, s, r)), list(map(max, s, r))
        lo[transverse] -= width/2
        hi[transverse] += width/2
        for name, point in (("signal", s), ("return", r)):
            term = p[name]
            require(point[:2] == list(map(mm, term["at"])) and
                    self.layers[term["layer"]][0]-1e-9 <= point[2] <= self.layers[term["layer"]][1]+1e-9,
                    "shifted contact " + p["name"])
            for delta in (-width*0.499, 0, width*0.499):
                q = point.copy()
                q[transverse] += delta
                q[axis] += math.copysign(1e-8, point[axis] - (s if name == "return" else r)[axis])
                touched = {net for net, a, b, rings in self.solids if a <= q[2] <= b and
                           sum(inside(ring, complex(*q[:2])) for ring in rings) % 2}
                require(touched == {term["net"]}, "broken contact " + p["name"] + " " + name)
        return dict(p, **feed, index=index, axis=axis, lo_mm=lo, hi_mm=hi,
                    direction=("+" if s[axis] < r[axis] else "-") + "XYZ"[axis])

    def material(self, x, y, z):
        z += self.shift
        q = complex(x, y)
        nets = {n for n, a, b, rings in self.solids if a < z < b and sum(inside(r, q) for r in rings) % 2}
        if None in nets:
            return fem.AIR
        require(len(nets) <= 1, "copper short")
        if nets:
            return -(2 + self.nets.index(nets.pop()))
        media = [i for i, (a, b, rings) in enumerate(self.media, 2)
                 if a < z < b and sum(inside(r, q) for r in rings) % 2]
        require(len(media) <= 1, "overlapping dielectrics")
        return media[0] if media else fem.AIR

    def geo(self, size):
        view = copy.copy(self)
        view.plies = []
        # Fragment every outline and void as its own prism. material() assigns
        # the even-odd interiors after tetrahedralization.
        view.solids = [(None, a-self.shift, b-self.shift, loops)
                       for a, b, loops in self.media + [s[1:] for s in self.solids]]
        geo = fem.Model.geo(view, size)
        # A wavelength-scale volume pitch alone can leave a single triangle
        # across a narrow launch. Refine the actual sheet on both levels.
        for port in self.ports:
            box = [x-1e-6 for x in port["lo_mm"]] + [x+1e-6 for x in port["hi_mm"]]
            points = ", ".join(map(str, box))
            edge = min(size/8, mm(port["width_nm"])/2)
            geo += f"launch() = Point In BoundingBox {{{points}}}; MeshSize {{launch()}} = {edge};\n"
        return geo


def angles(nt, np):
    require(2 <= nt <= 65536 and nt % 2 == 0 and 4 <= np <= 65536 and np % 4 == 0,
            "need a full sphere")
    return [180*t/nt for t in range(nt+1)], [360*f/np for f in range(np)]


def record(model, drive, nt, np, bins):
    return dict(schema="kr.em3d.far_field", schema_version=1, convention="exp(+jwt)", units="peak_rE_V",
                origin_m=model.origin, source=model.ports[drive]["name"], ports=model.ports,
                theta_intervals=nt, phi_count=np, bins=bins)


def branches(p):
    return {key: p[name] for key, name in (("R", "ohm"), ("L", "henry"), ("C", "farad")) if p.get(name)}


def palace_config(model, drive, nt, np, version, incident_w=1.0, wave_faces=None, adaptive_tol=0):
    """Wave ports need distinct, externally meshed one-sided modal faces."""
    require(version == "v0.20.0" and incident_w == 1.0, "Palace v0.20.0 requires 1 W incident")
    require(model.scene["boundary"] == "ABC" and model.scene["order"] in (1, 2),
            "Palace v0.20.0 has no PML, require first- or second-order ABC")
    require(drive in model.drives and 0 <= number(adaptive_tol) < 1, "invalid excitation or tolerance")
    theta, phi = angles(nt, np)
    targets = [[t, p] for t in theta for p in (phi if 0 < t < 180 else [0])]
    bounds = dict(Absorbing=dict(Attributes=[fem.OUTER], Order=model.scene["order"]),
                  Conductivity=[dict(Attributes=[i], Conductivity=model.sigma[net])
                                for i, net in enumerate(model.nets, 2)],
                  Postprocessing=dict(FarField=dict(Attributes=[fem.OUTER], ThetaPhis=targets),
                                      SurfaceFlux=[dict(Index=1, Attributes=[fem.OUTER], Type="Power")]))
    for i, p in enumerate(model.ports):
        port = dict(Index=i+1, Attributes=[p["attribute"]], Excitation=i == drive)
        if p["kind"] in ("microstrip", "coax"):
            face = (wave_faces or {}).get(p["name"])
            require(face and face["planar"] and face["external"] and face["closed_return"] and
                    face["normal"] == p["normal"] and face["attribute"] == p["attribute"],
                    "need verified modal face " + p["name"])
            bounds["Postprocessing"]["SurfaceFlux"].append(
                dict(Index=i+2, Attributes=[p["attribute"]], Type="Power"))
            bounds.setdefault("WavePort", []).append(dict(port, Mode=1, Offset=mm(p["offset_nm"]),
                PolarityAttributes=[2+model.nets.index(p[side]["net"]) for side in ("signal", "return")]))
        else:
            require(p["kind"] in ("balanced", "lumped") and p["offset_nm"] == 0,
                    "unsupported mode " + p["name"])
            bounds.setdefault("LumpedPort", []).append(dict(port, Direction=p["direction"], **branches(p)))
    materials = [dict(Attributes=[fem.AIR])] + [
        dict(Attributes=[i], Permittivity=ply["dk"], LossTan=ply["df"])
        for i, (_, _, ply) in enumerate(model.plies, 2)]
    samples = [dict(Type="Point", Freq=[f*1e-9 for f in model.hz])]
    return dict(Problem=dict(Type="Driven", Output="out"), Model=dict(Mesh="mesh.msh", L0=0.001),
                Domains=dict(Materials=materials), Boundaries=bounds,
                Solver=dict(Order=2, Driven=dict(Samples=samples, AdaptiveTol=adaptive_tol)))


def palace_fields(path, model, drive, nt, np):
    """Rotate Cartesian rE into the requested basis, including the single sample at each pole."""
    theta, phi = angles(nt, np)
    points = {}
    with path.open(newline="") as stream:
        header, *rows = csv.reader(stream)
    expected = ["f (GHz)", "exc", "theta (deg.)", "phi (deg.)"] + [
        f"r*{part}{{E_{axis}}} (V)" for axis in "xyz" for part in ("Re", "Im")]
    require([h.strip() for h in header] == expected, "unknown farfield-rE.csv layout")
    for row in rows:
        freq, exc, t, p, *coords = [number(float(x)) for x in row]
        require(len(coords) == 6 and exc == drive+1, "wrong excitation")
        i, = [i for i, hz in enumerate(model.hz) if math.isclose(freq*1e9, hz, rel_tol=5e-9)]
        ti, fi = round(t*nt/180), round(p*np/360)
        require(0 <= ti <= nt and 0 <= fi < np and abs(t-theta[ti]) < 1e-5 and
                abs(p-phi[fi]) < 1e-5 and (0 < ti < nt or fi == 0), "wrong angular grid")
        key = i, ti, fi
        require(key not in points, "duplicate field")
        points[key] = [complex(a, b) for a, b in zip(coords[::2], coords[1::2])]
    require(len(points) == len(model.hz)*((nt-1)*np+2), "incomplete sphere")
    origin = model.origin.copy()
    origin[2] -= model.shift*1e-3
    fields = []
    for i, hz in enumerate(model.hz):
        samples = []
        for ti, t in enumerate(map(math.radians, theta)):
            st, ct = math.sin(t), math.cos(t)
            for fi, p in enumerate(map(math.radians, phi)):
                x, y, z = points[i, ti, fi if 0 < ti < nt else 0]
                sp, cp = math.sin(p), math.cos(p)
                distance = (origin[0]*cp + origin[1]*sp)*st + origin[2]*ct
                shift = cmath.exp(-2j*math.pi*hz*distance/C)
                samples.append([pair(shift*((x*cp+y*sp)*ct-z*st)), pair(shift*(y*cp-x*sp))])
        fields.append(samples)
    return fields


def palace_bins(folder, model, drive, nt, np):
    fields = palace_fields(folder / "farfield-rE.csv", model, drive, nt, np)

    def table(name):
        path = folder / ("surface-F.csv" if name == "flux" else f"port-{name}.csv")
        with path.open(newline="", encoding="utf-8") as stream:
            header, *rows = csv.reader(stream)
        require(len(rows) == len(model.hz), "missing port rows")
        for hz, row in zip(model.hz, rows):
            require(math.isclose(float(row[0])*1e9, hz, rel_tol=5e-9), "port frequency mismatch")
            yield dict(zip(map(str.strip, header), map(float, row), strict=True))

    n = drive+1
    bins = []
    modal = model.ports[drive]["kind"] in ("microstrip", "coax")
    vi = [({}, {})]*len(fields) if modal else zip(table("V"), table("I"), strict=True)
    for hz, field, s, (v, current), flux in zip(model.hz, fields, table("S"), vi, table("flux"), strict=True):
        refl = cmath.rect(10**(s[f"|S[{n}][{n}]| (dB)"]/20), math.radians(s[f"arg(S[{n}][{n}]) (deg.)"]))
        if modal:
            # Outward power at the one-sided wave port is negative for a drive.
            accepted = -flux[f"Φ_pow[{n+1}] (W)"]
        else:
            incident = v[f"V_inc[{n}] (V)"] * current[f"I_inc[{n}] (A)"] / 2
            require(math.isclose(incident, 1, rel_tol=1e-8), "expected 1 W incident")
            voltage = complex(v[f"Re{{V[{n}]}} (V)"], v[f"Im{{V[{n}]}} (V)"])
            amps = complex(current[f"Re{{I[{n}]}} (A)"], current[f"Im{{I[{n}]}} (A)"])
            # port-I is the shunt V/R. The Norton drive supplies twice the incident current.
            delivered = 2*current[f"I_inc[{n}] (A)"] - amps
            accepted = (voltage * delivered.conjugate()).real / 2
        require(accepted > 0 and math.isclose(accepted, 1-abs(refl)**2, rel_tol=.05), "port power mismatch")
        bins.append(dict(hz=hz, fields=field, incident_w=1, accepted_w=accepted, s11=pair(refl),
                         flux_w=flux["Φ_pow[1] (W)"]))
    return bins


def sheet_plane(model, net, a, b):
    # The two outer foils face the core. Keep their thickness in the surface
    # impedance, without creating a second, unused sub-cell behind each sheet.
    if net is not None and (a, b) in model.layers.values():
        return b if a == 0 else a
    return None


def openems_grid(model, pitch):
    require(model.scene["boundary"] == "PML_8", "require PML_8 on every face")
    axes = [set() for _ in range(3)]
    for net, a, b, loops in model.solids[model.board_solids:]:
        # A contacting post has to reach the modelled foil, including when
        # the physical outside face would touch a volumetric conductor.
        centre = sum(loops[0])/len(loops[0])
        contacts = [(top, bottom) for n, top, bottom, rings in model.solids[:model.board_solids]
                    if n == net and a <= bottom and b >= top and
                    sum(inside(ring, centre) for ring in rings) % 2]
        if net in {p[side]["net"] for p in model.ports for side in ("signal", "return")}:
            planes = [sheet_plane(model, net, top, bottom) for top, bottom in contacts]
            require(any(z is None or a <= z <= b for z in planes),
                    "post does not reach the sheet on " + net)
    for p in model.ports:
        for side in ("signal", "return"):
            a, b = model.layers[p[side]["layer"]]
            require(math.isclose(mm(p[side+"_nm"][2]), b if a == 0 else a, abs_tol=1e-9),
                    "feed does not meet the sheet " + p["name"])
    for net, a, b, rings in [(None, *m) for m in model.media] + model.solids:
        require(len(rings) == 1, "multiple contours or voids need a conformal mesh")
        for d, coords in enumerate(zip(*[(p.real, p.imag) for p in rings[0]])):
            axes[d].update((min(coords), max(coords)))
        plane = sheet_plane(model, net, a, b)
        axes[2].update([a, b] if plane is None else [plane])
    for p in model.ports:
        require(p["kind"] in ("lumped", "balanced") and p["offset_nm"] == 0,
                "unsupported mode " + p["name"])
        # Resolve the fringing field just outside both launch sheets.
        # The normal spacing follows the physical gap, even for thin foils.
        if p["axis"] == 2:
            z1, z2 = p["lo_mm"][2]+model.shift, p["hi_mm"][2]+model.shift
            offset = (z2-z1)/8
            for z in (z1-offset, z2+offset):
                if min(abs(z-v) for v in axes[2]) > offset/2:
                    axes[2].add(z)
        for d in range(3):
            shift = model.shift if d == 2 else 0
            a, b = p["lo_mm"][d]+shift, p["hi_mm"][d]+shift
            axes[d].update([a, b, (a+b)/2])
    for d, axis in enumerate(axes):
        axis.update([model.low[d], model.high[d]])
    # Reserve twelve exterior cells per face, including eight absorbing cells.
    knots = [{round(x*1e6) for x in axis} for axis in axes]
    ratio = min(1, model.air*1e6/(12*model.scene["pitch_nm"][0]))
    lines, stats = time_domain.mesh(knots, pitch*ratio, 12000000, 3072)
    for d, axis in enumerate(lines):
        require(axis[11] < min(axes[d] - {model.low[d]})*1e6 and
                axis[-12] > max(axes[d] - {model.high[d]})*1e6 and
                axis[11] < model.origin[d]*1e9 < axis[-12], "NF2FF intersects geometry, origin or PML")
    return lines, stats


def openems_setup(model, lines, drive):
    import numpy as np
    from CSXCAD import ContinuousStructure
    from openEMS import openEMS

    fdtd = openEMS(NrTS=200000, EndCriteria=1e-7)
    centre = (model.hz[0]+model.hz[-1])/2
    fdtd.SetGaussExcite(centre, max(centre*.05, (model.hz[-1]-model.hz[0])/2))
    fdtd.SetBoundaryCond(["PML_8"]*6)
    csx = ContinuousStructure()
    fdtd.SetCSX(csx)
    grid = csx.GetGrid()
    grid.SetDeltaUnit(1e-3)
    for d, line in enumerate(lines):
        grid.AddLine(d, np.array(line, dtype=float)*1e-6)

    def coordinates(rings):
        return np.array([(p.real, p.imag) for p in rings[0]]).T

    for i, ((a, b, loops), (_, _, ply)) in enumerate(zip(model.media, model.plies)):
        mat = csx.AddMaterial(f"ply{i}")
        mat.SetMaterialProperty(epsilon=ply["dk"], kappa=2*math.pi*centre*8.8541878128e-12*ply["dk"]*ply["df"])
        mat.AddLinPoly(coordinates(loops), 2, a, b-a, priority=1)
    for i, (net, a, b, loops) in enumerate(model.solids):
        if net is None:
            mat = csx.AddMaterial(f"hole{i}")
            mat.AddLinPoly(coordinates(loops), 2, a, b-a, priority=10)
        elif (plane := sheet_plane(model, net, a, b)) is not None:
            mat = csx.AddConductingSheet(f"sheet{i}", conductivity=model.sigma[net], thickness=(b-a)*1e-3)
            mat.AddPolygon(coordinates(loops), 2, plane, priority=5)
        else:
            mat = csx.AddMaterial(f"solid{i}")
            mat.SetMaterialProperty(kappa=model.sigma[net])
            mat.AddLinPoly(coordinates(loops), 2, a, b-a, priority=5)
    ports = []
    for i, p in enumerate(model.ports):
        a, b = p["lo_mm"].copy(), p["hi_mm"].copy()
        a[2] += model.shift
        b[2] += model.shift
        d = p["axis"]
        if p["direction"][0] == "+":
            a[d], b[d] = b[d], a[d]
        if p["passive"]:
            load = csx.AddLumpedElement(f"load{i}", ny=d, caps=True, LEtype=0, **branches(p))
            load.AddBox(a, b, priority=6)
            ports.append(None)
        else:
            ports.append(fdtd.AddLumpedPort(i+1, p["ohm"], a, b, "xyz"[d], excite=int(i == drive), priority=6))
    surface = fdtd.CreateNF2FFBox(start=[x[11]*1e-6 for x in lines], stop=[x[-12]*1e-6 for x in lines])
    return fdtd, ports[drive], surface


def execute(command, folder, log):
    proc = subprocess.run(command, cwd=folder, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          env=dict(os.environ, OMP_NUM_THREADS="1", OPENBLAS_NUM_THREADS="1"), timeout=900)
    (folder / log).write_bytes(proc.stdout)
    output = proc.stdout.decode(errors="replace")
    require(proc.returncode == 0, f"{log} failed: {output[-1000:]}")
    return output


def openems_bins(folder, model, drive, nt, np, mesh):
    import numpy

    lines, stats = mesh
    fdtd, port, surface = openems_setup(model, lines, drive)
    work = folder / "final"
    work.mkdir()
    require(fdtd.Write2XML(str(work / "input.xml")), "could not write solver input")
    log = execute(["openEMS", "input.xml", "--numThreads=1", "--exact-endcriteria"], work, "solver.log")
    end = time_domain.endpoint(log, stats, 1)
    # A fixed-step total energy reading after the pulse, with 10 dB headroom over -60 dB.
    require(end["decay_db"] >= 70, "insufficient post-pulse decay")
    write_json(folder / "decay.json", end)
    freq = numpy.array(model.hz, dtype=float)
    port.CalcPort(str(work), freq)
    theta, phi = angles(nt, np)
    for component in ("E", "H"):
        for face in range(6):
            require((work / f"nf2ff_{component}_{face}.h5").is_file(), "incomplete NF2FF surface")
    result = surface.CalcNF2FF(str(work), freq, theta, phi, radius=1, center=model.origin, read_cached=False)
    bins = []
    for i, hz in enumerate(model.hz):
        require(port.P_inc[i] > 0 and port.P_acc[i] > 0, "unresolved launch")
        # Remove propagation to 1 m and normalize phase and power to a real 1 W incident wave.
        scale = cmath.exp(2j*math.pi*hz/C) * math.sqrt(2*model.ports[drive]["ohm"]) / port.uf_inc[i]
        fields = [[pair(scale*et), pair(scale*ep)] for et, ep in
                  zip(result.E_theta[i].flat, result.E_phi[i].flat, strict=True)]
        require(len(fields) == (nt+1)*np, "incomplete NF2FF")
        bins.append(dict(hz=hz, fields=fields, s11=pair(port.uf_ref[i]/port.uf_inc[i]),
                         incident_w=1, accepted_w=float(port.P_acc[i]/port.P_inc[i]),
                         flux_w=float(result.Prad[i]/port.P_inc[i])))
    return bins


def summary(item, nt, np):
    """Uncalibrated mesh diagnostics only. The C++ power gate controls publication of gain."""
    intensity = [(abs(complex(*t))**2 + abs(complex(*p))**2)/(2*Z0) for t, p in item["fields"]]
    dt = math.pi/nt
    rad = sum(sum(intensity[t*np:(t+1)*np]) * 2*math.pi/np *
              (math.cos(max(0, (t-.5)*dt))-math.cos(min(math.pi, (t+.5)*dt))) for t in range(nt+1))
    inc, acc = item["incident_w"], item["accepted_w"]
    s = complex(*item["s11"])
    flux = item.get("flux_w", rad)
    require(inc >= acc > 0 and abs(s) < 1 and 0 < rad <= acc*(1+1e-12) and
            abs(rad-flux) <= .05*flux and abs(inc*(1-abs(s)**2)-acc) <= .05*acc,
            "mesh/PML or port power imbalance")
    return rad, 10*math.log10(4*math.pi*max(intensity)/inc)


def compare(coarse, fine, nt, np, report=None):
    def resonance(bins):
        return min(bins, key=lambda b: abs(complex(*b["s11"])))["hz"]
    delta = abs(resonance(coarse)/resonance(fine)-1)
    if report is None:
        report = {}
    report.update(resonance_change=delta, samples=[])
    require(delta <= .01, "resonance moved")
    for a, b in zip(coarse, fine, strict=True):
        change = abs(complex(*a["s11"])-complex(*b["s11"]))
        row = dict(hz=b["hz"], reflection_change=change)
        report["samples"].append(row)
        ra, ga = summary(a, nt, np)
        rb, gb = summary(b, nt, np)
        row.update(radiated_w=[ra, rb], peak_change_db=abs(ga-gb))
        require(a["hz"] == b["hz"] and change <= .02, "reflection did not converge")
        require(abs(ga-gb) <= .5, "peak realized gain did not converge")


def modal_mesh(path, model):
    """Audit a supplied first-order MSH2 mesh in the model's translated mm frame."""
    require(path.stat().st_size <= 128*1024**2, "modal mesh too large")
    lines = path.read_text(encoding="ascii").splitlines()
    require(lines[:3] == ["$MeshFormat", "2.2 0 8", "$EndMeshFormat"], "need ASCII MSH 2.2")
    start = lines.index("$Nodes") + 1
    nodes = {}
    for line in lines[start+1:start+1+int(lines[start])]:
        key, x, y, z = line.split()
        nodes[int(key)] = tuple(number(float(v)) for v in (x, y, z))
    require(len(nodes) == int(lines[start]), "duplicate mesh nodes")
    start = lines.index("$Elements")+1
    count = int(lines[start])
    require(0 < count <= 1000000 and lines[start+count+1] == "$EndElements", "bad element count")
    faces, adjacent, materials = {}, {}, set()
    for line in lines[start+1:start+count+1]:
        _, kind, n, attr, *data = map(int, line.split())
        ids = tuple(sorted(data[n-1:]))
        require(n >= 1 and kind in (2, 4) and len(set(ids)) == len(ids) == (3 if kind == 2 else 4),
                "need linear triangles and tetrahedra")
        if kind == 2:
            require(ids not in faces, "duplicate face")
            faces[ids] = attr
        else:
            vertices = [nodes[k] for k in ids]
            require(model.material(*(sum(v)/4 for v in zip(*vertices))) == attr, "wrong domain")
            materials.add(attr)
            for k in ids:
                adjacent.setdefault(tuple(i for i in ids if i != k), []).append(k)
    require(materials == set(range(1, 2+len(model.plies))), "missing medium")
    require(set(faces) == {key for key, cells in adjacent.items() if len(cells) == 1}
            and all(len(v) <= 2 for v in adjacent.values()), "open or non-manifold volume")
    box = [(model.clip[0]-model.air, model.clip[2]+model.air),
           (model.clip[1]-model.air, model.clip[3]+model.air), (-model.air, model.depth+model.air)]
    surfaces = {}
    outer = set()
    for face, attr in faces.items():
        surfaces.setdefault(attr, []).append(face)
        sides = {(d, side) for d, ends in enumerate(box) for side in ends
                 if all(abs(nodes[k][d]-side) < 1e-8 for k in face)}
        require(bool(sides) == (attr == fem.OUTER), "interrupted far-field surface")
        outer.update(sides)
    require(len(outer) == 6 and set(surfaces) == set(range(1, 2+len(model.nets)+len(model.ports))),
            "missing boundary attribute")
    audit = {}
    for p in model.ports:
        require(p["kind"] in ("coax", "microstrip"), "modal mesh requires only wave ports")
        normal = p["normal"]
        d = abs(normal)-1
        plane = p["lo_mm"][d]
        edges = {}
        for face in surfaces[p["attribute"]]:
            opposite, = adjacent[face]
            require(all(abs(nodes[k][d]-plane) < 1e-8 for k in face) and
                    normal*(nodes[opposite][d]-plane) > 0, "wrong plane or normal " + p["name"])
            for edge in itertools.combinations(face, 2):
                edges[edge] = edges.get(edge, 0)+1
        rim = {edge for edge, n in edges.items() if n == 1}
        for side in ("signal", "return"):
            tag = 2 + model.nets.index(p[side]["net"])
            metal = {edge for face in surfaces[tag] for edge in itertools.combinations(face, 2)}
            require(rim & metal, "missing modal contact " + p["name"] + " " + side)
            rim -= metal
        require(not rim, "open shell " + p["name"])
        audit[p["name"]] = dict(normal=normal, attribute=p["attribute"], external=True,
                                closed_return=True, planar=True)
    return dict(elements=count, nodes=len(nodes), wave_faces=audit)


def run(scene, folder, backend, nt, np, adaptive_tol=0, modal_meshes=None):
    model = Model(scene)
    angles(nt, np)
    require(not folder.exists() or not any(folder.iterdir()), "need an empty output directory")
    folder.mkdir(parents=True, exist_ok=True)
    levels = ("coarse", "fine")
    audits = {}
    if modal_meshes:
        require(backend == "palace", "modal meshes require Palace")
        for level in levels:
            audits[level] = modal_mesh(modal_meshes / level / "mesh.msh", model)
        require(audits["fine"]["elements"] > audits["coarse"]["elements"], "unrefined modal mesh")
    if backend == "palace":
        # Preflight even if no executables are installed.
        for drive in model.drives:
            palace_config(model, drive, nt, np, "v0.20.0", adaptive_tol=adaptive_tol,
                          wave_faces=audits.get("coarse", {}).get("wave_faces"))
        if not shutil.which("palace") or (not modal_meshes and not shutil.which("gmsh")):
            raise FileNotFoundError("need Palace v0.20.0 and Gmsh")
        info = execute(["palace", "--version"], folder, "version.log")
        match = re.search(r"Palace version:\s*(\S+)", info)
        require(match and match[1] == "v0.20.0", "unqualified Palace version")
        grids = [None, None]
    else:
        require(backend == "openems" and adaptive_tol == 0, "invalid backend or adaptive sweep")
        grids = [openems_grid(model, p) for p in scene["pitch_nm"]]
        require(grids[0][0] != grids[1][0], "identical grids")
        if not shutil.which("openEMS"):
            raise FileNotFoundError("need openEMS and Python bindings")
    write_json(folder / "scene.json", scene)
    previous = {}
    checks = []
    for level, pitch, grid in zip(levels, scene["pitch_nm"], grids):
        mesh_dir = folder / level
        mesh_dir.mkdir()
        if modal_meshes:
            shutil.copyfile(modal_meshes / level / "mesh.msh", mesh_dir / "mesh.msh")
            stats = audits[level]
        elif backend == "palace":
            (mesh_dir / "model.geo").write_bytes(model.geo(mm(pitch)).encode())
            execute(["gmsh", "-3", "model.geo", "-o", "raw.msh", "-nt", "1"], mesh_dir, "gmsh.log")
            stats = fem.mesh(mesh_dir, model)
            if level == "coarse":
                coarse_elements = stats["elements"]
            else:
                require(stats["elements"] > coarse_elements, "unrefined tetrahedral mesh")
        else:
            stats = grid[1]
        write_json(mesh_dir / "mesh.json", stats)
        for drive in model.drives:
            work = mesh_dir / f"drive-{drive+1}"
            work.mkdir()
            if backend == "palace":
                config = palace_config(model, drive, nt, np, match[1], adaptive_tol=adaptive_tol,
                                       wave_faces=stats.get("wave_faces"))
                shutil.copyfile(mesh_dir / "mesh.msh", work / "mesh.msh")
                write_json(work / "palace.json", config)
                execute(["palace", "palace.json"], work, "palace.log")
                bins = palace_bins(work / "out", model, drive, nt, np)
                if adaptive_tol:
                    config["Solver"]["Driven"]["AdaptiveTol"] = 0
                    config["Problem"]["Output"] = "direct"
                    write_json(work / "direct.json", config)
                    execute(["palace", "direct.json"], work, "direct.log")
                    checks.append((drive, level+" PROM", bins, palace_bins(work / "direct", model, drive, nt, np)))
            else:
                bins = openems_bins(work, model, drive, nt, np, grid)
            write_json(work / "fields.json", record(model, drive, nt, np, bins))
            if drive in previous:
                checks.append((drive, "mesh", previous[drive], bins))
            previous[drive] = bins
    report = dict(converged=False, solver=backend, checks=[], gain="unresolved: supply loss and calibration")
    try:
        for drive, kind, a, b in checks:
            check = dict(source=model.ports[drive]["name"], kind=kind)
            report["checks"].append(check)
            compare(a, b, nt, np, check)
        report["converged"] = True
    except ValueError as error:
        report["reason"] = str(error)
        raise
    finally:
        write_json(folder / "mesh-check.json", report)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("scene", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--solver", required=True, choices=("openems", "palace"))
    parser.add_argument("--theta-intervals", type=int, default=36)
    parser.add_argument("--phi-count", type=int, default=72)
    parser.add_argument("--adaptive-tol", type=float, default=0)
    parser.add_argument("--modal-meshes", type=Path, help="directory with coarse and fine modal mesh.msh files")
    args = parser.parse_args(argv)
    try:
        run(json.loads(args.scene.read_bytes()), args.output.resolve(), args.solver,
            args.theta_intervals, args.phi_count, args.adaptive_tol, args.modal_meshes)
    except (FileNotFoundError, ImportError) as error:
        print("unavailable:", error, file=sys.stderr)
        return 2
    except (OSError, ValueError, TypeError, KeyError, IndexError, RuntimeError, ArithmeticError,
            subprocess.TimeoutExpired) as error:
        print("unresolved:", error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
