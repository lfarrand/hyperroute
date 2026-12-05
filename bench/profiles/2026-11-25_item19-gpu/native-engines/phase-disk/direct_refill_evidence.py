# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check direct encoder work and clocks against independently reconstructed packets."""
import csv
from hashlib import sha256
from zipfile import ZipFile

from forward_neighbor_study import ROOT
from forward_residuals_evidence import words
from plane_packet_evidence import commits


def ledger(log, tag):
    return [list(map(int, line.split()[1:])) for line in log.splitlines() if line.startswith(tag+' ')]


def study(read):
    log = read('live/checks/video-0-metal.log').decode()
    pins = dict(line.split(maxsplit=1)[::-1] for line in read('download-pins.txt').decode().splitlines())
    screen = {r[0]:r[1:] for r in (list(map(int,s.split())) for s in read('screen.log').decode().splitlines())}
    rows = []
    with ZipFile(ROOT/'m4-forward-changed-tiles.zip') as base, ZipFile(ROOT/'m4-forward-neighbor.zip') as dense:
        baseline = list(csv.DictReader(base.read('prefixes.csv').decode().splitlines()))
        old_log = base.read('live/checks/video-0-metal.log').decode()
        if commits(log)!=commits(old_log) or ledger(log,'hr_neighbor_entry')!=ledger(old_log,'hr_neighbor_entry'):
            raise ValueError('ordered commits or fallback boundary differs')
        for b,d,v,g in zip(baseline,ledger(log,'hr_direct_transport'),ledger(log,'hr_vector_wire'),
                           ledger(log,'hr_forward_gather'),strict=True):
            window,part,mode,encoded,compared,fallback,resident,corrections,audit,mirror,check = d
            key = [int(b['window']),int(b['part'])]
            if key!=d[:2] or key!=v[:2] or key!=g[:2] or mode!=int(b['mode']):
                raise ValueError('unexpected handoff')
            stem = f'{window}-{part}'
            raw_name = 'tiles-'+stem+'.bin'
            raw = dense.read(raw_name)
            device = 'tiles-'+stem+'.device'
            wire = 'wire-'+stem+'.bin'
            if (pins[raw_name]!=sha256(raw).hexdigest() or read(device)!=base.read(device)
                    or read(wire)!=base.read(wire) or pins[wire]!=sha256(read(wire)).hexdigest()):
                raise ValueError('dense input, device continuation or wire differs')
            src = words(raw)
            total = src[15]//8*42+src[12]*(4 if src[17] and not src[16] else 1)
            if (encoded!=(int(b['reference_bytes'])//4 if part else total) or compared!=64*(total-encoded)
                    or fallback or (part and screen[window]!=[encoded,compared,fallback])):
                raise ValueError('visited field counts')
            size,retained,setup,encode,allocate,sync,back = v[2:]
            if ((size,retained,resident,corrections,audit)!=(len(read(wire)),int(b['retained_wire_bytes']),
                    int(b['committed_snapshot_bytes']),int(b['corrections']),len(raw))
                    or min(v+d+g)<0):
                raise ValueError('traffic or clocks')
            rows.append(dict(phase=b['phase'],window=window,part=part,holdout=int(b['holdout']),
                             start=int(b['start']),committed=int(b['committed']),stop=int(b['stop']),
                             encoded_fields=encoded,compared_fields=compared//64,fallback=fallback,
                             dictionary_input_bytes=256*encoded,comparison_input_bytes=8*compared,
                             corrections=corrections,input_bytes=size,result_bytes=int(b['result_bytes']),
                             dense_bytes=len(raw),snapshot_bytes=resident,retained_wire_bytes=retained,
                             gather_ns=g[2],pipeline_setup_ns=setup,encode_ns=encode,
                             allocate_encode_commands_ns=allocate,command_sync_ns=sync,readback_ns=back,
                             host_mirror_ns=mirror,audit_bytes=audit,audit_ns=check))
    return rows
