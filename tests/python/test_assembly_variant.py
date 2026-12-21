# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Compare both assembly sets with the KiCad 10.0.9 exports of a synthetic project."""
import csv
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


def fixture(root):
    project = root / "parts.kicad_pro"
    project.write_text(json.dumps({"schematic": {"variants": [{"name": "A"}, {"name": "B"}]}}))
    board = project.with_suffix(".kicad_pcb")
    schematic = project.with_suffix(".kicad_sch")
    uid = "12345678-0123-4567-89ab-00000000000"
    variants = ('(variant (name "A") (dnp no) (field (name "MPN") (value "ALT-A")))'
                '(variant (name "B") (dnp yes) (field (name "MPN") (value "ALT-B")))')
    symbols, footprints = [], []
    for i in (1, 2):
        fields = (f'(property "Reference" "R{i}") (property "Value" "10k") '
                  '(property "MPN" "BASE")')
        overrides = variants if i == 1 else ""
        symbols.append(f'''(symbol (lib_id "Test:R") (at {10*i} 10 0) (unit 1)
          (in_bom yes) (on_board yes) (dnp {"yes" if i == 1 else "no"}) (uuid "{uid}{i}")
          {fields} (property "Footprint" "Test:R")
          (instances (project "parts" (path "/{uid}0" (reference "R{i}") (unit 1) {overrides}))))''')
        footprints.append(f'''(footprint "Test:R" (layer "F.Cu") (uuid "{uid}{i+2}")
          (at {10*i} 10) {fields} (path "/{uid}{i}")
          (attr smd {"dnp" if i == 1 else "exclude_from_pos_files"}) {overrides})''')
    schematic.write_text(f'''(kicad_sch (version 20250114) (generator "eeschema") (uuid "{uid}0")
      (lib_symbols (symbol "Test:R" (in_bom yes) (on_board yes)
        (property "Reference" "R") (property "Value" "R")
        (symbol "R_1_1" (pin passive line (at 0 0 0) (length 2.54)
          (name "A" (effects (font (size 1 1)))) (number "1" (effects (font (size 1 1))))))))
      {" ".join(symbols)} (sheet_instances (path "/" (page "1"))))''')
    board.write_text(f'''(kicad_pcb (version 20241229) (generator "pcbnew")
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
      (variants (variant (name "A")) (variant (name "B")))
      {" ".join(footprints)})''')
    return board, schematic


def export(root, board, schematic, variant, exclude):
    bom, pos = root / "bom.csv", root / "pos.csv"
    flags = ["--variant", variant] + (["--exclude-dnp"] if exclude else [])
    subprocess.run(["kicad-cli", "sch", "export", "bom", "--fields", "Reference,Value,Footprint,QUANTITY,DNP,MPN",
                    "--labels", "Refs,Value,Footprint,Qty,DNP,MPN", *flags, "-o", bom, schematic], check=True)
    subprocess.run(["kicad-cli", "pcb", "export", "pos", "--format", "csv",
                    *flags, "-o", pos, board], check=True)
    return bom, pos


class AssemblyExports(unittest.TestCase):
    def test_kicad_exports(self):
        if not os.environ.get("KR_ROUTER"):
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("Set KR_ROUTER to the router executable")
            self.skipTest("Set KR_ROUTER to run the assembly export check")
        if (not shutil.which("kicad-cli") or
                subprocess.check_output(["kicad-cli", "version"], text=True).strip() != "10.0.9"):
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("This check requires KiCad 10.0.9")
            self.skipTest("This check requires KiCad 10.0.9")
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            board, schematic = fixture(root)
            original = board.read_bytes()
            audit = root / "audit.json"
            for variant in ("A", "B"):
                for exclude in (False, True):
                    with self.subTest(variant=variant, exclude=exclude):
                        bom, pos = export(root, board, schematic, variant, exclude)
                        subprocess.run([os.environ["KR_ROUTER"], "--pcb-in", board,
                                        "--assembly-variant", variant, "--assembly-bom", bom,
                                        "--audit-json", audit] + (["--bom-exclude-dnp"] if exclude else []), check=True)
                        result = json.loads(audit.read_text())["assembly_variant"]
                        self.assertEqual(result["findings"], [])
                        self.assertEqual({p["reference"] for p in result["parts"]}, {"R1", "R2"})
                        r1 = next(p for p in result["parts"] if p["reference"] == "R1")
                        self.assertEqual(r1["mpn"], "ALT-" + variant)
                        self.assertEqual(r1["dnp"], variant == "B")
                        for path, key, column in [(bom, "in_bom", "Refs"), (pos, "in_position_file", "Ref")]:
                            with path.open(newline="", encoding="utf-8-sig") as stream:
                                refs = {row[column] for row in csv.DictReader(stream)}
                            self.assertEqual(refs, {p["reference"] for p in result["parts"] if p[key]})
                        self.assertEqual(board.read_bytes(), original)


if __name__ == "__main__":
    unittest.main()
