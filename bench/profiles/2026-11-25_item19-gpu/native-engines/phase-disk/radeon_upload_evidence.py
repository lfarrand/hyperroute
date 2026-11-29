# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reopen StudyPC's live forward uploads, GPU readbacks and HIP component clocks."""
import csv
from hashlib import sha256
import json
import math
from zipfile import ZipFile

from border_columns_evidence import decode
from clock_modes import window_modes
from direct_refill_evidence import ledger
from forward_residuals_evidence import ROOT, verify, words

NS = ('core_encode_ns','border_encode_ns','host_setup_ns','reserve_ns','pinned_copy_ns',
      'enqueue_ns','sync_ns','audit_download_ns')


def study(read):
    pins = json.loads(read('download-pins.json'))
    log = read('checks/video-0-hip.log').decode()
    if log.splitlines().count('hr_upload_device AMD Radeon RX 9070 XT gfx1201')!=1:
        raise ValueError('unexpected upload device')
    events = [line.split()[1:] for line in log.splitlines() if line.startswith('hr_radeon_upload ')]
    allowance = json.loads((ROOT/'studypc-current-label-link.json').read_bytes())
    rows = []
    windows = {w['ordinal']:w for w in window_modes()}
    prior = {}
    used = 0

    with (ZipFile(ROOT/'m4-field-arena.zip') as arena, ZipFile(ROOT/'m4-rank-refills.zip') as original,
          ZipFile(ROOT/'m4-border-columns.zip') as metal):
        controls = csv.DictReader(metal.read('border-columns-runs.csv').decode().splitlines())
        for b,event,gather,edge,parent in zip(controls,events,ledger(log,'hr_entry_gather'),
                                              ledger(log,'hr_fringe'),ledger(log,'hr_parent_gather'),strict=True):
            window,core_bytes,border_bytes,parent_bytes,*timings = map(int,event[:-2])
            transfer_ms,decode_ms = map(float,event[-2:])
            if (not all(math.isfinite(m) for m in (transfer_ms,decode_ms)) or min(timings)<0 or
                    [window]*4!=[int(b['window']),gather[0],edge[0],parent[0]]):
                raise ValueError('invalid clock or entry')
            stem = f'tiles-{window}-0'

            def capture(suffix,reference):
                name = stem+suffix
                identical = pins[name]==sha256(reference).hexdigest()
                data = reference if identical else read(name)
                if sha256(data).hexdigest()!=pins[name]:
                    raise ValueError(f'incorrect capture {name}')
                return data,identical

            dense,same_core = capture('.bin',original.read('live/'+stem+'.bin'))
            fringe,same_fringe = capture('.fringe',original.read('live/'+stem+'.fringe'))
            links,same_links = capture('.parents',original.read('live/'+stem+'.parents'))
            wire,same_wire = capture('.wire',arena.read(stem+'.wire'))
            columns,same_columns = capture('.columns',metal.read(stem+'.columns'))
            for suffix,expected in [('.audit',dense),('.border-audit',fringe),('.link-audit',links)]:
                if pins[stem+suffix]!=sha256(expected).hexdigest():
                    raise ValueError(f'device readback differs {stem+suffix}')
            packet = words(wire)
            payload = len(packet)-packet[3] if packet[0] else 0
            if used+payload>262144:
                used,prior = 0,{}
            fresh,_ = verify(wire,dense,prior)
            prior.update((used+offset,field) for offset,field in fresh.items())
            used += payload
            if (decode(columns)!=fringe or parent[4]!=len(links) or edge[4]!=len(fringe)
                    or [core_bytes,border_bytes,parent_bytes]!=list(map(len,(wire,columns,links)))):
                raise ValueError('border, parent or upload differs')
            # Give the first upload the allowance for all previously verified pops,
            # including those that required another command in the M4 search.
            row = dict(phase=b['phase'],window=window,first_reference_pops=int(b['first']),
                       total_reference_pops=int(b['committed']),core_bytes=core_bytes,border_bytes=border_bytes,
                       parent_bytes=parent_bytes,pinned_upload_bytes=core_bytes+border_bytes+parent_bytes,
                       same_core=same_core,same_border=same_fringe,same_links=same_links,same_wire=same_wire,
                       same_columns=same_columns,selection_ns=gather[1],core_gather_ns=gather[2],
                       border_gather_ns=edge[5],parent_gather_ns=parent[5],**dict(zip(NS,timings,strict=True)),
                       h2d_event_ns=round(transfer_ms*1e6),decode_event_ns=round(decode_ms*1e6))
            row['event_negative'] = min(transfer_ms,decode_ms)<0
            row['submit_through_sync_ns'] = row['enqueue_ns']+row['sync_ns']
            row['window_pops_left'] = windows[window]['count']-8192
            row['prepare_to_ready_ns'] = sum(row[k] for k in ('selection_ns','core_gather_ns','parent_gather_ns',
                'border_gather_ns','core_encode_ns','border_encode_ns','host_setup_ns','reserve_ns','pinned_copy_ns'))
            for trial in allowance['trials']:
                rate = trial[row['phase']]['allowance_ns_per_pop']
                row[f"budget_ns_r{trial['round']}"] = row['total_reference_pops']*rate
                row[f"pops_for_command_r{trial['round']}"] = math.ceil(row['submit_through_sync_ns']/rate)
                row[f"pops_with_prep_r{trial['round']}"] = math.ceil((row['submit_through_sync_ns']+
                    row['prepare_to_ready_ns'])/rate)
            rows.append(row)
    return rows
