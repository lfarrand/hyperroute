# SPDX-License-Identifier: AGPL-3.0-or-later
"""Export a one-page vector overview of the interactive profile."""
from pathlib import Path
import json
import re

import matplotlib
matplotlib.use("Agg")
from matplotlib import pyplot as plt
from matplotlib.patches import FancyBboxPatch, FancyArrowPatch
from matplotlib.colors import to_rgb

root=Path(__file__).resolve().parent
html=(root/"routing-hot-paths.html").read_text()
data=json.loads(re.search(r'<script type="application/json" id="hr-profile-data">(.*?)</script>',html,re.S)[1])
run=data["lights"][1]; st=run["stages"]; wall=run["wall"]
colors=["#a8ddad","#62b971","#258344","#ffe0a0","#edb044","#b87912","#f8a69c","#e56658","#a6272f"]
thresholds=[.01,.1,.5,1,3,5,10,25]
def shade(p): return colors[sum(p>=t for t in thresholds)]
def seconds(x): return f"{x:.2f} s" if x>=1 else f"{x*1000:.1f} ms"
def percent(x): return "<0.01%" if x<.01 else f"{x:.2f}%"
fig,ax=plt.subplots(figsize=(14.4,9.8));fig.subplots_adjust(0,0,1,1);ax.set(xlim=(0,14.4),ylim=(0,9.8));ax.axis("off")
ink="#202c30";muted="#425156";line="#738084"
def box(x,y,width,title,detail,share):
    fill=shade(share);ax.add_patch(FancyBboxPatch((x,y),width,.69,boxstyle="round,pad=0.025,rounding_size=0.09",facecolor=fill,edgecolor="none"))
    luminance=sum(c*(z/12.92 if z<=.04045 else ((z+.055)/1.055)**2.4) for c,z in zip((.2126,.7152,.0722),to_rgb(fill)))
    text_color="#101819" if luminance>.18 else "white"
    ax.text(x+.16,y+.46,title,fontsize=11.5,color=text_color,weight="medium",va="center")
    ax.text(x+.16,y+.18,detail,fontsize=10,color=text_color,va="center")
def arrow(a,b):
    ax.add_patch(FancyArrowPatch(a,b,arrowstyle="-|>",mutation_scale=10,linewidth=.8,color=line,shrinkA=0,shrinkB=0))
ax.text(.5,9.28,"Where video routing spends its time",fontsize=24,weight="medium",color=ink)
ax.text(.5,8.90,"StudyPC  ·  Ryzen 9 9950X3D2 + Radeon RX 9070 XT  ·  one routing worker  ·  1,347 / 1,458 connections",fontsize=12,color=muted)
for x,title,detail in [(.5,"Process stages","Elapsed time · median-wall trial"),(5.18,"CPU hot paths","Estimated CPU seconds · separate sample"),(9.86,"GPU engine","Elapsed event intervals · overlap CPU")]:
    ax.text(x,8.28,title,fontsize=16,weight="medium",color=ink);ax.text(x,7.98,detail,fontsize=10,color=muted)
groups=[("Process launch, input and grid",list(st)[:list(st).index("negotiate 1")]),
        ("Negotiation · 15 passes",[k for k in st if k.startswith("negotiate ")]),
        ("Endgame",["endgame"]),("Second chance",["second chance"]),("Repair",["repair"]),("Cleanup and second chance",["cleanup","cleanup second chance"]),
        ("Export, smooth and verify",["export","smoothing","verify"]),("Finalize, write outputs and exit",list(st)[list(st).index("router finalization"):])]
# The process boundary interval includes both startup and teardown and cannot be split.
groups[0]=("Read board and construct grid",groups[0][1])
for i,(title,ks) in enumerate(groups):
    y=7-i*.87;v=sum(st[k] for k in ks)
    box(.5,y,4.04,title,f"{seconds(v)}   ·   {percent(v/wall*100)} of process",100*v/wall)
    if i<7:arrow((2.52,y-.025),(2.52,y-.15))
sample=data["sample"];n=sum(row[1] for row in sample["leaves"]);cpu=sample["user"]+sample["kernel"]
for i,(fn,count) in enumerate(sample["leaves"][:6]):
    v=count/n; name=fn.replace("kr::grid_router::GridRouter::","").replace("kr::detail::","")
    if "<" in name and "lambda" in name:name=name.split("<")[0].rstrip(":")+" · lambda"
    name=name.split("(")[0]
    if len(name)>37:name=name[:35]+"…"
    box(5.18,7-i*.87,4.04,name,f"≈ {seconds(v*cpu)}   ·   {percent(v*100)} of CPU",v*100)
h,d=run["host"],run["device"]
for i,(name,v) in enumerate([("Initialize Radeon",h["open_ms"]),("Pack cells on CPU",h["pack_ms"]),("Submit on CPU",h["submit_ms"]),("Poll from CPU",h["poll_ms"]),("Upload to Radeon",d["upload_ms"]),("Price kernel",d["kernel_ms"]),("Download prices",d["download_ms"])]):
    box(9.86,7-i*.87,4.04,name,f"{seconds(v)}   ·   {percent(v*100/wall)} of process",v*100/wall)
# CPU and GPU lists are separate measurements and neither is an extra pipeline stage.
ax.text(5.18,1.47,f"Complete route   {wall:.2f} s",fontsize=13,color=ink,weight="medium")
ax.text(5.18,1.13,f"{run['batches']:,} GPU batches measured",fontsize=10,color=muted)
labels=["<0.01%","0.01–0.1%","0.1–0.5%","0.5–1%","1–3%","3–5%","5–10%","10–25%","≥25%"]
for i,(color,label) in enumerate(zip(colors,labels)):
    x=.5+i*1.5;ax.plot([x,x+.18],[.56,.56],linewidth=7,color=color,solid_capstyle="butt");ax.text(x+.24,.56,label,va="center",fontsize=9,color=ink)
ax.text(.5,.18,"Impact is a share of the clock named in each column. The interactive graph includes all stages, function calls, source samples and timing ranges.",fontsize=9,color=muted)
plt.rcParams["svg.fonttype"]="none"
plt.rcParams["svg.hashsalt"]="hyperroute-item19-video"
output = root / "timing-overview.svg"
fig.savefig(output, metadata={"Date": None})
output.write_text("\n".join(line.rstrip() for line in output.read_text().splitlines()) + "\n")
