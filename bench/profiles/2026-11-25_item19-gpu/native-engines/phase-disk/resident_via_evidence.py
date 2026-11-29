# SPDX-License-Identifier: AGPL-3.0-or-later
"""Rebuild resident occupancy and memo state, comparing with independent flat inputs."""
from collections import Counter
import hashlib
import json
import struct
from zipfile import ZipFile

from corner_batch_bound import ROOT
from corner_via_evidence import scalar


class Reader:
    def __init__(self, raw):
        self.raw=raw
        self.pos=0

    def read(self, n, fmt="I"):
        spec=struct.Struct(f"<{n}{fmt}")
        vals=spec.unpack_from(self.raw,self.pos)
        self.pos+=spec.size
        return vals


def verify(raw, log):
    with ZipFile(ROOT/"m4-corner-via-square.zip") as source:
        name="via-square.bin"
        flat=source.read(name)
        if hashlib.sha256(flat).hexdigest()!=json.loads(source.read("archive-sha256.json"))[name]:
            raise ValueError("flat via-square input pin differs")
        previous_log=source.read("audit/checks/video-0-metal.log").decode().splitlines()
    census=lambda lines:[s for s in lines if s.startswith("hr_via_census ")]
    if census(previous_log)!=census(log.splitlines()):
        raise ValueError("full build census differs")
    if [s for s in log.splitlines() if s.startswith("hr_via_square_device ")]!=["hr_via_square_device Apple M4 Pro"]:
        raise ValueError("unexpected device")
    with ZipFile(ROOT.parent/"field-profile/m4-distance-comparison.zip") as source:
        builds=json.loads(source.read("comparison.json"))["rows"]
    old,new=Reader(flat),Reader(raw)
    maps=[line for line in log.splitlines() if line.startswith("hr_resident_via_map ")]
    groups={}
    old_build=None
    while old.pos<len(flat):
        b,ordinal,pop,layer,x,y,n,part=old.read(8)
        params=old.read(5)
        cells=[old.read(11) for _ in range(16)]
        disk=old.read(n)
        answer=old.read(19)
        old.read(3,"Q")
        header=new.read(12)
        nt,ns,nsp,nx,ny=header[7:]
        if header[:7]!=(b,ordinal,pop,layer,x,y,part) or new.read(5)!=params:
            raise ValueError("different square or price parameters")
        inputs=[new.read(7) for _ in cells]
        spans=[new.read(3,"i") for _ in range(nsp)]
        if old_build!=b:
            tiles,memos={},{}
            expected_spans=spans
            old_build=b
        if spans!=expected_spans or not spans or any(lo>hi for _,lo,hi in spans):
            raise ValueError("inconsistent disk spans")
        tile_stride=(nx+7)//8
        shape=(tile_stride*((ny+7)//8)*128,nx*ny*8)
        map_line=f"hr_resident_via_map {nx} {ny} {shape[0]} {shape[1]}"
        if maps!=[map_line]:
            raise ValueError("unexpected resident storage dimensions")
        rx,ry,ex,ey=builds[b-1]["bounds"]
        x0,y0=max(x*4,rx),max(y*4,ry)
        x1,y1=min(x*4+3,ex),min(y*4+3,ey)
        r=max(max(abs(dy),abs(lo),abs(hi)) for dy,lo,hi in spans)
        wanted=[]
        if params[2] or params[3]:
            for ty in range(max(0,y0-r)//8,min(ny-1,y1+r)//8+1):
                for tx in range(max(0,x0-r)//8,min(nx-1,x1+r)//8+1):
                    wanted.append(ty*tile_stride+tx)
        missing=[tile for tile in wanted if tile not in tiles]
        if nt!=len(missing):
            raise ValueError("wrong number of new occupancy tiles")
        for tile in missing:
            if new.read(1)!=(tile,):
                raise ValueError("wrong occupancy tile")
            tiles[tile]=new.read(64,"H")
        seeds=[]
        fresh=changed=valid=0
        for i,(key,*rest) in enumerate(inputs):
            used,blocked,track,term,occ,h,seen,memo,owner,off,count=cells[i]
            xx,yy=x0+i%4,y0+i//4
            if (bool(used)!=(xx<=x1 and yy<=y1) or key!=(yy*nx+xx if used else 0xffffffff)
                    or tuple(rest)!=(blocked,track,term,occ,h,owner)):
                raise ValueError("fine-cell address or inputs differ")
            if not used:
                continue
            valid+=1
            state=(seen,memo)
            if memos.get(key)!=state:
                seeds.append((key,*state))
                if key in memos:
                    changed+=1
                else:
                    fresh+=1
            if not (params[2] or params[3]):
                if count:
                    raise ValueError("occupancy disabled with a nonempty disk")
                continue
            restored=[]
            for dy,lo,hi in spans:
                v=yy+dy
                if not 0<=v<ny:
                    continue
                for u in range(max(0,xx+lo),min(nx-1,xx+hi)+1):
                    tile=(v//8)*tile_stride+u//8
                    restored.append(tiles[tile][(v%8)*8+u%8])
            if tuple(restored)!=disk[off:off+count]:
                raise ValueError("resident occupancy differs from the original disk")
        if seeds!=[new.read(3) for _ in range(ns)]:
            raise ValueError("resident memo seed or correction differs")
        for key,seen,memo in seeds:
            memos[key]=(seen,memo)
        gpu=new.read(19)
        if gpu!=answer or gpu!=scalar(params,cells,disk):
            raise ValueError("ordered writes or price differ")
        for i,(key,*_) in enumerate(inputs):
            if answer[2]&(1<<i):
                memos[key]=(params[1],answer[3+i])
        setup,gather,dispatch,apply=new.read(4,"Q")
        if bool(setup)!=(not groups) or setup>gather or not dispatch or not apply:
            raise ValueError("inconsistent resident clocks")
        group=groups.setdefault(b,Counter())
        group.update(commands=1,lookups=len(wanted),tiles_loaded=nt,valid_sites=valid,seeds=ns,initial=fresh,
                     corrected=changed,reused=valid-ns,disk_words=n,writes=answer[2].bit_count(),
                     input_bytes=128*nt+8*ns+20+16*28+16+12*nsp,reply_bytes=76,
                     audit_read_bytes=valid*8,setup_ns=setup,gather_ns=gather,dispatch_ns=dispatch,apply_ns=apply)
    if new.pos!=len(raw):
        raise ValueError("trailing or missing resident packets")
    return dict(builds=groups,map_bytes=dict(occupancy=shape[0],sites=shape[1]))


def coverage_bounds(raw):
    """Charge every original via request for the clipped square and its occupancy halo."""
    reader=Reader(raw)
    geometry={}
    while reader.pos<len(raw):
        header=reader.read(12)
        nt,ns,nsp,nx,ny=header[7:]
        reader.read(5+16*7)
        spans=[reader.read(3,"i") for _ in range(nsp)]
        radius=max(max(abs(v) for v in span) for span in spans)
        if geometry.setdefault(header[0],(nx,ny,radius))!=(nx,ny,radius):
            raise ValueError("via build geometry changed")
        reader.pos+=132*nt+12*ns+76+32
    if reader.pos!=len(raw):
        raise ValueError("resident coverage journal length differs")
    with ZipFile(ROOT.parent/"field-profile/m4-distance-comparison.zip") as a:
        builds=json.loads(a.read("comparison.json"))["rows"]
    results=[]
    with ZipFile(ROOT/"m4-corner-lanes.zip") as a:
        pins=json.loads(a.read("archive-sha256.json"))
        rows=json.loads(a.read("summary.json"))["rows"]
        for row in rows:
            b=row["build"]
            nx,ny,r=geometry[b]
            left,top,right,bottom=builds[b-1]["bounds"]
            name=f"corner-{b}.prices"
            data=a.read(name)
            if hashlib.sha256(data).hexdigest()!=pins[name]:
                raise ValueError("full build callback pin differs")
            squares=set()
            n=0
            for _,kind,_,x,y,_ in struct.iter_unpack("<6I",data):
                if kind:
                    squares.add((x,y))
                    n+=1
            if n!=row["via_prices"]:
                raise ValueError("via request count differs")
            tiles=set()
            cells=0
            stride=(nx+7)//8
            for x,y in squares:
                x0,x1=max(left,4*x),min(right,4*x+3)
                y0,y1=max(top,4*y),min(bottom,4*y+3)
                if not 0<=x0<=x1<nx or not 0<=y0<=y1<ny:
                    raise ValueError("square outside the recorded search")
                cells+=(x1-x0+1)*(y1-y0+1)
                for ty in range(max(0,y0-r)//8,min(ny-1,y1+r)//8+1):
                    for tx in range(max(0,x0-r)//8,min(nx-1,x1+r)//8+1):
                        tiles.add(ty*stride+tx)
            results.append(dict(build=b,window=row["window"],phase=row["phase"],via_requests=n,
                                squares=len(squares),occupancy_tiles=len(tiles),memo_cells=cells,
                                occupancy_bytes=len(tiles)*128,memo_bytes=cells*8))
    return results
