# SPDX-License-Identifier: AGPL-3.0-or-later
"""Verify the live HIP refill, retained device state, transfers and paired host clocks."""
import csv
import json
import math
from zipfile import ZipFile

from changed_tiles_evidence import committed
from direct_refill_evidence import ROOT, commits, ledger, words
from packed_return_evidence import verify_packet


def study(read, *, packed_return=False):
    log=read('checks/video-0-hip.log').decode()
    device=[s for s in log.splitlines() if s.startswith('hr_prefix_device ')]
    if len(device)!=1 or not device[0].startswith('hr_prefix_device AMD Radeon RX 9070 XT gfx1201'):
        raise ValueError('unexpected HIP device')
    stages=('device_setup_us','upload_us','launch_to_header_us','return_rows_us','decode_copy_event_us',
            'search_event_us','replay_event_us','audit_us')
    unpack=[line.split()[1:] for line in log.splitlines() if line.startswith('hr_unpack ')]
    if packed_return:
        stages=(*stages[:6],'replay_pack_event_us',stages[7])
    rows=[]
    with (ZipFile(ROOT/'m4-forward-span-refill.zip') as mac, ZipFile(ROOT/'m4-forward-neighbor.zip') as dense,
          ZipFile(ROOT/'m4-forward-changed-tiles.zip') as budgets):
        prior=list(csv.DictReader(mac.read('prefixes.csv').decode().splitlines()))
        clocks=[t for t in json.loads(budgets.read('held-budget.json')) if t['engine']=='hip']
        other=mac.read('live/checks/video-0-metal.log').decode()
        if (commits(log)!=commits(other) or any(ledger(log,tag)!=ledger(other,tag)
                for tag in ('hr_neighbor_entry','hr_write_journal'))):
            raise ValueError('ordered commits, scalar writes or fallback boundaries differ')
        calls=[s.split()[1:] for s in log.splitlines() if s.startswith('hr_radeon_span ')]
        if len(unpack)!=(len(calls) if packed_return else 0):
            raise ValueError('missing or unexpected unpack measurements')
        for b,c,g,s in zip(prior,calls,ledger(log,'hr_forward_gather'),ledger(log,'hr_span_gather'),strict=True):
            window,part,mode,upload,download,audit,resident,encode,host_setup,mirror=map(int,c[:10])
            times=dict(zip(stages,map(float,c[10:]),strict=True))
            if [window,part]!=[int(b['window']),int(b['part'])] or g[:2]!=[window,part] or s[:2]!=g[:2]:
                raise ValueError('unexpected handoff')
            stem=f'{window}-{part}'
            raw='tiles-'+stem+'.bin'
            inp=dense.read(raw)
            out=read('tiles-'+stem+'.device')
            wire='wire-'+stem+'.bin'
            if (read(raw)!=inp or out!=mac.read('tiles-'+stem+'.device') or read(wire)!=mac.read(wire)):
                raise ValueError('dense input, device output or packet differs')
            if part:
                for ext in ('compact','changes','spans'):
                    name=f'tiles-{stem}.{ext}'
                    if read(name)!=mac.read(name):
                        raise ValueError('compact host input differs')
            else:
                first=committed(words(inp),out)
            expected=words(inp) if part else tuple(first)
            if words(read('audit-'+stem+'.bin'))!=expected:
                raise ValueError('Radeon committed or restored field differs')
            count=int(b['committed'])
            fixed=8+340*count
            expected_download=fixed
            extra={}
            if packed_return:
                packet=read('return-'+stem+'.bin')
                probes=read('probes-'+stem+'.bin')
                probe_count,offer_count=verify_packet(packet,words(out),words(probes),words(inp[:32]))
                if len(out)+len(probes)!=int(b['result_bytes']):
                    raise ValueError('useful return size differs')
                win,half,clock=unpack[len(rows)]
                unpack_us=float(clock)
                if (int(win),int(half))!=(window,part) or not math.isfinite(unpack_us) or unpack_us<0:
                    raise ValueError('invalid unpack interval')
                expected_download=len(packet)
                extra=dict(probes=probe_count,offers=offer_count,fixed_return_bytes=fixed,return_calls=1+int(count>0),unpack_us=unpack_us,
                           fixed_return_calls=1+2*int(count>0),audit_result_bytes=fixed,total_audit_bytes=audit+fixed)
            if ((mode,upload,download,audit,resident)!=(part+1,len(read(wire)),expected_download,len(inp),4*len(first))
                    or s[2]!=int(b['gathered_bytes']) or s[4]!=int(b['borrowed_bytes'])):
                raise ValueError('transport accounting')
            if not all(math.isfinite(x) for x in times.values()) or min(times[k] for k in stages if 'event' not in k)<0:
                raise ValueError('invalid host interval')
            events=[v for k,v in times.items() if 'event' in k]
            issue='negative event' if min(events)<0 else ('events exceed host interval'
                if sum(events)>times['launch_to_header_us']+0.003 else '')
            phase=b['phase']
            allowance={f"round{t['round']}_allowance_us":count*t[phase]['integration_ns_per_pop']/1000 for t in clocks}
            rows.append(dict(phase=phase,window=window,part=part,holdout=int(b['holdout']),committed=count,
                             stop=int(b['stop']),input_bytes=upload,return_bytes=download,useful_bytes=int(b['result_bytes']),
                             resident_bytes=resident,audit_bytes=audit,gather_us=g[2]/1000,encode_us=encode/1000,
                             host_setup_us=host_setup/1000,host_mirror_us=mirror/1000,**times,**extra,event_issue=issue,**allowance))
    return rows
