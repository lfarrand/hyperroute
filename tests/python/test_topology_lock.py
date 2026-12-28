# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 500. Compare the span after a real KiCad import and save."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


class TopologyLock(unittest.TestCase):
    def test_native_import(self):
        tests = os.environ.get("KR_TESTS")
        try:
            import pcbnew
            if not tests or not Path(tests).is_file() or not shutil.which("kicad-cli"):
                raise RuntimeError("Set KR_TESTS and install kicad-cli.")
        except (ImportError, RuntimeError) as exc:
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                raise
            self.skipTest(str(exc))

        with tempfile.TemporaryDirectory() as folder:
            native = Path(folder) / "selected.kicad_pcb"
            saved = Path(folder) / "imported.kicad_pcb"
            report = Path(folder) / "drc.json"
            case = [tests, "Topology lock increases clearance beside a fixed via"]
            subprocess.run(case, env=dict(os.environ, KR_TOPOLOGY_EXPORT=folder), check=True)
            board = pcbnew.LoadBoard(str(native))
            self.assertTrue(pcbnew.SaveBoard(str(saved), board))
            subprocess.run(case, env=dict(os.environ, KR_TOPOLOGY_IMPORT=str(saved)), check=True)

            def check_drc(path):
                subprocess.run(["kicad-cli", "pcb", "drc", "--all-track-errors", "--format", "json",
                                "-o", str(report), str(path)], check=True)
                drc = json.loads(report.read_text(encoding="utf-8"))
                self.assertEqual(drc["unconnected_items"], [])
                self.assertEqual([v for v in drc["violations"] if v["severity"] == "error"], [])
                return sorted((v["type"], v["description"], item["description"])
                              for v in drc["violations"] for item in v["items"])

            self.assertEqual(check_drc(saved), check_drc(Path(folder) / "original.kicad_pcb"))


if __name__ == "__main__":
    unittest.main()
