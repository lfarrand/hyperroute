#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 449. Exercise the save check with a small, self-contained KiCad project."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import project_save_check as check  # noqa: E402


def uid(n):
    return f"00000000-0000-4000-8000-{n:012d}"


def project(root):
    def write(name, text):
        path = root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        return path

    for kind, target in (("sym", "parts.kicad_sym"), ("fp", "parts.pretty")):
        write(kind + "-lib-table", f'''({kind}_lib_table (version 7)
          (lib (name "Local") (type "KiCad") (uri "${{KIPRJMOD}}/lib/{target}") (options "") (descr "")))''')
    body = '''(symbol "Part_1_1" (pin passive line (at 0 0 0) (length 2.54)
        (name "A" (effects (font (size 1 1)))) (number "1" (effects (font (size 1 1))))))'''
    write("lib/parts.kicad_sym", f'''(kicad_symbol_lib (version 20231120) (generator test)
        (symbol "Part" {body}) (symbol "Copy" {body.replace("Part_", "Copy_")}))''')
    pads = '''(pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu" "F.Mask"))
              (pad "2" smd rect (at 3 0) (size 1 1) (layers "F.Cu" "F.Mask"))'''
    write("lib/parts.pretty/Case.kicad_mod", f'''(footprint "Case" (version 20240108)
        (generator pcbnew) (layer "F.Cu") {pads})''')

    def sheet(n, name, contents):
        write(name + ".kicad_sch", f'''(kicad_sch (version 20231120) (generator eeschema)
          (generator_version "8.0") (uuid "{uid(n)}") (paper "A4")
          (lib_symbols (symbol "Local:Part" {body})) {contents})''')

    def child(n, name):
        return f'''(sheet (at 10 10) (size 20 20) (uuid "{uid(n)}")
          (property "Sheetname" "Child" (at 10 10 0))
          (property "Sheetfile" "{name}.kicad_sch" (at 10 30 0)))'''

    sheet(1, "board", child(2, "sub/branch") + '(sheet_instances (path "/" (page "1")))')
    sheet(3, "sub/branch", child(4, "leaf"))
    path = f"/{uid(1)}/{uid(2)}/{uid(4)}"
    sheet(5, "sub/leaf", "".join(f'''(symbol (lib_id "Local:Part") (at {10*n} 10 0)
        (unit 1) (in_bom yes) (on_board yes) (uuid "{uid(5+n)}")
        (property "Reference" "U{n}" (at 10 10 0))
        (property "Value" "Part" (at 10 10 0))
        (property "Footprint" "Local:Case" (at 10 10 0))
        (instances (project "board" (path "{path}" (reference "U{n}") (unit 1)))))'''
        for n in (1, 2)))
    footprints = "".join(f'''(footprint "Local:Case" (layer "F.Cu") (uuid "{uid(7+n)}")
        (at {10*n} 10) (property "Reference" "U{n}" (at 0 0) (layer "F.SilkS"))
        (path "{path}/{uid(5+n)}") {pads})''' for n in (1, 2))
    write("board.kicad_pro", "{}")
    return write("board.kicad_pcb", f'''(kicad_pcb (version 20240108) (generator pcbnew)
        (generator_version "8.0") (general (thickness 1.6))
        (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (37 "F.SilkS" user) (39 "F.Mask" user))
        {footprints})''')


def contents(root):
    return {p.relative_to(root).as_posix(): p.read_bytes() for p in root.rglob("*") if p.is_file()}


def replace(path, old, new):
    text = path.read_text(encoding="utf-8")
    if old not in text:
        raise AssertionError(old)
    path.write_text(text.replace(old, new, 1), encoding="utf-8")


