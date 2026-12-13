# SPDX-License-Identifier: AGPL-3.0-or-later
"""Exact cold seed queue transport and strict external-minimum replay, items 4 and 17."""
from bisect import bisect_right
from heapq import heappop, heappush
from pathlib import Path
import struct
from zipfile import ZipFile
from zlib import crc32

from corner_batch_bound import as_csv
from direct_refill_evidence import ROOT, words
from patch_frontier_evidence import decode_rows
from seed_edge_evidence import study as audit_proposals

U32 = (1 << 32) - 1
CAPACITIES = (0, 1, 2, 4, 8, 16, 32, 64, 75, 76, 128, 256)


def validate(keys, floor):
    if len(keys) > 256:
        raise ValueError('too many captured keys')
    previous = 0
    for key in keys:
        if not previous <= key < 1 << 64:
            raise ValueError('unordered or out-of-range key or floor')
        previous = key
    if floor is not None and not previous <= floor < 1 << 64:
        raise ValueError('unordered or out-of-range excluded floor')


def varuint(value):
    data = bytearray()
    while value >= 128:
        data.append((value & 127) | 128)
        value >>= 7
    data.append(value)
    return data


def read_varuint(payload, pos, maximum):
    value = 0
    for shift in range(0, maximum.bit_length(), 7):
        if pos >= len(payload):
            break
        byte = payload[pos]
        pos += 1
        value |= (byte & 127) << shift
        if byte < 128:
            if value > maximum or (shift and not byte):
                break
            return value, pos
    raise ValueError('invalid queue delta')


def pack_queue(keys, floor):
    """Encode up to 256 combined keys plus the optional first excluded key."""
    validate(keys, floor)
    sequence = tuple(keys) + ((floor,) if floor is not None else ())
    data = bytearray(struct.pack('<2sH', b'Q1', len(keys) | ((floor is not None) << 15)))
    if sequence:
        previous = sequence[0]
        data.extend(struct.pack('<Q', previous))
        for key in sequence[1:]:
            node_delta = (key & U32) - (previous & U32)
            data.extend(varuint((key >> 32) - (previous >> 32)))
            data.extend(varuint(2*node_delta if node_delta >= 0 else -2*node_delta-1))
            previous = key
    data.extend(bytes(-len(data) % 4))
    data.extend(struct.pack('<I', crc32(data)))
    return bytes(data)


