# SPDX-License-Identifier: AGPL-3.0-or-later
"""Exact first-seed return codecs. All payloads are little-endian uint32 words."""
from collections import defaultdict
import csv
from pathlib import Path
import struct
from zipfile import ZipFile

from cold_seed_evidence import probe_rows
from corner_batch_bound import as_csv
from direct_refill_evidence import ledger
from packed_return_evidence import verify_packet
from patch_frontier_evidence import decode_rows, words
from seed_edge_evidence import by_window, check_snapshot, verify_edges

ROOT = Path(__file__).resolve().parent
SPARSE = 1 << 31
PLANAR = ((1, 0), (1, 1), (0, 1), (-1, 1), (-1, 0), (-1, -1), (0, -1), (1, -1))


def pack(data):
    return struct.pack(f'<{len(data)}I', *data)


def neighbors(node, grid):
    nx, ny, layers = grid[3:6]
    if nx == 0 or ny == 0 or layers != 4 or not 0 <= node < nx*ny*layers:
        raise ValueError('invalid grid or popped node')
    layer, point = divmod(node, nx*ny)
    y, x = divmod(point, nx)
    table = {i: node + dy*nx + dx for i, (dx, dy) in enumerate(PLANAR)
             if 0 <= x+dx < nx and 0 <= y+dy < ny}
    table.update((8+z, z*nx*ny+point) for z in range(layers) if z != layer)
    return table


def direction_mask(nodes, table):
    chosen = set(nodes)
    mask = 0
    ordered = []
    for direction, node in table.items():
        if node in chosen:
            ordered.append(node)
            mask |= 1 << direction
    if ordered != list(nodes):
        raise ValueError('invalid or unordered neighbor')
    return mask


def prediction(direction, priority, previous, fields):
    # Same stride for the four axial steps, the four diagonals, or a via.
    kind = direction % 2 if direction < 8 else 2
    key, cost = previous.get(kind, (priority, 0))
    return kind, (key, cost, fields | min(direction, 8))


def encode(device, probes, requests, grid, *, sparse=False):
    data = words(device)
    count, stop = data[:2]
    rows = decode_rows(data[2:])
    probe_lists = probe_rows(probes)
    if (count != len(rows) or count > 1024 or stop > 6 or len(requests) != 4*count
            or any(v > 255 for v in words(requests))):
        raise ValueError('invalid proposal header or request vector')
    body = []
    for row, hits in zip(rows, probe_lists, strict=True):
        node, priority, _, valid, miss, stamp, memo = row[:7]
        table = neighbors(node, grid)
        offered = row[7::6]
        hit_mask = direction_mask(hits, table)
        offer_mask = direction_mask(offered, table)
        if offer_mask & ~hit_mask or valid > 1 or miss > 1:
            raise ValueError('invalid offer or row status')
        control = hit_mask | offer_mask << 12 | valid << 24 | miss << 25
        literal_mask = 0
        payload = []
        previous = {}
        fields = 0
        directions = (d for d in table if offer_mask & (1 << d))
        for i, d in enumerate(directions):
            at = 7+6*i
            _, key, cost, parent, gen, flags = row[at:at+6]
            if parent != node or gen != grid[7]:
                raise ValueError('invalid offer parent or generation')
            if sparse:
                kind, predicted = prediction(d, priority, previous, fields)
                for j, value in enumerate((key, cost, flags)):
                    if value != predicted[j]:
                        literal_mask |= 1 << (3*i+j)
                        payload.append(value)
                previous[kind] = (key, cost)
                fields = flags & 0xffffff00
            else:
                payload.extend((key, cost, flags))
        body.extend((node, priority, control | (literal_mask & 63) << 26, stamp, memo))
        if sparse and len(offered) > 2:
            body.append(literal_mask >> 6)
        body.extend(payload)
    return pack([count, stop, len(body) | (SPARSE if sparse else 0), *body]) + requests


