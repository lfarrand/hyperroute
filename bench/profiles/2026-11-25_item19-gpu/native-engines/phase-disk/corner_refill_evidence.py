# SPDX-License-Identifier: AGPL-3.0-or-later
"""Join real via-square reads to original requests, settlements, native site effects and PC clocks."""
import hashlib
import json
from pathlib import Path
import struct
import subprocess
from tempfile import TemporaryDirectory
from zipfile import ZipFile

from corner_batch_bound import ROOT, as_csv, verified_trace
from corner_via_square import VIA_COUNTS
from resident_via_evidence import Reader

FIELDS=("build","local_memo","entry_hits","entry_misses","radius","settled","refills","memo_tiles",
        "occ_tiles","intervals","min_run","median_run","max_run","pops_in_runs_ge256")


def native_samples():
    """Bracket the touched tiles using the original raw fine disks; outside-disk block counts are unknown."""
    with ZipFile(ROOT/"m4-corner-via-resident.zip") as a:
        inputs=Reader(a.read("resident-via.bin"))
    with ZipFile(ROOT/"m4-corner-via-square.zip") as a:
        flat=Reader(a.read("via-square.bin"))
    samples={}
    while flat.pos<len(flat.raw):
        b,index,_,_,_,_,n,_=flat.read(8)
        params=flat.read(5)
        cells=[flat.read(11) for _ in range(16)]
        disk=flat.read(n)
        _,calls,writes,*_=flat.read(19)
        flat.read(3,"Q")
        h=inputs.read(12)
        if h[:2]!=(b,index) or inputs.read(5)!=params:
            raise ValueError("original native sample identities differ")
        nt,ns,nsp,nx,ny=h[7:]
        coords=[inputs.read(7)[0] for _ in range(16)]
        spans=[inputs.read(3,"i") for _ in range(nsp)]
        inputs.pos+=132*nt+12*ns+76+32
        x0,y0=coords[0]%nx,coords[0]//nx
        low=high=0
        for i,c in enumerate(cells):
            if not (writes>>i)&1 or c[8] not in (params[0],0xffffffff) or not c[10]:
                continue
            x,y=coords[i]%nx,coords[i]//nx
            points=[(xx,y+dy) for dy,lo,hi in spans if 0<=y+dy<ny
                    for xx in range(max(0,x+lo),min(nx-1,x+hi)+1)]
            values=disk[c[9]:c[9]+c[10]]
            if len(points)!=len(values):
                raise ValueError("disk geometry differs")
            touched=0
            scan=list(zip(points,values))
            if params[2]:
                scan.insert(0,((x,y),values[points.index((x,y))]))
            for (xx,yy),value in scan:
                bit=(yy//8-y0//8+1)*4+xx//8-x0//8+1
                touched|=1<<bit
                if params[2] and value:
                    break
            high|=touched
            if any(values):
                low|=touched
        samples[b,index]=(calls,writes,low,high)
    if inputs.pos!=len(inputs.raw) or len(samples)!=575:
        raise ValueError("native samples incomplete")
    return samples


def study(read,log):
    with ZipFile(ROOT/"m4-corner-via-square.zip") as a:
        original=a.read("audit/checks/video-0-metal.log").decode()
    census=lambda s:[line for line in s.splitlines() if line.startswith("hr_via_census ")]
    if census(log)!=census(original):
        raise ValueError("full-route via census differs")
    with ZipFile(ROOT.parent/"field-profile/m4-distance-comparison.zip") as a:
        builds=json.loads(a.read("comparison.json"))["rows"]
    with ZipFile(ROOT/"m4-corner-via-offers.zip") as a:
        digest=json.loads(a.read("counts.json"))["matched_corner_trace_sha256"]
    corners=verified_trace(None,builds,digest,select=VIA_COUNTS)
    samples=native_samples()
    rows=[]
    with TemporaryDirectory() as tmp, ZipFile(ROOT/"m4-corner-lanes.zip") as a:
        tree=Path(tmp)
        subprocess.run(["c++","-std=c++20","-O2",str(ROOT/"corner_refill.cpp"),"-o",str(tree/"run")],check=True)
        pins=json.loads(a.read("archive-sha256.json"))
        summary=json.loads(a.read("summary.json"))
        for info in summary["rows"]:
            b=info["build"]
            name=f"corner-{b}.prices"
            prices=a.read(name)
            if hashlib.sha256(prices).hexdigest()!=pins[name]:
                raise ValueError("original price pin differs")
            ref=(r for r in struct.iter_unpack("<6I",prices) if r[1])
            raw=read(f"via-reads-{b}.bin")
            if len(raw)!=28*VIA_COUNTS[b]:
                raise ValueError("incomplete demand ledger")
            expected=builds[b-1]
            rx,ry,ex,ey=expected["bounds"]
            for i,(demand,record) in enumerate(zip(struct.iter_unpack("<7I",raw),ref,strict=True)):
                pop,vertex,square,bits,calls,writes,occ=demand
                k,_,layer,x,y,price=record
                v=struct.unpack_from("<I",corners[b][2],8*(k-1))[0]
                if (pop,vertex,square,bits)!=(k,v,(layer*296+y)*862+x,price):
                    raise ValueError("original queue or callback differs")
                width=min(ex,x*4+3)-max(rx,x*4)+1
                height=min(ey,y*4+3)-max(ry,y*4)+1
                valid=sum(((1<<width)-1)<<(4*j) for j in range(height))
                if calls&~valid or writes&~calls or (occ and not writes):
                    raise ValueError("invalid access masks")
                sample=samples.pop((b,i),None)
                if sample:
                    sc,sw,lo,hi=sample
                    if (calls,writes)!=(sc,sw) or lo&~occ or occ&~hi:
                        raise ValueError("native sample disagrees with observed reads")
            ledger=tree/"reads"
            ledger.write_bytes(raw)
            output=subprocess.check_output([tree/"run",ledger,str(b),str(expected["settled"]),str(rx),str(ry)],text=True)
            for line in output.splitlines():
                fields=line.split(",")
                row={k:(float(v) if k=="median_run" else int(v)) for k,v in zip(FIELDS,fields,strict=True)}
                if row["settled"]!=expected["settled"] or row["build"]!=b:
                    raise ValueError("wrong refill build")
                rows.append(dict(window=info["window"],phase=info["phase"],**row,
                                 bytes_in=512*row["memo_tiles"]+128*row["occ_tiles"]))
    if samples or len(rows)!=72:
        raise ValueError("incomplete refill study")
    link=json.loads((ROOT/"studypc-current-label-link.json").read_bytes())["one_way_GB_s_before_protocol"]
    clocks=[]
    for row in rows:
        for trial in summary["clock_budgets"]:
            if trial["scope"]!=str(row["window"]):
                continue
            after=trial["block_ns"]/2-row["bytes_in"]/link
            clocks.append(dict(window=row["window"],local_memo=row["local_memo"],radius=row["radius"],
                              **{k:trial[k] for k in ("engine","round","negotiation_s","second_chance_s","combined_s","whole_s","block_ns")},
                              refills=row["refills"],bytes_in=row["bytes_in"],after_transfer_ns=after,
                              ns_per_refill=after/row["refills"] if row["refills"] else None))
    if len(clocks)!=432:
        raise ValueError("incomplete StudyPC joins")
    return rows,clocks
