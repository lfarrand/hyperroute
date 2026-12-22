# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check full-directory captures against saved independent scalar traces and selection."""
from collections import defaultdict
import csv
from hashlib import sha256
import json
from pathlib import Path
import sys
from zipfile import ZipFile

from cold_seed_evidence import probe_rows, sample
from corner_batch_bound import as_csv
from direct_refill_evidence import ROOT, ledger, words
from patch_frontier_evidence import decode_rows
from seed_edge_evidence import by_window, check_snapshot, verify_edges
from seed_queue_codec import seed_queue, truncate, U32
from seed_request_packing import decode, require, verify_route
from seed_tile_use import predicted_tiles


def audit(read):
    log = read('checks/video.log').decode()
    pins = json.loads((ROOT/'seed_coupled_policy_pins.json').read_bytes())
    for name, expected in pins['files'].items():
        require(sha256((ROOT/name).read_bytes()).hexdigest() == expected, name)
    for name, expected in pins['patched'].items():
        require(sha256(read('source/'+name)).hexdigest() == expected, name)
    with ZipFile(ROOT/'seed_request_packing.zip') as base:
        modified = {'source/'+name for name in pins['patched']}
        for name in base.namelist():
            if name.startswith(('source/', 'original/')) and not name.endswith('/') and name not in modified:
                require(read(name)==base.read(name), name)
    backend = read('source/src/radeon_prefix_host.cpp')
    require(b'static Run load() { return portable_run; }' in backend and
            b'#include "prefix_search.hip.hpp"' in read('source/src/portable_run.hpp'), 'portable backend')
    settings = json.loads(read('settings.json'))
    require(sha256(read('build/hyperroute')).hexdigest() == settings['binary'], 'router image')
    require(settings['env'] == {'HR_COUPLED_SEED_POLICY':'1'} and settings['host'][0] == 'Apple M5 Max',
            'runtime settings')
    started = json.loads(read('started.json'))
    active = [p for p in json.loads(read('processes-during-route.json')) if p['name']=='hyperroute']
    require(len(active)==1 and (active[0]['pid'], active[0]['ppid']) == (started['pid'], started['parent'])
            and active[0]['command']==' '.join(settings['command']), 'route ancestry')
    choices = [r for r in csv.DictReader((ROOT/'seed_coupled_policy_windows.csv').read_text().splitlines())
               if r['policy']=='selected']
    proposals = ledger(log, 'hr_seed_proposal')
    seeds = ledger(log, 'hr_cold_seed')
    entries = ledger(log, 'hr_neighbor_entry')
    batches = ledger(log, 'hr_patch_batch')
    commits = by_window(log, 'hr_patch_commit')
    checks = by_window(log, 'hr_checked_edge')
    rows_out = []
    with ZipFile(ROOT/'m5-seed-edge-demand.zip') as prev:
        clocks = verify_route(read, prev.read)
        control = ledger(prev.read('full/checks/video.log').decode(), 'hr_seed_proposal')
        scalar = defaultdict(lambda: defaultdict(list))
        for w, at, *edge in ledger(prev.read('scalar/checks/video.log').decode(), 'hr_scalar_edge'):
            scalar[w][at].append(edge)
        for case, choice, prop, seed, entry, batch, old in zip(
                sample(), choices, proposals, seeds, entries, batches, control, strict=True):
            w, proposed, retired, stop, ns = prop
            require(w == int(choice['window']) == case['window'] == old[0] and choice['phase']==case['phase'],
                    'sample order')
            stem = f'{w}-0'
            dense = read(f'tiles-{stem}.bin')
            raw = words(dense)
            expected_keys = truncate(*seed_queue(prev.read(f'full/tiles-{stem}.bin')), 128)
            keys, floor = seed_queue(dense)
            require((keys, floor)==expected_keys and len(keys)==int(choice['kept']) and
                    floor==(int(choice['floor']) if choice['floor'] else None), 'live keys or floor')
            n = raw[15]//8
            offset = 30 + 2*len(keys) + 72 + 8*raw[5] + 3*raw[25] + (2*raw[20]+1)**2
            selected = predicted_tiles(raw[3],raw[4],[(k&U32,k>>32) for k in keys],81,int(choice['reach']))
            require(n==81 and list(raw[offset:offset+n])==sorted(selected) and
                    seed[0]==w and seed[1]==len(keys) and seed[3:]==[81,int(floor is not None)], 'live directory')
            require(entry==[w,0,1,proposed] and batch[:4]==[w,0,retired,stop], 'host cuts')
            status, rows, probes, masks = decode(read(f'return-{stem}.bin'))
            device = words(read(f'tiles-{stem}.device'))
            require(device[:2]==(proposed,stop) and status==stop and len(rows)==proposed and
                    rows==decode_rows(device[2:]) and probes==probe_rows(read(f'probes-{stem}.bin')), 'proposal')
            oracle = decode_rows(words(prev.read(f'scalar/patch-{stem}.oracle')))
            oracle_probes = probe_rows(prev.read(f'scalar/patch-{stem}.probes'))
            require(rows[:retired]==oracle[:retired] and probes[:retired]==oracle_probes[:retired], 'scalar rows')
            check_snapshot(dense,rows,read(f'audit-{stem}.bin'))
            checked = checks.pop(w,[])
            terminal, total = verify_edges(rows,masks,retired,scalar[w],checked)
            expected = [[0,i+1,(r[1]<<32)|r[0],r[2],r[4],len(probes[i])] for i,r in enumerate(rows[:retired])]
            require(commits.pop(w,[])==expected and retired<=int(choice['ceiling']), 'ordered retirement')
            rows_out.append(dict(phase=case['phase'],split=choice['split'],window=w,tiles=n,keys=len(keys),
                                 reach=choice['reach'],floor=floor,control_retired=old[2],ceiling=int(choice['ceiling']),
                                 proposed=proposed,retired=retired,discarded=proposed-retired,kernel_stop=stop,
                                 offers=sum(row[2] for row in rows[:retired]),probes=sum(map(len,probes[:retired])),
                                 preflight_edges=total,terminal_edges=terminal,
                                 denied_at=checked[-1][0] if retired<proposed else None,
                                 denied_node=checked[-1][1] if retired<proposed else None,
                                 denied_direction=checked[-1][2] if retired<proposed else None,
                                 host_validation_ns=ns))
    require(not commits and not checks and len(rows_out)==24, 'extra or missing sample')
    return rows_out, clocks


if __name__ == '__main__':
    path = Path(sys.argv[1])
    if path.is_dir():
        rows, clocks = audit(lambda n:(path/n).read_bytes())
    else:
        with ZipFile(path) as z:
            rows, clocks = audit(z.read)
    print(as_csv(rows), end='')
    print(json.dumps(clocks), file=sys.stderr)
