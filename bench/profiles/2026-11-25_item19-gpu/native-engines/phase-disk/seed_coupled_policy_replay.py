# SPDX-License-Identifier: AGPL-3.0-or-later
"""Rebuild the diagnostic and replay archived dense inputs with a conservative tile clip."""
from collections import defaultdict
import csv
from hashlib import sha256
import json
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
from zipfile import ZipFile

from cold_seed_evidence import probe_rows
from corner_batch_bound import as_csv
from direct_refill_evidence import ROOT, ledger, words
from layer_bound_evidence import binary
from patch_frontier_evidence import decode_rows
from seed_edge_evidence import check_snapshot, verify_edges
from seed_queue_codec import seed_queue, truncate, original_section, U32
from seed_tile_use import predicted_tiles


def prepare(folder, build=False):
    base = ROOT/'seed_request_packing.zip'
    pins = json.loads((ROOT/'seed_coupled_policy_pins.json').read_text())
    for path, expected in pins['files'].items():
        if sha256((ROOT/path).read_bytes()).hexdigest() != expected:
            raise ValueError(f'input pin mismatch for {path}')
    with ZipFile(base) as z:
        for n in z.namelist():
            if n.startswith('source/'):
                z.extract(n, folder)
    source = folder/'source'
    subprocess.run(['patch', '-s', '-p1', '-i', ROOT/'seed_coupled_policy_portable.patch'],
                   cwd=source, check=True)
    for path, expected in pins['patched'].items():
        if sha256((source/path).read_bytes()).hexdigest() != expected:
            raise ValueError(f'patched source differs for {path}')
    if build:
        subprocess.run(['cmake', '-S', source, '-B', folder/'build', '-DKR_BUILD_TESTS=OFF',
                        '-DCMAKE_BUILD_TYPE=Release'], check=True)
        subprocess.run(['cmake', '--build', folder/'build', '--target', 'hyperroute', '-j4'], check=True)
    exe = folder/'coupled-kernel'
    subprocess.run(['c++', '-std=c++20', '-ffp-contract=off', '-O2', '-I', source/'src',
                    ROOT/'seed_coupled_policy_kernel.cpp', '-o', exe], check=True)
    return exe


def clip(blob, selected, cap):
    raw = words(blob)
    keys, old_floor = seed_queue(blob)
    kept, floor = truncate(keys, old_floor, cap)
    n, nl, halos = raw[15]//8, raw[5], raw[12]
    end_keys = 30+2*len(keys)
    directory = end_keys+72+8*nl+3*raw[25]+(2*raw[20]+1)**2
    old_tiles = raw[directory:directory+n]
    sites = directory+n
    nodes = sites+n*64*6
    ids = nodes+nl*n*64*9
    copies = nl if raw[17] and not raw[16] else 1
    occ = ids+halos
    stride = 1+64*copies
    available = [i for i,t in enumerate(old_tiles) if t in selected]
    # Retain the exact old halo. A removed core tile may still supply occupancy only.
    halo_data = {t:raw[occ+i*stride:occ+(i+1)*stride] for i,t in enumerate(raw[ids:occ])}
    for i,t in enumerate(old_tiles):
        if t in selected:
            continue
        site = sites+i*64*6
        block = raw[site+4]
        if copies == 1:
            values = raw[site+3:site+64*6:6]
        else:
            values = tuple(raw[nodes+((l*n+i)*64+j)*9+5] for l in range(nl) for j in range(64))
        halo_data[t] = (block, *values)
    head = list(raw[:26])
    head[12], head[15] = len(halo_data), 8*len(available)
    out = head + list(words(original_section(kept, floor))) + list(raw[end_keys:directory])
    out.extend(old_tiles[i] for i in available)
    for i in available:
        out.extend(raw[sites+i*64*6:sites+(i+1)*64*6])
    for l in range(nl):
        for i in available:
            offset = nodes+(l*n+i)*64*9
            out.extend(raw[offset:offset+64*9])
    out.extend(sorted(halo_data))
    for t in sorted(halo_data):
        out.extend(halo_data[t])
    return binary(out), len(available)


