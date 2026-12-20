# SPDX-License-Identifier: AGPL-3.0-or-later
import hashlib
import json
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from backward_global_evidence import ROOT, study
from backward_global_study import prepare
from clock_modes import window_modes
from corner_batch_bound import as_csv
from handoff_budget import source_windows
from mode_coverage import checked_windows

sys.path.insert(0,str(ROOT.parent/"via-owners"))
from all_boards import logical_report
from compare import session_hash


class GlobalBackwardTests(unittest.TestCase):
    def test_reconstruct_raw_queues(self):
        with ZipFile(ROOT/"m4-backward-global-queue.zip") as archive:
            rows,queues=study(archive.read,archive.read("audit/checks/video-0-metal.log").decode())
            self.assertEqual(as_csv(rows),archive.read("prefixes.csv").decode())
            self.assertEqual(as_csv(rows),(ROOT/"backward-global-runs.csv").read_text())
            self.assertEqual(queues,json.loads(archive.read("queues.json")))
            for queue in queues:
                parts=[r for r in rows if r["build"]==queue["build"]]
                self.assertEqual(queue["final_keys"],queue["initial_keys"]+sum(
                    r["pushes"]-r["stale_pops"]-r["pops"] for r in parts))
                self.assertEqual(sum(r["pops"] for r in parts),256)
                self.assertLess(queue["retained_refills"],len(parts))

    def test_pinned_source_and_complete_route(self):
        with (ZipFile(ROOT/"m4-backward-global-queue.zip") as archive,ZipFile(ROOT/"m4-backward-patch.zip") as base,
              TemporaryDirectory() as tmp):
            tree=Path(tmp)
            (tree/"src").mkdir()
            for name in ("router_search.cpp","heuristic.hpp","backward_patch.hpp","backward_patch.mm"):
                (tree/"src"/name).write_bytes(base.read("audit/source/src/"+name))
            prepare(tree)
            for f in (tree/"src").iterdir():
                self.assertEqual(f.read_bytes(),archive.read("audit/source/src/"+f.name))
            pins=json.loads(archive.read("archive-sha256.json"))
            self.assertCountEqual(archive.namelist(),[*pins,"archive-sha256.json"])
            for name,pin in pins.items():
                self.assertEqual(hashlib.sha256(archive.read(name)).hexdigest(),pin)
            log=archive.read("audit/checks/video-0-metal.log").decode().splitlines()
            self.assertIn("hr_backward_device Apple M4 Pro",log)
            self.assertEqual(list(checked_windows(log,source_windows()[0])),window_modes())
            self.assertEqual(archive.read("corners.sha256"),base.read("corners.sha256"))
            for name in ("audit/imports/video.json","audit/imports/checked.json"):
                self.assertEqual(json.loads(archive.read(name)),json.loads(base.read(name)))
            name="audit/checks/video-0-metal.json"
            report=json.loads(archive.read(name))
            self.assertEqual(logical_report(report),logical_report(json.loads(base.read(name))))
            f=tree/"video.ses"; f.write_bytes(archive.read("audit/checks/video-0-metal.ses"))
            self.assertEqual(session_hash(f),json.loads(archive.read("audit/imports/video.json"))["session"])
            n=sum(p["seconds"] for p in report["phases"] if p["phase"].startswith("negotiate "))
            s,=[p["seconds"] for p in report["phases"] if p["phase"]=="second chance"]
            self.assertEqual(json.loads(archive.read("route.json")),dict(negotiation_s=n,second_chance_s=s,combined_s=n+s,
                             router_s=report["seconds"],whole_s=json.loads(archive.read("process.json"))["wall_ns"]/1e9))
