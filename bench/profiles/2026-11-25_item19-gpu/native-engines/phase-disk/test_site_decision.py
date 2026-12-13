# SPDX-License-Identifier: AGPL-3.0-or-later
from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest

from site_decision_check import replay


class SiteDecision(unittest.TestCase):
    def test_cache_hit_preserves_other_bytes(self):
        raw=[1,0,1,1, 1,1,1,1,0,17,2,1,1, 0,0,0, 0]
        tile=[0]*(1+4*64)
        tile[1:5]=[17,2,0x1234ffff,0]
        words=raw+tile+[0,8193,0xffffffff,2,0x1234ffff,0]+tile
        buf=struct.pack(f"<{len(words)}I",*words)
        self.assertEqual(replay(buf)[0]["hits"],1)
        with self.assertRaisesRegex(ValueError,"resident tile"):
            replay(buf[:-4]+struct.pack("<I",1))
        with self.assertRaisesRegex(ValueError,"trailing"):
            replay(buf+b"z")

    @unittest.skipUnless(sys.platform=="darwin","native Metal hardware required")
    def test_device_clipped_disk_cache_generation_and_saturation(self):
        root=Path(__file__).resolve().parent
        with TemporaryDirectory() as tmp:
            q=Path(tmp)
            (q/"run.mm").write_text(r'''#include "site_decision.hpp"
#include <stdexcept>
using namespace site_decision;
int main() {
    for (U mode=0;mode<=3;++mode) {
        Params p{10,2,2,2,1,17,5,mode,3};
        Slice s(mode,0,p,{{-1,0,0},{0,-1,1},{1,0,0}});
        for(U tile=0;tile<2;++tile) {
            U stride=4+(mode==3?2:0);
            std::vector<U> data(1+64*stride);
            data[0]=tile;
            for(U y=0;y<2;++y) for(U x=8*tile;x<10 && x<8*tile+8;++x) {
                auto i=1+((y%8)*8+x%8)*stride;
                data[i]=x==9?16:0xffffffff;
                data[i+1]=x==6?5:4;
                data[i+2]=0x25010000|(x==6?65535:17);
                if(x==8 && y==0) {
                    data[i+3]=mode==3 ? 2:65535;
                    if(mode==3) { data[i+4]=8;data[i+5]=65535; }
                }
            }
            s.add(tile,data);
        }
        auto check=[&](U x,int value,U packed,U branch) {
            auto a=s.query(x,8193);
            if(a.value!=value || a.seen!=5 || a.packed!=(0x25010000|packed) || a.branch!=branch)
                throw std::logic_error("synthetic site decision");
        };
        int mx=mode==0 ? 0:(mode==2 ? 1:65535), stored=mx==65535?65534:mx;
        check(7,mx,stored,mode?3:2); check(7,stored,stored,0);
        check(9,-1,65535,1); check(9,-1,65535,0); check(6,-1,65535,0);
        check(0,0,0,2);
        s.finish();
    }
}''')
            subprocess.run(["clang++","-std=c++17","-fobjc-arc","-I",root,q/"run.mm",root/"site_decision.mm",
                            "-framework","Foundation","-framework","Metal","-o",q/"run"],check=True)
            subprocess.run([q/"run"],cwd=q,check=True)
            for mode in range(4):
                with self.subTest(mode=mode):
                    result,pops,misses=replay((q/f"site-{mode}-0.bin").read_bytes())
                    self.assertEqual(result["requests"],6)
                    self.assertEqual(misses,[True,False,True,False,False,True])
