#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline tests for the Palace adapter. Live solves need both executables."""
import cmath
import contextlib
import hashlib
import io
import itertools
import json
import math
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import em3d_palace as em


def fixture(coupled=False):
    # W/h = 2 and Dk = 4. The quasi-static microstrip impedance is about 51 ohms.
    geometry, ports = [], []
    box = [0, 0, 4000000, 4000000]

    def zone(net, layer, left, bottom, right, top):
        points = [[left, bottom], [right, bottom], [right, top], [left, top]]
        geometry.append(dict(kind="zone", net=net, outline=points, cutouts=[],
                             fills=[dict(layer=layer, points=points, island=False)]))

    zone("GND", "B.Cu", *box)
    zone("A", "F.Cu", 500000, 500000, 3500000, 1500000)
    if coupled:
        zone("B", "F.Cu", 500000, 2500000, 3500000, 3500000)
    for i, x in enumerate((1000000, 3000000)):
        y = 3000000 if coupled and i else 1000000
        p = {"name": f"P{i+1}"}
        for j, (name, layer, net) in enumerate((("signal", "F.Cu", "B" if coupled and i else "A"),
                                                 ("return", "B.Cu", "GND"))):
            ref = {"ref": f"J{i+1}", "number": str(j+1)}
            geometry.append(dict(kind="pad", net=net, pad=ref, type="smd", shape="rect", at=[x, y],
                                 size=[1000000, 1000000], rotation_deg=0, corner_ratio=0,
                                 drill=[0, 0], offset=[0, 0], layers=[layer]))
            p[name] = dict(pad=ref, net=net, layer=layer)
        ports.append(p)
    for i, g in enumerate(geometry):
        g["uuid"] = str(i)
    request = dict(box_nm=box, pads=[], margin_nm=0, boundary_padding_nm=1000000, plating_nm=20000, ports=ports)
    return dict(schema="kr.em3d.cutout", schema_version=1, units="nm", y_axis="down", clip_nm=box,
                board_sha256=hashlib.sha256(b"fixture").hexdigest(),
                request_sha256=hashlib.sha256(json.dumps(request).encode()).hexdigest(),
                request=request, geometry=geometry, included=list(range(len(geometry))), excluded=[],
                excluded_nets=[], stackup=[dict(copper="F.Cu", thickness_nm=35000),
                    dict(dielectric="core", material="FR4", height_nm=500000, dk=4, df=0.015),
                    dict(copper="B.Cu", thickness_nm=35000)])


def grid(fine):
    """Split each brick into six positive tetrahedra along the same body diagonal."""
    axes = ((-1, 0, .5, 1, 2, 3, 3.5, 4, 5), (-1, 0, .5, 1.5, 2.5, 3.5, 4, 5),
            [-1, 0, .035] + ([.285] if fine else []) + [.535, .57, 1.57])
    nodes = {p: i for i, p in enumerate(itertools.product(*axes), 1)}
    cells = []
    for brick in itertools.product(*(zip(a, a[1:]) for a in axes)):
        for perm in itertools.permutations(range(3)):
            pt = [pair[0] for pair in brick]
            ids = [nodes[tuple(pt)]]
            for i in perm:
                pt[i] = brick[i][1]
                ids.append(nodes[tuple(pt)])
            if (perm[1]-perm[0]) % 3 != 1:
                ids[1], ids[2] = ids[2], ids[1]
            cells.append(f"{len(cells)+1} 4 2 0 1 " + " ".join(map(str, ids)))
    return "\n".join(["$MeshFormat", "2.2 0 8", "$EndMeshFormat", "$Nodes", str(len(nodes)),
                      *(f"{i} {x} {y} {z}" for (x, y, z), i in nodes.items()), "$EndNodes", "$Elements",
                      str(len(cells)), *cells, "$EndElements"])


def response(coupled=False, transmission=None):
    # Passive reciprocal reference. For the line use the transit time in the effective dielectric.
    eps = 2.5 + 1.5/math.sqrt(7)
    z = 120*math.pi/(math.sqrt(eps)*(2+1.393+.667*math.log(2+1.444)))
    gamma = (z-50)/(z+50)
    samples = []
    for f in (1e6, 1e9):
        phase = 2*math.pi*f*0.002*math.sqrt(eps)/299792458
        t = transmission if transmission is not None else (.03 if coupled else .985)
        s21 = cmath.rect(t, -phase)
        s11 = .9 if coupled else gamma
        samples.append((f, [[s11, s21], [s21, s11]]))
    return samples


