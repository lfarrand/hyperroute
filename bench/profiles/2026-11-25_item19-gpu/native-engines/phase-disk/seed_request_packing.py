# SPDX-License-Identifier: AGPL-3.0-or-later
"""Decode the captured adapter return and reconcile it with both first-seed oracles."""
from collections import defaultdict
import json
from pathlib import Path
from tempfile import TemporaryDirectory

from clock_modes import window_modes
from cold_seed_evidence import probe_rows
from direct_refill_evidence import ROOT, ledger, words
from handoff_budget import source_windows
from mode_coverage import checked_windows
from patch_frontier_evidence import decode_rows
from seed_edge_evidence import by_window, check_snapshot, verify_edges
from test_backward_global import logical_report, session_hash


def require(condition, message):
    if not condition:
        raise ValueError(message)


def decode(raw):
    require(len(raw) >= 8 and len(raw) % 4 == 0, 'invalid return alignment')
    data = words(raw)
    count, stop = data[:2]
    require(count <= 480 and stop <= 6, 'invalid proposal header')
    mask_offset = 8 + 340*count
    require(len(raw) == mask_offset + 4*((count+3)//4), 'wrong packet length')
    require(not any(raw[mask_offset+count:]), 'nonzero mask padding')
    rows, probes = [], []
    for i in range(count):
        r = 2 + 73*i
        p = 2 + 73*count + 12*i
        offers, checks = data[r+2], data[p]
        require(offers <= 11 and checks <= 11, 'invalid row or probe count')
        rows.append(data[r:r+7+6*offers])
        probes.append(data[p+1:p+1+checks])
    return stop, rows, probes, raw[mask_offset:mask_offset+count]


def compare(read, prior):
    log = read('checks/video.log').decode()
    previous = prior('full/checks/video.log').decode()
    scalar = defaultdict(lambda: defaultdict(list))
    for w, at, *answer in ledger(prior('scalar/checks/video.log').decode(), 'hr_scalar_edge'):
        scalar[w][at].append(answer)
    for tag in ('hr_cold_seed', 'hr_patch_batch', 'hr_patch_commit', 'hr_checked_edge', 'hr_neighbor_entry'):
        require(ledger(log, tag) == ledger(previous, tag), tag)
    expected_proposals = ledger(previous, 'hr_seed_proposal')
    proposals = ledger(log, 'hr_seed_proposal')
    require([p[:-1] for p in proposals] == [p[:-1] for p in expected_proposals], 'proposal cut')
    edges = by_window(log, 'hr_checked_edge')
    spans = [list(map(int, line.split()[1:8])) for line in log.splitlines() if line.startswith('hr_radeon_span ')]
    old_spans = [list(map(int, line.split()[1:8])) for line in previous.splitlines()
                 if line.startswith('hr_radeon_span ')]
    result = []
    for case, prop, old_prop, span, old_span in zip(
            json.loads(prior('sample.json')), proposals, expected_proposals, spans, old_spans, strict=True):
        w, count, accepted, stop, elapsed = prop
        require(case['window'] == w, 'window')
        stem = f'{w}-0'
        for name in (f'wire-{stem}.bin', f'tiles-{stem}.bin', f'audit-{stem}.bin',
                     f'tiles-{stem}.device', f'probes-{stem}.bin'):
            require(read(name) == prior('full/'+name), f'{w}: {name}')
        audit = read(f'audit-{stem}.bin')
        raw = read(f'return-{stem}.bin')
        code, rows, probes, masks = decode(raw)
        old_masks = words(prior(f'full/requests-{w}.bin'))
        require(code == stop and tuple(masks) == old_masks and len(rows) == count, 'returned masks or header')
        fixed = words(prior(f'full/tiles-{stem}.device'))
        require(fixed[:2] == (count, stop) and rows == decode_rows(fixed[2:]), 'proposed rows')
        require(probes == probe_rows(prior(f'full/probes-{stem}.bin')), 'proposed probes')
        require(rows[:accepted] == decode_rows(words(prior(f'scalar/patch-{stem}.oracle')))[:accepted], 'scalar rows')
        require(probes[:accepted] == probe_rows(prior(f'scalar/patch-{stem}.probes'))[:accepted], 'scalar probes')
        check_snapshot(read(f'tiles-{stem}.bin'), rows, audit)
        checks = edges.pop(w, [])
        terminal, total = verify_edges(rows, masks, accepted, scalar[w], checks)
        input_bytes = len(read(f'wire-{stem}.bin'))
        require(span == [w, 0, 1, input_bytes, len(raw), len(audit), len(audit)], 'adapter sizes')
        require(old_span == [w, 0, 1, input_bytes, 8+340*count, len(audit), len(audit)], 'original span')
        replay = sum(mask.bit_count() for mask in masks[:accepted])
        result.append(dict(phase=case['phase'], window=w, proposed=count, retired=accepted, stop=stop,
                           old_logged_bytes=old_span[4], old_mask_bytes=4*count, packed_masks=len(masks), pad=(-count)%4,
                           old_occupied_bytes=8+344*count, old_buffer_bytes=4*(2+1024*86),
                           old_useful_bytes=8+4*sum(len(r)+len(p)+2 for r,p in zip(rows,probes,strict=True)), header_bytes=8, fixed_row_probe_bytes=340*count,
                           return_bytes=len(raw), input_bytes=input_bytes, audit_return_bytes=len(audit),
                           all_return_bytes=len(raw)+len(audit), proposed_edge_bits=sum(m.bit_count() for m in masks),
                           preflight_checks=total, preflight_terminal=terminal, preflight_near=total-terminal,
                           retirement_checks=replay, retirement_terminal=sum(e[-2] for e in checks if e[0]<=accepted),
                           cut_row_checks=total-replay, denied_edges=sum(1-e[-1] for e in checks),
                           original_validation_ns=old_prop[-1], validation_ns=elapsed))
    require(len(result) == 24 and not edges, 'unexpected extra window')
    return result


def verify_route(read, prior):
    proc = json.loads(read('process.json'))
    report = json.loads(read('checks/video.json'))
    log = read('checks/video.log').decode().splitlines()
    require(proc['returncode'] == 2 and report['workers'] == 1 and report['large_pages']['status']=='unsupported', 'route settings')
    require(not any(s.startswith('HyperRoute GPU ') for s in log), 'unexpected GPU')
    reference = logical_report(json.loads(read('original/video-1-cpu.json')))
    for arm in ('scalar', 'full'):
        require(logical_report(json.loads(prior(f'{arm}/checks/video.json'))) == reference, f'{arm} report')
    require(logical_report(report) == reference, 'logical report')
    ordered = ('hr_window_mode\t', 'hr_live_indexed ')
    oracle = prior('scalar/checks/video.log').decode().splitlines()
    require([s for s in log if s.startswith(ordered)] == [s for s in oracle if s.startswith(ordered)],
            'scalar ordered window records')
    modes = list(checked_windows(log, source_windows()[0]))
    require(len(modes) == 22410 and modes == window_modes(), 'ordered work')
    imported = json.loads(read('import.json'))
    require(imported == json.loads(prior('scalar/import.json')), 'fresh import')
    with TemporaryDirectory() as tmp:
        path = Path(tmp)/'video.ses'
        for data in (read('checks/video.ses'), read('original/video-1-cpu.ses'),
                     prior('scalar/checks/video.ses'), prior('full/checks/video.ses')):
            path.write_bytes(data)
            require(session_hash(path) == imported['session'], 'scalar copper')
    neg = sum(p['seconds'] for p in report['phases'] if p['phase'].startswith('negotiate '))
    chance, = [p['seconds'] for p in report['phases'] if p['phase'] == 'second chance']
    return dict(negotiation_s=neg, second_chance_s=chance, phase_sum_s=neg+chance, whole_s=proc['wall_ns']/1e9)
