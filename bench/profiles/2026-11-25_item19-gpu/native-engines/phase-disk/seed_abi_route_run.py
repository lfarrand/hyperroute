# SPDX-License-Identifier: AGPL-3.0-or-later
"""Run the one combined first-seed diagnostic on the Mac."""
import json
import os
from pathlib import Path
import subprocess
import sys
import time
from zipfile import ZipFile

from seed_coupled_route_run import ROOT, census, digest, require

def run(q, cache):
    def save(name, value):
        with (q/name).open('x') as out:
            json.dump(value,out,indent=2)
    with ZipFile(ROOT/'seed_coupled_route.zip') as z:
        require(digest(ROOT/'seed_coupled_route.zip')=='780d8e12562ff4365e35b383016889e380db121cd195060ee79e9c0ab486e7b3','control pin')
        settings=json.loads(z.read('settings.json'))
    host=subprocess.check_output(['sysctl','-n','machdep.cpu.brand_string','hw.logicalcpu'],text=True).splitlines()
    require(host==settings['host'],'Mac host')
    cmd=[str(q/'build/hyperroute'),*settings['command'][1:]]
    pins=settings['board_pins']
    gold=cache/'via-owners-v1/imports/video'
    for ext,key in [('dsn','dsn_sha256'),('kicad_pro','project_sha256'),('kicad_pcb','stripped_sha256')]:
        require(digest(gold/'ab/dsns'/('video.'+ext))==pins[key],key)
    require(json.loads((gold/'scalar.json').read_bytes())==pins and digest(Path(cmd[2]))==pins['dsn_sha256']
            and not (gold/'ab/dsns/video.kicad_dru').exists(),'board')
    config=dict(HR_GPU_ENGINE='metal',HR_GPU_VERIFY='1',HR_GPU_DEFER_INIT='0',HR_COUPLED_SEED_POLICY='1',
                HR_PACKED_RETURN='1',HR_SEED_NATIVE_GOAL_RECEIPT='1',HR_SEED_SPARSE_AUDIT='0',HR_PREFIX_CPU_CONTROL='0')
    env={k:v for k,v in os.environ.items() if not k.startswith(('HR_','DYLD_'))}
    env.update(config)
    for name,pin in json.loads((q/'image-pins.json').read_bytes()).items():
        require(digest(q/'build'/name)==pin,name)
    save('settings.json',dict(command=cmd,env=config,host=host,board_pins=pins,price_engine='Apple Metal',
                             prefix_transport='synchronous CPU',owner_field='Apple Metal'))
    before=census()
    save('before-route.json',before)
    require(not any(p['name'] in ('hyperroute','kicad-cli','fused-router') for p in before),'Mac lane busy')
    (q/'checks').mkdir()
    with (q/'checks/video.log').open('xb') as log:
        start=time.monotonic_ns()
        p=subprocess.Popen(cmd,cwd=q,env=env,stdout=log,stderr=subprocess.STDOUT)
        save('started.json',dict(pid=p.pid,parent=os.getpid(),time_ns=time.time_ns()))
        save('during-route.json',census())
        code=p.wait()
        elapsed=time.monotonic_ns()-start
    save('process.json',dict(returncode=code,wall_ns=elapsed,command=cmd))
    require(code==2,'incomplete video route')

if __name__=='__main__':
    run(Path(sys.argv[1]).resolve(),Path(sys.argv[2]).resolve())
