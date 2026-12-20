# SPDX-License-Identifier: AGPL-3.0-or-later
"""Rebuild just the archived portable packet backend. Never launch a router."""
from hashlib import sha256
import json
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from seed_goal_handback_verify import ROOT, check


class HandbackTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = TemporaryDirectory()
        cls.addClassCleanup(cls.temp.cleanup)
        cls.work = Path(cls.temp.name)
        cls.archive = ZipFile(ROOT/'seed_goal_handback.zip')
        cls.addClassCleanup(cls.archive.close)
        for name in cls.archive.namelist():
            if name.startswith(('source/src/', 'source/include/', 'test/')):
                cls.archive.extract(name, cls.work)
        src = cls.work/'source/src'
        cls.binary = cls.work/'packet-test'
        subprocess.run(['c++', '-O2', '-std=c++20', '-ffp-contract=off', '-I', src,
                        '-I', cls.work/'source/include', ROOT/'seed_goal_handback_test.cpp',
                        src/'radeon_prefix_host.cpp', '-o', cls.binary], check=True)

    def test_packet_cases(self):
        for case, window in [('goal', 16982), ('denial', 4956), ('queue', None)]:
            with self.subTest(case=case):
                cwd = self.work/'test'/case if window else self.work
                subprocess.run([self.binary, case], cwd=cwd, check=True, capture_output=True)
                if window:
                    for kind in ['return', 'probes', 'wire', 'audit']:
                        name = f'{kind}-{window}-0.bin'
                        self.assertEqual((cwd/name).read_bytes(), self.archive.read(name))

    def test_published_pins_and_result(self):
        pins = json.loads((ROOT/'seed_goal_handback_pins.json').read_bytes())
        self.assertEqual(sha256((ROOT/'seed_goal_handback.zip').read_bytes()).hexdigest(), pins['archive_sha256'])
        for name, pin in pins['files'].items():
            self.assertEqual(sha256((ROOT/name).read_bytes()).hexdigest(), pin, name)
        for name, pin in pins['patched'].items():
            self.assertEqual(sha256(self.archive.read('source/'+name)).hexdigest(), pin, name)
        self.assertEqual(sha256(self.archive.read('build/hyperroute')).hexdigest(), pins['image'])
        self.assertEqual(check(self.archive.read), json.loads((ROOT/'seed_goal_handback_result.json').read_bytes()))

    def test_damaged_evidence(self):
        tag = b'hr_seed_goal 16982 269 '
        effects = b'hr_goal_effects 16982 270 191 5 37 0'
        cases = [
            ('checks/video.log', lambda b: b.replace(tag, b'hr_missing_goal 16982 269 '), 'handback'),
            ('checks/video.log', lambda b: b.replace(effects, effects+b'\n'+effects), 'handback'),
            ('checks/video.log', lambda b: b.replace(effects, effects[:-1]+b'1'), 'effects'),
            ('return-16982-0.bin', lambda b: b[:-4], 'goal key, length or path'),
            ('return-4956-0.bin', lambda b: b+b'\0'*4, 'unexpected goal receipt'),
            ('seed_goal_handback_paths.bin', lambda b: b[:-4], 'path stream'),
            ('source/src/seed_goal_handback.hpp', lambda b: b+b'\n', 'published patch'),
            ('import.json', lambda b: b.replace(b'"vias": 707', b'"vias": 706'), 'KiCad import'),
        ]
        for name, damage, error in cases:
            with self.subTest(name=name, error=error):
                def read(member):
                    data = self.archive.read(member)
                    return damage(data) if member == name else data
                with self.assertRaisesRegex(ValueError, error):
                    check(read)


if __name__ == '__main__':
    unittest.main()
