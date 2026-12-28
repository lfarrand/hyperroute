#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Test the local Gerber page with the same files as the fabrication audit."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import fab_output_check as fab
from test_fab_sliver_190 import _write_sliver_fixture


class GerberView(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.folder = self.root / "plots"
        self.folder.mkdir()
        self.html = self.root / "layers.html"
        self.router = os.environ["KR_ROUTER"]

    def invoke(self, *args):
        return subprocess.run([self.router, *args], capture_output=True, text=True, timeout=60)

    def page(self, source=None, audit=None, partial=False):
        options = ["--gerber-audit", audit] if audit else []
        result = self.invoke("--inspect-gerber", source or self.folder, "--inspect-gerber-html", self.html, *options)
        self.assertTrue(self.html.exists(), result.stderr)
        html = self.html.read_text(encoding="utf-8")
        self.assertEqual(result.returncode, int(partial), result.stderr + html[2600:3600])
        self.assertEqual("PARTIAL" in html, partial)
        role = "alert" if partial else "status"
        self.assertRegex(html, rf'id="banner" class="[^"]+" role="{role}"')
        for token in ('id="board" tabindex="0"', 'aria-label="Gerber plot.', 'id="status" aria-live="polite"',
                      "prefers-color-scheme: light", "prefers-color-scheme: dark", "prefers-contrast: more",
                      "forced-colors: active", "prefers-reduced-motion: reduce", ":focus-visible",
                      "ArrowRight", "ArrowLeft", "ArrowUp", "ArrowDown", "key.toLowerCase()==='f'",
                      "key==='0'", "key==='+'", "key==='='", "key==='-'", "key==='Escape'",
                      "input,select,textarea", "e.isComposing"):
            self.assertIn(token, html)
        return html

    def test_four_layers_drills_slots_and_offline_controls(self):
        fab._write_self_test_fixture(str(self.folder))
        pth = self.folder / "board-PTH.drl"
        pth.write_text(pth.read_text().replace("M30", "X4.0Y5.0G85X4.0Y6.0\nM30"))
        (self.folder / "board-NPTH.drl").write_text(
            "M48\n;TYPE=NPTH\nMETRIC\nT1C1.00\n%\nG90\nT1\nX7.0Y8.0\nM30\n")
        html = self.page()
        first = self.html.read_bytes()
        self.page()
        self.assertEqual(first, self.html.read_bytes())
        for word in ("Copper,L1", "Copper,L2", "Copper,L3", "Copper,L4", "Edge.Cuts",
                     "Non-plated drills", "Plated drills and slots", "Bottom · mirrored X",
                     "Fit (F)", "default-src 'none'", "connect-src 'none'", "side*(u-canvas.width/2)/scale"):
            self.assertIn(word, html)
        for token in ("https:", "http:", "fetch(", "XMLHttpRequest", "WebSocket", " src=", " href="):
            self.assertNotIn(token, html)
        for method in (zipfile.ZIP_DEFLATED, zipfile.ZIP_STORED):
            archive = self.root / "plots.zip"
            with zipfile.ZipFile(archive, "w", method) as z:
                for path in sorted(self.folder.iterdir(), reverse=True):
                    z.write(path, path.name)
            self.assertEqual(html, self.page(archive))

    def test_short_and_sliver_from_audit(self):
        for short in (True, False):
            with self.subTest(short=short):
                path = self.folder / str(short)
                if short:
                    folder, ipc = fab._write_self_test_fixture(str(path), "two_net_bridge")
                else:
                    folder, ipc = _write_sliver_fixture(str(path), 0.040)
                report = fab.check_fabrication_outputs(gerber_dir=folder, ipcd356_path=ipc,
                                                       hyperroute_bin=self.router, second_checker_mode="none")
                finding = report["shorts"][0]["pads"][0] if short else report["fragile_sliver_connections"][0]
                audit = self.root / "audit.json"
                audit.write_text(json.dumps(report if short else {"connectivity": report}))
                html = self.page(path, audit)
                self.assertIn("Short" if short else "Sliver fragile_sliver_connection", html)
                self.assertIn(f'data-x="{finding["x_um"]:.15g}" data-y="{finding["y_um"]:.15g}"', html)

    def test_partial_manifest_and_text(self):
        fab._write_self_test_fixture(str(self.folder))
        good = (self.folder / "f.gtl").read_text()
        for name, command in [("bad.gbr", "G99*%ABfoo*%"), ("rel.gbr", "G91*"), ("repeat.gbr", "%SRX999999*%")]:
            (self.folder / name).write_text(good.replace("M02*", command + "M02*"))
        (self.folder / "no-unit.gbr").write_text(good.replace("%MOMM*%", ""))
        (self.folder / "bad.drl").write_text("M48\nMETRIC\n%\nG91\nM30\n")
        (self.folder / "other.txt").write_text("Unknown file")
        (self.folder / "b.gbl").unlink()
        audit = self.root / "audit.json"
        point = {"x_um": 0, "y_um": -2123, "pad": "</button><script>bad()</script>"}
        audit.write_text(json.dumps({"opens": [{"pads": [point]}], "unmatched_test_points": [point],
                                     "fab_profile_audit": {"hard_limit_findings": [
                                         dict(point, code="below_min_plated_slot_width"),
                                         dict(point, code="pth_to_hole", hole_class="PTH")]}}))
        html = self.page(audit=audit, partial=True)
        for word in ("Rejected inputs", "G99", "ABfoo", "G91", "SRX999999", "bad.drl", "no-unit.gbr",
                     "other.txt", "Missing job file", "Open", "Unmatched test point", "below_min_plated_slot_width",
                     "pth_to_hole PTH", "&lt;script&gt;", 'data-x="0" data-y="-2123"'):
            self.assertIn(word, html)
        self.assertNotIn("<script>bad()", html)
        if os.environ.get("KR_CHROME"):
            runner = Path(__file__).resolve().parents[1] / "live_scene.mjs"
            subprocess.run(["node", runner, "--report", os.environ["KR_CHROME"], self.html],
                           check=True, timeout=60)
        audit.write_text("{}")
        self.assertIn("No fabrication audit data", self.page(audit=audit, partial=True))

    def test_center_line_macro_requires_rotation(self):
        layer = self.folder / "front.gtl"
        data = ("%FSLAX46Y46*%%MOMM*%%AMCenter*21,1,2,1,0,0,0*21,0,0.8,0.8,0,0,0*%"
                "%ADD10Center*%D10*X10000000Y-10000000D03*M02*")
        layer.write_text(data)
        self.assertIn("Copper Top", self.page())
        layer.write_text(data.replace("0.8,0.8,0,0,0", "0.8,0.8,0,0"))
        self.assertIn("Invalid aperture macro primitive 21", self.page(partial=True))

    def test_release_and_digest(self):
        self.assertIn("No geometry", self.page(partial=True))
        name = "a.gtl"
        data = b"%FSLAX46Y46*%%MOMM*%%ADD10C,1*%D10*X1Y2D03*M02*"
        (self.folder / name).write_bytes(data)
        manifest = self.folder / "release-manifest.json"
        manifest.write_text(json.dumps({"schema_version": 2, "kind": "hyperroute-release-manifest",
                                        "files": [{"path": name, "bytes": len(data),
                                                   "sha256": hashlib.sha256(data).hexdigest()}]}))
        self.assertIn("Copper Top", self.page(manifest))
        (self.folder / name).write_bytes(data + b"\n")
        self.assertIn("digest", self.page(partial=True))

    def test_job_and_limits(self):
        layer = self.folder / "inner.gbr"
        data = "%FSLAX46Y46*%%MOMM*%%ADD10C,1X0.3*%D10*X0Y0D03*M02*"
        layer.write_text(data)
        job = self.folder / "board.gbrjob"
        job.write_text(json.dumps({"FilesAttributes": [{"Path": layer.name, "FileFunction": "Copper,L2,Inr"}]}))
        self.assertIn("Copper L2", self.page())
        layer.write_text(data.replace("M02*", "G01*" * 1000001 + "M02*"))
        self.assertIn("too many primitives", self.page(partial=True))
        layer.write_text(data.replace("FSLA", "FSLI"))
        self.assertIn("FSLI", self.page(partial=True))
        layer.write_text(data)
        (self.folder / "bad.drl").write_text("M48\nINCH\nT1C0.01\n%\nG90\nT1\nG00X0Y0\nM15\nG02X1Y1\nM16\nM30\n")
        self.assertIn("G02", self.page(partial=True))

    def test_zip_directory_and_deflate_blocks(self):
        archive = self.root / "board.zip"
        with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED, compresslevel=0) as z:
            z.writestr("fab/", "")
            z.writestr("fab/f.gtl", "%FSLAX46Y46*%%MOMM*%%ADD10C,1*%D10*X1Y2D03*M02*")
        self.assertIn("fab/f.gtl", self.page(archive))

    def test_zip_limits(self):
        archive = self.root / "case.zip"
        for name, data, reason in [("../a.gtl", b"", "Unsafe"), ("C:/x", b"", "Unsafe"),
                                   ("plots\\x", b"", "Unsafe"), ("a.zip", b"", "Nested"),
                                   ("a.gtl", b"PK\x03\x04", "Nested"), ("a.gtl", b"0" * (8388608 + 1), "size"),
                                   ("encrypted", b"x", "Encrypted"), ("crc", b"wrong", "checksum"),
                                   ("count", b"", "count"), ("expanded", b"0" * 8388608, "size")]:
            with self.subTest(name=name):
                with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as z:
                    info = zipfile.ZipInfo(); info.filename = name; info.compress_type = zipfile.ZIP_DEFLATED; z.writestr(info, data)
                    if name == "count":
                        for i in range(256):
                            z.writestr(str(i), "")
                    if name == "expanded":
                        for i in range(4):
                            z.writestr(str(i), data)
                raw = bytearray(archive.read_bytes())
                if name == "encrypted":
                    raw[6] |= 1
                if name == "crc":
                    raw[14] ^= 1
                    raw[raw.index(b"PK\x01\x02") + 16] ^= 1
                archive.write_bytes(raw)
                result = self.invoke("--inspect-gerber", archive, "--inspect-gerber-html", self.html)
                self.assertNotEqual(result.returncode, 0)
                self.assertIn(reason, result.stderr)
                self.assertFalse(self.html.exists())
        with archive.open("wb") as stream:
            stream.truncate(16777217)
        self.assertIn("size", self.invoke("--inspect-gerber", archive, "--inspect-gerber-html", self.html).stderr)

    def test_usage(self):
        for flags in [("--gerber-audit", "a.json"), ("--inspect-gerber-html",),
                      ("--inspect-gerber-html", self.html), ("--inspect-gerber", self.folder,
                      "--inspect-gerber-html", self.html, "--report", "bad.json")]:
            self.assertNotEqual(self.invoke(*flags).returncode, 0)
        self.assertFalse(self.html.exists())

    @unittest.skipUnless(os.environ.get("KR_REQUIRE_LIVE") == "1", "Live KiCad job only")
    def test_kicad_plots(self):
        cli = shutil.which("kicad-cli")
        self.assertTrue(cli)
        self.assertEqual(subprocess.check_output([cli, "version"], text=True).strip(), "10.0.9")
        for name in ("pic_programmer", "StickHub"):
            board = next(Path("/usr/share/kicad/demos").glob(f"*/{name}.kicad_pcb"))
            plots = self.folder / name
            fab.plot_board_fab_outputs(str(board), str(plots), cli)
            ipc = self.root / "board.d356"
            fab.export_board_ipcd356(str(board), str(ipc), cli)
            report = fab.check_fabrication_outputs(gerber_dir=str(plots), ipcd356_path=str(ipc),
                                                   hyperroute_bin=self.router, second_checker_mode="none")
            audit = self.root / "audit.json"
            audit.write_text(json.dumps(report))
            html = self.page(plots, audit)
            for token in ("Copper", "Mask openings", "Silkscreen", "Edge.Cuts", "audit.json"):
                self.assertIn(token, html)
            for path in plots.iterdir():
                self.assertIn(path.name, html)


if __name__ == "__main__":
    unittest.main()