class Adapter(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.data = fixture()
        self.input = self.root / "cutout.json"
        self.coupled = False
        self.change = None
        self.csv = False
        self.commands = []

    def process(self, args, cwd, **kw):
        self.commands.append(args)
        self.assertEqual(kw["env"]["OMP_NUM_THREADS"], "1")
        if args[-1] == "--version":
            return subprocess.CompletedProcess(args, 0, args[0]+" release 123\n")
        fine = cwd.name == "fine"
        if args[0] == "gmsh":
            self.assertTrue((cwd / "model.geo").exists())
            (cwd / "raw.msh").write_text(grid(fine))
        else:
            self.assertIn("$Elements", (cwd / "mesh.msh").read_text())
            deck = json.loads((cwd / args[-1]).read_text())
            out = cwd / deck["Problem"]["Output"]
            out.mkdir()
            (out / "slice.png").write_bytes(b"image")
            (out / "field.vtu").write_bytes(b"volume")
            em.write_json(out / "E.field.json", dict(field="E", units="V/m", axes_mm={"x": [1, 2], "y": [2, 3]},
                                                     values=[2, 5, 6, 1]))
            mode = deck["Problem"]["Type"]
            if mode == "Driven":
                samples = response(self.coupled, self.change if fine else None)
                if self.csv:
                    j = int(out.name[-1])
                    lines = [f"f (GHz),S[1][{j}] (dB),arg(S[1][{j}]) (deg),S[2][{j}] (dB),arg(S[2][{j}]) (deg)"]
                    for f, s in samples:
                        values = [s[i][j-1] for i in range(2)]
                        lines.append(str(f/1e9) + "".join(f",{20*math.log10(abs(x))},{math.degrees(cmath.phase(x))}"
                                                          for x in values))
                    (out / "port-S.csv").write_text("\n".join(lines))
                elif out.name == "out1":
                    em.write_touchstone(out / "ports.s2p", samples, 50)
            else:
                if mode == "Electrostatic":
                    name, header = "terminal-C.csv", "i, C[i][1] (F), C[i][2] (F)"
                else:
                    name, header = "terminal-M.csv", "i, M[i][1] (H), M[i][2] (H)"
                (out / name).write_text(header + "\n1.00e+00, 2e-12, -1e-13\n2.00e+00, -1e-13, 2e-12\n")
        return subprocess.CompletedProcess(args, 0, "")

    def launch(self, mode="Driven", expected=0, binaries=("gmsh", "palace"), extra=()):
        em.write_json(self.input, self.data)
        out = self.root / str(len(list(self.root.iterdir())))
        args = [str(self.input), str(out), "--mode", mode, "--points", "2", *extra]
        with patch.object(em.shutil, "which", side_effect=lambda s: s if s in binaries else None), \
                patch.object(em.subprocess, "run", side_effect=self.process), contextlib.redirect_stdout(io.StringIO()):
            rc = em.main(args)
        result = json.loads((out / "manifest.json").read_text())
        self.assertEqual(rc, expected, result)
        return out, result

    def layered(self):
        model = em.Model(self.data)
        lines = grid(False).splitlines()
        nodes = {int(i): tuple(map(float, q)) for i, *q in
                 (line.split() for line in lines[5:lines.index("$EndNodes")])}
        rows, faces = [], {}
        for line in lines[lines.index("$Elements")+2:-1]:
            ids = list(map(int, line.split()[-4:]))
            tag = model.material(*(sum(col)/4 for col in zip(*(nodes[k] for k in ids))))
            rows.append([*(i-1 for i in ids), tag if tag > 0 else 3, 0 if tag > 0 else -tag-1])
            for face in itertools.combinations(sorted(rows[-1][:4]), 3):
                faces.setdefault(face, []).append(rows[-1][4])
        mesh = dict(schema="kr.em3d.mesh", schema_version=1, units="nm", y_axis="down",
                    nodes=[[round(x*em.MM) for x in q] for q in nodes.values()], tetrahedra=rows,
                    boundary=[[*f, 1] for f, tags in faces.items() if len(tags) == 1],
                    interfaces=sum(len(set(tags)) == 2 for tags in faces.values()), antipads=0)
        self.data.update(mesh=mesh, cache_hits=0)
        self.data["request"]["layered"] = dict(nets=model.nets, components=[], materials=[])
        self.seal()
        return mesh

    def seal(self):
        raw = json.dumps(self.data["mesh"], separators=(",", ":")).encode()
        self.data["request"]["layered"]["mesh_sha256"] = hashlib.sha256(raw).hexdigest()

    def test_layered_offline_mesh(self):
        self.layered()
        out, m = self.launch(binaries=(), expected=2)
        self.assertEqual(list(m["tools"]), ["palace"])
        for level in ("coarse", "fine"):
            folder = out / level
            self.assertFalse((folder / "model.geo").exists())
            self.assertTrue((folder / "mesh.msh").is_file())
            if shutil.which("gmsh"):
                em.invoke(["gmsh", "mesh.msh", "-check", "-nopopup"], folder, 60)
        out, m = self.launch(binaries=("palace",))
        self.assertFalse(any(cmd[0] == "gmsh" for cmd in self.commands))
        a, b = (m["verification"][k] for k in ("coarse", "fine"))
        self.assertEqual(a["port_area_mm2"], [.5, .5])
        self.assertEqual(b["port_area_mm2"], [.5, .5])
        self.assertEqual(b["elements"], 8*a["elements"])
        self.assertEqual(m["mesh"]["method"], "layered")

    def test_layered_refusals(self):
        mesh = self.layered()
        names = self.data["request"]["layered"]["nets"]
        self.data["request"]["layered"]["materials"] = [dict(dk=2.1, df=0.002)]
        model = em.Model(self.data)
        with self.assertRaisesRegex(ValueError, "layered mesh"):
            model.geo(1)
        with self.assertRaisesRegex(ValueError, "material tags"):
            model.material(0, 0, 0)
        deck = em.config(model, "Driven", [1e6, 1e9], 50, 1)
        self.assertEqual(deck["Domains"]["Materials"][-1]["Permittivity"], 2.1)
        names.append("missing")
        with self.assertRaisesRegex(ValueError, "Conductor open"):
            em.layered_mesh(self.root, em.Model(self.data))
        names.pop()
        for field, mutate, reason in (
                ("boundary", lambda a: a.pop(), "Incomplete layered boundary"),
                ("nodes", lambda a: a.append(a[0]), "Duplicate interface node"),
                ("tetrahedra", lambda a: a.pop(len(a)//2), "Unmatched interior face"),
                ("tetrahedra", lambda a: a.append(a[0]), "Non-manifold"),
                ("tetrahedra", lambda a: a[0].__setitem__(0, a[0][1]), "inverted"),
                ("tetrahedra", lambda a: a[0].__setitem__(0, -1), "Invalid layered binding"),
                ("tetrahedra", lambda a: next(r for r in a if r[5] == 1).__setitem__(5, 2), "short")):
            with self.subTest(reason=reason):
                original = json.dumps(mesh[field])
                mutate(mesh[field])
                self.seal()
                with self.assertRaisesRegex(ValueError, reason):
                    em.layered_mesh(self.root, em.Model(self.data))
                mesh[field] = json.loads(original)
        self.seal()
        with self.assertRaisesRegex(ValueError, "element cap"):
            em.layered_mesh(self.root, em.Model(self.data), max_elements=10)
        with self.assertRaisesRegex(ValueError, "memory cap"):
            em.layered_mesh(self.root, em.Model(self.data), memory_mib=1)
        mesh["interfaces"] += 1
        with self.assertRaisesRegex(ValueError, "hash mismatch"):
            em.layered_mesh(self.root, em.Model(self.data))
        self.seal()
        with self.assertRaisesRegex(ValueError, "interface count"):
            em.layered_mesh(self.root, em.Model(self.data))
        del self.data["mesh"]
        with self.assertRaisesRegex(ValueError, "Incomplete layered"):
            em.Model(self.data)

    def test_decks_without_local_tools(self):
        self.data["geometry"].extend([
            dict(kind="segment", layer="F.Cu", net="A", start=[-100000, 1000000],
                 end=[2000000, 1000000], width_nm=300000),
            dict(kind="via", net="GND", at=[2000000, 3000000], layers=["F.Cu", "B.Cu"],
                 diameter_nm=400000, drill_nm=200000)])
        self.data["included"] = list(range(len(self.data["geometry"])))
        out, m = self.launch(expected=2, binaries=())
        self.assertEqual(m["status"], "unavailable")
        self.assertIn("gmsh, palace", m["verification"]["diagnostics"][0])
        self.assertEqual(self.commands, [])
        self.assertEqual(m["tools"]["gmsh"]["license"], "GPL-2.0-or-later")
        geo = (out / "coarse/model.geo").read_bytes()
        self.assertIn(b"BooleanFragments", geo)
        self.assertIn(b"BooleanIntersection", geo)
        other, _ = self.launch(expected=2, binaries=())
        self.assertEqual(geo, (other / "coarse/model.geo").read_bytes())
        self.assertEqual(geo.replace(b"Max = 0.25", b"Max = 0.125"), (out / "fine/model.geo").read_bytes())
        model = em.Model(self.data)
        self.assertEqual(model.material(2, 3, .2), em.AIR)
        self.assertLess(model.material(2.11, 3, .2), 0)
        self.assertEqual(model.material(-.02, 1, .01), em.AIR)
        a, b = [json.loads((out / "fine" / name).read_text()) for name in ("palace.json", "palace-2.json")]
        self.assertEqual(a["Domains"]["Materials"][1]["LossTan"], .015)
        self.assertEqual(a["Solver"]["Driven"]["MaxFreq"], 1)
        for i, deck in enumerate((a, b)):
            ports = deck["Boundaries"]["LumpedPort"]
            self.assertEqual([p["Excitation"] for p in ports], [i == 0, i == 1])
            self.assertEqual(ports[0]["Direction"], "+Z")
            self.assertEqual(ports[0]["R"], 50)

    def test_one_missing_tool_does_not_start_a_solve(self):
        for present, missing in (("gmsh", "palace"), ("palace", "gmsh")):
            self.commands.clear()
            _, m = self.launch(expected=2, binaries=(present,))
            self.assertEqual(self.commands, [[present, "--version"]])
            self.assertFalse(m["tools"][missing]["available"])
            self.assertIn(missing, m["verification"]["diagnostics"][0])
            self.assertEqual(m["tools"][present]["version"], present+" release 123")

    def test_driven_microstrip_and_coupled_pair(self):
        for coupled in (False, True):
            self.coupled = self.csv = coupled
            self.data = fixture(coupled)
            out, m = self.launch()
            report = m["verification"]
            self.assertEqual(report["verdict"], "pass")
            self.assertEqual(report["relative_delta"], 0)
            self.assertEqual(report["cutout_sha256"], hashlib.sha256(self.input.read_bytes()).hexdigest())
            self.assertEqual(m["tools"]["palace"]["version"], "palace release 123")
            self.assertEqual(m["tools"]["palace"]["license"], "Apache-2.0")
            a, b = report["coarse"], report["fine"]
            self.assertGreater(b["elements"], a["elements"])
            self.assertEqual(b["invalid_elements"], 0)
            self.assertEqual(b["port_area_mm2"], [.5, .5])
            self.assertEqual([p["name"] for p in b["ports"]], ["P1", "P2"])
            self.assertEqual({f["dimension"] for f in b["fields"]}, {2, 3})
            field = next(f for f in b["fields"] if f.get("field") == "E")
            self.assertEqual((field["minimum"], field["maximum"], field["units"]), (1, 6, "V/m"))
            self.assertEqual((out/a["touchstone"]).read_bytes(), (out/b["touchstone"]).read_bytes())
            self.assertEqual(b["touchstone_sha256"], hashlib.sha256((out/b["touchstone"]).read_bytes()).hexdigest())
            s = em.touchstone(out/b["touchstone"], 2, 50)[-1][1]
            if coupled:
                self.assertLess(abs(s[1][0]), .05)
                self.assertGreater(abs(s[0][0]), .8)
            else:
                self.assertLess(abs(s[0][0]), .02)
                self.assertGreater(abs(s[1][0]), .98)
                self.assertAlmostEqual(cmath.phase(s[1][0]), -.073, delta=.002)
            self.assertEqual(len(json.loads((out/b["rlgc"]).read_text())["rows"]), 4)

    def test_static_matrices(self):
        self.data = fixture(True)
        for mode, key, group in (("Electrostatic", "C_F", "Terminal"), ("Magnetostatic", "L_H", "SurfaceCurrent")):
            out, m = self.launch(mode, extra=["--em-solver", "palace"])
            self.assertIn(group, json.loads((out/"fine/palace.json").read_text())["Boundaries"])
            result = m["verification"]["fine"]
            self.assertEqual(result["metric"], 2e-12)
            self.assertAlmostEqual(result["max_sigma_upper"], 1)
            self.assertEqual(json.loads((out/result["rlgc"]).read_text())[key][1][0], -1e-13)
            self.assertNotIn("touchstone", result)

    def test_duplicate_layers_and_geometry(self):
        self.data["stackup"].append(dict(copper="F.Cu", thickness_nm=17000))
        with self.assertRaisesRegex(ValueError, "Duplicate copper layer"):
            em.Model(self.data)
        self.data["stackup"].pop()
        self.data["included"].append(0)
        with self.assertRaisesRegex(ValueError, "Duplicate geometry index"):
            em.Model(self.data)

    def test_invalid_via(self):
        via = dict(kind="via", net="GND", at=[2000000, 3000000], diameter_nm=400000)
        self.data["included"].append(len(self.data["geometry"]))
        self.data["geometry"].append(via)
        for drill, layers in ((0, ["F.Cu", "B.Cu"]), (400000, ["F.Cu", "B.Cu"]),
                              (500000, ["F.Cu", "B.Cu"]), (200000, []), (200000, ["F.Cu"]),
                              (200000, ["F.Cu", "F.Cu"])):
            with self.subTest(drill=drill, layers=layers):
                via.update(drill_nm=drill, layers=layers)
                with self.assertRaisesRegex(ValueError, "Invalid via"):
                    em.Model(self.data)

    def test_non_plated_hole_has_no_copper_or_terminal(self):
        pad = self.data["geometry"][2]
        hole = dict(pad, type="np_thru_hole", size=[0, 0], shape="", at=[2000000, 3000000],
                    drill=[200000, 200000], layers=["F.Cu", "B.Cu"])
        del hole["corner_ratio"]
        self.data["included"].append(len(self.data["geometry"]))
        self.data["geometry"].append(hole)
        model = em.Model(self.data)
        self.assertEqual(len(model.pads), 4)
        self.assertEqual(model.material(2, 3, .25), em.AIR)
        self.assertEqual(model.material(2.11, 3, .25), 2)
        self.assertEqual(model.material(2, 3, .55), em.AIR)

    def test_rect_pad_ignores_corner_ratio(self):
        pad = self.data["geometry"][2]
        original = em.Model(self.data).geo(.25)
        pad["corner_ratio"] = .4
        self.assertEqual(em.Model(self.data).geo(.25), original)

    def test_bad_static_matrix(self):
        (self.root/"out1").mkdir()
        f = self.root/"out1/terminal-C.csv"
        for header, rows, error in (("i,2,1", "1,2,1\n2,1,2", "column order"),
                                    ("i,1,2", "1,2,1\n2,1,0", "Nonpositive"),
                                    ("i,1,2", "1,2,1\n2,0,2", "Asymmetric")):
            f.write_text(header + "\n" + rows)
            with self.assertRaisesRegex(ValueError, error):
                em.static(self.root, "Electrostatic", 2, 50, 1e6)

    def test_invalid_checks_and_port_orientation(self):
        _, m = self.launch(extra=["--scattering-tolerance", "nan"], expected=1)
        self.assertIn("Invalid verification tolerance", m["verification"]["diagnostics"][0])
        self.assertFalse(self.commands)
        pad = self.data["geometry"][3]
        pad.update(shape="roundrect", corner_ratio=.2, rotation_deg=90, at=[1000000, 3000000], layers=["F.Cu"])
        self.data["request"]["ports"][0]["return"]["layer"] = "F.Cu"
        model = em.Model(self.data)
        self.assertEqual(model.ports[0]["direction"], "+Y")
        self.assertAlmostEqual(model.ports[0]["hi_mm"][1], 2.5)

    def test_downgrade(self):
        for t, reason in ((1.1, "Passivity"), (.5, "Relative delta"), (0, "Undefined relative")):
            self.change = t
            _, m = self.launch(expected=1)
            self.assertEqual(m["status"], "unresolved")
            self.assertIn(reason, m["verification"]["diagnostics"][0])
            if t == .5:
                self.assertAlmostEqual(m["verification"]["relative_delta"], .97)
        self.data["request"]["ports"][0]["return"]["net"] = "absent"
        _, m = self.launch(expected=1)
        self.assertIn("terminal", m["verification"]["diagnostics"][0])

    def test_zone_bridge_and_excluded_copper(self):
        zone = self.data["geometry"][0]
        points = zone["fills"][0]["points"]
        hole = [[1500000, 1500000], [1500000, 2500000], [2500000, 2500000], [2500000, 1500000]]
        zone["cutouts"] = [hole]
        zone["fills"][0]["points"] = [points[0], *hole, hole[0], *points]
        self.data["geometry"].append(dict(kind="arc", net="A"))
        model = em.Model(self.data)
        self.assertEqual(model.material(2, 2, .55), em.AIR)
        self.assertLess(model.material(1, 1, .55), 0)
        self.data["included"].append(len(self.data["geometry"])-1)
        with self.assertRaisesRegex(ValueError, "Unsupported geometry"):
            em.Model(self.data)

    def test_bad_mesh_and_failed_subprocess(self):
        model = em.Model(self.data)
        raw = self.root / "raw.msh"
        contents = grid(False).replace("$Elements\n1680", "$Elements\n1681\n0 2 2 0 1 1 2 3")
        raw.write_text(contents)
        model.ports[0]["lo_mm"][0] = .95
        with self.assertRaisesRegex(ValueError, "Incomplete mesh"):
            em.mesh(self.root, model)
        raw.write_text("$Nodes\n1\n1 0 0 0\n$Elements\n1\n1 4 0 1 1 1 1")
        with self.assertRaisesRegex(ValueError, "Degenerate"):
            em.mesh(self.root, model)
        self.process = lambda *args, **kw: subprocess.CompletedProcess([], 9, "error in solver")
        _, m = self.launch(expected=1)
        self.assertIn("exit 9: error in solver", m["verification"]["diagnostics"][0])

    def test_passivity_uses_all_modes_and_checks_reciprocity(self):
        with self.assertRaisesRegex(ValueError, "Passivity"):
            em.audit([(1, [[.6, .6], [.6, .6]])], .001)
        with self.assertRaisesRegex(ValueError, "Reciprocity"):
            em.audit([(1, [[0, .7], [.6, 0]])], .001)
        with self.assertRaisesRegex(ValueError, "Imaginary DC"):
            em.audit([(0, [[.1j]])], .001)
        with self.assertRaisesRegex(ValueError, "more elements"):
            em.compare({"elements": 4}, {"elements": 4})
        with self.assertRaisesRegex(ValueError, "solver_version"):
            em.compare(dict(elements=4, solver_version="a"), dict(elements=5, solver_version="b"))

    def test_network_order_units_reference_and_continuations(self):
        p = self.root / "test.s2p"
        p.write_text("# MHz S MA R 50\n1 0 0 0.5 90 ! S21\n0.4 180 0 0\n")
        f, s = em.touchstone(p, 2, 50)[0]
        self.assertEqual(f, 1e6)
        self.assertAlmostEqual(s[1][0], .5j)
        self.assertAlmostEqual(s[0][1], -.4)
        with self.assertRaisesRegex(ValueError, "reference"):
            em.touchstone(p, 2, 75)
        s = [[complex(i, j) for j in range(3)] for i in range(3)]
        em.write_touchstone(p, [(1, s)], 50)
        self.assertEqual(em.touchstone(p, 3, 50), [(1, s)])

    def test_import_rlgc_with_explicit_units(self):
        (self.root/"out1").mkdir()
        path = self.root/"out1/rlgc.csv"
        path.write_text("hz,port,R_ohm,L_H,G_S,C_F\n1000000,1,1,2e-9,0,1e-12\n1000000,2,2,1e-9,0,2e-12\n")
        data, low = em.rlgc(self.root, response()[:1], 50)
        self.assertEqual(data["model"], "rlgc.csv")
        self.assertEqual(low, 1)
        self.assertEqual(data["rows"][1]["C_F"], 2e-12)
        # A separate run has only a JSON export.
        other = self.root/"other"
        (other/"out1").mkdir(parents=True)
        em.write_json(other/"out1/rlgc.json", data["rows"])
        self.assertEqual(em.rlgc(other, response()[:1], 50)[0]["rows"], data["rows"])
        data["rows"][0]["R_ohm"] = -1
        em.write_json(other/"out1/rlgc.json", data["rows"])
        with self.assertRaisesRegex(ValueError, "Negative RLGC"):
            em.rlgc(other, response()[:1], 50)

    def test_palace_csv_frequency_precision(self):
        out = self.root/"out1"
        out.mkdir()
        path = out/"port-S.csv"
        header = "f (GHz), |S[1][1]| (dB), arg(S[1][1]) (deg.)"
        path.write_text(header+"\n1.12345679e-01,-20,90\n")
        samples = em.driven(self.root, 1, 50, [112345678.6])
        self.assertAlmostEqual(samples[0][1][0][0], .1j)
        path.write_text(header+"\n1.12345679e-01,-20,90\n1.12345679e-01,-20,90\n")
        with self.assertRaisesRegex(ValueError, "Wrong Palace frequency"):
            em.driven(self.root, 1, 50, [112345678.6, 112345679])

    def test_caps_and_edge_mesh(self):
        for args, reason in ((["--max-elements", "1"], "estimate exceeds element cap"),
                             (["--max-elements", "0"], "Invalid element cap"),
                             (["--memory-mib", "0"], "Memory cap"),
                             (["--mesh-mm", "1.6", "--max-elements", "1000"], "1680 elements"),
                             (["--edge-mesh-mm", ".2", "1"], "Invalid edge mesh"),
                             (["--slice-grid", "1"], "Driven slice"),
                             (["--short-last-port"], "Short requires")):
            with self.subTest(args=args):
                self.commands.clear()
                _, m = self.launch(extra=args, expected=1)
                self.assertIn(reason, m["verification"]["diagnostics"][0])
                self.assertFalse(any("-np" in cmd for cmd in self.commands))
        out, m = self.launch(extra=["--mesh-mm", "1.6", "--edge-mesh-mm", ".24", "1.4", "--order", "2"])
        self.assertEqual(m["mesh"]["order"], 2)
        for level, size in (("coarse", "1.6"), ("fine", "0.8")):
            geo = (out/level/"model.geo").read_text()
            self.assertIn("Field[2].SizeMin = 0.24", geo)
            self.assertIn("Field[2].SizeMax = "+size, geo)
            self.assertIn("Field[2].DistMax = 1.4", geo)
            self.assertEqual(json.loads((out/level/"palace.json").read_text())["Solver"]["Order"], 2)

    @unittest.skipUnless(sys.platform.startswith("linux"), "Linux address space limit")
    def test_memory_cap(self):
        _, m = self.launch(extra=["--memory-mib", "1"], expected=1)
        self.assertIn("memory cap", m["verification"]["diagnostics"][0])
        self.assertFalse(any("-np" in cmd for cmd in self.commands))
        # Read the actual limit from a fresh child without changing the test runner.
        result = em.invoke([sys.executable, "-c", "import resource; print(resource.getrlimit(resource.RLIMIT_AS)[0])"],
                           self.root, 10, 256)
        self.assertEqual(int(result), 256*1024**2)

    def test_solver_warnings_with_zero_exit(self):
        for line in ("Linear solver did not converge, norm(Ax-b)/norm(b) = 9.365e+01!",
                     "PCG solver did NOT converge in 100 iterations", "Error   : No elements in volume"):
            with patch.object(em.subprocess, "run", return_value=subprocess.CompletedProcess([], 0, line)):
                with self.assertRaises(ValueError) as error:
                    em.invoke(["solver"], self.root, 1)
                self.assertEqual(str(error.exception), line)

    def test_short_and_slice(self):
        model = em.Model(self.data)
        deck = em.config(model, "Magnetostatic", [1e6], 50, 1, short_last=True)
        self.assertIn(model.ports[1]["attribute"], deck["Boundaries"]["PEC"]["Attributes"])
        self.assertEqual(len(deck["Boundaries"]["SurfaceCurrent"]), 1)
        self.assertEqual(deck["Solver"]["Magnetostatic"]["Save"], 1)
        self.data = fixture(True)
        _, m = self.launch(mode="Magnetostatic", extra=["--short-last-port"], expected=1)
        self.assertIn("through line", m["verification"]["diagnostics"][0])
        deck = em.config(model, "Driven", [1e6, 1e9], 50, 1, grid=2)
        probes = deck["Domains"]["Postprocessing"]["Probe"]
        self.assertEqual([(p["Index"], p["Center"][:2]) for p in probes],
                         [(1, [1, 1]), (2, [1, 3]), (3, [3, 1]), (4, [3, 3])])
        out = self.root/"out1"
        out.mkdir()
        header = ["f (GHz)"] + [f"{part}{{E_{axis}[{i}]}} (V/m)" for i in range(1, 5)
                                for axis in "xyz" for part in ("Re", "Im")]
        csv = out/"probe-E.csv"
        csv.write_text(", ".join(header)+"\n1"+",3,0,0,4,0,0"*4+"\n")
        em.export_slice(self.root, model, 2, 1e9)
        field = json.loads((out/"E.field.json").read_text())
        self.assertEqual(field["values"], [5]*4)
        self.assertAlmostEqual(field["z_mm"], .285)
        with self.assertRaisesRegex(ValueError, "frequency"):
            em.export_slice(self.root, model, 2, 2e9)
        csv.write_text(csv.read_text().replace("V/m", "mV/m"))
        with self.assertRaisesRegex(ValueError, "probes"):
            em.export_slice(self.root, model, 2, 1e9)

    @unittest.skipUnless(shutil.which("gmsh"), "Needs local Gmsh")
    def test_live_via_and_cutout(self):
        zone = self.data["geometry"][0]
        points = zone["fills"][0]["points"]
        hole = [[1500000, 1700000], [1500000, 2300000], [2500000, 2300000], [2500000, 1700000]]
        zone["cutouts"] = [hole]
        zone["fills"][0]["points"] = [points[0], *hole, hole[0], *points]
        self.data["included"].append(len(self.data["geometry"]))
        self.data["geometry"].append(dict(kind="via", net="GND", at=[2000000, 3000000],
                                         layers=["F.Cu", "B.Cu"], diameter_nm=400000, drill_nm=200000))
        model = em.Model(self.data)
        for size in (1.6, .8):
            (self.root/"model.geo").write_text(model.geo(size, (.24, 1.4)))
            em.invoke(["gmsh", "-3", "-nt", "1", "model.geo", "-o", "raw.msh"], self.root, 60)
            stats = em.mesh(self.root, model)
            for area in stats["port_area_mm2"]:
                self.assertAlmostEqual(area, .5)
            # Check the actual exported PEC faces at both barrel radii and the cut wall.
            lines = (self.root/"mesh.msh").read_text().splitlines()
            nodes = {int(i): tuple(map(float, xyz)) for i, *xyz in
                     (row.split() for row in lines[5:lines.index("$EndNodes")])}
            ground = 2 + model.nets.index("GND")
            faces = [list(map(int, row.split())) for row in lines[lines.index("$Elements")+2:-1]]
            pts = [nodes[k] for row in faces if row[1] == 2 and row[3] == ground for k in row[5:]]
            for r in (.1, .12):
                self.assertTrue(any(math.isclose(math.hypot(x-2, y-3), r) and .035 <= z <= .535
                                    for x, y, z in pts))
            self.assertTrue(any(math.isclose(x, 1.5) and 1.7 <= y <= 2.3 for x, y, z in pts))

    def live(self, coupled, mode, *extra):
        em.write_json(self.input, fixture(coupled))
        out = self.root / (mode+str(coupled))
        with contextlib.redirect_stdout(io.StringIO()):
            rc = em.main([str(self.input), str(out), "--mode", mode, "--points", "3", "--mesh-mm", "1.6",
                          "--edge-mesh-mm", ".24", "1.4", "--order", "2", "--max-elements", "50000", *extra])
        report = json.loads((out/"manifest.json").read_text())["verification"]
        self.assertEqual(rc, 0, report["diagnostics"])
        self.assertEqual(report["verdict"], "pass")
        self.assertLessEqual(report["relative_delta"], .05)
        for level in ("coarse", "fine"):
            self.assertLessEqual(report[level]["max_sigma_upper"], 1.001)
            self.assertLessEqual(report[level]["max_reciprocity_error"], .001)
        return out, report["fine"]

    @unittest.skipUnless(shutil.which("gmsh") and shutil.which("palace"), "Needs local Gmsh and Palace")
    def test_live_lines(self):
        for coupled in (False, True):
            out, fine = self.live(coupled, "Driven", "--slice-grid", "8")
            self.assertEqual({field["dimension"] for field in fine["fields"]}, {2, 3})
            samples = em.touchstone(out/fine["touchstone"], 2, 50)
            self.assertEqual([f for f, _ in samples], [1e6, 500.5e6, 1e9])
            s = samples[-1][1]
            if coupled:
                self.assertLess(abs(s[1][0]), .05)
                self.assertGreater(abs(s[1][0]), .001)
                self.assertGreater(abs(s[0][0]), .9)
            else:
                self.assertLess(abs(s[0][0]), .05)
                self.assertGreater(abs(s[1][0]), .98)
                # The copper extends 0.5 mm past each port center.
                eps = 2.5 + 1.5/math.sqrt(7)
                delay = .003*math.sqrt(eps)/299792458
                self.assertAlmostEqual(cmath.phase(s[1][0]), -2*math.pi*1e9*delay, delta=.015)

                # Solve the same line on an independent grid with matched faces.
                self.layered()
                em.write_json(self.input, self.data)
                layered = self.root / "layered"
                with contextlib.redirect_stdout(io.StringIO()):
                    rc = em.main([str(self.input), str(layered), "--points", "3", "--order", "2"])
                report = json.loads((layered / "manifest.json").read_text())["verification"]
                self.assertEqual(rc, 0, report["diagnostics"])
                result = em.touchstone(layered / report["fine"]["touchstone"], 2, 50)
                for (f, reference), (hz, actual) in zip(samples, result, strict=True):
                    self.assertEqual(hz, f)
                    for i, j in itertools.product(range(2), repeat=2):
                        self.assertLessEqual(abs(actual[i][j] - reference[i][j]), .01)

    @unittest.skipUnless(shutil.which("gmsh") and shutil.which("palace"), "Needs local Gmsh and Palace")
    def test_live_static(self):
        out, fine = self.live(True, "Electrostatic")
        c = json.loads((out/fine["rlgc"]).read_text())["C_F"]
        self.assertTrue(3e-13 < c[0][0] < 6e-13)
        self.assertLess(c[0][1], 0)
        out, fine = self.live(False, "Magnetostatic", "--short-last-port")
        self.assertEqual(len(fine["ports"]), 1)
        self.assertTrue(5e-10 < fine["metric"] < 9e-10)


if __name__ == "__main__":
    unittest.main()
