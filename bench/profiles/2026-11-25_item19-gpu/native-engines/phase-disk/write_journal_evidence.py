# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check the selectively gathered inputs and count the scalar writes in their overlap."""
import csv
from hashlib import sha256
from zipfile import ZipFile

from direct_refill_evidence import ROOT, ledger, commits, words
from patch_frontier_evidence import decode_rows


def directories(raw):
    tiles = raw[15]//8
    start = 30+2*raw[26]+72+8*raw[5]+3*raw[25]+(2*raw[20]+1)**2
    halo_ids = start+tiles+tiles*64*42
    return set(raw[start:start+tiles]),set(raw[halo_ids:halo_ids+raw[12]])


def study(read):
    log = read('live/checks/video-0-metal.log').decode()
    pins = dict(line.split(maxsplit=1)[::-1] for line in read('download-pins.txt').decode().splitlines())
    rows = []
    with (ZipFile(ROOT/'m4-forward-direct-refill.zip') as base, ZipFile(ROOT/'m4-forward-neighbor.zip') as dense,
          ZipFile(ROOT/'m4-patch-frontier.zip') as initial, ZipFile(ROOT/'m4-long-patch-prefix.zip') as extra):
        prior = list(csv.DictReader(base.read('prefixes.csv').decode().splitlines()))
        old_log = base.read('live/checks/video-0-metal.log').decode()
        if commits(log)!=commits(old_log) or ledger(log,'hr_neighbor_entry')!=ledger(old_log,'hr_neighbor_entry'):
            raise ValueError('committed queue or entry boundary differs')
        for b,j,d,v,g in zip(prior,ledger(log,'hr_write_journal'),ledger(log,'hr_direct_transport'),
                             ledger(log,'hr_vector_wire'),ledger(log,'hr_forward_gather'),strict=True):
            window,part,reused,pop,offers,copied,checked,changes = j
            key = [int(b['window']),int(b['part'])]
            if any(row[:2]!=key for row in (j,d,v,g)) or reused!=part:
                raise ValueError('unexpected refill or sequence')
            stem = f'{window}-{part}'
            raw_name = 'tiles-'+stem+'.bin'
            blob = dense.read(raw_name)
            wire = 'wire-'+stem+'.bin'
            device = 'tiles-'+stem+'.device'
            if (sha256(blob).hexdigest()!=pins[raw_name] or read(wire)!=base.read(wire)
                    or read(device)!=base.read(device)):
                raise ValueError('selective input, wire or device output differs')
            raw = words(blob)
            regular,halos = directories(raw)
            if not part:
                first_tiles,first_halos = regular,halos
                if (pop,offers,copied,checked,changes)!=(-1,0,0,0,0):
                    raise ValueError('unexpected first entry writes')
            else:
                name = f'patch-{window}-0.oracle'
                cpu = decode_rows(words(initial.read('capture/'+name)+extra.read(name)))
                scalar = cpu[int(b['start'])-1-8193]
                common = first_tiles & regular
                copies = 4 if raw[17] and not raw[16] else 1
                expected_copy = 64*42*len(common)+(1+64*copies)*len(first_halos & halos)
                nx,ny = raw[3:5]
                def shared(node):
                    y,x = divmod(node%(nx*ny),nx)
                    return (y//8)*((nx+7)//8)+x//8 in common
                expected_checks = 3*shared(scalar[0])+4*sum(shared(node) for node in scalar[7::6])
                if (copied,checked,pop,offers)!=(expected_copy,expected_checks,scalar[0],scalar[2]):
                    raise ValueError('journal disagrees with independent scalar expansion or tile maps')
            mode,encoded,scanned,fallback,resident,corrections,audit,mirror,check = d[2:]
            size,retained,setup,encode,allocate,sync,back = v[2:]
            if ((mode,encoded,scanned,fallback,changes,corrections,resident,audit,size,retained)!=
                    (int(b['part'])+1,int(b['encoded_fields']),0,0,int(b['corrections']),int(b['corrections']),
                     int(b['snapshot_bytes']),len(blob),len(read(wire)),int(b['retained_wire_bytes']))):
                raise ValueError('field work, byte counts or correction count differs')
            rows.append(dict(phase=b['phase'],window=window,part=part,holdout=int(b['holdout']),start=int(b['start']),
                             committed=int(b['committed']),stop=int(b['stop']),reuse=reused,scalar_node=pop,
                             scalar_offers=offers,checked_words=checked,changed_words=changes,mirror_copy_bytes=4*copied,
                             dense_bytes=len(blob),encoded_fields=encoded,input_bytes=size,result_bytes=int(b['result_bytes']),
                             gather_ns=g[2],pipeline_setup_ns=setup,encode_ns=encode,allocate_encode_commands_ns=allocate,
                             command_sync_ns=sync,readback_ns=back,host_mirror_ns=mirror,audit_bytes=audit,audit_ns=check))
    return rows
