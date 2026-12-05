# SPDX-License-Identifier: AGPL-3.0-or-later
"""Prepare key-addressed inputs and sparse checkpoint. Never reads a control stream."""
import argparse
from collections import Counter
from contextlib import contextmanager
import hashlib
import json
from math import inf, isfinite, sqrt
from pathlib import Path
from struct import Struct
from zipfile import ZipFile

HERE = Path(__file__).resolve().parent
PARAMS = Struct('<16i7I4f')
QUERY = Struct('<Iii2fI' + 'fI' * 5)
FLOAT = Struct('<f')
NODE = Struct('<3If4I2f')
SITE = Struct('<4Ii')
EDGE = Struct('<Ii')
META = Struct('<14I2f2d104f')


@contextmanager
def source(path):
    if path.is_dir():
        yield lambda name: (path / name).read_bytes()
    else:
        with ZipFile(path) as archive:
            yield archive.read


def f32(v):
    return FLOAT.unpack(FLOAT.pack(v))[0]


def axis(v, low, high):
    return max(low - v, v - high, 0)


def sample(p, r):
    """Evaluate only the heuristic inputs. The query's captured g is unused."""
    _, x, y, _, octile, goal = r[:6]
    _, shift, cg, fg, coarse_end, fine_end, fine = p[16:23]
    stop, fine_stop, slack, eps = p[23:]
    h = octile
    if goal != cg:
        corners = []
        for i in range(4):
            dist, tag = r[6+2*i:8+2*i]
            if tag & ~3 != cg | 4:
                if coarse_end:
                    dist = inf
                else:
                    coords = []
                    for a, v in enumerate((x, y)):
                        idx = (v >> shift) + ((i >> a) & 1)
                        coords.append(p[a] if idx <= p[4+a] else
                                      p[2+a]+1 if idx > p[6+a] else idx << shift)
                    lb = max(axis(coords[a], p[8+a], p[10+a]) for a in range(2))
                    dist = max(0., f32(stop - lb))
            corners.append(dist)
        h = max(h, 0., f32(f32(min(corners) * slack) - eps))
    if fine and isfinite(h):
        dist, tag = r[-2:]
        if tag & ~3 != fg | 4:
            if fine_end:
                dist = inf
            else:
                lo, hi = sorted((axis(x, p[12], p[14]), axis(y, p[13], p[15])))
                dist = f32(fine_stop - f32((hi - lo) + f32(lo * f32(sqrt(2)))))
        h = max(h, 0., f32(f32(dist * slack) - eps))
    return h


def stable(table, key, value, conflicts):
    if value != table.setdefault(key, value):
        conflicts.add(key)


