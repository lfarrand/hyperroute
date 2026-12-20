import sys, json, collections
off = json.load(open(sys.argv[1]))
import pcbnew
for r, path in zip(off, sys.argv[2:]):
    b = pcbnew.LoadBoard(path)
    offset = {(x["ref"], x["pad"], round(x["x_mm"],4), round(x["y_mm"],4)) for x in r["wholly_outside"] + r["straddling"]}
    nets = collections.defaultdict(lambda: [0, 0])
    for fp in b.GetFootprints():
        for pad in fp.Pads():
            n = pad.GetNetname()
            if not n or not list(pad.GetLayerSet().CuStack()): continue
            key = (fp.GetReference(), pad.GetNumber(), round(pad.GetPosition().x/1e6,4), round(pad.GetPosition().y/1e6,4))
            nets[n][0] += 1
            if key in offset: nets[n][1] += 1
    total = sum(max(0, n - 1) for n, k in nets.values())
    onb = sum(max(0, n - k - 1) for n, k in nets.values())
    touched = {n: v for n, v in nets.items() if v[1]}
    print(r["board"], "pad-count connections (sum n-1):", total, "on-board only:", onb, "excluded:", total - onb,
          "nets with an off-board pad:", len(touched), "of which wholly off-board:", sum(1 for n, k in touched.values() if n == k))
    if touched: print("  ", {n: tuple(v) for n, v in sorted(touched.items())})
