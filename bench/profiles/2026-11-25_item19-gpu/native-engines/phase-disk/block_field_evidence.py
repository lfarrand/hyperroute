# SPDX-License-Identifier: AGPL-3.0-or-later
"""Replay resident coarse-square bounds and verify their use in the live StudyPC route."""
import csv
import hashlib
import json
import struct
from zipfile import ZipFile

from direct_refill_evidence import ledger
from forward_residuals_evidence import ROOT, words
from goal_box_evidence import float_word
from refill_entry_sample import selected_windows, selection, window_modes


def samples():
    original = selection()
    excluded = {r['ordinal'] for r in original}
    excluded.update(w['ordinal'] for holdout in (False, True) for w in selected_windows(holdout))
    result = {r['ordinal']:(r['phase'], 'paired') for r in original if r['phase']=='second chance'}
    modes = window_modes()
    for phase in ('negotiation','second chance'):
        pool = [r for r in modes if r['family']==phase and r['count']>=9217 and r['ordinal'] not in excluded
                and (r['layers'],r['disk'],r['neck'],r['count_dom'])==(4,1,0,0)]
        for i in range(6):
            result[pool[(2*i+1)*len(pool)//12]['ordinal']] = (phase,'held-out')
    return result, {r['ordinal']:r['count'] for r in modes}


def expand(packet, resident):
    """A resident slot belongs to one tile throughout a backward-field generation."""
    nx,ny,gx0,gy0,gx1,gy1,lo,hi,nt,nl,stage,x0,y0,x1,y1,old = packet[:16]
    if (nl!=4 or stage not in (0,1) or not 0<nt<=81 or not 0<=x0<=gx0<=gx1<=x1<nx
            or not 0<=y0<=gy0<=gy1<=y1<ny or old!=len(resident)):
        raise ValueError('invalid dimensions, stage or resident generation')
    keys = packet[16:16+nt]
    tiles = [key>>8 for key in keys]
    bx = (nx+7)//8
    if len(tiles)!=nt or tiles!=sorted(set(tiles)) or tiles[-1]>=bx*((ny+7)//8):
        raise ValueError('invalid tile directory')
    weight, = struct.unpack('<d',struct.pack('<II',lo,hi))
    cursor = 16+nt
    for tile,key in zip(tiles,keys):
        slot = key&255
        if not stage:
            if slot or old:
                raise ValueError('inactive heuristic references storage')
            continue
        if slot==len(resident):
            field = packet[cursor:cursor+16]
            if len(field)!=16 or slot>=162 or any(pair[0]==tile for pair in resident):
                raise ValueError('invalid appended field')
            resident.append((tile,field))
            cursor += 16
        if slot>=len(resident) or resident[slot][0]!=tile:
            raise ValueError('tile slot identity differs')
    if cursor!=len(packet):
        raise ValueError('unused square bounds')
    output = []
    for layer in range(nl):
        for key in keys:
            tile = key>>8
            for lane in range(64):
                x=min(nx-1,tile%bx*8+lane%8)
                y=min(ny-1,tile//bx*8+lane//8)
                dx,dy=max(0,gx0-x,x-gx1),max(0,gy0-y,y-gy1)
                mn,mx=sorted((dx,dy))
                base=float_word((mx-mn+mn*1.41421356237309504880)*weight)
                if stage and x0<=x<=x1 and y0<=y<=y1:
                    bound=resident[key&255][1][4*layer+2*((y%8)//4)+(x%8)//4]
                    if bound>0x7f800000:
                        raise ValueError('invalid nonnegative square bound')
                    base=max(base,bound)
                output.append(base)
    return tuple(output)


def study(read):
    log=read('checks/video-0-hip.log').decode()
    if log.splitlines().count('hr_block_device AMD Radeon RX 9070 XT gfx1201')!=1:
        raise ValueError('unexpected device')
    pinned=json.loads(read('download-pins.json'))
    chosen,counts=samples()
    expected=[(w,at) for w in sorted(chosen) for at in (8193,9217) if counts[w]>=at]
    uses=ledger(log,'hr_block_use')
    allowances=json.loads((ROOT/"studypc-current-label-link.json").read_bytes())["trials"]
    rows=[]
    with ZipFile(ROOT/'studypc-goal-box.zip') as prior:
        controls={int(r['window']):r for r in csv.DictReader(prior.read('entries.csv').decode().splitlines())}
        for key,gather,event,use in zip(expected,ledger(log,'hr_block_pack'),ledger(log,'hr_block_field'),uses,strict=True):
            w,at=key
            if (tuple(event[:2])!=key or tuple(gather[:2])!=key or tuple(use[:2])!=key or
                    min(gather[2:]+event[2:]+use[2:])<0):
                raise ValueError('window, pop boundary or counters differ')
            def capture(suffix):
                name=f'tiles-{w}-{at}.block-{suffix}'
                data=read(name)
                if hashlib.sha256(data).hexdigest()!=pinned[name]:
                    raise ValueError('capture differs')
                return data
            packet=words(capture('wire'))
            device=capture('device')
            if at==8193 or packet[15]==0:
                resident=[]
            old=len(resident)
            output=expand(packet,resident)
            if words(device)!=output or (len(packet)*4,len(device))!=tuple(event[2:4]):
                raise ValueError('device output or transfer length differs')
            phase,sample=chosen[w]
            if packet[10] != int(phase=='second chance'):
                raise ValueError('unexpected heuristic stage')
            row=dict(phase=phase,sample=sample,window=w,pop=at,stage=packet[10],tiles=packet[8],
                     prior_slots=old,installed_tiles=len(resident)-old,
                     reused_tiles=(packet[8]-len(resident)+old if packet[10] else 0),
                     upload_bytes=event[2],readback_bytes=event[3],scalar_checked_lookups=use[2],
                     off_tile_lookups=use[3],select_ns=gather[2],pack_ns=gather[3],
                     host_setup_ns=event[4],reserve_ns=event[5],pinned_copy_ns=event[6],
                     enqueue_ns=event[7],sync_ns=event[8],audit_download_ns=event[9],
                     submit_to_ready_ns=event[7]+event[8],original_corrections_wire_bytes=None,
                     old_core_removable_bytes=None)
            if sample=='paired' and at==8193:
                if device!=prior.read(f'tiles-{w}.goal-device'):
                    raise ValueError('original live heuristic differs')
                c=controls[w]
                row['original_corrections_wire_bytes']=int(c['actual_wire_bytes'])
                row['old_core_removable_bytes']=int(c['removable_indices'])+int(c['exclusive_definitions'])
            # Grant the interval every remaining accepted pop up to the next boundary,
            # including pops outside the selected tiles. This is an optimistic allowance.
            span = min(1024,counts[w]-at+1)
            row['maximum_credited_pops']=span
            for trial in allowances:
                row[f"budget_ns_r{trial['round']}"]=span*trial[phase]['allowance_ns_per_pop']
            rows.append(row)
    return rows
