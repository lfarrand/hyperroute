import json, os, sys
R = r"D:\hr-item28-2026-11-23\sweep"
GS = ["g1","g2","g3","g4","g5","g6","g7","g8"]
CV = {"def":"(none)","order":"order","twophase":"two-phase","handoff2":"handoff=2","handoff4":"handoff=4","handoff8":"handoff=8",
      "tail4":"tail-partial=4","tail8":"tail-partial=8","big8":"big-partial=8","big16":"big-partial=16","spread":"spread","decay":"decay",
      "soft":"soft-margin","h4t4":"handoff=4,tail-partial=4","h4t8":"handoff=4,tail-partial=8","h6":"handoff=6",
      "softt4":"soft-margin,tail-partial=4","h4soft":"handoff=4,soft-margin","t4b32":"tail-partial=4,big-partial=32",
      "tail12":"tail-partial=12","tail16":"tail-partial=16","h5":"handoff=5","t8h2":"handoff=2,tail-partial=8",
      "t8h3":"handoff=3,tail-partial=8","t12h2":"handoff=2,tail-partial=12"}
BO = ["pic_programmer","StickHub","complex_hierarchy","ecc83-pp","multichannel_mixer-unrouted","interf_u","kit-dev-coldfire-xilinx_5213","video"]
SH = {"pic_programmer":"pic","StickHub":"StickHub","complex_hierarchy":"complex","ecc83-pp":"ecc83","multichannel_mixer-unrouted":"mixer","interf_u":"interf_u","kit-dev-coldfire-xilinx_5213":"coldfire","video":"video"}
rows = {}; order = []
for g in GS:
    p = os.path.join(R, g, "runs.jsonl")
    if not os.path.exists(p): continue
    for line in open(p):
        r = json.loads(line); rows[(r["board"], r["variant"])] = r
        if r["variant"] not in order: order.append(r["variant"])
out = ["| `--converge` | " + " | ".join(SH[b] for b in BO) + " | verdict |", "|---" * (len(BO) + 2) + "|"]
d = {b: rows[(b, "def")] for b in BO}
out.append("| (none) | " + " | ".join("%d/%d, %s" % (d[b]["connections_routed"], d[b]["connections"], format(d[b]["expansions"], ",")) for b in BO) + " | today |")
flat = []
for v in order:
    if v == "def": continue
    cells = []; fewer = []; higher = []
    for b in BO:
        r = rows.get((b, v))
        if r is None: cells.append("missing"); fewer.append(SH[b]); continue
        dr = r["connections_routed"] - d[b]["connections_routed"]; x = r["expansions"] / d[b]["expansions"]
        same = r["session_sha256"] == d[b]["session_sha256"]
        c = "same" if same and r["expansions"] == d[b]["expansions"] else ("same routes, %.3fx" % x) if same else ("%+d, %.3fx" % (dr, x) if dr else "%.3fx" % x)
        cells.append(c)
        if dr < 0: fewer.append(SH[b])
        if b in ("kit-dev-coldfire-xilinx_5213", "video") and r["expansions"] > d[b]["expansions"]: higher.append(SH[b])
        flat.append({"variant": v, "converge": CV.get(v, v), "board": b, "routed": r["connections_routed"], "connections": r["connections"],
                     "expansions": r["expansions"], "searches": r.get("searches"), "session_sha256": r["session_sha256"],
                     "same_session_as_default": same})
    pic = rows[("pic_programmer", v)]["expansions"]
    why = []
    if fewer: why.append("fewer routed on " + ", ".join(fewer))
    if higher: why.append("more expansions on " + ", ".join(higher))
    if pic > 2987956: why.append("pic not halved")
    out.append("| `%s` | %s | %s |" % (CV.get(v, v), " | ".join(cells), "not kept: " + "; ".join(why) if why else "meets the bar"))
for b in BO:
    r = d[b]; flat.append({"variant": "def", "converge": "", "board": b, "routed": r["connections_routed"], "connections": r["connections"],
        "expansions": r["expansions"], "searches": r.get("searches"), "session_sha256": r["session_sha256"], "same_session_as_default": True})
open(os.path.join(R, "..", "screen.md"), "w", encoding="utf-8", newline="\n").write("\n".join(out) + "\n")
json.dump(sorted(flat, key=lambda x: (x["variant"], x["board"])), open(os.path.join(R, "..", "screen.json"), "w", newline="\n"), indent=1)
print("\n".join(out))

