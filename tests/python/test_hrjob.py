# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2027 Lee Farrand
"""Exercise studio recipes and the real native renderer on a two-variant board."""
import copy
import csv
import io
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
import zipfile
import zlib

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import release_jobset as runner
import hrjob_assembly_3d as studio


def project(path):
    shutil.copytree(ROOT / "tests/fixtures/release_jobset", path)
    spec = json.loads((path / "kr_jobset.json").read_bytes())
    board = path / "test.kicad_pcb"
    text = board.read_text().replace('(layers (0', '''(title_block (rev "A"))
 (setup (stackup
  (layer "F.Cu" (type "copper") (thickness 0.035))
  (layer "dielectric 1" (type "core") (thickness 1.53) (material "FR4") (epsilon_r 4.4))
  (layer "B.Cu" (type "copper") (thickness 0.035))))
 (layers (0''').replace('(at 15 15)', '''(at 15 15)
  (uuid "cc000000-0000-4000-8000-000000000001")
  (fp_rect (start -2 -2) (end 2 2) (stroke (width 0.1) (type solid)) (fill no) (layer "F.Fab"))''')
    text = text.replace('(drill 1)', '(drill 1) (uuid "bb000000-0000-4000-8000-000000000001")')
    text = text.replace('(layer "Edge.Cuts")', '(layer "Edge.Cuts") (uuid "dd000000-0000-4000-8000-000000000001")')
    board.write_bytes(text.encode())
    spec["inputs"][board.name] = runner.digest(board.read_bytes())
    spec["profile"]["required_jobs"] = ["bom", "cpl"]
    policy = {k: spec[k] for k in ("schema_version", "profile", "release_id", "inputs")}
    (path / "kr_release.json").write_bytes(runner.encode(policy))
    template = json.loads((ROOT / "tests/fixtures/fab_drawings/kr_drawing.json").read_bytes())
    template.update(title="Controller", notes=[], impedance_ohm={}, callouts=[], dimensions=[])
    (path / "kr_drawing.json").write_bytes(runner.encode(template))
    job = path / "test.hrjob"
    recipe = dict(schema_version=1, outputs=[
        dict(id=name, format=name, layers=[], variants=["", "Lite"]) for name in studio.FORMATS])
    job.write_bytes(runner.encode(recipe))
    return job, recipe


