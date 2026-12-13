# SPDX-License-Identifier: AGPL-3.0-or-later
"""Package the released fixed-distance source and the board export for StudyPC."""
import hashlib
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import sys
from zipfile import ZipFile, ZIP_DEFLATED

from seed_pc_crew_run import DSN, SESSION, TRIALS, FLAGS, check, digest

HERE = Path(__file__).resolve().parent
CACHE = Path.home()/'Library/Caches/hyperroute-item19'
GOLD = CACHE/'via-owners-v1/imports/video'
FILES = ['seed_pc_crew_host.ps1', 'seed_pc_crew_run.py']
SUPPORT = ['ab_bench', 'bench', 'bench_history', 'kicad_roundtrip', 'other_routers', 'gap_report', 'corpus']


def pack(dest, pin):
    source = HERE/'seed_versioned_crew_source.zip'
    check(digest(source) == pin, 'source ZIP differs from selected pin')
    inputs = {'ab/dsns/video.dsn':DSN,
              'ab/dsns/video.kicad_pro':'5a0732032ea014e4885511256e165f55191a4d13d00b77a47a590390f0c7b140',
              'ab/dsns/video.kicad_pcb':'448259888f11c68bea74f268f6599039aabe136ae60b1f9403c0cc306232a149'}
    golden = json.loads((GOLD/'scalar.json').read_bytes())
    check(golden['session'] == SESSION and not (GOLD/'ab/dsns/video.kicad_dru').exists(), 'wrong export')
    settings = dict(inputs=inputs, session=SESSION, trials=TRIALS, flags=FLAGS, source_sha256=pin)
    with ZipFile(source) as src, ZipFile(dest, 'x', ZIP_DEFLATED) as z:
        manifest = src.read('source-pins.json')
        settings['pins_sha256'] = hashlib.sha256(manifest).hexdigest()
        z.writestr('source-pins.json', manifest)
        for n, h in json.loads(manifest).items():
            name = 'source/' + n
            b = src.read(name)
            check(hashlib.sha256(b).hexdigest() == h, name)
            z.writestr(name, b)
        for n, h in inputs.items():
            check(digest(GOLD/n) == h, n)
            z.write(GOLD/n, n)
        for n in FILES:
            z.write(HERE/n, n)
        for n in SUPPORT:
            z.write(HERE.parents[4]/'tools'/f'{n}.py', f'tools/{n}.py')
        z.write(HERE.parents[1]/'neighbour-packets/qualify.py', 'bench/profiles/item19/neighbour-packets/qualify.py')
        z.write(GOLD/'scalar.json', 'golden.json')
        z.writestr('settings.json', json.dumps(settings, indent=2))
    # Run the extracted pin checker and exercise the exact import dependencies offline.
    import subprocess
    with TemporaryDirectory() as tmp, ZipFile(dest) as z:
        check(z.testzip() is None, 'damaged payload')
        z.extractall(tmp)
        subprocess.run([sys.executable, '-B', '-c',
            "import seed_pc_crew_run as r; r.pins(); import sys; sys.path.insert(0,'bench/profiles/item19/neighbour-packets'); import qualify"],
            cwd=tmp, check=True)


if __name__ == '__main__':
    pack(Path(sys.argv[1]), sys.argv[2])
