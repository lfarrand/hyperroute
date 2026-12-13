# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reconstruct every resident slot and verify requested cells against independent scalar captures."""
from collections import Counter
import hashlib
import json
import math
import struct
from zipfile import ZipFile

from corner_batch_bound import ROOT
from corner_priced_batches import f32
from corner_resident_study import LATE


def as_float(bits):
    return struct.unpack("<f",struct.pack("<I",bits))[0]


def square_bits(page,params):
    _,_,_,tx,ty,net,hard,pres = params
    best = math.inf
    fields = [[],[],[]]
    active = terms = 0
    for i in range(16):
        k = 3*((4*ty+i//4)*16+4*tx+i%4)
        sc,flags,hbits = page[k:k+3]
        if flags & ~0x3ffff:
            raise ValueError("invalid cell flags")
        occ = flags & 65535
        for field,value in zip(fields,(sc,occ,hbits)):
            field.append(value)
        active |= bool(flags & 0x10000)<<i
        terms |= bool(flags & 0x20000)<<i
        if not flags & 0x10000 or (hard and occ):
            continue
        if not flags & 0x20000 and (sc & 0x10000000 or (sc & 0x0fffffff) not in (0x0fffffff,net)):
            continue
        h = f32(1.0+as_float(hbits))
        price = h if hard else f32(h*f32(1.0+f32(as_float(pres)*occ)))
        best = min(best,price)
    return struct.unpack("<I",struct.pack("<f",best))[0], (active,terms,*sum(fields,[]))


def verify(raw, log):
    if [s for s in log.splitlines() if s.startswith("hr_resident_page ")] != ["hr_resident_page Apple M4 Pro 196608"]:
        raise ValueError("unexpected page device or capacity")
    fallback = {int(s.split()[-1]) for s in log.splitlines() if s.startswith("hr_resident_fallback ")}
    with (ZipFile(ROOT/"m4-corner-lanes.zip") as prior, ZipFile(ROOT.parent/"coarse-square-replay/video-squares.zip") as source,
          ZipFile(ROOT.parent/"field-profile/m4-distance-comparison.zip") as trace):
        builds = json.loads(trace.read("comparison.json"))["rows"]
        original = {}
        fine = {}
        pins = json.loads(prior.read("archive-sha256.json"))
        for b,late in sorted(LATE.items()):
            f=f"corner-{b}.prices"
            prices=prior.read(f)
            if hashlib.sha256(prices).hexdigest()!=pins[f]:
                raise ValueError("original callback stream changed")
            coarse=builds[b-1]
            j=0
            for pop,via,l,x,y,bits in struct.iter_unpack("<6I",prices):
                if via:
                    continue
                if j<64 or late<=j<late+64:
                    if b not in fallback:
                        original[b,j]=(pop,l,x,y,bits,coarse["net"],coarse["mode"]&1,coarse["pres_bits"])
                j+=1
            name=f"captures/build-{b}.bin"
            if name in source.namelist():
                data=source.read(name)
                if hashlib.sha256(data).hexdigest()!=json.loads(source.read("inputs.json"))[f"build-{b}.bin"]:
                    raise ValueError("original fine inputs changed")
                for j,row in enumerate(struct.iter_unpack("<54I",data[44:])):
                    if (b,j) in original:
                        fine[b,j]=(row[3],row[4],*row[6:])
    residents=[[0]*768 for _ in range(64)]
    pages=[None]*64
    generations=[None]*64
    used=[0]*64
    groups={}
    offset=0
    def words(n):
        nonlocal offset
        data=struct.unpack_from(f"<{n}I",raw,offset)
        offset+=4*n
        return data
    def clocks():
        nonlocal offset
        values=struct.unpack_from("<6Q",raw,offset)
        offset+=48
        return values
    # Original callback stream determines journal length and order independently.
    for seq,((b,j),record) in enumerate(original.items(),1):
        build,ordinal,l,x,y,tile,hit,answer=words(8)
        params=words(8)
        slot,mode,size,tx,ty,net,hard,pres=params
        pop,ol,ox,oy,price,on,oh,op=record
        if ((b,j,ol,ox,oy,price,on,oh,op)!=(build,ordinal,l,x,y,answer,net,hard,pres)
                or tile!=(l*296+y//4)*862+x//4 or (tx,ty)!=(x%4,y%4) or size>768):
            raise ValueError("page request differs from the original build")
        choose=pages.index(tile) if tile in pages else used.index(min(used))
        expected_hit=pages[choose]==tile and generations[choose]==b
        if slot!=choose or hit!=expected_hit:
            raise ValueError("resident replacement or generation differs")
        packet=words(size)
        old=residents[slot]
        if not hit:
            fresh=words(768)
            differences=[word for i,(a,v) in enumerate(zip(old,fresh)) if a!=v for word in (i,v)]
            expected_mode=1 if len(differences)>=768 else 2 if differences else 0
            expected_packet=fresh if expected_mode==1 else tuple(differences)
            if mode!=expected_mode or packet!=expected_packet:
                raise ValueError("tile patch differs from gathered fine cells")
            if mode==1:
                old[:]=packet
            else:
                for i,v in zip(packet[::2],packet[1::2]): old[i]=v
            if tuple(old)!=fresh:
                raise ValueError("tile decoding failed")
        elif mode or size:
            raise ValueError("hit uploaded a patch")
        bits,fields=square_bits(old,params)
        if bits!=answer or ((b,j) in fine and fields!=fine[b,j]):
            raise ValueError("fine-cell operands or square reduction differ")
        select_ns,gather_ns,encode_ns,setup_ns,submit_ns,total_ns=clocks()
        if total_ns < select_ns+gather_ns+encode_ns+setup_ns+submit_ns or bool(setup_ns)!=(seq==1):
            raise ValueError("non-reconciling host clock")
        group=groups.setdefault(b,Counter())
        group.update(requests=1,hits=hit,gathers=1-hit,revalidations=int(not hit and pages[slot]==tile),
                     updates=int(bool(mode)),full=int(mode==1),sparse=int(mode==2),
                     unchanged=int(not hit and not mode),payload_bytes=4*size,request_bytes=32+32*bool(mode),
                     answer_bytes=4,fine_checked=int((b,j) in fine),select_ns=select_ns,gather_ns=gather_ns,
                     encode_ns=encode_ns,setup_ns=setup_ns,submit_sync_ns=submit_ns,total_ns=total_ns)
        pages[slot]=tile;generations[slot]=b;used[slot]=seq
    if offset!=len(raw) or not groups or not fallback<=set(LATE):
        raise ValueError("invalid or incomplete resident page journal")
    return dict(builds={str(b):dict(v) for b,v in groups.items()},fallback=sorted(fallback))
