# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the connector and its two tracks after KiCad saves the board."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


class AutoPartMove(unittest.TestCase):
    def test_import(self):
        tests = os.environ.get("KR_TESTS")
        try:
            import pcbnew
            if not tests or not Path(tests).is_file() or not shutil.which("kicad-cli"):
                raise RuntimeError("Set KR_TESTS and install kicad-cli.")
        except (ImportError, RuntimeError) as error:
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                raise
            self.skipTest(str(error))

        with tempfile.TemporaryDirectory() as folder:
            native = Path(folder) / "accepted.kicad_pcb"
            saved = Path(folder) / "imported.kicad_pcb"
            case = [tests, "Move the connector to the first clear position"]
            subprocess.run(case, env=dict(os.environ, KR_AUTO_MOVE_EXPORT=folder), check=True)
            board = pcbnew.LoadBoard(str(native))
            self.assertTrue(pcbnew.SaveBoard(str(saved), board))
            subprocess.run(case, env=dict(os.environ, KR_AUTO_MOVE_IMPORT=str(saved)), check=True)
            for path in (native, saved):
                report = path.with_suffix(".json")
                subprocess.run(["kicad-cli", "pcb", "drc", "--all-track-errors", "--format", "json",
                                "-o", str(report), str(path)], check=True)
                drc = json.loads(report.read_text(encoding="utf-8"))
                self.assertEqual(drc["unconnected_items"], [])
                self.assertEqual([v for v in drc["violations"] if v["severity"] == "error"], [])


if __name__ == "__main__":
    unittest.main()
