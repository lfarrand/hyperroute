#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 602. A two-device project with shared pads, a 3D model and a model include."""
from contextlib import redirect_stderr, redirect_stdout
import copy
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from test_project_save_check import contents, project, replace, uid
import library_identity as identity
import library_snapshot as library
from project_save_check import Project, resave


SYMBOL, COMPONENT, PACKAGE, FIRST, SECOND, PART, OTHER = map(uid, range(20, 27))
PATH = f"/{uid(1)}/{uid(2)}/{uid(4)}/"
MODEL = "${KIPRJMOD}/models/body.wrl"


def fixture(root):
    board = project(root)
    replace(board, '(footprint "Local:Case"', f'''(segment (start 10 10) (end 20 10)
            (width 0.25) (layer "F.Cu") (net 0) (uuid "{uid(10)}"))
            (footprint "Local:Case"''')
    for path in [root / "lib/parts.kicad_sym", root / "sub/leaf.kicad_sch"]:
        replace(path, '(symbol "Part_1_1"', '''(symbol "Part_1_1"
            (pin passive line (at 0 2.54 0) (length 2.54)
              (name "B" (effects (font (size 1 1)))) (number "2" (effects (font (size 1 1)))))''')
    replace(root / "sub/leaf.kicad_sch", '(instances', '''(property "Sim.Library"
        "${KIPRJMOD}/models/device.lib" (at 0 0 0)) (instances''')
    for path in [board, root / "lib/parts.pretty/Case.kicad_mod"]:
        replace(path, '(pad "1"', f'(model "{MODEL}") (pad "1"')
    models = root / "models"
    models.mkdir()
    (models / "body.wrl").write_bytes(b"#VRML V2.0 utf8\nShape { geometry Box { size 1 2 3 } }\n")
    (models / "device.lib").write_bytes(b'.include "sub.lib"\n')
    (models / "sub.lib").write_bytes(b".model Test D\n")
    doc = dict(
        schema_version=1,
        symbols={SYMBOL: dict(name="Graphic", lib_id="Local:Part", pins={"1": "1", "2": "1"})},
        components={COMPONENT: dict(name="Logical", signals={
            "a": dict(name="A", type="passive"), "b": dict(name="B", type="passive")},
            gates={"1": dict(symbol=SYMBOL, pins={"1": "a", "2": "b"})})},
        packages={PACKAGE: dict(name="Body", lib_id="Local:Case", pads=["1", "2"],
                                dimensions_mm=[4, 2, 1])},
        devices={key: dict(name="Variant", component=COMPONENT, package=PACKAGE,
                           datasheet_revision="R1", map={"a": "1", "b": "2"})
                 for key in (FIRST, SECOND)},
        parts={key: dict(name="Stock", device=device, manufacturer="Example", mpn="P" + str(n),
                         alternates=[], sourcing=[dict(date="2026-12-01", note="Approved")])
               for n, (key, device) in enumerate(((PART, FIRST), (OTHER, SECOND), (uid(27), FIRST)))},
        instances={PATH + uid(6): PART, PATH + uid(7): OTHER})
    doc["parts"][PART]["alternates"] = [uid(27)]
    (root / library.MANIFEST).write_bytes(library.encode(doc))
    return board, doc


