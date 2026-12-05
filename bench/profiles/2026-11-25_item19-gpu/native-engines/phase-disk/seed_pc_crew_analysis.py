# SPDX-License-Identifier: AGPL-3.0-or-later
"""Join fixed-crew task clocks to scalar work. Verify the raw StudyPC archive offline."""
import shutil
import csv
from datetime import datetime
import hashlib
import json
from pathlib import Path
from statistics import median
import sys
from tempfile import TemporaryDirectory
from zipfile import ZipFile

from seed_pc_crew_run import ALLOWED, FLAGS, TRIALS, SESSION, check, digest, read
from seed_versioned_crew_verify import arm_check, clocks, session, stream

HERE = Path(__file__).resolve().parent
SCALAR = HERE/'studypc-window-clocks.zip'
KEY = ('kind', 'net', 'pass', 'arg')


def table(path, rows):
    rows = iter(rows)
    first = next(rows)
    with path.open('w', newline='') as f:
        writer = csv.DictWriter(f, fieldnames=first)
        writer.writeheader()
        writer.writerow(first)
        writer.writerows(rows)


def stats(values):
    return dict(median=median(values), minimum=min(values), maximum=max(values))


def scalar_reference():
    windows = clocks(None)  # includes archive pin and total fine expansions
    with ZipFile(SCALAR) as z:
        scalar = json.loads(z.read('timings/video-1-cpu.json'))
    return scalar, windows


def non_time(value):
    if isinstance(value, dict):
        return {k:non_time(v) for k,v in value.items() if 'seconds' not in k and not k.endswith('_ns')}
    if isinstance(value, list):
        return [non_time(v) for v in value]
    return value


def report_diff(a, b, path=''):
    if isinstance(a,dict) and isinstance(b,dict):
        for key in sorted(a.keys() | b.keys()):
            subpath = path+'/'+key
            if key not in a or key not in b:
                yield dict(path=subpath, scalar=a.get(key), trial=b.get(key), missing='scalar' if key not in a else 'trial')
            else:
                yield from report_diff(a[key], b[key], subpath)
    elif isinstance(a,list) and isinstance(b,list) and len(a)==len(b):
        for i,(x,y) in enumerate(zip(a,b)):
            yield from report_diff(x, y, path+'/'+str(i))
    elif a != b:
        yield dict(path=path, scalar=a, trial=b)


def intervals(issue):
    def difference(a,b):
        return issue[a]-issue[b] if min(issue[a],issue[b])>=0 else None
    return {name:difference(end,start) for name,end,start in (
        ('queue_ns','dequeue_ns','issue_ns'),('to_sync_ns','sync_ns','dequeue_ns'),
        ('snapshot_ns','sync_end_ns','sync_ns'),('dispatch_ns','start_ns','sync_end_ns'),
        ('worker_ns','finish_ns','start_ns'),('publish_ns','done_ns','finish_ns'),
        ('lead_ns','demand_ns','issue_ns'),('start_lead_ns','demand_ns','start_ns'),
        ('ready_margin_ns','demand_ns','done_ns'),('demand_to_accept_ns','accept_ns','demand_ns'),
        ('discard_to_done_ns','done_ns','discard_ns'))}


