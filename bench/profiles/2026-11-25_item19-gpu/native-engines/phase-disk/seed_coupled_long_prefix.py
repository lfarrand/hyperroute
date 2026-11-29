# SPDX-License-Identifier: AGPL-3.0-or-later
"""Run the full-directory first-seed kernel from the pinned dense images."""
import argparse
from collections import defaultdict
from hashlib import sha256
import json
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
from zipfile import ZipFile

from cold_seed_evidence import probe_rows
from corner_batch_bound import as_csv
from direct_refill_evidence import ROOT, ledger, words
from patch_frontier_evidence import decode_rows
from seed_edge_evidence import check_snapshot, verify_edges
from seed_host_handback import scalar_queue
from seed_request_packing import require
from seed_rollback import key, pack

CONTROL = 480
LONG = 4096
PINS = {
    'seed_coupled_route.zip': '780d8e12562ff4365e35b383016889e380db121cd195060ee79e9c0ab486e7b3',
    'm5-seed-edge-demand.zip': '5db0f00997f05e34e5ef43a5dd56cf55e30aee5043bc9af241e01c2504557602',
}
STOPS = ('pop-cap', 'outside', 'external-key', 'geometry', 'missing-parent', 'goal', 'empty-queue')


def build(route, folder):
    kernel = route.read('source/src/prefix_search.hip.hpp').decode()
    # Both input pointers and all arithmetic inside the search stay as captured.
    # Distinguish sites sharing one stop code without changing return values.
    edits = {
        'completed<480': 'completed<cap',
        '1024*73': 'cap*73',
        '1024*(73+12)': 'cap*(73+12)',
        'uint i=size++;': 'if (size >= heap_slots) throw std::overflow_error("heap"); uint i=size++;',
        '++probes[0];': 'if (probes[0] >= 11) throw std::overflow_error("probes"); ++probes[0];',
        'uint* output=row+7': 'if (row[2] >= 11) throw std::overflow_error("offers"); uint* output=row+7',
        'if (p->limited && k>=((PrefixKey(p->floor_hi)<<32)|p->floor_lo)) { reason=external_key;':
            'if (p->limited && k>=((PrefixKey(p->floor_hi)<<32)|p->floor_lo)) { '
            'record_stop("external-floor",s.dx(int(uint(k))),s.dy(int(uint(k)))); reason=external_key;',
        'if (nk<0) return outside;':
            'if (nk<0) { record_stop("neighbor-tile",xx,yy); return outside; }',
        'if (index<0) { reason=outside;': 'if (index<0) { record_stop("pop-tile",x,y); reason=outside;',
        'if (node.seen!=p->gen) { reason=outside;':
            'if (node.seen!=p->gen) { record_stop("stale-generation",x,y); reason=outside;',
        'if (!halo) return false;\n                        occupied':
            'if (!halo) { record_stop("via-block-tile",8*bx,8*by); return false; }\n                        occupied',
        'if (!halo) return false;\n                            uint offset':
            'if (!halo) { record_stop("via-cell-tile",xx,yy); return false; }\n                            uint offset',
        'if (t<0) return missing_parent;':
            'if (t<0) { record_stop("parent-tile",px,py); return missing_parent; }',
        'if (prev.seen!=p->gen) return missing_parent;':
            'if (prev.seen!=p->gen) { record_stop("parent-generation",px,py); return missing_parent; }',
    }
    for before, after in edits.items():
        require(kernel.count(before) == 1, 'unexpected kernel source ' + before)
        kernel = kernel.replace(before, after)
    (folder/'prefix_search.hip.hpp').write_text(kernel)
    # The single-thread HIP builtins and kernel include precede the unused host adapter.
    preamble, adapter, _ = route.read('source/src/portable_run.hpp').partition(b'static int portable_run(')
    require(adapter and b'#include "prefix_search.hip.hpp"' in preamble, 'portable entry point')
    (folder/'portable_run.hpp').write_bytes(preamble)
    exe = folder/'fixture'
    subprocess.run(['c++', '-std=c++20', '-O2', '-ffp-contract=off', '-I', folder,
                    ROOT/'seed_coupled_long_prefix.cpp', '-o', exe], check=True)
    return exe


