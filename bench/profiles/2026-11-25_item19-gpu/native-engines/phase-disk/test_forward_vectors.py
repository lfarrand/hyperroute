# SPDX-License-Identifier: AGPL-3.0-or-later
from hashlib import sha256
import json
from pathlib import Path
import struct
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from clock_modes import window_modes
from corner_batch_bound import as_csv
from forward_vectors_evidence import ROOT, definition_cost, study, verify
from handoff_budget import source_windows
from mode_coverage import checked_windows
from test_backward_global import logical_report, session_hash


class ForwardVectors(unittest.TestCase):
    def test_complete_inputs_and_results(self):
        with ZipFile(ROOT/'m4-forward-vectors.zip') as a:
            rows = study(a.read, a.read('live/checks/video-0-metal.log').decode())
            self.assertEqual(as_csv(rows), a.read('prefixes.csv').decode())
            self.assertEqual(as_csv(rows), (ROOT/'forward-vectors-runs.csv').read_text())
            for r in rows:
                self.assertEqual(r['input_bytes'], sum(r[k] for k in
                                 ('header_bytes', 'directory_bytes', 'index_bytes', 'definition_bytes')))
                wire = a.read(f"wire-{r['window']}-{r['part']}.bin")
                self.assertEqual(sum(definition_cost(wire).values()), r['definition_bytes'])
                if not r['part']:
                    self.assertEqual((r['previous_refs'], r['retained_input_bytes']), (0, 0))
            self.assertEqual(sum(r['holdout'] for r in rows), 24)

    def test_dense_fallback(self):
        original = struct.pack('<3I', 7, 8, 9)
        wire = struct.pack('<4I', 0, 3, 0, 0) + original
        self.assertEqual(verify(wire, original, {})[1]['literal'], 1)
        with self.assertRaises(ValueError):
            verify(wire[:-4], original, {})

    def test_pinned_route(self):
        with (ZipFile(ROOT/'m4-forward-vectors.zip') as a,
              ZipFile(ROOT/'m4-current-labels.zip') as base, TemporaryDirectory() as tmp):
            pins = json.loads(a.read('archive-sha256.json'))
            self.assertCountEqual(a.namelist(), [*pins, 'archive-sha256.json'])
            for n, h in pins.items():
                self.assertEqual(sha256(a.read(n)).hexdigest(), h, n)
            for n in ('forward_vectors.hpp', 'forward_vectors_decode.hpp'):
                self.assertEqual((ROOT/n).read_bytes(), a.read('live/source/src/'+n))
            for n in ('live/imports/video.json', 'live/imports/checked.json'):
                self.assertEqual(json.loads(a.read(n)), json.loads(base.read(n)))
            log = a.read('live/checks/video-0-metal.log').decode().splitlines()
            self.assertEqual(log.count('hr_patch_device Apple M4 Pro'), 1)
            self.assertEqual(list(checked_windows(log, source_windows()[0])), window_modes())
            name = 'live/checks/video-0-metal.json'
            report = json.loads(a.read(name))
            self.assertEqual(logical_report(report), logical_report(json.loads(base.read(name))))
            ses = Path(tmp)/'video.ses'
            ses.write_bytes(a.read('live/checks/video-0-metal.ses'))
            self.assertEqual(session_hash(ses), json.loads(a.read('live/imports/video.json'))['session'])
            n = sum(p['seconds'] for p in report['phases'] if p['phase'].startswith('negotiate '))
            s, = [p['seconds'] for p in report['phases'] if p['phase']=='second chance']
            self.assertEqual(json.loads(a.read('route.json')), dict(negotiation_s=n, second_chance_s=s,
                             combined_s=n+s, router_s=report['seconds'],
                             whole_s=json.loads(a.read('process.json'))['wall_ns']/1e9))

    def test_native_encoder_reproduces_wires(self):
        import subprocess
        from current_label_evidence import staged_input
        with (ZipFile(ROOT/'m4-patch-occupancy-halo.zip') as original,
              ZipFile(ROOT/'m4-forward-vectors.zip') as a, TemporaryDirectory() as tmp):
            root = Path(tmp)
            driver = root/'encode.cpp'
            driver.write_text("""
#include "forward_vectors.hpp"
#include <iostream>
int main() {
    forward_vectors::Encoder encoder;
    uint32_t length;
    while (std::cin.read(reinterpret_cast<char*>(&length), 4)) {
        forward_vectors::Words input(length);
        if (!std::cin.read(reinterpret_cast<char*>(input.data()), length*4)) return 2;
        auto wire = encoder.pack(input);
        std::cout.write(reinterpret_cast<const char*>(wire.data()), wire.size()*4);
    }
    return std::cin.eof() && std::cout ? 0 : 3;
}
""")
            exe = root/'encode'
            subprocess.run(['c++', '-std=c++20', '-O2', '-I', str(ROOT), str(driver), '-o', str(exe)], check=True)
            stream, expected = bytearray(), bytearray()
            for name in sorted(n for n in a.namelist() if n.startswith('wire-')):
                raw, _ = staged_input(original.read(name.replace('wire-', 'tiles-')))
                stream.extend(struct.pack('<I', len(raw)//4))
                stream.extend(raw)
                expected.extend(a.read(name))
            actual = subprocess.run([exe], input=stream, stdout=subprocess.PIPE, check=True).stdout
            self.assertEqual(sha256(actual).digest(), sha256(expected).digest())
