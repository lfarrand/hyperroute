# SPDX-License-Identifier: AGPL-3.0-or-later
"""Rebuild the timing graph from checked raw records (Python standard library)."""
from collections import defaultdict
import hashlib
import json
from pathlib import Path
import re
from statistics import median
import sys
from zipfile import ZipFile

root = Path(__file__).resolve().parent
sys.path.insert(0, str(root.parents[4]/"tools"))


def sha(raw):
    return hashlib.sha256(raw).hexdigest()


def parse_trace(text):
    rows = [line.split("\t") for line in text.splitlines()]
    header = rows[0]
    if header[0] != "clock" or header[3:] != ["0", "0"]:
        raise ValueError("unbalanced function hooks")
    hz, span = map(int, header[1:3])
    stage = {r[2]:int(r[3])/hz for r in rows if r[0]=="stage"}
    if sum(int(r[3]) for r in rows if r[0]=="stage") != span or len(stage)!=sum(r[0]=="stage" for r in rows):
        raise ValueError("incomplete stage coverage")
    emit = int(rows[-1][1])/hz
    if rows[-1][0] != "emit":
        raise ValueError("incomplete profiler output")
    symbols = {r[1]:r[2] for r in rows if r[0]=="symbol"}
    symbols["0"] = "Process entry"
    funcs,edges = defaultdict(lambda:[0,0,0]),defaultdict(lambda:[0,0])
    for r in rows:
        if r[0] != "edge":
            continue
        _,_,parent,fn,calls,inc,own = r
        calls,inc,own=map(int,(calls,inc,own))
        if not 0 <= own <= inc or not calls or parent not in symbols or fn not in symbols:
            raise ValueError(f"invalid call edge {r}")
        a=funcs[fn];a[0]+=calls;a[1]+=inc;a[2]+=own
        e=edges[parent,fn];e[0]+=calls;e[1]+=inc
    ids=["0"]+sorted(funcs,key=lambda i:-funcs[i][2])
    index={fn:i for i,fn in enumerate(ids)}
    functions=[[symbols[k],calls,round(inc/hz,7),round(own/hz,7),k] for k in ids
               for calls,inc,own in [funcs.get(k,[0,0,0])]]
    edges=[[index[a],index[b],calls,round(inc/hz,7)] for (a,b),(calls,inc) in edges.items()]
    return stage,span/hz,emit,functions,edges


def read_profile(z,stem):
    pin=json.loads(z.read(stem+".checked"))
    for ext,expected in zip((".tsv",".json",".log"),pin["raw"]):
        if sha(z.read(stem+ext))!=expected:raise ValueError(f"changed {stem}{ext}")
    stage,span,emit,functions,edges=parse_trace(z.read(stem+".tsv").decode())
    report=json.loads(z.read(stem+".json"))
    log=z.read(stem+".log").decode()
    def counters(s):return {k:float(v) for k,v in re.findall(r"(\w+)=([\d.eE+-]+)",s)}
    phases={name:counters(body) for name,body in re.findall(r"^native GPU phase (.*?) \| (.*)$",log,re.M)}
    names=[r["phase"] for r in report["phases"]]
    if list(phases)!=names[names.index("static build"):] or any(n not in stage for n in names):
        raise ValueError("missing routing or GPU phase")
    gpu=counters(re.search(r"^native HIP device (.*)$",log,re.M)[1])
    if not (gpu["launches"]==gpu["samples"]==sum(p["batches"] for p in phases.values()) and gpu["complete"]==1):
        raise ValueError("missing GPU event intervals")
    counts=tuple(map(int,re.search(r"native GPU prices (\d+) batches, (\d+) consumed",log).groups()))
    if counts!=(gpu["samples"],sum(v["consumed"] for v in phases.values())):raise ValueError("GPU count mismatch")
    residual=pin["wall_s"]-span-emit
    if residual<0:raise ValueError("negative process boundary interval")
    stage.update({"profiler output":emit,"process boundary":residual})
    host={k:sum(p[k] for p in phases.values())/1000 for k in ("open_ms","pack_ms","submit_ms","poll_ms")}
    device={k:gpu[k]/1000 for k in ("upload_ms","kernel_ms","download_ms")}
    return dict(stages=stage,wall=pin["wall_s"],host=host,device=device,batches=counts[0],consumed=counts[1],
                phases=phases,functions=functions,edges=edges,trial=pin["trial"],session=pin["session"])


def main():
    with ZipFile(sys.argv[1]) as z:
        lights=[read_profile(z,f"video-light-{i}") for i in (1,2,3)]
        calls=read_profile(z,"video-calls-1")
        if "source-locations.jsonl" in z.namelist():
            locations = {int(t["Address"],16): t["Symbol"][0] for t in
                         map(json.loads,z.read("source-locations.jsonl").decode("utf-8-sig").splitlines()) if t["Symbol"]}
            for fn in calls["functions"][1:]:
                site = locations.get(int(fn[4],16),{})
                name = site.get("FileName","").replace("\\","/").split("/")[-1]
                fn.extend((name,site.get("Line",0)))
        sample_rows=[r.split("\t") for r in z.read("sample-v2.tsv").decode().splitlines()]
        _,wall,user,kernel,waiting,failed=sample_rows[0]
        sample=dict(wall=float(wall),user=float(user),kernel=float(kernel),waiting=int(waiting),failed=int(failed),
                    leaves=sorted([[r[2],int(r[1])] for r in sample_rows[1:] if r[0]=="leaf"],key=lambda x:-x[1]),
                    lines=sorted([[r[2],int(r[3]),r[4],int(r[1])] for r in sample_rows[1:] if r[0]=="line"],key=lambda x:-x[3]))
        if not sample["leaves"] or not any("search_window" in k for k,n in sample["leaves"]):raise ValueError("missing CPU samples")
    if len({p["session"] for p in [*lights,calls]})!=1:raise ValueError("output mismatch")
    lights.sort(key=lambda x:x["wall"])
    if sum(f[3] for f in calls["functions"])>calls["wall"]+0.001:raise ValueError("exclusive time exceeds elapsed time")
    data=dict(lights=lights,calls=calls,sample=sample)
    page=root/"routing-hot-paths.html"
    s=page.read_text()
    encoded=json.dumps(data,separators=(",",":"),ensure_ascii=True).replace("<",r"\u003c")
    prefix='<script type="application/json" id="hr-profile-data">'
    start=s.index(prefix)+len(prefix);end=s.index('</script>',start)
    page.write_text(s[:start]+encoded+s[end:])
    print("median elapsed",median(x["wall"] for x in lights),"calls elapsed",calls["wall"],
          "functions",len(calls["functions"])-1,"distinct caller/callee pairs",len(calls["edges"]),
          "samples",sum(n for _,n in sample["leaves"]))


if __name__=="__main__":
    main()
