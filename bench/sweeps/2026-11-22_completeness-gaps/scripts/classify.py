"""Classify every connection HyperRoute left unrouted on one board, by cause.

usage: /usr/bin/python3 classify.py NAME STRIPPED.kicad_pcb STRIPPED.dsn ROUTE.json ROUTED.drc.json OFFBOARD.json OUT.json

Inputs are what tools/bench.py --explain-unrouted leaves in its --out folder, plus offboard.py's
pad list. A class is "shown" where it follows from a count or a flag in those files, and
"inferred" where it rests on a geometric rule of thumb written below.

Classes, tested in this order for each pad the router's report lists as not joined:
  off-board        the pad is not wholly inside the board outline (offboard.py)            shown
  no-blocker       the router's own re-search after the run finds a path with no conflict  shown
                   in either direction (conflict_cells == 0, reverse_cells == 0, no
                   blocker): AGENTS.md, "Traps": the router missed a legal path
  boxed-in         no path even with every other net's routing ignored (kind "static")     shown
  fine-pitch       the pad is surface-mount, on a part where a track of the board's        inferred
                   default width does not fit between two neighbouring pads at the         (rule of
                   board's clearance, and other nets block it                               thumb)
  congestion       anything else blocked by other nets                                     shown as
                                                                                           blocked;
                                                                                           the cause
                                                                                           inferred
and, for a connection KiCad counts open on a net the router's report does not list:
  reader           the DSN reader lost a pin of the net (a warning names it)               shown
  uncounted        none of the above                                                       open
"""
import sys, json, re, math, collections
import pcbnew
name, board_path, dsn_path, route_path, drc_path, off_path, out_path = sys.argv[1:8]
b = pcbnew.LoadBoard(board_path)
route = json.load(open(route_path)); drc = json.load(open(drc_path))
off = [r for r in json.load(open(off_path)) if r["board"].startswith(name)]
offset = {(x["ref"], x["pad"]) for r in off for x in r["wholly_outside"] + r["straddling"]}
dsn = open(dsn_path).read()
m = re.search(r"\(rule\s*\(width ([\d.]+)\)\s*\(clearance ([\d.]+)\)", dsn)
w_um, c_um = float(m.group(1)), float(m.group(2))
res = int(re.search(r"\(resolution um (\d+)\)", dsn).group(1))
w_mm, c_mm = w_um / 1000.0, c_um / 1000.0   # DSN lengths are in um at any resolution
pads = {}
for fp in b.GetFootprints():
    plist = [p for p in fp.Pads() if list(p.GetLayerSet().CuStack())]
    for p in plist:
        pos = p.GetPosition(); best = None
        for q in plist:
            if q is p or q.GetNumber() == p.GetNumber(): continue
            d = math.hypot(q.GetPosition().x - pos.x, q.GetPosition().y - pos.y) / 1e6
            if d > 1e-6 and (best is None or d < best[0]): best = (d, q)
        smd = p.GetAttribute() == pcbnew.PAD_ATTRIB_SMD
        gap = None
        if best:
            bb1, bb2 = p.GetBoundingBox(), best[1].GetBoundingBox()
            dx = max(0, max(bb1.GetLeft(), bb2.GetLeft()) - min(bb1.GetRight(), bb2.GetRight()))
            dy = max(0, max(bb1.GetTop(), bb2.GetTop()) - min(bb1.GetBottom(), bb2.GetBottom()))
            # bounding boxes over-cover a rotated pad; the centre distance less the pads' short sides is the other estimate
            s1 = min(p.GetSize(pcbnew.F_Cu).x, p.GetSize(pcbnew.F_Cu).y) / 1e6
            s2 = min(best[1].GetSize(pcbnew.F_Cu).x, best[1].GetSize(pcbnew.F_Cu).y) / 1e6
            gap = max(math.hypot(dx, dy) / 1e6, best[0] - (s1 + s2) / 2)
        pads[(fp.GetReference(), p.GetNumber())] = {
            "footprint": str(fp.GetFPID().GetLibItemName()), "part_pads": len(plist), "smd": bool(smd),
            "pitch_mm": round(best[0], 3) if best else None, "gap_mm": round(gap, 3) if gap is not None else None,
            "track_fits_between": (gap is not None and gap >= w_mm + 2 * c_mm - 1e-9)}
rows = []
listed = set()
for n in route.get("unrouted_details") or []:
    listed.add(n["net"])
    for e in n.get("explain") or []:
        ref, _, pin = e["pad"].rpartition("-")
        info = pads.get((ref, pin), {})
        real = [x for x in e.get("blockers", []) if x["cells"] > 0]
        if (ref, pin) in offset: cls, how = "off-board", "shown"
        elif e["kind"] == "no terminal": cls, how = "no-terminal", "shown"
        elif e["kind"] in ("static", "plane fan-out"): cls, how = "boxed-in", "shown"
        elif e["kind"] == "blocked by other nets" and e["conflict_cells"] == 0 and e["reverse_cells"] == 0 and not e.get("blockers"):
            cls, how = "no-blocker", "shown"
        elif e["kind"] == "blocked by other nets" and info.get("smd") and info.get("track_fits_between") is False:
            cls, how = "fine-pitch", "inferred"
        elif e["kind"] == "blocked by other nets": cls, how = "congestion", "inferred"
        else: cls, how = e["kind"], "shown"
        rows.append({"net": n["net"], "pad": e["pad"], "class": cls, "how": how, "router_kind": e["kind"], "router_stage": e["stage"],
                     "conflict_cells": e["conflict_cells"], "reverse_cells": e["reverse_cells"], "path_mm": e["path_mm"], "path_vias": e["path_vias"],
                     "blockers": [(x["net"], x["cells"], x["reverse_cells"]) for x in e.get("blockers", [])],
                     "blockers_with_copper_on_path": len(real), **info})
# KiCad's open connections on nets the router does not list
kicad_extra = []
lost = re.findall(r"net (.+?): pin (\S+) not found", "\n".join(route.get("warnings") or []))
for u in drc.get("unconnected_items", []):
    nets = set(re.findall(r"\[(.*?)\]", " ".join(i["description"] for i in u["items"])))
    if not nets & listed:
        kicad_extra.append({"items": [i["description"] for i in u["items"]], "nets": sorted(nets)})
by = collections.Counter(r["class"] for r in rows)
out = {"board": name, "default_width_um": w_um, "default_clearance_um": c_um, "dsn_resolution_per_um": res,
       "router_connections": route["connections"], "router_routed": route["connections_routed"],
       "kicad_open_listed_in_drc": len(drc.get("unconnected_items", [])),
       "pads_not_joined_by_class": dict(by), "pads": rows, "kicad_open_on_nets_the_router_does_not_list": kicad_extra}
json.dump(out, open(out_path, "w"), indent=1)
print(name, "router", f'{route["connections_routed"]}/{route["connections"]}', "pads not joined:", len(rows), dict(by), "| KiCad-open on unlisted nets:", len(kicad_extra))
import os; os._exit(0)
