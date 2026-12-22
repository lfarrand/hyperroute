#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check operating power before and after a KiCad save. No routing or network access."""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


class OperatingPowerIO(unittest.TestCase):
    def test_save_reload(self):
        try:
            import pcbnew
        except ModuleNotFoundError as exc:
            if exc.name != "pcbnew" or os.environ.get("KR_REQUIRE_LIVE") == "1":
                raise
            self.skipTest("Use KiCad Python to run the board I/O test.")

        def snapshot(board):
            parts = list(board.GetFootprints())
            self.assertEqual(len(parts), 7)
            fields = {fp.GetReference(): (fp.GetFieldsText(), fp.IsDNP()) for fp in parts}
            self.assertEqual(set(fields), {f"R{i}" for i in range(1, 8)})
            self.assertEqual({ref for ref, (_, dnp) in fields.items() if dnp}, {"R5"})
            self.assertEqual({data["MPN"] for data, _ in fields.values()}, {"TEST-R-100"})
            return fields

        fixture = Path(__file__).resolve().parents[1] / "fixtures" / "operating-power.kicad_pcb"
        with tempfile.TemporaryDirectory() as tmp:
            original = Path(tmp) / "original.kicad_pcb"
            saved = Path(tmp) / "saved.kicad_pcb"
            shutil.copyfile(fixture, original)
            board = pcbnew.LoadBoard(str(original))
            before = snapshot(board)
            self.assertTrue(pcbnew.SaveBoard(str(saved), board))
            self.assertEqual(snapshot(pcbnew.LoadBoard(str(saved))), before)
            for path in (original, saved):
                with self.subTest(board=path.name):
                    subprocess.run([os.environ["KR_TESTS"], "[operating_power_io]"], check=True,
                                   env={**os.environ, "KR_POWER_BOARD": str(path)})


if __name__ == "__main__":
    unittest.main()
