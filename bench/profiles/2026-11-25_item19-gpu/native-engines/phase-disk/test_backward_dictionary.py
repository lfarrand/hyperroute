# SPDX-License-Identifier: AGPL-3.0-or-later
from hashlib import sha256
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from backward_dictionary_evidence import study
from backward_dictionary_study import prepare, ROOT
from clock_modes import window_modes
from corner_batch_bound import as_csv
from handoff_budget import source_windows
from mode_coverage import checked_windows
from test_backward_global import logical_report, session_hash


class LiveDictionaryTests(unittest.TestCase):
    def test_gpu_transfers_and_outputs(self):
        with ZipFile(ROOT / "m4-backward-dictionary.zip") as a:
            rows = study(a.read, a.read("audit/checks/video-0-metal.log").decode())
            moves = [(r["window"], r["dispatch"], r["device_relocation_bytes"])
                     for r in rows if r["device_relocation_bytes"]]
            self.assertEqual(moves, [(20818, 98, 65536 * 16)])
            self.assertEqual(as_csv(rows), a.read("prefixes.csv").decode())
            self.assertEqual(as_csv(rows), (ROOT / "backward-dictionary-runs.csv").read_text())

    def test_full_route_and_pins(self):
        with (ZipFile(ROOT / "m4-backward-dictionary.zip") as a,
              ZipFile(ROOT / "m4-backward-mutations.zip") as old, TemporaryDirectory() as tmp):
            pins = json.loads(a.read("archive-sha256.json"))
            self.assertCountEqual(a.namelist(), [*pins, "archive-sha256.json"])
            for name, pin in pins.items():
                self.assertEqual(sha256(a.read(name)).hexdigest(), pin, name)
            tree = Path(tmp)
            (tree / "src").mkdir()
            mm = tree / "src/backward_patch.mm"
            name = "audit/source/src/backward_patch.mm"
            mm.write_bytes(old.read(name))
            prepare(tree)
            self.assertEqual(mm.read_bytes(), a.read(name))
            self.assertEqual((tree / "src/backward_dictionary.hpp").read_bytes(),
                             a.read("audit/source/src/backward_dictionary.hpp"))
            name = "audit/checks/video-0-metal.json"
            report = json.loads(a.read(name))
            self.assertEqual(logical_report(report), logical_report(json.loads(old.read(name))))
            log = a.read("audit/checks/video-0-metal.log").decode().splitlines()
            self.assertEqual(log.count("hr_backward_device Apple M4 Pro"), 1)
            self.assertEqual(list(checked_windows(log, source_windows()[0])), window_modes())
            self.assertEqual(a.read("corners.sha256"), old.read("corners.sha256"))
            for name in ("audit/imports/video.json", "audit/imports/checked.json"):
                self.assertEqual(json.loads(a.read(name)), json.loads(old.read(name)))
            session = tree / "video.ses"
            session.write_bytes(a.read("audit/checks/video-0-metal.ses"))
            self.assertEqual(session_hash(session), json.loads(a.read("audit/imports/video.json"))["session"])
            negotiation = sum(p["seconds"] for p in report["phases"] if p["phase"].startswith("negotiate "))
            second, = [p["seconds"] for p in report["phases"] if p["phase"] == "second chance"]
            expected = dict(negotiation_s=negotiation, second_chance_s=second,
                            combined_s=negotiation + second, router_s=report["seconds"],
                            whole_s=json.loads(a.read("process.json"))["wall_ns"] / 1e9)
            self.assertEqual(json.loads(a.read("route.json")), expected)
