# SPDX-License-Identifier: AGPL-3.0-or-later
"""Independently replay all via memo reads and writes from original logical grid coordinates."""
from collections import Counter
import json
from pathlib import Path
import struct
import sys
from zipfile import ZipFile

from clock_modes import window_modes
from handoff_budget import source_windows
from mode_coverage import checked_windows
from node_access import selected_windows


def replay(raw):
    pos=0
    def read(n):
        nonlocal pos
        result=struct.unpack_from(f"<{n}I",raw,pos)
        pos+=4*n
        return result
    ordinal,part,ntiles,n=read(4)
    nx,ny,nl,bx,r,net,gen,mode,nspans=read(9)
    if min(nx,ny,nl,nspans,ntiles,n)<=0 or bx!=(nx+7)//8 or mode>3 or part>1:
        raise ValueError("invalid dimensions or cache mode")
    spans=[struct.unpack("<iii",struct.pack("<III",*read(3))) for _ in range(nspans)]
    if any(not -r<=dy<=r or not -r<=lo<=hi<=r for dy,lo,hi in spans):
        raise ValueError("invalid disk spans")
    ids=read(ntiles)
    if len(set(ids))!=ntiles or max(ids)>=bx*((ny+7)//8):
        raise ValueError("duplicate or out-of-grid tile")
    stride=4+(nl if mode==3 else 0)
    tile_words=1+64*stride
    initial=read(ntiles*tile_words)
    cells=read(n)
    pops=read(n)
    replies=[read(4) for _ in cells]
    final=read(len(initial))
    if pos!=len(raw):
        raise ValueError("trailing tile data")
    state=list(initial)
    blocks={}
    offsets={}
    for i,tile in enumerate(ids):
        ty,tx=divmod(tile,bx)
        blocks[tx,ty]=initial[i*tile_words]
        for k in range(64):
            y,x=ty*8+k//8,tx*8+k%8
            if x<nx and y<ny:
                offsets[x,y]=i*tile_words+1+k*stride
    branches=Counter()
    for c,(value,seen,packed,branch) in zip(cells,replies,strict=True):
        y,x=divmod(c,nx)
        off=offsets[x,y]
        owner,old_gen,old_packed=state[off:off+3]
        if old_gen==gen:
            tag=0
            occ=old_packed&65535
            ans=-1 if occ==65535 else occ
        else:
            ok=owner in (net,0xffffffff)
            ans=0 if ok else -1
            tag=2 if ok else 1
            if ok and mode:
                occupied=any(blocks[xx,yy] for yy in range(max(0,y-r)//8,min(ny-1,y+r)//8+1)
                             for xx in range(max(0,x-r)//8,min(nx-1,x+r)//8+1))
                if occupied: tag=3
                # Recompute the disk even on a negative block lookup. This checks
                # that the block short cut actually agrees with the stored field.
                for dy,lo,hi in spans:
                    if not 0<=y+dy<ny: continue
                    for xx in range(max(0,x+lo),min(nx-1,x+hi)+1):
                        i=offsets[xx,y+dy]
                        val=initial[i+3]
                        if mode==2: val=int(bool(val))
                        if mode==3: val=max(initial[i+4:i+4+nl])
                        ans=max(ans,val)
            state[off+1]=gen
            state[off+2]=(old_packed&0xffff0000)|(min(ans,65534) if ok else 65535)
        if (ans&0xffffffff,gen,state[off+2],tag)!=(value,seen,packed,branch):
            raise ValueError("via result, hit/miss classification or stored record differs")
        branches[tag]+=1
    if tuple(state)!=final:
        raise ValueError("other resident tile bytes changed")
    return dict(ordinal=ordinal,part=part,net=net,generation=gen,mode=mode,
                tiles=ntiles,words=len(initial),directory_bytes=4*bx*((ny+7)//8),
                requests=n,unique_sites=len(set(cells)),hits=branches[0],denied=branches[1],
                empty_or_unpriced=branches[2],occupied_block=branches[3]),pops,[r[3]!=0 for r in replies]


def check(folder):
    lines=(folder/"audit/checks/video-0-metal.log").read_text().splitlines()
    if [s for s in lines if s.startswith("hr_site_device")]!=["hr_site_device Apple M4 Pro"]:
        raise ValueError("missing or unexpected Metal device")
    windows=list(checked_windows(lines,source_windows()[0]))
    if windows!=window_modes(): raise ValueError("original search modes differ")
    events=[tuple(map(int,s.split()[1:])) for s in lines if s.startswith("hr_site_slice ")]
    expected=set()
    samples=[]
    groups={}
    with ZipFile(Path(__file__).with_name("m4-pop-callbacks.zip")) as z:
        for w in sorted(selected_windows()+selected_windows(holdout=True),key=lambda r:r["ordinal"]):
            i=w["ordinal"]
            mask=z.read(f"callbacks-{i}.bin")
            for part,start in enumerate((8193,len(mask)*3//4)):
                reference=[(k,bool(mask[k-1]&8)) for k in range(start,start+128) if mask[k-1]&4]
                if not reference: continue
                f=folder/f"site-{i}-{part}.bin";expected.add(f.name)
                v,pops,misses=replay(f.read_bytes())
                if ((v["ordinal"],v["part"],v["net"],v["generation"])!=(i,part,w["net"],i+1)
                        or list(zip(pops,misses,strict=True))!=reference):
                    raise ValueError("requests or cache decisions differ from the independent live trace")
                if not events or events.pop(0)!=(i,part,v["requests"],v["tiles"],4*v["words"],v["directory_bytes"]):
                    raise ValueError("Metal dispatch record differs")
                v["phase"]=windows[i]["family"]
                g=groups.setdefault(v["phase"],Counter())
                g.update({k:v[k] for k in ("requests","hits","denied","empty_or_unpriced","occupied_block","tiles")})
                g.update(slices=1,tile_bytes=v["words"]*4,directory_bytes=v["directory_bytes"])
                samples.append(v)
    if events or expected!={p.name for p in folder.glob("site-*.bin")}:
        raise ValueError("unmatched live or replay output")
    return dict(original_windows=len(windows),phases=groups,samples=samples)


if __name__=="__main__":
    print(json.dumps(check(Path(sys.argv[1])),indent=2))
