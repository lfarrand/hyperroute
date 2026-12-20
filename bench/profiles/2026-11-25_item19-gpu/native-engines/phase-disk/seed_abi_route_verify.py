# SPDX-License-Identifier: AGPL-3.0-or-later
"""Compare the entire Mac route and each price-gated command to pinned independent controls."""
from collections import defaultdict
from contextlib import ExitStack
from hashlib import sha256
import json
from pathlib import Path
import re
import struct
import sys
from tempfile import TemporaryDirectory
from zipfile import ZipFile

from seed_combined_wire import encode_return, decode_return
from seed_coupled_route_run import ROOT, digest
from seed_goal_handback_verify import CPU, ordered, paths, logical_report, session_hash, ledger, words
from seed_request_packing import decode, require
from seed_return_codec import pack
from seed_edge_evidence import by_window, verify_edges
from patch_frontier_evidence import decode_rows
from cold_seed_evidence import probe_rows

def verify(read):
    def record(name):
        return json.loads(read(name))
    proc=record('process.json')
    settings=record('settings.json')
    log=read('checks/video.log').decode()
    report=record('checks/video.json')
    pins=settings['board_pins']
    started=record('started.json')
    names={'hyperroute','kicad-cli','fused-router'}
    require(proc['returncode']==2 and proc['command']==settings['command'],'process')
    require(not any(p['name'] in names for p in record('before-route.json')),'preflight')
    active=[p for p in record('during-route.json') if p['name'] in names]
    require(active==[dict(pid=started['pid'],ppid=started['parent'],name='hyperroute',
                          command=' '.join(proc['command']))], 'route owner')
    require(settings['env']==dict(HR_GPU_ENGINE='metal',HR_GPU_VERIFY='1',HR_GPU_DEFER_INIT='0',
        HR_COUPLED_SEED_POLICY='1',HR_PACKED_RETURN='1',HR_SEED_NATIVE_GOAL_RECEIPT='1',
        HR_SEED_SPARSE_AUDIT='0',HR_PREFIX_CPU_CONTROL='0'), 'switches')
    require('HyperRoute GPU metal on Apple M5 Max' in log.splitlines() and
            'hr_prefix_transport synchronous CPU kernel on Apple arm64' in log.splitlines()
            and 'Radeon' not in log and 'gfx1201' not in log, 'device evidence')
    batches,consumed=map(int,re.findall(r'native GPU prices (\d+) batches, (\d+) consumed',log)[0])
    require(batches>0 and consumed>0,'live native prices')
    original=record('native-composition-pins.json')['source']
    built=record('source-pins.json')
    require(len(original)==116 and set(built)==set(original)|{'src/portable_transport.hpp','src/portable_prefix.cpp'},
            'source inventory')
    for name,pin in built.items():
        require(sha256(read('source/'+name)).hexdigest()==pin,name)
    require({k for k in original if original[k]!=built[k]}==
            {'CMakeLists.txt','src/radeon_prefix_host.cpp','src/live_queue_trace.hpp'},'transport overlay')
    image=record('image-pins.json')
    for name,pin in image.items():
        require(sha256(read('build/'+name)).hexdigest()==pin,name)
    controls=json.loads((ROOT/'seed_goal_handback_pins.json').read_bytes())
    def checked(name, stack):
        pin=controls['archive_sha256'] if name=='seed_goal_handback.zip' else controls['files'][name]
        require(digest(ROOT/name)==pin,name)
        return stack.enter_context(ZipFile(ROOT/name))
    with ExitStack() as stack:
        goal=checked('seed_goal_handback.zip',stack)
        coupled=checked('seed_coupled_route.zip',stack)
        scalar=checked('m5-seed-edge-demand.zip',stack)
        oracle=checked('m4-path-only-exit.zip',stack)
        origsettings=json.loads(coupled.read('settings.json'))
        require(settings['command'][1:]==origsettings['command'][1:] and
                pins==origsettings['board_pins'] and settings['host']==origsettings['host'] and
                report['workers']==1 and report['large_pages']['status']=='unsupported','control settings')
        raw_log=scalar.read('scalar/checks/video.log').decode()
        couplog=coupled.read('checks/video.log').decode()
        goallog=goal.read('checks/video.log').decode()
        events=ordered(log)
        require(len(events)==44820 and events==ordered(raw_log)==ordered(couplog)==ordered(goallog),
                'ordered window modes and digests')
        indexed=[s for s in events if s.startswith('hr_live_indexed ')]
        require(indexed==[s for s in oracle.read(CPU+'checks/video-0-cpu.log').decode().splitlines()
                          if s.startswith('hr_live_indexed ')],'independent scalar key digests')
        raw=read('seed_native_integration_paths.bin')
        meta=json.loads(oracle.read('original-streams.json'))
        require(raw==oracle.read(meta['pathname'])==goal.read('seed_goal_handback_paths.bin')
                and sha256(raw).hexdigest()==meta['sha256'],'every window path')
        all_paths=list(paths(raw,len(indexed),json.loads(oracle.read('summary.json'))['board_nodes']))
        with TemporaryDirectory() as temp:
            ses=Path(temp)/'video.ses'
            for fetch,stem in [(read,'checks/video'),(coupled.read,'original/video-1-cpu'),(coupled.read,'checks/video'),
                               (goal.read,'checks/video'),(scalar.read,'scalar/checks/video'),(oracle.read,CPU+'checks/video-0-cpu')]:
                require(logical_report(json.loads(fetch(stem+'.json')))==logical_report(report),stem+' report')
                ses.write_bytes(fetch(stem+'.ses'))
                require(session_hash(ses)==pins['session'],stem+' copper')
        imported=record('import.json')
        require(imported==dict(kicad='10.0.8',**pins)==json.loads(scalar.read('scalar/import.json'))
                ==json.loads(goal.read('import.json')), 'fresh import')
        prices=ledger(log,'hr_seed_native_goal_receipt_price')
        props=[r[:-1] for r in ledger(log,'hr_seed_proposal')]
        expected=[r[:-1] for r in ledger(goallog,'hr_seed_proposal')]
        require(len(prices)==24 and [p[0] for p in prices]==[p[0] for p in expected], '24 sample price journal')
        launched={w for w,began,out,quiet,*_ in prices if quiet}
        require(props==[e for e in expected if e[0] in launched] and len(launched)>0, 'launch eligibility')
        for tag in ('hr_write_journal','hr_span_gather','hr_fused_bounds','hr_checked_edge','hr_cold_seed',
                    'hr_neighbor_entry','hr_patch_batch','hr_patch_commit','hr_seed_goal','hr_goal_effects','hr_seed_empty'):
            require(ledger(log,tag)==[r for r in ledger(goallog,tag) if r[0] in launched],tag)
        spans=[list(map(int,line.split()[1:8])) for line in log.splitlines()
               if line.startswith('hr_portable_prefix_span ')]
        require([r[0] for r in spans]==[p[0] for p in props],'adapter calls')
        for w,part,mode,uploaded,returned,audited,mirror in spans:
            require(part==0 and uploaded==len(read(f'wire-{w}-0.bin'))
                    and returned==len(read(f'seed_native_integration-{w}-0.bin'))
                    and audited==0 and mirror==len(read(f'tiles-{w}-0.bin')), 'adapter transfers')
        edges=defaultdict(lambda:defaultdict(list))
        for w,at,*edge in ledger(raw_log,'hr_scalar_edge'):
            edges[w][at].append(edge)
        checked_edges=by_window(log,'hr_checked_edge')
        rows=[]
        sent=0
        for (w,began,out,quiet,tick,polls,ready,used,exit_pending),(_,n,accepted,stop) in zip(prices,expected,strict=True):
            require(quiet==int(not (began or out)) and (not began or out) and polls==(tick+63)//64
                    and (not ready or (began and ready==tick and ready%64==1)) and (not used or ready),'price journal')
            row=dict(window=w,submitted=began,outstanding_at_entry=out,quiet=quiet,pending_pops=tick,
                     polls=polls,ready_pop=ready,consumed=used,outstanding_at_exit=exit_pending,
                     proposed=0,accepted=0,goal_nodes=0,frame_bytes=0)
            if quiet:
                sent+=1
                stem=f'{w}-0'
                dense=read('tiles-'+stem+'.bin')
                for name in ('tiles-'+stem+'.bin','wire-'+stem+'.bin','tiles-'+stem+'.device','probes-'+stem+'.bin'):
                    require(read(name)==goal.read(name)==coupled.read(name),name)
                literal=coupled.read('return-'+stem+'.bin')
                code,ordinary,probes,masks=decode(literal)
                scalar_rows=decode_rows(words(scalar.read(f'scalar/patch-{stem}.oracle')))
                scalar_probes=probe_rows(scalar.read(f'scalar/patch-{stem}.probes'))
                require((n,stop)==(len(ordinary),code) and ordinary[:accepted]==scalar_rows[:accepted]
                        and probes[:accepted]==scalar_probes[:accepted],'retired scalar prefix')
                verify_edges(ordinary,masks,accepted,edges[w],checked_edges[w])
                grid=words(dense[:120])
                device=read('tiles-'+stem+'.device')
                probes_raw=read('probes-'+stem+'.bin')
                body=encode_return(device,probes_raw,pack(masks),grid)
                frame=read('seed_native_integration-'+stem+'.bin')
                length,serial,flags,path=struct.unpack_from('<4I',frame)
                goal_record=goal.read('return-'+stem+'.bin')[len(literal):]
                require((length*4,serial,flags)==(len(frame),sent,3) and frame[16:]==body+goal_record and
                        path==(len(goal_record)//4-3 if goal_record else 0) and
                        decode_return(body,grid)==(device,probes_raw,pack(masks)), 'sparse frame')
                row.update(proposed=n,accepted=accepted,stop=stop,goal_nodes=path,frame_bytes=len(frame))
            rows.append(row)
        negotiation=sum(p['seconds'] for p in report['phases'] if p['phase'].startswith('negotiate '))
        chance,=(p['seconds'] for p in report['phases'] if p['phase']=='second chance')
        return dict(windows=len(indexed),successes=sum(bool(p) for p in all_paths),path_sha256=meta['sha256'],
                    searches=report['searches'],expansions=report['expansions'],native_price_batches=batches,
                    native_price_consumed=consumed,commands=len(launched),host_rows=sum(r['accepted'] for r in rows),
                    checked_edges=sum(len(v) for v in checked_edges.values()),frame_bytes=sum(r['frame_bytes'] for r in rows),
                    negotiation_s=negotiation,second_chance_s=chance,phase_sum_s=negotiation+chance,
                    router_s=report['seconds'],whole_s=proc['wall_ns']/1e9,price_windows=rows,fresh_import=imported)

if __name__=='__main__':
    q=Path(sys.argv[1])
    if q.is_dir():
        result=verify(lambda name:(q/name).read_bytes())
    else:
        with ZipFile(q) as z:
            members=json.loads(z.read('members.json'))
            require(sorted(z.namelist())==sorted([*members,'members.json']),'archive inventory')
            for name,pin in members.items():
                require(sha256(z.read(name)).hexdigest()==pin,name)
            result=verify(z.read)
    print(json.dumps(result,indent=2))