class Studio(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.job, self.recipe = project(self.root / "design")

    def expand(self, recipe):
        return studio.expand(self.job, runner.encode(recipe), runner.decode, runner.local)

    def test_bindings_and_policy(self):
        self.recipe["outputs"][-1]["variants"] = ["Lite"]
        spec = self.expand(self.recipe)
        jobs = runner.plan(spec, False, pipeline=True)
        html = [j["output"] for j in jobs if j["kind"] == "assembly_html"]
        self.assertEqual(html, ["assembly-html/variant-Lite"])
        with self.assertRaisesRegex(ValueError, "native output"):
            runner.plan(spec, False)
        spec["profile"]["required_jobs"].append("assembly_html")
        with self.assertRaisesRegex(ValueError, "missing assembly_html"):
            runner.plan(spec, False, pipeline=True)
        for change in (dict(variants=[]), dict(variants=["base"]), dict(variants=["", ""]),
                       dict(id="bom"), dict(format="invalid"), dict(layers=["F.Cu"]), dict(id="../file")):
            recipe = copy.deepcopy(self.recipe)
            recipe["outputs"][0].update(change)
            with self.subTest(change=change), self.assertRaises(ValueError):
                self.expand(recipe)
        with self.assertRaises(ValueError):
            self.expand(dict(schema_version=1, outputs=[]))
        policy = self.job.with_name("kr_release.json")
        data = json.loads(policy.read_bytes())
        data["inputs"]["test.hrjob"] = "a" * 64
        policy.write_bytes(runner.encode(data))
        with self.assertRaisesRegex(ValueError, "runner pins"):
            self.expand(self.recipe)
        policy.write_bytes(b"{}")
        with self.assertRaisesRegex(ValueError, "kr_release"):
            self.expand(self.recipe)

    def test_recheck_fit_and_review_destination(self):
        board = self.job.with_suffix(".kicad_pcb")
        spec = self.expand(self.recipe)
        parts = runner.assembly.compare_variants(board, board.with_suffix(".kicad_sch"), ["", "Lite"])
        studio.verify_parts(board, spec, parts, runner.assembly)
        parts["Lite"][0]["dnp"] = False
        with self.assertRaisesRegex(ValueError, "Assembly differs"):
            studio.verify_parts(board, spec, parts, runner.assembly)
        parts["Lite"][0]["dnp"] = True
        board.write_bytes(board.read_bytes().replace(b'(path "', b'(property "DNP" "yes") (path "'))
        with self.assertRaisesRegex(ValueError, "DNP property"):
            studio.verify_parts(board, spec, parts, runner.assembly)
        with self.assertRaisesRegex(ValueError, "outside"):
            studio.check_destination(self.root / "release", self.root / "release/review")

    def test_refuse_stale_or_incomplete_render(self):
        spec = self.expand(self.recipe)
        record = dict(releasable=True, variant="Lite", board_sha256="a" * 64, items={"top/x": "x"})
        files = {"drawing.json": runner.encode(record), "top.svg": b"x", "drawings.pdf": b"%PDF-"}
        with self.assertRaisesRegex(ValueError, "Stale"):
            studio.check(dict(kind="sheets", variant="Lite"), files, spec, runner.decode)
        with self.assertRaisesRegex(ValueError, "offline"):
            studio.check(dict(kind="assembly_html"), {"assembly.html": b"https://example.org"}, spec, runner.decode)
        native = self.root / "native"
        native.mkdir()
        (native / runner.MANIFEST).write_bytes(runner.encode({"board_sha256": "0" * 64}))
        with self.assertRaisesRegex(ValueError, "Stale native"):
            studio.render(lambda *args: None, "renderer", self.job, native, runner.decode)
        with self.assertRaisesRegex(ValueError, "Changed native"):
            studio.collect({"output": "native"}, self.root, {"native/" + runner.MANIFEST: "x"})

    def test_live_archive_and_review(self):
        router = os.environ.get("KR_ROUTER", "")
        renderer = os.environ.get(
            "KR_HRJOB",
            str(Path(router).with_name("kr_hrjob" + Path(router).suffix)) if router else "",
        )
        if not (Path(router).is_file() and Path(renderer).is_file() and shutil.which("kicad-cli")):
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("Set KR_ROUTER and KR_HRJOB and install KiCad")
            self.skipTest("Set KR_ROUTER and KR_HRJOB and install KiCad")
        review = self.root / "review"
        args = dict(router=Path(router).resolve(), renderer=Path(renderer).resolve())
        first = runner.release(self.job, self.root, review_dir=review, **args)
        second = self.root / "again"
        self.assertEqual(first, runner.release(self.job, second, **args))
        self.assertEqual(first, runner.release(self.job, self.root, trusted=first, verify_only=True))
        archive = self.root / "R-1/release.zip"
        self.assertEqual(archive.read_bytes(), (second / "R-1/release.zip").read_bytes())
        with zipfile.ZipFile(archive) as z:
            for name in z.namelist():
                self.assertEqual(z.read(name), (review / name).read_bytes())
            for tag, refs in (("base", ["R1"]), ("variant-Lite", [])):
                for kind in ("bom", "cpl"):
                    rows = csv.DictReader(io.StringIO(z.read(f"{kind}/{tag}/{kind}.csv").decode()))
                    self.assertEqual([row["ref"] for row in rows], refs)
                pdf = z.read(f"assembly-pdf/{tag}/assembly.pdf")
                html = z.read(f"assembly-html/{tag}/assembly.html")
                self.assertTrue(pdf.startswith(b"%PDF-1.4"))
                xref = int(pdf.split(b"startxref\n")[-1].splitlines()[0])
                self.assertTrue(pdf[xref:].startswith(b"xref\n"))
                for i, row in enumerate(pdf[xref:].splitlines()[3:], 1):
                    if row == b"trailer":
                        break
                    self.assertTrue(pdf[int(row[:10]):].startswith(f"{i} 0 obj\n".encode()))
                scene = zlib.decompress(pdf.split(b"stream\n", 1)[1])
                self.assertIn(scene, html)
                self.assertEqual(json.loads(scene)["units"], "mm")
                for token in (b"http:", b"https:", b"src=", b"fetch(", b"/URI"):
                    self.assertNotIn(token, html + pdf)
                self.assertIn(f"drawings/{tag}/stackup.svg", z.namelist())
                self.assertIn(f"drawings/{tag}/drills.svg", z.namelist())
            self.assertIn(b"R1  DNP", z.read("drawings/variant-Lite/top.svg"))
        with self.assertRaisesRegex(ValueError, "new review"):
            studio.review(archive.parent, archive.name, first, review, runner.decode)
        with self.assertRaisesRegex(ValueError, "manifest changed"):
            studio.review(archive.parent, archive.name, "x", self.root / "new", runner.decode)
        board = self.job.with_suffix(".kicad_pcb")
        board.write_bytes(board.read_bytes().replace(b"(drill 1)", b"(drill 0.9)"))
        with self.assertRaisesRegex(ValueError, "stale input"):
            runner.release(self.job, self.root, **args)


if __name__ == "__main__":
    unittest.main()
