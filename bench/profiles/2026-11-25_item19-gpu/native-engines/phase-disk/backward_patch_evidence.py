# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check native backward patch outputs against independently recorded complete scalar builds."""
import csv
import hashlib
import json
import struct
from zipfile import ZipFile

from corner_batch_bound import ROOT, verified_trace
from corner_via_square import VIA_COUNTS


def packet(raw, start, expected, reads, shape, *, global_queue=False):
    pos=0
    def take(count, size):
        nonlocal pos
        end=pos+count*size
        if end>len(raw):
            raise ValueError("short backward packet")
        data=memoryview(raw)[pos:end]
        pos=end
        return data

    config=struct.unpack("<22i3I3f",take(1,112))
    x,y,w,h,layers,grid_w=config[:6]
    if not (0<w<=50 and 0<h<=50 and grid_w==shape[0]+1 and layers>0):
        raise ValueError("invalid patch rectangle")
    nv=layers*(w+1)*(h+1)
    nq=layers*w*h
    nsite=w*h*16
    take(nv,20)
    before=list(struct.iter_unpack("<8I",take(nq,32)))
    take(layers*nsite,12)
    initial=take(nsite,12)
    take(config[16]*config[17],2)
    take(config[18],12)
    uploaded=pos
    if global_queue:
        count,reason,next_id,pending=struct.unpack("<4I",take(1,16))
        limit=config[24]
        if config[23]!=shape[1]+1 or not 0<limit<=256:
            raise ValueError("invalid global queue geometry or limit")
    else:
        count,reason=struct.unpack("<2I",take(1,8))
        limit=256
    if count>limit or reason>3 or (count==limit)!=(reason==0):
        raise ValueError("invalid stop")
    pops=tuple(struct.iter_unpack("<3I",take(count,12)))
    for i,(node,_,distance) in enumerate(pops,start):
        if (node,distance)!=struct.unpack_from("<2I",expected,i*8):
            raise ValueError("device settlement differs from original scalar build")
    take(nv,20)
    after=list(struct.iter_unpack("<8I",take(nq,32)))
    final=take(nsite,12)
    if pos!=len(raw):
        raise ValueError("trailing packet bytes")
    queried={}
    writes=calls=0
    for pop,node,global_id,price,called,written,_ in struct.iter_unpack("<7I",reads):
        if pop<=start:
            continue
        if pop>start+count:
            break
        l,rem=divmod(global_id,shape[0]*shape[1])
        Y,X=divmod(rem,shape[0])
        if not (x<=X<x+w and y<=Y<y+h and 0<=l<layers and node==pops[pop-start-1][0]):
            raise ValueError("scalar requested a square outside the device interval")
        i=(l*h+Y-y)*w+X-x
        if i in queried or before[i][5] or after[i][4:]!=(price,1,called,written):
            raise ValueError("first-use via price or ordered site mask differs")
        queried[i]=True
        writes+=written.bit_count()
        calls+=called.bit_count()
    if any(bool(a[5])!=(bool(b[5]) or i in queried) for i,(a,b) in enumerate(zip(after,before))):
        raise ValueError("device changed an unrequested via cache")
    def valid(data):
        return sum(v for v,_,_ in struct.iter_unpack("<3I",data))
    if valid(final)-valid(initial)!=writes:
        raise ValueError("fine cache size differs from original writes")
    next_node=None
    displacement=None
    if (start+count)*8<len(expected):
        next_node=struct.unpack_from("<I",expected,(start+count)*8)[0]
        if not global_queue and reason==1 and config[24]!=next_node:
            raise ValueError("excluded queue key differs from the next scalar settlement")
        if pops:
            first=pops[0][0]
            def coords(node):
                return node%grid_w//2,(node//grid_w%(shape[1]+1))//2
            displacement=max(abs(a-b) for a,b in zip(coords(first),coords(next_node)))
    result=dict(pops=count,reason=reason,input_bytes=uploaded,output_bytes=len(raw)-uploaded,
                inherited_in_patch=valid(initial),first_via=len(queried),calls=calls,writes=writes,
                scan_vertices=nv,next_scalar_node=next_node,next_tile_distance=displacement)
    if global_queue:
        result["next_id"]=next_id
        result["pending"]=pending
    return result


def study(read,log):
    with ZipFile(ROOT.parent/"field-profile/m4-distance-comparison.zip") as a:
        builds=json.loads(a.read("comparison.json"))["rows"]
    with ZipFile(ROOT/"m4-corner-via-offers.zip") as a:
        digest=json.loads(a.read("counts.json"))["matched_corner_trace_sha256"]
    originals=verified_trace(None,builds,digest,select=VIA_COUNTS)
    with (ROOT/"corner-refill-runs.csv").open() as f:
        metadata={int(r["build"]):r for r in csv.DictReader(f)}
    clocks={}
    mirrors={}
    for line in log.splitlines():
        words=line.split()
        if words[:1]==["hr_backward_patch"]:
            b,r,start,*values=map(int,words[1:])
            if (b,r) in clocks:
                raise ValueError("duplicate patch")
            clocks[b,r]=(start,values)
        elif words[:1]==["hr_backward_handback"]:
            b,r,mirror,check=map(int,words[1:])
            if (b,r) in mirrors:
                raise ValueError("duplicate handback")
            mirrors[b,r]=(mirror,check)
    if set(clocks)!={(b,r) for b in VIA_COUNTS for r in (4,12)}:
        raise ValueError("incomplete patch route")
    rows=[]
    with ZipFile(ROOT/"m4-corner-refill-capture.zip") as a:
        pins=json.loads(a.read("archive-sha256.json"))
        for b in VIA_COUNTS:
            name=f"via-reads-{b}.bin"
            reads=a.read(name)
            if hashlib.sha256(reads).hexdigest()!=pins[name]:
                raise ValueError("original scalar ledger pin differs")
            for r in (4,12):
                start,values=clocks[b,r]
                if start!=(8192 if b in (614,679) else 32):
                    raise ValueError("unexpected entry")
                result=packet(read(f"backward-{b}-r{r}.bin"),start,originals[b][2],reads,(862,296))
                if list(result.values())[:4]!=values[:4]:
                    raise ValueError("packet and native clocks disagree")
                mirror,check=mirrors.pop((b,r)) if result["pops"] else (None,None)
                costs=dict(zip(("gather_ns","setup_ns","upload_encode_ns","command_sync_ns","read_ns"),values[4:],strict=True))
                rows.append(dict(build=b,window=int(metadata[b]["window"]),phase=metadata[b]["phase"],
                                 radius=r,start=start,**result,**costs,mirror_ns=mirror,validation_ns=check))
    if mirrors:
        raise ValueError("unexpected handback")
    return rows
