# SPDX-License-Identifier: AGPL-3.0-or-later
"""Rebuild each compact host gather using the checked first snapshot and its device commits."""
import csv
from hashlib import sha256
from zipfile import ZipFile

from changed_tiles_evidence import committed
from direct_refill_evidence import ROOT, commits, ledger, words


def blocks(raw):
    """Address each contiguous tile block by tile identity and field group."""
    nx = raw[15]//8
    names = 30+2*raw[26]+72+8*raw[5]+3*raw[25]+(2*raw[20]+1)**2
    tiles = raw[names:names+nx]
    off = names+nx
    for group,width in enumerate([6,9,9,9,9]):
        for tile in tiles:
            yield (group,tile), (off,64*width)
            off += 64*width
    halos = raw[off:off+raw[12]]
    off += len(halos)
    width = 1+64*(4 if raw[17] and not raw[16] else 1)
    for tile in halos:
        yield (5,tile), (off,width)
        off += width
    if off!=len(raw):
        raise ValueError('invalid reference layout')


def restore(raw,first,compact,directory,changes):
    prior = dict(blocks(first))
    expected = []
    skipped = 0
    for key,(dst,n) in blocks(raw):
        if key in prior:
            src,count = prior[key]
            if count!=n:
                raise ValueError('incompatible shared block')
            expected.extend((dst,dst-skipped,src,n))
            skipped += n
    if tuple(expected)!=directory:
        raise ValueError('unexpected borrowed span')
    restored = []
    mark = 0
    for dst,offset,src,n in zip(directory[::4],directory[1::4],directory[2::4],directory[3::4],strict=True):
        restored.extend(compact[mark:offset])
        if len(restored)!=dst:
            raise ValueError('gather offset disagrees')
        restored.extend(first[src:src+n])
        mark = offset
    restored.extend(compact[mark:])
    for offset,value in zip(changes[::2],changes[1::2],strict=True):
        if restored[offset]==value:
            raise ValueError('redundant scalar change')
        restored[offset]=value
    if tuple(restored)!=raw:
        raise ValueError('restored host input differs')
    return skipped*4


def study(read, *, restore_wire=None):
    log = read('live/checks/video-0-metal.log').decode()
    pins = dict(line.split(maxsplit=1)[::-1] for line in read('download-pins.txt').decode().splitlines())
    rows=[]
    with ZipFile(ROOT/'m4-forward-write-journal.zip') as base, ZipFile(ROOT/'m4-forward-neighbor.zip') as dense:
        prior=list(csv.DictReader(base.read('prefixes.csv').decode().splitlines()))
        old_log=base.read('live/checks/video-0-metal.log').decode()
        if commits(log)!=commits(old_log) or ledger(log,'hr_neighbor_entry')!=ledger(old_log,'hr_neighbor_entry'):
            raise ValueError('ordered commits or entry boundaries differ')
        for b,j,s,d,v,g in zip(prior,*(ledger(log,tag) for tag in ('hr_write_journal','hr_span_gather',
                                  'hr_direct_transport','hr_vector_wire','hr_forward_gather')),strict=True):
            window,part,reuse,pop,offers,copied,checked,changed=j
            key=[int(b['window']),int(b['part'])]
            if any(row[:2]!=key for row in (j,s,d,v,g)):
                raise ValueError('unexpected handoff sequence')
            stem=f'tiles-{window}-{part}'
            raw_blob=dense.read(stem+'.bin')
            device=read(stem+'.device')
            wire=f'wire-{window}-{part}.bin'
            packet=read(wire)
            recovered=restore_wire(window,part,packet,device) if restore_wire else packet
            if (pins[stem+'.bin']!=sha256(raw_blob).hexdigest() or device!=base.read(stem+'.device')
                    or recovered!=base.read(wire)):
                raise ValueError('device readback, packet or device result differs')
            if [reuse,pop,offers,checked,changed]!=[int(b[k]) for k in ('reuse','scalar_node','scalar_offers',
                                                                         'checked_words','changed_words')] or copied:
                raise ValueError('unexpected scalar writes or host copy')
            raw=words(raw_blob)
            stored,capacity,borrowed,count,table_capacity=s[2:]
            if part:
                captures=[]
                for suffix in ('.compact','.spans','.changes'):
                    blob=read(stem+suffix)
                    if pins[stem+suffix]!=sha256(blob).hexdigest():
                        raise ValueError('downloaded compact capture differs')
                    captures.append(words(blob))
                compact,directory,changes=captures
                if (restore(raw,first,compact,directory,changes)!=borrowed or count*4!=len(directory)
                        or 2*changed!=len(changes) or stored!=4*len(compact)):
                    raise ValueError('compact gather accounting')
            else:
                first=committed(raw,device)
                first_wire=len(packet)
                if borrowed or count:
                    raise ValueError('unexpected retention at first entry')
            mode,encoded,scanned,fallback,resident,corrections,audit,mirror,check=d[2:]
            size,retained,setup,encode,allocate,sync,back=v[2:]
            if (stored+borrowed!=len(raw_blob) or borrowed!=int(b['mirror_copy_bytes'])
                    or stored>capacity or count*16>table_capacity or mode!=part+1 or scanned or fallback
                    or corrections!=changed or size!=len(packet) or audit!=len(raw_blob)
                    or resident!=4*len(first) or retained!=(first_wire if part else 0)
                    or encoded!=int(b['encoded_fields'])):
                raise ValueError('transport accounting')
            rows.append(dict(phase=b['phase'],window=window,part=part,holdout=int(b['holdout']),start=int(b['start']),
                             committed=int(b['committed']),stop=int(b['stop']),checked_words=checked,changed_words=changed,
                             dense_bytes=len(raw_blob),gathered_bytes=stored,gather_capacity_bytes=capacity,
                             borrowed_bytes=borrowed,mirror_copy_bytes=copied,span_count=count,span_bytes=count*16,
                             span_capacity_bytes=table_capacity,input_bytes=size,result_bytes=int(b['result_bytes']),
                             gather_ns=g[2],pipeline_setup_ns=setup,encode_ns=encode,allocate_encode_commands_ns=allocate,
                             command_sync_ns=sync,readback_ns=back,host_mirror_ns=mirror,audit_bytes=audit,audit_ns=check))
    return rows
