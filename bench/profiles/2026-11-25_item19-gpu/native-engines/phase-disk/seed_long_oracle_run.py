# SPDX-License-Identifier: AGPL-3.0-or-later
"""Build and run the two-window scalar observer in a fresh private directory."""
import json
import os
from pathlib import Path
import subprocess
import sys
import time
from zipfile import ZipFile

from seed_coupled_route_run import ROOT, census, digest
from seed_coupled_long_prefix import PINS
from seed_request_packing import require


def instrument(source):
    start = source.index('    const bool sampled = ordinal==')
    end = source.index('\n', start)
    source = source[:start] + '''    const int last = ordinal == 20068 ? 1037 : ordinal == 20830 ? 1350 : 0;
    const bool sampled = last != 0;''' + source[end:]
    edits = [
        ('at<=1024', 'at<=last'),
        ('if (!std::isfinite(hn) || (nrec.flags & kFlagExpanded)) continue;',
         '''if (sampled && cx.expansions - e_start == last - 1)
            std::fprintf(stderr, "hr_long_raw %u %d %llu %d %d\\n", ordinal, last,
                         static_cast<unsigned long long>(top), int(std::isfinite(hn)), int((nrec.flags & kFlagExpanded) != 0));
        if (!std::isfinite(hn) || (nrec.flags & kFlagExpanded)) continue;'''),
        ('recording = part==0;', '''recording = part==0;
        if (recording) std::fprintf(stderr, "hr_long_goal %u %d %d %d %d %d %d\\n",
                                   ordinal, at, n, l, x, y, int((nrec.flags & kFlagGoal) != 0));'''),
        ('if (corr_on &&\n                        corr_arr',
         '''if (recording && at == last)
                        std::fprintf(stderr, "hr_long_neighbor %u %d %d %d %d %d\\n", ordinal, at, n, d, xx, yy);
                    if (corr_on &&
                        corr_arr'''),
    ]
    for before, after in edits:
        require(source.count(before) == 1, before)
        source = source.replace(before, after)
    return source


def run(q, cache):
    q.mkdir(exist_ok=False)
    def save(name, value):
        with (q/name).open('x') as out:
            json.dump(value, out, indent=2)

    def idle(name):
        procs = census()
        save(name, procs)
        require(not any(p['name'] in ('hyperroute','kicad-cli','fused-router') for p in procs),
                'another route/import')
    idle('before-build.json')
    for archive, pin in PINS.items():
        require(digest(ROOT/archive) == pin, archive)
    with ZipFile(ROOT/'m5-seed-edge-demand.zip') as z:
        settings = json.loads(z.read('scalar/settings.json'))
        src = q/'source'
        for name in z.namelist():
            if name.startswith('scalar/source/') and not name.endswith('/'):
                path = src/name.removeprefix('scalar/source/')
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(z.read(name))
                require(digest(path) == settings['pins'][name], name)
        args = json.loads(z.read('scalar/process.json'))['command'][1:]
    router = src/'src/router_search.cpp'
    router.write_text(instrument(router.read_text()))
    meta = json.loads((cache/'inputs/input-manifest.json').read_bytes())['boards']['video']
    gold = cache/'via-owners-v1/imports/video'
    pins = json.loads((gold/'scalar.json').read_bytes())
    for ext, field in [('kicad_pcb','stripped_sha256'),('dsn','dsn_sha256'),('kicad_pro','project_sha256')]:
        require(digest(gold/'ab/dsns'/('video.'+ext)) == pins[field], field)
    require(digest(Path(args[1])) == pins['dsn_sha256'] == settings['dsn'] == meta['dsn_sha256'] and
            pins['rules_sha256'] is None and not (gold/'ab/dsns/video.kicad_dru').exists(), 'export pins')
    require(args[2:] == ['--output','checks/video.ses','--report','checks/video.json','--threads','1',
                         '--large-pages',*meta['project_rules']], 'route options')
    config = ['cmake','-S',src,'-B',q/'build','-DCMAKE_BUILD_TYPE=Release','-DKR_BUILD_TESTS=OFF',
              '-DCMAKE_EXPORT_COMPILE_COMMANDS=ON','-DHR_OWNER_FIELD=ON','-DKR_NATIVE_GPU=OFF','-DHR_OWNER_METAL=OFF']
    for cmd, log in [(config, 'configure.log'), (['cmake','--build',q/'build','--target','hyperroute','-j','8'], 'build.log')]:
        with (q/log).open('x') as out:
            subprocess.run(cmd, check=True, stdout=out, stderr=subprocess.STDOUT)
    exe = q/'build/hyperroute'
    cmd = [str(exe), *args]
    env = {k:v for k,v in os.environ.items() if not k.startswith(('HR_', 'DYLD_'))}
    save('settings.json', dict(command=cmd, env={}, board_pins=pins, binary=digest(exe),
         config=list(map(str,config)), source_sha256=digest(router), source_archive=PINS,
         compiler=subprocess.check_output(['c++','--version'],text=True),
         linked=subprocess.check_output(['otool','-L',exe],text=True),
         host=subprocess.check_output(['sysctl','-n','machdep.cpu.brand_string','hw.logicalcpu'],text=True).splitlines()))
    idle('before-route.json')
    (q/'checks').mkdir()
    with (q/'checks/video.log').open('xb') as log:
        start = time.perf_counter_ns()
        p = subprocess.Popen(cmd, cwd=q, env=env, stdout=log, stderr=subprocess.STDOUT)
        save('started.json',dict(pid=p.pid,parent=os.getpid(),time_ns=time.time_ns()))
        save('during-route.json',census())
        code = p.wait()
    save('process.json',dict(command=cmd, returncode=code, wall_ns=time.perf_counter_ns()-start))
    require(code == 2, 'route incomplete')


if __name__ == '__main__':
    run(Path(sys.argv[1]).resolve(),Path(sys.argv[2]).resolve())
