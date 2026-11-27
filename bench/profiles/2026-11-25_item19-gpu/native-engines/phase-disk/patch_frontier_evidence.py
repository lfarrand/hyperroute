# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reopen the scalar oracle, dynamic device prefix and committed live expansions."""
from collections import Counter
from heapq import heapify, heappop, heappush
import json
import math
from pathlib import Path
import struct
from zipfile import ZipFile

from clock_modes import window_modes
from handoff_budget import source_windows
from mode_coverage import checked_windows
from node_access import selected_windows


def words(raw):
    return struct.unpack(f"<{len(raw)//4}I", raw)


def float32(bits):
    return struct.unpack("<f",struct.pack("<I",bits))[0]


def decode_rows(data):
    rows=[]
    i=0
    while i<len(data):
        if len(data)-i<7 or data[i+2]>11:
            raise ValueError("invalid oracle row header")
        end=i+7+6*data[i+2]
        if end>len(data):
            raise ValueError("incomplete offer array")
        rows.append(data[i:end])
        i=end
    return rows


def reopen_patch(raw, reference, result, callbacks, start, *, limit=128, queue_events=None, max_keys=256, outer_estimates=None):
    buf=words(raw)
    (_,ordinal,part,nx,ny,layers,_,gen,_,_,_,_,ox,oy,width,height,
     _,_,_,_,steps,_,_,_,_,spans,keys,limited,floor_lo,floor_hi)=buf[:30]
    tiled=buf[0]==2
    rectangle_ok=1<=width<=72 and 1<=height<=72 and ox+width<=nx and oy+height<=ny
    tiles_ok=width==8 and 8<=height<=648 and height%8==0 and ox==oy==0
    if (buf[0] not in (1,2) or layers!=4 or not 1<=keys<=max_keys or part>1
            or not (tiles_ok if tiled else rectangle_ok)):
        raise ValueError("patch geometry differs")
    heap=[(buf[31+2*i]<<32)|buf[30+2*i] for i in range(keys)]
    if heap!=sorted(heap) or (limited and heap[-1]>(floor_hi<<32|floor_lo)):
        raise ValueError("unordered checkpoint")
    initial=set(heap)
    heapify(heap)
    cells=width*height
    tile_base=30+2*keys+72+layers*8+spans*3+(2*steps+1)**2
    tile_ids=buf[tile_base:tile_base+height//8] if tiled else ()
    tile_index={t:i for i,t in enumerate(tile_ids)}
    if tiled and (len(tile_index)!=len(tile_ids) or sorted(tile_ids)!=list(tile_ids)):
        raise ValueError("invalid priority tile directory")
    node_base=tile_base+len(tile_ids)+6*cells
    if len(buf)!=node_base+cells*layers*9:
        raise ValueError("patch field lengths differ")
    def xy_slot(x,y):
        if tiled:
            i=tile_index.get((y//8)*((nx+7)//8)+x//8)
            return None if i is None else i*64+(y%8)*8+x%8
        if ox<=x<ox+width and oy<=y<oy+height:
            return (y-oy)*width+x-ox
        return None
    def slot(n):
        l,c=divmod(n,nx*ny)
        y,x=divmod(c,nx)
        cell=xy_slot(x,y)
        if l>=layers or cell is None:
            raise ValueError("device committed outside the supplied patch")
        return l*cells+cell
    oracle=decode_rows(words(reference))
    count,stop,*out=words(result)
    gpu=decode_rows(tuple(out))
    if (len(oracle)!=limit or len(gpu)!=count or gpu!=oracle[:count] or stop>6
            or (count==limit)!=(stop==0)):
        raise ValueError("device count, stop or committed prefix differs from scalar")
    updates={}
    generated=0
    via_offers=clamps=invalidations=0
    prior_valid=bool(buf[21])
    for i,row in enumerate(oracle):
        if row[4]!=bool(callbacks[start+i-1]&8):
            raise ValueError("fresh via decision differs from independent callback trace")
        if i>=count:
            continue
        while heap:
            k=heappop(heap)
            if queue_events is not None:
                queue_events.append(("pop",k))
            n=k&0xffffffff
            addr=slot(n)
            flags=updates.get(n,buf[node_base+9*addr+3])
            if flags&0x1000 or not math.isfinite(float32(buf[node_base+9*addr+8])):
                continue
            break
        else:
            raise ValueError("accepted node missing from local frontier")
        if k!=(row[1]<<32|row[0]) or (limited and k>=(floor_hi<<32|floor_lo)):
            raise ValueError("accepted key differs from independent minimum")
        generated+=int(k not in initial)
        updates[n]=flags|0x1000
        invalidations+=int(prior_valid and not row[3])
        if row[3] and not prior_valid:
            raise ValueError("via-cache validity unexpectedly restored")
        prior_valid=bool(row[3])
        for j in range(row[2]):
            node,priority,cost,parent,stamp,label=row[7+6*j:13+6*j]
            estimate = (outer_estimates[node] if outer_estimates is not None and node in outer_estimates
                        else buf[node_base+9*slot(node)+8])
            hv=float32(estimate)
            score,=struct.unpack("<I",struct.pack("<f",float32(cost)+hv))
            natural=(~score&0xffffffff) if score>>31 else (score|0x80000000)
            expected=max(natural,row[1]) if buf[22] else natural
            if priority!=expected: raise ValueError("offered priority or pathmax differs")
            clamps+=int(priority>natural)
            via_offers+=int(label&255==8)
            if parent!=n or stamp!=gen or label&0x1000:
                raise ValueError("invalid changed search label")
            updates[node]=label
            key=priority<<32|node
            heappush(heap,key)
            if queue_events is not None:
                queue_events.append(("push",key))
    if queue_events is not None and stop in (2,3,4):
        # The device tests the excluded-key floor before reading a label,
        # including when the next local key would prove stale.
        for k in sorted(heap):
            if limited and k >= (floor_hi<<32|floor_lo):
                if stop != 2:
                    raise ValueError("geometry or parent exit beyond external queue bound")
                break
            n=k&0xffffffff
            addr=slot(n)
            flags=updates.get(n,buf[node_base+9*addr+3])
            if flags&0x1000 or not math.isfinite(float32(buf[node_base+9*addr+8])):
                continue
            if stop==2 or k!=(oracle[count][1]<<32|oracle[count][0]):
                raise ValueError("next eligible local minimum differs at device exit")
            break
        else:
            raise ValueError("device exit requires a pending queue key")
    boundary=None
    if stop==1:
        # Reconstruct the first pending key after the committed prefix. Stale local
        # keys can be discarded using the observed label writes. An outside key
        # must yield even when the reference would subsequently discard it.
        while heap:
            k=heappop(heap)
            n=k&0xffffffff
            _,c=divmod(n,nx*ny)
            y,x=divmod(c,nx)
            if xy_slot(x,y) is None:
                boundary="queue minimum outside"
                break
            addr=slot(n)
            flags=updates.get(n,buf[node_base+9*addr+3])
            if not flags&0x1000 and math.isfinite(float32(buf[node_base+9*addr+8])):
                if k!=(oracle[count][1]<<32|oracle[count][0]):
                    raise ValueError("pending local pop differs before missing input")
                boundary="dependency outside"
                break
        if boundary is None:
            raise ValueError("patch boundary without pending work")
    via_calls=sum(bool(callbacks[start+i-1]&4) for i in range(count))
    return dict(ordinal=ordinal,part=part,committed=count,stop=stop,offers=sum(r[2] for r in gpu),
                fresh_vias=sum(r[4] for r in gpu),via_calls=via_calls,keys_absent_at_entry=generated,
                via_offers=via_offers,pathmax_clamps=clamps,via_cache_invalidations=invalidations,
                input_bytes=len(raw),boundary=boundary), gpu


def check_tile_inputs(original, tiled):
    """Check the causal choice and all input words overlapping the previous patch."""
    a,b=words(original),words(tiled)
    if (a[0]!=1 or b[0]!=2 or a[1:12]!=b[1:12] or a[16:30]!=b[16:30]
            or min(a[3:5])==0 or not 1<=a[26]<=256):
        raise ValueError("entry state or search constants changed")
    nx,ny,layers=a[3:6]
    bx,by=(nx+7)//8,(ny+7)//8
    offset=30+2*a[26]+72+8*layers+3*a[25]+(2*a[20]+1)**2
    if a[30:offset]!=b[30:offset]:
        raise ValueError("queue, geometry or price constants changed")
    centers=[]
    for node in b[30:30+2*b[26]:2]:
        y,x=divmod(node%(nx*ny),nx)
        t=(y//8)*bx+x//8
        if t not in centers: centers.append(t)
        if len(centers)==40: break
    chosen=set(centers)
    radius=0
    budget=min(81,bx*by)
    while len(chosen)<budget:
        radius+=1
        for t in centers:
            cy,cx=divmod(t,bx)
            for dy in range(-radius,radius+1):
                for dx in sorted({-(radius-abs(dy)),radius-abs(dy)}):
                    if len(chosen)<budget and 0<=cx+dx<bx and 0<=cy+dy<by:
                        chosen.add((cy+dy)*bx+cx+dx)
    ids=b[offset:offset+b[15]//8]
    if sorted(chosen)!=list(ids): raise ValueError("tile selection differs from pending keys")
    area=a[14]*a[15]
    tiled_area=64*len(ids)
    for i,t in enumerate(ids):
        ty,tx=divmod(t,bx)
        for k in range(64):
            y=min(ny-1,8*ty+k//8);x=min(nx-1,8*tx+k%8)
            if not (a[12]<=x<a[12]+a[14] and a[13]<=y<a[13]+a[15]): continue
            ca=(y-a[13])*a[14]+x-a[12];cb=64*i+k
            pa=offset+6*ca; pb=offset+len(ids)+6*cb
            if a[pa:pa+6]!=b[pb:pb+6]: raise ValueError("common site input differs")
            for l in range(layers):
                pa=offset+6*area+9*(l*area+ca)
                pb=offset+len(ids)+6*tiled_area+9*(l*tiled_area+cb)
                if a[pa:pa+9]!=b[pb:pb+9]: raise ValueError("common node input differs")


def collect(capture, live, *, tiled=False, prior_tiles=None):
    reference=source_windows()[0]
    modes=window_modes()
    for folder in (capture,live):
        log=(folder/"audit/checks/video-0-metal.log").read_text().splitlines()
        if list(checked_windows(log,reference))!=modes:
            raise ValueError("full route differs from original ordered streams or modes")
    if [s for s in log if s.startswith("hr_patch_device ")]!=["hr_patch_device Apple M4 Pro"]:
        raise ValueError("wrong live device")
    events=iter(s for s in log if s.startswith(("hr_patch_batch ", "hr_patch_commit ")))
    training=selected_windows()
    held=selected_windows(True)
    totals={}
    samples=[]
    with ZipFile(Path(__file__).with_name("m4-pop-callbacks.zip")) as z:
        for w in sorted(training+held,key=lambda w:w["ordinal"]):
            ordinal=w["ordinal"]
            mask=z.read(f"callbacks-{ordinal}.bin")
            if len(mask)!=w["pops"]: raise ValueError("callback window differs")
            for part,start in enumerate((8193,3*len(mask)//4)):
                stem=f"patch-{ordinal}-{part}"
                raw=(capture/(stem+".bin")).read_bytes()
                halo = {}
                if tiled:
                    name=f"tiles-{ordinal}-{part}"
                    current=(live/(name+".bin")).read_bytes()
                    if prior_tiles is not None:
                        from patch_halo_evidence import check_halo_input
                        base=(prior_tiles/(name+".bin")).read_bytes()
                        halo=check_halo_input(raw,base,current)
                        current=base
                    check_tile_inputs(raw,current)
                    raw=current
                    result=(live/(name+".device")).read_bytes()
                else:
                    result=(capture/"device"/(stem+".device")).read_bytes()
                record,rows=reopen_patch(raw,(capture/(stem+".oracle")).read_bytes(),result,mask,start)
                if halo:
                    record.update(halo)
                    record["input_bytes"]+=halo["halo_bytes"]
                batch=next(events,"").split()
                if ((record["ordinal"],record["part"])!=(ordinal,part) or batch[:1]!=["hr_patch_batch"] or
                        list(map(int,batch[1:]))!=[ordinal,part,len(rows),record["stop"],record["input_bytes"]]):
                    raise ValueError("live handoff differs from independent fixture")
                probes=0
                for i,row in enumerate(rows):
                    event=next(events,"").split()
                    if (event[:1]!=["hr_patch_commit"] or list(map(int,event[1:7]))!=
                            [ordinal,part,start+i,row[1]<<32|row[0],row[2],row[4]] or not row[2]<=int(event[7])<=11):
                        raise ValueError("live pop, new keys, or cache counters differ")
                    probes+=int(event[7])
                record.update(phase=modes[ordinal]["family"],holdout=w in held,heuristic_probes=probes)
                group=totals.setdefault(record["phase"],Counter())
                group.update({k:record[k] for k in ("committed","offers","via_calls","fresh_vias","keys_absent_at_entry",
                                                    "heuristic_probes","input_bytes","via_offers","pathmax_clamps","via_cache_invalidations")})
                group.update(dispatches=1,multiple=int(len(rows)>=2),full=int(len(rows)==128),
                             heldout_committed=len(rows) if w in held else 0)
                samples.append(record)
    if next(events,None) or len(samples)!=36:
        raise ValueError("unexpected live batch count")
    routes={}
    for label,folder in (("capture",capture),("live",live)):
        rep=json.loads((folder/"audit/checks/video-0-metal.json").read_bytes())
        phases=rep["phases"]
        neg=sum(p["seconds"] for p in phases if p["phase"].startswith("negotiate "))
        chance,=[p["seconds"] for p in phases if p["phase"]=="second chance"]
        routes[label]=dict(negotiation_s=neg,second_chance_s=chance,combined_s=neg+chance,
                           router_s=rep["seconds"])
    return dict(routes=routes,phases=totals,stops=Counter(r["stop"] for r in samples),samples=samples)
