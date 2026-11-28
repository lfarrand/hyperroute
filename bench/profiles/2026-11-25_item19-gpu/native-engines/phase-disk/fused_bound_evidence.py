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
