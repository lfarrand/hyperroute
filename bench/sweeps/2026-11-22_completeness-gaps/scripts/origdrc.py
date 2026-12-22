import sys, json, collections
import os; sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "..", "tools"))
import kicad_roundtrip as k
for p in sys.argv[1:]:
    name = p.split('/')[-1][:-10]
    k.drc(p, f"orig/{name}.drc.json", refill=False)
    d = json.load(open(f"orig/{name}.drc.json"))
    print(name, 'unconnected(as filed, pours as stored)', k.unconnected_count(p), 'violations', len(d['violations']), dict(collections.Counter(v['type'] for v in d['violations'])))
