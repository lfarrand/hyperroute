# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reopen the bounded Metal dictionary and both sides of each video handoff."""
from hashlib import sha256
import json
from pathlib import Path
import struct
import subprocess
from tempfile import TemporaryDirectory
from zipfile import ZipFile

from direct_refill_evidence import ledger
from forward_residuals_ablation import DRIVER
from forward_residuals_evidence import PREVIOUS, ROOT, verify, words
from rank_refill_evidence import study as replay
from refill_entry_sample import selection

CAPACITY = 262144  # uint32 words in one MiB


def cold_controls():
    """Encode the same inputs with the original encoder, cold at every part-zero entry."""
    samples = selection()
    stream = bytearray()
    with ZipFile(ROOT/'m4-rank-refills.zip') as captures:
        for sample in samples:
            raw = captures.read(f"live/tiles-{sample['ordinal']}-0.bin")
            stream.extend(struct.pack('<I',len(raw)//4))
            stream.extend(raw)
    with TemporaryDirectory() as tmp, ZipFile(ROOT/'m4-forward-residuals.zip') as original:
        folder = Path(tmp)
        (folder/'forward_vectors.hpp').write_bytes(original.read('live/source/src/forward_vectors.hpp'))
        (folder/'driver.cpp').write_text(DRIVER)
        subprocess.run(['c++','-std=c++17','-O2','driver.cpp','-o','driver'],cwd=folder,check=True)
        output = subprocess.run([folder/'driver'],input=stream,stdout=subprocess.PIPE,check=True).stdout
    result = {}
    at = 0
    for sample in samples:
        length, = struct.unpack_from('<I',output,at)
        wire = output[at+4:at+4+length]
        if len(wire)!=length:
            raise ValueError('short cold control packet')
        result[str(sample['ordinal'])] = dict(size=length,sha256=sha256(wire).hexdigest())
        at += length+4
    if at!=len(output):
        raise ValueError('extra cold control packet')
    return result


def study(read):
    shared = json.loads(read('shared-files.json'))
    downloads = {name:digest for digest,name in (line.split(maxsplit=1)
                 for line in read('download-pins.txt').decode().splitlines())}
    cold = json.loads(read('cold-controls.json'))
    charges = json.loads((ROOT/'studypc-current-label-link.json').read_bytes())
    events = ledger(read('live/checks/video-0-metal.log').decode(),'hr_field_arena')
    prior, origins = {}, {}
    all_fields = {}
    all_field_bytes = 0
    epoch = used = 0
    result = []
    with ZipFile(ROOT/'m4-rank-refills.zip') as original:
        expected = {n.removeprefix('live/') for n in original.namelist() if n.startswith('live/tiles-')}
        expected.update(n.removesuffix('.bin')+'.audit' for n in tuple(expected) if n.endswith('.bin'))
        if set(shared)!=expected:
            raise ValueError('incomplete handoff or dense readback references')
        for name,digest in shared.items():
            ref = name.removesuffix('.audit')+'.bin' if name.endswith('.audit') else name
            if downloads[name]!=digest or sha256(original.read('live/'+ref)).hexdigest()!=digest:
                raise ValueError('device readback or handoff differs')

        def current(name):
            if name.startswith('oracle/'):
                return original.read(name)
            path = name.removeprefix('live/')
            return original.read(name) if path in shared else read(path)

        for base,event in zip(replay(current),events,strict=True):
            w,now,start,end,entries,size,init_ns,encode_ns,setup_ns,wait_ns = event
            if w!=base['ordinal'] or now not in (epoch,epoch+1) or not 0<=start<=end<=CAPACITY:
                raise ValueError('invalid dictionary lifetime')
            if (start!=(used if now==epoch else 0) or min(init_ns,encode_ns,setup_ns,wait_ns)<0
                    or wait_ns!=base['wait_ns'] or abs(init_ns+encode_ns+setup_ns-base['setup_ns'])>2):
                raise ValueError('entry position or clock differs')
            name = f'tiles-{w}-0'
            dense = original.read('live/'+name+'.bin')
            wire = read(name+'.wire')
            packet = words(wire)
            old = prior if now==epoch else {}
            try:
                fresh,stats = verify(wire,dense,old)
            except KeyError as error:
                raise ValueError('undefined retained field') from error
            payload = 0 if stats['literal'] else stats['definition_bytes']//4
            if end!=start+payload or len(wire)!=size or entries!=len(old)+len(fresh):
                raise ValueError('directory or upload accounting differs')
            if now!=epoch:
                existing = {values for values,_ in prior.values()}
                needed = sum(length for values,length in fresh.values() if values not in existing)
                if used+needed<=CAPACITY:
                    raise ValueError('unnecessary dictionary reset')
                prior,origins = {},{}
            avoided = stats['avoided_definition_bytes']
            cold_bytes = min(len(dense)+16,size+avoided)
            control = cold[str(w)]
            if cold_bytes!=control['size'] or (not old and sha256(wire).hexdigest()!=control['sha256']):
                raise ValueError('cold encoding differs')
            ref_start = 4+packet[2]+2*words(dense)[12]
            borrowed = {ref & ~PREVIOUS for ref in packet[ref_start:packet[3]] if ref & PREVIOUS}
            cross_phase = sum(4*prior[key][1] for key in borrowed if origins[key]!=base['phase'])
            # A larger dictionary could only save newly transmitted definitions
            # whose complete, parent-recoded fields appeared before a reset.
            reset_cost = 0
            for values,length in fresh.values():
                if values in all_fields:
                    if all_fields[values]!=length:
                        raise ValueError('same field has different encoded lengths')
                    reset_cost += 4*length
                else:
                    all_fields[values] = length
                    all_field_bytes += 4*length
            for offset,definition in fresh.items():
                key = start+offset
                if key in prior:
                    raise ValueError('overwrote a retained definition')
                prior[key] = definition
                origins[key] = base['phase']
            side = base['initial_input_bytes']-len(dense)
            total_in = size+side+base['packed_bytes']
            useful = base['initial_result_bytes']+base['added_result_bytes']
            row = dict(phase=base['phase'],window=w,epoch=now,arena_start_bytes=4*start,arena_end_bytes=4*end,
                       retained_definitions=entries,previous_refs=stats['previous_refs'],new_definitions=len(fresh),
                       unbounded_wire_bytes=size-reset_cost,unbounded_dictionary_bytes=all_field_bytes,
                       cross_phase_savings_bytes=cross_phase,dense_bytes=len(dense),cold_bytes=cold_bytes,
                       wire_bytes=size,new_definition_bytes=4*payload,g_first_use_bytes=stats['g_definition_bytes'],
                       parent_first_use_bytes=stats['parent_definition_bytes'],side_bytes=side,refill_bytes=base['packed_bytes'],
                       total_input_bytes=total_in,useful_result_bytes=useful,committed=base['committed'],
                       first_setup_ns=setup_ns,init_ns=init_ns,encode_ns=encode_ns,first_wait_ns=wait_ns,
                       refill_setup_ns=base['refill_setup_ns'],refill_wait_ns=base['refill_wait_ns'])
            for trial in charges['trials']:
                row[f"margin_ns_r{trial['round']}"] = (base['committed']*trial[base['phase']]['allowance_ns_per_pop']
                    -(total_in+useful)/charges['one_way_GB_s_before_protocol'])
            result.append(row)
            used,epoch = end,now
    return result