def join(root, arm, distance, windows, scalar, report, out, page_status='ok'):
    checked = arm_check(root, distance, scalar, windows, arm_dir=arm, page_status=page_status)
    issues, _, _ = stream(arm/'video.log')
    predictions = [list(map(int,line.split()[1:])) for line in (arm/'video.log').read_text().splitlines()
                   if line.startswith('predicted-unit ')]
    detailed = []
    for i,p in zip(issues,predictions,strict=True):
        check(p[:4] == [i[k] for k in KEY] and p[5:] == [i[k] for k in ('state','calls','accepted')],
              'prediction identity')
        detailed.append(dict(**i, observed_lead_us=p[4], **intervals(i),
                             waste=max(0,i['produced'])-i['accepted']))
    table(out/'issues.csv', detailed)
    # Clock distributions include only issues for which both endpoints were recorded.
    costs = list(intervals(issues[0]))
    cohorts = {'issued':detailed, 'accepted':[i for i in detailed if i['accept_ns']>=0],
               'discarded':[i for i in detailed if i['discard_ns']>=0]}
    table(out/'costs.csv', (dict(cohort=name,metric=metric,n=len(vs),**stats(vs))
          for name,rows in cohorts.items() for metric in costs
          if (vs := [i[metric] for i in rows if i[metric] is not None])))
    discarded = [i for i in detailed if i['discard_ns']>=0]
    checked['discarded_worker_s'] = sum(i['worker_ns'] or 0 for i in discarded)/1e9
    checked['discarded_sync_s'] = sum(i['snapshot_ns'] or 0 for i in discarded)/1e9
    checked['total_worker_s'] = sum(i['worker_ns'] or 0 for i in detailed)/1e9
    checked['total_sync_s'] = sum(i['snapshot_ns'] or 0 for i in detailed)/1e9
    checked['late_wait_s'] = sum(max(0,-i['ready_margin_ns']) for i in cohorts['accepted'])/1e9
    checked['median_issue_lead_ms'] = median(i['lead_ns'] for i in cohorts['accepted'])/1e6
    checked['median_start_lead_ms'] = median(i['start_lead_ns'] for i in cohorts['accepted'])/1e6
    for name in ('units','calls','timeline'):
        shutil.copyfile(arm/(name+'.csv'),out/(name+'.csv'))
    with (arm/'windows.csv').open(newline='') as f:
        joined = {int(r['window']):{k:int(r[k]) for k in ('unit','issue','call')} for r in csv.DictReader(f)}
    table(out/'windows.csv', (dict(**w, **joined.get(w['window'],dict(unit=-1,issue=-1,call=-1))) for w in windows))
    served = checked['accepted_expansions']
    phase = next(p for p in report['phases'] if p['phase']=='second chance')
    return dict(**checked, second_chance_scalar=phase['expansions']-served,
                logical_master_work=report['expansions']-served, all_fine_windows=len(windows))


def attribute_overlap(samples, start, end, pid, parent):
    trial_samples = [s for s in samples
                     if start <= datetime.fromisoformat(s['utc'].replace('Z', '+00:00')) <= end]
    check(any(j['pid'] == pid and j['parent'] == parent and j['kind'].lower() == 'hyperroute.exe'
              for s in trial_samples for j in s['jobs']), 'missing router process sample')
    foreign_events = [j for s in trial_samples for j in s['jobs'] if not j['is_owned']]
    return dict(
        samples=len(trial_samples),
        foreign_samples=sum(any(not j['is_owned'] for j in s['jobs']) for s in trial_samples),
        contaminated=int(bool(foreign_events)),
        foreign_pids=';'.join(sorted({str(j['pid']) for j in foreign_events})),
        foreign_kinds=';'.join(sorted({str(j['kind']) for j in foreign_events})),
    )


