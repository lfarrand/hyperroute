# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reconstruct each live Radeon heuristic and charge its actual packet against the shared dictionary."""
import csv
import hashlib
import json
import struct
from zipfile import ZipFile

from direct_refill_evidence import ledger
from forward_residuals_evidence import PREVIOUS, ROOT, fields, unpack, words


def float_word(value):
    return struct.unpack('<I', struct.pack('<f', value))[0]


def expand(packet):
    nx, ny, x0, y0, x1, y1, lo, hi, nt, nl, stage = packet[:11]
    if not (0 <= x0 <= x1 < nx and 0 <= y0 <= y1 < ny and nt and nl and stage <= 3):
        raise ValueError('invalid goal-box dimensions or stage')
    weight, = struct.unpack('<d', struct.pack('<II', lo, hi))
    tiles = packet[11:11+nt]
    bx = (nx+7)//8
    if len(tiles) != nt or sorted(set(tiles)) != list(tiles) or max(tiles) >= bx*((ny+7)//8):
        raise ValueError('invalid tile directory')
    cursor = 11 + nt + (nt*nl if stage else 0)
    counts = [0]*4
    changed = 0
    result = []
    for plane in range(nt*nl):
        tile = tiles[plane % nt]
        base = []
        for lane in range(64):
            x = min(nx-1, tile%bx*8 + lane%8)
            y = min(ny-1, tile//bx*8 + lane//8)
            dx, dy = max(0, x0-x, x-x1), max(0, y0-y, y-y1)
            mn, mx = sorted((dx, dy))
            base.append(float_word((mx-mn+mn*1.41421356237309504880)*weight))
        desc = packet[11+nt+plane] if stage else 0
        mode, offset = desc >> 30, desc & 0x3fffffff
        counts[mode] += 1
        if (mode and offset != cursor) or (not mode and offset):
            raise ValueError('invalid correction offset')
        values = base.copy()
        if mode == 1:
            values = [packet[cursor]]*64
            cursor += 1
        elif mode == 2:
            mask = packet[cursor] | (packet[cursor+1] << 32)
            cursor += 2
            for lane in range(64):
                if mask & (1 << lane):
                    values[lane] = packet[cursor]
                    cursor += 1
        elif mode == 3:
            values = packet[cursor:cursor+64]
            cursor += 64
        changed += sum(a != b for a,b in zip(base, values, strict=True))
        result.extend(values)
    if cursor != len(packet):
        raise ValueError('unused or missing correction words')
    return tuple(result), counts, changed


def study(read):
    log = read('checks/video-0-hip.log').decode()
    if log.splitlines().count('hr_goal_device AMD Radeon RX 9070 XT gfx1201') != 1:
        raise ValueError('unexpected device')
    pins = json.loads(read('download-pins.json'))
    rows = {}
    definitions = {}
    epoch = used = total_payload = 0
    with (ZipFile(ROOT/'m4-rank-refills.zip') as base, ZipFile(ROOT/'m4-field-arena.zip') as arena,
          ZipFile(ROOT/'studypc-border-decode.zip') as original):
        controls = csv.DictReader(original.read('entries.csv').decode().splitlines())
        for prior, gather, event in zip(controls, ledger(log,'hr_goal_box_pack'), ledger(log,'hr_goal_box'), strict=True):
            window, size, out_size, host, reserve, copy, enqueue, sync, audit = event
            if (window != gather[0] or window != int(prior['window']) or
                    min(gather[1:] + list(event[3:])) < 0):
                raise ValueError('window or clocks differ')
            stem = f'tiles-{window}'
            captures = {}
            for suffix in ('.goal-wire','.goal-device'):
                name = stem+suffix
                data = read(name)
                if hashlib.sha256(data).hexdigest() != pins[name]:
                    raise ValueError('capture hash differs')
                captures[suffix] = data
            packet = words(captures['.goal-wire'])
            output, modes, changed = expand(packet)
            if (size != len(packet)*4 or out_size != 4*len(output) or
                    output != words(captures['.goal-device'])):
                raise ValueError('Radeon output differs from independent reconstruction')
            raw = words(base.read('live/'+stem+'-0.bin') if prior['same_core']=='True'
                        else original.read(stem+'-0.bin'))
            wire = words(arena.read(stem+'-0.wire') if prior['same_wire']=='True'
                         else original.read(stem+'-0.wire'))
            if packet[:2] != raw[3:5] or packet[9] != raw[5] or bool(packet[10]) != bool(raw[22]):
                raise ValueError('reference grid, layers or heuristic stage differ')
            vectors = [(at, stride, key) for at,(stride,_,key,_) in fields(raw) if key is not None]
            heuristic = {(k[2],k[1]):raw[at:at+64*stride:stride] for at,stride,k in vectors
                         if k[0]=='node' and k[-1]==8}
            tiles = packet[11:11+packet[8]]
            if (set(tiles) != {tile for _,tile in heuristic} or
                    output != tuple(v for l in range(raw[5]) for tile in tiles for v in heuristic[l,tile])):
                raise ValueError('live output differs from original scalar heuristic')
            if wire[0] != 1:
                raise ValueError('expected a dictionary entry')
            tail = wire[3]
            payload = len(wire)-tail
            if used + payload > 262144:
                epoch += 1
                used = 0
            for (_,_,key), ref in zip(vectors,wire[tail-len(vectors):tail],strict=True):
                offset = ref & (PREVIOUS-1)
                token = (epoch, offset if ref & PREVIOUS else used+offset)
                if token not in definitions:
                    if ref & PREVIOUS:
                        raise ValueError('undefined vector in prior dictionary')
                    _, count = unpack(wire,tail+offset,ref>>27)
                    definitions[token] = [window,4*count,True]
                definitions[token][2] &= key[0]=='node' and key[-1]==8
            total_payload += payload
            used += payload
            row = dict(phase=prior['phase'],window=window,stage=packet[10],tiles=packet[8],values=len(output),
                       changed_values=changed,formula_planes=modes[0],constant_planes=modes[1],masked_planes=modes[2],
                       literal_planes=modes[3],actual_wire_bytes=size,core_bytes=4*len(wire),
                       removable_indices=4*len(heuristic),exclusive_definitions=0,select_ns=gather[1],
                       pack_ns=gather[2],host_setup_ns=host,reserve_ns=reserve,pinned_copy_ns=copy,
                       enqueue_ns=enqueue,sync_ns=sync,audit_download_ns=audit,submit_to_ready_ns=enqueue+sync)
            for i in range(1,4):
                row[f'budget_ns_r{i}'] = float(prior[f'budget_ns_r{i}'])
            rows[window] = row
    if 4*total_payload != sum(size for _,size,_ in definitions.values()):
        raise ValueError("incomplete dictionary byte accounting")
    for w, size, exclusive in definitions.values():
        if exclusive:
            rows[w]['exclusive_definitions'] += size
    for row in rows.values():
        row['net_core_bytes_saved'] = row['removable_indices']+row['exclusive_definitions']-row['actual_wire_bytes']
    return list(rows.values())
