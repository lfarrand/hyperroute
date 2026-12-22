# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reconcile the archived Mac task clocks, scalar window ordinals and complete route."""
from collections import Counter, defaultdict
import csv
import hashlib
import json
from pathlib import Path
from statistics import median
import sys
from zipfile import ZipFile

HERE = Path(__file__).resolve().parent
ISSUE = 'id kind net pass arg issuer rank issue_ns issue_epoch issue_revision dequeue_ns sync_ns sync_epoch sync_revision sync_end_ns start_ns finish_ns done_ns produced demand_ns consumer state accept_ns calls accepted discard_ns discard_state reason'
UNIT = 'unit phase kind net pass arg entered_ns first end'
CALL = 'unit call net first end fine coarse replay_ns'
LOGICAL = ('connections','connections_routed','searches','expansions')


def require(ok, message):
    if not ok:
        raise ValueError(message)


def stream(path):
    rows = defaultdict(list)
    schema = {'crew-issue': ISSUE, 'crew-unit': UNIT, 'crew-call': CALL}
    for line in path.read_text().splitlines():
        cells = line.split()
        if cells and cells[0] in schema:
            keys = schema[cells[0]].split()
            require(len(cells)==len(keys)+1, line)
            rows[cells[0]].append({k:(v if k=='reason' else int(v)) for k,v in zip(keys,cells[1:])})
    return (rows[k] for k in schema)


def session(path):
    return hashlib.sha256(b''.join(l for l in path.read_bytes().splitlines(keepends=True)
             if not l.lstrip().startswith((b'(session ', b'(base_design ')))).hexdigest()


def write_csv(path, rows):
    with path.open('w', newline='') as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0]))
        w.writeheader()
        w.writerows(rows)


def clocks(q):
    # This is the scalar CPU row of the pinned StudyPC window-clock archive.
    # Use its order, net and expansion counts only. It has 22,410 fine windows.
    rows=[]
    archive=HERE/'studypc-window-clocks.zip'
    require(hashlib.sha256(archive.read_bytes()).hexdigest()=='d3b10537002b2477256e769f13dad1bb95455f2ce9d4a770bc45c5781fc978c6','scalar clock archive')
    with ZipFile(archive) as z:
        for line in z.read('timings/video-1-cpu.stderr').decode().splitlines():
            if line.startswith('hr_window_clock\t'):
                _,phase,fields=line.split('\t')
                net,x0,y0,x1,y1,fine,*_=map(int, fields.split())
                rows.append(dict(window=len(rows),phase=phase,net=net,x0=x0,y0=y0,x1=x1,y1=y1,fine=fine))
    require(len(rows)==22410 and sum(r['fine'] for r in rows)==642483206,'scalar window pin')
    return rows


def stats_ns(values):
    return dict(n=len(values), median_ms=median(values)/1e6, min_ms=min(values)/1e6, max_ms=max(values)/1e6) if values else dict(n=0)


def check_sample(i, event, state):
    # The crew mutex orders transitions even when the clock returns the same tick.
    t = i[event + '_ns']
    intervals = ((i['issue_ns'], i['dequeue_ns']), (i['dequeue_ns'], i['done_ns']))
    if state == 2:
        require(i['done_ns'] <= t, event + ' published state')
    else:
        require(state in (0, 1) and intervals[state][0] <= t <= intervals[state][1],
                event + ' queued or active state')


