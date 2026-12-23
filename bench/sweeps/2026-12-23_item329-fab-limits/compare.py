# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Audit boards with the profile for their layer count, and run KiCad DRC with the same limits.

Usage: compare.py HYPERROUTE OUTPUT_FOLDER BOARD_LIST
BOARD_LIST has the path of one .kicad_pcb file on each line.
"""
import collections, concurrent.futures as cf, json, os, re, shutil, subprocess, sys
from pathlib import Path
exe, out = sys.argv[1], Path(sys.argv[2]); out.mkdir(exist_ok=True)
boards = [l.strip() for l in open(sys.argv[3]) if l.strip()]
PROF = {2: 'jlcpcb_2l_standard', 4: 'jlcpcb_4l_standard', 6: 'jlcpcb_6l_standard', 8: 'jlcpcb_8l_hdi'}
CODES = {'below_min_track_width': 'track_width', 'copper_spacing_violation': 'clearance',
         'below_min_via_annular_ring': 'annular_width', 'copper_to_board_edge': 'copper_edge_clearance'}
ENV = dict(os.environ, PATH='/usr/local/bin:/usr/bin:/bin')
def run(path):
    path = Path(path); name = path.stem; d = out / name; shutil.rmtree(d, ignore_errors=True); d.mkdir()
    pcb = d / 'b.kicad_pcb'; shutil.copyfile(path, pcb)
    layers = len(re.findall(r'^\s*\(\d+\s+"?[^"\s]+\.Cu"?\s', pcb.read_text(errors='replace'), re.M))
    prof = PROF.get(layers, '2026-standard-multilayer')
    # The project rules of the designer stay out: no project file for the audit.
    r = subprocess.run([exe, '--pcb-in', pcb, '--audit-board', '--fab-profile', prof, '--audit-json', d / 'a.json'],
                       capture_output=True, text=True)
    res = {'board': name, 'layers': layers, 'profile': prof, 'rc': r.returncode, 'out': r.stdout.strip(), 'err': r.stderr[-300:]}
    if not (d / 'a.json').exists(): return res
    j = json.load(open(d / 'a.json')); fab = None
    def find(o):
        nonlocal fab
        if isinstance(o, dict):
            if 'limits_not_checked' in o: fab = o
            for v in o.values(): find(v)
        elif isinstance(o, list):
            for v in o: find(v)
    find(j)
    lim = fab['profile']['limits_um']; ours = {c: [f for f in fab['hard_limit_findings'] if f['code'] == c] for c in CODES}
    mm = lambda k: (lim[k] or 0) / 1000
    pro = {"board": {"design_settings": {"rules": {"min_track_width": mm('min_track_width'), "min_clearance": mm('min_copper_spacing'),
        "min_via_annular_width": mm('min_via_annular_ring'), "min_copper_edge_clearance": mm('min_copper_to_routed_edge'),
        "min_via_diameter": 0.0, "min_through_hole_diameter": 0.0, "min_hole_clearance": 0.0, "min_hole_to_hole": 0.0}},
        "meta": {"version": 3}}, "net_settings": {"classes": [{"name": "Default", "clearance": 0.0, "track_width": 0.2, "via_diameter": 0.6, "via_drill": 0.3}]}}
    json.dump(pro, open(d / 'b.kicad_pro', 'w'))
    k = subprocess.run(['kicad-cli', 'pcb', 'drc', '--format', 'json', '--severity-all', '--all-track-errors', '-o', d / 'k.json', pcb],
                       capture_output=True, text=True, env=ENV)
    viol = json.load(open(d / 'k.json'))['violations'] if (d / 'k.json').exists() else []
    lims = {'track_width': mm('min_track_width'), 'clearance': mm('min_copper_spacing'), 'annular_width': mm('min_via_annular_ring'),
            'copper_edge_clearance': mm('min_copper_to_routed_edge')}
    kic = {c: [] for c in CODES}
    for v in viol:
        t = 'clearance' if v['type'] == 'shorting_items' else v['type']
        for c, kt in CODES.items():
            if t != kt: continue
            m = re.search(r'actual (-?[\d.]+)', v['description']); a = float(m[1]) if m else 0.0
            if a < lims[kt] - 1e-6: kic[c].append((a, [i['description'] for i in v['items']], v['items'][0]['pos'] if v['items'] else None))
    res['ours'] = {c: len(x) for c, x in ours.items()}; res['kicad'] = {c: len(x) for c, x in kic.items()}
    res['kfind'] = kic; res['ofind'] = ours; res['gaps'] = fab['limits_not_checked']; res['summary'] = fab['summary']
    return res
with cf.ThreadPoolExecutor(3) as ex: rows = list(ex.map(run, boards))
json.dump(rows, open(out / 'rows.json', 'w'))
tot = collections.Counter()
for r in rows:
    if 'ours' not in r: print(r['board'], 'FAILED', r['rc'], r['err']); continue
    print(f"{r['board'][:28]:28} {r['layers']}L rc={r['rc']}", ' '.join(f"{r['ours'][c]}/{r['kicad'][c]}" for c in CODES), 'objs', r['summary']['spacing_objects_checked'])
    for c in CODES: tot[c] += r['ours'][c]; tot['k ' + c] += r['kicad'][c]
print(dict(tot))
