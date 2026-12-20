# SPDX-License-Identifier: AGPL-3.0-or-later
"""Replay the scalar window with a binary min-heap, sparse labels, and recorded geometry replies."""
from collections import Counter
from heapq import heapify, heappop, heappush
from math import isfinite, sqrt
from struct import Struct, unpack

from rekey_field_check import QUERY, REPLY, f32, verify
from seed_request_packing import require

F32 = Struct('<f')
U32 = Struct('<I')
MASK = 0xffffffff
DIRS = ((1,0),(1,1),(0,1),(-1,1),(-1,0),(-1,-1),(0,-1),(1,-1))


def key(f, node):
    bits, = U32.unpack(F32.pack(f + 0.0))
    return ((bits ^ (MASK if bits >> 31 else 0x80000000)) << 32) | node


def replay(read, rekeys):
    def rows(name, fmt):
        return Struct('<'+fmt).iter_unpack(read(name))

    def keys(name):
        return [v for v, in rows(name,'Q')]

    def labels(name):
        return {n:(g,parent,seen,d,flags,since,pad) for n,g,parent,seen,d,flags,since,pad
                in rows(name,'IfiI4B')}

    def sites(name):
        return {s:(valid,occ,own) for s,valid,occ,own in rows(name,'4I')}

    meta=unpack('<14I2f2d104f',read('meta'))
    nx,ny,nl,gen,x0,y0,x1,y1,no_tracks,via_steps,cache_valid,first,second,border=meta[:14]
    require((nx,ny,nl,x0,y0,x1,y1,first,second)==(3445,1181,4,0,0,3444,1180,8192,131072),'checkpoint mode')
    pressure,via_cost,grid,spacing=meta[14:18]
    bends,steps=meta[18:90],meta[90:]
    stride=nx*ny
    accepted=keys('accepted')
    current=labels('labels')
    flags=dict(rows('flags','2I'))
    memo=sites('sites')
    counts=Counter()
    heap=keys('pre1')
    require(heap==sorted(heap) and len(current)==14040 and len(flags)==58 and
            all(rec[2]==gen for rec in current.values()) and current.keys().isdisjoint(flags),'checkpoint')
    cells={n:(sc,occ,hist,f,forbid,own) for n,sc,occ,hist,f,forbid,own in rows('cells','3If3I')}
    for n,(sc,occ,hist,f,forbid,own) in cells.items():
        require(0<=n<nl*stride and 0<=occ<=65535 and hist>=0 and forbid in (0,1)
                and own==memo.get(n%stride,(0,0,0))[2] and f==(current[n][4]&15 if n in current else flags.get(n,0)),
                'cell geometry or checkpoint flags')
    atoms={(stage,n):h for stage,n,h in rows('fields','2If')}
    probes=rows('probes','2If')
    edge=rows('edges','5I')
    vias=rows('vias','2IiI')
    near=rows('near','3I')
    offers=rows('offers','3IfiI4B')
    raw=rows('raw','3I')
    visited_fields=set()
    stage=1
    row=first

    def h(n, at):
        visited_fields.add((stage,n))
        value=atoms[stage,n]
        require(next(probes)==(at,n,value),'ordered heuristic probe')
        counts['heuristic_probes']+=1
        return value

    sizes=[]

    def rekey(index):
        params,queries,replies=(rekeys.read(f'rekey-{index}.{ext}') for ext in ('params','queries','replies'))
        count,finite=verify(params,queries,replies,nx,ny)
        sizes.append(len(heap))
        live=sorted({k & MASK for k in heap if not current[k & MASK][4]&16})
        require(len(live)==count and sorted(heap)==keys('pre'+str(index+1)),'pre-rekey heap')
        heap.clear()
        for n,query,(hv,priority) in zip(live,QUERY.iter_unpack(queries),REPLY.iter_unpack(replies),strict=True):
            require((n,current[n][0])==(query[0],query[3]) and (index==0 or h(n,0)==hv),'rekey inputs')
            if isfinite(hv):
                heappush(heap,key(f32(current[n][0]+hv),n))
        require(len(heap)==finite and sorted(heap)==keys('post'+str(index+1)), 'replacement priorities')
        counts[f'rekey_{index+1}_keys']=finite

    rekey(0)
    require(len(heap)==5848 and heap[0]==accepted[first],'pending and current at handoff')

    def track_ok(n):
        sc=cells[n][0]
        return cells[n][3]&1 or ((sc&0xfffffff) in (331,0xfffffff) and not sc&(1<<28))

    def cost(n,occ):
        return f32(f32(1+cells[n][2])*f32(1+f32(pressure*occ)))

    while heap:
        if row==second and stage==1:
            stage=3
            rekey(1)
        top=heappop(heap)
        n=top&MASK
        require(next(raw)==(row+1,n,top>>32),'raw pop')
        gn,parent,seen,d,oldflags,since,pad=current[n]
        if not isfinite(h(n,row+1)) or oldflags&16:
            counts['stale_pops']+=1
            continue
        require(accepted[row]==top,'ordered accepted suffix')
        row+=1
        l,site=divmod(n,stride)
        y,x=divmod(site,nx)
        border=bool(border or x in (x0,x1) or y in (y0,y1))
        if oldflags&2:
            break
        current[n]=(gn,parent,seen,d,oldflags|16,since,pad)
        fpop,=F32.unpack(U32.pack((top>>32)^0x80000000))  # Costs in this mode are nonnegative.

        def relax(nb,ng,direction,distance):
            nonlocal cache_valid
            prev=current.get(nb)
            if prev and ng>=prev[0]:
                return
            hv=h(nb,row)
            if not isfinite(hv):
                return
            if prev and prev[4]&16:
                cache_valid=cache_valid and distance>=prev[5]
                distance=prev[5]
            fixed=cells[nb][3]
            require(fixed==(prev[4]&15 if prev else flags.pop(nb,0)),'fixed flags')
            rec=(ng,n,gen,direction,fixed,distance,0)
            current[nb]=rec
            k=key(max(fpop,f32(ng+hv)),nb)
            require(next(offers)==(row,nb,k>>32,*rec),'ordered offer or label')
            heappush(heap,k)
            counts['via_offers' if direction==8 else 'track_offers']+=1

        if not no_tracks & (1<<l):
            for direction,(dx,dy) in enumerate(DIRS):
                if not (x0<=x+dx<=x1 and y0<=y+dy<=y1):
                    continue
                nb=n+dx+dy*nx
                sc,occ,hist,f,forbid,own=cells[nb]
                if forbid:
                    continue
                step,bend=steps[8*l+direction],bends[8*min(d,8)+direction]
                prev=current.get(nb)
                if prev and (f32(gn+f32(step+bend))>=prev[0] or
                             f32(gn+f32(f32(step*f32(1+hist))+bend))>=prev[0]):
                    continue
                if not track_ok(nb):
                    continue
                terminal=bool((oldflags|f)&1)
                if terminal or (cells[n][0]|sc)&(1<<29):
                    a,b,c,kind,ok=next(edge)
                    require((a,b,c,kind)==(row,n,direction,int(terminal)) and ok in (0,1),'geometry probe')
                    counts['terminal_edges' if terminal else 'blocker_edges']+=1
                    if not ok:
                        continue
                relax(nb,f32(gn+f32(f32(step*cost(nb,occ))+bend)),direction,min(255,since+1))
        own=memo.get(site,(0,0,0))[2]
        require(own==cells[n][-1],'own via bit')
        if d==8 or own:
            continue
        candidates=[]
        for layer in range(nl):
            if layer==l:
                continue
            nb=site+layer*stride
            prev=current.get(nb)
            if cells[nb][4] or (prev and (f32(gn+via_cost)>=prev[0] or
                                          f32(gn+f32(via_cost*cost(nb,0)))>=prev[0])):
                continue
            if track_ok(nb):
                candidates.append(layer)
        if not candidates:
            continue
        a,b,occ,mask=next(vias)
        require((a,b,mask)==(row,n,sum(1<<layer for layer in candidates)),'via geometry probe')
        valid,stored,own=memo.get(site,(0,0,0))
        encoded=0xffff if occ<0 else occ
        require(not valid or stored==encoded,'cached occupancy')
        memo[site]=(1,encoded,own)
        counts['via_checks']+=1
        counts['illegal_via_replies']+=occ<0
        counts['new_forward_sites']+=not valid
        if occ<0:
            continue
        blocked=False
        if not cache_valid or since<via_steps:
            c=n
            for _ in range(via_steps):
                if c<0:
                    break
                rec=current[c]
                cy,cx=divmod(c%stride,nx)
                if rec[3]==8 and sqrt((cx-x)**2+(cy-y)**2)*grid<spacing:
                    blocked=True
                    break
                c=rec[1]
        require(next(near)==(row,n,int(blocked)),'via spacing')
        counts['spacing_rejections']+=blocked
        if not blocked:
            for layer in candidates:
                nb=site+layer*stride
                relax(nb,f32(gn+f32(via_cost*cost(nb,max(occ,cells[nb][1])))),8,0)

    require(row==len(accepted)==231884 and all(next(it,None) is None for it in
            (raw,offers,edge,vias,near,probes)), 'unconsumed suffix')
    require(visited_fields==atoms.keys(),'unused field samples')
    require(current==labels('exit-labels') and flags==dict(rows('exit-flags','2I')) and
            sorted(heap)==keys('exit-queue'), 'exit state')
    # Fine backward activation also calls via_check on sites outside the forward search.
    all_sites=sites('exit-sites')
    require(all(all_sites.get(site)==value for site,value in memo.items()), 'forward exit site')
    backward_only=all_sites.keys()-memo.keys()
    require(len(backward_only)==24468 and all(all_sites[s][0]==1 and all_sites[s][2]==0
            for s in backward_only),'backward-only exit sites')
    path=[]
    if current[n][4]&2:
        while n>=0:
            path.append(n)
            n=current[n][1]
    expected=[v for v, in rows('exit','I')]
    require(expected==[row,int(border),int(bool(path)),*reversed(path)],'exit path or border')
    return dict(window=19903,generation=gen,pre_rekey_keys=sizes,checkpoint_labels=14040,flags_only=58,checkpoint_sites=len(sites('sites')),
                accepted_prefix=first,accepted_suffix=row-first,exit_labels=len(current),exit_keys=len(heap),
                exit_sites=len(all_sites),forward_verified_exit_sites=len(memo),backward_only_sites=len(backward_only),path_nodes=len(path),met_edge=bool(border),cells=len(cells),
                field_values=len(atoms),**counts)
