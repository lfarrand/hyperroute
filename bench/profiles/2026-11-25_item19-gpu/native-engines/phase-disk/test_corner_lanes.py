# SPDX-License-Identifier: AGPL-3.0-or-later
import hashlib
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from corner_lane_evidence import ROOT, budgets, census, verify
from corner_lane_study import prepare
from clock_modes import window_modes
from handoff_budget import source_windows
from mode_coverage import checked_windows


class LiveCornerLanes(unittest.TestCase):
    def test_archive_and_scalar_replay(self):
        with ZipFile(ROOT / "m4-corner-lanes.zip") as archive:
            pins = json.loads(archive.read("archive-sha256.json"))
            self.assertCountEqual(archive.namelist(), [*pins, "archive-sha256.json"])
            for filename, digest in pins.items():
                self.assertEqual(hashlib.sha256(archive.read(filename)).hexdigest(), digest, filename)
            saved = json.loads(archive.read("summary.json"))
            checked = verify(archive.read)
            self.assertEqual(checked["rows"], saved["rows"])
            self.assertEqual(checked["phase_histograms"], saved["phase_histograms"])
            self.assertEqual(budgets(checked), saved["clock_budgets"])
            log = archive.read("audit/checks/video-0-metal.log").decode().splitlines()
            self.assertEqual(list(checked_windows(log,source_windows()[0])), window_modes())
            report = json.loads(archive.read("audit/checks/video-0-metal.json"))
            phases = report["phases"]
            negotiation = sum(p["seconds"] for p in phases if p["phase"].startswith("negotiate "))
            chance, = [p["seconds"] for p in phases if p["phase"]=="second chance"]
            whole = json.loads(archive.read("process.json"))["wall_ns"]/1e9
            self.assertEqual(saved["route"], dict(negotiation_s=negotiation, second_chance_s=chance,
                             combined_s=negotiation+chance, router_s=report["seconds"], whole_s=whole))
            prior = json.loads((ROOT / "m4-live-planar-relax-kicad.json").read_bytes())
            self.assertEqual(json.loads(archive.read("audit/imports/checked.json")), prior)

    def test_reproduce_private_source(self):
        with (TemporaryDirectory() as tmp, ZipFile(ROOT / "m4-corner-lanes.zip") as wave,
              ZipFile(ROOT / "m4-activation-stages.zip") as base, ZipFile(ROOT / "m4-window-modes.zip") as window):
            tree = Path(tmp)
            (tree/"src").mkdir()
            for name in ("CMakeLists.txt", "src/heuristic.hpp","src/router_search.cpp"):
                source = window if name.endswith("router_search.cpp") else base
                (tree/name).write_bytes(source.read("audit/source/"+name))
            prepare(tree)
            for f in tree.rglob("*"):
                if f.is_file():
                    self.assertEqual(f.read_bytes(),wave.read("audit/source/"+str(f.relative_to(tree))))

    def test_missing_or_distorted_cache_census(self):
        info = [{"settled":3}]
        phases = [{"phase":"second chance"}]
        line = "hr_corner_misses 1 3 " + " ".join(map(str,[1,2]+[0]*19))
        self.assertEqual(census(line, info, phases)[1]["second chance"][:2], [1,2])
        for bad in ("", line.replace("1 3","1 4",1), line.replace("1 2 ","2 2 ",1)):
            with self.assertRaises(ValueError):
                census(bad,info,phases)
