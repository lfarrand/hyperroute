# SPDX-License-Identifier: AGPL-3.0-or-later
from hashlib import sha256
import json
from pathlib import Path
import shutil
import subprocess
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from clock_modes import window_modes
from corner_batch_bound import as_csv
from direct_refill_evidence import ROOT, study
from handoff_budget import source_windows
from mode_coverage import checked_windows
from test_backward_global import logical_report, session_hash


class DirectRefill(unittest.TestCase):
    def test_all_packets_and_complete_route(self):
        with (ZipFile(ROOT/'m4-forward-direct-refill.zip') as run, ZipFile(ROOT/'m4-forward-changed-tiles.zip') as base,
              TemporaryDirectory() as temp):
            rows = study(run.read)
            self.assertEqual(as_csv(rows),run.read('prefixes.csv').decode())
            self.assertEqual(as_csv(rows),(ROOT/'forward-direct-refill-runs.csv').read_text())
            self.assertEqual(sum(r['committed'] for r in rows),5610)
            pins = json.loads(run.read('archive-sha256.json'))
            self.assertCountEqual(run.namelist(),[*pins,'archive-sha256.json'])
            for name,pin in pins.items():
                self.assertEqual(sha256(run.read(name)).hexdigest(),pin,name)
            def source_pins(archive):
                return dict(line.split(maxsplit=1)[::-1] for line in archive.read('source-pins.txt').decode().splitlines())
            old,new = source_pins(base),source_pins(run)
            self.assertEqual(old.keys(),new.keys())
            self.assertEqual({n for n in new if old[n]!=new[n]},
                             {'live/source/src/forward_vectors.hpp','live/source/src/patch_live.mm'})
            for name in new.keys() & pins.keys():
                self.assertEqual(new[name],pins[name])
            settings = json.loads(run.read('live/checks/settings.json'))
            self.assertEqual(settings['router'],pins['live/image/hyperroute'])
            self.assertEqual(settings['module'],pins['live/image/hr_gpu_metal.so'])
            self.assertEqual(settings['module'],json.loads(base.read('live/checks/settings.json'))['module'])
            for name in ('live/imports/video.json','live/imports/checked.json'):
                self.assertEqual(json.loads(run.read(name)),json.loads(base.read(name)))
            name = 'live/checks/video-0-metal.json'
            report = json.loads(run.read(name))
            self.assertEqual(logical_report(report),logical_report(json.loads(base.read(name))))
            ses = Path(temp)/'video.ses'
            ses.write_bytes(run.read('live/checks/video-0-metal.ses'))
            self.assertEqual(session_hash(ses),json.loads(run.read('live/imports/video.json'))['session'])
            lines = run.read('live/checks/video-0-metal.log').decode().splitlines()
            self.assertEqual(lines.count('hr_patch_device Apple M4 Pro'),1)
            self.assertEqual(list(checked_windows(lines,source_windows()[0])),window_modes())
            neg = sum(p['seconds'] for p in report['phases'] if p['phase'].startswith('negotiate '))
            chance, = [p['seconds'] for p in report['phases'] if p['phase']=='second chance']
            self.assertEqual(json.loads(run.read('route.json')),dict(negotiation_s=neg,second_chance_s=chance,
                             combined_s=neg+chance,router_s=report['seconds'],
                             whole_s=json.loads(run.read('process.json'))['wall_ns']/1e9))

    @unittest.skipUnless(shutil.which('c++'),'requires a C++17 compiler')
    def test_fallback_matches_ordinary_encoder(self):
        with (ZipFile(ROOT/'m4-forward-direct-refill.zip') as run, ZipFile(ROOT/'m4-forward-neighbor.zip') as dense,
              TemporaryDirectory() as temp):
            tree = Path(temp)
            (tree/'forward_vectors.hpp').write_bytes(run.read('live/source/src/forward_vectors.hpp'))
            screen = run.read('screen.cpp').decode().split('int main(')[0]
            (tree/'fallback.cpp').write_text(screen+"""
int main() {
    auto initial=read_words("initial.bin");
    for (bool expensive : {false,true}) {
        forward_vectors::Encoder candidate, control;
        candidate.pack(initial);
        control.pack(initial);
        auto current=initial;
        current[2]=1;
        if (expensive) {
            unsigned start=candidate.first_prefix;
            unsigned end=start+(current[15]/8)*64*42;
            for (unsigned i=start;i<end;++i) current[i]^=1;
        } else {
            current[7]^=1;
        }
        if (candidate.pack(current,&initial)!=control.pack(current) ||
            !candidate.refill_fallback || bool(candidate.compared_words)!=expensive) return 1;
    }
}
""")
            (tree/'initial.bin').write_bytes(dense.read('tiles-8321-0.bin'))
            subprocess.run(['c++','-std=c++17','fallback.cpp','-o','fallback'],cwd=tree,check=True)
            subprocess.run([tree/'fallback'],cwd=tree,check=True)