def unpack_from(data):
    """Read one self-delimiting queue even when the next wire field follows it."""
    if len(data) < 8:
        raise ValueError('incomplete queue header or checksum')
    magic, flags = struct.unpack_from('<2sH', data)
    count = flags & 0x7fff
    limited = flags >> 15
    if magic != b'Q1' or count > 256:
        raise ValueError('invalid queue header')
    pos = 4
    sequence = []
    if count + limited:
        if len(data) < 12:
            raise ValueError('missing initial queue key')
        first, = struct.unpack_from('<Q', data, pos)
        sequence.append(first)
        pos += 8
        node, priority = first & U32, first >> 32
        for _ in range(1, count+limited):
            dp, pos = read_varuint(data, pos, U32)
            dn, pos = read_varuint(data, pos, 2*U32)
            priority += dp
            node += -(dn//2)-1 if dn & 1 else dn//2
            if priority > U32 or not 0 <= node <= U32:
                raise ValueError('queue word overflow')
            sequence.append((priority << 32) | node)
    end = pos + (-pos % 4)
    if len(data) < end+4 or data[pos:end] != bytes(end-pos):
        raise ValueError('invalid queue padding or extent')
    if crc32(data[:end]) != struct.unpack_from('<I', data, end)[0]:
        raise ValueError('invalid queue checksum')
    keys = tuple(sequence[:count])
    floor = sequence[-1] if limited else None
    validate(keys, floor)
    return keys, floor, end+4


def unpack_queue(data):
    keys, floor, end = unpack_from(data)
    if end != len(data):
        raise ValueError('trailing queue bytes')
    return keys, floor


def original_section(keys, floor):
    """Original little-endian Params[26:30] followed by node/priority pairs."""
    validate(keys, floor)
    return struct.pack(f'<IIQ{len(keys)}Q', len(keys), int(floor is not None), floor or 0, *keys)


def seed_queue(packet):
    if len(packet) < 120:
        raise ValueError('incomplete packet header')
    count, limited, floor = struct.unpack_from('<IIQ', packet, 104)
    if count > 256 or limited > 1 or (not limited and floor) or len(packet) < 120+8*count:
        raise ValueError('invalid packet queue extent or floor')
    keys = struct.unpack_from(f'<{count}Q', packet, 120)
    floor = floor if limited else None
    validate(keys, floor)
    nx, ny, layers = struct.unpack_from('<III', packet, 12)
    extent = nx*ny*layers
    if (not extent or any((key & U32) >= extent for key in keys)
            or (floor is not None and (floor & U32) >= extent)):
        raise ValueError('queue node outside the board')
    return keys, floor


def truncate(keys, floor, capacity):
    validate(keys, floor)
    if capacity < 0:
        raise ValueError('negative seed capacity')
    return keys[:capacity], keys[capacity] if capacity < len(keys) else floor


def certified_prefix(keys, floor, rows):
    """Simulate the cold heap through prior accepted rows, stopping before an unknown minimum."""
    validate(keys, floor)
    heap = list(keys)  # Already sorted, hence a min-heap.
    expanded = set()
    for i, row in enumerate(rows):
        expected = (row[1] << 32) | row[0]
        while heap:
            key = heappop(heap)
            if floor is not None and key >= floor:
                return i
            if (key & U32) not in expanded:
                break
        else:
            if floor is not None:
                return i
            raise ValueError('accepted row missing from complete queue')
        if key != expected:
            raise ValueError('accepted pop is not the eligible queue minimum')
        expanded.add(row[0])
        for offset in range(7, len(row), 6):
            node, priority = row[offset:offset+2]
            if row[offset+5] & 0x1000:
                raise ValueError('offered label is expanded')
            expanded.discard(node)
            heappush(heap, (priority << 32) | node)
    return len(rows)


def study():
    rows_out = []
    paired = {}
    with (ZipFile(ROOT/'m5-cold-seed-tiles.zip') as cold,
          ZipFile(ROOT/'m5-seed-edge-demand.zip') as edge):
        for entry in audit_proposals(edge.read):
            arm, w = entry['arm'], entry['window']
            stem = f'{arm}/tiles-{w}-0'
            packet = cold.read(stem+'.bin')
            keys, old_floor = seed_queue(packet)
            if paired.setdefault(w, (keys, old_floor)) != (keys, old_floor):
                raise ValueError('paired seed queues differ')
            original = original_section(keys, old_floor)
            wire = cold.read(f'{arm}/wire-{w}-0.bin')
            if original != wire[120:120+len(original)] or original != packet[104:104+len(original)]:
                raise ValueError('original wire or dense queue differs')
            # Reopen the self-delimiting section in situ. The outer offsets
            # describe the original layout after expansion of this section.
            packed_wire = wire[:120] + pack_queue(keys, old_floor) + wire[120+len(original):]
            recovered, recovered_floor, consumed = unpack_from(memoryview(packed_wire)[120:])
            restored = packed_wire[:120] + original_section(recovered, recovered_floor) + packed_wire[120+consumed:]
            if restored != wire:
                raise ValueError('restored full packet differs')
            used = entry['committed']
            rows = decode_rows(words(edge.read(stem+'.device'))[2:])[:used]
            # A row can see several stale pops first. Each is <= its row key,
            # since no key is inserted between those pops and the expansion.
            pops = [(r[1] << 32) | r[0] for r in rows]
            minimum = bisect_right(keys, max(pops)) if pops else 0
            for capacity in sorted({*CAPACITIES, minimum, max(0, minimum - 1)}):
                kept, floor = truncate(keys, old_floor, capacity)
                encoded = pack_queue(kept, floor)
                decoded = unpack_queue(encoded)
                if decoded != (kept, floor):
                    raise ValueError('queue round-trip differs')
                certified = certified_prefix(*decoded, rows)
                first_blocked = next((i for i, k in enumerate(pops) if floor is not None and k >= floor), used)
                if (certified != first_blocked or (certified == used) != (capacity >= minimum)
                        or (capacity >= len(keys) and certified != used)):
                    raise ValueError('heap replay differs from strict floor bound')
                rows_out.append(dict(phase=entry['phase'], window=w, arm=arm, seed_keys=len(keys),
                                     original_floor=old_floor if old_floor is not None else '',
                                     proposed=entry['proposed'], accepted=used, minimum_capacity=minimum,
                                     capacity=capacity, kept=len(kept), floor=floor if floor is not None else '',
                                     certified=certified, first_blocked_key=pops[certified] if certified < used else '',
                                     original_queue_bytes=len(original), packed_queue_bytes=len(encoded),
                                     original_input_bytes=len(wire),
                                     modeled_input_bytes=len(wire)-len(original)+len(encoded)))
    return rows_out


if __name__ == '__main__':
    Path(__file__).with_suffix('.csv').write_text(as_csv(study()), encoding='utf-8')
