# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reconstruct each persistent heap from its original keys and every ordered corner offer."""
import hashlib
import heapq
import json
import math
import struct
from zipfile import ZipFile

from backward_patch_evidence import ROOT, packet, verified_trace

WINDOWS={614:20413,679:20818}


def f32(value):
    return struct.unpack("<f",struct.pack("<f",value))[0]


def keys(raw):
    return [(key,node) for node,key in struct.iter_unpack("<2I",raw)]


class SpatialCache:
    """Refill only when the current raw heap minimum needs an absent local operand."""
    def __init__(self):
        self.squares=set()
        self.vertices=set()
        self.occupancy=set()
        self.refills=0
        self.bytes=0

    def visit(self,entry,stale,c):
        _,node=entry
        stride,grid_height=c[5],c[23]
        x=node%stride
        y=node//stride%grid_height
        x0,y0,x1,y1=c[6:10]
        neighbours=[(xx,yy) for yy in range(max(y-1,y0),min(y,y1)+1)
                    for xx in range(max(x-1,x0),min(x,x1)+1)]
        if (x,y) in self.vertices and (stale or all(s in self.squares for s in neighbours)):
            return
        self.refills+=1
        left=max(x0,2*(x//2-4)); right=min(x1+1,2*(x//2+5))
        top=max(y0,2*(y//2-4)); bottom=min(y1+1,2*(y//2+5))
        def load(storage,l,t,r,b,size):
            old=len(storage)
            storage.update((i,j) for j in range(t,b) for i in range(l,r))
            return (len(storage)-old)*size
        layers=c[4]
        # The native payload supplies every layer and sixteen fine cells per coarse square.
        self.bytes+=load(self.squares,left,top,right,bottom,32*layers+16*12*(layers+1))
        self.bytes+=load(self.vertices,left,top,right+1,bottom+1,20*layers)
        halo=(c[18]-1)//2
        if c[18]!=2*halo+1 or (c[14],c[15])!=(max(0,4*c[0]-halo),max(0,4*c[1]-halo)):
            raise ValueError("unexpected via halo")
        self.bytes+=load(self.occupancy,max(0,4*left-halo),max(0,4*top-halo),
                         min(3445,4*right+halo),min(1181,4*bottom+halo),2)
        self.bytes+=112+12*c[18]
        if (x,y) not in self.vertices or (not stale and not all(s in self.squares for s in neighbours)):
            raise ValueError("refill misses required cells")


def replay(heap,raw,entry,cache):
    c=struct.unpack_from("<22i3I3f",raw)
    x,y,w,h,layers,grid_w=c[:6]
    clip_x,clip_y,clip_x1,clip_y1=c[6:10]
    # The live gather centers the 8x8 fine tiles on the resident global minimum.
    _,first=heap[0]
    ex=first%grid_w
    ey=first//grid_w%c[23]
    if (x,y,x+w,y+h)!=(max(clip_x,2*(ex//2-4)),max(clip_y,2*(ey//2-4)),
                        min(clip_x1+1,2*(ex//2+5)),min(clip_y1+1,2*(ey//2+5))):
        raise ValueError("refill did not use the live global minimum")
    plane=(w+1)*(h+1); nv=plane*layers; nq=w*h*layers
    square_offset=112+20*nv
    vertices=[list(v) for v in struct.iter_unpack("<3I2f",raw[112:square_offset])]
    ids={v[0]:i for i,v in enumerate(vertices)}
    status=square_offset+32*nq+12*16*(nq+w*h)+2*c[16]*c[17]+12*c[18]
    count,reason,next_node,pending=struct.unpack_from("<4I",raw,status)
    cursor=status+16
    pops=list(struct.iter_unpack("<2If",raw[cursor:cursor+12*count]))
    cursor+=count*12
    final=list(struct.iter_unpack("<3I2f",raw[cursor:cursor+20*nv]))
    cursor+=nv*20
    squares=list(struct.iter_unpack("<5f3I",raw[cursor:cursor+32*nq]))
    retired=pushes=0
    def offer(i,nd):
        nonlocal pushes
        v=vertices[i]
        if not v[1]&2 or nd<v[3]:
            v[1]=v[1]&1|2
            v[2]=struct.unpack("<I",struct.pack("<f",nd+v[4]))[0]
            v[3]=nd
            heapq.heappush(heap,(v[2],v[0]))
            pushes+=1
    for node,key,d in pops:
        while heap and heap[0][1] in ids and vertices[ids[heap[0][1]]][1]&4:
            cache.visit(heapq.heappop(heap),True,c)
            retired+=1
        if not heap or heapq.heappop(heap)!=(key,node):
            raise ValueError("reconstructed global priority differs")
        cache.visit((key,node),False,c)
        i=ids[node]; v=vertices[i]
        if d!=v[3] or v[1]&4:
            raise ValueError("global settlement label differs")
        v[1]|=4
        l,rem=divmod(i,plane)
        yy,xx=divmod(rem,w+1); xx+=x; yy+=y
        for via in (False,True):
            for Y in range(max(yy-1,clip_y),min(yy,clip_y1)+1):
                for X in range(max(xx-1,clip_x),min(xx,clip_x1)+1):
                    j=(Y-y)*w+X-x
                    s=squares[l*w*h+j]
                    if via:
                        if not c[20] or not math.isfinite(s[4]):
                            continue
                        for dest in range(layers):
                            if dest!=l and (vertices[dest*plane+rem][1]&1 or math.isfinite(squares[dest*w*h+j][3])):
                                offer(dest*plane+rem,f32(d+s[4]))
                    elif not (c[22]>>l)&1 and math.isfinite(s[3]):
                        dx=1 if xx==X else -1; dy=(w+1)*(1 if yy==Y else -1)
                        for offset,length in zip((dx,dy,dx+dy),s[:3],strict=True):
                            offer(i+offset,f32(d+f32(length*s[3])))
    if reason:
        while heap and heap[0][1] in ids and vertices[ids[heap[0][1]]][1]&4:
            cache.visit(heapq.heappop(heap),True,c)
            retired+=1
    if len(heap)!=pending or (heap[0][1] if heap else 0xffffffff)!=next_node:
        raise ValueError("global heap exit differs")
    if [tuple(v) for v in vertices]!=final:
        raise ValueError("returned global patch labels differ")
    if c[24]!=8192+256-entry:
        raise ValueError("invalid cumulative limit")
    return pushes,retired


def study(read,log):
    with ZipFile(ROOT.parent/"field-profile/m4-distance-comparison.zip") as a:
        builds=json.loads(a.read("comparison.json"))["rows"]
    with ZipFile(ROOT/"m4-corner-via-offers.zip") as a:
        digest=json.loads(a.read("counts.json"))["matched_corner_trace_sha256"]
    originals=verified_trace(None,builds,digest,select=WINDOWS)
    entries={b:[] for b in WINDOWS}
    mirror={}; initialization={}; final={}
    for line in log.splitlines():
        label,_,rest=line.partition(" ")
        if label not in ("hr_backward_patch","hr_global_init","hr_global_final","hr_global_mirror"):
            continue
        b,*v=map(int,rest.split())
        if b not in WINDOWS:
            raise ValueError("unexpected global queue test")
        if label=="hr_backward_patch":
            entries[b].append(v)
        elif label=="hr_global_mirror":
            mirror[b,v[0]]=v[1:]
        else:
            (initialization if label=="hr_global_init" else final)[b]=v
    rows=[]; summary=[]
    with ZipFile(ROOT/"m4-corner-refill-capture.zip") as a:
        pins=json.loads(a.read("archive-sha256.json"))
        for b,window in WINDOWS.items():
            name=f"via-reads-{b}.bin"; reads=a.read(name)
            if hashlib.sha256(reads).hexdigest()!=pins[name]:
                raise ValueError("independent read ledger changed")
            heap=keys(read(f"global-{b}-initial.bin")); n=len(heap)
            if heap!=sorted(heap) or n!=initialization[b][0]:
                raise ValueError("invalid initial keys")
            entry=8192; cache=SpatialCache()
            for seq,values in enumerate(entries[b],1):
                if values[:2]!=[seq,entry]:
                    raise ValueError("discontinuous device ownership")
                raw=read(f"global-{b}-part-{seq}.bin")
                r=packet(raw,entry,originals[b][2],reads,(862,296),global_queue=True)
                if [r[k] for k in ("pops","reason","input_bytes","output_bytes")]!=values[2:6]:
                    raise ValueError("global command record differs")
                pushes,stale=replay(heap,raw,entry,cache)
                mirror_ns,check_ns=mirror.pop((b,seq)) if r["pops"] else (None,None)
                row=dict(build=b,window=window,dispatch=seq,start=entry,**r,pushes=pushes,stale_pops=stale,
                         gather_ns=values[6],setup_ns=values[7],upload_encode_ns=values[8],command_sync_ns=values[9],
                         read_ns=values[10],mirror_ns=mirror_ns,validation_ns=check_ns)
                row["patch_vertices"]=row.pop("scan_vertices")
                rows.append(row)
                entry+=r["pops"]
            if entry!=8448 or len(heap)!=final[b][0] or sorted(heap)!=keys(read(f"global-{b}-final.bin")):
                raise ValueError("incomplete global prefix or different final pending multiset")
            summary.append(dict(build=b,window=window,initial_keys=n,capacity=initialization[b][1],
                                setup_ns=initialization[b][2],final_keys=len(heap),final_check_ns=final[b][1],
                                retained_refills=cache.refills,retained_input_bytes=cache.bytes))
    if mirror:
        raise ValueError("extra global handback")
    return rows,summary
