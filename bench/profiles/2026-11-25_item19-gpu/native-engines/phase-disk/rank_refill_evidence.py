# SPDX-License-Identifier: AGPL-3.0-or-later
"""Replay the two independent full-route captures at the preselected forward entries."""
from heapq import heappop, heappush
import json
import math

from clock_modes import window_modes
from direct_refill_evidence import ledger
from patch_frontier_evidence import decode_rows, float32, words
from planar_fringe_evidence import DIRECTIONS, ROOT, layout
from plane_packet_evidence import commits
from refill_entry_sample import selection
from tile_refill_fields import verify_packet
from tile_resume_evidence import keys, tile_labels, verify_handoff

STOPS = ('limit','outside','queue floor','geometry','parent','goal','empty')


def verify_queue(header, fringe, oracle, rows, first, stop, pending, dense, directions, side):
    _, selected, core, border = layout(header,fringe,16)
    nx, ny = header[3:5]
    stride = nx*ny
    heap = keys(header[30:30+2*header[26]])
    if heap!=sorted(heap):
        raise ValueError('entry heap is unordered')
    floor = header[28] | header[29]<<32 if header[27] else 1<<64
    labels = core | border
    flags = {n:v[3] for n,v in labels.items()}
    interior = set()
    valid = header[21]
    queued = on_tile = 0

    def minimum():
        while heap:
            k = heap[0]
            n = k & 0xffffffff
            if k>=floor:
                return 'queue floor'
            if n not in core and n%stride not in interior:
                return 'exterior minimum'
            if not flags[n]&0x1000 and math.isfinite(float32(labels[n][8])):
                return 'eligible'
            heappop(heap)
        return 'empty'

    for i in range(len(rows)+1):
        if i==first and dense:
            if minimum()!='exterior minimum':
                raise ValueError('refill before a clean suspension')
            verify_handoff(pending,heap,valid)
            fresh,interior,_ = tile_labels(header,dense,core,border,pending[4],side=side)
            # A record already in the fringe keeps its committed updates.
            for n,record in fresh.items():
                if n not in labels:
                    labels[n]=record
                    flags[n]=record[3]
            cutoff = min((k for k in heap if (k&0xffffffff) not in core and
                          (k&0xffffffff)%stride not in interior),default=floor)
            covered = [k for k in heap if k<min(floor,cutoff)]
            queued = len(covered)
            on_tile = sum((k&0xffffffff) not in core for k in covered)
        if i==len(rows):
            break
        row = rows[i]
        n = row[0]
        if minimum()!='eligible' or heappop(heap)!=(n | row[1]<<32):
            raise ValueError('accepted key differs from the retained minimum')
        layer, cell = divmod(n,stride)
        y, x = divmod(cell,nx)
        mask = 0
        if not header[23] & (1<<layer):
            for d,(dx,dy) in enumerate(DIRECTIONS):
                xx, yy = x+dx, y+dy
                if header[8]<=xx<=header[10] and header[9]<=yy<=header[11]:
                    dest = yy*nx+xx
                    if dest in selected and dest not in interior:
                        mask |= 1<<d
        if directions[i]!=mask:
            raise ValueError('incorrect border direction mask')
        flags[n] |= 0x1000
        valid = row[3]
        for j in range(7,len(row),6):
            dest,priority,_,_,_,label = row[j:j+6]
            flags[dest]=label
            heappush(heap,dest | priority<<32)

    reason = minimum()
    if stop==0:
        if len(rows)!=1024:
            raise ValueError('device stopped before its cap')
        reason='limit'
    elif reason=='eligible':
        if len(oracle)<=len(rows) or heap[0]!=(oracle[len(rows)][0] | oracle[len(rows)][1]<<32):
            raise ValueError('next scalar minimum differs')
        if stop not in (1,3,4,5) or (stop==5)!=bool(flags[heap[0]&0xffffffff]&0x200):
            raise ValueError('unexpected stop on a resident node')
        reason='spatial dependency' if stop==1 else STOPS[stop]
    elif stop!={'empty':6,'queue floor':2,'exterior minimum':1}[reason]:
        raise ValueError('final queue boundary differs')
    return queued,on_tile,reason,heap[0]&0xffffffff if reason=='exterior minimum' else None


