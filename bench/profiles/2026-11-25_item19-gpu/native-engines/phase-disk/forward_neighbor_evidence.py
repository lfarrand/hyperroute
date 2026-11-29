# SPDX-License-Identifier: AGPL-3.0-or-later
"""Verify consecutive live uploads against independent CPU continuations and cold encoding."""
from hashlib import sha256
from pathlib import Path
import struct
import subprocess
from tempfile import TemporaryDirectory
from zipfile import ZipFile

from forward_neighbor_study import ROOT, START, LIMIT, cases
from forward_residuals_ablation import DRIVER
from forward_residuals_evidence import fields, verify, words
from patch_frontier_evidence import decode_rows, reopen_patch
from plane_packet_evidence import commits


def cold_packets(read, raw):
    driver = DRIVER.replace('auto wire=encoder.pack(input);',
                            'encoder.previous.clear();\n        auto wire=encoder.pack(input);')
    with TemporaryDirectory() as td:
        root = Path(td)
        (root/'forward_vectors.hpp').write_bytes(read('live/source/src/forward_vectors.hpp'))
        (root/'driver.cpp').write_text(driver)
        subprocess.run(['c++','-std=c++17','-O2','driver.cpp','-o','driver'],cwd=root,check=True)
        stream = b''.join(struct.pack('<I',len(blob)//4)+blob for blob in raw.values())
        encoded = subprocess.run([root/'driver'],input=stream,stdout=subprocess.PIPE,check=True).stdout
    result = {}
    i = 0
    for key in raw:
        length, = struct.unpack_from('<I',encoded,i)
        result[key] = encoded[i+4:i+4+length]
        i += 4+length
    if i!=len(encoded):
        raise ValueError('unexpected cold packet lengths')
    return result


def comparison(dense, previous):
    current = {}
    for base,(stride,length,key,_) in fields(dense):
        if key is not None:
            current[key]=dense[base:base+stride*length:stride]
    common = current.keys() & previous.keys()
    equal = sum(current[k]==previous[k] for k in common)
    changes = sum(sum(a!=b for a,b in zip(current[k],previous[k],strict=True))
                  for k in common if current[k]!=previous[k])
    return current, dict(added_fields=len(current)-len(common), same_fields=equal,
                         changed_fields=len(common)-equal, changed_field_words=changes)


def study(read):
    log = read('live/checks/video-0-metal.log').decode()
    windows = cases()
    keys = [(s['ordinal'],p) for s in windows for p in (0,1)]
    def ledger(tag):
        lines = [list(map(int,s.split()[1:])) for s in log.splitlines() if s.startswith(tag+' ')]
        if [tuple(line[:2]) for line in lines] != keys:
            raise ValueError(tag+' handoff sequence')
        return {tuple(line[:2]):line[2:] for line in lines}
    entries, times, gathers = map(ledger,('hr_neighbor_entry','hr_vector_wire','hr_forward_gather'))
    raw = {k:read('tiles-%d-%d.bin'%k) for k in keys}
    cold = cold_packets(read,raw)
    actions = commits(log)
    if set(actions)!=set(keys):
        raise ValueError('unexpected live commits')
    rows = []
    with (ZipFile(ROOT/'m4-patch-frontier.zip') as initial, ZipFile(ROOT/'m4-long-patch-prefix.zip') as extra,
          ZipFile(ROOT/'m4-pop-callbacks.zip') as callbacks):
        for s in windows:
            window = s['ordinal']
            oracle_name = f'patch-{window}-0.oracle'
            cpu = decode_rows(words(initial.read('capture/'+oracle_name)+extra.read(oracle_name)))
            mask = callbacks.read(f'callbacks-{window}.bin')
            if len(cpu)!=1024:
                raise ValueError('incomplete independent continuation')
            at = START
            prior, prior_fields, kept = {}, {}, 0
            for part in (0,1):
                k = window,part
                stem = f'{window}-{part}'
                blob = raw[k]
                dense = words(blob)
                wire = read('wire-'+stem+'.bin')
                device = read('tiles-'+stem+'.device')
                count,stop = struct.unpack_from('<II',device)
                if entries[k]!=[at,count] or dense[:3]!=(3,window,part):
                    raise ValueError('adjacent entry boundary differs')
                index, stats = verify(wire,blob,prior)
                verify(cold[k],blob,{})
                if len(cold[k])-len(wire)!=stats['avoided_definition_bytes']:
                    raise ValueError('cold encoding differs from referenced definitions')
                current, overlap = comparison(dense,prior_fields)
                # The scalar replay needs original keys, writable tiles and labels only.
                # Remove the read-only via halo and retain the independently checked via results.
                tiles = dense[15]//8
                end = 30+2*dense[26]+72+8*dense[5]+3*dense[25]+(2*dense[20]+1)**2+tiles
                end += tiles*64*(6+9*dense[5])
                tiled = bytearray(blob[:4*end])
                struct.pack_into('<I',tiled,0,2)
                struct.pack_into('<I',tiled,4*12,0)
                offset = at-8193
                reference = b''.join(struct.pack(f'<{len(r)}I',*r) for r in cpu[offset:offset+LIMIT])
                audited, expected = reopen_patch(tiled,reference,device,mask,at,limit=LIMIT)
                lines = [v.split() for v in actions[k]]
                if lines[0]!=list(map(str,('hr_patch_batch',window,part,count,stop,len(blob)))) or len(lines)!=1+count:
                    raise ValueError('live batch mismatch')
                probes = 0
                for j,(event,r) in enumerate(zip(lines[1:],expected,strict=True)):
                    probe_count = int(event[-1])
                    if (event[:-1]!=list(map(str,('hr_patch_commit',window,part,at+j,r[0]|(r[1]<<32),r[2],r[4])))
                            or not r[2]<=probe_count<=11):
                        raise ValueError('ordered commit differs from scalar')
                    probes += probe_count
                size,retained,setup,encode,upload,sync,back = times[k]
                gather, = gathers[k]
                if (size,retained)!=(len(wire),kept) or min(times[k]+[gather])<0:
                    raise ValueError('invalid upload sizes or clocks')
                rows.append(dict(phase=s['phase'],window=window,part=part,holdout=int(s['holdout']),
                                 start=at,committed=count,stop=stop,offers=audited['offers'],dense_bytes=len(blob),
                                 retained_input_bytes=kept,input_bytes=size,cold_bytes=len(cold[k]),
                                 result_bytes=len(device)+4*(count+probes),**stats,**overlap,gather_ns=gather,
                                 pipeline_setup_ns=setup,encode_ns=encode,allocate_encode_commands_ns=upload,
                                 command_sync_ns=sync,readback_ns=back,wire_sha256=sha256(wire).hexdigest(),
                                 cold_sha256=sha256(cold[k]).hexdigest()))
                prior,prior_fields,kept=index,current,len(wire) if index else 0
                at += count+1
    return rows