class LibraryTests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.base = Path(folder.name).resolve()
        self.root = self.base / "source"
        self.board, self.doc = fixture(self.root)
        self.store = self.base / "library"
        self.mod = self.root / "lib/parts.pretty/Case.kicad_mod"
        self.manifest = self.root / library.MANIFEST

    def write(self):
        self.manifest.write_bytes(library.encode(self.doc))

    def freeze(self):
        before = contents(self.root)
        snapshot = library.collect(self.board)
        library.publish(self.store, snapshot, None)
        self.assertEqual(before, contents(self.root))
        return library.current(self.store)

    def run_cli(self, *args, code=0):
        out, err = io.StringIO(), io.StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            self.assertEqual(library.main(list(map(str, args))), code, err.getvalue())
        return json.loads(out.getvalue()) if out.getvalue() else err.getvalue()

    def test_freeze_repeat_relocate_and_verify_all_inputs(self):
        path = self.freeze()
        snapshot = library.load(path)
        self.assertEqual(snapshot.files, contents(path))
        self.assertEqual(snapshot.files, library.collect(self.board).files)
        self.assertEqual(snapshot.files, library.collect(path / self.board.name).files)
        for name in ("board.kicad_pcb", "board.kicad_sch", "sub/leaf.kicad_sch"):
            self.assertEqual(snapshot.files[name], (self.root / name).read_bytes())
        self.assertEqual(snapshot.doc["packages"][PACKAGE]["assets"]["models"]["models/body.wrl"],
                         library.digest(snapshot.files["models/body.wrl"]))
        for model in ("device.lib", "sub.lib", "body.wrl"):
            self.assertIn("models/" + model, snapshot.files)
        shutil.rmtree(self.root)
        moved = self.base / "offline"
        self.store.rename(moved)
        self.assertEqual(library.load(library.current(moved)).revision, path.name)
        for name, data in snapshot.files.items():
            target = moved / path.name / name
            target.write_bytes(data + b" ")
            with self.assertRaisesRegex(ValueError, "Digest mismatch|index changed"):
                library.load(moved / path.name)
            target.write_bytes(data)

    def test_external_library_and_model_relocation(self):
        external = self.base / "external"
        external.mkdir()
        for table in ("sym", "fp"):
            replace(self.root / (table + "-lib-table"), "${KIPRJMOD}/lib", (external / "lib").as_posix())
        for name in (self.mod, self.board):
            replace(name, MODEL, (external / "models/body.wrl").as_posix())
        replace(self.root / "sub/leaf.kicad_sch", "${KIPRJMOD}/models", (external / "models").as_posix())
        for directory in ("lib", "models"):
            (self.root / directory).rename(external / directory)
        source = contents(self.root)
        self.run_cli("freeze", self.store, self.board, code=1)
        result = self.run_cli("freeze", self.store, self.board, "--external", external)
        self.assertEqual(contents(self.root), source)
        shutil.rmtree(external)
        shutil.rmtree(self.root)
        self.assertEqual(result, self.run_cli("verify", self.store))
        snapshot = library.load(library.current(self.store))
        self.assertIn("kr_external/models/sub.lib", snapshot.files)
        self.assertFalse(any(external.as_posix().encode() in data for data in snapshot.files.values()))
        self.live_round_trip(self.store / result["board"])

    def live_round_trip(self, board):
        if not shutil.which("kicad-cli") and os.environ.get("KR_REQUIRE_LIVE") != "1":
            self.skipTest("KiCad CLI unavailable")
        work = self.base / "private"
        shutil.copytree(board.parent, work)
        copy_board = work / board.name
        original = library.collect(copy_board)
        resave(work, Project(copy_board))
        saved = library.collect(copy_board)
        saved.valid()
        self.assertEqual(saved.doc, original.doc)
        self.assertEqual(saved.files["kr_external/models/body.wrl"],
                         original.files["kr_external/models/body.wrl"])
        self.assertEqual(len(Project(copy_board).parsed[board.name].find_all("segment")), 1)
        self.assertEqual(library.load(board.parent).revision, original.revision)

    def test_review_cancel_apply_and_reverse(self):
        original = self.freeze()
        before = contents(self.store)
        self.doc["symbols"][SYMBOL]["name"] = "Renamed"
        self.write()
        report = self.run_cli("update", self.store, self.board)
        self.assertEqual(report["impact"], "cosmetic")
        self.assertEqual(report["affected"], {FIRST: [PATH + uid(6)], SECOND: [PATH + uid(7)]})
        self.assertEqual(contents(self.store), before)
        applied = self.run_cli("update", self.store, self.board, "--approve", report["approval"])
        self.assertEqual(applied["status"], "applied")
        active = library.current(self.store)
        self.assertEqual(active.name, report["after"])
        self.assertEqual(library.load(active).doc["instances"], self.doc["instances"])
        self.assertEqual(library.review(self.store, self.board)["impact"], "unchanged")
        previous = original / self.board.name
        token = library.review(self.store, previous)["approval"]
        library.review(self.store, previous, approve=token)
        self.assertEqual(library.current(self.store), original)
        self.assertEqual(contents(original), library.load(original).files)
        (active / "models/sub.lib").write_bytes(b"changed")
        with self.assertRaisesRegex(ValueError, "Digest mismatch"):
            library.review(self.store, active / self.board.name)
        self.assertEqual(library.current(self.store), original)

    def test_shared_pad_removed_and_maps_checked_together(self):
        self.freeze()
        before = contents(self.store)
        raw = self.mod.read_bytes()
        replace(self.mod, '(pad "2"', '(pad "3"')
        self.doc["packages"][PACKAGE]["pads"] = ["1", "3"]
        self.write()
        result = self.run_cli("update", self.store, self.board, code=1)
        self.assertEqual(set(result["broken_devices"]), {FIRST, SECOND})
        self.assertEqual(set(result["affected"]), {FIRST, SECOND})
        self.assertNotIn("approval", result)
        self.mod.write_bytes(raw)
        self.doc["packages"][PACKAGE]["pads"] = ["1", "2"]
        for device in self.doc["devices"].values():
            device["map"] = {"a": "2", "b": "1"}
        self.write()
        report = library.review(self.store, self.board, approve="wrong")
        self.assertIn("rewired", str(report["broken_devices"]))
        for key in (FIRST, SECOND):
            self.doc["devices"][key].update(map={"a": "1", "b": "2"}, datasheet_revision="R2")
            self.write()
            result = library.review(self.store, self.board)
            if key == FIRST:
                self.assertEqual(list(result["broken_devices"]), [SECOND])
        self.assertEqual(contents(self.store), before)
        self.assertEqual(result["status"], "preview")
        self.assertEqual(set(result["affected"]), {FIRST, SECOND})
        library.review(self.store, self.board, approve=result["approval"])
        active = library.load(library.current(self.store))
        self.assertEqual(active.doc["devices"], self.doc["devices"])

    def test_changed_definition_or_gate_cannot_hide_behind_rename(self):
        self.freeze()
        self.doc["symbols"][SYMBOL]["name"] = "Same ID"
        self.doc["components"][COMPONENT]["gates"]["1"]["pins"] = {"1": "b", "2": "a"}
        self.write()
        self.assertEqual(len(library.review(self.store, self.board)["broken_devices"]), 2)
        self.doc["components"][COMPONENT]["gates"]["1"]["pins"] = {"1": "a", "2": "b"}
        self.write()
        sym = self.root / "lib/parts.kicad_sym"
        replace(sym, '(name "B"', '(name "Z"')
        self.assertEqual(len(library.review(self.store, self.board)["broken_devices"]), 2)
        replace(sym, '(name "Z"', '(name "B"')
        replace(self.mod, "(at 3 0)", "(at 4 0)")
        report = library.review(self.store, self.board)
        self.assertEqual(report["impact"], "breaking")
        self.assertEqual(len(report["affected"]), 2)
        replace(self.board, "(at 3 0)", "(at 4 0)")
        self.assertIn("Design files changed", library.review(self.store, self.board)["errors"])

    def test_stale_approval_and_failed_switch(self):
        approved = self.freeze()
        self.doc["parts"][PART]["mpn"] = "Changed"
        self.write()
        token = library.review(self.store, self.board)["approval"]
        model = self.root / "models/sub.lib"
        model.write_bytes(b".model Other D\n")
        with self.assertRaisesRegex(ValueError, "Approval"):
            library.review(self.store, self.board, approve=token)
        review = library.review(self.store, self.board)
        self.assertEqual(set(review["affected"]), {FIRST, SECOND})
        token = review["approval"]
        move = os.replace

        def fail_marker(source, dest):
            if dest.name == "CURRENT":
                raise OSError("interrupted")
            move(source, dest)

        with patch.object(os, "replace", fail_marker), self.assertRaisesRegex(OSError, "interrupted"):
            library.review(self.store, self.board, approve=token)
        self.assertEqual(library.current(self.store), approved)
        self.assertEqual(library.load(approved).revision, approved.name)
        with self.assertRaisesRegex(ValueError, "revision changed"):
            library.publish(self.store, library.collect(self.board), "stale")
        library.review(self.store, self.board, approve=token)
        self.assertNotEqual(library.current(self.store), approved)

    def test_fail_closed_on_identity_and_schema_errors(self):
        original = copy.deepcopy(self.doc)
        for target, key, value in (
            ((), "schema_version", True), (("symbols", SYMBOL), "pins", {"2": "1"}),
            (("components", COMPONENT, "gates", "1"), "symbol", "Graphic"),
            (("packages", PACKAGE), "dimensions_mm", [3, 1, 0]),
            (("packages", PACKAGE), "pads", ["1", "1"]),
            (("parts", PART), "alternates", [OTHER]), (("parts", PART), "mpn", ""),
            (("parts", PART), "sourcing", [{"date": "2026-02-30", "note": "Stock"}]),
            (("instances",), PATH + uid(6), "Stock"), (("instances",), PATH + uid(50), PART),
            (("devices", FIRST), "component", "Logical"), (("devices", SECOND), "map", {}),
            (("devices", FIRST), "package", uid(90)), (("devices", FIRST), "datasheet_revision", "")):
            self.doc = copy.deepcopy(original)
            entry = self.doc
            for name in target:
                entry = entry[name]
            entry[key] = value
            self.write()
            with self.subTest(key=key), self.assertRaises(ValueError):
                library.collect(self.board).valid()
        with self.assertRaisesRegex(ValueError, "Duplicate"):
            identity.read_manifest(b'{"schema_version":1, "schema_version":1}')
        self.assertFalse(self.store.exists())

    def test_missing_indirect_or_remote_models_and_recursive_include(self):
        model = self.root / "models/sub.lib"
        for data in (b'.include "device.lib"', b'.include "../../../other"',
                     b'.include "https://invalid.example/other"'):
            model.write_bytes(data)
            with self.assertRaises(ValueError):
                self.freeze()
        model.unlink()
        with self.assertRaises(ValueError):
            self.freeze()
        model.write_bytes(b".model X D")
        replace(self.mod, MODEL, "https://invalid.example/body.wrl")
        with self.assertRaises(ValueError):
            self.freeze()
        self.assertFalse(self.store.exists())

    def test_coordinated_signal_change_needs_both_maps(self):
        self.freeze()
        component = self.doc["components"][COMPONENT]
        component["gates"]["1"]["pins"]["2"] = "return"
        component["signals"]["return"] = component["signals"].pop("b")
        for key in (FIRST, SECOND):
            device = self.doc["devices"][key]
            device["map"]["return"] = device["map"].pop("b")
            self.write()
            result = library.review(self.store, self.board)
            if key == FIRST:
                self.assertEqual(list(result["broken_devices"]), [SECOND])
                self.assertEqual(result["status"], "blocked")
        self.assertEqual(result["impact"], "breaking")
        self.assertEqual(result["status"], "preview")
        self.assertEqual(len(result["affected"]), 2)
        library.review(self.store, self.board, approve=result["approval"])
        self.assertEqual(library.load(library.current(self.store)).doc["devices"], self.doc["devices"])

    def test_wrong_order_code_cache_or_orphaned_gate(self):
        leaf = self.root / "sub/leaf.kicad_sch"
        for path, old, new, reason in (
            (leaf, "(instances", '(property "MPN" "wrong") (instances', "Wrong mpn"),
            (self.board, '(path "', '(property "Manufacturer" "wrong") (path "', "Wrong manufacturer"),
            (leaf, '(name "A"', '(name "B"', "cache"),
        ):
            before = path.read_bytes()
            replace(path, old, new)
            with self.assertRaisesRegex(ValueError, reason):
                self.freeze()
            path.write_bytes(before)
        self.doc["symbols"][SYMBOL]["pins"]["1"] = "0"
        self.write()
        self.assertIn("Graphic pins", str(library.collect(self.board).errors))
        self.doc["symbols"][SYMBOL]["pins"]["1"] = "1"
        self.doc["packages"][PACKAGE]["pads"] = ["1"]
        self.write()
        self.assertIn("Physical pads", str(library.collect(self.board).errors))

    def test_board_only_footprint_needs_uuid_and_no_name_fallback(self):
        replace(self.board, f'(path "{PATH}{uid(6)}")', "")
        with self.assertRaisesRegex(ValueError, "Missing footprint binding"):
            self.freeze()
        self.doc["instances"][uid(8)] = PART
        self.write()
        self.freeze()
        self.doc["instances"][uid(8)] = OTHER
        self.write()
        report = library.review(self.store, self.board)
        self.assertEqual(report["impact"], "breaking")
        self.assertIn(uid(8), report["affected"][FIRST])
        self.assertIn(uid(8), report["affected"][SECOND])

    def test_model_sections_and_staging_failure(self):
        model = self.root / "models/device.lib"
        model.write_bytes(b'.lib "sub.lib" TYP\n')
        (self.root / "models/sub.lib").write_bytes(b".lib TYP\n.model X D\n.endl TYP\n")
        before = self.freeze()
        self.doc["symbols"][SYMBOL]["name"] = "Changed"
        self.write()
        token = library.review(self.store, self.board)["approval"]
        original = contents(self.store)
        open_path = Path.open

        def fail_mid_write(path, mode="r", *args, **kwargs):
            if mode == "xb" and path.name == library.INDEX:
                raise OSError("full disk")
            return open_path(path, mode, *args, **kwargs)

        with patch.object(Path, "open", fail_mid_write), self.assertRaisesRegex(OSError, "full disk"):
            library.review(self.store, self.board, approve=token)
        self.assertEqual(contents(self.store), original)
        self.assertEqual(library.current(self.store), before)

    def test_two_units_cannot_select_different_order_codes(self):
        leaf = self.root / "sub/leaf.kicad_sch"
        for path in (self.root / "lib/parts.kicad_sym", leaf):
            replace(path, '(symbol "Part_1_1"', '(symbol "Part_2_1"')
            replace(path, '(pin passive line (at 0 0', ') (symbol "Part_1_1" (pin passive line (at 0 0')
        replace(leaf, '(reference "U2") (unit 1)', '(reference "U1") (unit 2)')
        replace(leaf, f'(unit 1) (in_bom yes) (on_board yes) (uuid "{uid(7)}")',
                f'(unit 2) (in_bom yes) (on_board yes) (uuid "{uid(7)}")')
        # Both units share one physical footprint.
        raw = self.board.read_text(encoding="utf-8")
        self.board.write_text(raw[:raw.rindex('(footprint "Local:Case"')] + ")", encoding="utf-8")
        self.doc["symbols"][SYMBOL]["pins"]["2"] = "2"
        gates = self.doc["components"][COMPONENT]["gates"]
        gates["1"]["pins"].pop("2")
        gates["2"] = dict(symbol=SYMBOL, pins={"2": "b"})
        self.write()
        with self.assertRaisesRegex(ValueError, "Different parts"):
            self.freeze()
        self.doc["instances"][PATH + uid(7)] = PART
        self.write()
        self.freeze()
        self.doc["symbols"][SYMBOL]["name"] = "New name"
        self.write()
        report = library.review(self.store, self.board)
        self.assertEqual(report["affected"][FIRST], [PATH + uid(6), PATH + uid(7)])

    def test_same_name_cannot_replace_missing_identity(self):
        self.doc["symbols"][uid(40)] = self.doc["symbols"].pop(SYMBOL)
        self.write()
        with self.assertRaisesRegex(ValueError, "Missing symbol"):
            self.freeze()
        self.doc["components"][COMPONENT]["gates"]["1"]["symbol"] = uid(40)
        self.doc["symbols"][COMPONENT] = self.doc["symbols"].pop(uid(40))
        self.write()
        with self.assertRaisesRegex(ValueError, "repeated UUID"):
            self.freeze()

    def test_live_pin_table_import(self):
        binary = os.environ.get("KR_PIN_TABLE")
        if not binary or not shutil.which("kicad-cli"):
            self.skipTest("Build kr_pin_table and install KiCad to test the CSV importer")
        pins = self.root / "table.csv"
        rows = ["pin,signal,type,pad", "1,GND,power_in,1", "2,VDD,power_in,2"]
        rows.extend(f"{n},IO{n},bidirectional,{n}" for n in range(3, 65))
        self.mod.write_text("(footprint QFN " + "".join(
            f'(pad "{n}" smd rect)' for n in range(1, 65)) + ")", encoding="utf-8")
        command = [binary, "QFN", pins, self.mod, "64"]
        for data in (rows[:-1], rows[:-1] + [rows[2]]):
            pins.write_text("\n".join(data), encoding="utf-8")
            result = subprocess.run(command, capture_output=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertEqual(result.stdout, b"")
        pins.write_text("\n".join(rows), encoding="utf-8")
        symbol = self.root / "pins.kicad_sym"
        symbol.write_bytes(subprocess.check_output(command))
        subprocess.run(["kicad-cli", "sym", "export", "svg", "--symbol", "QFN",
                        "--output", self.base, symbol], check=True, capture_output=True)
        self.assertTrue(any(self.base.glob("*.svg")))


if __name__ == "__main__":
    unittest.main()
