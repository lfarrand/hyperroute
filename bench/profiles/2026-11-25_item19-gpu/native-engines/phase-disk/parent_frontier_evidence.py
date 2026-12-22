# SPDX-License-Identifier: AGPL-3.0-or-later
"""Verify external parent reads against the staged labels and independent scalar offers."""
from collections import defaultdict
from ctypes import c_float
from hashlib import sha256
import json
from pathlib import Path
from zipfile import ZipFile

from direct_refill_evidence import ledger
from patch_frontier_evidence import decode_rows, float32, reopen_patch, words
from plane_packet_evidence import commits

ROOT = Path(__file__).resolve().parent
END = 0xffffffff


def verify_walks(raw, packet, trace, rows, entry_packet=None):
    nx, ny, layers = raw[3:6]
    gen, steps = raw[7], raw[20]
    plane = nx * ny
    size = plane * layers
    ntiles = raw[15] // 8
    near = 30 + 2*raw[26] + 72 + 8*layers + 3*raw[25]
    directory = near + (2*steps+1)**2
    tiles = raw[directory:directory+ntiles]
    labels = directory + ntiles + ntiles*64*6
    inside = {}
    labels_by_node = {}
    costs = {}
    seeds = []
    bx = (nx+7)//8
    for layer in range(layers):
        for index,tile in enumerate(tiles):
            for lane in range(64):
                x = min((tile%bx)*8 + lane%8, nx-1)
                y = min((tile//bx)*8 + lane//8, ny-1)
                node = layer*plane + y*nx+x
                off = labels + 9*((layer*ntiles+index)*64+lane)
                parent, stamp, flags = raw[off+1:off+4]
                inside[node] = (parent, flags&255 == 8)
                labels_by_node[node] = (float32(raw[off]), stamp, flags)
                costs[node] = (raw[off+4],raw[off+5],float32(raw[off+6]),raw[off+7])
                if stamp == gen:
                    seeds.append(parent)

    if not packet or len(packet) != 1 + 2*packet[0] or len(trace)%3:
        raise ValueError('invalid parent directory or walk trace')
    ids = packet[1::2]
    if list(ids) != sorted(set(ids)) or any(n in inside or n >= size for n in ids):
        raise ValueError('invalid external parent IDs')
    outside = {}
    for n, link in zip(ids,packet[2::2],strict=True):
        p = link & 0x7fffffff
        if p != 0x7fffffff and p >= size:
            raise ValueError('invalid external successor')
        outside[n] = (END if p == 0x7fffffff else p, bool(link>>31))

    reached = set()
    starts = visits = 0
    for node in seeds:
        for depth in range(1, steps):
            if node not in outside:
                break
            starts += int(depth==1)
            visits += 1
            reached.add(node)
            node = outside[node][0]
    if reached != set(outside):
        raise ValueError('unreachable external directory entry')

    seen = defaultdict(list)
    for idx,depth,node in zip(trace[::3],trace[1::3],trace[2::3],strict=True):
        if idx >= len(rows) or depth >= steps or node not in outside:
            raise ValueError('invalid external read')
        seen[idx].append((depth,node))
    # Choose the smaller tables using entry data alone. Use the trace only to
    # locate the first missing operand once each table has been selected.
    keys = set(raw[30:30+2*raw[26]:2])
    neighbors = set(keys)
    for key in keys:
        layer, cell = divmod(key, plane)
        y, x = divmod(cell, nx)
        for yy in range(max(0,y-1),min(ny,y+2)):
            for xx in range(max(0,x-1),min(nx,x+2)):
                neighbors.add(layer*plane+yy*nx+xx)
        neighbors.update(z*plane+cell for z in range(layers))
    policies = {}
    for name, pool in [('entry',keys),('adjacent',neighbors)]:
        selected = set()
        roots = touches = 0
        for origin in pool:
            if origin not in inside or labels_by_node[origin][1] != gen:
                continue
            roots += 1
            node = origin
            for _ in range(steps):
                if node in inside:
                    node = inside[node][0]
                elif node in outside:
                    touches += 1
                    selected.add(node)
                    node = outside[node][0]
                else:
                    break
        first_miss = min((i for i,reads in seen.items()
                          if any(node not in selected for _,node in reads)),default=len(rows))
        if name=='entry' and entry_packet is not None:
            compact, actual_roots, actual_touches = entry_packet
            expected = [len(selected)]
            directory = dict(zip(ids,packet[2::2],strict=True))
            for node in sorted(selected):
                expected.extend((node,directory[node]))
            if tuple(expected)!=compact or (roots,touches)!=(actual_roots,actual_touches):
                raise ValueError('live entry gather differs from independent parent selection')
        policies[name+'_entries'] = len(selected)
        policies[name+'_bytes'] = 4 + 8*len(selected)
        policies[name+'_covered_prefix'] = first_miss
    valid = bool(raw[21])
    via_cost = float32(raw[19])
    def apply(offer, since):
        nonlocal valid
        dest,_,g,p,stamp,flags = offer
        _,old_stamp,old_flags = labels_by_node[dest]
        if old_stamp == gen and old_flags & 0x1000 and since < (old_flags >> 16 & 255):
            valid = False
        inside[dest] = (p, flags & 255 == 8)
        labels_by_node[dest] = (float32(g), stamp, flags)

    for i,row in enumerate(rows):
        origin = row[0]
        candidates = [row[j:j+6] for j in range(7,len(row),6)]
        # Planar offers precede the via walk. The accepted scalar rows supply
        # all parent mutations, including any changes to the resident path.
        g,stamp,flags = labels_by_node[origin]
        since = flags >> 16 & 255
        labels_by_node[origin] = (g,stamp,flags | 0x1000)
        for offer in candidates:
            if offer[5]&255 != 8:
                apply(offer,min(255,since+1))
        eligible = False
        for layer in range(layers):
            dest = layer*plane + origin%plane
            if dest == origin:
                continue
            physical,count,history,forbidden = costs[dest]
            dg,dstamp,dflags = labels_by_node[dest]
            base = c_float(g+via_cost).value
            history_cost = c_float(via_cost*c_float(1+history).value).value
            if forbidden or dstamp==gen and (base>=dg or c_float(g+history_cost).value>=dg):
                continue
            track_ok = not physical & 0x10000000 and (physical & 0xfffffff) in (0xfffffff,raw[6])
            if (dflags&0x100 or track_ok) and not (raw[16] and count):
                eligible = True
                break
        occ = row[6]&65535
        reads = []
        if (flags&255 != 8 and not row[6]&0xff0000 and eligible and occ!=65535 and
                not (raw[16] and occ) and not (valid and since>=steps)):
            node = origin
            for depth in range(steps):
                if node == END:
                    break
                if node in inside:
                    parent,is_via = inside[node]
                else:
                    reads.append((depth,node))
                    parent,is_via = outside[node]
                dx = node%nx - origin%nx
                dy = node%plane//nx - origin%plane//nx
                if (is_via and abs(dx)<=steps and abs(dy)<=steps and
                        raw[near+(dy+steps)*(2*steps+1)+dx+steps]):
                    break
                node = parent
        if reads != seen.get(i,[]):
            raise ValueError('external read order or scalar ancestry differs')
        for offer in candidates:
            if offer[5]&255 == 8:
                apply(offer,0)
        if bool(row[3]) != valid:
            raise ValueError('scalar via-cache validity differs')
    return starts, visits, len(seen), policies


def study(read):
    log = read('live/checks/video-0-metal.log').decode()
    actions = commits(log)
    pins = dict(line.split(maxsplit=1)[::-1] for line in read('download-pins.txt').decode().splitlines())
    out = []
    with (ZipFile(ROOT/'m4-long-patch-prefix.zip') as old, ZipFile(ROOT/'m4-patch-frontier.zip') as fixed,
          ZipFile(ROOT/'m4-priority-patch-tiles.zip') as tiles, ZipFile(ROOT/'m4-patch-occupancy-halo.zip') as halo,
          ZipFile(ROOT/'m4-pop-callbacks.zip') as callbacks):
        before = [r for r in json.loads(old.read('summary.json'))['samples'] if r['stop']==4]
        for r,g,c in zip(before,ledger(log,'hr_parent_gather'),ledger(log,'hr_parent_command'),strict=True):
            w,p = r['ordinal'],r['part']
            if g[:2]!=[w,p] or c[:2]!=[w,p] or min(g+c)<0:
                raise ValueError('unexpected dispatch or negative interval')
            stem = f'tiles-{w}-{p}'
            dense = halo.read(stem+'.bin')
            if pins[stem+'.bin'] != sha256(dense).hexdigest():
                raise ValueError('original input changed')
            packet = read(stem+'.parents')
            device = read(stem+'.device')
            if not device[8:].startswith(old.read(stem+'.device')[8:]):
                raise ValueError('previous commits changed')
            trace = words(read(stem+'.walks'))
            ref = f'patch-{w}-{p}.oracle'
            mask = callbacks.read(f'callbacks-{w}.bin')
            start = 8193 if p==0 else 3*len(mask)//4
            sample,rows = reopen_patch(tiles.read(stem+'.bin'),fixed.read('capture/'+ref)+old.read(ref),
                                        device,mask,start,limit=1024,queue_events=[])
            seeds,visits,walks,policies = verify_walks(words(dense),words(packet),trace,rows)
            if g[2:5]!=[seeds,visits,len(packet)] or c[2]!=4096*words(dense)[20]:
                raise ValueError('parent accounting differs')
            batch,*events = actions.pop((w,p))
            if batch.split()[1:]!=list(map(str,(w,p,len(rows),sample['stop'],len(dense)))):
                raise ValueError('incorrect live batch')
            probes = 0
            for i,(line,row) in enumerate(zip(events,rows,strict=True)):
                fields = list(map(int,line.split()[1:]))
                if fields[:6]!=[w,p,start+i,row[0]|row[1]<<32,row[2],row[4]] or not row[2]<=fields[6]<=11:
                    raise ValueError('scalar commit or probe count differs')
                probes += fields[6]
            out.append(dict(phase=r['phase'],window=w,part=p,holdout=r['holdout'],previous=r['committed'],
                            committed=len(rows),stop=sample['stop'],boundary=sample['boundary'],seeds=seeds,
                            visited_at_gather=visits,entries=(len(packet)-4)//8,added_bytes=len(packet),
                            base_bytes=len(dense),parent_walks=walks,external_reads=len(trace)//3,
                            unique_read=len(set(trace[2::3])),result_bytes=len(device)+4*(len(rows)+probes),
                            audit_capacity_bytes=c[2],parent_gather_ns=g[5],setup_ns=c[3],sync_ns=c[4],read_ns=c[5],**policies))
    if actions:
        raise ValueError('additional unselected dispatch')
    return out


def study_entry(read):
    log = read('live/checks/video-0-metal.log').decode()
    pins = dict(line.split(maxsplit=1)[::-1] for line in read('download-pins.txt').decode().splitlines())
    rows = []
    with ZipFile(ROOT/'m4-parent-frontier.zip') as full, ZipFile(ROOT/'m4-patch-occupancy-halo.zip') as base:
        baseline = study(full.read)
        if commits(log) != commits(full.read('live/checks/video-0-metal.log').decode()):
            raise ValueError('live commits changed')
        for b,g,c in zip(baseline,ledger(log,'hr_parent_gather'),ledger(log,'hr_parent_command'),strict=True):
            w,p = b['window'],b['part']
            stem = f'tiles-{w}-{p}'
            dense = base.read(stem+'.bin')
            if (g[:2]!=[w,p] or c[:2]!=[w,p] or min(g+c)<0 or pins[stem+'.bin']!=sha256(dense).hexdigest()
                    or read(stem+'.walks')!=full.read(stem+'.walks') or read(stem+'.device')!=full.read(stem+'.device')):
                raise ValueError('different input, external read, device commit or dispatch')
            compact = read(stem+'.parents')
            if len(compact)!=g[4] or c[2]!=b['audit_capacity_bytes']:
                raise ValueError('incorrect transfer length')
            gpu_rows = decode_rows(words(read(stem+'.device'))[2:])
            verify_walks(words(dense),words(full.read(stem+'.parents')),words(read(stem+'.walks')),gpu_rows,
                         (words(compact),g[2],g[3]))
            rows.append(dict(phase=b['phase'],window=w,part=p,committed=len(gpu_rows),stop=b['stop'],
                             roots=g[2],visits=g[3],entries=(len(compact)-4)//8,added_bytes=len(compact),
                             base_bytes=len(dense),external_reads=b['external_reads'],unique_read=b['unique_read'],
                             parent_gather_ns=g[5],setup_ns=c[3],sync_ns=c[4],read_ns=c[5]))
    return rows
