# SPDX-License-Identifier: AGPL-3.0-or-later
"""Run one new distance on the Mac or import its completed session."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

HERE = Path(__file__).resolve().parent
CACHE = Path.home() / 'Library/Caches/hyperroute-item19'
GOLD = CACHE / 'via-owners-v1/imports/video'
SOURCE_PIN = 'c2c5b80039306317906a87563f92cf4899df99723ef57e226caa4aadc8167f66'
RULES = ['--edge-clearance-um','10.0','--min-clearance-um','100.0','--hole-clearance-um','0.0','--hole-to-hole-um','250.0']


def digest(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()


def save(p, obj):
    with p.open('x') as f:
        json.dump(obj, f, indent=2)
        f.write('\n')


def idle():
    raw = subprocess.check_output(['ps','-axww','-o','pid=,ppid=,ucomm=,args='],text=True)
    procs = [x.strip().split(None,3) for x in raw.splitlines()]
    rows = [r for r in procs if len(r)==4 and int(r[0])!=os.getpid() and (
        r[2] in ('hyperroute','fused-router','kicad-cli','kr_tests') or
        (('python' in r[2].lower() or r[2] in ('bash','sh','zsh','pwsh')) and
         any(s in r[3] for s in ('seed_versioned_crew_run.py','/kicad_roundtrip.py','/bench.py','/ab_bench.py','/seed_adaptive_crossing_run.py')) and ' -c ' not in r[3]))]
    if rows:
        raise RuntimeError(f'Mac lane occupied: {rows}')
    return dict(matches=rows, pid=os.getpid())


def pins():
    board = json.loads((GOLD/'scalar.json').read_bytes())
    meta = json.loads((CACHE/'inputs/input-manifest.json').read_bytes())['boards']['video']
    inputs = GOLD/'ab/dsns'
    for ext,key in [('dsn','dsn_sha256'),('kicad_pro','project_sha256'),('kicad_pcb','stripped_sha256')]:
        assert digest(inputs/('video.'+ext))==board[key]
    assert board['dsn_sha256']=='24b73ce27ab69e0894a2ab4c74e01bb54c53807b32fe9ed79a9e58d475647471'
    assert board['project_sha256']=='5a0732032ea014e4885511256e165f55191a4d13d00b77a47a590390f0c7b140'
    assert board['stripped_sha256']=='448259888f11c68bea74f268f6599039aabe136ae60b1f9403c0cc306232a149'
    assert board['rules_sha256'] is None and not (inputs/'video.kicad_dru').exists()
    assert meta['project_rules']==RULES and meta['dsn_sha256']==board['dsn_sha256']
    assert digest(HERE/'seed_versioned_crew_source.zip')==SOURCE_PIN
    return board,meta


def route(q, dist):
    before = idle()
    board,_ = pins()
    arm = q/f'd{dist}'
    if arm.exists(): raise FileExistsError(arm)
    for n,h in json.loads((q/'source-pins.json').read_bytes()).items():
        assert digest(q/'source'/n)==h,n
    exe = q/'build/hyperroute'
    cmd = [str(exe),'--input',str(GOLD/'ab/dsns/video.dsn'),'--output','video.ses','--report','video.json',
           '--threads','2','--speculate','2','--profile-residual','--large-pages',*RULES]
    env = {k:v for k,v in os.environ.items() if not k.startswith(('HR_','DYLD_'))}
    specific = dict(HR_CREW_ISSUE_DISTANCE=str(dist),HR_GPU_ENGINE='cpu')
    arm.mkdir()
    save(arm/'settings.json',dict(before=before, command=cmd, env=specific, board=board, binary=digest(exe),
         host=subprocess.check_output(['sysctl','-n','machdep.cpu.brand_string','hw.logicalcpu'],text=True).splitlines(),
         linked=subprocess.check_output(['otool','-L',exe],text=True),source=SOURCE_PIN))
    with (arm/'video.log').open('xb') as f:
        p=subprocess.Popen(cmd,cwd=arm,env=dict(env,**specific),stdout=f,stderr=subprocess.STDOUT)
        save(arm/'started.json',dict(pid=p.pid,parent=os.getpid()))
        code=p.wait()
    save(arm/'process.json',dict(returncode=code))
    assert code==2


def check_import(q, dist):
    before = idle()
    board,meta = pins()
    arm = q/f'd{dist}'
    assert json.loads((arm/'process.json').read_bytes())['returncode']==2 and not (arm/'import.json').exists()
    sys.path.insert(0,str(HERE.parents[1]/'neighbour-packets'))
    from qualify import qualify,kicad
    version = subprocess.check_output(['kicad-cli','version'],text=True).strip()
    assert version == kicad._pcbnew().Version() == '10.0.8'
    with TemporaryDirectory() as tmp:
        row = qualify(GOLD,arm,'video','video',meta,Path(tmp))
    assert row==board
    save(arm/'import.json',dict(kicad=version, before=before, **row))


if __name__=='__main__':
    action,root,distance=sys.argv[1:]
    assert distance in ('2','14')
    {'route':route,'import':check_import}[action](Path(root).resolve(),int(distance))
