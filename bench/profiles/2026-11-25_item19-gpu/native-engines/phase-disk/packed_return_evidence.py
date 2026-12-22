# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reconstruct the compact HIP return independently from its audited device records."""
import struct


def verify_packet(packet, rows, probes, grid):
    """Check the actual header and body against ordered variable-length audit records."""
    nx, ny, layers = grid[3:6]
    generation = grid[7]
    if min(nx, ny) == 0 or layers != 4 or len(rows) < 2:
        raise ValueError('invalid grid or audited header')
    count, stop = rows[:2]
    if count > 1024 or stop > 6:
        raise ValueError('invalid return boundary')
    directions = ((1, 0), (1, 1), (0, 1), (-1, 1), (-1, 0), (-1, -1), (0, -1), (1, -1))
    body = []
    total_probes = total_offers = 0
    row_pos, probe_pos = 2, 0
    for _ in range(count):
        if row_pos + 7 > len(rows) or probe_pos >= len(probes):
            raise ValueError('truncated pop')
        node, priority, offers, valid, miss, stamp, memo = rows[row_pos:row_pos + 7]
        row_pos += 7
        hits = probes[probe_pos]
        probe_pos += 1
        if (node >= nx * ny * layers or valid > 1 or miss > 1 or offers > hits or hits > 11
                or probe_pos + hits > len(probes) or row_pos + 6 * offers > len(rows)):
            raise ValueError('invalid pop')
        layer, cell = divmod(node, nx * ny)
        y, x = divmod(cell, nx)
        codes = {node + dy * nx + dx: i for i, (dx, dy) in enumerate(directions)
                 if 0 <= x + dx < nx and 0 <= y + dy < ny}
        codes.update({z * nx * ny + cell: 8 + z for z in range(layers) if z != layer})
        total_probes += hits
        total_offers += offers
        visited = probes[probe_pos:probe_pos + hits]
        probe_pos += hits
        hit_codes = [codes.get(nb, -1) for nb in visited]
        if -1 in hit_codes or hit_codes != sorted(set(hit_codes)):
            raise ValueError('invalid probe order or destination')
        offer_codes = []
        payload = []
        for _ in range(offers):
            nb, key, cost, parent, gen, flags = rows[row_pos:row_pos + 6]
            row_pos += 6
            if nb not in visited or parent != node or gen != generation:
                raise ValueError('offer cannot be reconstructed')
            offer_codes.append(codes[nb])
            payload.extend((key, cost, flags))
        if offer_codes != sorted(set(offer_codes)):
            raise ValueError('invalid offer order')
        bits = sum(1 << i for i in hit_codes) + sum(1 << (12 + i) for i in offer_codes)
        body.extend((node, priority, bits | valid << 24 | miss << 25, stamp, memo, *payload))
    expected = struct.pack(f'<{3 + len(body)}I', count, stop, len(body), *body)
    if row_pos != len(rows) or probe_pos != len(probes) or packet != expected:
        raise ValueError('compact return differs from audit')
    return total_probes, total_offers
