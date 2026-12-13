# SPDX-License-Identifier: AGPL-3.0-or-later
"""Build the pinned portable diagnostic, run one video job, and keep its process journal."""
from hashlib import sha256
import json
import os
from pathlib import Path
import subprocess
import sys
import time
from zipfile import ZipFile

from seed_coupled_policy_replay import prepare, ROOT
from seed_request_packing import require


def digest(path):
    return sha256(path.read_bytes()).hexdigest()


def census():
    raw = subprocess.check_output(['ps', '-axww', '-o', 'pid=,ppid=,ucomm=,args='], text=True)
    processes = {}
    for line in raw.splitlines():
        parts = line.strip().split(None, 3)
        if len(parts) == 4:
            pid, parent, name, command = parts
            processes[int(pid)] = int(parent), name, command
    seeds = [p for p, (_, name, cmd) in processes.items()
             if name in ('hyperroute', 'kicad-cli', 'fused-router') or
             ('hyperroute-item19' in cmd and name.lower().startswith('python'))]
    interesting = set()
    for pid in [*seeds, os.getpid()]:
        while pid in processes and pid not in interesting:
            interesting.add(pid)
            pid = processes[pid][0]
    # Retain relevant commands and the executable names of unrelated ancestors.
    return [dict(pid=p, ppid=processes[p][0], name=processes[p][1],
                 **({'command': processes[p][2]} if p in seeds else {}))
            for p in sorted(interesting)]


def run(q, cache):
    q.mkdir(exist_ok=False)
    def save(name, value):
        with (q/name).open('x') as f:
            json.dump(value, f, indent=2)

    def idle(name):
        procs = census()
        save(name, procs)
        require(not any(p['name'] in ('hyperroute', 'kicad-cli', 'fused-router') for p in procs),
                'existing local route/import')

    idle('processes-before-build.json')
    with ZipFile(ROOT/'m5-seed-edge-demand.zip') as prev:
        settings = json.loads(prev.read('full/settings.json'))
        args = json.loads(prev.read('full/process.json'))['command'][1:]
    with ZipFile(ROOT/'seed_request_packing.zip') as base:
        for n in ('original/video-1-cpu.ses', 'original/video-1-cpu.json'):
            base.extract(n, q)
    meta = json.loads((cache/'inputs/input-manifest.json').read_bytes())['boards']['video']
    gold = cache/'via-owners-v1/imports/video'
    original = json.loads((gold/'scalar.json').read_bytes())
    require(settings['env'] == {} and args[0] == '--input' and args[2:] == [
            '--output', 'checks/video.ses', '--report', 'checks/video.json',
            '--threads', '1', '--large-pages', *meta['project_rules']], 'control settings')
    require(digest(Path(args[1])) == settings['dsn'] == meta['dsn_sha256'] == original['dsn_sha256'],
            'input DSN pin')
    for ext, pin in [('dsn', 'dsn_sha256'), ('kicad_pro', 'project_sha256'), ('kicad_pcb', 'stripped_sha256')]:
        require(digest(gold/'ab/dsns'/('video.'+ext)) == original[pin], pin)
    require(original['rules_sha256'] is None and not (gold/'ab/dsns/video.kicad_dru').exists(), 'rule pin')
    prepare(q, build=True)
    exe = q/'build/hyperroute'
    cmd = [str(exe), *args]
    env = {k:v for k,v in os.environ.items() if not k.startswith(('HR_', 'DYLD_'))}
    env['HR_COUPLED_SEED_POLICY'] = '1'
    save('settings.json', dict(command=cmd, env={'HR_COUPLED_SEED_POLICY':'1'},
         board_pins=original, binary=digest(exe), host=subprocess.check_output(
             ['sysctl','-n','machdep.cpu.brand_string','hw.logicalcpu'],text=True).splitlines(),
         linked=subprocess.check_output(['otool','-L',exe], text=True),
         build_cache=(q/'build/CMakeCache.txt').read_text()))
    idle('processes-before-route.json')
    (q/'checks').mkdir()
    with (q/'checks/video.log').open('xb') as log:
        start = time.perf_counter_ns()
        p = subprocess.Popen(cmd, cwd=q, env=env, stdout=log, stderr=subprocess.STDOUT)
        save('started.json', dict(pid=p.pid, parent=os.getpid(), time_ns=time.time_ns()))
        save('processes-during-route.json', census())
        code = p.wait()
        elapsed = time.perf_counter_ns()-start
    save('process.json', dict(command=cmd, wall_ns=elapsed, returncode=code))
    require(code == 2, 'expected completed route with unrouted connections')


if __name__ == '__main__':
    run(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve())
