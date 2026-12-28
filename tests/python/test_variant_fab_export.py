# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the part identities and the delivered bytes without KiCad."""
import contextlib
import csv
import hashlib
import io
import json
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import variant_fab_export as fab


REPLACE = """(variant (name "Alt") (field (name "Value") (value "22k"))
             (field (name "MPN") (value "R,22&A<2>")))"""
OMIT = '(variant (name "Lite") (dnp yes))'
FRONT = '(property "Reference" "R1") (property "Value" "10k") (property "MPN" "R10")'
BACK = '(property "Reference" "C2") (property "Value" "1u") (property "Manufacturer Part Number" "C1")'
BOARD = f"""(kicad_pcb (variants (variant (name "Alt")) (variant (name "Lite")))
    (footprint "Lib:R" (layer "F.Cu") (at 10.5 4 90) (path "/r") {FRONT} {REPLACE})
    (footprint "Lib:C" (layer "B.Cu") (at 21 11) (path "/sub/c") {BACK} {OMIT}))"""
SHEET = f"""(kicad_sch (uuid root)
    (symbol (uuid r) {FRONT} (property "Footprint" "Lib:R")
        (instances (project radio (path "/root" (reference "R1") {REPLACE}))))
    (sheet (uuid sub) (property "Sheetfile" "channel.kicad_sch"))
    (symbol (on_board no)) (symbol (property "Reference" "#PWR01")))"""
CHANNEL = f"""(kicad_sch (uuid child)
    (symbol (uuid c) {BACK} (property "Footprint" "Lib:C")
        (instances (project radio (path "/root/sub" (reference "C2") {OMIT})))))"""


def load(path):
    return json.loads(path.read_bytes())


def save(path, content):
    path.write_text(json.dumps(content), encoding="utf-8")


def rows(folder, name):
    with (folder / name).open(encoding="utf-8", newline="") as stream:
        return list(csv.DictReader(stream))


