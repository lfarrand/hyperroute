# SPDX-License-Identifier: AGPL-3.0-or-later
import hashlib
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from clock_modes import window_modes
from corner_batch_bound import ROOT, as_csv
from corner_page_evidence import square_bits, verify
from corner_resident_study import prepare
from corner_tile_study import budgets, study
from handoff_budget import source_windows
from mode_coverage import checked_windows


class ResidentPages(unittest.TestCase):
    def test_modes_replacement_and_traffic(self):
        rows=study()
        self.assertEqual(as_csv(rows), (ROOT/"corner-tile-cache.csv").read_text())
        self.assertEqual(as_csv(budgets(rows)), (ROOT/"corner-tile-clocks.csv").read_text())

    def test_source_and_live_packets(self):
        with (ZipFile(ROOT/"m4-corner-resident-pages.zip") as a, ZipFile(ROOT/"m4-window-modes.zip") as modes,
              ZipFile(ROOT/"m4-activation-stages.zip") as base, TemporaryDirectory() as tmp):
            path=Path(tmp)
            (path/"src").mkdir()
            for name in ("CMakeLists.txt","src/heuristic.hpp","src/router_search.cpp"):
                original=modes if name.endswith("router_search.cpp") else base
                (path/name).write_bytes(original.read("audit/source/"+name))
            prepare(path)
            for f in path.rglob("*"):
                if f.is_file():
                    self.assertEqual(f.read_bytes(),a.read("audit/source/"+str(f.relative_to(path))))
            hashes=json.loads(a.read("archive-sha256.json"))
            self.assertCountEqual(a.namelist(),[*hashes,"archive-sha256.json"])
            for name,digest in hashes.items():
                self.assertEqual(hashlib.sha256(a.read(name)).hexdigest(),digest,name)
            summary=json.loads(a.read("summary.json"))
            raw=a.read("resident-pages.bin")
            log=a.read("audit/checks/video-0-metal.log").decode()
            self.assertEqual(verify(raw,log),{k:v for k,v in summary.items() if k!="route"})
            damaged=bytearray(raw)
            damaged[28]^=1
            with self.assertRaisesRegex(ValueError,"request differs"):
                verify(damaged,log)
            # The first request carries a sparse patch after its header and parameters.
            damaged=bytearray(raw)
            damaged[68]^=1
            with self.assertRaisesRegex(ValueError,"tile patch differs"):
                verify(damaged,log)
            self.assertEqual(list(checked_windows(log.splitlines(),source_windows()[0])),window_modes())
            report=json.loads(a.read("audit/checks/video-0-metal.json"))
            n=sum(p["seconds"] for p in report["phases"] if p["phase"].startswith("negotiate "))
            t,=(p["seconds"] for p in report["phases"] if p["phase"]=="second chance")
            self.assertEqual(summary["route"],dict(negotiation_s=n,second_chance_s=t,combined_s=n+t,
                router_s=report["seconds"],whole_s=json.loads(a.read("process.json"))["wall_ns"]/1e9))
            self.assertEqual(json.loads(a.read("audit/imports/checked.json")),
                             json.loads((ROOT/"m4-live-planar-relax-kicad.json").read_bytes()))

    def test_terminal_and_hard_occupancy(self):
        page=[0]*768
        page[:3]=[0x10000000,0x30002,0x3f800000]
        params=[0,0,0,0,0,7,0,0x3f000000]
        self.assertEqual(square_bits(page,params)[0],0x40800000)
        params[6]=1
        self.assertEqual(square_bits(page,params)[0],0x7f800000)
