# SPDX-License-Identifier: AGPL-3.0-or-later
"""Compare whole router processes with the experimental via kernel on and off."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import sys

ap=argparse.ArgumentParser()
ap.add_argument("repo",type=Path)
ap.add_argument("capture",type=Path)
ap.add_argument("out",type=Path)
ap.add_argument("boards",nargs="+")
args=ap.parse_args()
sys.path.insert(0,str(args.repo/"tools"))
import ab_bench as ab

root=Path(__file__).resolve().parent
exe=root/"build/hyperroute.exe"
manifest=json.loads((args.capture/"input-manifest.json").read_text(encoding="utf-8-sig"))["boards"]
args.out.mkdir(exist_ok=False)
control={}
for rnd in range(3):
    for board in (args.boards if rnd%2==0 else reversed(args.boards)):
        dsn=args.capture/"ab/dsns"/(board+".dsn")
        entry=manifest[board]
        if hashlib.sha256(dsn.read_bytes()).hexdigest()!=entry["dsn_sha256"]:
            raise ValueError("DSN changed: "+board)
        for variant in ab.rotate_variants(["cpu","gpu"],rnd):
            if variant=="gpu":
                os.environ["HR_VIA_SHADER"]=str(root/"sites.spv")
            else:
                os.environ.pop("HR_VIA_SHADER",None)
            os.environ.pop("HR_VIA_VERIFY",None)
            logs=[]
            def runner(cmd, timeout):
                result=ab.run_process(cmd,timeout)
                logs.append(result[3])
                return result
            row=ab.run_once(variant,str(exe),["--threads","1","--large-pages"],board,str(dsn),
                            entry["project_rules"],str(args.out),rnd,timeout=1800,runner=runner)
            if row.get("error"): raise RuntimeError(row["error"])
            row["scan_logs"]=logs
            key=(row["session_sha256"],row["connections_routed"],row["expansions"],row["searches"])
            if key!=control.setdefault(board,key):
                raise RuntimeError(f"Output mismatch on {board} round {rnd} {variant}")
            row["static_seconds"]=next(x["seconds"] for x in row.pop("phases") if x["phase"]=="static build")
            row.pop("work",None)
            with (args.out/"runs.jsonl").open("a") as f: f.write(json.dumps(row)+"\n")
            print(board,variant,rnd+1,row["wall_s"],row["static_seconds"],logs[0][:120],flush=True)
