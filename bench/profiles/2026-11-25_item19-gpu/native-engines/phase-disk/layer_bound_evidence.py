# SPDX-License-Identifier: AGPL-3.0-or-later
"""Verify directly addressable four-layer bounds against the original tile directory."""
import csv
import struct
from zipfile import ZipFile

from block_field_evidence import expand
from direct_refill_evidence import ROOT, ledger, words


def encode(packet):
    """An independent encoder for first-layer prices and a mask of literal exceptions."""
    count, layers, stage = packet[8:11]
    old = packet[15]
    keys = packet[16:16 + count]
    header = list(packet[:16])
    if len(keys) != count or layers != 4 or stage not in (0, 1):
        raise ValueError('unexpected tile directory or stage')
    if not stage:
        if old or len(packet) != 16 + count or any(key & 255 for key in keys):
            raise ValueError('inactive bounds have a slot')
        return header
    slots = [key & 255 for key in keys]
    installed = [slot for slot in slots if slot >= old]
    if installed != list(range(old, old + len(installed))):
        raise ValueError('nonsequential new bound slots')
    body = packet[16 + count:]
    if len(body) != 16 * len(installed):
        raise ValueError('missing or excess square values')
    if old:
        for i in range(0, count, 4):
            header.append(int.from_bytes(bytes(slots[i:i + 4]), 'little'))
    descriptors, literals = [], []
    for i in range(0, len(body), 16):
        tile = body[i:i + 16]
        changes = [j for j in range(4, 16) if tile[j] != tile[j % 4]]
        offset = len(installed) + len(literals)
        descriptors.append((offset << 12) + sum(1 << (j - 4) for j in changes))
        literals.extend(tile[:4])
        literals.extend(tile[j] for j in changes)
    if len(descriptors) + len(literals) >= len(body):
        return header + list(body)
    header[9] |= 1 << 31
    return header + descriptors + literals


def binary(values):
    return struct.pack(f'<{len(values)}I', *values)


def native_cases():
    """Reconstruct the lookup oracle from independently captured native Radeon packets."""
    with ZipFile(ROOT / 'studypc-block-field.zip') as archive:
        for row in csv.DictReader(archive.read('entries.csv').decode().splitlines()):
            w, at = int(row['window']), int(row['pop'])
            stem = f'tiles-{w}-{at}.block-'
            packet = words(archive.read(stem + 'wire'))
            if at == 8193:
                resident = []
                first = encode(packet)
            scalar = expand(packet, resident)
            if binary(scalar) != archive.read(stem + 'device'):
                raise ValueError('original Radeon estimate differs')
            keys = packet[16:16 + packet[8]]
            expected = [v for key in keys for v in resident[key & 255][1]] if packet[10] else [0] * (16 * len(keys))
            yield row, first, encode(packet), expected


def routed(read):
    """Check the actual fused search input and its entire output for both handoffs."""
    with ZipFile(ROOT / 'm5-fused-bound.zip') as previous:
        log = read('checks/video.log').decode()
        left = ledger(log, 'hr_fused_bounds')
        right = ledger(previous.read('checks/video.log').decode(), 'hr_fused_bounds')
        rows = []
        for event, prior, record in zip(left, right, csv.DictReader(previous.read('entries.csv').decode().splitlines()), strict=True):
            w, part, offset, stage, size, old, tiles = event
            if prior[:4] != event[:4] or prior[5:] != event[5:]:
                raise ValueError('different prefix boundary')
            stem = f'{w}-{part}'
            name = f'wire-{stem}.bin'
            original = words(previous.read(name))
            actual = words(read(name))
            packed = encode(original[offset:])
            if actual[:offset] != original[:offset] or tuple(packed) != actual[offset:] or size != len(packed):
                raise ValueError('encoded search packet differs')
            for name in (f'audit-{stem}.bin', f'probes-{stem}.bin', f'tiles-{stem}.device'):
                if read(name) != previous.read(name):
                    raise ValueError('ordered expansion, labels, offers or probes differ')
            rows.append(dict(phase=record['phase'], window=w, part=part, holdout=int(record['holdout']),
                             pops=int(record['pops']), offers=int(record['offers']), probes=int(record['cache_probes']),
                             tiles=tiles, old_slots=old, compressed=int(packed[9] >> 31),
                             old_field_bytes=4*prior[4], field_bytes=4*size, search_bytes=4*offset,
                             old_total_bytes=4*len(original), total_bytes=4*len(actual)))
        for tag in ('hr_patch_commit', 'hr_neighbor_entry'):
            if ledger(log, tag) != ledger(previous.read('checks/video.log').decode(), tag):
                raise ValueError('scalar continuation differs')
    return rows


def metal_replay(read):
    log = read('metal/device.log').decode().splitlines()
    measured = {}
    for line in log:
        device, stem, count = line.split('\t')
        if device != 'Apple M5 Max' or stem in measured:
            raise ValueError('unexpected replay device or repeated packet')
        measured[stem] = int(count)
    rows = []
    for case, first, packet, expected in native_cases():
        stem = case['window'] + '-' + case['pop']
        for ext, values in [('first', first), ('input', packet), ('actual', expected)]:
            if read(f'metal/{stem}.{ext}') != binary(values):
                raise ValueError('packed input or device bound differs')
        if measured.pop(stem) != len(expected):
            raise ValueError('incomplete device lookup')
        rows.append(dict(phase=case['phase'], sample=case['sample'], window=int(case['window']),
                         pop=int(case['pop']), tiles=int(case['tiles']), reused=int(case['reused_tiles']),
                         old_bytes=int(case['upload_bytes']), field_bytes=4*len(packet),
                         compressed=int(packet[9] >> 31), lookup_words=len(expected)))
    if measured:
        raise ValueError('unexpected native replay record')
    return rows