def study(read, *, samples=None, side=8):
    log = read('live/live/checks/video-0-metal.log').decode()
    selection_rows = selection() if samples is None else samples
    modes = window_modes()
    batches = commits(log)
    refill_rows = ledger(log,'hr_tile_resume')
    refills = {r[0]:r for r in refill_rows}
    if len(refills)!=len(refill_rows):
        raise ValueError('duplicate refill')
    link = json.loads((ROOT/'studypc-current-label-link.json').read_bytes())
    result = []
    events = (ledger(log,tag) for tag in ('hr_rank_entry','hr_parent_command','hr_fringe','hr_parent_gather'))
    for sample,entry,command,edge,gathered in zip(selection_rows,*events,strict=True):
        w,first,first_stop,resumed,count,stop,setup,wait = entry
        if (w!=sample['ordinal'] or not 0<=stop<len(STOPS) or not 0<=first_stop<len(STOPS)
                or resumed not in (0,1) or command[:2]!=[w,0]):
            raise ValueError('unexpected selected window')
        stem = f'live/tiles-{w}-0'
        header,fringe,device,pending,wire,decoded = (words(read(stem+s)) for s in
                                                   ('.bin','.fringe','.device','.pending','.packed','.decoded'))
        parents,directions,walks = (words(read(stem+s)) for s in ('.parents','.directions','.walks'))
        external = set(parents[1::2])
        if (header[:3]!=(3,w,0) or edge[:5]!=[w,0,*fringe[:2],4*len(fringe)] or gathered[:2]!=[w,0]
                or gathered[4]!=4*len(parents) or len(parents)!=1+2*parents[0] or sorted(external)!=list(parents[1::2])
                or len(directions)!=count or len(walks)%3 or command[2]!=4096*(1+header[20])):
            raise ValueError('initial packet or probe counts differ')
        for idx,depth,node in zip(walks[::3],walks[1::3],walks[2::3],strict=True):
            if idx>=count or depth>=header[20] or node not in external:
                raise ValueError('invalid external parent probe')
        oracle = decode_rows(words(read(f'oracle/patch-{w}-0.oracle')))
        rows = decode_rows(device[2:])
        if (len(oracle)!=min(1024,modes[w]['count']-8192) or device[:2]!=(count,stop)
                or len(rows)!=count or rows!=oracle[:count] or not 0<=first<=count):
            raise ValueError('device expansion differs from independent CPU answers')
        batch,*entries = batches.pop((w,0))
        if batch.split()[1:]!=list(map(str,(w,0,count,stop,4*len(header)))):
            raise ValueError('entry ledger differs')
        initial_result=8
        extra_result=0
        for i,(row,line) in enumerate(zip(rows,entries,strict=True)):
            fields = list(map(int,line.split()[1:]))
            if fields[:6]!=[w,0,8193+i,row[0]|row[1]<<32,row[2],row[4]] or not row[2]<=fields[6]<=11:
                raise ValueError('host replay differs')
            size = 4*(len(row)+1+fields[6])
            if i<first:
                initial_result+=size
            else:
                extra_result+=size
        dense=()
        audit=gather=refill_setup=refill_wait=changes=0
        if resumed:
            event=refills.pop(w)
            if first_stop!=1 or event[:5]!=[w,0,first,count,stop]:
                raise ValueError('unexpected refill ledger')
            if len(event)!=13 or event[7:9]!=[setup,wait]:
                raise ValueError('first dispatch clock mismatch')
            audit,gather,refill_setup,refill_wait=event[-4:]
            dense=words(read(stem+'.promotion'))
            changes=verify_packet(header,fringe,dense,rows[:first],wire,decoded,side=side)['changed_words']
        elif first!=count or stop!=first_stop or wire or decoded or pending!=(0,)*6:
            raise ValueError('unexpected second packet after fallback')
        queued,on_tile,reason,exterior=verify_queue(header,fringe,oracle,rows,first,stop,pending,dense,directions,side)
        if resumed and event[5:7]!=[int(exterior is not None),exterior or 0]:
            raise ValueError('final fault state mismatch')
        if (min(setup,wait,audit,gather,refill_setup,refill_wait,command[5],gathered[5],edge[5])<0
                or command[3:5]!=[setup+refill_setup,wait+refill_wait]):
            raise ValueError('component clock mismatch')
        result.append(dict(**sample,initial=first,initial_stop='exterior minimum' if resumed else reason,
                           resumed=resumed,additional=count-first,committed=count,final_stop=reason,
                           initial_input_bytes=4*(len(header)+len(fringe))+4*len(parents),
                           initial_result_bytes=initial_result,packed_bytes=4*len(wire),added_result_bytes=extra_result,
                           pending_keys=pending[1],covered_keys=queued,covered_on_tile=on_tile,changed_words=changes,
                           checkpoint_bytes=4*len(pending) if resumed else 0,checkpoint_ns=audit,
                           decode_audit_bytes=4*len(decoded),parent_gather_ns=gathered[5],fringe_gather_ns=edge[5],
                           setup_ns=setup,wait_ns=wait,gather_pack_ns=gather,refill_setup_ns=refill_setup,
                           refill_wait_ns=refill_wait,read_ns=command[5]))
        for trial in link['trials']:
            margin = ((count-first)*trial[sample['phase']]['allowance_ns_per_pop'] -
                      (4*len(wire)+extra_result)/link['one_way_GB_s_before_protocol'])
            result[-1][f"refill_margin_ns_r{trial['round']}"] = margin if resumed else None
    if batches or refills:
        raise ValueError('unaccounted device work')
    return result