def arm_check(q, dist, scalar, windows, *, arm_dir=None, page_status='unsupported'):
    """Read the scalar session under q/scalar and write derived tables in the trial directory."""
    a=Path(arm_dir) if arm_dir is not None else q/f'd{dist}'
    r=json.loads((a/'video.json').read_bytes())
    require(session(a/'video.ses')==session(q/'scalar/video.ses')=='4da8408e2ef04ce2257ec60f0d8bd2f098f00c3fe1af333f572a8114f7f1a6a7',
            'scalar session')
    require(not r['stopped_early'] and r['workers']==2 and r['work']['spec_replicas']==1,'run settings')
    require(r['large_pages']['requested'] and r['large_pages']['status']==page_status,'large page status')
    require(all(r[k]==scalar[k] for k in LOGICAL),'logical route metrics')
    for k in ('nets_to_route','nets_complete','nets_dropped_by_verifier','nets_skipped',
              'connections_existing','nets_not_selected','connections_off_board','off_board_pads',
              'removed_copper','existing_violations','unrouted_nets','unrouted_details',
              'connections_not_attempted','pins_not_found'):
        require(r[k]==scalar[k], 'scalar outcome: '+k)
    require(len(r['phases'])==len(scalar['phases']) and all(all(x[k]==y[k] for k in (
        'phase','expansions','searches','coarse_expansions','repeats')) for x,y in zip(r['phases'],scalar['phases'])),'logical work by phase')
    issues,units,calls=stream(a/'video.log')
    require([i['id'] for i in issues]==list(range(len(issues))),'issue ids')
    require([u['unit'] for u in units]==list(range(1,224)),'223 scalar units')
    # Both Mac arms agree on the key and scalar window bounds of every unit.
    identity = ''.join(' '.join(str(u[k]) for k in UNIT.split() if k != 'entered_ns') + '\n'
                       for u in units).encode('ascii')
    require(hashlib.sha256(identity).hexdigest() ==
            'd1cf08a16d2a1dd5a28fc8d0462f77d0a034b4c549700b98a3f84e4524440398', 'scalar unit sequence')
    require(all(x['issue_ns'] <= y['issue_ns'] and x['done_ns'] <= y['dequeue_ns']
                for x, y in zip(issues, issues[1:])), 'single FIFO worker')
    snapshots = sorted((i[k+'_ns'], i[k+'_epoch'], i[k+'_revision'])
                       for i in issues for k in ('issue','sync') if i[k+'_ns'] >= 0)
    require(all(epoch >= 0 and rev >= 0 for _, epoch, rev in snapshots) and
            all(x[1] <= y[1] and x[2] <= y[2] for x, y in zip(snapshots,snapshots[1:])),
            'master snapshot order')
    require(all((x['unit'], x['call']) < (y['unit'], y['call']) and x['replay_ns'] <= y['replay_ns']
                for x,y in zip(calls,calls[1:])), 'ordered replay stream')
    by_unit={u['unit']:u for u in units}
    calls_by_unit=defaultdict(list)
    for c in calls: calls_by_unit[c['unit']].append(c)
    linked={}
    unit_windows={}
    for u in units:
        seq=windows[u['first']:u['end']]
        require(0<=u['first']<=u['end']<=len(windows),'unit window range')
        for w in seq:
            require(w['phase']==r['phases'][u['phase']]['phase'] and (u['kind']!=1 or w['net']==u['net']),f'unit/window identity {u} {w}')
            require(w['window'] not in unit_windows,'unit overlap')
            unit_windows[w['window']]=u['unit']
    for i in issues:
        req=i['demand_ns']>=0
        taken=i['accept_ns']>=0
        discarded=i['discard_ns']>=0
        live=i['start_ns']>=0
        require(1<=i['rank']<=(dist if i['kind']==1 else 2),'lookahead rank')
        require(i['issuer'] in by_unit and by_unit[i['issuer']]['entered_ns']<=i['issue_ns'],'issuer')
        require(taken!=discarded and (not taken or req),'issue disposition')
        if discarded:
            require(i['issue_ns']<=i['discard_ns'] and i['reason'] in ('skipped','phase_end','board_changed','log_rejected'),'discard clock/reason')
            check_sample(i, 'discard', i['discard_state'])
        else:
            require(i['discard_state']==-1 and i['reason']=='none','unexpected discard')
        require(i['issue_ns']<=i['dequeue_ns']<=i['done_ns'],'dequeue/done')
        if live:
            require(i['dequeue_ns']<=i['sync_ns']<=i['sync_end_ns']<=i['start_ns']<=i['finish_ns']<=i['done_ns'],'worker clocks')
            require(i['issue_revision']==i['sync_revision'] and i['issue_epoch']<=i['sync_epoch'],'snapshot revisions')
        else:
            require(all(i[k]==-1 for k in ('sync_ns','sync_epoch','sync_revision','sync_end_ns','start_ns','finish_ns','produced')) and discarded,'skipped worker')
        if req:
            u=by_unit[i['consumer']]
            require(i['issuer']<u['unit'] and all(u[k]==i[k] for k in ('kind','net','pass','arg')),'consumer identity')
            require(i['issue_ns']<=u['entered_ns']<=i['demand_ns'],'actual demand clock')
            check_sample(i, 'demand', i['state'])
        else: require(i['state']==i['consumer']==-1,'unexpected consumer')
        if taken:
            require(live and max(i['demand_ns'],i['done_ns'])<=i['accept_ns'],'acceptance clock')
            cs=calls_by_unit[u['unit']]
            require(i['calls']==len(cs) and i['accepted']==sum(c['fine']+c['coarse'] for c in cs),'accepted work')
            cursor=u['first']
            for j,c in enumerate(cs):
                require(c['call']==j and c['net']==u['net'] and cursor==c['first']<=c['end']<=u['end'],'call order')
                cursor=c['end']
                require(max(i['done_ns'],i['demand_ns'])<=c['replay_ns']<=i['accept_ns'],'call replay clock')
                seq=windows[c['first']:c['end']]
                require(all(w['net']==c['net'] for w in seq) and sum(w['fine'] for w in seq)==c['fine'],'scalar window join')
                for w in seq:
                    require(w['window'] not in linked,'duplicate scalar window')
                    linked[w['window']]=(i['id'],c['call'])
            require(cursor==u['end'],'unjoined accepted unit windows')
        else: require(i['accepted']==i['calls']==0,'unaccepted work')
    require(set(unit_windows)=={w['window'] for w in windows if w['phase']=='second chance'},'full scalar second-chance window coverage')
    require(len(calls)==sum(i['calls'] for i in issues),'unattributed replay')
    for earlier,later in zip(units,units[1:]):
        require(earlier['entered_ns']<=later['entered_ns'] and earlier['end']<=later['first'],'scalar unit order')
    phase=next(x['speculation'] for x in r['phases'] if x['phase']=='second chance')
    crew=r['work']['crew_profile']
    require(len(crew['replicas'])==1 and crew['replicas'][0]['prepared'],'one prepared replica')
    require(all(i['kind']==1 for i in issues),'fixture changed')
    accepted=[i for i in issues if i['accept_ns']>=0]
    ready=[i for i in accepted if i['state']==2]
    served=sum(i['accepted'] for i in accepted)
    produced=sum(max(0,i['produced']) for i in issues)
    require((len(issues),len(accepted),served,produced-served,0)==tuple(phase[k] for k in
            ('units','used','used_expansions','wasted_expansions','mismatches')),'crew work conservation')
    demanded=[i for i in issues if i['demand_ns']>=0]
    direct=[i for i in issues if i['sync_ns']>=0]
    require(len({i['consumer'] for i in demanded})==len(demanded), 'repeated consumer unit')
    require(len(direct)==crew['replicas'][0]['sync_calls'], 'replica sync count')
    discards=Counter(i['discard_state'] for i in issues if i['discard_ns']>=0)
    require([discards[k] for k in range(3)] ==
            [crew[k] for k in ('cancelled_queued','cancelled_active','discarded_done')], 'sampled discards')
    entry_ready=[i for i in accepted if i['done_ns']<=by_unit[i['consumer']]['entered_ns']]
    events=[]
    for u in units:
        events.append(dict(ns=u['entered_ns'],event='scalar_unit_entry',id=-1,unit=u['unit']))
    for i in issues:
        for label in ('issue','dequeue','sync','sync_end','start','finish','done','demand','accept','discard'):
            stamp=i[label+'_ns']
            if stamp>=0: events.append(dict(ns=stamp,event=label,id=i['id'],unit=i['consumer'] if label in ('demand','accept') else i['issuer'] if label=='issue' else -1))
    for c in calls:
        events.append(dict(ns=c['replay_ns'],event='replay_call_'+str(c['call']),id=next(i['id'] for i in accepted if i['consumer']==c['unit']),unit=c['unit']))
    write_csv(a/'timeline.csv',sorted(events,key=lambda e:e['ns']))
    write_csv(a/'issues.csv',issues)
    write_csv(a/'units.csv',units)
    write_csv(a/'calls.csv',calls)
    write_csv(a/'windows.csv',[dict(**w,unit=unit_windows[w['window']],issue=linked.get(w['window'],(-1,-1))[0],
              call=linked.get(w['window'],(-1,-1))[1]) for w in windows if w['window'] in unit_windows])
    return dict(logical={k:r[k] for k in LOGICAL}, issued=len(issues), demanded=len(demanded), accepted=len(accepted),
        diagnostic_produced=produced,accepted_expansions=served,ready=len(ready),ready_expansions=sum(i['accepted'] for i in ready),
        ready_at_unit_entry=len(entry_ready),ready_work_at_unit_entry=sum(i['accepted'] for i in entry_ready),
        wasted=produced-served,demand_states=dict(Counter(i['state'] for i in demanded)),discard_reasons=dict(Counter(
        i['reason'] for i in issues if i['discard_ns']>=0)),changed_issue_to_sync_epoch=sum(i['issue_epoch']!=i['sync_epoch'] for i in direct),
        synced=len(direct),joined_calls=len(calls),joined_accepted_windows=len(linked),joined_unit_windows=len(unit_windows),
        actual_units=len(units),issue_to_demand=stats_ns([i['demand_ns']-i['issue_ns'] for i in demanded]),
        issue_to_start=stats_ns([i['start_ns']-i['issue_ns'] for i in direct]),
        publication_after_demand=stats_ns([i['done_ns']-i['demand_ns'] for i in demanded if i['state']<2]),
        ready_margin=stats_ns([i['demand_ns']-i['done_ns'] for i in ready]),
        heavy_units=[{k:i[k] for k in ('id','net','pass','consumer','state','accepted')}|
          dict(lead_ms=(i['demand_ns']-i['issue_ns'])/1e6,
               issue_to_start_ms=(i['start_ns']-i['issue_ns'])/1e6,
               worker_run_ms=(i['finish_ns']-i['start_ns'])/1e6,
               signed_start_lead_ms=(i['demand_ns']-i['start_ns'])/1e6,
               published_minus_demand_ms=(i['done_ns']-i['demand_ns'])/1e6)
          for i in sorted(accepted,key=lambda i:-i['accepted'])[:5]])


if __name__=='__main__':
    q=Path(sys.argv[1])
    dist=int(sys.argv[2])
    summary=arm_check(q,dist,json.loads((q/'scalar/video.json').read_bytes()),clocks(q))
    (q/f'd{dist}/summary.json').write_text(json.dumps(summary,indent=2)+'\n')
    print(json.dumps(summary,indent=2))
