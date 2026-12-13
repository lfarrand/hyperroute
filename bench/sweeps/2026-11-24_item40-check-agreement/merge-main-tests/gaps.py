"""Smallest copper gap between different nets in a SES routed on its DSN (one rule, um)."""
import math, re, sys
dsn, ses = open(sys.argv[1]).read(), open(sys.argv[2]).read()
R = 10.0  # resolution um 10
place = {m[1]: (m[0], float(m[2]), float(m[3])) for m in re.findall(r'\(component (\S+) \(place (\S+) (\S+) (\S+)', dsn)}
images = {}
for name, body in re.findall(r'\(image (\S+) ((?:\(pin [^)]*\)\s*)+)\)', dsn):
    images[name] = [(p[1], p[0], float(p[2]), float(p[3])) for p in re.findall(r'\(pin (\S+) (\S+) (\S+) (\S+)\)', body)]
pads = {}
for name, body in re.findall(r'\(padstack "?([^"\s]+)"? ((?:\(shape [^\n]*?\)\)\s*)+)', dsn):
    pads[name] = re.findall(r'\(shape \((circle|rect) (\S+) ([^)]*)\)\)', body)
shapes = []  # (net, layer, kind, data)
for net, pins in re.findall(r'\(net "([^"]+)" \(pins ([^)]*)\)', dsn):
    for pin in pins.split():
        ref, num = pin.split('-')
        img, px, py = place[ref]
        for n, ps, dx, dy in images[img]:
            if n != num: continue
            for kind, layer, args in pads[ps]:
                a = list(map(float, args.split()))
                if kind == 'circle': shapes.append((net, layer, 'c', (px + dx, py + dy, a[0] / 2)))
                else: shapes.append((net, layer, 'r', (px + dx + a[0], py + dy + a[1], px + dx + a[2], py + dy + a[3])))
n_pad = len(shapes)
for net, body in re.findall(r'\(net (\S+)\n((?:\s*\((?:wire|via)[^\n]*\n)+)', ses):
    for layer, w, pts in re.findall(r'\(path (\S+) (\d+)\s+([-\d\s]+)\)', body):
        v = list(map(int, pts.split())); v = [(v[i] / R, v[i + 1] / R) for i in range(0, len(v), 2)]
        for a, b in zip(v, v[1:]): shapes.append((net, layer, 's', (a, b, int(w) / R / 2)))
    for ps, x, y in re.findall(r'\(via (\S+) (\S+) (\S+)\)', body):
        d = float(re.search(r'_(\d+):', ps).group(1))
        for layer in ('F.Cu', 'B.Cu'): shapes.append((net, layer, 'c', (int(x) / R, int(y) / R, d / 2)))
def samples(s):
    k, d = s[2], s[3]
    if k == 'c': return [((d[0], d[1]), d[2])]
    if k == 's':
        (ax, ay), (bx, by), r = d; n = max(1, int(math.hypot(bx - ax, by - ay)))
        return [((ax + (bx - ax) * i / n, ay + (by - ay) * i / n), r) for i in range(n + 1)]
    x0, y0, x1, y1 = d; out = []
    for i in range(int(x1 - x0) + 1):
        out += [((x0 + i, y0), 0), ((x0 + i, y1), 0)]
    for j in range(int(y1 - y0) + 1):
        out += [((x0, y0 + j), 0), ((x1, y0 + j), 0)]
    return out
best = None
routed = [s for s in shapes if s[2] == 's' or (s[2] == 'c' and s in shapes[len(shapes) - 0:])]
for i, s in enumerate(shapes):
    for j in range(i + 1, len(shapes)):
        t = shapes[j]
        if s[0] == t[0] or s[1] != t[1] or j < n_pad: continue
        g = min(math.hypot(p[0] - q[0], p[1] - q[1]) - rp - rq for p, rp in samples(s) for q, rq in samples(t))
        if best is None or g < best[0]: best = (round(g, 1), s[0], s[2], t[0], t[2], s[1])
print('smallest gap um, net, kind, net, kind, layer:', best)
