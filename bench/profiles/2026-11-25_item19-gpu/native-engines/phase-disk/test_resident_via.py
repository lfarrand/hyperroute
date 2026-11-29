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
from corner_batch_bound import ROOT
from corner_via_resident import prepare
from handoff_budget import source_windows
from mode_coverage import checked_windows
from resident_via_evidence import coverage_bounds, verify

sys.path.insert(0,str(ROOT.parent/"via-owners"))
from all_boards import logical_report
from compare import session_hash


class ResidentVia(unittest.TestCase):
    def test_intervening_host_change(self):
        with TemporaryDirectory() as tmp:
            tree=Path(tmp)
            source=tree/"correct.cpp"
            source.write_text('''#include "corner_via_resident.hpp"
int main() {
    using namespace hr_via_square;
    Resident cache;
    std::array<Memo,2> sites{};
    cache.map.sites=sites.data();
    cache.seed(1,{7,13});
    cache.seed(1,{7,13});
    if (cache.seeds.size()!=1) return 1;
    cache.seed(1,{7,65535});
    if (cache.seeds.size()!=2 || sites[1].occ!=65535) return 2;
    cache.seed(1,{8,0});
    return cache.seeds.size()!=3 || sites[1].seen!=8 || cache.mirror.at(1).occ!=0;
}
''')
            subprocess.run(["c++","-std=c++20","-I",str(ROOT),str(source),"-o",str(tree/"correct")],check=True)
            subprocess.run([str(tree/"correct")],check=True)

    def test_occupancy_and_memo_reconstruction(self):
        with ZipFile(ROOT/"m4-corner-via-resident.zip") as a:
            raw=a.read("resident-via.bin")
            log=a.read("audit/checks/video-0-metal.log").decode()
            summary=json.loads(a.read("summary.json"))
            checked=verify(raw,log)
            self.assertEqual(json.loads(json.dumps(checked["builds"])),summary["builds"])
            self.assertEqual(checked["map_bytes"],summary["map_bytes"])
            self.assertEqual(coverage_bounds(raw),summary["coverage_upper"])
            header=struct.unpack_from("<12I",raw)
            initial=48+20+448+header[9]*12
            for offset,message in [(initial,"occupancy tile"),(initial+132*header[7]+4,"memo seed")]:
                corrupted=bytearray(raw)
                corrupted[offset]^=1
                with self.assertRaisesRegex(ValueError,message):
                    verify(corrupted,log)

    def test_integrated_source_and_route(self):
        with (ZipFile(ROOT/"m4-corner-via-resident.zip") as a, ZipFile(ROOT/"m4-corner-via-square.zip") as old,
              TemporaryDirectory() as tmp):
            tree=Path(tmp)
            (tree/"src").mkdir()
            for name in ("router_search.cpp","corner_via_square.mm","corner_via_square.hpp"):
                (tree/"src"/name).write_bytes(old.read("audit/source/src/"+name))
            prepare(tree)
            for name in ("router_search.cpp","corner_via_square.mm","corner_via_resident.hpp"):
                self.assertEqual((tree/"src"/name).read_bytes(),a.read("audit/source/src/"+name))
            pins=json.loads(a.read("archive-sha256.json"))
            self.assertCountEqual(a.namelist(),[*pins,"archive-sha256.json"])
            for name,pin in pins.items():
                self.assertEqual(hashlib.sha256(a.read(name)).hexdigest(),pin,name)
            log=a.read("audit/checks/video-0-metal.log").decode().splitlines()
            self.assertEqual(list(checked_windows(log,source_windows()[0])),window_modes())
            report=json.loads(a.read("audit/checks/video-0-metal.json"))
            control=json.loads(old.read("audit/checks/video-0-metal.json"))
            self.assertEqual(logical_report(report),logical_report(control))
            f=tree/"result.ses"
            f.write_bytes(a.read("audit/checks/video-0-metal.ses"))
            self.assertEqual(session_hash(f),json.loads(a.read("audit/imports/video.json"))["session"])
            self.assertEqual(json.loads(a.read("audit/imports/checked.json")),json.loads(old.read("audit/imports/checked.json")))
            n=sum(r["seconds"] for r in report["phases"] if r["phase"].startswith("negotiate "))
            s,=(r["seconds"] for r in report["phases"] if r["phase"]=="second chance")
            self.assertEqual(json.loads(a.read("summary.json"))["route"],dict(negotiation_s=n,second_chance_s=s,combined_s=n+s,
                router_s=report["seconds"],whole_s=json.loads(a.read("process.json"))["wall_ns"]/1e9))
