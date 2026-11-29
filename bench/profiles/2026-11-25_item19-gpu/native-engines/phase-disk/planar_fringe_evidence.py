# SPDX-License-Identifier: AGPL-3.0-or-later
"""Verify outer planar reads, offers, and queue order against a separate scalar route."""
from contextlib import nullcontext
from ctypes import c_float
from hashlib import sha256
import json
import math
from pathlib import Path
import struct
from zipfile import ZipFile

from direct_refill_evidence import ledger
from patch_frontier_evidence import decode_rows, float32, reopen_patch, words
from plane_packet_evidence import commits

ROOT = Path(__file__).resolve().parent
DIRECTIONS = ((1,0),(1,1),(0,1),(-1,1),(-1,0),(-1,-1),(0,-1),(1,-1))


def entry_distances(raw, cells):
    nx, ny = raw[3:5]
    keys = {divmod(node % (nx*ny), nx) for node in raw[30:30+2*raw[26]:2]}
    return {c: min(max(abs(c//nx-y), abs(c%nx-x)) for y, x in keys) for c in cells}


def read_cells(raw, rows, directions):
    nx, ny = raw[3:5]
    for row, mask in zip(rows, directions, strict=True):
        origin = row[0] % (nx*ny)
        yield {origin+dy*nx+dx for d,(dx,dy) in enumerate(DIRECTIONS) if mask & (1<<d)}


def calibration_radius(reference, halo):
    stem = 'tiles-20355-0'
    raw = words(halo.read(stem+'.bin'))
    rows = decode_rows(words(reference.read(stem+'.device'))[2:])
    used = set().union(*read_cells(raw, rows, words(reference.read(stem+'.directions'))))
    farthest = max(entry_distances(raw, used).values())
    return next(radius for radius in (1, 4, 8, 16) if radius >= farthest)


def subset(packet, cells):
    count = packet[0]
    start = 2 + 3*count
    directory, labels = [], []
    for cell, mask, offset in zip(packet[2:start:3], packet[3:start:3], packet[4:start:3], strict=True):
        if cell in cells:
            directory.extend((cell, mask, len(labels)//9))
            at = start + 9*offset
            labels.extend(packet[at:at+9*mask.bit_count()])
    return (len(directory)//3, len(labels)//9, *directory, *labels)


def layout(raw, packet, radius=None):
    nx,ny,layers = raw[3:6]
    xmin,ymin,xmax,ymax = raw[8:12]
    side = 2*raw[20]+1
    start = 30+2*raw[26]+72+8*layers+3*raw[25]+side*side
    tiles = raw[start:start+raw[15]//8]
    core = {}
    for i,tile in enumerate(tiles):
        ty,tx = divmod(tile,(nx+7)//8)
        for lane in range(64):
            x,y = tx*8+lane%8,ty*8+lane//8
            if x<nx and y<ny:
                core[y*nx+x] = i*64+lane
    cells = {yy*nx+xx for cell in core for dx,dy in DIRECTIONS
             if xmin <= (xx:=cell%nx+dx) <= xmax and ymin <= (yy:=cell//nx+dy) <= ymax} - core.keys()
    selected = cells if radius is None else {c for c,d in entry_distances(raw, cells).items() if d <= radius}
    count,nodes = packet[:2]
    directory = 2+3*count
    if len(packet)!=directory+9*nodes or list(packet[2:directory:3])!=sorted(selected):
        raise ValueError('incorrect border extent or coordinates')
    outer = {}
    for cell,mask,pos in zip(packet[2:directory:3],packet[3:directory:3],packet[4:directory:3],strict=True):
        if pos!=len(outer) or mask>>layers or mask & raw[23]:
            raise ValueError('invalid border layer directory')
        for layer in range(layers):
            if mask & (1<<layer):
                at=directory+9*len(outer)
                rec=packet[at:at+9]
                if rec[7]:
                    raise ValueError('forbidden border label')
                outer[layer*nx*ny+cell]=rec
    if nodes!=len(outer):
        raise ValueError('unreferenced border labels')
    inner = {}
    start += len(tiles)+6*64*len(tiles)
    for layer in range(layers):
        for cell,i in core.items():
            at=start+9*(layer*64*len(tiles)+i)
            inner[layer*nx*ny+cell]=raw[at:at+9]
    return cells,selected,inner,outer


def check_offers(raw, cells, selected, inner, outer, directions, rows):
    nx,ny = raw[3:5]
    xmin,ymin,xmax,ymax = raw[8:12]
    bend=30+2*raw[26]
    pres=float32(raw[18])
    accessed=set()
    blocked=offered=0
    first_touch={}
    for pop,(row,mask) in enumerate(zip(rows,directions,strict=True)):
        origin=row[0]
        layer,cell=divmod(origin,nx*ny)
        y,x=divmod(cell,nx)
        cur=inner[origin]
        g,flags=float32(cur[0]),cur[3]
        inner[origin]=(*cur[:3],flags|0x1000,*cur[4:])
        predicted=[]
        bits=0
        for d,(dx,dy) in enumerate(DIRECTIONS):
            xx,yy=x+dx,y+dy
            if raw[23]&(1<<layer) or not xmin<=xx<=xmax or not ymin<=yy<=ymax:
                continue
            c=yy*nx+xx
            if c not in cells:
                continue
            if c not in selected:
                raise ValueError('committed pop reads absent border cell')
            bits |= 1<<d
            n=layer*nx*ny+c
            accessed.add(n)
            first_touch.setdefault(c,pop)
            if n not in outer:
                blocked+=1
                continue
            dest=outer[n]
            stride=float32(raw[bend+72+8*layer+d])
            turn=float32(raw[bend+8*min(flags&255,8)+d])
            history=c_float(1+float32(dest[6])).value
            base=c_float(g+c_float(stride+turn).value).value
            with_hist=c_float(g+c_float(c_float(stride*history).value+turn).value).value
            if dest[2]==raw[7] and max(base,with_hist)>=float32(dest[0]):
                continue
            term=bool(dest[3]&0x100)
            track_ok=not dest[4]&0x10000000 and (dest[4]&0xfffffff) in (0xfffffff,raw[6])
            if not term and not track_ok:
                continue
            if term or flags&0x100 or (dest[4]|cur[4])&0x20000000:
                raise ValueError('committed an unresolved geometry callback')
            if raw[16] and dest[5]:
                continue
            price=c_float(history*c_float(1+c_float(pres*dest[5]).value).value).value
            cost=c_float(g+c_float(c_float(stride*price).value+turn).value).value
            hv=float32(dest[8])
            if (dest[2]==raw[7] and cost>=float32(dest[0])) or not math.isfinite(hv):
                continue
            label=dest[3]&~0x10ff|d
            if dest[2]!=raw[7] or not dest[3]&0x1000:
                label=(label&~0xff0000)|(min(255,1+(flags>>16&255))<<16)
            cost_bits,score=struct.unpack('<II',struct.pack('<ff',cost,cost+hv))
            priority=(~score&0xffffffff) if score>>31 else score|0x80000000
            predicted.append((n,max(priority,row[1]) if raw[22] else priority,cost_bits,origin,raw[7],label))
        actual=[row[j:j+6] for j in range(7,len(row),6)]
        if bits!=mask or predicted!=[a for a in actual if a[0] in outer]:
            raise ValueError('border access mask or ordered relaxation differs')
        offered+=len(predicted)
        for n,_,cost,parent,gen,label in actual:
            dst=outer if n in outer else inner
            dst[n]=(cost,parent,gen,label,*dst[n][4:])
    return dict(accesses=sum(v.bit_count() for v in directions),distinct_nodes=len(accessed),
                distinct_cells=len(first_touch),blocked=blocked,outer_offers=offered)


def study(read, *, entry=False):
    log=read('live/checks/video-0-metal.log').decode()
    pins=dict(line.split(maxsplit=1)[::-1] for line in read('download-pins.txt').decode().splitlines())
    actions=commits(log)
    results=[]
    with (ZipFile(ROOT/'m4-patch-occupancy-halo.zip') as halo, ZipFile(ROOT/'m4-priority-patch-tiles.zip') as tiled,
          ZipFile(ROOT/'m4-parent-entry.zip') as parents, ZipFile(ROOT/'m4-long-patch-prefix.zip') as longer,
          ZipFile(ROOT/'m4-patch-frontier.zip') as fixed, ZipFile(ROOT/'m4-pop-callbacks.zip') as callbacks,
          (ZipFile(ROOT/'m4-planar-fringe.zip') if entry else nullcontext()) as full):
        radius = calibration_radius(full, halo) if entry else None
        before={(r['ordinal'],r['part']):r for r in json.loads(longer.read('summary.json'))['samples']}
        for event,command,parent_cost in zip(*(ledger(log,t) for t in ('hr_fringe','hr_parent_command','hr_parent_gather')),strict=True):
            w,p,cells_n,nodes,size,gather=event
            stem=f'tiles-{w}-{p}'
            raw=halo.read(stem+'.bin')
            old=before[w,p]
            prior=parents if old['stop']==4 else longer
            previous=prior.read(stem+'.device')
            device=read(stem+'.device')
            side=read(stem+'.fringe')
            directions=words(read(stem+'.directions'))
            if (pins[stem+'.bin']!=sha256(raw).hexdigest() or not device[8:].startswith(previous[8:])
                    or read(stem+'.parents')!=(parents.read(stem+'.parents') if prior is parents else bytes(4))):
                raise ValueError('previous inputs or committed expansion changed')
            header=words(raw)
            fringe=words(side)
            cells,selected,inner,outer=layout(header,fringe,radius)
            if (list(fringe[:2])!=[cells_n,nodes] or len(side)!=size or command[:2]!=[w,p] or parent_cost[:2]!=[w,p]
                    or parent_cost[4]!=len(read(stem+'.parents'))
                    or command[2]!=4096*(1+header[20]) or min(event+command+parent_cost)<0):
                raise ValueError('transport accounting differs')
            ref=f'patch-{w}-{p}.oracle'
            mask=callbacks.read(f'callbacks-{w}.bin')
            start=8193 if p==0 else 3*len(mask)//4
            report,rows=reopen_patch(tiled.read(stem+'.bin'),fixed.read('capture/'+ref)+longer.read(ref),device,
                mask,start,limit=1024,queue_events=[],outer_estimates={n:r[8] for n,r in outer.items()})
            metrics=check_offers(header,cells,selected,inner,outer,directions,rows)
            if entry:
                if read(stem+'.walks') != full.read(stem+'.walks'):
                    raise ValueError('external parent reads differ from the full border')
                if fringe != subset(words(full.read(stem+'.fringe')),selected):
                    raise ValueError('entry packet differs from full border records')
                control=decode_rows(words(full.read(stem+'.device'))[2:])
                masks=words(full.read(stem+'.directions'))
                first_missing=next((i for i,used in enumerate(read_cells(header,control,masks))
                                    if not used <= selected),len(control))
                boundary='dependency outside' if first_missing<len(control) else 'queue minimum outside'
                if (rows!=control[:first_missing] or directions!=masks[:first_missing]
                        or report['boundary']!=boundary):
                    raise ValueError('selected border continuation differs at first absent read')
            batch,*entries=actions.pop((w,p))
            if batch.split()[1:]!=list(map(str,(w,p,len(rows),report['stop'],len(raw)))):
                raise ValueError('incorrect batch')
            probes=0
            for i,(line,row) in enumerate(zip(entries,rows,strict=True)):
                fields=list(map(int,line.split()[1:]))
                if fields[:6]!=[w,p,start+i,row[0]|row[1]<<32,row[2],row[4]] or not row[2]<=fields[6]<=11:
                    raise ValueError('live ledger differs from scalar')
                probes+=fields[6]
            results.append(dict(phase=old['phase'],window=w,part=p,holdout=old['holdout'],previous=words(previous)[0],
                                committed=len(rows),stop=report['stop'],boundary=report['boundary'],cells=cells_n,
                                nodes=nodes,added_bytes=size,base_bytes=len(raw),parent_bytes=parent_cost[4],
                                result_bytes=len(device)+4*(len(rows)+probes),**metrics,fringe_gather_ns=gather,
                                setup_ns=command[3],sync_ns=command[4],read_ns=command[5]))
    if actions or {(r['window'],r['part']) for r in results}!={(17545,0),(19950,0),(19950,1),(20355,0),(20370,0)}:
        raise ValueError('unexpected sampled handoffs')
    return results