def decode(packet, grid, stats=None):
    if len(packet) % 4:
        raise ValueError('unaligned return')
    data = words(packet)
    if len(data) < 3:
        raise ValueError('missing packet header')
    count, stop, mode_size = data[:3]
    end = 3 + (mode_size & ~SPARSE)
    sparse = bool(mode_size & SPARSE)
    if count > 1024 or stop > 6 or end+count != len(data) or any(v > 255 for v in data[end:]):
        raise ValueError('invalid body length, header or requests')
    cursor = 3
    rows = [count, stop]
    probes = []
    for _ in range(count):
        start = cursor
        if cursor+5 > end:
            raise ValueError('short row')
        node, priority, control, stamp, memo = data[cursor:cursor+5]
        cursor += 5
        table = neighbors(node, grid)
        hits, offers = control & 4095, (control >> 12) & 4095
        if hits & ~sum(1 << d for d in table) or offers & ~hits:
            raise ValueError('invalid neighbor masks')
        offered = offers.bit_count()
        mask = control >> 26
        extra = sparse and offered > 2
        if extra:
            if cursor == end:
                raise ValueError('missing sparse directory')
            mask |= data[cursor] << 6
            cursor += 1
        if (not sparse and mask) or mask >> (3*offered):
            raise ValueError('reserved literal mask bits')
        rows.extend((node, priority, offered, (control >> 24) & 1, (control >> 25) & 1, stamp, memo))
        probes.append(hits.bit_count())
        previous = {}
        fields = 0
        literals = [0, 0, 0]
        for direction, dest in table.items():
            if hits & (1 << direction):
                probes.append(dest)
            if not offers & (1 << direction):
                continue
            kind, predicted = prediction(direction, priority, previous, fields)
            values = list(predicted)
            for j in range(3):
                if not sparse or mask & (1 << j):
                    if cursor == end:
                        raise ValueError('missing offer literal')
                    values[j] = data[cursor]
                    cursor += 1
                    literals[j] += 1
            key, cost, flags = values
            rows.extend((dest, key, cost, node, grid[7], flags))
            previous[kind] = (key, cost)
            fields = flags & 0xffffff00
            mask >>= 3
        if stats is not None:
            # Include the corresponding trailing geometry word in each row's cost.
            stats.append((4*(cursor-start+1), 4*extra, *literals))
    if cursor != end:
        raise ValueError('surplus row payload')
    return pack(rows), pack(probes), pack(data[end:])


