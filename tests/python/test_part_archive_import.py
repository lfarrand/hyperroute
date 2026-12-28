#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 485. Exercise the offline importer under pytest and standalone CTest."""
from contextlib import redirect_stderr, redirect_stdout
import io
import json
import os
from pathlib import Path
import stat
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import part_archive_import as parts

SYM = "vendor/lib.kicad_sym#IC"
SMALL = "small/IC.kicad_mod"
LARGE = "large/IC.kicad_mod"
STEP = "models/Chip.step"
SYMBOLS = '''(kicad_symbol_lib (version 20231120) (generator "test")
  (symbol "Other" (symbol "Other_1_1" (pin input line (number "1"))))
  (symbol "IC" (property "Footprint" "Wrong:Small")
    (symbol "IC_1_1" (pin input line (name "clock") (number "A2")))
    (symbol "IC_2_1" (pin output line (name "data") (number "01")))))'''
MOD = '''(footprint "Large" (layer "F.Cu")
  (pad "01" smd rect) (pad "A2" smd rect) (pad "01" smd rect) (pad "" np_thru_hole circle)
  (model "vendor/Chip.step" (offset (xyz 0 0 1)))
  (model "unrelated.wrl"))'''
BASE = {"vendor/lib.kicad_sym": SYMBOLS, LARGE: MOD, SMALL: MOD.replace("Large", "Small"),
        "LICENSE.txt": "Example terms", "small/README.md": "Small package only"}
MODELS = {STEP: "MANIFOLD_SOLID_BREP('Pin_A2',#1);FACETED_BREP('pad 01',#2);",
          "other.stp": "ISO-10303-21;", "extra.wrl": "#VRML V2.0 utf8\nDEF Terminal_2 Shape {}"}


