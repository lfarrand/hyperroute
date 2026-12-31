# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the chain sidecar against a copy that KiCad saved."""

import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


class ChainCopy(unittest.TestCase):
    def test_editor_copy(self):
        cli = shutil.which("kicad-cli")
        tests = os.environ.get("KR_CHAIN_TESTS")
        if not tests or not cli or subprocess.check_output([cli, "version"], text=True).strip() != "10.0.9":
            message = "Run this check through CTest with KiCad 10.0.9."
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail(message)
            self.skipTest(message)
        source = Path(__file__).resolve().parents[1] / "fixtures" / "net-chains" / "routed.kicad_pcb"
        with tempfile.TemporaryDirectory() as folder:
            copy = Path(folder) / source.name
            report = Path(folder) / "drc.json"
            shutil.copyfile(source, copy)
            subprocess.run([cli, "pcb", "upgrade", "--force", copy], check=True)
            subprocess.run([cli, "pcb", "drc", "--format", "json", "-o", report, copy], check=True)
            drc = json.loads(report.read_text(encoding="utf-8"))
            self.assertEqual(drc["unconnected_items"], [])
            self.assertEqual([v for v in drc["violations"] if v["severity"] == "error"], [])
            subprocess.run([tests, "[native_chains]"], check=True,
                           env={**os.environ, "KR_CHAIN_BOARD_COPY": str(copy)})


if __name__ == "__main__":
    unittest.main()