def run_kernel(exe, folder, blob, bounds):
    dense, bound, snapshot = (folder/n for n in ('dense', 'bound', 'snapshot'))
    dense.write_bytes(blob)
    bound.write_bytes(binary(bounds))
    lines = subprocess.check_output([exe, 'run', dense, bound, snapshot], text=True).splitlines()
    count, stop = map(int, lines[0].split())
    rows, probes, masks = [], [], []
    for line in lines[1:]:
        v = tuple(map(int, line.split()))
        end = 7+6*v[2]
        if len(v) != end+2+v[end]:
            raise ValueError('replay row length')
        rows.append(v[:end])
        probes.append(v[end+1:-1])
        masks.append(v[-1])
    if count != len(rows):
        raise ValueError('replay output count')
    check_snapshot(blob, rows, snapshot.read_bytes())
    return stop, rows, probes, masks


def study(exe, folder):
    manifest = list(csv.DictReader((ROOT/'seed_coupled_policy_windows.csv').read_text().splitlines()))
    result = []
    with ZipFile(ROOT/'m5-seed-edge-demand.zip') as z:
        log = z.read('full/checks/video.log').decode()
        bounds = {w:offset for w, part, offset, *_ in ledger(log, 'hr_fused_bounds')}
        edges = defaultdict(lambda: defaultdict(list))
        for w, at, *edge in ledger(z.read('scalar/checks/video.log').decode(), 'hr_scalar_edge'):
            edges[w][at].append(edge)
        for case in manifest:
            w, phase = int(case['window']), case['phase']
            stem = f'{w}-0'
            blob = z.read(f'full/tiles-{stem}.bin')
            bound = list(words(z.read(f'full/wire-{stem}.bin'))[bounds[w]:])
            # All captured cold commands start before backward activation.
            if len(bound) != 16 or bound[10] or bound[15]:
                raise ValueError('unexpected active or retained bound')
            cap = int(case['cap'])
            keys, floor = seed_queue(blob)
            kept, external = truncate(keys, floor, cap)
            chosen = predicted_tiles(*bound[:2], [(k&U32, k>>32) for k in kept],
                                     int(case['tiles']), int(case['reach']))
            if case['policy'] == 'selected':
                (folder/'original').write_bytes(blob)
                (folder/'bounds').write_bytes(binary(bound))
                phase_arg = 'negotiate 1' if phase == 'negotiation' else phase
                native = subprocess.check_output([exe, phase_arg, folder/'original', folder/'bounds',
                                                  folder/'snapshot'], text=True)
                native_keys, native_floor, native_tiles = native.splitlines()
                if (tuple(map(int, native_keys.split())) != kept
                        or list(map(int, native_floor.split())) != [int(external is not None), external or 0]
                        or list(map(int, native_tiles.split())) != sorted(chosen)):
                    raise ValueError('portable directory differs from training policy')
            packed, count = clip(blob, chosen, cap)
            bound[8] = count
            stop, rows, probes, masks = run_kernel(exe, folder, packed, bound)
            if case['policy'] == 'control':
                device = words(z.read(f'full/tiles-{stem}.device'))
                if (packed != blob or device[:2] != (len(rows), stop) or decode_rows(device[2:]) != rows
                        or probes != probe_rows(z.read(f'full/probes-{stem}.bin'))
                        or tuple(masks) != words(z.read(f'full/requests-{w}.bin'))):
                    raise ValueError('control did not reproduce original proposal')
            accepted = len(rows)
            checked = []
            for i, mask in enumerate(masks):
                for edge in edges[w][i+1]:
                    if mask & (1 << edge[1]):
                        checked.append([i+1, *edge])
                        if not edge[-1]:
                            accepted = i
                            break
                if accepted == i:
                    break
            verify_edges(rows, masks, accepted, edges[w], checked)
            oracle = decode_rows(words(z.read(f'scalar/patch-{stem}.oracle')))
            trace = probe_rows(z.read(f'scalar/patch-{stem}.probes'))
            if rows[:accepted] != oracle[:accepted] or probes[:accepted] != trace[:accepted]:
                raise ValueError('retirement differs from scalar')
            if accepted > int(case['ceiling']):
                raise ValueError('replay exceeds known read/queue upper bound')
            result.append(dict(window=w, phase=phase, split=case['split'], policy=case['policy'],
                               requested=len(chosen), available=count, proposed=len(rows), retired=accepted,
                               stop=stop, ceiling=case['ceiling']))
    return result


if __name__ == '__main__':
    import argparse
    parser = argparse.ArgumentParser()
    parser.add_argument('--build-router', action='store_true')
    options = parser.parse_args()
    with TemporaryDirectory() as tmp:
        folder = Path(tmp)
        result = study(prepare(folder, options.build_router), folder)
        (ROOT/'seed_coupled_policy_replay.csv').write_text(as_csv(result))