class SaveCheck(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name) / "original"
        self.board = project(self.root)
        self.original = contents(self.root)
        self.copy = self.root.with_name("relocated")
        shutil.copytree(self.root, self.copy)
        self.candidate = self.copy / self.board.name
        self.leaf = self.copy / "sub/leaf.kicad_sch"

    def tearDown(self):
        self.assertEqual(contents(self.root), self.original)

    def blocked(self):
        before = contents(self.copy)
        with patch.object(check, "resave") as saver:
            report, data = check.check_save(self.board, self.candidate, approve_upgrade=True)
        saver.assert_not_called()
        self.assertIsNone(data)
        self.assertEqual(report["status"], "blocked")
        self.assertTrue(report["errors"] or report["changes"])
        self.assertNotIn(str(self.root.parent), json.dumps(report))
        self.assertEqual(contents(self.copy), before)
        return report

    def test_rename_one_of_two_copies_and_change_instance_unit(self):
        replace(self.leaf, '(lib_id "Local:Part")', '(lib_name "Local:Part") (lib_id "Local:Copy")')
        replace(self.leaf, '(reference "U2") (unit 1)', '(reference "U2") (unit 2)')
        report = self.blocked()
        first, second = report["changes"]
        self.assertEqual(first["uuid"], uid(6))
        self.assertEqual(first["after"]["symbol"], "Local:Copy")
        self.assertEqual(second["uuid"], uid(7))
        self.assertEqual(second["after"]["instances"][0][-1], "2")
        self.assertIn("Unknown symbol unit", str(report["errors"]))

    def test_redirect_table_to_identical_library(self):
        other = self.copy / "lib/other.kicad_sym"
        shutil.copyfile(other.with_name("parts.kicad_sym"), other)
        replace(self.copy / "sym-lib-table", "${KIPRJMOD}/lib/parts", "lib/other")
        report = self.blocked()
        self.assertFalse(report["errors"])
        self.assertEqual(len(report["changes"]), 2)
        self.assertEqual(report["changes"][0]["after"]["library"]["file"], "lib/other.kicad_sym")

    def test_same_path_different_definition(self):
        replace(self.copy / "lib/parts.kicad_sym", '(name "A"', '(name "B"')
        self.assertEqual(len(self.blocked()["changes"]), 2)

    def test_tables_and_members_must_exist(self):
        for name in ("sym-lib-table", "fp-lib-table", "lib/parts.kicad_sym",
                     "lib/parts.pretty/Case.kicad_mod", "sub/leaf.kicad_sch"):
            with self.subTest(name=name):
                (self.copy / name).unlink()
                self.assertIn(name, str(self.blocked()["errors"]))
                shutil.copyfile(self.root / name, self.copy / name)

    def test_missing_board_and_library_pads(self):
        pad = '(pad "2" smd rect (at 3 0) (size 1 1) (layers "F.Cu" "F.Mask"))'
        replace(self.candidate, pad, "")
        report = self.blocked()
        self.assertIn("pads differ", str(report["errors"]))
        self.assertEqual(report["changes"][0]["after"]["pads"], ["1"])
        replace(self.copy / "lib/parts.pretty/Case.kicad_mod", pad, "")
        self.assertIn("pads differ", str(self.blocked()["errors"]))

    def test_shared_branch_needs_both_paths_for_each_symbol(self):
        root = self.copy / "board.kicad_sch"
        branch = self.copy / "sub/branch.kicad_sch"
        replace(root, '(sheet_instances', f'''(sheet (uuid "{uid(11)}")
            (property "Sheetfile" "sub/branch.kicad_sch")) (sheet_instances''')
        replace(branch, '"leaf.kicad_sch"', '"../sub/leaf.kicad_sch"')
        self.assertIn("Missing or duplicate instance", str(check.Project(self.candidate).errors))
        for n in (1, 2):
            replace(self.leaf, '(reference "U%d") (unit 1)' % n,
                    f'''(reference "U{n}") (unit 1))
                    (path "/{uid(1)}/{uid(11)}/{uid(4)}" (reference "U{n+2}") (unit 1)''')
        self.assertFalse(check.Project(self.candidate).errors)
        replace(self.leaf, uid(11), uid(12))
        self.assertIn("Incorrect instance path", str(check.Project(self.candidate).errors))

    def test_downgrade_and_changed_sheet_name(self):
        replace(self.candidate, "20240108", "20221018")
        self.leaf.rename(self.leaf.with_name("new.kicad_sch"))
        replace(self.copy / "sub/branch.kicad_sch", "leaf.kicad_sch", "new.kicad_sch")
        errors = self.blocked()["errors"]
        self.assertIn("board.kicad_pcb: Format downgrade.", errors)
        self.assertIn("sub/leaf.kicad_sch: File added or removed.", errors)
        self.assertIn("sub/new.kicad_sch: File added or removed.", errors)

    def test_board_link_with_and_without_root_uuid(self):
        replace(self.candidate, f'(path "/{uid(1)}/', '(path "/')
        self.assertFalse(check.Project(self.candidate).errors)
        replace(self.candidate, uid(6), uid(7))
        self.assertIn("Cannot match the footprint", str(check.Project(self.candidate).errors))

    def test_reject_unsafe_and_ambiguous_links(self):
        for name, old, new in (
            ("sub/branch.kicad_sch", "leaf.kicad_sch", "../../original/board.kicad_sch"),
            ("sub/branch.kicad_sch", "leaf.kicad_sch", "../../relocated/sub/leaf.kicad_sch"),
            ("sub/branch.kicad_sch", "leaf.kicad_sch", "../board.kicad_sch"),
            ("sub/leaf.kicad_sch", uid(6), uid(7)),
            ("sub/leaf.kicad_sch", '(instances', '(unverified'),
            ("sub/leaf.kicad_sch", '(lib_id', '(lib_name "other") (lib_id'),
            ("board.kicad_pcb", '(version 20240108)', '(version not_a_date)'),
            ("board.kicad_pcb", '"Local:Case"', '"Local:Other"'),
            ("sym-lib-table", "${KIPRJMOD}", "${GLOBAL}"),
            ("fp-lib-table", "(type", "(disabled) (type"),
            ("lib/parts.pretty/Case.kicad_mod", '"Case"', '"Other"'),
            ("lib/parts.kicad_sym", '(symbol "Part"', '(symbol "Part" (extends "Part")'),
        ):
            with self.subTest(name=name, new=new):
                replace(self.copy / name, old, new)
                self.assertTrue(self.blocked()["errors"])
                shutil.copyfile(self.root / name, self.copy / name)

    def test_failed_writer_cannot_release_bytes(self):
        for code, output in [(0, "9.0.0"), (3, "save failed")]:
            with patch.object(subprocess, "run", return_value=subprocess.CompletedProcess(
                    [], code, output, "")):
                report, data = check.check_save(self.board, approve_upgrade=True)
            self.assertIsNone(data)
            self.assertIn(output, str(report["errors"]))

    def test_no_op_writer_cannot_approve_old_format(self):
        with patch.object(check, "resave"):
            report, data = check.check_save(self.board, approve_upgrade=True)
        self.assertIsNone(data)
        self.assertEqual(len(report["errors"]), 4)

    def test_missing_verifier_or_empty_export_cannot_release_bytes(self):
        for unavailable in (True, False):
            with self.subTest(unavailable=unavailable):
                version = subprocess.CompletedProcess([], 0, "10.0.9", "")
                result = FileNotFoundError(2, "KiCad unavailable") if unavailable else version
                with patch.object(subprocess, "run", side_effect=[version, result]):
                    report, data = check.check_save(self.board, approve_upgrade=True)
                self.assertIsNone(data)
                self.assertEqual(report["status"], "blocked")
                self.assertIn("KiCad unavailable" if unavailable else "did not export Case",
                              str(report["errors"]))

    def require_kicad(self):
        if not shutil.which("kicad-cli"):
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("Install KiCad 10.0.9.")
            self.skipTest("KiCad CLI unavailable")

    def test_live_cached_parts_cannot_mask_unreadable_source_libraries(self):
        self.require_kicad()
        for name, old, new in (
            ("lib/parts.kicad_sym", "20231120", "20290101"),
            ("lib/parts.kicad_sym", "passive line", "passive unknown"),
            ("lib/parts.pretty/Case.kicad_mod", "smd rect", "smd unknown"),
        ):
            with self.subTest(name=name, new=new):
                replace(self.copy / name, old, new)
                before = contents(self.copy)
                report, data = check.check_save(self.candidate, approve_upgrade=True)
                self.assertIsNone(data)
                self.assertEqual(report["status"], "blocked")
                self.assertIn(name, str(report["errors"]))
                self.assertEqual(contents(self.copy), before)
                shutil.copyfile(self.root / name, self.copy / name)

    def test_live_symbol_alias_requires_a_real_parent(self):
        self.require_kicad()
        library = self.copy / "lib/parts.kicad_sym"
        replace(library, '(symbol "Part"', '(symbol "Part" (extends "Copy")')
        before = contents(self.copy)
        report, data = check.check_save(self.candidate, approve_upgrade=True)
        self.assertEqual(report["status"], "passed", report)
        self.assertEqual(data["lib/parts.kicad_sym"], before["lib/parts.kicad_sym"])
        self.assertEqual(contents(self.copy), before)
        replace(library, '(extends "Copy")', '(extends "Old")')
        before = contents(self.copy)
        report, data = check.check_save(self.candidate, approve_upgrade=True)
        self.assertIsNone(data)
        self.assertIn("Expected one Old", str(report["errors"]))
        self.assertEqual(contents(self.copy), before)

    def test_live_relocation_requires_separate_approval(self):
        self.require_kicad()
        result = subprocess.run([sys.executable, check.__file__, str(self.board), "--candidate",
                                 str(self.candidate)], capture_output=True, text=True)
        self.assertEqual(result.returncode, 1, result.stderr)
        report = json.loads(result.stdout)
        self.assertEqual(report["status"], "approval_required", report)
        upgrades = {row["file"]: row for row in report["files"] if row["upgrade"]}
        self.assertEqual(set(upgrades), {"board.kicad_pcb", "board.kicad_sch",
                                         "sub/branch.kicad_sch", "sub/leaf.kicad_sch"})
        for name, row in upgrades.items():
            self.assertEqual(row["before"]["writer_version"], "8.0")
            self.assertEqual(row["after"]["writer_version"], "10.0")
            self.assertEqual(row["after"]["format"], 20260206 if name.endswith("pcb") else 20260306)
        report, data = check.check_save(self.board, self.candidate, approve_upgrade=True)
        self.assertEqual(report["status"], "passed", report)
        self.assertEqual(contents(self.copy), self.original)
        for name, raw in data.items():
            (self.copy / name).write_bytes(raw)
        replace(self.candidate, '(generator_version "10.0")', '(generator_version "9.0")')
        report, data = check.check_save(self.candidate)
        self.assertEqual(report["status"], "passed", report)
        self.assertFalse(report["changes"])
        self.assertFalse(any(row["upgrade"] for row in report["files"]))

    def test_live_new_alias_after_save_blocks_approved_upgrade(self):
        self.require_kicad()
        resave = check.resave

        def alter(root, staged):
            resave(root, staged)
            leaf = root / "sub/leaf.kicad_sch"
            replace(leaf, '(lib_id "Local:Part")', '(lib_name "Local:Part") (lib_id "Local:Copy")')

        with patch.object(check, "resave", alter):
            report, data = check.check_save(self.board, approve_upgrade=True)
        self.assertIsNone(data)
        self.assertEqual(report["status"], "blocked")
        self.assertFalse(report["errors"])
        self.assertEqual([(c["stage"], c["kind"]) for c in report["changes"]], [("reload", "symbol")])
        self.assertEqual(report["changes"][0]["after"]["symbol"], "Local:Copy")


if __name__ == "__main__":
    unittest.main()
