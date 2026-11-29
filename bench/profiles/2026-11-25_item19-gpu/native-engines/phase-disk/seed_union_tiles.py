# SPDX-License-Identifier: AGPL-3.0-or-later
"""Join the two first-seed captures by world tile and replay the exact portable search."""
import argparse
from collections import defaultdict
from dataclasses import dataclass
from hashlib import sha256
import json
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
from zipfile import ZipFile

from cold_seed_evidence import probe_rows, seed_directory
from corner_batch_bound import as_csv
from direct_refill_evidence import ROOT, ledger, words
from patch_frontier_evidence import decode_rows
from seed_coupled_long_prefix import PINS, STOPS, build, certify, unpack
from seed_edge_evidence import check_snapshot
from seed_queue_codec import seed_queue, truncate, U32
from seed_request_packing import require
from seed_rollback import pack
from seed_tile_use import DIRECTIONS, predicted_tiles

LONG_ORACLE = "d76a1e624e02e5616e7c16ccfc1016e85ea226d8b39cf4db2f8ec6f3d4abe4b8"


def halo_ids(ids, nx, ny, radius):
    bx = (nx+7)//8
    halo = set()
    for tile in ids:
        x, y = 8*(tile % bx), 8*(tile//bx)
        for ty in range(max(0, y-radius)//8, min(ny-1, y+7+radius)//8+1):
            for tx in range(max(0, x-radius)//8, min(nx-1, x+7+radius)//8+1):
                halo.add(ty*bx+tx)
    return halo.difference(ids)


@dataclass
class Image:
    head: tuple
    keys: tuple
    tables: tuple
    core: dict
    halo: dict

    @classmethod
    def parse(cls, data):
        raw = words(data)
        head = raw[:30]
        nx, ny, layers = head[3:6]
        n = head[15]//8
        require(head[0] == 3 and head[2] == 0 and layers == 4 and head[14:16] == (8, 8*n),
                'cold image shape')
        a = 30+2*head[26]
        b = a+72+8*layers+3*head[25]+(2*head[20]+1)**2
        tiles = raw[b:b+n]
        require(tiles == tuple(sorted(set(tiles))) and len(tiles) == n, 'core directory')
        sites = b+n
        nodes = sites+n*6*64
        ids = nodes+n*layers*9*64
        h = ids+head[12]
        copies = layers if head[17] and not head[16] else 1
        stride = 1+64*copies
        expected = halo_ids(tiles, nx, ny, head[24])
        require(raw[ids:h] == tuple(sorted(expected)) and len(raw) == h+len(expected)*stride,
                'halo directory or extent')
        core = {}
        for i,t in enumerate(tiles):
            site = raw[sites+i*384:sites+(i+1)*384]
            layers_at = tuple(raw[nodes+(l*n+i)*576:nodes+(l*n+i+1)*576] for l in range(layers))
            core[t] = (site, layers_at)
        halo = {t:raw[h+i*stride:h+(i+1)*stride] for i,t in enumerate(raw[ids:h])}
        return cls(head, raw[30:a], raw[a:b], core, halo)

    def occupancy(self, t):
        site, layers = self.core[t]
        require(len(set(site[4::6])) == 1, 'block occupancy')
        counts = (tuple(v for nodes in layers for v in nodes[5::9])
                  if self.head[17] and not self.head[16] else site[3::6])
        return (site[4], *counts)

    def emit(self):
        head = list(self.head)
        head[12], head[15] = len(self.halo), 8*len(self.core)
        ids, halos = sorted(self.core), sorted(self.halo)
        out = [*head, *self.keys, *self.tables, *ids]
        for t in ids:
            out.extend(self.core[t][0])
        for layer in range(head[5]):
            for t in ids:
                out.extend(self.core[t][1][layer])
        out.extend(halos)
        for t in halos:
            out.extend(self.halo[t])
        return pack(out)


def combine(a, b):
    require(a.head[:12]+a.head[13:15]+a.head[16:26] == b.head[:12]+b.head[13:15]+b.head[16:26]
            and a.tables == b.tables, 'window, generation or parameters differ')
    shared = a.core.keys() & b.core.keys()
    for t in shared:
        require(a.core[t] == b.core[t], f'overlap core differs at {t}')
    for t in a.halo.keys() & b.halo.keys():
        require(a.halo[t] == b.halo[t], f'overlap halo differs at {t}')
    for src,dst in ((a,b), (b,a)):
        for t in src.core.keys() & dst.halo.keys():
            require(src.occupancy(t) == dst.halo[t], f'halo and core differ at {t}')
    core = a.core | b.core
    halo = (a.halo | b.halo)
    halo = {t:v for t,v in halo.items() if t not in core}
    require(set(halo) == halo_ids(core, *b.head[3:5], b.head[24]), 'union halo')
    return Image(b.head, b.keys, b.tables, core, halo)


def replace_one(text, before, after):
    require(text.count(before) == 1, f'unexpected fixture source: {before}')
    return text.replace(before, after)


def compile_fixture(route, folder):
    # Start with precisely the cap/stop instrumentation used by the long control.
    build(route, folder)
    for name in ('patch_live.hpp', 'forward_vectors.hpp'):
        src = route.read('source/src/'+name).decode()
        if name == 'forward_vectors.hpp':
            src = replace_one(src, 'src[15] > 81*8', 'src[15] > 162*8')
        (folder/name).write_text(src)
    header = folder/'prefix_search.hip.hpp'
    code = header.read_text()
    for old,new in (
        ('PrefixKey k=s.pop();', 'PrefixKey k=s.pop(); last_key=k;'),
        ('if (!s.size) { reason=', 'if (!s.size) { last_key=0; reason='),
        ('if (flags&2) return reached_goal;', 'if (flags&2) { record_stop("goal",x,y); return reached_goal; }'),
    ):
        code = replace_one(code, old, new)
    header.write_text(code)
    harness = (ROOT/'seed_coupled_long_prefix.cpp').read_text()
    for old,new in (
        ('static uint cap, heap_slots;', 'static uint cap, heap_slots; static unsigned long long last_key;'),
        ('dense[26] > 128', 'dense[26] > 256'),
        ('int main(', '#include "seed_union_tiles_codec.hpp"\nint main('),
        ('const auto snapshot = dense;', 'wire_round_trip(dense, bound);\n    const auto snapshot = dense;'),
        ("<< read_y <<", "<< read_y << ' ' << last_key <<"),
    ):
        harness = replace_one(harness, old, new)
    (folder/'seed_union_tiles_codec.hpp').write_bytes((ROOT/'seed_union_tiles_codec.hpp').read_bytes())
    source = folder/'union.cpp'
    source.write_text(harness)
    exe = folder/'union'
    subprocess.run(['c++','-std=c++20','-O2','-ffp-contract=off',source,'-o',exe],check=True)
    return exe


def labels(image):
    """Both original gatherers store absolute parent node IDs, including the root sentinel."""
    gen = image.head[7]
    live = 0
    for _, layers in image.core.values():
        for nodes in layers:
            for g, parent, stamp, fields in zip(nodes[::9], nodes[1::9], nodes[2::9], nodes[3::9], strict=True):
                require(parent == U32, 'non-root initial parent')
                if stamp == gen:
                    live += 1
                else:
                    require(stamp == gen ^ 1 and not g and not (fields & 0x1000), 'stale label')
    return live


def replay(exe, folder, blob, bound, oracle, trace, edges):
    paths = [folder/name for name in ('dense','bounds','packet','proposed','retained')]
    paths[0].write_bytes(blob)
    paths[1].write_bytes(pack(bound))
    cap = 4096

    def invoke(keep):
        return subprocess.check_output([exe, str(cap), str(keep), *paths], cwd=folder, text=True).split()

    stop, sx, sy, last = invoke(min(cap, len(oracle)))
    packet = paths[2].read_bytes()
    rows, probes, masks, code = unpack(packet, cap)
    keep, denied = certify(rows, probes, masks, oracle, trace, edges)
    check_snapshot(blob, rows, paths[3].read_bytes())
    if denied:
        again = invoke(keep)
        require(again == [stop, sx, sy, last] and paths[2].read_bytes() == packet, 'rollback rerun')
    check_snapshot(blob, oracle[:keep], paths[4].read_bytes())
    stop = STOPS[code] if stop == 'kernel' else stop
    x,y,k = int(sx),int(sy),int(last)
    nx,ny = bound[:2]
    node = k & U32
    first = 'denied-edge' if denied else 'oracle-end' if keep < len(rows) else stop
    stats = dict(proposed=len(rows), certified=keep, certified_offers=sum(r[2] for r in rows[:keep]),
                 certified_probes=sum(map(len,probes[:keep])), tail=len(rows)-keep,
                 tail_offers=sum(r[2] for r in rows[keep:]), first_boundary=first,
                 capped_certified=min(480,keep),
                 denial_at=denied[0] if denied else '', denial_node=denied[1] if denied else '',
                 denial_direction=denied[2] if denied else '', kernel_stop=stop, stop_attempt=len(rows)+1,
                 pop_key=k if k else '', pop_node=node if k else '', pop_layer=node//(nx*ny) if k else '',
                 pop_x=node%nx if k else '', pop_y=node//nx%ny if k else '',
                 access_x=x if x>=0 else '', access_y=y if y>=0 else '',
                 access_tile=(y//8)*((nx+7)//8)+x//8 if x>=0 and y>=0 else '',
                 return_bytes=len(packet), packet_sha256=sha256(packet).hexdigest())
    return stats, (rows, probes, masks, code), (folder/'wire').read_bytes()


def bound_section(archive, prefix):
    log = archive.read(prefix+'checks/video.log').decode()
    return {w:offset for w,part,offset,*_ in ledger(log, 'hr_fused_bounds') if part == 0}


def study(folder, journal=None):
    for name,pin in (PINS | {'seed_long_oracle.zip':LONG_ORACLE}).items():
        require(sha256((ROOT/name).read_bytes()).hexdigest() == pin, name)
    results = []
    with (ZipFile(ROOT/'m5-seed-edge-demand.zip') as old, ZipFile(ROOT/'seed_coupled_route.zip') as route,
          ZipFile(ROOT/'seed_long_oracle.zip') as extended):
        exe = compile_fixture(route,folder)
        offsets = [bound_section(old,'full/'),bound_section(route,'')]
        sample = json.loads(old.read('sample.json'))
        edges = defaultdict(lambda: defaultdict(list))
        for w, at, *edge in ledger(old.read('scalar/checks/video.log').decode(), 'hr_scalar_edge'):
            edges[w][at].append(edge)
        extra_edges = defaultdict(lambda: defaultdict(list))
        for w, at, *edge in ledger(extended.read('checks/video.log').decode(), 'hr_scalar_edge'):
            require(w in (20068,20830), 'unexpected extended sample')
            extra_edges[w][at].append(edge)
        modes = [s for s in route.read('checks/video.log').decode().splitlines() if s.startswith('hr_window_mode\t')]
        require(len(sample)==24 and all(set(o)=={c['window'] for c in sample} for o in offsets),
                'incomplete first-seed sample')
        for index,case in enumerate(sample):
            w = case['window']
            phase = case['phase']
            mode, counts = modes[w].split('\t')[1:]
            counts = list(map(int, counts.split()))
            early = [a-b for a,b in zip(counts[9:13],counts[13:],strict=True)]
            require(early == [min(8192,case['count']),0,0,0] and
                    ('negotiation' if mode.startswith('negotiate ') else mode)==phase, 'phase or stage')
            stem = f'{w}-0'
            blobs, wires, bounds, images = [], [], [], []
            for z, prefix, offset in zip((old,route), ('full/',''), offsets, strict=True):
                blob = z.read(f'{prefix}tiles-{stem}.bin')
                wire = z.read(f'{prefix}wire-{stem}.bin')
                b = words(wire)[offset[w]:]
                im = Image.parse(blob)
                require(im.emit()==blob and im.head[1]==w and len(b)==16 and b[8]==81 and not b[10]
                        and not b[15], 'cold capture round trip')
                blobs.append(blob)
                wires.append(wire)
                bounds.append(b)
                images.append(im)
            full, coupled = images
            require(bounds[0]==bounds[1], 'bound agreement')
            k, floor = seed_queue(blobs[1])
            require((k,floor)==truncate(*seed_queue(blobs[0]),128), 'coupled queue or external floor')
            require(set(seed_directory(words(blobs[0]), False)[1])==full.core.keys(), 'original selector')
            ray = 8 if phase=='negotiation' else 4
            chosen = predicted_tiles(*coupled.head[3:5], [(v&U32,v>>32) for v in k], 81, ray)
            require(chosen == coupled.core.keys(), 'coupled selector')
            union = combine(full,coupled)
            live = labels(union)
            blobs.append(union.emit())
            b = list(bounds[1])
            b[8] = len(union.core)
            bounds.append(b)
            oracle = decode_rows(words(old.read(f'scalar/patch-{stem}.oracle')))
            trace = probe_rows(old.read(f'scalar/patch-{stem}.probes'))
            require(len(oracle)==min(case['count'],1024), 'scalar coverage')
            if w in (20068,20830):
                n = len(oracle)
                new_oracle = decode_rows(words(extended.read(f'patch-{stem}.oracle')))
                new_trace = probe_rows(extended.read(f'patch-{stem}.probes'))
                require(oracle == new_oracle[:n] and trace == new_trace[:n] and
                        len(new_oracle) == {20068:1037,20830:1350}[w] and
                        {i:calls for i,calls in extra_edges[w].items() if i<=n} == edges[w],
                        'extended oracle overlap')
                oracle, trace, edges[w] = new_oracle, new_trace, extra_edges[w]
            base = None
            for arm, blob, bound, im in zip(('full','coupled','union'),blobs,bounds,(*images,union),strict=True):
                stats, (rows, probes, masks, code), wire = replay(exe,folder,blob,bound,oracle,trace,edges[w])
                limited = min(len(rows),480)
                if arm=='full':
                    saved = words(old.read(f'full/tiles-{stem}.device'))
                    require((limited,0 if limited==480 else code)==saved[:2] and
                            rows[:limited] == decode_rows(saved[2:]) and
                            probes[:limited] == probe_rows(old.read(f'full/probes-{stem}.bin')) and
                            tuple(masks[:limited]) == words(old.read(f'full/requests-{w}.bin')) and wire==wires[0],
                            'original control')
                if arm=='coupled':
                    cr,cp,cm,cs = unpack(route.read(f'return-{stem}.bin'),480)
                    require((rows[:limited],probes[:limited],masks[:limited],0 if limited==480 else code)
                            == (cr,cp,cm,cs) and wire==wires[1], 'coupled control')
                    base = (rows,probes,masks)
                    coupled_certified = stats['certified']
                if arm=='union':
                    n = len(base[0])
                    require((rows[:n],probes[:n],masks[:n]) == base, 'union changed coupled prefix')
                    require(stats['certified'] >= coupled_certified, 'shorter certified union')
                    if journal is not None:
                        for i in range(coupled_certified,stats['certified']):
                            print(json.dumps(dict(window=w, at=i+1, row=rows[i], probes=probes[i],
                                                  mask=masks[i], edges=edges[w].get(i+1,[])),
                                             separators=(',', ':')), file=journal)
                if stats['kernel_stop']=='neighbor-tile':
                    require(stats['access_tile'] not in im.core and 0<=stats['access_x']<bound[0] and
                            0<=stats['access_y']<bound[1], 'neighbor exit')
                if stats['kernel_stop']=='external-floor':
                    require(im.head[27] and stats['pop_key'] >= (im.head[29]<<32|im.head[28]), 'floor exit')
                # When a next scalar row exists, identify the precise neighbor read or
                # excluded minimum independently of the search's stop instrumentation.
                stop = stats['kernel_stop']
                at = len(rows)
                stats['scalar_next_key'] = ''
                stats['access_direction'] = ''
                if stats['first_boundary'] == stop and at < len(oracle):
                    next_node,next_hi = oracle[at][:2]
                    next_key = next_hi<<32 | next_node
                    stats['scalar_next_key'] = next_key
                    if stop=='external-floor':
                        require(next_key == (im.head[29]<<32 | im.head[28]), 'scalar excluded floor')
                    elif stop in ('neighbor-tile','goal'):
                        require(next_key == stats['pop_key'], 'scalar boundary key')
                        if stop=='neighbor-tile':
                            px, py = stats['pop_x'], stats['pop_y']
                            missing = [(d,px+dx,py+dy) for d,(dx,dy) in enumerate(DIRECTIONS)
                                       if im.head[8]<=px+dx<=im.head[10] and im.head[9]<=py+dy<=im.head[11] and
                                       ((py+dy)//8*((bound[0]+7)//8)+(px+dx)//8) not in im.core]
                            require(missing and missing[0][1:]==(stats['access_x'],stats['access_y']),
                                    'first missing scalar neighbor')
                            stats['access_direction'] = missing[0][0]
                if stop=='empty-queue':
                    require(not im.head[27] and len(rows)==case['count'], 'incomplete scalar exhaustion')
                results.append(dict(window=w, phase=phase, split='held out' if index%12>=6 else 'training',
                     arm=arm, generation=im.head[7], core=len(im.core), halo=len(im.halo),
                     overlap_core=len(full.core.keys() & coupled.core.keys()), union_live_labels=live,
                     seed_keys=im.head[26], external_floor=im.head[29]<<32|im.head[28] if im.head[27] else '',
                     oracle_rows=len(oracle), wire_bytes=len(wire), dense_bytes=len(blob),
                     dense_sha256=sha256(blob).hexdigest(), wire_sha256=sha256(wire).hexdigest(), **stats))
    return results


if __name__=='__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--journal', type=argparse.FileType('w'), help='write extra certified union rows')
    with TemporaryDirectory() as tmp:
        print(as_csv(study(Path(tmp), parser.parse_args().journal)), end='')
