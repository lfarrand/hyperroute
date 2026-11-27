# SPDX-License-Identifier: AGPL-3.0-or-later
import csv
import hashlib
import json
from pathlib import Path
import struct
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from backward_mutation_evidence import ROOT, reconstruct, study
from backward_mutation_study import prepare
from clock_modes import window_modes
from corner_batch_bound import as_csv
from handoff_budget import source_windows
from mode_coverage import checked_windows
from test_backward_global import logical_report, session_hash


class BackwardMutationTests(unittest.TestCase):
    def test_every_output_and_ordered_write(self):
        with ZipFile(ROOT/"m4-backward-mutations.zip") as a:
            rows=study(a.read,a.read("audit/checks/video-0-metal.log").decode())
            self.assertEqual(as_csv(rows),a.read("prefixes.csv").decode())
            self.assertEqual(as_csv(rows),(ROOT/"backward-mutation-runs.csv").read_text())

    def test_pinned_source_and_route(self):
        with (ZipFile(ROOT/"m4-backward-mutations.zip") as a, ZipFile(ROOT/"m4-backward-global-queue.zip") as old,
              TemporaryDirectory() as tmp):
            tree=Path(tmp)
            (tree/"src").mkdir()
            mm=tree/"src/backward_patch.mm"
            mm.write_bytes(old.read("audit/source/src/backward_patch.mm"))
            prepare(tree)
            self.assertEqual(mm.read_bytes(),a.read("audit/source/src/backward_patch.mm"))
            pins=json.loads(a.read("archive-sha256.json"))
            self.assertCountEqual(a.namelist(),[*pins,"archive-sha256.json"])
            for name,pin in pins.items():
                self.assertEqual(hashlib.sha256(a.read(name)).hexdigest(),pin,name)
            log=a.read("audit/checks/video-0-metal.log").decode().splitlines()
            self.assertIn("hr_backward_device Apple M4 Pro",log)
            self.assertEqual(list(checked_windows(log,source_windows()[0])),window_modes())
            self.assertEqual(a.read("corners.sha256"),old.read("corners.sha256"))
            for name in ("audit/imports/video.json","audit/imports/checked.json"):
                self.assertEqual(json.loads(a.read(name)),json.loads(old.read(name)))
            name="audit/checks/video-0-metal.json"
            report=json.loads(a.read(name))
            self.assertEqual(logical_report(report),logical_report(json.loads(old.read(name))))
            f=tree/"video.ses"; f.write_bytes(a.read("audit/checks/video-0-metal.ses"))
            self.assertEqual(session_hash(f),json.loads(a.read("audit/imports/video.json"))["session"])
            n=sum(p["seconds"] for p in report["phases"] if p["phase"].startswith("negotiate "))
            s,=[p["seconds"] for p in report["phases"] if p["phase"]=="second chance"]
            self.assertEqual(json.loads(a.read("route.json")),dict(negotiation_s=n,second_chance_s=s,combined_s=n+s,
                             router_s=report["seconds"],whole_s=json.loads(a.read("process.json"))["wall_ns"]/1e9))

    def test_corrupt_mutation_index(self):
        with ZipFile(ROOT/"m4-backward-mutations.zip") as a, ZipFile(ROOT/"m4-backward-global-queue.zip") as old:
            ref=next(csv.DictReader(old.read("prefixes.csv").decode().splitlines()))
            stem=f"{ref['build']}-part-{ref['dispatch']}.bin"
            data=bytearray(a.read("changes-"+stem))
            # Change the first settled vertex address, leaving the claimed native checksums intact.
            struct.pack_into("<I",data,84+12*int(ref["pops"]),0xfffffffc)
            with self.assertRaisesRegex(ValueError,"vertex index"):
                reconstruct(old.read("global-"+stem),data,ref,[])