class Packages(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.output = self.root / "output"
        self.board = self.root / "radio.kicad_pcb"
        self.sheet = self.root / "radio.kicad_sch"
        self.child = self.root / "channel.kicad_sch"
        for file, source in ((self.board, BOARD), (self.sheet, SHEET), (self.child, CHANNEL)):
            file.write_text(source, encoding="utf-8")
        self.orders = {}
        for key in ("", "Alt", "Lite"):
            folder = self.root / (key or "base")
            folder.mkdir()
            files = {"front.gbr": b"copper\r\n", "holes.drl": b"\x00\xff",
                     "paste.gbr": b"R1" if key == "Lite" else b"R1 C2"}
            paths = {}
            for name, data in files.items():
                paths[name] = folder / name
                paths[name].write_bytes(data)
            self.orders[key] = dict(fabrication=paths,
                                    order_options={"finish": dict(value="ENIG", source="drawing A")})
        self.orders["Alt"]["shop_limits"] = {"hole_mm": {"value": 0.2, "source": "shop rev 3"}}
        self.orders["Lite"]["shop_limits"] = {"paste": None, "gap": {"value": "unknown"}}

    def export(self):
        return fab.export_packages(self.board, self.sheet, self.orders, self.output)

    def test_three_variants(self):
        paths = self.export()
        self.assertEqual([p.parent.name for p in paths], ["base", "Alt", "Lite"])
        self.assertEqual({p.name for p in (self.output / "shared").iterdir()}, {"front.gbr", "holes.drl"})
        for path in paths:
            folder = path.parent
            name = folder.name
            order = self.orders["" if name == "base" else name]
            record = load(path)
            self.assertTrue(fab.verify_manifest(path))
            self.assertEqual(record["changes"], {"base": {}, "Alt": {"R1": "replaced"},
                                                 "Lite": {"C2": "DNP"}}[name])
            self.assertEqual(record["order_options"], order["order_options"])
            self.assertEqual(record["unknown_shop_limits"], name != "Alt")
            self.assertEqual(record["unknown_limits"], ["gap", "paste"] if name == "Lite" else [])
            self.assertEqual(record["shop_limits"], order.get("shop_limits", {}))
            self.assertEqual(len(record["files"]), 7)
            for file, info in record["files"].items():
                data = (folder / file).read_bytes()
                self.assertEqual(hashlib.sha256(data).hexdigest(), info["sha256"])
                self.assertEqual(info["shared"], file in ("../shared/front.gbr", "../shared/holes.drl"))
                if "/" in file:
                    self.assertEqual(data, order["fabrication"][Path(file).name].read_bytes())
            expected = {"R1": ("22k", "R,22&A<2>") if name == "Alt" else ("10k", "R10")}
            if name != "Lite":
                expected["C2"] = ("1u", "C1")
            for file in ("bom.csv", "cpl.csv"):
                items = rows(folder, file)
                self.assertEqual(len(items), len(expected))
                self.assertEqual({r["ref"]: (r["value"], r["mpn"]) for r in items}, expected)
                self.assertEqual({r["variant"] for r in items}, {name})
            cpl = rows(folder, "cpl.csv")
            resistor = next(r for r in cpl if r["ref"] == "R1")
            self.assertEqual([resistor[k] for k in ("x", "y", "angle", "side")],
                             ["10.5", "4.0", "90.0", "front"])
            fitted = set()
            for face, ref in (("front", "R1"), ("back", "C2")):
                svg = ET.parse(folder / (face + ".svg"))
                titles = svg.findall(".//{*}title")
                self.assertEqual(len(titles), 1)
                label = titles[0].text
                self.assertIn("  " + ref + "  ", label)
                self.assertEqual(bool(svg.findall(".//{*}path")), ref not in expected)
                if "DNP" not in label:
                    fitted.add(ref)
                    self.assertIn("  ".join(expected[ref]), label)
                    self.assertIn(label, [e.text for e in svg.findall(".//{*}text")])
            self.assertEqual(fitted, set(expected))

    def test_determinism_and_independence(self):
        original = self.export()
        self.orders = dict(reversed(self.orders.items()))
        self.output = self.root / "again"
        self.export()
        for first in original:
            second = self.output / first.parent.name / first.name
            self.assertEqual(first.read_bytes(), second.read_bytes())
            for file in load(first)["files"]:
                self.assertEqual((first.parent / file).read_bytes(), (second.parent / file).read_bytes())
        shutil.rmtree(self.output / "base")
        shutil.rmtree(self.output / "Alt")
        self.board.unlink()
        self.sheet.unlink()
        self.assertTrue(fab.verify_manifest(self.output / "Lite" / "manifest.json"))

    def test_detect_each_changed_file_and_reject_a_new_digest_for_another_part(self):
        base, alt, lite = self.export()
        for file, info in load(alt)["files"].items():
            target = alt.parent / file
            original = target.read_bytes()
            target.write_bytes(original + b" ")
            with self.subTest(file=file), self.assertRaisesRegex(ValueError, "Incorrect file"):
                fab.verify_manifest(alt)
            target.write_bytes(original)
        for file in ("bom.csv", "cpl.csv", "front.svg", "back.svg", "fab/paste.gbr"):
            source = lite if file in ("back.svg", "fab/paste.gbr") else base
            data = (source.parent / file).read_bytes()
            target = alt.parent / file
            before = target.read_bytes()
            record = load(alt)
            original = alt.read_bytes()
            target.write_bytes(data)
            record["files"][file]["sha256"] = hashlib.sha256(data).hexdigest()
            save(alt, record)
            with self.subTest(swap=file), self.assertRaises(ValueError):
                fab.verify_manifest(alt)
            target.write_bytes(before)
            alt.write_bytes(original)
        alt.write_bytes(base.read_bytes())
        with self.assertRaises(ValueError):
            fab.verify_manifest(alt)

    def test_wrong_common_file_and_bad_manifest(self):
        base, alt, lite = self.export()
        record = load(lite)
        for key, replacement in (("changes", {}), ("unknown_shop_limits", False),
                                 ("parts", []), ("variant", "../base")):
            save(lite, {**record, key: replacement})
            with self.subTest(key=key), self.assertRaises(ValueError):
                fab.verify_manifest(lite)
        record["files"]["../shared/paste.gbr"] = record["files"].pop("fab/paste.gbr")
        record["files"]["../shared/paste.gbr"]["shared"] = True
        save(lite, record)
        with self.assertRaises(ValueError):
            fab.verify_manifest(lite)
        (alt.parent / "../shared/holes.drl").unlink()
        for path in (alt, base):
            with self.assertRaises(ValueError):
                fab.verify_manifest(path)

    def test_unlisted_files_and_wrong_reference_order(self):
        path = self.export()[0]
        for folder in (path.parent, self.output / "shared", path.parent / "fab"):
            extra = folder / "other.gbr"
            extra.write_bytes(b"other variant")
            with self.assertRaisesRegex(ValueError, "Unexpected"):
                fab.verify_manifest(path)
            extra.unlink()
        record = load(path)
        record["parts"].reverse()
        save(path, record)
        with self.assertRaisesRegex(ValueError, "reference lists"):
            fab.verify_manifest(path)

    def test_fit_a_base_dnp_and_share_all_plots(self):
        override = '(variant (name "Lite") (dnp no))'
        self.board.write_text(BOARD.replace(OMIT, "(attr smd dnp) " + override), encoding="utf-8")
        sheet = CHANNEL.replace(OMIT, override).replace("(uuid c)", "(uuid c) (dnp yes)")
        self.child.write_text(sheet, encoding="utf-8")
        for order in self.orders.values():
            order["fabrication"].pop("paste.gbr")
        base, _, lite = self.export()
        self.assertEqual(load(base)["changes"], {"C2": "DNP"})
        self.assertEqual(load(lite)["changes"], {"C2": "fitted"})
        self.assertFalse((lite.parent / "fab").exists())
        self.assertTrue(fab.verify_manifest(lite))

    def test_refuse_sheet_or_board_mismatch_before_publication(self):
        for path, source, old, new in [
            (self.sheet, SHEET, "22k", "24k"),
            (self.child, CHANNEL, "dnp yes", "dnp no"),
            (self.sheet, SHEET, "R10", "R11"),
            (self.sheet, SHEET, "Lib:R", "Lib:C"),
            (self.sheet, SHEET, '(reference "R1")', '(reference "R9")'),
            (self.child, CHANNEL, '/root/sub', '/root/other'),
            (self.board, BOARD, "/sub/c", "/sub/r"),
            (self.board, BOARD, "C2", "R1"),
            (self.board, BOARD, REPLACE, REPLACE * 2),
            (self.board, BOARD, "dnp yes", "dnp maybe"),
            (self.board, BOARD, "F.Cu", "F.Mask"),
            (self.board, BOARD, "10.5", "nan"),
            (self.board, BOARD, "90)", "90) (attr exclude_from_bom)"),
            (self.board, BOARD, '(name "Value")', '(name "Reference")'),
            (self.board, BOARD, '(name "Alt")', '(name "Other")'),
            (self.board, BOARD, "(at 21 11)", "(at 21 11) (at 11 21)"),
            (self.sheet, SHEET, "channel.kicad_sch", "radio.kicad_sch"),
            (self.sheet, SHEET, "Sheetfile", "Missing"),
            (self.sheet, SHEET, "kicad_sch (uuid", "wrong (uuid"),
        ]:
            self.assertIn(old, source)
            path.write_text(source.replace(old, new), encoding="utf-8")
            with self.subTest(change=new), self.assertRaises(ValueError):
                self.export()
            self.assertFalse(self.output.exists())
            path.write_text(source, encoding="utf-8")

    def test_single_variant_and_invalid_order(self):
        self.orders = {"Alt": self.orders["Alt"]}
        order = self.orders["Alt"]
        order["order_options"]["finish"]["source"] = ""
        with self.assertRaises(ValueError):
            self.export()
        self.assertFalse(self.output.exists())
        order["order_options"] = {}
        for key in ("../bad", "CON.drl", "FRONT.GBR"):
            order["fabrication"][key] = self.board
            with self.assertRaises(ValueError):
                self.export()
            del order["fabrication"][key]
        order["typo"] = True
        with self.assertRaises(ValueError):
            self.export()
        del order["typo"]
        path, = self.export()
        self.assertFalse(any(f["shared"] for f in load(path)["files"].values()))
        with self.assertRaises(ValueError):
            self.export()
        self.assertTrue(fab.verify_manifest(path))

    def test_cli_and_duplicate_order(self):
        orders = self.root / "orders.json"
        for order in self.orders.values():
            order["fabrication"] = {k: str(v.relative_to(self.root)) for k, v in order["fabrication"].items()}
        save(orders, self.orders)
        args = ["export", str(self.board), str(self.sheet), str(orders), str(self.output)]
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            self.assertEqual(fab.main(args), 0)
            self.assertEqual(fab.main(["verify", str(self.output / "Alt" / "manifest.json")]), 0)
            orders.write_bytes(b'{"Alt": {}, "Alt": {}}')
            self.assertEqual(fab.main(args), 1)


if __name__ == "__main__":
    unittest.main()
