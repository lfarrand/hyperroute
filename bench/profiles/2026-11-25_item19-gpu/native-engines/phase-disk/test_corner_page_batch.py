# SPDX-License-Identifier: AGPL-3.0-or-later
import hashlib
import json
from pathlib import Path
import struct
import sys
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from clock_modes import window_modes
from corner_batch_bound import ROOT, as_csv
from corner_page_batch import prepare
from corner_page_batch_evidence import check_packets, full_builds, replay
from handoff_budget import source_windows
from mode_coverage import checked_windows


sys.path.insert(0,str(ROOT.parent/"via-owners"))
from all_boards import logical_report
from compare import session_hash


class BatchedPages(unittest.TestCase):
    def test_complete_builds(self):
        for name, rows in zip(("builds", "clocks"), full_builds(), strict=True):
            self.assertEqual(as_csv(rows), (ROOT/f"corner-page-batch-{name}.csv").read_text())

    def test_eviction_and_joint_faults(self):
        prices = [(1,0,0,0,0,0), (1,1,0,0,0,0), (2,0,0,2,0,0),
                  (2,0,1,0,0,0), (3,0,0,3,0,0), (4,1,1,2,0,0)]
        got = replay(prices, slots=1)
        self.assertEqual((got["page_commands"],got["track_served_from_cache"],got["fresh_via_corners"],
                          got["track_fault_corners"],got["host_service_corners"]), (3,1,2,3,4))

    def test_new_route_and_unused_answers(self):
        with (ZipFile(ROOT/"m4-corner-page-batch.zip") as batch,
              ZipFile(ROOT/"m4-corner-resident-pages.zip") as previous,
              TemporaryDirectory() as tmp):
            pins = json.loads(batch.read("archive-sha256.json"))
            self.assertCountEqual(batch.namelist(), [*pins, "archive-sha256.json"])
            for name, digest in pins.items():
                self.assertEqual(hashlib.sha256(batch.read(name)).hexdigest(), digest, name)
            tree = Path(tmp)
            (tree/"src").mkdir()
            for ext in ("mm","hpp"):
                name = "src/corner_resident_page."+ext
                (tree/name).write_bytes(previous.read("audit/source/"+name))
            prepare(tree)
            for changed in (tree/"src").iterdir():
                self.assertEqual(changed.read_bytes(),batch.read("audit/source/src/"+changed.name))

            log = batch.read("audit/checks/video-0-metal.log").decode()
            self.assertEqual(list(checked_windows(log.splitlines(),source_windows()[0])),window_modes())
            raw = batch.read("resident-pages.bin")
            original = previous.read("resident-pages.bin")
            summary = json.loads(batch.read("summary.json"))
            self.assertEqual(check_packets(raw,original,log)["builds"], summary["builds"])
            # Break a returned square other than the one consumed by the first request.
            damaged = bytearray(raw)
            header = struct.unpack_from("<16I",raw)
            other = (4*header[12]+header[11]+1)%16
            damaged[64+4*header[10]+3072+4*other] ^= 1
            with self.assertRaisesRegex(ValueError,"returned page differs"):
                check_packets(damaged,original,log)
            self.assertEqual(json.loads(batch.read("audit/imports/checked.json")),
                             json.loads(previous.read("audit/imports/checked.json")))
            report = json.loads(batch.read("audit/checks/video-0-metal.json"))
            control = json.loads(previous.read("audit/checks/video-0-metal.json"))
            self.assertEqual(logical_report(report),logical_report(control))
            session = tree/"candidate.ses"
            session.write_bytes(batch.read("audit/checks/video-0-metal.ses"))
            self.assertEqual(session_hash(session),json.loads(batch.read("audit/imports/video.json"))["session"])
            n = sum(p["seconds"] for p in report["phases"] if p["phase"].startswith("negotiate "))
            s, = [p["seconds"] for p in report["phases"] if p["phase"]=="second chance"]
            self.assertEqual(summary["route"], dict(negotiation_s=n,second_chance_s=s,combined_s=n+s,
                router_s=report["seconds"],whole_s=json.loads(batch.read("process.json"))["wall_ns"]/1e9))