def pack(read, out, fields):
    def rows(name, fmt):
        return Struct('<' + fmt).iter_unpack(read(name))
    files = {}
    def write(name, data):
        (out / name).write_bytes(data)
        files[name] = {'bytes': len(data), 'sha256': hashlib.sha256(data).hexdigest()}

    meta = read('meta')
    nx, ny, nl, gen, x0, y0, x1, y1, _, _, _, first, second, _ = META.unpack(meta)[:14]
    if (nx, ny, nl, x0, y0, x1, y1, first, second) != (3445,1181,4,0,0,3444,1180,8192,131072):
        raise ValueError('unsupported search mode')
    write('meta', meta)
    labels = {n: fixed & 15 for n, g, parent, stamp, d, fixed, since, pad in rows('labels','IfiI4B')}
    flags = dict(rows('flags','2I'))
    if flags.keys() & labels.keys():
        raise ValueError('duplicate fixed flag')
    fixed = flags | labels
    write('labels', read('labels'))
    # Fixed bits on unseen nodes are already represented by the immutable node table.
    cell = {n:(sc,occ,hist,f,forbid,own) for n,sc,occ,hist,f,forbid,own in rows('cells','3If3I')}
    values = {}
    for stage, n, hv in rows('fields', '2If'):
        if stage not in (1,3) or (stage,n) in values:
            raise ValueError('invalid field index')
        values[stage,n] = hv
    field_counts = []
    for index, stage in enumerate((1,3)):
        params = PARAMS.unpack(fields.read(f'rekey-{index}.params'))
        count = 0
        for r in QUERY.iter_unpack(fields.read(f'rekey-{index}.queries')):
            n = r[0]
            hv = sample(params, r)
            if (r[1],r[2]) != (n%nx, n//nx%ny) or FLOAT.pack(values.setdefault((stage,n),hv)) != FLOAT.pack(hv):
                raise ValueError(f'field mismatch at stage {stage} node {n}')
            count += 1
        if count != params[16]:
            raise ValueError('field packet length')
        field_counts.append(count)
    ids = sorted(fixed.keys() | cell.keys() | {n for _,n in values})
    packed = bytearray()
    for n in ids:
        sc,occ,hist,f,forbid,own = cell.get(n, (0,0,0.,fixed.get(n,0),0,0))
        if f != fixed.get(n,0):
            raise ValueError(f'fixed bits at {n}')
        mask = int(n in cell) | (int((1,n) in values)<<1) | (int((3,n) in values)<<2)
        packed.extend(NODE.pack(n,sc,occ,hist,f,forbid,own,mask,values.get((1,n),0.),values.get((3,n),0.)))
    write('nodes',packed)
    write('queue',read('pre1'))
    edges,via = {},{}
    edge_conflicts,via_conflicts = set(),set()
    edge_calls,via_calls = Counter(),Counter()
    for _,n,d,kind,ok in rows('edges','5I'):
        if d>=8 or kind>1 or ok>1:
            raise ValueError('invalid edge')
        stable(edges,(n*8+d)*2+kind,ok,edge_conflicts)
        edge_calls[kind] += 1
    for _,n,occ,_mask in rows('vias','2IiI'):
        if not -1<=occ<65535:
            raise ValueError('invalid occupancy')
        stable(via,n%(nx*ny),occ,via_conflicts)
        via_calls[occ] += 1
    write('edges',b''.join(EDGE.pack(k,-1 if k in edge_conflicts else edges[k]) for k in sorted(edges)))
    sites = {s:(valid,occ,own) for s,valid,occ,own in rows('sites','4I')}
    packed = bytearray()
    for site in sorted(via.keys() | sites.keys()):
        valid,occ,own = sites.get(site,(0,0,0))
        if valid and site in via and occ != (65535 if via[site]<0 else via[site]):
            via_conflicts.add(site)
        reply = -3 if site in via_conflicts else via.get(site,-2)
        packed.extend(SITE.pack(site,valid,occ,own,reply))
    write('sites',packed)
    result = dict(window=19903, input_bytes=sum(v['bytes'] for v in files.values()), files=files,
                  sparse_node_slots=len(ids), field_atoms=len(values), rekey_samples=field_counts,
                  edge_calls=dict(edge_calls), directed_edge_keys=len(edges), edge_conflicts=len(edge_conflicts),
                  via_calls=dict(via_calls), via_site_keys=len(via), via_conflicts=len(via_conflicts),
                  cell_occupancy=dict(Counter(v[1] for v in cell.values())),
                  history_range=[min(v[2] for v in cell.values()),max(v[2] for v in cell.values())])
    (out/'manifest.json').write_text(json.dumps(result,indent=2)+'\n')
    return result


if __name__ == '__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture',type=Path)
    parser.add_argument('output',type=Path)
    parser.add_argument('--rekeys',type=Path,default=HERE/'m4-live-rekey-fields.zip')
    args=parser.parse_args()
    args.output.mkdir(exist_ok=False,parents=True)
    with source(args.capture) as read, ZipFile(args.rekeys) as fields:
        print(json.dumps(pack(read,args.output,fields),indent=2))
