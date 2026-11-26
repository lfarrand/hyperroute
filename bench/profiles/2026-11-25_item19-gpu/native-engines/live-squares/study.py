# SPDX-License-Identifier: AGPL-3.0-or-later
"""Interleave live predictive square pricing with scalar fallback on the identical video route."""
import argparse
import hashlib
import json
import math
import os
import re
from pathlib import Path
import struct
import subprocess
import sys
import time
from zipfile import ZipFile

BUILDS = (161, 530, 540, 560, 1121, 1164)
ORDER = ('audit', 'control-1', 'gpu-1', 'gpu-2', 'control-2', 'control-3', 'gpu-3')


def read(path):
    return json.loads(path.read_bytes())


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def demands(archive):
    result = {}
    with ZipFile(archive) as z:
        for b in BUILDS:
            raw = z.read(f'captures/build-{b}.bin')
            digest, count = 14695981039346656037, 0
            for row in struct.iter_unpack('<54I', raw[44:]):
                for word in (row[0], row[1], row[2], row[5]):
                    digest = ((digest ^ word) * 1099511628211) & ((1 << 64) - 1)
                count += 1
            result[b] = (count, digest)
    return result


def observations(log, reference, mode, clock=True, engine=None):
    records, submissions, spans = {}, {b: [] for b in BUILDS}, {}
    device_times, poll_totals = {}, {}
    for line in log.splitlines():
        if not line.startswith(('square_build ', 'square_submit ', 'square_span ', 'square_device ', 'square_poll ')):
            continue
        kind, *fields = line.split()
        if kind == 'square_device':
            b, at = map(int,fields[:2])
            values = list(map(float,fields[2:]))
            if (len(values) != 3 or not all(math.isfinite(v) for v in values) or
                    (engine != 'hip' and min(values) < 0) or (b,at) in device_times):
                raise ValueError(f'invalid device interval: {line}')
            device_times[b,at]=dict(zip(('upload_ms','compute_ms','download_ms'),values))
            continue
        b, *values = map(int, fields)
        if b not in reference or min(values) < 0:
            raise ValueError(f'invalid square record: {line}')
        if kind == 'square_build':
            n, first, queued, late, hit, tail, polls, checked, digest = values
            if b in records or n != reference[b][0] or first+queued+late+hit != n:
                raise ValueError(f'demand counters differ in {b}')
            if mode == 'audit' and digest != reference[b][1]:
                raise ValueError(f'demand sequence or returned cost differs in {b}')
            records[b] = dict(requests=n, first=first, queued=queued, in_flight=late,
                              ready=hit, tail_tiles=tail, polls=polls, checked=checked)
        elif kind == 'square_poll':
            if b in poll_totals or len(values)!=2: raise ValueError('invalid poll totals')
            poll_totals[b]=dict(count=values[0], ns=values[1])
        elif kind == 'square_submit':
            at, n, pack, enqueue, last_pending, observed = values
            if not 1 <= at <= reference[b][0] or not 1 <= n <= 256 or last_pending > observed:
                raise ValueError(f'invalid submission in {b}')
            if submissions[b] and submissions[b][-1]['at'] >= at:
                raise ValueError(f'submission sequence differs in {b}')
            submissions[b].append(dict(at=at, squares=n, pack_ns=pack, enqueue_ns=enqueue,
                                       last_pending_ns=last_pending, observed_ns=observed))
        elif kind == 'square_span':
            if b in spans or len(values) != 3:
                raise ValueError(f'invalid build interval in {b}')
            spans[b] = dict(setup_ns=values[0], search_ns=values[1], finish_ns=values[2])
    if set(spans) != (set(BUILDS) if clock else set()):
        raise ValueError('missing or extraneous build intervals')
    if mode.startswith('control'):
        if records or any(submissions.values()):
            raise ValueError('control issued GPU square work')
    else:
        if set(records) != set(BUILDS):
            raise ValueError('missing live builds')
        for b,r in records.items():
            batches=submissions[b]
            if r['first'] != 16 * len(batches) + r['tail_tiles']:
                raise ValueError(f'tile accounting differs in {b}')
            if mode=='audit' and r['checked']!=sum(s['squares'] for s in batches):
                raise ValueError(f'predicted outputs were not all audited in {b}')
    if set(poll_totals) != (set(records) if clock else set()):
        raise ValueError('poll totals differ')
    for b, values in poll_totals.items():
        if values['count']!=records[b]['polls']: raise ValueError('poll count differs')
    for b,batches in submissions.items():
        for s in batches:
            if clock:
                timing = device_times.pop((b, s['at']), None)
                if timing is None:
                    raise ValueError(f'missing device interval in {b}')
                s.update(timing)
    if device_times: raise ValueError('orphan device interval')
    return dict(builds=records, submissions=submissions, spans=spans, poll_overhead=poll_totals)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ('router','inputs','gold_stem','archive','tools','out'):
        p.add_argument(name,type=Path)
    p.add_argument('engine', choices=('metal','hip'))
    args=p.parse_args()
    sys.path.insert(0,str(args.tools.resolve()))
    from ab_bench import session_hash
    exe=args.router.resolve()
    dsn=(args.inputs/'ab/dsns/video.dsn').resolve()
    meta=read(args.inputs/'input-manifest.json')['boards']['video']
    with ZipFile(args.archive) as z:
        if json.loads(z.read('input-meta.json'))!=meta or sha(dsn)!=meta['dsn_sha256']:
            raise ValueError('video input or rules changed')
    ref=demands(args.archive)
    gold=read(args.gold_stem.with_suffix('.json'))
    copper=session_hash(args.gold_stem.with_suffix('.ses'))
    if copper!='4da8408e2ef04ce2257ec60f0d8bd2f098f00c3fe1af333f572a8114f7f1a6a7':
        raise ValueError('independent scalar copper changed')
    module=exe.with_name('hr_gpu_'+args.engine+('.dll' if args.engine=='hip' else '.so'))
    images=[exe,module]
    if args.engine=='hip':
        images += [exe.with_name(n) for n in ('square-device.dll','amdhip64_7.dll','amd_comgr.dll')]
    settings=dict(engine=args.engine,binaries={f.name:sha(f) for f in images},input=meta,
                  fixture=sha(args.archive),reference_report=sha(args.gold_stem.with_suffix('.json')),
                  session=copper,threads=1,large_pages=True,order=list(ORDER))
    out=args.out.resolve();out.mkdir(exist_ok=True,parents=True)
    pins=out/'settings.json'
    if pins.exists():
        if read(pins)!=settings: raise ValueError('pinned configuration changed')
    elif any(out.iterdir()):
        raise ValueError('existing data without pins')
    else:
        pins.write_text(json.dumps(settings,indent=2)+'\n')
    for tag in ORDER:
        trial=out/tag;trial.mkdir(exist_ok=True)
        status=trial/'status.json';ses=trial/'video.ses';report=trial/'video.json';logfile=trial/'video.log'
        if not status.exists():
            if any(trial.iterdir()): raise ValueError(f'inspect incomplete trial {trial}')
            env={k:v for k,v in os.environ.items() if not k.startswith(('HR_GPU_', 'HR_SQUARE_'))}
            env.update(HR_GPU_ENGINE=args.engine, HR_SQUARE_CLOCK='1')
            if tag=='audit': env.update(HR_GPU_VERIFY='1', HR_SQUARE_AUDIT='1')
            if tag.startswith('control'): env['HR_SQUARE_CONTROL']='1'
            cmd=[exe,'--input',dsn,'--output',ses,'--report',report,'--threads','1','--large-pages',*meta['project_rules']]
            with logfile.open('xb') as log:
                start=time.perf_counter()
                proc=subprocess.run(cmd,stdout=log,stderr=log,env=env,timeout=1800)
                wall=time.perf_counter()-start
            if proc.returncode not in (0,2): raise RuntimeError(f'{tag} exit {proc.returncode}')
            status.with_suffix('.tmp').write_text(json.dumps(dict(wall_s=wall,exit=proc.returncode))+'\n')
            status.with_suffix('.tmp').replace(status)
        data=read(report); text=logfile.read_text()
        if session_hash(ses)!=copper or data['workers']!=1 or data['stopped_early']:
            raise ValueError(f'route differs: {tag}')
        if data['large_pages']['status']!=('ok' if args.engine=='hip' else 'unsupported'):
            raise ValueError(f'page policy differs: {tag}')
        if any(data[k]!=gold[k] for k in ('expansions','connections','connections_routed','searches')):
            raise ValueError(f'route counters differ: {tag}')
        counts=lambda r:{k:v for k,v in r['work'].items() if not k.endswith('_seconds')}
        if counts(data)!=counts(gold): raise ValueError(f'non-time work differs: {tag}')
        device='AMD Radeon RX 9070 XT' if args.engine=='hip' else 'Apple M5 Max'
        if f'HyperRoute GPU {args.engine} on {device}' not in text: raise ValueError(f'pricing device differs: {tag}')
        prices = re.findall(r'^native GPU prices (\d+) batches, (\d+) consumed$', text, re.MULTILINE)
        if len(prices) != 1 or min(map(int, prices[0])) <= 0:
            raise ValueError(f'missing native pricing work: {tag}')
        status_data = read(status)
        if status_data['exit'] not in (0, 2) or not (math.isfinite(status_data['wall_s']) and status_data['wall_s'] > 0):
            raise ValueError(f'invalid trial status: {tag}')
        obs=observations(text,ref,tag,engine=args.engine)
        checked=dict(**status_data,session=copper,**obs,hashes={f.name:sha(f) for f in (ses,report,logfile)})
        result=trial/'checked.json'
        payload=json.dumps(checked,indent=2)+'\n'
        if result.exists() and read(result)!=json.loads(payload): raise ValueError(f'checked evidence changed: {tag}')
        if not result.exists():
            result.with_suffix('.tmp').write_text(payload);result.with_suffix('.tmp').replace(result)
        print(tag,checked['wall_s'],sum(r['ready'] for r in obs['builds'].values()),flush=True)


if __name__=='__main__':
    main()
