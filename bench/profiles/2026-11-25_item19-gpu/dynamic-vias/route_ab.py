# SPDX-License-Identifier: AGPL-3.0-or-later
"""Interleave dynamic via occupancy implementations on complete, identical board inputs."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
from time import perf_counter

p=argparse.ArgumentParser()
p.add_argument("repo",type=Path)
p.add_argument("inputs",type=Path)
p.add_argument("out",type=Path)
p.add_argument("boards",nargs="+")
p.add_argument("--rounds",type=int,default=3)
screens=p.add_mutually_exclusive_group()
screens.add_argument("--transfer-screen",action="store_true")
screens.add_argument("--resident-screen",action="store_true")
p.add_argument("--resume",action="store_true")
args=p.parse_args()
sys.path.insert(0,str(args.repo/"tools"))
from ab_bench import session_hash

manifest=json.loads((args.inputs/"input-manifest.json").read_text(encoding="utf-8-sig"))["boards"]
names=list(manifest) if args.boards==["all"] else args.boards
sys.path.insert(0,str(Path(__file__).resolve().parent.parent))
from route_checkpoint import recover
reference,completed=recover(args.out,manifest,"session",session_hash,args.resume)
for rnd in range(args.rounds+1):
    for name in (names if rnd%2==0 else reversed(names)):
        meta=manifest[name]
        dsn=args.inputs/"ab/dsns"/(name+".dsn")
        digest=hashlib.sha256(dsn.read_bytes()).hexdigest()
        if digest!=meta["dsn_sha256"]:raise RuntimeError(f"{name} changed")
        arms=["scalar","memo","cpu-tiles","gpu"]
        if args.transfer_screen:
            arms=["scalar","memo","gpu","persistent","async"]
        if args.resident_screen:
            arms=["scalar","persistent","resident"]
        offset=(rnd-1)%len(arms)
        order=arms[offset:]+arms[:offset]
        if rnd==0:
            order=["verify-persistent","verify-async"] if args.transfer_screen else ["verify"]
            if args.resident_screen: order=["verify-resident"]
        for mode in order:
            if (name,rnd,mode) in completed:
                continue
            env={k:v for k,v in os.environ.items() if not k.startswith("HR_DYNAMIC_")}
            backend="gpu" if mode=="verify" else mode.removeprefix("verify-")
            if backend!="scalar":env["HR_DYNAMIC_VIA"]=backend
            if backend in ("gpu","persistent","async"): env["HR_DYNAMIC_SHADER"]=str(Path("dilate.spv").resolve())
            if backend=="resident": env["HR_DYNAMIC_SHADER"]=str(Path("resident.spv").resolve())
            if mode.startswith("verify"): env["HR_DYNAMIC_VERIFY"]="1"
            stem=args.out/f"{name}-{rnd}-{mode}"
            for suffix in (".ses",".json"):
                stem.with_suffix(suffix).unlink(missing_ok=True)
            cmd=[Path("build/hyperroute.exe").resolve(),"--input",dsn,"--output",stem.with_suffix(".ses"),"--report",
                 stem.with_suffix(".json"),"--threads","1","--large-pages",*meta["project_rules"]]
            start=perf_counter()
            proc=subprocess.run(cmd,env=env,text=True,capture_output=True,timeout=2400)
            wall=perf_counter()-start
            if proc.returncode not in (0,2): raise RuntimeError(proc.stderr)
            rep=json.loads(stem.with_suffix(".json").read_text())
            row={k:rep[k] for k in ("connections","connections_routed","searches","expansions")}
            row["session"]=session_hash(stem.with_suffix(".ses"))
            if row!=reference.setdefault(name,row.copy()):raise RuntimeError(f"Output differs on {name}")
            match=re.search(r"dynamic vias (\d+) queries (\d+) hits (\d+) flushes (\d+) tiles",proc.stderr)
            if mode!="scalar" and not match:raise RuntimeError("Missing occupancy result")
            q,h,f,t=map(int,match.groups()) if match else (0,0,0,0)
            row.update(board=name,round=rnd,mode=mode,wall_s=wall,dsn_sha256=digest,queries=q,hits=h,dispatches=f,tiles=t)
            discarded=re.search(r"(\d+) discarded",proc.stderr)
            if discarded:row["discarded_tiles"]=int(discarded.group(1))
            input_words=re.search(r"(\d+) input words",proc.stderr)
            if input_words:row["input_words"]=int(input_words.group(1))
            with (args.out/"runs.jsonl").open("a") as out:out.write(json.dumps(row)+"\n")
            print(name,rnd,mode,q,h,f,round(wall,3),flush=True)
