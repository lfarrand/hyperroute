# SPDX-License-Identifier: AGPL-3.0-or-later
"""Verify fused lookup against scalar fields, ordered prefixes and cache probes."""
import csv
from zipfile import ZipFile

from block_field_evidence import expand
from direct_refill_evidence import ROOT, commits, ledger, words
from patch_frontier_evidence import decode_rows


def check_bounds(packet, original, resident):
    values = expand(packet, resident)
    nx, ny, *_, nt, nl, stage, x0, y0, x1, y1, _ = packet[:16]
    prefix = 30 + 2*original[26] + 72 + 8*nl + 3*original[25] + (2*original[20]+1)**2 + nt
    tiles = tuple(key >> 8 for key in packet[16:16+nt])
    if ((nx, ny, nl) != original[3:6] or nt*8 != original[15]
            or (x0, y0, x1, y1) != original[8:12] or stage != original[22]
            or tiles != original[prefix-nt:prefix]):
        raise ValueError('bound directory differs from search input')
    nodes = prefix + 6*64*nt
    end = nodes + nt*nl*64*9
    if values != original[nodes+8:end:9]:
        raise ValueError('reconstructed heuristic differs from scalar')
    return nodes, end


def study(read, log_name):
    log = read(log_name).decode()
    rows = []
    with (ZipFile(ROOT/'studypc-span-refill.zip') as old,
          ZipFile(ROOT/'studypc-span-return.zip') as probes,
          ZipFile(ROOT/'m4-forward-neighbor.zip') as reference):
        controls = list(csv.DictReader(old.read('prefixes.csv').decode().splitlines()))
        original_log = old.read('checks/video-0-hip.log').decode()
        if (commits(log) != commits(original_log)
                or ledger(log, 'hr_neighbor_entry') != ledger(original_log, 'hr_neighbor_entry')):
            raise ValueError('ordered commits or fallback boundary differs')
        resident = []
        windows = ledger(log, 'hr_fused_bounds')
        for prior, call in zip(controls, windows, strict=True):
            w, part, offset, stage, length, slots, nt = call
            if (w, part) != (int(prior['window']), int(prior['part'])):
                raise ValueError('unexpected input order')
            stem = f'{w}-{part}'
            name = f'tiles-{stem}'
            device = read(name+'.device')
            probe_name = f'probes-{stem}.bin'
            if device != reference.read(name+'.device') or read(probe_name) != probes.read(probe_name):
                raise ValueError('ordered expansions, offers or probes differ')
            original = words(reference.read(name+'.bin'))
            wire = words(read(f'wire-{stem}.bin'))
            packet = wire[offset:]
            if (length != len(packet) or (nt,stage,slots) != (packet[8],packet[10],packet[15])
                    or wire[0] != part+1 or wire[1] != len(original)):
                raise ValueError('transport accounting differs')
            if not part:
                resident = []
            nodes, end = check_bounds(packet, original, resident)
            # The diagnostic preserves the original nine-word stride, with zero padding.
            # Compare the complete device snapshot, including replay after the first prefix.
            audit = list(words(old.read(f'audit-{stem}.bin')))
            audit[nodes+8:end:9] = [0]*(nt*4*64)
            if tuple(audit) != words(read(f'audit-{stem}.bin')):
                raise ValueError('committed or restored state differs')
            result = words(device)
            pops = decode_rows(result[2:])
            offers = sum(p[2] for p in pops)
            probe_count = len(read(probe_name))//4 - len(pops)
            rows.append(dict(phase=prior['phase'],window=w,part=part,holdout=int(prior['holdout']),
                             stage=stage,pops=len(pops),offers=offers,cache_probes=probe_count,
                             stop=result[1],scalar_values=nt*4*64,prior_slots=slots,new_slots=len(resident)-slots,
                             old_bytes=int(prior['input_bytes']),field_bytes=length*4,
                             search_bytes=offset*4,total_bytes=len(wire)*4))
    return rows


def transition(read):
    """Compare both complete runs of the forced fine-stage rekey in window 19,950."""
    logs = {mode: read(f'{mode}/checks/video.log').decode() for mode in ('scalar', 'fused')}
    window = 19950
    if ledger(logs['scalar'], 'hr_transition_enter') != [[window, 8226, 0, 0, 0]]:
        raise ValueError('scalar control missed the requested transition')
    entries = ledger(logs['fused'], 'hr_transition_enter')
    if len(entries) != 1:
        raise ValueError('unexpected fine-stage transition count')
    ordinal, at, used, ready, slots = entries[0]
    if (ordinal, at, used) != (window, 8226, 2) or ready <= used or slots != 81:
        raise ValueError('fine-stage transition did not interrupt a resident prefix')
    for log in logs.values():
        if ledger(log, 'hr_transition_fine') != [[window, 0, 0, 0]]:
            raise ValueError('prefix or slots survived the fine-stage rekey')
    work = ledger(logs['fused'], 'hr_patch_commit')
    if [(r[0], r[1], r[2]) for r in work] != [(window, 0, 8225), (window, 0, 8226)]:
        raise ValueError('stale expansion committed after rekey')
    batches = ledger(logs['fused'], 'hr_neighbor_entry')
    if batches != [[window, 0, 8225, ready]] or ledger(logs['scalar'], 'hr_neighbor_entry'):
        raise ValueError('unexpected forward handoff')
    def ordered(log):
        return [s for s in log.splitlines() if s.startswith(('hr_live_indexed ', 'hr_window_mode\t'))]
    records = ordered(logs['scalar'])
    if ordered(logs['fused']) != records:
        raise ValueError('ordered keys or window modes differ')
    modes = records[::2]
    if (len(records) != 2*len(modes) or any(not m.startswith('hr_window_mode\t') for m in modes)
            or any(not r.startswith('hr_live_indexed ') for r in records[1::2])):
        raise ValueError('incomplete ordered window pairs')
    stage = list(map(int, modes[window].split('\t')[2].split()))[9:13]
    if stage[2]+stage[3] <= 0:
        raise ValueError('fine heuristic saw no scalar expansions')
    return dict(window=window, windows=len(modes), prefix=ready, consumed=used, discarded=ready-used,
                invalidated_tiles=slots, fine_pops=stage[2]+stage[3])
