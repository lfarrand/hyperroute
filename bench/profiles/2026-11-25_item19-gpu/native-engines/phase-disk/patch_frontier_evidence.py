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


def reopen_patch(raw, reference, result, callbacks, start):
    buf=words(raw)
    (_,ordinal,part,nx,ny,layers,_,gen,_,_,_,_,ox,oy,width,height,
     _,_,_,_,steps,_,_,_,_,spans,keys,limited,floor_lo,floor_hi)=buf[:30]
    if (buf[0]!=1 or layers!=4 or not 1<=keys<=256 or not 1<=width<=72 or not 1<=height<=72
            or ox+width>nx or oy+height>ny or part>1):
        raise ValueError("patch geometry differs")
    heap=[(buf[31+2*i]<<32)|buf[30+2*i] for i in range(keys)]
    if heap!=sorted(heap) or (limited and heap[-1]>(floor_hi<<32|floor_lo)):
        raise ValueError("unordered checkpoint")
    initial=set(heap)
    heapify(heap)
    cells=width*height
    node_base=30+2*keys+72+layers*8+spans*3+(2*steps+1)**2+6*cells
    if len(buf)!=node_base+cells*layers*9:
        raise ValueError("patch field lengths differ")
    def slot(n):
        l,c=divmod(n,nx*ny)
        y,x=divmod(c,nx)
        if not (l<layers and ox<=x<ox+width and oy<=y<oy+height):
            raise ValueError("device committed outside the supplied patch")
        return (l*height+y-oy)*width+x-ox
    oracle=decode_rows(words(reference))
    count,stop,*out=words(result)
    gpu=decode_rows(tuple(out))
    if (len(oracle)!=128 or len(gpu)!=count or gpu!=oracle[:count] or stop>6
            or (count==128)!=(stop==0)):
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
            hv=float32(buf[node_base+9*slot(node)+8])
            score,=struct.unpack("<I",struct.pack("<f",float32(cost)+hv))
            natural=(~score&0xffffffff) if score>>31 else (score|0x80000000)
            expected=max(natural,row[1]) if buf[22] else natural
            if priority!=expected: raise ValueError("offered priority or pathmax differs")
            clamps+=int(priority>natural)
            via_offers+=int(label&255==8)
            if parent!=n or stamp!=gen or label&0x1000:
                raise ValueError("invalid changed search label")
            updates[node]=label
            heappush(heap,priority<<32|node)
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
            if not (ox<=x<ox+width and oy<=y<oy+height):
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


def collect(capture, live):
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
                record,rows=reopen_patch((capture/(stem+".bin")).read_bytes(),(capture/(stem+".oracle")).read_bytes(),
                                         (capture/"device"/(stem+".device")).read_bytes(),mask,start)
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
