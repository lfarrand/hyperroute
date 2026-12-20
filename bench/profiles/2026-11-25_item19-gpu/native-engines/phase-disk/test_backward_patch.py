# SPDX-License-Identifier: AGPL-3.0-or-later
import hashlib
import json
from pathlib import Path
import struct
import sys
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from backward_patch_evidence import ROOT, study
from backward_patch_study import prepare
from clock_modes import window_modes
from corner_batch_bound import as_csv
from handoff_budget import source_windows
from mode_coverage import checked_windows

sys.path.insert(0,str(ROOT.parent/"via-owners"))
from all_boards import logical_report
from compare import session_hash


class BackwardPatchTests(unittest.TestCase):
    def test_source_and_route(self):
        with (ZipFile(ROOT/"m4-backward-patch.zip") as a, ZipFile(ROOT/"m4-corner-refill-capture.zip") as base,
              TemporaryDirectory() as tmp):
            tree=Path(tmp)
            (tree/"src").mkdir()
            for n in ("CMakeLists.txt","src/router_search.cpp"):
                (tree/n).write_bytes(base.read("audit/source/"+n))
            # Recreate the two existing coarse-settlement tracing edits from distance_repair.py.
            original=(ROOT.parents[4]/"src/heuristic.hpp").read_text()
            anchor="            const float du = cr.d;\n            ++expansions_out;"
            self.assertEqual(original.count(anchor),1)
            (tree/"src/heuristic.hpp").write_text('#include "distance_trace.hpp"\n'+original.replace(
                anchor,anchor+"\n            hr_distance_trace::settled(vi, du);"))
            prepare(tree)
            for f in tree.rglob("*"):
                if f.is_file():
                    self.assertEqual(f.read_bytes(),a.read("audit/source/"+str(f.relative_to(tree))))
            pins=json.loads(a.read("archive-sha256.json"))
            self.assertCountEqual(a.namelist(),[*pins,"archive-sha256.json"])
            for name,pin in pins.items():
                self.assertEqual(hashlib.sha256(a.read(name)).hexdigest(),pin,name)
            log=a.read("audit/checks/video-0-metal.log").decode()
            self.assertEqual(list(checked_windows(log.splitlines(),source_windows()[0])),window_modes())
            self.assertEqual(a.read("corners.sha256"),base.read("corners.sha256"))
            name="audit/checks/video-0-metal.json"
            report=json.loads(a.read(name))
            self.assertEqual(logical_report(report),logical_report(json.loads(base.read(name))))
            f=tree/"video.ses"
            f.write_bytes(a.read("audit/checks/video-0-metal.ses"))
            self.assertEqual(session_hash(f),json.loads(base.read("audit/imports/video.json"))["session"])
            self.assertEqual(json.loads(a.read("audit/imports/checked.json")),json.loads(base.read("audit/imports/checked.json")))
            n=sum(p["seconds"] for p in report["phases"] if p["phase"].startswith("negotiate "))
            s,=[p["seconds"] for p in report["phases"] if p["phase"]=="second chance"]
            self.assertEqual(json.loads(a.read("route.json")),dict(negotiation_s=n,second_chance_s=s,combined_s=n+s,
                             router_s=report["seconds"],whole_s=json.loads(a.read("process.json"))["wall_ns"]/1e9))

    def test_independent_settlements_and_cache_masks(self):
        with ZipFile(ROOT/"m4-backward-patch.zip") as a:
            rows=study(a.read,a.read("audit/checks/video-0-metal.log").decode())
            self.assertEqual(as_csv(rows),a.read("prefixes.csv").decode())
            self.assertEqual(as_csv(rows),(ROOT/"backward-patch-runs.csv").read_text())

    def test_separately_rounded_pending_label(self):
        def f32(x):
            return struct.unpack("<f",struct.pack("<f",x))[0]
        origin,length,weight=8074.4853515625,5.242640495300293,1001.0
        rounded=f32(origin+f32(length*weight))
        contracted=f32(origin+length*weight)
        self.assertEqual((rounded,contracted),(13322.369140625,13322.3681640625))
        def label(packet):
            x,y,w,h,nl=struct.unpack_from("<5i",packet)
            nv=(w+1)*(h+1)*nl
            _,_,ow,oh,spans=struct.unpack_from("<5i",packet,14*4)
            status=112+20*nv+32*w*h*nl+12*16*w*h*(nl+1)+2*ow*oh+12*spans
            n,=struct.unpack_from("<I",packet,status)
            i=status+8+12*n
            labels=struct.iter_unpack("<3I2f",packet[i:i+nv*20])
            return next(d for node,_,_,d,_ in labels if node==186259)
        with ZipFile(ROOT/"m4-backward-patch.zip") as a:
            self.assertEqual(label(a.read("failed-label/backward-560-r12.bin")),contracted)
            self.assertEqual(label(a.read("backward-560-r12.bin")),rounded)
