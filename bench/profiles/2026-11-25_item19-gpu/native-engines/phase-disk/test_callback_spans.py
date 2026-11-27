# SPDX-License-Identifier: AGPL-3.0-or-later
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
import unittest
from callback_spans import MASKS, spans


class CallbackSpans(unittest.TestCase):
    def test_rekey_is_between_pops_and_blocking_call_is_inside_pop(self):
        trace = bytes([0]*31+[32]+[0]*31+[4|8]+[0]*256)
        self.assertEqual(spans(trace,8), [319,3,288,256,256])
        self.assertEqual(spans(trace,1), [320,2,289,289,289])
        self.assertEqual(spans(bytes([32|2,2]),2),[0]*5)
        with self.assertRaises(ValueError):
            spans(bytes([8]),8)

    def test_native_records_for_empty_slices_and_between_pop_rekeys(self):
        with TemporaryDirectory() as tmp:
            folder = Path(tmp)
            (folder/"main.cpp").write_text('''#include "pop_callbacks.hpp"
using namespace pop_callbacks;
int main() {
    Window empty{0,true,false};
    Window skipped{1,false,false};
    { Window::Pop unrecorded(skipped); mark(exact); }
    Window window{2,true,true};
    for (unsigned i=0;i<8503;++i) {
        if (i==8191 || i==8192 || i==8243) window.rekey_pending = true;
        Window::Pop pop(window);
        if (i%257==0) {mark(via_request); mark(via_miss);}
        if (i%31==0) mark(via_request);
        if (i%37==0) mark(parent_walk);
        if (i%53==0) mark(edge_miss);
        if (i%59==0) mark(exact);
    }
}''')
            subprocess.run(["c++","-std=c++20","-I",Path(__file__).resolve().parent,
                            "main.cpp","-o","example"],cwd=folder,check=True)
            result = subprocess.run([folder/"example"],cwd=folder,capture_output=True,text=True,check=True)
            a,b = [list(map(int,line.split()[1:])) for line in result.stderr.splitlines()]
            self.assertEqual(b, [0]*48)
            raw = (folder/"callbacks-2.bin").read_bytes()
            self.assertEqual(a[:2], [2,8503])
            self.assertEqual(a[2:8], [sum(bool(x & (1<<k)) for x in raw) for k in range(6)])
            self.assertEqual(a[8:], [v for start in (0,8192) for mask in MASKS for v in spans(raw[start:],mask)])
