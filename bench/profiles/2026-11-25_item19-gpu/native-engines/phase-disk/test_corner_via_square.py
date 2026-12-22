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
from corner_batch_bound import ROOT
from corner_via_evidence import scalar, verify
from corner_via_square import prepare
from handoff_budget import source_windows
from mode_coverage import checked_windows
sys.path.insert(0,str(ROOT.parent/"via-owners"))
from all_boards import logical_report
from compare import session_hash


class ViaSquare(unittest.TestCase):
    def test_ordered_memos(self):
        # A fresh, illegal owner is reached first, then a free cached site attains the floor.
        # The third lane's fresh answer is proposed but its write must be discarded.
        free=0xffffffff
        cells=[(1,0,0xfffffff,0,0,0,0,8,4,0,0),(1,0,0xfffffff,0,0,0,7,0,free,0,0),
               (1,0,0xfffffff,0,0,0,0,7,free,0,1)]
        params=(3,7,1,0,0x3f800000)
        self.assertEqual(scalar(params,cells,[2]),(0x3f800000,3,1,65535,0,1))

    def test_build_and_journal(self):
        with (ZipFile(ROOT/"m4-corner-via-square.zip") as a, ZipFile(ROOT/"m4-corner-resident-pages.zip") as old,
              TemporaryDirectory() as tmp):
            tree=Path(tmp)
            for name in ("CMakeLists.txt","src/router_search.cpp","src/corner_resident_page.hpp","src/corner_resident_page.mm"):
                f=tree/name
                f.parent.mkdir(parents=True,exist_ok=True)
                f.write_bytes(old.read("audit/source/"+name))
            prepare(tree)
            for f in tree.rglob("*"):
                if f.is_file():
                    self.assertEqual(f.read_bytes(),a.read("audit/source/"+str(f.relative_to(tree))))
            pins=json.loads(a.read("archive-sha256.json"))
            self.assertCountEqual(a.namelist(),[*pins,"archive-sha256.json"])
            for name,pin in pins.items():
                self.assertEqual(hashlib.sha256(a.read(name)).hexdigest(),pin,name)

            raw=a.read("via-square.bin")
            log=a.read("audit/checks/video-0-metal.log").decode()
            summary=json.loads(a.read("summary.json"))
            evidence=verify(raw,log)
            self.assertEqual(json.loads(json.dumps(evidence)),{k:v for k,v in summary.items() if k!="route"})
            altered=bytearray(raw)
            count=struct.unpack_from("<I",raw,24)[0]
            altered[32+20+704+count*4+8]^=1
            with self.assertRaisesRegex(ValueError,"site effects"):
                verify(altered,log)
            self.assertEqual(list(checked_windows(log.splitlines(),source_windows()[0])),window_modes())
            report=json.loads(a.read("audit/checks/video-0-metal.json"))
            self.assertEqual(logical_report(report),logical_report(json.loads(old.read("audit/checks/video-0-metal.json"))))
            session=tree/"result.ses"
            session.write_bytes(a.read("audit/checks/video-0-metal.ses"))
            self.assertEqual(session_hash(session),json.loads(a.read("audit/imports/video.json"))["session"])
            self.assertEqual(json.loads(a.read("audit/imports/checked.json")),json.loads(old.read("audit/imports/checked.json")))
            neg=sum(row["seconds"] for row in report["phases"] if row["phase"].startswith("negotiate "))
            chance,=(row["seconds"] for row in report["phases"] if row["phase"]=="second chance")
            self.assertEqual(summary["route"],dict(negotiation_s=neg,second_chance_s=chance,combined_s=neg+chance,
                router_s=report["seconds"],whole_s=json.loads(a.read("process.json"))["wall_ns"]/1e9))