def analyze(archive, dest):
    scalar, windows = scalar_reference()
    dest.mkdir()
    with TemporaryDirectory() as tmp, ZipFile(archive) as z:
        root = Path(tmp)
        files = set(ALLOWED)
        check(len(z.namelist())==len(files)+1 and set(z.namelist())==files|{'sha256.json'}, 'raw membership')
        pins = json.loads(z.read('sha256.json'))
        check(set(pins)==files and all(hashlib.sha256(z.read(n)).hexdigest()==pins[n] for n in files),'raw hashes')
        z.extractall(root)
        (root/'scalar').mkdir()
        with ZipFile(SCALAR) as ref:
            (root/'scalar/video.ses').write_bytes(ref.read('timings/video-1-cpu.ses'))
        settings = read(root/'settings.json')
        check(settings['flags']==FLAGS and settings['trials']==list(TRIALS) and
              settings['source_sha256']==digest(HERE/'seed_versioned_crew_source.zip'), 'experiment settings')
        check(digest(root/'source-pins.json')==settings['pins_sha256'], 'source manifest')
        cpu = read(root/'cpu.json')
        check('9950X3D2' in cpu['Name'] and (cpu['NumberOfCores'],cpu['NumberOfLogicalProcessors'])==(16,32),'CPU')
        samples = [json.loads(l) for l in (root/'samples.jsonl').read_text().splitlines()]
        check(bool(samples), 'missing process samples')
        hashes, summaries, timing, overlaps = [], {}, [], []
        last = None
        for trial in TRIALS:
            arm = root/trial
            out = dest/trial
            out.mkdir()
            p,r = read(arm/'process.json'),read(arm/'video.json')
            distance = int(trial.split('-d')[1])
            check(p['trial']==trial and p['distance']==distance and p['engine']=='cpu' and p['returncode']==2 and
                  p['cpu_seconds']>0 and p['process_ns']>0 and p['binary']==read(root/'build.json')['binary'] and
                  p['flags']==['--input','../ab/dsns/video.dsn','--output','video.ses','--report','video.json',*FLAGS],
                  'process settings')
            start,end = (datetime.fromisoformat(p[k]) for k in ('start','end'))
            check(start<end and (last is None or last<=start), 'overlapping trials')
            last = end
            ov = attribute_overlap(samples, start, end, p['pid'], p['parent'])
            contaminated = bool(ov['contaminated'])
            overlaps.append(dict(trial=trial, distance=distance, **ov))
            hashes.append(digest(arm/'video.ses'))
            check(session(arm/'video.ses')==SESSION and r['workers']==2 and r['work']['spec_replicas']==1 and
                  len(r['work']['crew_profile']['replicas'])==1 and r['work']['crew_profile']['replicas'][0]['prepared']
                  and r['large_pages']['requested'] and not r['stopped_early'],'route')
            # Compare every top-level route outcome; keep all incidental work and page differences too.
            incidental = {'input','output','workers','seconds','phases','work','large_pages'}
            check({k:v for k,v in r.items() if k not in incidental}==
                  {k:v for k,v in scalar.items() if k not in incidental},'scalar route outcomes')
            for a,b in zip(r['phases'],scalar['phases'],strict=True):
                check(all(a[k]==b[k] for k in ('phase','expansions','coarse_expansions','searches','repeats')),
                      'scalar work by phase')
            (out/'scalar-non-time-differences.json').write_text(json.dumps(list(report_diff(non_time(scalar),non_time(r))),indent=2))
            summaries[trial] = join(root,arm,distance,windows,scalar,r,out)
            clocks_by_phase = {ph['phase']:ph['seconds'] for ph in r['phases']}
            row = dict(trial=trial,distance=distance, contaminated=int(contaminated),
                       process_s=p['process_ns']/1e9, cpu_s=p['cpu_seconds'],
                       route_s=r['seconds'], phase_sum_s=sum(clocks_by_phase.values()),
                       negotiation_s=sum(v for n,v in clocks_by_phase.items() if n.startswith('negotiate ')),
                       negotiation_plus_second_chance_s=sum(v for n,v in clocks_by_phase.items()
                                                           if n.startswith('negotiate ') or n=='second chance'),
                       **clocks_by_phase)
            for ph in r['phases']:
                for worker,seconds in enumerate(ph['worker_busy_seconds']):
                    row[f"{ph['phase']} worker {worker} busy_s"] = seconds
            for key,value in r['work'].items():
                if key.endswith('_seconds'):
                    row[key] = value
            crew = r['work']['crew_profile']
            for key,value in (crew|crew['replicas'][0]).items():
                if key.endswith('_ns'):
                    row[key[:-3]+'_s'] = value/1e9
            timing.append(row)
        check(len(set(hashes))==1, 'byte-for-byte session differs across trials')
        golden = read(root/'golden.json')
        check(golden['session']==SESSION and golden['new_violations']==0 and golden['routed_errors']==0 and
              golden['score']['routed']==1347 and golden['score']['connections']==1458 and
              golden['copper']==dict(tracks=5371,vias=707,track_mm=27336.7),'golden copper')
        for trial in TRIALS[:2]:
            check(read(root/trial/'import.json')==dict(kicad='10.0.8',**golden), 'same-export KiCad')
        table(dest/'overlap.csv', overlaps)
        table(dest/'clocks.csv',timing)
        range_rows = []
        for scope, subset in (('all', timing), ('clean_only', [r for r in timing if not r['contaminated']])):
            for d in (2, 14):
                rows_d = [r for r in subset if r['distance'] == d]
                if not rows_d:
                    continue
                for k in timing[0]:
                    if k not in ('distance', 'trial', 'contaminated'):
                        range_rows.append(dict(scope=scope, distance=d, n=len(rows_d), metric=k,
                                               **stats([r[k] for r in rows_d])))
        table(dest/'ranges.csv', range_rows)
        work = [dict(trial=t, distance=int(t.split('-d')[1]),
                     **{k:v for k,v in row.items() if isinstance(v,(int,float))}) for t,row in summaries.items()]
        table(dest/'work.csv',work)
        table(dest/'work-ranges.csv',(dict(distance=d,metric=k,**stats([r[k] for r in work if r['distance']==d]))
              for d in (2,14) for k in work[0] if k not in ('distance','trial')))
        (dest/'summary.json').write_text(json.dumps(dict(archive=digest(archive),cpu=cpu,settings=settings,
                 copper=golden, session_raw_sha256=hashes[0], build=read(root/'build.json'),
                 overlaps=overlaps, runs=summaries),indent=2)+'\n')


if __name__=='__main__':
    analyze(Path(sys.argv[1]), Path(sys.argv[2]))
