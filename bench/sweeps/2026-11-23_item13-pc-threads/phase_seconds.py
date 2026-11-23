import json,glob,statistics as st,os,re
def phases(d):
    for k in ("phases",):
        if k in d: return d[k]
    for v in d.values():
        if isinstance(v,dict) and "phases" in v: return v["phases"]
    return []
one=json.load(open(r"ab\r1_br8\video.json"))
ph=phases(one); print("keys:",sorted(ph[0].keys())[:3]); print(sorted({p["phase"] for p in ph if not p["phase"].startswith("negotiate")}), [k for k in one.keys() if "mem" in k or "rss" in k or "peak" in k])
want=["second chance","repair","cleanup second chance","endgame","cleanup"]
for b in ("kit-dev-coldfire-xilinx_5213","video","interf_u"):
    print("==",b)
    for v in ("main1","main8","br1","br8","br8off"):
        rows={}
        for r in (1,2,3):
            d=json.load(open(rf"ab\r{r}_{v}\{b}.json"))
            for p in phases(d):
                n=p.get("phase"); 
                if n.startswith("negotiate"): n="negotiate"
                rows.setdefault(n,{}).setdefault(r,0.0); rows[n][r]+=p.get("seconds",p.get("wall_seconds",0.0))
        med={n:st.median(x.values()) for n,x in rows.items()}
        tail=sum(med.get(n,0) for n in want)
        print(f"{v:7s} neg={med.get('negotiate',0):7.2f} "+" ".join(f"{n.replace(' ','_')}={med.get(n,0):6.2f}" for n in want)+f" tail={tail:6.2f} peakMB={d.get('peak_rss_mb',d.get('peak_memory_mb','?'))}")

