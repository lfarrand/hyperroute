# SPDX-License-Identifier: AGPL-3.0-or-later
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from clock_modes import window_modes
from corner_batch_bound import ROOT, as_csv
from corner_refill_capture import prepare
from corner_refill_evidence import FIELDS, study
from handoff_budget import source_windows
from mode_coverage import checked_windows

sys.path.insert(0,str(ROOT.parent/"via-owners"))
from all_boards import logical_report
from compare import session_hash


class CornerRefill(unittest.TestCase):
    def test_entry_generation_and_disjoint_intervals(self):
        with TemporaryDirectory() as tmp:
            path=Path(tmp)
            exe=path/"replay"
            subprocess.run(["c++","-std=c++20","-I",str(ROOT),str(ROOT/"corner_refill.cpp"),"-o",str(exe)],check=True)
            ledger=path/"rows"
            # The first call hits inherited state. The second corner is distant and writes a new site.
            first=(3,0,0,0,1,0,0)
            second=(7,100,100,0,1,1,1<<5)
            last=(9,100,100,0,1,0,0)
            def write(end):
                ledger.write_bytes(b"".join(struct.pack("<7I",*r) for r in (first,second,end)))
            write(last)
            args=[exe,ledger,"1","10","0","0"]
            rows=[dict(zip(FIELDS,line.split(","),strict=True)) for line in subprocess.check_output(args,text=True).splitlines()]
            for r in rows:
                self.assertEqual((r["entry_hits"],r["entry_misses"]),("1","1"))
                self.assertEqual(r["refills"],"1" if r["local_memo"]=="1" else "2")
                if r["local_memo"]=="0":
                    self.assertEqual((r["intervals"],r["min_run"],r["median_run"],r["max_run"]),("3","2","4","4"))
            write((*last[:5],1,0))
            self.assertIn("repeated fresh",subprocess.run(args,capture_output=True,text=True).stderr)

    def test_saved_ledgers(self):
        with ZipFile(ROOT/"m4-corner-refill-capture.zip") as a:
            log=a.read("audit/checks/video-0-metal.log").decode()
            rows,clocks=study(a.read,log)
            for name,data in (("runs",rows),("clocks",clocks)):
                csv=as_csv(data)
                self.assertEqual(csv,a.read(f"refill-{name}.csv").decode())
                self.assertEqual(csv,(ROOT/f"corner-refill-{name}.csv").read_text())
            self.assertEqual(sum(r["entry_hits"] for r in rows if r["radius"]==1 and not r["local_memo"]),27218)

    def test_integrated_route(self):
        with (ZipFile(ROOT/"m4-corner-refill-capture.zip") as a,ZipFile(ROOT/"m4-corner-via-square.zip") as old,
              TemporaryDirectory() as tmp):
            tree=Path(tmp)
            (tree/"src").mkdir()
            (tree/"src/router_search.cpp").write_bytes(old.read("audit/source/src/router_search.cpp"))
            prepare(tree)
            for f in (tree/"src").iterdir():
                self.assertEqual(f.read_bytes(),a.read("audit/source/src/"+f.name))
            pins=json.loads(a.read("archive-sha256.json"))
            self.assertCountEqual(a.namelist(),[*pins,"archive-sha256.json"])
            for name,pin in pins.items():
                self.assertEqual(hashlib.sha256(a.read(name)).hexdigest(),pin,name)
            log=a.read("audit/checks/video-0-metal.log").decode().splitlines()
            self.assertEqual(list(checked_windows(log,source_windows()[0])),window_modes())
            report=json.loads(a.read("audit/checks/video-0-metal.json"))
            self.assertEqual(logical_report(report),logical_report(json.loads(old.read("audit/checks/video-0-metal.json"))))
            f=tree/"result.ses"
            f.write_bytes(a.read("audit/checks/video-0-metal.ses"))
            self.assertEqual(session_hash(f),json.loads(a.read("audit/imports/video.json"))["session"])
            self.assertEqual(json.loads(a.read("audit/imports/checked.json")),json.loads(old.read("audit/imports/checked.json")))
            n=sum(r["seconds"] for r in report["phases"] if r["phase"].startswith("negotiate "))
            s,=(r["seconds"] for r in report["phases"] if r["phase"]=="second chance")
            self.assertEqual(json.loads(a.read("summary.json"))["route"],dict(negotiation_s=n,second_chance_s=s,combined_s=n+s,
                router_s=report["seconds"],whole_s=json.loads(a.read("process.json"))["wall_ns"]/1e9))
