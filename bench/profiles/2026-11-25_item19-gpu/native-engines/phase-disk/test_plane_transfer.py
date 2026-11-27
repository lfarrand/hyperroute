# SPDX-License-Identifier: AGPL-3.0-or-later
import json
from pathlib import Path
import unittest
from zipfile import ZipFile

from plane_packet_evidence import budgets, check_run, verify_packet


ROOT = Path(__file__).resolve().parent


class PlaneTransfer(unittest.TestCase):
    def test_reconstruct_all_packets_with_same_window_residency(self):
        with ZipFile(ROOT/"m4-plane-transfer.zip") as z:
            saved = json.loads(z.read("summary.json"))
            rows = check_run(z.read, z.read("live/checks/video-0-metal.log").decode())
            for row, expected in zip(rows, saved["samples"], strict=True):
                self.assertEqual(row, {k:expected[k] for k in row})
            self.assertEqual(budgets(rows), saved["transfer_budget"])

    def test_reference_requires_correct_previous_layout(self):
        with ZipFile(ROOT/"m4-plane-transfer.zip") as z, ZipFile(ROOT/"m4-patch-occupancy-halo.zip") as orig:
            samples = json.loads(z.read("summary.json"))["samples"]
            sample = next(s for s in samples if s["reused_fields"])
            stem = f"{sample['ordinal']}-{sample['part']}.bin"
            with self.assertRaisesRegex(ValueError, "prior tile"):
                verify_packet(z.read("packet-"+stem), orig.read("tiles-"+stem))
