# SPDX-License-Identifier: AGPL-3.0-or-later
"""Build a scalar Mac observer from the archived matching Mac route, or run/import it once."""
import json
from pathlib import Path
import subprocess
import sys
from zipfile import ZipFile

from seed_adaptive_crossing_run import BASE, PIN, CACHE, ROOT, digest, idle, require, route, save
from seed_negotiation_snapshot_patch import patch


def build(q):
    q.mkdir(exist_ok=False)
    require(digest(ROOT / BASE) == PIN, 'Mac scalar source pin')
    with ZipFile(ROOT / BASE) as z:
        pins = json.loads(z.read('scalar/settings.json'))['pins']
        for name, sha in pins.items():
            if name.startswith('scalar/source/'):
                dest = q / name.removeprefix('scalar/')
                dest.parent.mkdir(parents=True, exist_ok=True)
                dest.write_bytes(z.read(name))
                require(digest(dest) == sha, name)
    src = q/'source'
    patch(src)
    n = src/'src/router_negotiate.cpp'
    old = '    auto& out = snapshot_log();'
    contents = n.read_text()
    require(contents.count(old) == 1, old)
    n.write_text(contents.replace(old, '#include "seed_negotiation_values_capture.hpp"\n'+old))
    h = 'seed_negotiation_values_capture.hpp'
    (src/'src'/h).write_bytes((ROOT/h).read_bytes())
    configure = ['cmake','-S',str(src),'-B',str(q/'build'),'-DCMAKE_BUILD_TYPE=Release',
                 '-DKR_BUILD_TESTS=OFF','-DHR_OWNER_FIELD=ON','-DKR_NATIVE_GPU=OFF','-DHR_OWNER_METAL=OFF']
    for cmd, log in [(configure,'configure.log'),(['cmake','--build',str(q/'build'),'-j','8'],'build.log')]:
        with (q/log).open('x') as out:
            subprocess.run(cmd, stdout=out, stderr=subprocess.STDOUT, check=True)
    save(q/'build.json',dict(base=PIN, command=configure, binary=digest(q/'build/hyperroute'),
         compiler=subprocess.check_output(['c++','--version'],text=True), modified={
             p.name:digest(p) for p in (n,src/'src'/h,src/'src/router_search.cpp',src/'src/router_internal.hpp')}))


if __name__ == '__main__':
    op, dest = sys.argv[1:]
    q = Path(dest).resolve()
    if op == 'build':
        build(q)
    elif op == 'route':
        route(q)
    elif op == 'import':
        idle(q,'before-import.json')
        python = '/Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3'
        subprocess.run([python,'-B',ROOT/'seed_coupled_route_import.py',q,CACHE],check=True)
    else:
        raise ValueError(op)