class PartArchive(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name).resolve()
        self.library = self.root / "Project.pretty"
        self.library.mkdir()
        self.path = self.root / "parts.zip"

    def write(self, files):
        with zipfile.ZipFile(self.path, "w", zipfile.ZIP_DEFLATED) as archive:
            for name, data in files.items():
                archive.writestr(name, data)

    def inspect(self, **extra):
        self.write({**BASE, **extra})
        return parts.inspect_archive(self.path)

    def snapshot(self):
        return {p.name: p.read_bytes() for p in self.library.iterdir()}

    def test_candidates_and_exact_selection_survive_reload(self):
        archive = self.inspect(**MODELS)
        self.assertEqual(list(archive.symbols), ["vendor/lib.kicad_sym#Other", SYM])
        self.assertEqual(set(archive.footprints), {SMALL, LARGE})
        self.assertEqual(set(archive.models), set(MODELS))
        self.assertEqual(archive.terms, {"LICENSE.txt": "Example terms", "small/README.md": "Small package only"})
        self.assertEqual(archive.models["extra.wrl"]["contacts"], ["2"])
        for selection in ((None, LARGE, STEP), (SYM, None, STEP), (SYM, SMALL, None),
                          (SYM, "IC.kicad_mod", STEP), (SYM, LARGE, "bad.step")):
            with self.assertRaisesRegex(ValueError, "Select"):
                parts.import_part(archive, self.library, *selection, apply=True)
        self.assertEqual(self.snapshot(), {})
        report = parts.import_part(archive, self.library, SYM, LARGE, STEP, apply=True)
        self.assertTrue(report["saved"])
        expected = [["A2", "A2"], ["01", "01"]]
        self.assertEqual(report["pin_map"], expected)
        self.assertEqual(report["contacts"], ["01", "A2"])
        files = self.snapshot()
        self.assertEqual(set(files), {"IC.kicad_sym", "Large.kicad_mod", "Chip.step", "IC.part.json"})
        self.assertEqual(files["Chip.step"], MODELS[STEP].encode())
        self.assertEqual(json.loads(files["IC.part.json"])["pin_map"], expected)
        self.assertIn(b'"Project:Large"', files["IC.kicad_sym"])
        self.assertNotIn(b"Other", files["IC.kicad_sym"])
        self.assertIn(b'(model "Chip.step" (offset', files["Large.kicad_mod"])
        self.assertNotIn(b"unrelated", files["Large.kicad_mod"])
        self.write(files)
        reload = parts.inspect_archive(self.path)
        check = parts.import_part(reload, self.library, "IC.kicad_sym#IC", "Large.kicad_mod", "Chip.step")
        self.assertEqual(check["pin_map"], expected)

    def test_missing_model_and_explicit_omission(self):
        for extra, choice in (({}, None), (MODELS, "none")):
            archive = self.inspect(**extra)
            result = parts.import_part(archive, self.library, SYM, SMALL, choice, apply=True, replace=True)
            self.assertEqual(result["model_absent"], not extra)
            self.assertIsNone(result["model"])
            self.assertIsNone(result["contacts"])
            self.assertNotIn(b"(model", self.snapshot()["Small.kicad_mod"])

    def test_missing_and_extra_pads(self):
        archive = self.inspect(**{LARGE: MOD.replace('"A2"', '"A3"')})
        report = parts.import_part(archive, self.library, SYM, LARGE)
        self.assertEqual(report["missing_pads"], ["A2"])
        self.assertEqual(report["extra_pads"], ["A3"])
        self.assertEqual(report["pin_map"][0], ["A2", None])
        with self.assertRaisesRegex(ValueError, "mismatch"):
            parts.import_part(archive, self.library, SYM, LARGE, apply=True)
        self.assertEqual(self.snapshot(), {})

    def test_terminal_map_unknown_and_mismatch(self):
        archive = self.inspect(**MODELS, **{STEP + ".json": '{"terminals":{"01":{},"3":{}}}'})
        result = parts.import_part(archive, self.library, SYM, LARGE, STEP)
        self.assertEqual(result["missing_contacts"], ["A2"])
        self.assertEqual(result["extra_contacts"], ["3"])
        with self.assertRaisesRegex(ValueError, "mismatch"):
            parts.import_part(archive, self.library, SYM, LARGE, STEP, apply=True)
        archive = self.inspect(**MODELS)
        result = parts.import_part(archive, self.library, SYM, LARGE, "other.stp", apply=True)
        self.assertIsNone(result["contacts"])
        self.assertIn(b'(model "other.stp")', self.snapshot()["Large.kicad_mod"])

    def test_collision_cancel_replace_and_failed_batch(self):
        archive = self.inspect(**MODELS)
        for name in ("IC.kicad_sym", "Large.kicad_mod", "Chip.step", "unrelated"):
            (self.library / name).write_bytes(b"old")
        before = self.snapshot()
        args = archive, self.library, SYM, LARGE, STEP
        preview = parts.import_part(*args, replace=True)
        self.assertFalse(preview["saved"])
        self.assertEqual(preview["collisions"], ["Chip.step", "IC.kicad_sym", "Large.kicad_mod"])
        self.assertEqual(self.snapshot(), before)
        with self.assertRaisesRegex(ValueError, "Approval required"):
            parts.import_part(*args, apply=True)
        self.assertEqual(self.snapshot(), before)
        real_link = os.link

        def fail_last(source, dest):
            if dest.name == "IC.part.json":
                raise OSError("disk full")
            real_link(source, dest)

        with patch.object(os, "link", fail_last), self.assertRaisesRegex(OSError, "disk full"):
            parts.import_part(*args, apply=True, replace=True)
        self.assertEqual(self.snapshot(), before)
        parts.import_part(*args, apply=True, replace=True)
        self.assertEqual(self.snapshot()["unrelated"], b"old")
        self.assertEqual(self.snapshot()["Chip.step"], MODELS[STEP].encode())

    def test_no_partial_new_files_on_error(self):
        archive = self.inspect()
        real_link = os.link

        def fail_second(source, dest):
            if dest.name == "Large.kicad_mod":
                raise OSError("disk full")
            real_link(source, dest)

        with patch.object(os, "link", fail_second), self.assertRaisesRegex(OSError, "disk full"):
            parts.import_part(archive, self.library, SYM, LARGE, apply=True)
        self.assertEqual(self.snapshot(), {})

    def test_directory_and_nonregular_destination(self):
        archive = self.inspect()
        (self.library / "IC.kicad_sym").mkdir()
        for path in (self.path, self.library):
            with self.assertRaisesRegex(ValueError, "Unsafe"):
                parts.import_part(archive, path, SYM, LARGE, apply=True, replace=True)
        if os.name != "nt":
            link = self.root / "link"
            link.symlink_to(self.library)
            with self.assertRaisesRegex(ValueError, "Unsafe"):
                parts.import_part(archive, link, SYM, LARGE, apply=True)
            outside = self.root / "outside"
            outside.write_bytes(b"original")
            (self.library / "IC.kicad_sym").rmdir()
            (self.library / "IC.kicad_sym").symlink_to(outside)
            with self.assertRaisesRegex(ValueError, "Unsafe"):
                parts.import_part(archive, self.library, SYM, LARGE, apply=True, replace=True)
            self.assertEqual(outside.read_bytes(), b"original")

    def test_new_collision_after_approval(self):
        (self.library / "IC.kicad_sym").write_bytes(b"original")
        with self.assertRaisesRegex(ValueError, "Library changed"):
            parts.publish(self.library, {"IC.kicad_sym": b"replacement"}, [])
        self.assertEqual(self.snapshot(), {"IC.kicad_sym": b"original"})

    def test_ambiguous_footprint_or_model_reference(self):
        for name, data in [("vendor/lib.kicad_sym", SYMBOLS.replace('"Wrong:Small"', '')),
                           (LARGE, MOD.replace("unrelated.wrl", "Chip.step"))]:
            archive = self.inspect(**MODELS, **{name: data})
            with self.assertRaisesRegex(ValueError, "property|placement"):
                parts.import_part(archive, self.library, SYM, LARGE, STEP, apply=True)
            self.assertEqual(self.snapshot(), {})

    def test_zip_refusals(self):
        for name in ("../outside", "/absolute", "a//b", "C:/drive", "D:relative", "x/./y",
                     "a:stream", "NUL.txt", "foo. ", "bad../../file"):
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, "Unsafe"):
                self.inspect(**{name: "x"})
        for ext in (".ZIP", ".tar", ".gz", ".7z", ".rar", ".bz2", ".xz"):
            with self.subTest(ext=ext), self.assertRaisesRegex(ValueError, "Nested"):
                self.inspect(**{"nested" + ext: "x"})
        with self.assertRaisesRegex(ValueError, "Nested"):
            self.inspect(**{"payload.txt": self.path.read_bytes()})
        with self.assertRaisesRegex(ValueError, "Duplicate"):
            self.inspect(**{SMALL.upper(): "x"})
        for attr in (stat.S_IFLNK << 16, stat.S_IFIFO << 16, stat.FILE_ATTRIBUTE_REPARSE_POINT):
            entry = zipfile.ZipInfo("unsafe")
            entry.external_attr = attr
            self.write({entry: "../outside"})
            with self.assertRaisesRegex(ValueError, "Link"):
                parts.inspect_archive(self.path)
        entry = zipfile.ZipInfo("link")
        entry.extra = b"\x6e\x75\x0a\x00../outside"
        self.write({entry: b""})
        with self.assertRaisesRegex(ValueError, "link-capable"):
            parts.inspect_archive(self.path)
        # ZipInfo normalizes backslashes on Windows and trims NULs on all hosts.
        for raw in (b"nul\0name", b"bad\\name"):
            self.write({"rawXname": "x"})
            self.path.write_bytes(self.path.read_bytes().replace(b"rawXname", raw))
            with self.assertRaisesRegex(ValueError, "Unsafe"):
                parts.inspect_archive(self.path)
        self.assertEqual(set(self.root.iterdir()), {self.path, self.library})
        self.assertEqual(self.snapshot(), {})

    def test_limits(self):
        self.write({"a": bytes(20000), "b": bytes(20000)})
        self.assertLess(self.path.stat().st_size, 1000)
        for key, limit, error in (("MAX_ZIP", 64, "ZIP size"), ("MAX_FILES", 1, "entry"),
                                  ("MAX_TOTAL", 30000, "Uncompressed"), ("MAX_FILE", 10000, "Uncompressed")):
            with patch.object(parts, key, limit), self.assertRaisesRegex(ValueError, error):
                parts.inspect_archive(self.path)
        with patch.object(parts, "MAX_KICAD", 80), self.assertRaisesRegex(ValueError, "KiCad size"):
            self.inspect()
        self.assertEqual(self.snapshot(), {})

    def test_invalid_candidates(self):
        for member, value, reason in [
            (SMALL, "(footprint \"../outside\")", "Unsafe"),
            (SMALL, "(footprint bad) (footprint other)", "Expected"),
            (SMALL, "(footprint\u00a0bad)", "Invalid"),
            ("bad.kicad_sym", SYMBOLS.replace('"01"', '"A2"'), "duplicate pin"),
            ("bad.kicad_sym", SYMBOLS.replace('(number "1")', ''), "Invalid pin"),
            ("bad.kicad_sym", SYMBOLS.replace('"Other"', '"IC"'), "Duplicate symbol"),
            ("bad.kicad_sym", '(kicad_symbol_lib (symbol "X" (extends "Y")))', "Inherited"),
            ("link.wrl", 'Inline { url "../external.wrl" }', "External"),
            ("active.wrl", 'Script {}', "active"),
            ("vendor/", "invalid", "Directory"),
        ]:
            with self.subTest(member=member), self.assertRaisesRegex(ValueError, reason):
                self.inspect(**{member: value})
        with self.assertRaisesRegex(ValueError, "terminal map"):
            self.inspect(**MODELS, **{STEP + ".json": '{"terminals":["2"]}'})
        with self.assertRaisesRegex(ValueError, "Ambiguous"):
            self.inspect(**MODELS, **{STEP + ".json": "{}", "models/Chip.json": "{}"})
        self.assertEqual(self.snapshot(), {})

    def test_cli_catalog_preview_and_apply(self):
        self.inspect(**{"vendor/": "", "setup.py": "raise RuntimeError()",
                        "vendor/lib.kicad_sym": SYMBOLS.replace('(property "Footprint" "Wrong:Small")', '')})

        def run(*args, status=0):
            out, err = io.StringIO(), io.StringIO()
            with redirect_stdout(out), redirect_stderr(err):
                self.assertEqual(parts.main([str(self.path), *args]), status, err.getvalue())
            return err.getvalue() if status else json.loads(out.getvalue())

        self.assertTrue(run()["model_absent"])
        self.assertIn("library", run("--apply", status=1))
        args = str(self.library), "--symbol", SYM, "--footprint", SMALL
        self.assertFalse(run(*args)["selection"]["saved"])
        self.assertEqual(self.snapshot(), {})
        self.assertTrue(run(*args, "--apply")["selection"]["saved"])
        self.assertIn(b'"Project:Small"', self.snapshot()["IC.kicad_sym"])
        self.assertNotIn("setup.py", self.snapshot())


if __name__ == "__main__":
    unittest.main()
