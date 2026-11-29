# SPDX-License-Identifier: AGPL-3.0-or-later
"""Recompile the two long proposals and audit the independent full scalar run."""
import argparse
from collections import defaultdict
from hashlib import sha256
import json
from pathlib import Path
from tempfile import TemporaryDirectory
from zipfile import ZipFile

from cold_seed_evidence import probe_rows
from direct_refill_evidence import ROOT, ledger, words
from patch_frontier_evidence import decode_rows
from seed_coupled_long_prefix import LONG, PINS, build, certify, run, unpack
from seed_edge_evidence import by_window, check_snapshot
from seed_host_handback import scalar_queue
from seed_long_oracle_run import instrument
from seed_queue_codec import seed_queue
from seed_request_packing import require, verify_route
from seed_rollback import key

TARGETS = {20068: 1036, 20830: 1349}


def boundary(dense, rows, successor, attempts, neighbors, detail, x, y, stop):
    """Match the first unsupported access to the scalar queue and neighbor walk."""
    data = words(dense)
    nx, ny = data[3:5]
    at = len(rows) + 1
    heap, _ = scalar_queue(dense, rows)
    _, floor = seed_queue(dense)
    # Both captures make exactly one live scalar pop at this boundary.
    require(attempts == [[at, key(successor), 1, 0]], 'raw boundary pop')
    layer, index = divmod(successor[0], nx*ny)
    sy, sx = divmod(index, nx)
    local = heap[0]
    info = dict(at=at, cause=detail, local_key=local, scalar_key=key(successor),
                scalar_node=successor[0], layer=layer, scalar_x=sx, scalar_y=sy)
    if detail == 'external-floor':
        require(stop == 2 and floor is not None and local >= floor == key(successor), 'excluded queue minimum')
        local_layer, pt = divmod(local & 0xffffffff, nx*ny)
        require((pt % nx, pt // nx) == (x, y), 'retained queue coordinates')
        return dict(**info, floor=floor, local_layer=local_layer, local_x=x, local_y=y)
    require(stop == 1 and detail == 'neighbor-tile' and local == key(successor), 'neighbor queue minimum')
    offset = 30+2*data[26]+72+8*data[5]+3*data[25]+(2*data[20]+1)**2
    tiles = set(data[offset:offset+data[15]//8])
    steps = ((1,0),(1,1),(0,1),(-1,1),(-1,0),(-1,-1),(0,-1),(1,-1))
    expected = [[at, successor[0], d, sx+dx, sy+dy] for d,(dx,dy) in enumerate(steps)
                if data[8] <= sx+dx <= data[10] and data[9] <= sy+dy <= data[11]]
    require(neighbors == expected, 'scalar neighbor walk')
    width = (nx+7)//8
    for _, _, direction, xx, yy in neighbors:
        tile = yy//8*width+xx//8
        if tile not in tiles:
            require((xx, yy) == (x, y), 'first missing neighbor differs')
            return dict(**info, direction=direction, read_x=x, read_y=y, tile=tile)
    raise ValueError('all neighbor tiles resident')


def audit(read):
    for name, pin in PINS.items():
        require(sha256((ROOT/name).read_bytes()).hexdigest() == pin, name)
    with ZipFile(ROOT/'seed_coupled_route.zip') as route, ZipFile(ROOT/'m5-seed-edge-demand.zip') as old:
        settings = json.loads(read('settings.json'))
        command = settings['command']
        process = json.loads(read('process.json'))
        original_cmd = json.loads(old.read('scalar/process.json'))['command']
        require(command == process['command'] and command[1:] == original_cmd[1:] and
                settings['env'] == {} and settings['source_archive'] == PINS, 'runtime pins')
        source = 'source/src/router_search.cpp'
        require(read(source) == instrument(old.read('scalar/'+source).decode()).encode() and
                sha256(read(source)).hexdigest() == settings['source_sha256'] and
                sha256(read('build/hyperroute')).hexdigest() == settings['binary'], 'source or binary')
        started = json.loads(read('started.json'))
        active = [p for p in json.loads(read('during-route.json')) if p['name'] == 'hyperroute']
        require(len(active) == 1 and (active[0]['pid'], active[0]['ppid']) == (started['pid'], started['parent'])
                and active[0]['command'] == ' '.join(command), 'route process')
        imported = json.loads(read('import.json'))
        require(imported == dict(kicad='10.0.8', **settings['board_pins']), 'import pin')
        # Original scalar SES and report are already in the pinned coupled-route bundle.
        clocks = verify_route(lambda n: route.read(n) if n.startswith('original/') else read(n), old.read)
        log = read('checks/video.log').decode()
        edges = defaultdict(lambda: defaultdict(list))
        for w, at, *edge in ledger(log, 'hr_scalar_edge'):
            require(w in TARGETS and 1 <= at <= TARGETS[w]+1, 'edge outside capture')
            edges[w][at].append(edge)
        overlap = {w: [[at, *e] for at, calls in by_at.items() if at <= 1024 for e in calls]
                   for w, by_at in edges.items()}
        old_edges = by_window(old.read('scalar/checks/video.log').decode(), 'hr_scalar_edge')
        for w in TARGETS:
            require(overlap.get(w, []) == old_edges.get(w, []), 'overlapping scalar geometry')
        offsets = {w:off for w,part,off,*_ in ledger(route.read('checks/video.log').decode(), 'hr_fused_bounds')
                   if part == 0}
        goals = by_window(log, 'hr_long_goal')
        attempts = by_window(log, 'hr_long_raw')
        neighbors = by_window(log, 'hr_long_neighbor')
        require(set(goals) == set(attempts) == set(neighbors) == set(TARGETS), 'target windows')
        output, journal = [], []
        with TemporaryDirectory() as tmp:
            folder = Path(tmp)
            exe = build(route, folder)
            for w, count in TARGETS.items():
                stem = f'{w}-0'
                dense = route.read(f'tiles-{stem}.bin')
                (folder/'dense').write_bytes(dense)
                bound = route.read(f'wire-{stem}.bin')[offsets[w]*4:]
                require(len(bound) == 64 and words(bound)[8] == 81, 'bounds extent')
                (folder/'bounds').write_bytes(bound)
                packet, detail, x, y = run(folder, exe, LONG, count)
                rows, probes, masks, stop = unpack(packet, LONG)
                oracle = decode_rows(words(read(f'patch-{stem}.oracle')))
                trace = probe_rows(read(f'patch-{stem}.probes'))
                require(len(rows) == count and len(oracle) == len(trace) == count+1, 'capture extent')
                for ext in ('oracle', 'probes'):
                    name = f'patch-{stem}.{ext}'
                    require(read(name).startswith(old.read('scalar/'+name)), 'original scalar prefix')
                require(certify(rows, probes, masks, oracle, trace, edges[w]) == (count, None),
                        'earlier scalar denial')
                nx, ny = words(dense[:24])[3:5]
                for at, (goal, row) in enumerate(zip(goals[w], oracle, strict=True), 1):
                    _, node, layer, gx, gy, is_goal = goal
                    require(goal[0] == at and node == row[0] == (layer*ny+gy)*nx+gx and is_goal == 0,
                            'scalar goal or pop')
                check_snapshot(dense, oracle[:count], (folder/'retained').read_bytes())
                access = boundary(dense, rows, oracle[-1], attempts[w], neighbors[w], detail, x, y, stop)
                for i in range(1024, count):
                    journal.append(dict(window=w, at=i+1, row=list(rows[i]), probes=list(probes[i]),
                                        mask=masks[i], edges=edges[w].get(i+1, [])))
                tail_edges = [edge for at, calls in edges[w].items() if 1024 < at <= count for edge in calls]
                output.append(dict(window=w, certified=count, extra_rows=count-1024,
                                   extra_offers=sum(r[2] for r in rows[1024:]),
                                   extra_probes=sum(map(len, probes[1024:])), terminal=sum(e[2] for e in tail_edges),
                                   near=sum(1-e[2] for e in tail_edges), boundary=access))
        return dict(windows=output, diagnostic_clocks=clocks), journal


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path)
    parser.add_argument('--journal', type=argparse.FileType('w'))
    args = parser.parse_args()
    if args.capture.is_dir():
        summary, journal = audit(lambda n: (args.capture/n).read_bytes())
    else:
        with ZipFile(args.capture) as capture:
            summary, journal = audit(capture.read)
    if args.journal:
        for row in journal:
            print(json.dumps(row, separators=(',', ':')), file=args.journal)
    print(json.dumps(summary, indent=2))
