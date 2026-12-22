# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check the filed window oracle against independent scalar, handoff and rekey records."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
from tempfile import TemporaryDirectory
from zipfile import ZipFile

from seed_adaptive_crossing_replay import replay
from seed_adaptive_crossing_run import BASE, PIN, ROOT, instrument
from seed_goal_handback_verify import CPU, CONTROLS, logical_report, ordered, paths, require, session_hash

ARCHIVE=ROOT/'seed_adaptive_crossing.zip'
RESULT=ROOT/'seed_adaptive_crossing.json'
REKEY='m4-live-rekey-fields.zip'
HANDOFF='m4-frontier-handoff.zip'
INDEPENDENT='m4-path-only-exit.zip'


def digest(raw):
    return sha256(raw).hexdigest()


def verify(read):
    for name,pin in [(BASE,PIN),(REKEY,'48bae840dbd0f5bb4d6e194fbe06b3a902ac34e892ffffc123186115e95a955a'),
                     (HANDOFF,'994bbb5d91e32200b490805b08c47285382654c024fc2f906bd0051face2d341'),
                     (INDEPENDENT,CONTROLS[INDEPENDENT])]:
        require(digest((ROOT/name).read_bytes())==pin,name)
    def record(name):
        return json.loads(read(name))

    with ZipFile(ROOT/BASE) as scalar, ZipFile(ROOT/INDEPENDENT) as cpu, ZipFile(ROOT/REKEY) as fields:
        build=record('build.json')
        basepins=json.loads(scalar.read('scalar/settings.json'))['pins']
        pins={name.removeprefix('scalar/source/'):pin for name,pin in basepins.items()
              if name.startswith('scalar/source/')}
        search='src/router_search.cpp'
        header='src/seed_adaptive_crossing.hpp'
        require(digest(scalar.read('scalar/source/'+search))==pins[search],'base search pin')
        pins[search]=digest(instrument(scalar.read('scalar/source/'+search).decode()).encode())
        pins[header]=digest((ROOT/Path(header).name).read_bytes())
        require(pins==record('actual-source-pins.json') and pins[search]==build['source']
                and pins[header]==build['header'] and digest(read('build/hyperroute'))==build['binary']
                and build['base']==PIN,'actual source and executable pins')
        require(all(flag in build['config'] for flag in
                    ['-DHR_OWNER_FIELD=ON','-DKR_NATIVE_GPU=OFF','-DHR_OWNER_METAL=OFF']),'scalar build')
        original=json.loads(scalar.read('scalar/process.json'))
        proc=record('process.json')
        require(proc['returncode']==original['returncode']==2 and proc['command'][1:]==original['command'][1:],
                'complete route and options')
        start=record('started.json')
        names={'hyperroute','kicad-cli','fused-router'}
        def active(name):
            return [p for p in record(name) if p['name'] in names]
        require(not active('before-route.json') and not active('before-import.json') and
                active('during-route.json')==[dict(name='hyperroute',pid=start['pid'],ppid=start['parent'],
                                              command=' '.join(proc['command']))],'Mac lane')
        log=ordered(read('checks/video.log').decode())
        require(len(log)==44820 and log==ordered(scalar.read('scalar/checks/video.log').decode()),'all modes and digests')
        indexed=[s for s in log if s.startswith('hr_live_indexed ')]
        ref=cpu.read(CPU+'checks/video-0-cpu.log').decode().splitlines()
        require(indexed==[s for s in ref if s.startswith('hr_live_indexed ')],'independent window stream')
        accepted=read('accepted')
        require(indexed[19903]=='hr_live_indexed 331 0 0 3444 1180 231884 '+digest(accepted) and
                len(accepted)==231884*8,'target stream')
        modes=[s for s in log if s.startswith('hr_window_mode')]
        require(modes[19903].split('\t')[1:] ==
                ['second chance','4 1 0 0 1 0 0 1 1 8192 122880 0 100812 0 122880 0 100812'],'stage counts')
        raw=cpu.read(json.loads(cpu.read('original-streams.json'))['pathname'])
        pp=list(paths(raw,len(indexed),3445*1181*4))
        require(read('exit')[12:]==pp[19903], 'independent exit path')
        report=record('checks/video.json')
        imported=record('import.json')
        with TemporaryDirectory() as tmp:
            dest=Path(tmp)/'video.ses'
            for fetch,stem in [(read,'checks/video'),(scalar.read,'scalar/checks/video'),(cpu.read,CPU+'checks/video-0-cpu')]:
                require(logical_report(json.loads(fetch(stem+'.json')))==logical_report(report),stem+' logical report')
                dest.write_bytes(fetch(stem+'.ses'))
                require(session_hash(dest)==imported['session'],stem+' copper')
        require(imported==json.loads(scalar.read('scalar/import.json')) and imported['new_violations']==0,'fresh import')
        result=replay(read,fields)
    with ZipFile(ROOT/HANDOFF) as handoff:
        original=handoff.read('checks/video-0-metal.log').decode().splitlines()
        wanted='hr_frontier_handoff 19903 4 14040 58 5847 14124188751074847513'
        require(original.count(wanted)==1 and int.from_bytes(accepted[8192*8:8193*8],'little')==
                int(wanted.split()[-1]),'independent checkpoint')
    return dict(**result,windows=len(indexed),expansions=report['expansions'],searches=report['searches'],
                accepted_sha256=digest(accepted),suffix_sha256=digest(accepted[8192*8:]),
                session=imported['session'],kicad=imported['kicad'],score=imported['score'],
                copper=imported['copper'],new_violations=imported['new_violations'])


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--archive',type=Path,default=ARCHIVE)
    parser.add_argument('--check',action='store_true',help='compare with the filed result')
    args=parser.parse_args()
    with ZipFile(args.archive) as z:
        result=verify(z.read)
    if args.check:
        require(result==json.loads(RESULT.read_bytes()),'filed results')
        print('Adaptive crossing replay, board report, window stream and imported copper match.')
    else:
        print(json.dumps(result,indent=2))
