# SPDX-License-Identifier: AGPL-3.0-or-later
"""Compare complete route times and assert identical work and sessions for all three arms."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import sys

p=argparse.ArgumentParser()
p.add_argument("repo", type=Path)
p.add_argument("capture", type=Path)
p.add_argument("out", type=Path)
p.add_argument("boards", nargs="+")
args=p.parse_args()
sys.path.insert(0,str(args.repo/"tools"))
import ab_bench as ab

args.out.mkdir(exist_ok=False)
boards=json.loads((args.capture/"input-manifest.json").read_text(encoding="utf-8-sig"))["boards"]
base={}
for rnd in range(3):
    for name in (args.boards if rnd%2==0 else reversed(args.boards)):
        dsn=args.capture/"ab/dsns"/(name+".dsn")
        meta=boards[name]
        if hashlib.sha256(dsn.read_bytes()).hexdigest()!=meta["dsn_sha256"]:
            raise ValueError("DSN checksum mismatch")
        for mode in ab.rotate_variants(["scalar","cpu","gpu"],rnd):
            for k in list(os.environ):
                if k.startswith(("HR_VIA_","HR_PACKED_")): del os.environ[k]
            os.environ["HR_PACKED_VIA"]=mode
            if mode=="gpu":
                os.environ["HR_VIA_EARLY"]="1"
                os.environ["HR_VIA_SHADER"]=str(Path("packed.spv").resolve())
            row=ab.run_once(mode,str(Path("build/hyperroute.exe").resolve()),["--threads","1","--large-pages"],
                            name,str(dsn),meta["project_rules"],str(args.out),rnd,timeout=1800)
            if "error" in row: raise RuntimeError(row["error"])
            key=tuple(row[k] for k in ("session_sha256","connections_routed","expansions","searches"))
            if key!=base.setdefault(name,key): raise RuntimeError(f"Different route on {name}")
            row["static_s"]=next(p["seconds"] for p in row.pop("phases") if p["phase"]=="static build")
            row.pop("work")
            row["dsn_sha256"]=meta["dsn_sha256"]
            with (args.out/"runs.jsonl").open("a") as f: f.write(json.dumps(row)+"\n")
            print(name,rnd,mode,row["wall_s"],flush=True)
