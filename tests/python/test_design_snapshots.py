#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the files and history before and after a local restore."""
import hashlib
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import design_snapshots as snapshots  # noqa: E402


def tree(root):
    return {path.relative_to(root).as_posix(): path.read_bytes() if path.is_file() else None
            for path in root.rglob("*")}


def digests(files):
    return {name: hashlib.sha256(data).hexdigest() for name, data in files.items()}


class DesignSnapshots(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.project = self.root / "unit.kicad_pro"
        self.store = snapshots.SnapshotStore(self.project)
        self.files = {
            "unit.kicad_pro": b'{"board": {}}\r\n',
            "unit.kicad_pcb": b"(kicad_pcb)\r\n",
            "unit.kicad_sch": b'(kicad_sch (sheet (property "Sheetfile" "sub/one.kicad_sch"))'
                              b' (sheet (property "Sheet file" "sub/one.kicad_sch")))',
            "sub/one.kicad_sch": b'(kicad_sch (sheet (property "Sheetfile" "two.kicad_sch")))',
            "sub/two.kicad_sch": b"(kicad_sch)\n",
            "unit.kicad_dru": b"(version 1)\n",
            "rules/local.json": b'{"gap": 2}',
            "route.plan": b"route 1\n",
        }
        self.declared = ["rules/local.json", "route.plan"]
        for name, data in self.files.items():
            self.write(name, data)

    def write(self, name, data):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)

    def saved(self, revision):
        return {name: data for name, data in tree(self.store.store / revision / "files").items()
                if data is not None}

    def restore(self, rev):
        return self.store.restore(rev, approved=True, token=self.store.preview(rev)["token"])

    def change_design(self):
        self.write("unit.kicad_sch", b'(kicad_sch (sheet (property "Sheetfile" "new.kicad_sch")))')
        self.write("new.kicad_sch", b"(kicad_sch)")
        self.write("unit.kicad_pcb", b"(kicad_pcb (version 20260101))")
        self.write("route.plan", b"route 2\n")
        for name in ("sub/one.kicad_sch", "sub/two.kicad_sch", "unit.kicad_dru"):
            (self.root / name).unlink()
        (self.root / "sub").rmdir()

    def test_restore_files_and_parent_links(self):
        a = self.store.create(self.declared)
        self.assertIsNone(self.store.inspect(a)["parent"])
        self.assertEqual(self.store.inspect(a)["files"], digests(self.files))
        self.change_design()
        b = self.store.create()
        history = tree(self.store.store)
        before = tree(self.root)
        report = self.store.preview(a)
        self.assertEqual(tree(self.root), before)
        self.assertEqual(report["changes"], {
            "unit.kicad_sch": "modified", "unit.kicad_pcb": "modified",
            "route.plan": "modified", "new.kicad_sch": "removed",
            "sub/one.kicad_sch": "added", "sub/two.kicad_sch": "added",
            "unit.kicad_dru": "added", "unit.kicad_pro": "unchanged",
            "rules/local.json": "unchanged"})
        self.assertFalse(report["external_edits"])
        self.assertEqual(report["current"], digests(self.saved(b)))
        self.assertEqual(report["target"], digests(self.files))
        c = self.restore(a)
        self.assertEqual(self.store.history(), [a, b, c])
        self.assertEqual(self.store.inspect(b)["parent"], a)
        record = self.store.inspect(c)
        self.assertEqual(record["parent"], b)
        self.assertEqual(record["restored_from"], a)
        self.assertIs(record["checks_valid"], False)
        self.assertIs(record["approvals_inherited"], False)
        self.assertEqual(record["files"], digests(self.files))
        self.assertEqual(self.saved(c), self.files)
        self.assertEqual({n: (self.root / n).read_bytes() for n in self.files}, self.files)
        self.assertFalse((self.root / "new.kicad_sch").exists())
        self.assertEqual(self.saved(b)["route.plan"], b"route 2\n")
        after = tree(self.store.store)
        self.assertEqual(history, {key: after[key] for key in history})
        self.assertEqual(self.saved(self.restore(b)), self.saved(b))

    def test_no_automatic_capture_or_private_files(self):
        for name in ("credentials.json", ".env", "api-token.txt", "supplier/quote.json",
                     "distributor-cache/items.json", "response.json", "other.kicad_sch"):
            self.write(name, b"private")
        self.assertEqual(self.store.history(), [])
        self.assertTrue(self.store.preview("absent")["errors"])
        self.assertFalse(self.store.store.exists())
        a = self.store.create(self.declared)
        self.assertEqual(self.saved(a), self.files)
        for name in ("credentials.json", "supplier/quote.json", "distributor-cache/items.json",
                     "api-token.txt", "response.json", "../escape.plan", "x.exe", "/x.json",
                     ".unit.snapshots/x.json"):
            with self.subTest(name=name), self.assertRaises(ValueError):
                self.store.create([name])
        for data in (b'{"apiKey":"private"}', b'{"supplier_response":{}}',
                     br'{"api\u004bey":"private"}', b"password=private", b"Authorization: Bearer private", b"x\0y"):
            self.write("rules/local.json", data)
            with self.assertRaises(ValueError):
                self.store.create(self.declared)
        self.assertEqual(self.store.history(), [a])
        self.assertNotIn(b"private", b"".join(x for x in tree(self.store.store).values() if x))

    def test_incomplete_design(self):
        for data in (b"(invalid)", b"(kicad_sch (sheet))",
                     b'(kicad_sch (sheet (property "Sheetfile" "absent.kicad_sch")))'):
            self.write("unit.kicad_sch", data)
            with self.assertRaises(ValueError):
                self.store.create()
        self.assertFalse(self.store.store.exists())

    def test_approval_applies_to_one_preview_only(self):
        a = self.store.create(self.declared)
        report = self.store.preview(a)
        self.write("route.plan", b"edit")
        before = tree(self.root)
        for approved in (False, 1, True):
            with self.assertRaises(ValueError):
                self.store.restore(a, approved=approved, token=report["token"])
        self.assertEqual(tree(self.root), before)
        self.assertTrue(self.store.preview(a)["external_edits"])
        c = self.restore(a)
        first, b, last = self.store.history()
        self.assertEqual((first, last), (a, c))
        self.assertEqual(self.saved(b), {**self.files, "route.plan": b"edit"})
        self.assertEqual(self.store.inspect(c)["parent"], b)
        self.assertEqual(self.saved(c), self.files)
        self.restore(b)
        self.assertEqual((self.root / "route.plan").read_bytes(), b"edit")

    def test_preserve_a_local_file_that_is_no_longer_in_the_design(self):
        a = self.store.create(self.declared)
        self.write("route.plan", b"independent")
        b = self.store.create(["rules/local.json"])
        self.assertNotIn("route.plan", self.saved(b))
        self.assertTrue(self.store.preview(a)["external_edits"])
        c = self.restore(a)
        backup = self.store.inspect(c)["parent"]
        self.assertEqual(self.saved(backup)["route.plan"], b"independent")
        self.assertEqual(self.store.inspect(backup)["parent"], b)

    def test_damage_blocks_restore_even_after_approval(self):
        a = self.store.create(self.declared)
        self.change_design()
        self.store.create()
        token = self.store.preview(a)["token"]
        folder = self.store.store / a
        for name, data in (("files/unit.kicad_pcb", None), ("files/sub/two.kicad_sch", b"bad"),
                           ("manifest.json", b"{}")):
            path = folder / name
            original = path.read_bytes()
            if data is None:
                path.unlink()
            else:
                path.write_bytes(data)
            before = tree(self.root)
            report = self.store.preview(a)
            self.assertTrue(report["errors"])
            self.assertNotIn("token", report)
            with self.assertRaises(ValueError):
                self.store.restore(a, approved=True, token=token)
            self.assertEqual(tree(self.root), before)
            path.write_bytes(original)

    def test_damaged_current_backup_blocks_restore(self):
        a = self.store.create(self.declared)
        self.write("route.plan", b"the only copy")
        b = self.store.create()
        token = self.store.preview(a)["token"]
        (self.store.store / b / "files/route.plan").unlink()
        before = tree(self.root)
        self.assertIn("route.plan", str(self.store.preview(a)["errors"]))
        with self.assertRaises(ValueError):
            self.store.restore(a, approved=True, token=token)
        self.assertEqual(tree(self.root), before)

    def test_failed_write_restores_the_complete_tree(self):
        a = self.store.create(self.declared)
        self.change_design()
        before = tree(self.root)
        replace = os.replace

        def fail_last(src, dst):
            if Path(dst).parent == self.store.store and Path(dst).name.startswith("00000003-"):
                self.assertEqual(len(self.store.history()), 2)
                raise OSError("Cannot publish the last revision.")
            replace(src, dst)

        link = os.link

        def fail_link(src, dst):
            if Path(dst) == self.root / "sub/two.kicad_sch":
                self.assertFalse((self.root / "new.kicad_sch").exists())
                self.assertTrue((self.root / "sub/one.kicad_sch").exists())
                raise OSError("Cannot install the sheet.")
            link(src, dst)

        for method, failure in (("link", fail_link), ("replace", fail_last)):
            with mock.patch.object(os, method, failure), self.assertRaisesRegex(OSError, "Cannot"):
                self.restore(a)
            self.assertEqual(tree(self.root), before)
        with mock.patch.object(Path, "write_bytes", side_effect=OSError("Disk full")):
            with self.assertRaisesRegex(OSError, "Disk full"):
                self.restore(a)
        self.assertEqual(tree(self.root), before)

    def test_change_during_staging(self):
        a = self.store.create(self.declared)
        self.change_design()
        stage = self.store._stage

        def edit(*args):
            result = stage(*args)
            self.write("route.plan", b"new edit")
            return result

        before = tree(self.root)
        with mock.patch.object(self.store, "_stage", edit), self.assertRaisesRegex(ValueError, "changed"):
            self.restore(a)
        self.assertEqual(tree(self.root), {**before, "route.plan": b"new edit"})

    def test_links_and_missing_inputs(self):
        a = self.store.create(self.declared)
        path = self.root / "route.plan"
        path.unlink()
        self.assertIn("route.plan", str(self.store.preview(a)["errors"]))
        os.link(self.project, path)
        self.assertTrue(self.store.preview(a)["errors"])
        path.unlink()
        try:
            path.symlink_to(self.project)
        except OSError as exc:
            self.skipTest(str(exc))
        self.assertIn("Indirect", str(self.store.preview(a)["errors"]))

    def test_temporary_and_permanent_directory_locks(self):
        error = PermissionError("Directory in use.")
        error.winerror = 5
        with mock.patch.object(snapshots.time, "sleep"), \
                mock.patch.object(os, "replace", side_effect=[error, None]) as replace:
            snapshots._move_revision("stage", "destination")
            self.assertEqual(replace.call_count, 2)
        before = tree(self.root)
        with mock.patch.object(snapshots.time, "sleep"), \
                mock.patch.object(os, "replace", side_effect=error), self.assertRaises(PermissionError):
            self.store.create()
        self.assertEqual(tree(self.root), before)

    def test_sheet_paths_relative_to_parent_and_project(self):
        self.write("sub/one.kicad_sch",
                   b'(kicad_sch (sheet (property "Sheetfile" "../other.kicad_sch"))'
                   b' (sheet (property "Sheetfile" "${KIPRJMOD}/sub/two.kicad_sch")))')
        self.write("other.kicad_sch", b"(kicad_sch)")
        saved = self.saved(self.store.create())
        self.assertIn("other.kicad_sch", saved)
        self.assertIn("sub/two.kicad_sch", saved)

    def test_command_line(self):
        def call(*args):
            with mock.patch.object(sys, "argv", ["tool", str(self.project), *args]), \
                    mock.patch("sys.stdout", new_callable=io.StringIO) as output:
                self.assertEqual(snapshots.main(), 0)
                return json.loads(output.getvalue())

        a = call("create", "--include", "route.plan")
        token = call("preview", a)["token"]
        b = call("restore", a, "--approve", token)
        self.assertEqual([row["revision"] for row in call("history")], [a, b])
        with mock.patch("sys.stderr", new_callable=io.StringIO), self.assertRaises(SystemExit):
            call("restore", a, "--approve", token)


if __name__ == "__main__":
    unittest.main()
