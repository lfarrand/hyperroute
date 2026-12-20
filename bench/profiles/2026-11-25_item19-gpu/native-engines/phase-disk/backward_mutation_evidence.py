# SPDX-License-Identifier: AGPL-3.0-or-later
"""Rebuild each returned field from the mutation stream and independent previous route inputs."""
import csv
import hashlib
import json
import struct
from collections import Counter
from zipfile import ZipFile

from backward_patch_evidence import ROOT


def reconstruct(original, changes, expected, via_reads):
    def require(ok, msg):
        if not ok:
            raise ValueError(msg)

    x,y,w,h,layers=struct.unpack_from("<5i",original)
    n=16*w*h
    nv=(w+1)*(h+1)*layers; nq=w*h*layers
    rx,ry=struct.unpack_from("<2i",original,40)
    size=int(expected["input_bytes"])
    require(changes[:32]==hashlib.sha256(original[:size]).digest(),"live input differs")
    require(changes[32:64]==hashlib.sha256(original[size:]).digest(),"live reconstructed output differs")
    v=bytearray(original[112:112+20*nv]); pos=112+len(v)
    sq=bytearray(original[pos:pos+32*nq]); pos+=len(sq)+12*n*layers
    site=bytearray(original[pos:pos+12*n])
    count,reason,_,_,length=struct.unpack_from("<5I",changes,64)
    require((count,reason)==(int(expected["pops"]),int(expected["reason"])),"command stop differs")
    pops=changes[84:84+12*count]
    prefix=changes[64:80]+pops
    require(original[size:size+len(prefix)]==prefix,"GPU pop sequence or pending count differs")
    raw=changes[84+12*count:]
    require(len(raw)==4*length,"mutation length differs")
    words=iter(v[0] for v in struct.iter_unpack("<I",raw))
    tags=Counter(); settled=[]; writes=[]; queries=[]
    first=int(expected["start"])
    def word():
        try:
            return next(words)
        except StopIteration as exc:
            raise ValueError("truncated mutation") from exc
    for tag in words:
        kind=tag&3; i=tag>>2
        tags[kind]+=1
        if kind<2:
            require(i<nv,"vertex index out of range")
            node,flags=struct.unpack_from("<2I",v,i*20)
            if kind==0:
                require(not flags&4,"duplicate settlement")
                settled.append(node)
                struct.pack_into("<I",v,i*20+4,flags|4)
            else:
                distance,key=word(),word()
                struct.pack_into("<3I",v,i*20+4,(flags&1)|2,key,distance)
        elif kind==2:
            require(i<n and struct.unpack_from("<I",site,12*i)[0]==0,"unexpected memo write")
            struct.pack_into("<2I",site,12*i,1,word())
            writes.append(i)
        else:
            require(i<nq and not struct.unpack_from("<I",sq,32*i+20)[0],"unexpected square cache write")
            price,calls,written=word(),word(),word()
            struct.pack_into("<4I",sq,32*i+16,price,1,calls,written)
            layer,rem=divmod(i,w*h); dy,dx=divmod(rem,w)
            X,Y=x+dx,y+dy
            fx=max(4*X,rx); fy=max(4*Y,ry)
            ordered_sites=[(fy+bit//4-4*y)*4*w+fx+bit%4-4*x for bit in range(16) if written&(1<<bit)]
            require(writes==ordered_sites and settled,"memo write order or square owner differs")
            writes.clear()
            queries.append((first+len(settled),settled[-1],(layer*296+Y)*862+X,price,calls,written))
    require(not writes and queries==via_reads,"original scalar via effects differ")
    require(settled==[p[0] for p in struct.iter_unpack("<3I",pops)],"settled flags differ")
    require((tags[1],tags[2],tags[3])==tuple(int(expected[k]) for k in ("pushes","writes","first_via")),
            "queue or cache work differs")
    require(prefix+v+sq+site==original[size:],"independent reconstructed state differs")
    return dict(settled=count,offers=tags[1],site_writes=tags[2],via_squares=tags[3],
                change_bytes=len(raw),returned_bytes=len(changes)-64)


def study(read,log):
    native={}; mirrors={}
    for line in log.splitlines():
        label,_,rest=line.partition(" ")
        if label in ("hr_backward_patch","hr_global_mirror"):
            b,seq,*values=map(int,rest.split())
            table=native if label=="hr_backward_patch" else mirrors
            if (b,seq) in table:
                raise ValueError("duplicate command")
            table[b,seq]=values
    rows=[]
    with (ZipFile(ROOT/"m4-backward-global-queue.zip") as old,
          ZipFile(ROOT/"m4-corner-refill-capture.zip") as scalar):
        pins=json.loads(old.read("archive-sha256.json"))
        ledger_pins=json.loads(scalar.read("archive-sha256.json"))
        by_build={}
        for b in (614,679):
            for side in ("initial","final"):
                name=f"global-{b}-{side}.bin"
                if read(name)!=old.read(name) or hashlib.sha256(read(name)).hexdigest()!=pins[name]:
                    raise ValueError("global key multiset differs")
            name=f"via-reads-{b}.bin"
            ledger=scalar.read(name)
            if hashlib.sha256(ledger).hexdigest()!=ledger_pins[name]:
                raise ValueError("scalar via read ledger pin differs")
            by_build[b]={}
            for pop,node,s,price,calls,writes,_ in struct.iter_unpack("<7I",ledger):
                if pop>8448:
                    break
                if pop>8192:
                    by_build[b].setdefault(pop,[]).append((pop,node,s,price,calls,writes))
        for ref in csv.DictReader(old.read("prefixes.csv").decode().splitlines()):
            b,seq,entry,pops=map(int,(ref[k] for k in ("build","dispatch","start","pops")))
            name=f"global-{b}-part-{seq}.bin"
            original=old.read(name)
            if hashlib.sha256(original).hexdigest()!=pins[name]:
                raise ValueError("independent packet differs")
            via=[q for i in range(entry+1,entry+pops+1) for q in by_build[b].get(i,())]
            counts=reconstruct(original,read(f"changes-{b}-part-{seq}.bin"),ref,via)
            values=native.pop((b,seq))
            if values[:5]!=[entry,pops,int(ref["reason"]),int(ref["input_bytes"]),counts["returned_bytes"]]:
                raise ValueError("native byte counts differ")
            times=dict(zip(("gather_ns","setup_ns","upload_encode_ns","command_sync_ns","read_apply_ns"),values[5:],strict=True))
            mirror,check=mirrors.pop((b,seq)) if pops else (None,None)
            rows.append(dict(window=int(ref["window"]),build=b,dispatch=seq,start=entry,**counts,
                             full_return_bytes=int(ref["output_bytes"]),input_bytes=int(ref["input_bytes"]),
                             **times,mirror_ns=mirror,validation_ns=check))
    if native or mirrors:
        raise ValueError("extra native commands")
    return rows
