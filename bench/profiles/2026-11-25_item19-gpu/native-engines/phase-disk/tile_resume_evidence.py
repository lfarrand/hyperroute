# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check the retained heap at an exterior minimum and the resumed Metal rows."""
from hashlib import sha256
from heapq import heappop, heappush
import math
from zipfile import ZipFile

from direct_refill_evidence import ledger
from patch_frontier_evidence import decode_rows, float32, words
from planar_fringe_evidence import DIRECTIONS, ROOT, layout, study as border_study
from plane_packet_evidence import commits


def keys(data):
    return [lo | hi << 32 for lo, hi in zip(data[::2], data[1::2], strict=True)]


def tile_labels(header, packet, inner, outer, fault, *, side=8):
    nx, ny, nl = header[3:6]
    y, x = divmod(fault % (nx*ny), nx)
    x0, y0 = packet[:2]
    pitch = side + 2
    lanes = pitch * pitch
    if (x0, y0) != (x//side*side, y//side*side) or len(packet) != 2+lanes*(6+9*nl):
        raise ValueError('promotion does not cover the actual exterior minimum')
    nt = header[15]//8
    directory = 30+2*header[26]+72+8*nl+3*header[25]+(2*header[20]+1)**2
    tiles = {t:i for i,t in enumerate(header[directory:directory+nt])}
    labels, interior = {}, set()
    matching_words = 0
    for i in range(lanes):
        dx, dy = i%pitch-1, i//pitch-1
        xx, yy = min(nx-1,max(0,x0+dx)), min(ny-1,max(0,y0+dy))
        cell = yy*nx+xx
        if 0<=dx<side and 0<=dy<side:
            interior.add(cell)
        tile = yy//8*((nx+7)//8)+xx//8
        if tile in tiles:
            offset = directory+nt+6*(64*tiles[tile]+8*(yy%8)+xx%8)
            if packet[2+6*i:8+6*i] != header[offset:offset+6]:
                raise ValueError('overlapping site fields disagree')
            matching_words += 6
        for layer in range(nl):
            node = layer*nx*ny+cell
            at = 2+6*lanes+9*(layer*lanes+i)
            record = packet[at:at+9]
            prior = inner.get(node, outer.get(node))
            if prior is not None:
                if prior != record:
                    raise ValueError('overlapping initial label differs')
                matching_words += 9
            labels[node] = record
    return labels, interior, matching_words*4


def verify_handoff(pending, heap, valid):
    mode, size, cache, fault, lo, hi = pending[:6]
    stored = keys(pending[6:])
    if ((mode, size, cache, fault) != (0,len(heap),valid,1) or sorted(stored)!=sorted(heap)
            or not stored or stored[0]!=heap[0] or stored[0]!=(lo | hi<<32)
            or any(stored[(i-1)//2]>stored[i] for i in range(1,len(stored)))):
        raise ValueError('retained queue or cache differs at the tile request')


def replay(header, fringe, packet, pending, rows, first, fault, stop, next_node, directions, scalar):
    _, selected, inner, outer = layout(header,fringe,16)
    promoted, interior, overlap = tile_labels(header,packet,inner,outer,pending[4])
    nx, ny = header[3:5]
    stride = nx*ny
    labels = promoted | outer | inner
    flags = {n:r[3] for n,r in labels.items()}
    heap = keys(header[30:30+2*header[26]])
    floor = header[28] | header[29]<<32
    valid = header[21]
    changed = set()
    resumed_changed = 0

    def boundary(resumed):
        while heap:
            k = heap[0]
            n = k & 0xffffffff
            if header[27] and k>=floor:
                return 'excluded queue key'
            if n not in inner and not (resumed and n%stride in interior):
                return 'exterior minimum'
            if not flags[n]&0x1000 and math.isfinite(float32(labels[n][8])):
                return 'eligible'
            heappop(heap)
        return 'empty'

    for i,(row,mask) in enumerate(zip(rows,directions,strict=True)):
        if i==first:
            if boundary(False)!='exterior minimum':
                raise ValueError('promotion before a clean exterior minimum')
            verify_handoff(pending,heap,valid)
        if boundary(i>=first)!='eligible' or heappop(heap)!=(row[0] | row[1]<<32):
            raise ValueError('resumed minimum differs from scalar')
        if i>=first and row[0] in changed:
            resumed_changed += 1
        layer, cell = divmod(row[0],stride)
        y, x = divmod(cell,nx)
        expected_mask = 0
        if not header[23] & (1<<layer):
            for d,(dx,dy) in enumerate(DIRECTIONS):
                xx, yy = x+dx, y+dy
                if not (header[8]<=xx<=header[10] and header[9]<=yy<=header[11]):
                    continue
                c = yy*nx+xx
                if c in selected and (i<first or c not in interior):
                    expected_mask |= 1<<d
        if mask!=expected_mask:
            raise ValueError('border access mask differs after promotion')
        flags[row[0]] |= 0x1000
        valid = row[3]
        for j in range(7,len(row),6):
            n, priority, _, _, _, label = row[j:j+6]
            flags[n] = label
            heappush(heap,n | priority<<32)
            if i<first and n in outer:
                changed.add(n)
    reason = boundary(True)
    if stop==1 and fault:
        if reason!='exterior minimum' or heap[0]&0xffffffff!=next_node:
            raise ValueError('final exterior minimum differs')
    elif stop==1 and reason=='eligible':
        expected = scalar[len(rows)]
        if heap[0] != (expected[0] | expected[1]<<32):
            raise ValueError('pending scalar key differs at the dependency exit')
        node = heap[0] & 0xffffffff
        layer, cell = divmod(node,stride)
        y, x = divmod(cell,nx)
        # Only planar lookups and the via occupancy scan can return this stop
        # from inside expand(). Planar lookups precede the occupancy scan.
        reason = 'via occupancy'
        for dx,dy in DIRECTIONS:
            xx,yy = x+dx,y+dy
            if header[23] & (1<<layer) or not (header[8]<=xx<=header[10] and header[9]<=yy<=header[11]):
                continue
            c = yy*nx+xx
            if c not in selected and layer*stride+c not in inner and layer*stride+c not in promoted:
                reason = 'planar neighbour'
                break
    elif not (stop==2 and reason=='excluded queue key'):
        raise ValueError('unexpected final stop')
    x0,y0 = packet[:2]
    for ceiling,row in enumerate(scalar[first:]):
        y,x = divmod(row[0]%stride,nx)
        if header[27] and (row[0] | row[1]<<32)>=floor:
            break
        if row[0] not in inner and not (x0<=x<x0+8 and y0<=y<y0+8):
            break
    else:
        ceiling = len(scalar)-first
    if len(rows)-first>ceiling:
        raise ValueError('resumed beyond the spatial or queue bound')
    return overlap, resumed_changed, reason, ceiling


def study(read):
    log = read('live/checks/video-0-metal.log').decode()
    actions = commits(log)
    events = ledger(log,'hr_tile_resume')
    clocks = ledger(log,'hr_parent_command')
    pins = dict(line.split(maxsplit=1)[::-1] for line in read('download-pins.txt').decode().splitlines())
    results = []
    with (ZipFile(ROOT/'m4-planar-fringe-entry.zip') as previous, ZipFile(ROOT/'m4-patch-occupancy-halo.zip') as halo,
          ZipFile(ROOT/'m4-patch-frontier.zip') as fixed, ZipFile(ROOT/'m4-long-patch-prefix.zip') as long,
          ZipFile(ROOT/'m4-pop-callbacks.zip') as callbacks):
        for base, event, clock in zip(border_study(previous.read,entry=True), events, clocks, strict=True):
            w,p,first,count,stop,fault,next_node,*ns = event
            stem,ref = f'tiles-{w}-{p}', f'patch-{w}-{p}.oracle'
            raw = halo.read(stem+'.bin')
            if (base['window'],base['part'],base['committed'])!=(w,p,first) or pins[stem+'.bin']!=sha256(raw).hexdigest():
                raise ValueError('wrong original frontier')
            for suffix in ('.fringe','.parents'):
                if read(stem+suffix)!=previous.read(stem+suffix):
                    raise ValueError('initial side packet differs')
            header = words(raw)
            saved = words(read(stem+'.device'))
            rows = decode_rows(saved[2:])
            scalar = decode_rows(words(fixed.read('capture/'+ref)+long.read(ref)))
            if (tuple(saved[:2])!=(count,stop) or rows!=scalar[:count] or len(rows)!=count or not first<count<=1024
                    or rows[:first]!=decode_rows(words(previous.read(stem+'.device'))[2:])):
                raise ValueError('device rows differ from the scalar continuation')
            cb = callbacks.read(f'callbacks-{w}.bin')
            start = 8193 if p==0 else 3*len(cb)//4
            batch,*entries = actions.pop((w,p))
            if batch.split()[1:]!=list(map(str,(w,p,count,stop,len(raw)))):
                raise ValueError('batch does not match device results')
            result_words = 0
            for i,(row,line) in enumerate(zip(rows,entries,strict=True)):
                fields = list(map(int,line.split()[1:]))
                if (fields[:6]!=[w,p,start+i,row[0]|row[1]<<32,row[2],row[4]]
                        or not row[2]<=fields[6]<=11 or row[4]!=bool(cb[start+i-1]&8)):
                    raise ValueError('live work or ordering differs')
                if i>=first:
                    result_words += len(row)+1+fields[6]
            if len(ns)!=6 or min(ns)<0 or clock[:2]!=[w,p] or clock[3:5]!=[ns[0]+ns[4],ns[1]+ns[5]]:
                raise ValueError('command timings disagree')
            packet, pending = (words(read(stem+s)) for s in ('.promotion','.pending'))
            directions = words(read(stem+'.directions'))
            old_walks = previous.read(stem+'.walks')
            walks = words(read(stem+'.walks'))
            if (walks[:len(old_walks)//4] != words(old_walks) or len(walks)%3
                    or any(not first<=i<count for i in walks[len(old_walks)//4::3])):
                raise ValueError('external parent trace differs across handoff')
            overlap, changed, boundary, ceiling = replay(header,words(read(stem+'.fringe')),packet,pending,
                                                         rows,first,fault,stop,next_node,directions,scalar)
            results.append(dict(phase=base['phase'],window=w,part=p,holdout=base['holdout'],first=first,
                                committed=count,additional=count-first,spatial_ceiling=ceiling,boundary=boundary,x=packet[0],y=packet[1],
                                pending_keys=pending[1],retained_border_pops=changed,refill_bytes=4*len(packet),
                                overlapping_bytes=overlap,queue_audit_bytes=4*len(pending),
                                added_result_bytes=4*result_words,first_setup_ns=ns[0],first_wait_ns=ns[1],
                                audit_ns=ns[2],gather_ns=ns[3],refill_setup_ns=ns[4],refill_wait_ns=ns[5],
                                final_read_ns=clock[5]))
    if actions:
        raise ValueError('unexpected live handoff')
    return results
