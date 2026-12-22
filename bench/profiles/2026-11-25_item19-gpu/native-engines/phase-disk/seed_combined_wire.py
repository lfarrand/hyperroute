# SPDX-License-Identifier: AGPL-3.0-or-later
"""Round-trip both directions of each archived first-seed handoff (item 27)."""
import csv
from pathlib import Path
import struct
from zipfile import ZipFile

from corner_batch_bound import as_csv
from patch_frontier_evidence import decode_rows, words
import seed_field_reuse as fields
import seed_queue_codec as queue
import seed_return_codec as rows

ROOT = Path(__file__).resolve().parent
SLOTS = 1024
LIMIT = 480
# Four dictionary control words, four wire header words, then the first
# twenty-six search words. Q1 replaces the remaining four and the seed keys.
QUEUE_AT = 4 * (4 + 4 + 26)


def encode_input(original, bank):
    layout = fields.Layout.parse(words(original))
    definitions, bounds = layout.split_payload()
    keys, floor = queue.seed_queue(original[16:])
    compact = queue.pack_queue(keys, floor)
    retained, _ = fields.encode(layout, definitions, bounds, bank)
    old = queue.original_section(keys, floor)
    if retained[QUEUE_AT:QUEUE_AT+len(old)] != old:
        raise ValueError('queue placement')
    packet = retained[:QUEUE_AT] + compact + retained[QUEUE_AT+len(old):]
    return packet, len(old), len(compact), len(retained)


def decode_input(packet, bank):
    if len(packet) % 4 or len(packet) < QUEUE_AT:
        raise ValueError('short or unaligned input')
    keys, floor, size = queue.unpack_from(packet[QUEUE_AT:])
    retained = packet[:QUEUE_AT] + queue.original_section(keys, floor) + packet[QUEUE_AT+size:]
    queue.seed_queue(retained[32:])  # Require all nodes to be inside this grid.
    return fields.decode(retained, bank)


def encode_return(device, probes, requests, grid):
    sparse = rows.encode(device, probes, requests, grid, sparse=True)
    count, = struct.unpack_from('<I', sparse)
    if count > LIMIT:
        raise ValueError('proposal exceeds execution cap')
    masks = bytes(words(requests))
    return sparse[:len(sparse)-len(requests)] + masks + bytes(-count % 4)


def decode_return(packet, grid):
    if len(packet) < 12 or len(packet) % 4:
        raise ValueError('short or unaligned return')
    count, stop, descriptor = struct.unpack_from('<3I', packet)
    end = 12 + 4*(descriptor & ~rows.SPARSE)
    if (not descriptor & rows.SPARSE or count > LIMIT or stop > 6
            or len(packet) != end + count + (-count % 4) or any(packet[end+count:])):
        raise ValueError('bad return header, extent or padding')
    return rows.decode(packet[:end] + rows.pack(packet[end:end+count]), grid)


def study():
    result = []
    with ZipFile(ROOT/'m5-seed-edge-demand.zip') as z:
        cases = list(csv.DictReader(z.read('entries.csv').decode().splitlines()))
        for arm in ('full', 'ring'):
            host = fields.Bank('content', SLOTS)
            receiver = fields.Bank('content', SLOTS)
            for case in (c for c in cases if c['arm'] == arm):
                window = int(case['window'])
                prefix = f'{arm}/'
                stem = f'{window}-0'
                original = z.read(prefix+f'wire-{stem}.bin')
                input_, old_queue, new_queue, retained = encode_input(original, host)
                restored = decode_input(input_, receiver)
                if restored != original:
                    raise ValueError('restored input differs')
                layout = fields.Layout.parse(words(restored))
                defs, bounds = layout.split_payload()
                dense = layout.dense(defs)
                if dense != z.read(prefix+f'tiles-{stem}.bin'):
                    raise ValueError('expanded dense input differs')
                grid = layout.prefix[4:34]
                device = z.read(prefix+f'tiles-{stem}.device')
                probes = z.read(prefix+f'probes-{stem}.bin')
                requests = z.read(prefix+f'requests-{window}.bin')
                output = encode_return(device, probes, requests, grid)
                decoded = decode_return(output, grid)
                if decoded != (device, probes, requests):
                    raise ValueError('returned proposal differs')
                proposed, stop = words(device)[:2]
                retired = int(case['committed'])
                if (proposed != int(case['proposed']) or stop != int(case['kernel_stop'])
                        or proposed-retired != int(case['discarded'])):
                    raise ValueError('proposal cut differs')
                body = 4*(struct.unpack_from('<I', output, 8)[0] & ~rows.SPARSE)
                # Partition the retained payload so the four original queue header
                # words cannot also be counted in the original search header.
                other = retained - 16 - 16 - 104 - old_queue - 4*len(bounds)
                if (len(input_) != 16+16+104+new_queue+other+4*len(bounds)
                        or len(output) != 12+body+proposed+(-proposed % 4)):
                    raise ValueError('incomplete byte ledger')
                offers = [row[2] for row in decode_rows(words(device)[2:])]
                result.append(dict(arm=arm, phase=case['phase'], window=window, proposed=proposed,
                                   retired=retired, rejected=proposed-retired, offers=sum(offers),
                                   rejected_offers=sum(offers[retired:]), original_input=len(original),
                                   original_fixed_return=8+344*proposed, dictionary_header=16, wire_header=16,
                                   search_header_before_queue=104, original_queue=old_queue, compact_queue=new_queue,
                                   retained_vectors_and_tables=other, bounds_including_header=4*len(bounds),
                                   input_bytes=len(input_), return_header=12, sparse_body=body,
                                   masks=proposed, mask_padding=-proposed%4, return_bytes=len(output),
                                   combined_bytes=len(input_)+len(output)))
    return result


if __name__ == '__main__':
    print(as_csv(study()), end='')