def unpack(packet, cap):
    data = words(packet)
    n, stop = data[:2]
    require(n <= cap and stop < len(STOPS) and len(data) == 2+85*n+(n+3)//4, 'return layout')
    rows, probes = [], []
    for i in range(n):
        r, p = 2+73*i, 2+73*n+12*i
        require(data[r+2] <= 11 and data[p] <= 11, 'return count')
        rows.append(data[r:r+7+6*data[r+2]])
        probes.append(data[p+1:p+1+data[p]])
    masks = packet[(2+85*n)*4:]
    require(not any(masks[n:]), 'mask padding')
    return rows, probes, masks[:n], stop


def certify(rows, probes, masks, oracle, trace, edges):
    require(len(oracle) == len(trace), 'oracle coverage')
    covered = min(len(rows), len(oracle))
    checked = []
    for i in range(covered):
        for edge in edges.get(i+1, []):
            checked.append([i+1, *edge])
            if not edge[-1]:
                require(key(rows[i]) == key(oracle[i]), 'denial key')
                verify_edges(rows[:i+1], masks[:i+1], i, edges, checked)
                return i, checked[-1]
        require(rows[i] == oracle[i] and probes[i] == trace[i], f'scalar mismatch on row {i+1}')
    verify_edges(rows[:covered], masks[:covered], covered, edges, checked)
    return covered, None


def run(folder, exe, cap, keep):
    paths = [folder/name for name in ('dense', 'bounds', 'packet', 'proposed', 'retained')]
    detail, x, y = subprocess.check_output([exe, str(cap), str(keep), *paths], text=True).split()
    return (folder/'packet').read_bytes(), detail, int(x), int(y)


def study(folder, journal=None):
    for name, digest in PINS.items():
        require(sha256((ROOT/name).read_bytes()).hexdigest() == digest, name)
    results = []
    with ZipFile(ROOT/'seed_coupled_route.zip') as route, ZipFile(ROOT/'m5-seed-edge-demand.zip') as old:
        exe = build(route, folder)
        log = route.read('checks/video.log').decode()
        samples = json.loads(old.read('sample.json'))
        sections = {w:offset for w, part, offset, *_ in ledger(log, 'hr_fused_bounds') if part == 0}
        modes = [line for line in log.splitlines() if line.startswith('hr_window_mode\t')]
        edges = defaultdict(lambda: defaultdict(list))
        for w, at, *edge in ledger(old.read('scalar/checks/video.log').decode(), 'hr_scalar_edge'):
            edges[w][at].append(edge)
        proposals = ledger(log, 'hr_seed_proposal')
        require(len(samples) == len(sections) == len(proposals) == 24, 'sample size')
        for case, (w, proposed, retired, original_stop, _) in zip(samples, proposals, strict=True):
            require(w == case['window'], 'sample order')
            stem = f'{w}-0'
            dense = route.read(f'tiles-{stem}.bin')
            (folder/'dense').write_bytes(dense)
            bound = route.read(f'wire-{stem}.bin')[sections[w]*4:]
            require(len(bound) == 64 and words(bound)[8] == 81, 'bounds section')
            (folder/'bounds').write_bytes(bound)
            oracle = decode_rows(words(old.read(f'scalar/patch-{stem}.oracle')))
            trace = probe_rows(old.read(f'scalar/patch-{stem}.probes'))
            require(len(oracle) == min(case['count'], 1024), 'scalar length')
            packet, detail, x, y = run(folder, exe, CONTROL, retired)
            require(packet == route.read(f'return-{stem}.bin') and
                    (folder/'proposed').read_bytes() == route.read(f'audit-{stem}.bin'), 'control bytes')
            rows, probes, masks, stop = unpack(packet, CONTROL)
            control_keep, denial = certify(rows, probes, masks, oracle, trace, edges[w])
            require((len(rows), control_keep, stop) == (proposed, retired, original_stop), 'control cuts')
            control_offers = sum(r[2] for r in rows[:retired])
            # Compare the speculative control as well, even past a known denial.
            keep, cap = control_keep, CONTROL
            if proposed == CONTROL and stop == 0:
                cap = LONG
                snapshot_limit = retired if denial else len(oracle)
                packet, detail, x, y = run(folder, exe, cap, snapshot_limit)
                more, lookups, requests, stop = unpack(packet, cap)
                require((more[:CONTROL], lookups[:CONTROL], requests[:CONTROL]) == (rows, probes, masks),
                        'changed capped proposal')
                rows, probes, masks = more, lookups, requests
                keep, denial = certify(rows, probes, masks, oracle, trace, edges[w])
                check_snapshot(dense, rows, (folder/'proposed').read_bytes())
                if keep != min(snapshot_limit, len(rows)):
                    # A new denial in the extension needs a shorter snapshot.
                    repeated, *_ = run(folder, exe, cap, keep)
                    require(repeated == packet, 'rollback replay changed proposal')
            check_snapshot(dense, oracle[:keep], (folder/'retained').read_bytes())
            # The stage counts after pop 8192 are separately recorded. Check the
            # sample actually used the octile-only stage up through our cap or exit.
            phase, fields = modes[w].split('\t')[1:]
            values = list(map(int, fields.split()))
            early = [a-b for a, b in zip(values[9:13], values[13:], strict=True)]
            require(early == [min(8192, case['count']), 0, 0, 0] and cap < 8192 and
                    ('negotiation' if phase.startswith('negotiate ') else phase) == case['phase'],
                    'stage boundary')
            natural = STOPS[stop] if detail == 'kernel' else detail
            if natural == 'neighbor-tile':
                raw = words(dense)
                start = 30+2*raw[26]+72+8*raw[5]+3*raw[25]+(2*raw[20]+1)**2
                tile = y//8*((raw[3]+7)//8)+x//8
                require(stop == 1 and 0 <= x < raw[3] and 0 <= y < raw[4] and
                        tile not in raw[start:start+raw[15]//8], 'missing neighbor tile')
            elif natural == 'external-floor':
                require(stop == 2 and words(dense)[27] == 1, 'uncaptured queue floor')
            reason = 'denied-edge' if denial else 'oracle-end' if keep < len(rows) else natural
            successor = ''
            if denial:
                heap, expanded = scalar_queue(dense, rows[:keep])
                successor = next(k for k in heap if not expanded(k & 0xffffffff))
                require(successor == key(oracle[keep]), 'rollback continuation')
            extension = sha256()
            for i in range(retired, keep):
                extension.update(pack((*rows[i], len(probes[i]), *probes[i], masks[i])))
                if journal is not None:
                    print(json.dumps(dict(window=w, at=i+1, row=rows[i], probes=probes[i],
                                          mask=masks[i]), separators=(',', ':')), file=journal)
            results.append(dict(phase=case['phase'], window=w, control_proposed=proposed,
                                control_certified=retired, control_offers=control_offers, cap=cap,
                                proposed=len(rows), kernel_stop=natural, read_x=x, read_y=y,
                                oracle_rows=len(oracle), certified=keep, first_boundary=reason,
                                denied_row=denial[0] if denial else '', denied_node=denial[1] if denial else '',
                                denied_direction=denial[2] if denial else '', extra_rows=keep-retired,
                                extra_offers=sum(r[2] for r in rows[retired:keep]),
                                extra_probes=sum(map(len, probes[retired:keep])),
                                speculative_tail=len(rows)-keep, tail_offers=sum(r[2] for r in rows[keep:]),
                                rollback_next_key=successor, extra_sha256=extension.hexdigest()))
    return results


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--journal', type=argparse.FileType('w'), help='export every certified extra row as JSONL')
    with TemporaryDirectory() as tmp:
        print(as_csv(study(Path(tmp), parser.parse_args().journal)), end='')
