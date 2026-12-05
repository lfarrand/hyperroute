# SPDX-License-Identifier: AGPL-3.0-or-later
"""Independently restore the ordered queue and its first excluded key from both device sources."""
import struct

from direct_refill_evidence import ledger, words
from patch_frontier_evidence import decode_rows
from span_refill_evidence import study as span_study


def reconstruct(blob, first, device):
    values = words(blob)
    prior = words(first)
    if (len(values) < 33 or len(prior) < 34 or values[0] != 2 or prior[0] != 1
            or values[5] != prior[5] or values[11] != prior[11] or max(prior[30], values[30]) > 256):
        raise ValueError('incompatible frontier')
    count = values[30] + 1
    literal_count = values[32]
    start = 33 + (count + 1) // 2
    end = start + 2 * literal_count
    old_end = 34 + 2 * prior[30]
    if old_end > len(prior) or end > len(values) or end >= 32 + 2 * count:
        raise ValueError('invalid packet extent')
    raw = words(device)
    pops = decode_rows(raw[2:])
    if raw[0] != len(pops):
        raise ValueError('invalid first result')
    tokens = struct.unpack_from(f'<{count}H', blob, 33 * 4)
    if count % 2 and values[start-1] >> 16:
        raise ValueError('nonzero token padding')
    keys = []
    entry_hits = offer_hits = literals = 0
    for token in tokens:
        if token < 0x4000:
            if token > prior[30]:
                raise ValueError('entry outside retained queue')
            pos = 32 + 2 * token
            keys.extend(prior[pos:pos+2])
            entry_hits += 1
        elif token < 0x8000:
            pop, offer = divmod(token - 0x4000, 11)
            if pop >= len(pops) or offer >= pops[pop][2]:
                raise ValueError('offer outside committed rows')
            pos = 7 + 6 * offer
            keys.extend(pops[pop][pos:pos+2])
            offer_hits += 1
        else:
            if token != 0x8000 + literals or literals >= literal_count:
                raise ValueError('unexpected literal index')
            pos = start + 2 * literals
            keys.extend(values[pos:pos+2])
            literals += 1
    if literals != literal_count:
        raise ValueError('unreferenced literal keys')
    restored = blob[:128] + struct.pack(f'<{len(keys)}I', *keys) + blob[4*end:]
    return restored, (entry_hits, offer_hits, literals)


def study(read):
    events = iter(ledger(read('live/checks/video-0-metal.log').decode(), 'hr_frontier_keys'))
    stats = []
    first_window = first_wire = first_result = None

    def recover(window, part, packet, device):
        nonlocal first_window, first_wire, first_result
        win, half, packed, size, original, retained, audited, encode_ns = next(events)
        if (win, half, size) != (window, part, len(packet)) or encode_ns < 0:
            raise ValueError('invalid queue transport measurement')
        restored = packet
        counts = (0, 0, 0)
        if not part:
            first_window, first_wire, first_result = window, packet, device
        if packed:
            if not part or first_window != window:
                raise ValueError('missing paired first command')
            restored, counts = reconstruct(packet, first_wire, first_result)
        if part:
            # Price the decision independently, including an uncompressed fallback.
            def ordered_keys(wire):
                data = words(wire)
                return list(zip(data[32:34+2*data[30]:2], data[33:34+2*data[30]:2], strict=True))
            entry = set(ordered_keys(first_wire))
            offers = {tuple(row[i:i+2]) for row in decode_rows(words(first_result)[2:])
                      for i in range(7,len(row),6)}
            target = ordered_keys(restored)
            inherited = sum(k in entry for k in target)
            generated = sum(k not in entry and k in offers for k in target)
            missing = len(target) - inherited - generated
            packed_bytes = 4 + 4*((len(target)+1)//2) + 8*missing
            if (bool(packed) != (packed_bytes < 8*len(target)) or
                    (packed and counts != (inherited, generated, missing))):
                raise ValueError('queue reference selection or literal fallback differs')
        if (len(restored) != original or audited != (original if packed else 0)
                or retained != 4 * (2 + 1024 * 85)):
            raise ValueError('inconsistent reconstruction accounting')
        stats.append(dict(queue_packed=packed, entry_refs=counts[0], offer_refs=counts[1],
                          literal_keys=counts[2], ordinary_input_bytes=original, saved_bytes=original-size,
                          retained_result_bytes=retained, expanded_packet_audit_bytes=audited,
                          queue_encode_ns=encode_ns))
        return restored

    rows = span_study(read, restore_wire=recover)
    if next(events, None) is not None:
        raise ValueError('extra frontier event')
    return [dict(row, **metrics) for row, metrics in zip(rows, stats, strict=True)]
