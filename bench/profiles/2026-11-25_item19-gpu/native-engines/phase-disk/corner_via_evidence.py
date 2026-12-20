# SPDX-License-Identifier: AGPL-3.0-or-later
"""Read native via-square operands, ordered effects, original callbacks and paired route clocks."""
from collections import Counter
import hashlib
import json
import math
import struct
from zipfile import ZipFile

from corner_batch_bound import ROOT
from corner_page_evidence import as_float
from corner_priced_batches import f32
from corner_via_square import VIA_COUNTS


def scalar(params, cells, disk):
    net, generation, hard, pressure, base = params
    pressure, base = as_float(pressure), as_float(base)
    best = math.inf
    calls = writes = offset = 0
    memos = []
    for i, cell in enumerate(cells):
        valid, blocked, track, term, layer_occ, history, seen, memo, owner, first, count = cell
        if valid:
            if first!=offset or first+count>len(disk):
                raise ValueError("invalid fine-site disk offset")
            offset += count
        permitted = not track&0x10000000 and track&0xfffffff in (0xfffffff,net)
        used = valid and not blocked and (term or permitted) and not (hard and layer_occ)
        # Each lane proposes independently. Only the original ordered prefix can commit writes.
        value = -1 if memo==65535 else memo
        if used and seen!=generation:
            value = max(disk[first:first+count],default=0) if owner in (0xffffffff,net) else -1
            if hard and value>0:
                value = 1
            memo = 65535 if value<0 else min(value,65534)
        memos.append(memo)
        if best<=base or not used:
            continue
        calls |= 1<<i
        if seen!=generation:
            writes |= 1<<i
        if value<0 or (hard and value):
            continue
        cost = f32(1+as_float(history))
        occ = max(value,layer_occ)
        if occ and not hard:
            cost = f32(cost*f32(1+f32(pressure*occ)))
        best = min(best,f32(base*cost))
    if offset!=len(disk):
        raise ValueError("unused disk input")
    return (struct.unpack("<I",struct.pack("<f",best))[0],calls,writes,*memos)


def verify(raw, log):
    with ZipFile(ROOT/"m4-corner-via-offers.zip") as a:
        phases = json.loads(a.read("counts.json"))["builds"]
    with ZipFile(ROOT.parent/"field-profile/m4-distance-comparison.zip") as a:
        traces = json.loads(a.read("comparison.json"))["rows"]
    lookup = {}
    with ZipFile(ROOT/"m4-corner-lanes.zip") as a:
        pins = json.loads(a.read("archive-sha256.json"))
        prior = json.loads(a.read("summary.json"))
        for b,n in VIA_COUNTS.items():
            name = f"corner-{b}.prices"
            data = a.read(name)
            if hashlib.sha256(data).hexdigest()!=pins[name]:
                raise ValueError("original price journal pin differs")
            lookup[b] = [(pop,l,x,y,bits) for pop,via,l,x,y,bits in struct.iter_unpack("<6I",data) if via]
            if len(lookup[b])!=n:
                raise ValueError("incomplete original via calls")
    devices = [s for s in log.splitlines() if s.startswith("hr_via_square_device ")]
    if devices!=["hr_via_square_device Apple M4 Pro"]:
        raise ValueError("unexpected native device")
    lines = [s for s in log.splitlines() if s.startswith("hr_via_census ")]
    groups = {}
    selected = {}
    for line,phase,trace in zip(lines,phases,traces,strict=True):
        b,*counts = map(int,line.split()[1:])
        if b!=trace["build"]+1 or len(counts)!=12:
            raise ValueError("unexpected build census")
        q,c = counts[:6],counts[6:]
        if (min(counts)<0 or not q[3]>=q[4]>=q[5] or not c[3]>=c[4]>=c[5]
                or any(x>min(y,trace["settled"]) for x,y in zip(c,q))):
            raise ValueError("inconsistent branch counts")
        group = groups.setdefault(phase["phase"],Counter())
        group.update(builds=1,settled=trace["settled"],via_requests=sum(q[:4]),static_blocked=q[0],
                     layer_blocked=q[1],clear=q[2],slow=q[3],slow_corners=c[3],
                     reached_site=q[4],site_corners=c[4],fresh_site=q[5],fresh_site_corners=c[5])
        if b in lookup:
            if sum(q[:4])!=len(lookup[b]):
                raise ValueError("original via request count differs")
            selected[b] = dict(window=phase["window"],phase=phase["phase"],queries=q,corners=c)
    pos = 0
    samples = {}
    last = (0,-1)
    while pos<len(raw):
        start=pos
        def words(n):
            nonlocal pos
            row=struct.unpack_from(f"<{n}I",raw,pos)
            pos+=4*n
            return row
        b,index,pop,layer,x,y,count,part = words(8)
        params=words(5)
        cells=[words(11) for _ in range(16)]
        disk=words(count)
        answer=words(19)
        gather,setup,dispatch=struct.unpack_from("<3Q",raw,pos)
        pos+=24
        ref=traces[b-1]
        if ((b,index)<=last or part!=int(index>=3*VIA_COUNTS[b]//4)
                or lookup[b][index]!=(pop,layer,x,y,answer[0])
                or (params[0],params[2],params[3])!=(ref["net"],ref["mode"]&1,ref["pres_bits"])):
            raise ValueError("original request identity or price differs")
        if scalar(params,cells,disk)!=answer:
            raise ValueError("scalar site effects or price differ")
        if bool(setup)!=(start==0) or dispatch<setup or not gather:
            raise ValueError("unexpected command clocks")
        last=b,index
        row=samples.setdefault(b,Counter())
        proposed=sum(v[0] and not v[1] and (v[3] or (not (v[2]&0x10000000) and v[2]&0xfffffff in (0xfffffff,params[0])))
                     and not (params[2] and v[4]) and v[6]!=params[1] for v in cells)
        committed_disk = sum(cell[10] for i,cell in enumerate(cells)
                             if answer[2] & (1<<i) and cell[8] in (0xffffffff,params[0]))
        row.update(disk_words=count,committed_disk_words=committed_disk,early=1-part,late=part,commands=1,finite=int(answer[0]!=0x7f800000),
                   calls=answer[1].bit_count(),writes=answer[2].bit_count(),discarded_writes=proposed-answer[2].bit_count(),
                   input_bytes=20+704+4*max(count,1),output_bytes=76,gather_ns=gather,setup_ns=setup,dispatch_ns=dispatch)
    clocks=[]
    for trial in prior["clock_budgets"]:
        if trial["scope"]!="all second chance":
            continue
        row=groups["second chance"]
        budget=trial["block_ns"]/2
        clocks.append(dict(**trial,slow_corners=row["slow_corners"],fresh_site_corners=row["fresh_site_corners"],
                           ns_per_slow_corner=budget/row["slow_corners"],ns_per_fresh_site_corner=budget/row["fresh_site_corners"]))
    if len(clocks)!=6 or not samples or any(max(r["early"],r["late"])>32 for r in samples.values()):
        raise ValueError("unexpected sample or clock coverage")
    return dict(phases=groups,selected=selected,samples=samples,clocks=clocks)
