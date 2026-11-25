# SPDX-License-Identifier: AGPL-3.0-or-later
"""Run the integrated search under the original router and compare each complete route."""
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
p.add_argument("capture",type=Path)
p.add_argument("out",type=Path)
p.add_argument("boards",nargs="+")
p.add_argument("--rounds",type=int,default=3)
p.add_argument("--shader",type=Path,default=Path("forward.spv"))
p.add_argument("--resume",action="store_true")
args=p.parse_args()
sys.path.insert(0,str(args.repo/"tools"))
from ab_bench import session_hash
manifest=json.loads((args.capture/"input-manifest.json").read_text(encoding="utf-8-sig"))["boards"]
sys.path.insert(0,str(Path(__file__).resolve().parent.parent))
from route_checkpoint import recover
expected,completed=recover(args.out,manifest,"session_sha256",session_hash,args.resume)
for rnd in range(args.rounds+1):
    for name in (args.boards if rnd%2==0 else reversed(args.boards)):
        meta=manifest[name];dsn=args.capture/"ab/dsns"/(name+".dsn")
        if hashlib.sha256(dsn.read_bytes()).hexdigest()!=meta["dsn_sha256"]:raise RuntimeError(f"Input changed: {name}")
        arms=["verify"] if rnd==0 else ["cpu","gpu"] if rnd%2 else ["gpu","cpu"]
        for arm in arms:
            if (name,rnd,arm) in completed:
                continue
            env={k:v for k,v in os.environ.items() if not k.startswith("HR_FORWARD_")}
            if arm!="cpu":env.update(HR_FORWARD_SHADER=str(args.shader.resolve()),HR_FORWARD_WEIGHTED="1")
            if arm=="verify":env["HR_FORWARD_VERIFY"]="1"
            label=args.out/f"{name}-{rnd}-{arm}"
            for suffix in (".ses",".json"):
                label.with_suffix(suffix).unlink(missing_ok=True)
            cmd=[Path("build/hyperroute.exe").resolve(),"--input",dsn,"--output",label.with_suffix(".ses"),"--report",
                 label.with_suffix(".json"),"--threads","1","--large-pages",*meta["project_rules"]]
            start=perf_counter()
            run=subprocess.run(cmd,env=env,capture_output=True,text=True,timeout=1800)
            wall=perf_counter()-start
            if run.returncode not in (0,2):raise RuntimeError(run.stderr)
            rep=json.loads(label.with_suffix(".json").read_text())
            row={k:rep[k] for k in ("connections_routed","connections","expansions","searches")}
            row["session_sha256"]=session_hash(label.with_suffix(".ses"))
            if row!=expected.setdefault(name,row.copy()):raise RuntimeError(f"Complete routes differ on {name}")
            counts=re.search(r"forward GPU (\d+) of (\d+) windows (\d+) expansions",run.stderr)
            done,offered,work=map(int,counts.groups()) if counts else (0,0,0)
            row.update(board=name,round=rnd,mode=arm,wall_s=wall,dsn_sha256=meta["dsn_sha256"],
                       offered=offered,completed=done,gpu_expansions=work)
            with (args.out/"runs.jsonl").open("a") as f:f.write(json.dumps(row)+"\n")
            print(name,rnd,arm,done,offered,work,round(wall,3),flush=True)
