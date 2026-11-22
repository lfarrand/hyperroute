import sys, json, pcbnew
def analyse(path):
    b = pcbnew.LoadBoard(path)
    outl = pcbnew.SHAPE_POLY_SET()
    ok = b.GetBoardPolygonOutlines(outl, False)
    res = {"board": path.split('/')[-1], "outline_ok": bool(ok), "outline_count": outl.OutlineCount(),
           "holes": sum(outl.HoleCount(i) for i in range(outl.OutlineCount())), "pads": 0, "pads_net": 0, "wholly_outside": [], "straddling": []}
    for fp in b.GetFootprints():
        for pad in fp.Pads():
            res["pads"] += 1
            net = pad.GetNetname()
            layers = [l for l in pad.GetLayerSet().CuStack()]
            if not layers: continue
            if net: res["pads_net"] += 1
            poly = pcbnew.SHAPE_POLY_SET()
            pad.TransformShapeToPolygon(poly, layers[0], 0, 5000, pcbnew.ERROR_OUTSIDE)
            area = sum(abs(poly.Outline(i).Area()) for i in range(poly.OutlineCount()))
            inter = pcbnew.SHAPE_POLY_SET(poly)
            inter.BooleanIntersection(outl)
            ia = sum(abs(inter.Outline(i).Area()) for i in range(inter.OutlineCount()))
            frac = ia/area if area else 0
            centre_in = outl.Contains(pad.GetPosition())
            rec = {"ref": fp.GetReference(), "pad": pad.GetNumber(), "net": net, "frac_inside": round(frac,4), "centre_inside": bool(centre_in),
                   "x_mm": pad.GetPosition().x/1e6, "y_mm": pad.GetPosition().y/1e6}
            if frac < 1e-6: res["wholly_outside"].append(rec)
            elif frac < 1 - 1e-4: res["straddling"].append(rec)
    return res
out = [analyse(p) for p in sys.argv[2:]]
json.dump(out, open(sys.argv[1], "w"), indent=1)
for r in out:
    wo, st = r["wholly_outside"], r["straddling"]
    print(r["board"], "outline_ok", r["outline_ok"], "outlines", r["outline_count"], "holes", r["holes"], "pads", r["pads"],
          "| wholly outside:", len(wo), "(with net %d)" % sum(1 for x in wo if x["net"]), "parts", sorted({x["ref"] for x in wo}),
          "| straddling:", len(st), "(with net %d)" % sum(1 for x in st if x["net"]), [(x["ref"], x["pad"], x["net"], x["frac_inside"]) for x in st][:12])
