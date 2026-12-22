# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Compare real KiCad position exports with the board under each declared profile."""
import csv
from itertools import product
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


class PositionExports(unittest.TestCase):
    def setUp(self):
        self.router = os.environ.get("KR_ROUTER")
        if (not self.router or not shutil.which("kicad-cli") or
                subprocess.check_output(["kicad-cli", "version"], text=True).strip() != "10.0.9"):
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("Set KR_ROUTER and use KiCad 10.0.9")
            self.skipTest("This check requires KR_ROUTER and KiCad 10.0.9")

    def export(self, board, units, drill, negate, side="all", smd=False, exclude_th=False,
               board_exit=0):
        pos = board.with_suffix(".pos")
        flags = ["--format", "csv", "--units", units, "--side", "both" if side == "all" else side]
        if drill:
            flags.append("--use-drill-file-origin")
        if negate:
            flags.append("--bottom-negate-x")
        if smd:
            flags.append("--smd-only")
        if exclude_th:
            flags.append("--exclude-fp-th")
        subprocess.run(["kicad-cli", "pcb", "export", "pos", *flags, "-o", pos, board], check=True)
        profile = ",".join([units, side, "drill" if drill else "board", "negate" if negate else "normal",
                            "smd" if smd else "all", "exclude" if exclude_th else "include", "include"])
        audit = board.with_suffix(".json")
        original = board.read_bytes(), pos.read_bytes()
        run = subprocess.run([self.router, "--pcb-in", board, "--position-csv", pos,
                              "--position-profile", profile, "--audit-json", audit])
        self.assertEqual(run.returncode, board_exit)
        self.assertEqual(original, (board.read_bytes(), pos.read_bytes()))
        report = json.loads(audit.read_text(encoding="utf-8"))
        self.assertEqual(report["verdict"]["exit_code"], board_exit)
        if board_exit == 3:
            self.assertEqual(report["verdict"]["verdict"], "drc-failed")
        result = report["pick_and_place"]
        self.assertEqual(result["findings"], [])
        self.assertEqual(result["status"], "verified")
        with pos.open(newline="", encoding="utf-8-sig") as stream:
            rows = {row["Ref"]: row for row in csv.DictReader(stream)}
        self.assertEqual(result["matched"], len(rows))
        return rows

    def test_two_sides_and_offset_pad(self):
        with tempfile.TemporaryDirectory() as work:
            board = Path(work) / "position.kicad_pcb"
            shutil.copyfile(Path(__file__).resolve().parents[1] / "fixtures" / board.name, board)
            board.with_suffix(".kicad_pro").write_text("{}")
            for units, drill, negate in product(("mm", "in"), (False, True), (False, True)):
                with self.subTest(units=units, drill=drill, negate=negate):
                    self.assertEqual(set(self.export(board, units, drill, negate)), {"R1", "J2"})
            for flags in [{"side": "front"}, {"smd": True}, {"exclude_th": True}]:
                self.assertEqual(set(self.export(board, "mm", False, False, **flags)), {"R1"})
            self.assertEqual(set(self.export(board, "mm", True, True, side="back")), {"J2"})

    def test_stickhub_bottom_signs(self):
        source = Path("/usr/share/kicad/demos/stickhub/StickHub.kicad_pcb")
        if not source.exists():
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("Install the KiCad 10.0.9 demos")
            self.skipTest("This check requires the StickHub demo")
        with tempfile.TemporaryDirectory() as work:
            board = Path(work) / source.name
            for suffix in (".kicad_pcb", ".kicad_pro"):
                shutil.copyfile(source.with_suffix(suffix), board.with_suffix(suffix))
            # The independent whole-board audit reports DRC errors on this demo.
            normal = self.export(board, "mm", False, False, board_exit=3)
            negated = self.export(board, "mm", False, True, board_exit=3)
            self.assertEqual(len(normal), 86)
            self.assertEqual(normal.keys(), negated.keys())
            self.assertEqual(sum(normal[r] != negated[r] for r in normal), 51)
            self.assertEqual(normal["C1"]["PosX"], "156.022970")
            for ref, row in normal.items():
                expected = dict(row)
                if row["Side"] == "bottom":
                    expected["PosX"] = "-" + row["PosX"]
                self.assertEqual(expected, negated[ref])

            # The wrong profile must identify exactly the reflected references.
            audit = board.with_suffix(".json")
            run = subprocess.run([self.router, "--pcb-in", board, "--position-csv", board.with_suffix(".pos"),
                                  "--position-profile", "mm,all,board,normal,all,include,include",
                                  "--audit-json", audit])
            self.assertEqual(run.returncode, 3)
            result = json.loads(audit.read_text(encoding="utf-8"))["pick_and_place"]
            self.assertEqual(result["status"], "violated")
            self.assertEqual(len(result["findings"]), 51)
            self.assertEqual({(f["reference"], f["code"]) for f in result["findings"]},
                             {(ref, "position.x") for ref, row in normal.items() if row["Side"] == "bottom"})


if __name__ == "__main__":
    unittest.main()
