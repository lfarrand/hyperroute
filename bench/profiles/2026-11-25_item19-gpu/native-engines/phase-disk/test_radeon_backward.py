# SPDX-License-Identifier: AGPL-3.0-or-later
from hashlib import sha256
import io
import json
from pathlib import Path
import tarfile
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from clock_modes import window_modes
from corner_batch_bound import as_csv
from handoff_budget import source_windows
from mode_coverage import checked_windows
from radeon_backward_evidence import ROOT, study
from radeon_backward_study import prepare
from test_backward_global import logical_report, session_hash


class RadeonBackwardTests(unittest.TestCase):
    def test_backwards_and_ranked_frontier(self):
        with ZipFile(ROOT/"studypc-ranked-backward.zip") as a:
            log = a.read("checks/video-0-hip.log").decode()
            rows = study(a.read, log)
            self.assertEqual(as_csv(rows), (ROOT/"studypc-ranked-backward-runs.csv").read_text())
            self.assertEqual(as_csv(rows), a.read("prefixes.csv").decode())
            self.assertEqual(sum(r["settled"] for r in rows), 512)
            self.assertEqual(sum(r["mutations"] for r in rows), 4637)
            def corrupt(name):
                data = a.read(name)
                return data[:-1]+bytes([data[-1]^1]) if name == "answer-679-part-2.bin" else data
            with self.assertRaisesRegex(ValueError, "mutation stream"):
                study(corrupt, log)

    def test_pins_complete_route_and_fresh_import(self):
        with (ZipFile(ROOT/"studypc-ranked-backward.zip") as a, ZipFile(ROOT/"m4-backward-prefetch.zip") as m,
              TemporaryDirectory() as tmp):
            pins = json.loads(a.read("archive-sha256.json"))
            self.assertCountEqual(a.namelist(), [*pins,"archive-sha256.json"])
            for n,h in pins.items():
                self.assertEqual(sha256(a.read(n)).hexdigest(), h, n)
            tree = Path(tmp)
            (tree/"src").mkdir()
            inputs = ("backward_patch.mm","backward_patch.hpp","heuristic.hpp","resident_regions.hpp","packed_region_rows.hpp")
            for n in ["CMakeLists.txt", *("src/"+s for s in inputs)]:
                (tree/n).write_bytes(m.read("audit/source/"+n))
            prepare(tree)
            with tarfile.open(fileobj=io.BytesIO(a.read("stage.tar.gz")),mode="r:gz") as t:
                for f in tree.rglob("*"):
                    if f.is_file():
                        self.assertEqual(f.read_bytes(),t.extractfile("source/"+f.relative_to(tree).as_posix()).read())
            self.assertEqual(a.read("corners.sha256").decode().strip().lower(),m.read("corners.sha256").decode().split()[0])
            log = a.read("checks/video-0-hip.log").decode().splitlines()
            self.assertEqual(list(checked_windows(log,source_windows()[0])),window_modes())
            for n in ("imports/video.json","imports/checked.json"):
                self.assertEqual(json.loads(a.read(n)),json.loads(m.read("audit/"+n)))
            ses=tree/"video.ses"
            ses.write_bytes(a.read("checks/video-0-hip.ses"))
            self.assertEqual(session_hash(ses),json.loads(a.read("imports/video.json"))["session"])
            rep=json.loads(a.read("checks/video-0-hip.json"))
            other=json.loads(m.read("audit/checks/video-0-metal.json"))
            # Large pages are available on StudyPC and unsupported on macOS.
            self.assertEqual(rep["large_pages"]["status"],"ok")
            self.assertEqual(logical_report(rep),logical_report(other))
            n=sum(ph["seconds"] for ph in rep["phases"] if ph["phase"].startswith("negotiate "))
            s,=[ph["seconds"] for ph in rep["phases"] if ph["phase"]=="second chance"]
            self.assertEqual(json.loads(a.read("route.json")), dict(negotiation_s=n,second_chance_s=s,
                             combined_s=n+s,router_s=rep["seconds"],whole_s=json.loads(a.read("process.json"))["wall_ns"]/1e9))
