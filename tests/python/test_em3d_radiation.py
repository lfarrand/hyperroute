# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
import contextlib
import copy
import csv
import io
import json
import math
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import em3d_radiation as em


def scene(boundary="ABC"):
    contour = [[0, 0], [8000000, 0], [8000000, 6000000], [0, 6000000]]
    shape = [[1800000, 1000000], [6200000, 1000000], [6200000, 5000000], [1800000, 5000000]]
    at = [2900000, 3000000]
    signal = dict(net="SIG", at=at, layer="F.Cu", pad=dict(ref="J1", number="1"))
    ground = dict(net="GND", at=at, layer="B.Cu")
    port = {"signal": signal, "return": ground, "name": "feed"}
    geometry = [dict(signal, kind="pad", shape="custom", anchor="circle", polygons=[shape],
                     layers=["F.Cu"], size=[600000, 600000], type="smd", offset=[0, 0],
                     rotation_deg=0, drill=[0, 0]),
                dict(kind="zone", net="GND", fills=[dict(layer="B.Cu", points=contour)])]
    stack = [dict(copper="F.Cu", thickness_nm=100000),
             dict(dielectric="core", height_nm=800000, dk=3.4, df=.015),
             dict(copper="B.Cu", thickness_nm=100000)]
    board = dict(schema="kr.em3d.cutout", schema_version=1, units="nm", y_axis="down",
                 clip_nm=[0, 0, 8000000, 6000000], stackup=stack, included=[0, 1], excluded=[],
                 geometry=geometry, request=dict(ports=[port], boundary_padding_nm=10000000))
    feed = dict(kind="lumped", passive=False, normal=1, width_nm=300000, ohm=50, offset_nm=0,
                signal_nm=at+[100000], return_nm=at+[900000])
    return dict(schema="kr.em3d.cutout", schema_version=2, units="nm", board=board, order=1,
                boundary=boundary, hz=[8e9, 10e9, 12e9], pitch_nm=[3000000, 1500000],
                origin_nm=[4000000, 3000000, 500000], copper_s_m=5.8e7, contours_nm=[contour],
                objects=[], mask=[], ports=[feed],
                airbox_nm=[[-10000000]*3, [18000000, 16000000, 11000000]])


class RadiationTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)
        self.scene = scene()
        self.scene["hz"] = [10e9]
        self.model = em.Model(self.scene)

    def test_polygon_and_fill(self):
        m = self.model
        self.assertEqual(m.nets, ["GND", "SIG"])
        self.assertEqual(m.material(6, 2, .05), -3)
        self.assertEqual(m.material(1, 2, .05), 1)
        self.assertEqual(m.material(.1, .1, .95), -2)
        self.assertEqual(m.material(.1, .1, .6), 2)
        self.assertEqual(m.ports[0]["direction"], "+Z")
        self.assertAlmostEqual(m.ports[0]["hi_mm"][1], 3.15)
        self.assertIn("BooleanFragments", m.geo(1))

    def test_assembly(self):
        s = self.scene
        s["mask"] = [dict(side="F.Mask", height_nm=20000, dk=3, df=.01)]
        s["objects"] = [dict(name="post", low_nm=[4900000, 2800000, -4000000],
                             high_nm=[5300000, 3200000, 0], net="SIG", conductivity_s_m=5.8e7),
                        dict(name="case", low_nm=[0, 0, -5000000], high_nm=[4000000, 4000000, -4100000],
                             dk=2, df=.01, net="", conductivity_s_m=0)]
        s["airbox_nm"][0][2] = -15000000
        m = em.Model(s)
        self.assertEqual(m.material(5, 3, 4), -3)
        self.assertEqual(m.material(2, 2, .5), 4)
        self.assertEqual(m.material(1, 1, 4.99), 3)
        self.assertAlmostEqual(m.ports[0]["lo_mm"][2], 5.1)
        s["objects"][0]["conductivity_s_m"] = 42
        with self.assertRaisesRegex(ValueError, "conductivity"):
            em.Model(s)

    def test_post_must_reach_the_electrical_sheet(self):
        s = self.scene
        s["boundary"] = "PML_8"
        s["objects"] = [dict(name="post", low_nm=[4900000, 2800000, -4000000],
                             high_nm=[5300000, 3200000, 0], net="SIG", conductivity_s_m=5.8e7)]
        s["airbox_nm"][0][2] = -14000000
        with self.assertRaisesRegex(ValueError, "does not reach"):
            em.openems_grid(em.Model(s), 800000)
        s["objects"][0]["high_nm"][2] = 100000
        lines, _ = em.openems_grid(em.Model(s), 800000)
        self.assertIn(-4000000, lines[2])

    def test_cutout_and_broken_return(self):
        for mutate in ("clip", "thin", "slot", "shift", "missing", "wrong"):
            s = copy.deepcopy(self.scene)
            board = s["board"]
            if mutate == "clip":
                board["excluded"] = [1]
            elif mutate == "thin":
                board["request"]["boundary_padding_nm"] = 7000000
            elif mutate == "slot":
                board["geometry"][1]["fills"][0]["points"] = [[0, 0], [8000000, 0], [0, 1000000]]
            elif mutate == "shift":
                s["ports"][0]["return_nm"][2] += 300000
            elif mutate == "missing":
                s["ports"].clear()
            else:
                s["schema_version"] = 1
            with self.subTest(mutate=mutate), self.assertRaises(ValueError):
                em.Model(s)

    def test_void_stays_air(self):
        self.scene["contours_nm"].append([[500000, 500000], [1000000, 500000],
                                         [1000000, 1000000], [500000, 1000000]])
        m = em.Model(self.scene)
        self.assertEqual(m.material(.7, .7, .6), 1)
        self.scene["boundary"] = "PML_8"
        with self.assertRaisesRegex(ValueError, "void"):
            em.openems_grid(m, 600000)

    def test_palace_version_power_and_abc(self):
        for version, power in (("v0.20.1", 1), ("v0.20.0", 2)):
            with self.assertRaises(ValueError):
                em.palace_config(self.model, 0, 4, 8, version, power)
        self.scene["boundary"] = "PML_8"
        with self.assertRaisesRegex(ValueError, "no PML"):
            em.palace_config(self.model, 0, 4, 8, "v0.20.0")
        self.scene["boundary"] = "ABC"
        config = em.palace_config(self.model, 0, 4, 8, "v0.20.0", adaptive_tol=.001)
        self.assertEqual(config["Solver"]["Driven"]["AdaptiveTol"], .001)
        bounds = config["Boundaries"]
        self.assertEqual(bounds["Absorbing"]["Order"], 1)
        self.assertEqual(len(bounds["Postprocessing"]["FarField"]["ThetaPhis"]), 26)
        self.assertTrue(bounds["LumpedPort"][0]["Excitation"])
        self.assertEqual(bounds["Conductivity"][1]["Conductivity"], 5.8e7)
        self.assertNotIn("PEC", bounds)

    def test_modal_face_never_becomes_a_lumped_gap(self):
        m = self.model
        m.ports[0].update(kind="coax", offset_nm=2000)
        face = dict(planar=True, external=True, closed_return=True, normal=1, attribute=4)
        for bad in (None, dict(face, external=False), dict(face, closed_return=False), dict(face, normal=-1)):
            with self.assertRaisesRegex(ValueError, "modal face"):
                em.palace_config(m, 0, 4, 8, "v0.20.0", wave_faces={"feed": bad})
        config = em.palace_config(m, 0, 4, 8, "v0.20.0", wave_faces={"feed": face})
        self.assertEqual(config["Boundaries"]["WavePort"][0]["Offset"], .002)
        self.assertNotIn("LumpedPort", config["Boundaries"])
        m.ports[0]["kind"] = "unknown"
        with self.assertRaisesRegex(ValueError, "unsupported mode"):
            em.palace_config(m, 0, 4, 8, "v0.20.0")

    def test_modal_mesh_volume_and_orientation(self):
        # Tetrahedralize a cube with a one-cell interior cavity. The cavity's
        # positive X wall is the port. Its four sides contact two conductors.
        from itertools import combinations, permutations, product
        from types import SimpleNamespace
        nodes = {p: i for i, p in enumerate(product(range(-1, 3), repeat=3), 1)}
        elements, boundary = [], set()
        for base in product(range(-1, 2), repeat=3):
            if base == (0, 0, 0):
                continue
            for axes in permutations(range(3)):
                point = list(base)
                ids = [nodes[base]]
                for axis in axes:
                    point[axis] += 1
                    ids.append(nodes[tuple(point)])
                elements.append((4, 1, *ids))
                boundary.symmetric_difference_update(combinations(sorted(ids), 3))
        xyz = {i: p for p, i in nodes.items()}
        for tri in sorted(boundary):
            x, y, z = zip(*(xyz[k] for k in tri))
            if any(min(v) == max(v) and min(v) in (-1, 2) for v in (x, y, z)):
                tag = 1
            elif min(x) == max(x) == 1:
                tag = 4
            else:
                tag = 3 if min(z) == max(z) == 1 else 2
            elements.append((2, tag, *tri))
        path = self.folder / "mesh.msh"
        lines = ["$MeshFormat", "2.2 0 8", "$EndMeshFormat", "$Nodes", str(len(nodes))]
        lines.extend(f"{i} {x} {y} {z}" for (x, y, z), i in nodes.items())
        lines.extend(["$EndNodes", "$Elements", str(len(elements))])
        lines.extend(f"{i} {kind} 2 {tag} {tag} " + " ".join(map(str, ids))
                     for i, (kind, tag, *ids) in enumerate(elements, 1))
        path.write_text("\n".join(lines + ["$EndElements"]))
        port = dict(self.model.ports[0], normal=1, kind="microstrip", lo_mm=[1, 0, 0])
        m = SimpleNamespace(plies=[], nets=["GND", "SIG"], ports=[port],
                            clip=(0, 0, 1, 1), air=1, depth=1, material=lambda *p: 1)
        result = em.modal_mesh(path, m)
        self.assertEqual(result["wave_faces"]["feed"]["attribute"], 4)
        port["normal"] = -1
        with self.assertRaisesRegex(ValueError, "wrong plane"):
            em.modal_mesh(path, m)

    def test_wave_power_and_passive_branches(self):
        self.write_output(self.folder)
        self.model.ports[0]["kind"] = "coax"
        (self.folder / "surface-F.csv").write_text(
            "f (GHz),Φ_pow[1] (W),Φ_pow[2] (W)\n10,0.01,-0.75\n", encoding="utf-8")
        for suffix in ("I", "V"):
            (self.folder / f"port-{suffix}.csv").unlink()
        item, = em.palace_bins(self.folder, self.model, 0, 2, 4)
        self.assertEqual(item["accepted_w"], .75)
        self.assertEqual(em.branches(dict(ohm=0, henry=1e-9, farad=2e-12)), dict(L=1e-9, C=2e-12))

    def test_pml_and_launch(self):
        m = self.model
        with self.assertRaisesRegex(ValueError, "PML_8"):
            em.openems_grid(m, 600000)
        self.scene["boundary"] = "PML_8"
        lines, info = em.openems_grid(m, 600000)
        self.assertEqual(info["elements"], math.prod(map(len, lines)))
        self.assertIn(2900000, lines[0])
        self.assertIn(3150000, lines[1])
        self.assertLess(lines[2][11], 0)
        self.assertGreater(lines[2][-12], 1000000)
        m.ports[0]["kind"] = "microstrip"
        with self.assertRaisesRegex(ValueError, "mode"):
            em.openems_grid(m, 600000)

    def write_output(self, folder, incident=10, drop=False):
        def table(name, header, rows):
            with (folder / name).open("w", newline="", encoding="utf-8") as stream:
                w = csv.writer(stream)
                w.writerow(header)
                w.writerows(rows)
        header = ["f (GHz)", "exc", "theta (deg.)", "phi (deg.)"] + [
            f"r*{part}{{E_{axis}}} (V)" for axis in "xyz" for part in ("Re", "Im")]
        rows = [[10, 1, t, p, 1, 0, 0, -1, 0, 0] for t in (0, 90, 180)
                for p in ([0, 90, 180, 270] if t == 90 else [0])]
        table("farfield-rE.csv", header, rows[:-1] if drop else rows)
        table("port-S.csv", ["f (GHz)", "|S[1][1]| (dB)", "arg(S[1][1]) (deg.)"],
              [[10, 20*math.log10(.5), 0]])
        for key, unit, inc, total in (("V", "V", incident, 15), ("I", "A", .2, .3)):
            table(f"port-{key}.csv", ["f (GHz)", f"{key}_inc[1] ({unit})",
                  f"Re{{{key}[1]}} ({unit})", f"Im{{{key}[1]}} ({unit})"], [[10, inc, total, 0]])
        power = 4*math.pi*(2 - math.sqrt(.5))/(2*em.Z0)
        table("surface-F.csv", ["f (GHz)", "Φ_pow[1] (W)"], [[10, power]])

    def test_cartesian_csv_and_norton_power(self):
        self.write_output(self.folder)
        self.model.origin = [0, 0, 0]
        item, = em.palace_bins(self.folder, self.model, 0, 2, 4)
        self.assertAlmostEqual(item["accepted_w"], .75)
        self.assertEqual(item["fields"][0], [[1, 0], [0, -1]])
        self.assertAlmostEqual(complex(*item["fields"][1][0]), -1j)
        self.assertAlmostEqual(complex(*item["fields"][1][1]), -1)
        self.assertAlmostEqual(em.summary(item, 2, 4)[0], item["flux_w"])
        self.write_output(self.folder, incident=5)
        with self.assertRaisesRegex(ValueError, "1 W"):
            em.palace_bins(self.folder, self.model, 0, 2, 4)
        self.write_output(self.folder, drop=True)
        with self.assertRaisesRegex(ValueError, "incomplete sphere"):
            em.palace_bins(self.folder, self.model, 0, 2, 4)

    def test_two_mesh_and_prom_checks(self):
        def execute(cmd, cwd, log):
            if cmd[0] == "gmsh":
                (cwd / "mesh.msh").touch()
            elif cmd[1] == "--version":
                return "Palace version: v0.20.0"
            else:
                output = cwd / json.loads((cwd / cmd[1]).read_text())["Problem"]["Output"]
                output.mkdir()
                self.write_output(output)
        with patch.object(em, "execute", execute), patch.object(em.shutil, "which", return_value="tool"), \
                patch.object(em.fem, "mesh", side_effect=[dict(elements=10), dict(elements=25)]):
            em.run(self.scene, self.folder, "palace", 2, 4, .001)
        self.assertTrue((self.folder / "mesh-check.json").exists())
        data = json.loads((self.folder / "fine/drive-1/fields.json").read_text())
        self.assertEqual(data["convention"], "exp(+jwt)")
        self.assertEqual(data["source"], "feed")
        self.assertEqual(len(data["bins"][0]["fields"]), 12)

    def test_mesh_power_and_resonance(self):
        self.write_output(self.folder)
        bins = em.palace_bins(self.folder, self.model, 0, 2, 4)
        for key, val in (("hz", 11e9), ("accepted_w", .001), ("s11", [.6, 0]), ("flux_w", .7)):
            with self.subTest(key=key), self.assertRaises(ValueError):
                em.compare(bins, [dict(bins[0], **{key: val})], 2, 4)
        b = copy.deepcopy(bins[0])
        b["fields"][4][0] = [1.5, 0]
        del b["flux_w"]
        with self.assertRaisesRegex(ValueError, "gain"):
            em.compare(bins, [b], 2, 4)

    def test_cli_unavailable_and_unresolved(self):
        with patch.object(em.shutil, "which", return_value=None), contextlib.redirect_stderr(io.StringIO()):
            for solver, boundary in (("openems", "PML_8"), ("palace", "ABC")):
                path = self.folder / "scene.json"
                self.scene.update(boundary=boundary, pitch_nm=[800000, 400000])
                path.write_text(json.dumps(self.scene))
                args = [str(path), str(self.folder / solver), "--solver", solver]
                self.assertEqual(em.main(args), 2)
                path.write_text("{}")
                self.assertEqual(em.main(args), 1)
        self.assertEqual(em.execute([sys.executable, "-c", "print(42)"], self.folder, "log").strip(), "42")
        with self.assertRaises(ValueError):
            em.execute([sys.executable, "-c", "raise SystemExit(1)"], self.folder, "log2")

    def test_openems_recording_and_decay(self):
        from types import SimpleNamespace
        from unittest.mock import MagicMock
        solver = MagicMock()
        structure = MagicMock()
        port = solver.AddLumpedPort.return_value
        port.P_inc, port.P_acc, port.uf_inc, port.uf_ref = [1], [.75], [10], [5]
        surface = solver.CreateNF2FFBox.return_value
        amp = math.sqrt(.75*em.Z0/(4*math.pi))
        surface.CalcNF2FF.return_value = SimpleNamespace(E_theta=[SimpleNamespace(flat=[amp]*12)],
            E_phi=[SimpleNamespace(flat=[-1j*amp]*12)], Prad=[.75])
        self.scene.update(boundary="PML_8", pitch_nm=[800000, 400000])
        fake = {"numpy": MagicMock(), "openEMS": SimpleNamespace(openEMS=lambda **kw: solver),
                "CSXCAD": SimpleNamespace(ContinuousStructure=lambda: structure)}
        def dumps(command, work, log):
            for component in ("E", "H"):
                for face in range(6):
                    (work / f"nf2ff_{component}_{face}.h5").touch()

        with patch.dict(sys.modules, fake), patch.object(em, "execute", dumps), \
                patch.object(em.time_domain, "endpoint", return_value={"decay_db": 75}), \
                patch.object(em.shutil, "which", return_value="tool"):
            em.run(self.scene, self.folder, "openems", 2, 4)
        solver.SetBoundaryCond.assert_called_with(["PML_8"]*6)
        self.assertEqual(surface.CalcNF2FF.call_count, 2)
        self.assertTrue(structure.AddConductingSheet.called)
        result = json.loads((self.folder / "fine/drive-1/fields.json").read_text())
        et, ep = map(lambda v: complex(*v), result["bins"][0]["fields"][0])
        self.assertAlmostEqual(ep/et, -1j)
        self.assertAlmostEqual(em.summary(result["bins"][0], 2, 4)[0], .75)


if __name__ == "__main__":
    unittest.main()
