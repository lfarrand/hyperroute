# SPDX-License-Identifier: AGPL-3.0-or-later
import hashlib
import struct
import unittest
from unittest.mock import patch
from entry_evidence import verify_graph


class EntryEvidence(unittest.TestCase):
    def test_translate_local_node_to_board_and_reject_corrupt_priority(self):
        # Two cells in x, one in y, four layers. Local 3 is layer 1, x=1.
        high = 0xbff00000
        local = 3
        global_node = (1*8 + 3)*12 + 6
        digest = hashlib.sha256(struct.pack("<Q", high << 32 | global_node)).hexdigest()
        windows = [("negotiate 2", f"hr_live_indexed 7 5 3 6 3 1 {digest}")]
        fnv = ((2166136261 ^ local)*16777619 ^ (high ^ 0x80000000))*16777619 & 0xffffffff
        words = [0x46574432,2,1,4,0,7,0,0,0] + [0]*(72+32) + [0] + [0]*(8*4) + [1,fnv,0,1,local]
        data = struct.pack(f"<{len(words)}I", *words)
        key = high << 32 | local
        with patch("entry_evidence.source_windows", return_value=(windows,12,8)):
            row = verify_graph(0,data,["window",f"pop {key}","end"])
            self.assertEqual((row["cells"],row["path_nodes"],row["pops"]), (8,1,1))
            with self.assertRaises(ValueError):
                verify_graph(0,data,["window",f"pop {key+1}","end"])
