# SPDX-License-Identifier: AGPL-3.0-or-later
"""Run one prebuilt, packet-tested diagnostic in its private Mac directory."""
from pathlib import Path
from zipfile import ZipFile
import json
import os
import subprocess
import sys
import time

from seed_coupled_route_run import census, digest, require, ROOT


def run(q):
    base = ROOT/'seed_coupled_route.zip'
    require(digest(base)=='780d8e12562ff4365e35b383016889e380db121cd195060ee79e9c0ab486e7b3','route source')
    with ZipFile(base) as z:
        previous = json.loads(z.read('settings.json'))
    settings = dict(previous)
    args = [str(q/'build/hyperroute'), *previous['command'][1:]]
    pins = settings['board_pins']
    cache = Path.home()/'Library/Caches/hyperroute-item19'
    original = cache/'via-owners-v1/imports/video'
    for ext, field in [('kicad_pcb','stripped_sha256'),('dsn','dsn_sha256'),('kicad_pro','project_sha256')]:
        require(digest(original/'ab/dsns'/('video.'+ext))==pins[field],field)
    require(digest(Path(args[2]))==pins['dsn_sha256'] and json.loads((original/'scalar.json').read_bytes())==pins
            and not (original/'ab/dsns/video.kicad_dru').exists(),'export pins')
    def save(n,obj):
        with (q/n).open('x') as f:
            json.dump(obj,f,indent=2)
    host = subprocess.check_output(['sysctl','-n','machdep.cpu.brand_string','hw.logicalcpu'],text=True).splitlines()
    require(host==previous['host'],'host')
    settings.update(command=args,binary=digest(Path(args[0])),host=host,
                    linked=subprocess.check_output(['otool','-L',args[0]],text=True),
                    build_cache=(q/'build/CMakeCache.txt').read_text())
    save('settings.json',settings)
    env={k:v for k,v in os.environ.items() if not k.startswith(('HR_','DYLD_'))}
    env.update(settings['env'])
    with (q/'tests.log').open('x') as log:
        for case in ('goal','denial'):
            subprocess.run([q/'test-goal',case],cwd=q/'test'/case,env=env,stdout=log,
                           stderr=subprocess.STDOUT,check=True)
    before=census()
    save('processes-before-route.json',before)
    require(not any(p['name'] in ('hyperroute','kicad-cli','fused-router') for p in before),'Mac lane busy')
    (q/'checks').mkdir()
    with (q/'checks/video.log').open('xb') as log:
        start=time.perf_counter_ns()
        p=subprocess.Popen(args,cwd=q,env=env,stdout=log,stderr=subprocess.STDOUT)
        save('started.json',dict(pid=p.pid,parent=os.getpid(),time_ns=time.time_ns()))
        save('processes-during-route.json',census())
        code=p.wait()
        elapsed=time.perf_counter_ns()-start
    save('process.json',dict(command=args,wall_ns=elapsed,returncode=code))
    require(code==2,'route incomplete')


if __name__=='__main__':
    run(Path(sys.argv[1]).resolve())
