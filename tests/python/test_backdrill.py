#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Exercise the offline drill command and check the actual rings in KiCad."""
import importlib.util
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

BOARD = Path(__file__).resolve().parents[1] / "fixtures" / "backdrill.kicad_pcb"
COMMAND = os.environ.get("KR_BACKDRILL")
PROCESS = ["150", "200", "20", "20", "50"]


@unittest.skipUnless(COMMAND, "Set KR_BACKDRILL to the native command")
class Backdrill(unittest.TestCase):
    def test_returned_files(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "drills"
            subprocess.run([COMMAND, "--plan", BOARD, path, *PROCESS], check=True)
            verify = [COMMAND, "--verify", BOARD, path, *PROCESS]
            subprocess.run(verify, check=True)
            top, = path.glob("*-top-*.drl")
            bottom, = path.glob("*-bottom-*.drl")
            top.write_bytes(bottom.read_bytes())
            bad = subprocess.run(verify, capture_output=True, text=True)
            self.assertNotEqual(bad.returncode, 0)
            self.assertIn("backdrill.must_not_cut_risk", bad.stderr)
            bottom.unlink()
            self.assertNotEqual(subprocess.run(verify, capture_output=True).returncode, 0)
            invalid = Path(tmp) / "unsafe"
            bad = subprocess.run([COMMAND, "--plan", BOARD, invalid, "150", "200", "20", "45", "50"],
                                 capture_output=True, text=True)
            self.assertNotEqual(bad.returncode, 0)
            self.assertIn("no safe depth", bad.stderr)
            self.assertFalse(invalid.exists())

    def test_live_rings(self):
        cli = shutil.which("kicad-cli")
        if not cli or not importlib.util.find_spec("pcbnew"):
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("KiCad and its Python module are required")
            self.skipTest("Requires kicad-cli and pcbnew")
        import pcbnew
        self.assertEqual(subprocess.check_output([cli, "version"], text=True).strip(), "10.0.9")
        self.assertEqual(pcbnew.GetBuildVersion().split("-")[0], "10.0.9")
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "result.kicad_pcb"
            source = Path(tmp) / BOARD.name
            shutil.copyfile(BOARD, source)
            subprocess.run([COMMAND, "--suppress-unused-pads", source, out], check=True)
            for board in (source, out):
                subprocess.run([cli, "pcb", "drc", "--refill-zones", "--exit-code-violations",
                                "-o", Path(tmp) / "check.rpt", board], check=True)
            for refill in (False, True):
                if refill:
                    subprocess.run([cli, "pcb", "drc", "--refill-zones", "--save-board", "--exit-code-violations",
                                    "-o", Path(tmp) / "saved.rpt", out], check=True)
                pcb = pcbnew.LoadBoard(str(out))
                pcb.BuildConnectivity()
                items = list(pcb.GetPads()) + [v for v in pcb.GetTracks() if isinstance(v, pcbnew.PCB_VIA)]
                self.assertEqual(len(items), 6)
                for item in items:
                    active = {"A": 4, "B": 10, "GND": 8}[item.GetNetname()]
                    self.assertEqual([i for i in (0, 4, 6, 8, 10, 2) if item.FlashLayer(i)], [0, active, 2])


if __name__ == "__main__":
    unittest.main()
