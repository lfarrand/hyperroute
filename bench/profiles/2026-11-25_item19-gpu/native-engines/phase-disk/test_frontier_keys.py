# SPDX-License-Identifier: AGPL-3.0-or-later
from pathlib import Path
import struct
import subprocess
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from direct_refill_evidence import ROOT
from frontier_keys_evidence import reconstruct


class FrontierKeys(unittest.TestCase):
    def test_corrupt_token_sources(self):
        with ZipFile(ROOT/'m4-forward-queue-refill.zip') as run:
            first = run.read('wire-11422-0.bin')
            rows = run.read('tiles-11422-0.device')
            packet = run.read('wire-11422-1.bin')
            for token in (0x3fff, 0x7fff, 0xffff):
                broken = bytearray(packet)
                struct.pack_into('<H', broken, 33*4, token)
                with self.subTest(token=token), self.assertRaises(ValueError):
                    reconstruct(broken, first, rows)

    def test_encoder_repeats_exact_keys_and_uses_literal_fallback(self):
        with ZipFile(ROOT/'m4-forward-queue-refill.zip') as run, TemporaryDirectory() as td:
            root = Path(td)
            for n in ('frontier_keys.hpp','patch_live.hpp'):
                (root/n).write_bytes(run.read('live/source/src/'+n))
            (root/'test.cpp').write_text("""
#include "frontier_keys.hpp"
#include <cassert>
int main() {
    patch_live::Words first(42), next(42), rows(2+73);
    first[0]=1; next[0]=2; first[30]=next[30]=4;
    rows[0]=1; rows[4]=1; rows[9]=27; rows[10]=42;
    for (unsigned i=0; i<5; ++i) {
        first[32+2*i]=i;
        next[32+2*i]=27;
        next[33+2*i]=42;
    }
    auto packet=frontier_keys::encode(next,first.data(),rows.data());
    assert(packet.size()==36 && packet[32]==0 && packet[33]==0x40004000u);
    next[11]=1;
    assert(frontier_keys::encode(next,first.data(),rows.data()).empty());
    next[11]=0;
    for (unsigned i=0; i<5; ++i) next[32+2*i]=100+i;
    assert(frontier_keys::encode(next,first.data(),rows.data()).empty());
}
""")
            subprocess.run(['c++','-std=c++17','test.cpp','-o','test'],cwd=root,check=True)
            subprocess.run([root/'test'],cwd=root,check=True)