def study(archive):
    entries = list(csv.DictReader(archive.read('entries.csv').decode().splitlines()))
    scalar_edges = defaultdict(lambda: defaultdict(list))
    scalar_log = archive.read('scalar/checks/video.log').decode()
    for window, at, *edge in ledger(scalar_log, 'hr_scalar_edge'):
        scalar_edges[window][at].append(edge)
    result = []
    for arm in ('full', 'ring'):
        log = archive.read(f'{arm}/checks/video.log').decode()
        bounds = ledger(log, 'hr_fused_bounds')
        host_edges = by_window(log, 'hr_checked_edge')
        proposals = ledger(log, 'hr_seed_proposal')
        cases = (c for c in entries if c['arm'] == arm)
        for case, bound, proposal in zip(cases, bounds, proposals, strict=True):
            win, used = int(case['window']), int(case['committed'])
            stem = f'{win}-0'
            read = archive.read
            device = read(f'{arm}/tiles-{stem}.device')
            probes = read(f'{arm}/probes-{stem}.bin')
            requests = read(f'{arm}/requests-{win}.bin')
            dense = read(f'{arm}/tiles-{stem}.bin')
            wire = words(read(f'{arm}/wire-{stem}.bin'))
            grid = words(dense)[:30]
            records = decode_rows(words(device)[2:])
            trace = probe_rows(probes)
            count, stop = words(device)[:2]
            tiles, halos = grid[15]//8, grid[12]
            copies = grid[5] if grid[17] and not grid[16] else 1
            refs = (6+8*grid[5])*tiles + copies*halos
            if proposal[:4] != [win, count, used, stop]:
                raise ValueError('retirement summary differs from host proposal')
            if (bound[:2] != [win, 0] or bound[2]+bound[4] != len(wire) or bound[5] != 0
                    or wire[:2] != (1, len(dense)//4) or wire[4:34] != grid
                    or wire[3] != 4+wire[2]+2*halos+refs
                    or 4*len(wire) != int(case['input_bytes']) or not 0 <= used <= count
                    or count != int(case['proposed']) or stop != int(case['kernel_stop'])):
                raise ValueError('capture accounting differs')
            # Bound headers are always 16 words. Compressed first-stage bound payloads
            # contain one tile offset/mask per installed tile, after that header.
            bound_dirs = tiles if wire[bound[2]+9] & SPARSE else 0
            len_packet = encode(device, probes, requests, grid)
            spr_packet = encode(device, probes, requests, grid, sparse=True)
            # Existing independent packed-return oracle checks every length-coded row.
            verify_packet(len_packet[:len(len_packet)-len(requests)], words(device), words(probes), grid)
            scalar = decode_rows(words(read(f'scalar/patch-{stem}.oracle')))
            sc_probes = probe_rows(read(f'scalar/patch-{stem}.probes'))
            snapshot = read(f'{arm}/audit-{stem}.bin')
            checked = host_edges.pop(win, [])
            metrics = []
            for packet in (len_packet, spr_packet):
                stats = []
                decoded = decode(packet, grid, stats)
                if decoded != (device, probes, requests):
                    raise ValueError('decoded proposal bytes differ')
                decoded_rows = decode_rows(words(decoded[0])[2:])
                if decoded_rows[:used] != scalar[:used] or probe_rows(decoded[1])[:used] != sc_probes[:used]:
                    raise ValueError('decoded retirement differs from scalar')
                verify_edges(decoded_rows, words(decoded[2]), used, scalar_edges[win], checked)
                check_snapshot(dense, decoded_rows, snapshot)
                if 12+sum(r[0] for r in stats) != len(packet):
                    raise ValueError('unaccounted return bytes')
                metrics.append(stats)
            lens, sparse = metrics
            offers = [row[2] for row in records]
            deltas = [s[0]-l[0] for s,l in zip(sparse, lens, strict=True)]
            result.append(dict(arm=arm, phase=case['phase'], window=win, proposed=count, retired=used,
                               rejected=count-used, offers=sum(offers), rejected_offers=sum(offers[used:]),
                               probes=sum(map(len, trace)), max_offers=max(offers, default=0),
                               input_bytes=4*len(wire), input_header_bytes=4*(4+30+16),
                               input_tile_id_bytes=4*(tiles+halos), input_halo_flag_bytes=4*halos,
                               input_field_ref_bytes=4*refs, input_bound_directory_bytes=4*bound_dirs,
                               input_other_bytes=4*(len(wire)-50-tiles-2*halos-refs-bound_dirs),
                               audit_stream_bytes=len(device)+len(probes)+len(requests),
                               fixed_used_bytes=8+344*count, return_header_bytes=12,
                               row_header_bytes=20*count, direction_directory_bytes=4*count,
                               request_bytes=len(requests), length_bytes=len(len_packet), sparse_bytes=len(spr_packet),
                               length_in_out_bytes=4*len(wire)+len(len_packet),
                               sparse_in_out_bytes=4*len(wire)+len(spr_packet),
                               sparse_extra_directory_bytes=sum(s[1] for s in sparse),
                               key_literals=sum(s[2] for s in sparse), cost_literals=sum(s[3] for s in sparse),
                               field_literals=sum(s[4] for s in sparse), length_rejected_bytes=sum(s[0] for s in lens[used:]),
                               sparse_rejected_bytes=sum(s[0] for s in sparse[used:]),
                               max_length_row_bytes=max((s[0] for s in lens), default=0),
                               max_sparse_row_bytes=max((s[0] for s in sparse), default=0),
                               max_sparse_minus_length_row_bytes=max(deltas, default=0),
                               growing_rows=sum(d > 0 for d in deltas), round_tripped_rows=count))
        if host_edges:
            raise ValueError('unaccounted host geometry checks')
    return result


if __name__ == '__main__':
    with ZipFile(ROOT/'m5-seed-edge-demand.zip') as archive:
        print(as_csv(study(archive)), end='')
