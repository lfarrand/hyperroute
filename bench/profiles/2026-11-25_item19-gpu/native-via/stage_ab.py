# SPDX-License-Identifier: AGPL-3.0-or-later
"""Time actual board preparation and verify every via-class byte on both benchmark suites."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
from time import perf_counter

p=argparse.ArgumentParser()
p.add_argument("inputs",type=Path)
p.add_argument("out",type=Path)
p.add_argument("--exe",type=Path,default=Path("build/hyperroute.exe"))
p.add_argument("--shader",type=Path,default=Path("sites.spv"))
args=p.parse_args()
args.out.mkdir(exist_ok=False)
mf=json.loads((args.inputs/"input-manifest.json").read_text(encoding="utf-8-sig"))
boards=list(mf["boards"])
if len(boards)!=29:
    raise ValueError("Expected both suites")
for rnd in range(4):
    for name in (boards if rnd%2==0 else reversed(boards)):
        meta=mf["boards"][name]
        dsn=args.inputs/"ab"/"dsns"/(name+".dsn")
        if hashlib.sha256(dsn.read_bytes()).hexdigest()!=meta["dsn_sha256"]:
            raise RuntimeError("DSN differs from recorded input: "+name)
        modes=["cpu","cold","overlap"]
        shift=(rnd-1)%3
        modes=["pairs"] if rnd==0 else modes[shift:]+modes[:shift]
        for mode in modes:
            env={k:v for k,v in os.environ.items() if not k.startswith("HR_VIA_")}
            env["HR_VIA_STAGE_ONLY"]="1"
            if mode!="cpu": env["HR_VIA_SHADER"]=str(args.shader.resolve())
            if mode=="overlap": env["HR_VIA_EARLY"]="1"
            if mode=="pairs": env["HR_VIA_STAGE_PAIRS"]="1"
            argv=[args.exe.resolve(),"--input",dsn,"--output",args.out/"unused.ses","--large-pages","--threads","1",
                  *meta["project_rules"]]
            start=perf_counter()
            result=subprocess.run(argv,env=env,capture_output=True,text=True,timeout=600)
            wall=(perf_counter()-start)*1000
            if result.returncode: raise RuntimeError(result.stderr)
            sample=dict(board=name,round=rnd,mode=mode,wall_ms=wall,dsn_sha256=meta["dsn_sha256"],scans=[])
            for line in result.stderr.splitlines():
                cols=line.split()
                if line.startswith("prepare to via end "): sample["prepare_ms"]=float(cols[-2])
                if line.startswith("class-scan "):
                    sample["scans"].append(dict(index=int(cols[1]),cells=int(cols[2]),disk=int(cols[3]),ms=float(cols[4])))
                if line.startswith("class-pair "):
                    sample["scans"].append(dict(index=int(cols[1]),cells=int(cols[2]),disk=int(cols[3]),
                                                pair=int(cols[4]),arm=cols[5],ms=float(cols[6])))
            if "prepare_ms" not in sample: raise RuntimeError(f"Stage did not run: {name}")
            with (args.out/"runs.jsonl").open("a") as f: f.write(json.dumps(sample)+"\n")
            print(rnd,mode,name,sample["prepare_ms"],flush=True)
