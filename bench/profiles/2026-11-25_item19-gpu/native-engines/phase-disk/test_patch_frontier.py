# SPDX-License-Identifier: AGPL-3.0-or-later
import json
from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from patch_frontier_evidence import check_tile_inputs, decode_rows, reopen_patch


class PatchFrontier(unittest.TestCase):
    def test_reject_truncated_or_impossible_offer_list(self):
        with self.assertRaises(ValueError):
            decode_rows((0,1))
        with self.assertRaises(ValueError):
            decode_rows((0,1,1,0,0,0,0))
        with self.assertRaises(ValueError):
            decode_rows((0,1,12,0,0,0,0))

    def test_reopen_all_original_device_inputs_and_updates(self):
        root=Path(__file__).resolve().parent
        with ZipFile(root/"m4-patch-frontier.zip") as z, ZipFile(root/"m4-pop-callbacks.zip") as original:
            summary=json.loads(z.read("summary.json"))
            for sample in summary["samples"]:
                idx,part=sample["ordinal"],sample["part"]
                name=f"capture/patch-{idx}-{part}"
                callbacks=original.read(f"callbacks-{idx}.bin")
                device=z.read(f"capture/device/patch-{idx}-{part}.device")
                r,_=reopen_patch(z.read(name+".bin"),z.read(name+".oracle"),device,
                                 callbacks,8193 if part==0 else len(callbacks)*3//4)
                self.assertEqual(r,{key:sample[key] for key in r})

    def test_priority_tiles_against_original_independent_oracle(self):
        root=Path(__file__).resolve().parent
        with (ZipFile(root/"m4-patch-frontier.zip") as original, ZipFile(root/"m4-pop-callbacks.zip") as cb,
              ZipFile(root/"m4-priority-patch-tiles.zip") as tiled):
            summary=json.loads(tiled.read("summary.json"))
            for sample in summary["samples"]:
                idx,part=sample["ordinal"],sample["part"]
                name=f"capture/patch-{idx}-{part}"
                current=tiled.read(f"tiles-{idx}-{part}.bin")
                check_tile_inputs(original.read(name+".bin"),current)
                mask=cb.read(f"callbacks-{idx}.bin")
                result=tiled.read(f"tiles-{idx}-{part}.device")
                r,_=reopen_patch(current,original.read(name+".oracle"),result,mask,8193 if part==0 else len(mask)*3//4)
                self.assertEqual(r,{key:sample[key] for key in r})

    def test_live_occupancy_halo_against_prior_routes(self):
        from patch_halo_evidence import check_halo_input
        root = Path(__file__).resolve().parent
        with (ZipFile(root/"m4-patch-frontier.zip") as fixed, ZipFile(root/"m4-priority-patch-tiles.zip") as sparse,
              ZipFile(root/"m4-pop-callbacks.zip") as callbacks, ZipFile(root/"m4-patch-occupancy-halo.zip") as halo):
            for row in json.loads(halo.read("summary.json"))["samples"]:
                idx, part = row["ordinal"], row["part"]
                name = f"tiles-{idx}-{part}"
                original = f"capture/patch-{idx}-{part}"
                before = sparse.read(name+".bin")
                info = check_halo_input(fixed.read(original+".bin"), before, halo.read(name+".bin"))
                mask = callbacks.read(f"callbacks-{idx}.bin")
                record, _ = reopen_patch(before, fixed.read(original+".oracle"), halo.read(name+".device"),
                                         mask, 8193 if part == 0 else 3*len(mask)//4)
                record["input_bytes"] += info["halo_bytes"]
                self.assertEqual(record | info, {k: row[k] for k in record | info})

    @unittest.skipUnless(sys.platform=="darwin","requires native Metal")
    def test_device_discovers_next_keys_and_stops_at_external_floor(self):
        root=Path(__file__).resolve().parent
        def bits(x):
            return struct.unpack("<I",struct.pack("<f",x))[0]
        def save(path,values):
            path.write_bytes(struct.pack(f"<{len(values)}I",*values))
        with TemporaryDirectory() as tmp:
            q=Path(tmp)
            subprocess.run(["clang++","-std=c++20","-fobjc-arc","-framework","Metal","-framework","Foundation",
                            root/"patch_frontier_check.mm","-o",q/"check"],check=True)
            for case,completed,stop in (("goal",3,5),("external",1,2),("empty",4,6)):
                with self.subTest(case=case):
                    wanted=case=="external"
                    # The input contains only the seed. Each later key must follow from the raw grid.
                    data=[1,0,0,4,1,4,7,1,0,0,3,0,0,0,4,1,0,0,0,bits(9),0,1,0,0,0,1,1,
                          int(wanted),1,0x80000000|bits(1)]
                    data += [0,0x80000000]+[0]*72+[bits(1)]*32+[0,0,0]+[0]
                    data += [0xffffffff,0,0x10000,0,0,1]*4
                    for n in range(16):
                        goal=n==3 and case=="goal"
                        data.extend([0,0xffffffff,int(n==0),0xff0009|(0x200 if goal else 0),
                                     0xfffffff,0,0,0,0])
                    answers=[]
                    for n in range(completed):
                        push=int(n<3)
                        answers.extend([n,bits(n)|0x80000000,push,1,0,0,0x10000])
                        if push:
                            flags=0xff0000|(0x200 if n+1==3 and case=="goal" else 0)
                            answers.extend([n+1,bits(n+1)|0x80000000,bits(n+1),n,1,flags])
                    save(q/(case+".bin"),data); save(q/(case+".oracle"),answers)
                    subprocess.run([q/"check",root/"patch_frontier.metal",q,q/(case+".bin")],check=True,
                                   stdout=subprocess.PIPE)
                    self.assertEqual(struct.unpack_from("<2I",(q/(case+".device")).read_bytes()),(completed,stop))
