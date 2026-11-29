# SPDX-License-Identifier: AGPL-3.0-or-later
"""Replay the complete fixed-stage searches in the first-seed archive, without routing."""
import csv
from hashlib import sha256
from heapq import heappop, heappush
import json
from pathlib import Path
import struct
import sys
from zipfile import ZipFile

from cold_seed_evidence import probe_rows, seed_directory
from direct_refill_evidence import ledger, words
from patch_frontier_evidence import decode_rows
from path_exit_check import paths
from seed_edge_evidence import by_window, check_snapshot, verify_edges

ROOT = Path(__file__).resolve().parent
DX = (1, 1, 0, -1, -1, -1, 0, 1)
DY = (0, 1, 1, 1, 0, -1, -1, -1)
PLANAR_STEPS = tuple(zip(DX, DY))
EXPANDED, GOAL = 0x1000, 0x200


def require(condition, message):
    if not condition:
        raise ValueError(message)


def pack_path(path, nx, ny):
    """A u32 start followed by low-nibble-first steps. F pads an odd step count."""
    if not path:
        return b''
    require(all(0 <= n < 4 * nx * ny for n in path), 'path node outside board')
    codes = []
    for a, b in zip(path, path[1:]):
        al, ai = divmod(a, nx * ny)
        bl, bi = divmod(b, nx * ny)
        ay, ax = divmod(ai, nx)
        by, bx = divmod(bi, nx)
        if al == bl:
            codes.append(PLANAR_STEPS.index((bx - ax, by - ay)))
        else:
            require(ai == bi and 0 <= bl < 4, 'invalid via')
            codes.append(8 + bl)
    if len(codes) % 2:
        codes.append(15)
    return struct.pack('<I', path[0]) + bytes(lo | hi << 4 for lo, hi in zip(codes[::2], codes[1::2]))


def unpack_path(payload, nx, ny):
    require(len(payload) >= 4, 'missing source')
    start, = struct.unpack_from('<I', payload)
    require(start < 4 * nx * ny, 'bad source')
    path = [start]
    for i, byte in enumerate(payload[4:]):
        for high, code in enumerate((byte & 15, byte >> 4)):
            layer, point = divmod(path[-1], nx * ny)
            y, x = divmod(point, nx)
            if code < 8:
                x += DX[code]
                y += DY[code]
                require(0 <= x < nx and 0 <= y < ny, 'path crosses board')
            elif code < 12:
                require(layer != code - 8, 'null via')
                layer = code - 8
            else:
                require(code == 15 and high and i == len(payload) - 5, 'invalid step or padding')
                continue
            path.append((layer * ny + y) * nx + x)
    return tuple(path)


def receipt(pops, fresh, met_edge, path, requests, nx, ny):
    require(0 < pops < 16384 and 0 <= fresh <= pops, 'unsupported work count')
    require(len(requests) <= 65535 and met_edge in (False, True), 'unsupported receipt')
    flags = pops | int(met_edge) << 14 | bool(path) << 15
    # A stand-alone frame includes the count and all directed geometry calls.
    encoded = bytearray(struct.pack('<HHH', flags, fresh, len(requests)))
    for node, direction, terminal in requests:
        require(0 <= node < min(4 * nx * ny, 1 << 28) and 0 <= direction < 8 and terminal in (0, 1), 'bad request')
        encoded.extend(struct.pack('<I', node << 4 | terminal << 3 | direction))
    return bytes(encoded) + pack_path(path, nx, ny)


def decode_receipt(frame, nx, ny):
    require(len(frame) >= 6, 'incomplete receipt')
    flags, fresh, count = struct.unpack_from('<HHH', frame)
    end = 6 + 4 * count
    pops = flags & 16383
    require(0 < pops and fresh <= pops and end <= len(frame), 'invalid work or geometry length')
    requests = [(v >> 4, v & 7, (v >> 3) & 1) for v in words(frame[6:end])]
    require(all(n < 4 * nx * ny for n, _, _ in requests), 'geometry node outside board')
    found = bool(flags & 32768)
    require(found == (len(frame) > end), 'exit and path disagree')
    path = unpack_path(frame[end:], nx, ny) if found else ()
    return pops, fresh, bool(flags & 16384), path, requests


def replay(b, rows, probes):
    _, expected_tiles = seed_directory(b, small=False)
    nx, ny = b[3:5]
    area = nx * ny
    require(b[0] == 3 and b[2] == 0 and b[5] == 4 and b[22] == 0, 'requires fixed-stage four-layer capture')
    heap = [b[i+1] << 32 | b[i] for i in range(30, 30 + 2*b[26], 2)]
    require(heap and heap == sorted(heap), 'unordered seeds')
    floor = b[29] << 32 | b[28]
    require(b[27] in (0, 1) and (not b[27] or heap[-1] <= floor), 'invalid seed floor')
    cells = b[15] * 8
    offset = 30 + 2*b[26] + 72 + 8*b[5] + 3*b[25] + (2*b[20]+1)**2
    tiles = b[offset:offset + cells//64]
    require(tiles == expected_tiles, 'unexpected full tile directory')
    tile_slots = {v: i for i, v in enumerate(tiles)}
    sites = offset + len(tiles)
    nodes = sites + 6*cells

    halo_copies = b[5] if b[17] and not b[16] else 1
    require(len(b) == nodes + 9 * cells * b[5] + b[12] * (2 + 64 * halo_copies), 'incomplete tile image')

    def slot(node):
        layer, point = divmod(node, area)
        y, x = divmod(point, nx)
        tile = (y//8) * ((nx+7)//8) + x//8
        if tile in tile_slots:
            return layer*cells + tile_slots[tile]*64 + (y%8)*8 + x%8
        return None

    labels = {}
    for k in heap:
        n = k & 0xffffffff
        i = slot(n)
        require(i is not None, 'seed outside captured tiles')
        rec = b[nodes+9*i:nodes+9*i+4]
        require(rec[1:3] == (0xffffffff, b[7]) and not rec[3] & EXPANDED, 'seed label differs')
        labels[n] = rec
    seeds = set(labels)
    memo = {}
    stale = fresh = border = via_offers = 0
    digest = sha256()
    found = False
    path = ()
    for at, (r, trace) in enumerate(zip(rows, probes, strict=True), 1):
        while heap:
            k = heappop(heap)
            require(not b[27] or k < floor, 'unseen seed could be next')
            n = k & 0xffffffff
            if not labels[n][3] & EXPANDED:
                break
            stale += 1
        else:
            raise ValueError('missing scalar pop')
        require(k == r[1] << 32 | r[0], 'ordered minimum differs')
        digest.update(struct.pack('<Q', k))
        y, x = divmod(n % area, nx)
        require(b[8] <= x <= b[10] and b[9] <= y <= b[11], 'pop outside window')
        border += int(x in (b[8], b[10]) or y in (b[9], b[11]))
        rec = labels[n]
        found = bool(rec[3] & GOAL)
        if found:
            require(at == len(rows) and not (r[2] or r[4] or trace), 'work after goal')
            walk = []
            while n != 0xffffffff:
                require(len(walk) < len(labels), 'cyclic parents')
                walk.append(n)
                n = labels[n][1]
            path = tuple(reversed(walk))
            require(path[0] in seeds, 'parent walk does not begin at a seed')
            break
        labels[n] = (*rec[:3], rec[3] | EXPANDED)
        require(r[3] == 1 and r[4] in (0, 1), 'unexpected via validity or count')
        site = n % area
        if r[4]:
            require(site not in memo and r[5] == b[7], 'incorrect fresh via')
            memo[site] = r[5:7]
            fresh += 1
        require((r[5] == b[7]) == (site in memo), 'via generation differs from replay')
        if site in memo:
            require(r[5:7] == memo[site], 'via memo changed within generation')
        require(tuple(r[7::6]) == trace, 'square probes differ from offers')
        for i in range(7, len(r), 6):
            dest, priority, cost, parent, stamp, flags = r[i:i+6]
            require(0 <= dest < area * b[5], 'offer outside board')
            require(parent == n and stamp == b[7] and not flags & EXPANDED, 'invalid offer')
            via_offers += (flags & 255) == 8
            labels[dest] = cost, parent, stamp, flags
            heappush(heap, priority << 32 | dest)
    if not found:
        require(not b[27] and all(labels[k & 0xffffffff][3] & EXPANDED for k in heap), 'failure with live keys')
        stale += len(heap)
        heap.clear()
    return dict(unstaged_pops=sum(slot(row[0]) is None for row in rows),
                unstaged_offers=sum(slot(n) is None for row in rows for n in row[7::6]),
                stale=stale, known_pending=len(heap), labels=len(labels), fresh=fresh,
                blocked_sites=sum((r[1] & 65535) == 65535 for r in memo.values()),
                border=border, path=path, digest=digest.hexdigest(), via_offers=via_offers)


def indexed(log):
    return [s for s in log.splitlines() if s.startswith('hr_live_indexed ')]


def study():
    with (ZipFile(ROOT/'m5-seed-edge-demand.zip') as z, ZipFile(ROOT/'m4-pop-callbacks.zip') as cb,
          ZipFile(ROOT/'m4-path-only-exit.zip') as p):
        log = z.read('scalar/checks/video.log').decode()
        live = z.read('full/checks/video.log').decode()
        reference = cb.read('audit/checks/video-0-metal.log').decode()
        ids = indexed(log)
        require(ids == indexed(live) == indexed(reference) ==
                indexed(p.read('window-path-oracle/explicit-cpu/checks/video-0-cpu.log').decode()), 'window identity')
        src = json.loads(p.read('original-streams.json'))
        raw = p.read(src['pathname'])
        summary = json.loads(p.read('summary.json'))
        require(sha256(raw).hexdigest() == src['sha256'] == summary['original_paths_sha256'], 'path stream changed')
        require(len(ids) == summary['original_windows'], 'path stream window count')
        cases = {c['window']: c for c in json.loads(z.read('sample.json')) if 0 < c['count'] <= 1024}
        mode_rows = [s.split('\t') for s in log.splitlines() if s.startswith('hr_window_mode\t')]
        require(len(mode_rows) == len(ids), 'incomplete window mode trace')
        selected_paths = {row['ordinal'] for row in summary['windows']}
        original = {i: words(path) for i, path in enumerate(paths(raw, len(ids), summary['board_nodes'])) if i in cases}
        callbacks = {r[0]: r[1:8] for r in ledger(reference, 'hr_callbacks') if r[0] in cases}
        edges = by_window(log, 'hr_scalar_edge')
        checked = by_window(live, 'hr_checked_edge')
        commits = by_window(live, 'hr_patch_commit')
        proposals = by_window(live, 'hr_seed_proposal')
        for w, case in cases.items():
            stem = f'{w}-0'
            packet = z.read(f'full/tiles-{stem}.bin')
            b = words(packet)
            rows = decode_rows(words(z.read(f'scalar/patch-{stem}.oracle')))
            probes = probe_rows(z.read(f'scalar/patch-{stem}.probes'))
            result = replay(b, rows, probes)
            count, miss_pops, exact_pops, via_pops, fresh_pops, walks, rekeys = callbacks[w]
            require(count == case['count'] == len(rows) and not (miss_pops or rekeys), 'unsupported cache or rekey')
            _, phase, mode = mode_rows[w]
            fields = list(map(int, mode.split()))
            family = 'negotiation' if phase.startswith('negotiate ') else phase
            require(case['phase'] == family and fields[:3] == [4, 1, 0] and fields[5] == 0
                    and fields[9:13] == [count, 0, 0, 0], 'search mode differs')
            _, *identity, digest = ids[w].split()
            require(list(map(int, identity)) == [b[6], *b[8:12], count] and b[1] == w
                    and b[7] == w + 1 and b[3]*b[4]*b[5] == summary['board_nodes'] and
                    result['digest'] == digest and result['path'] == original[w], 'original keys, path or window differ')
            require(result['fresh'] == fresh_pops, 'via miss counts differ')
            data = words(z.read(f'full/tiles-{stem}.device'))
            used = data[0]
            require(decode_rows(data[2:]) == rows[:used] and
                    probe_rows(z.read(f'full/probes-{stem}.bin')) == probes[:used], 'device prefix differs')
            require(len(proposals[w]) == 1 and proposals[w][0][:3] == [used, used, data[1]]
                    and used <= count, 'prefix retirement differs')
            expected_commits = [[0, i, row[1] << 32 | row[0], row[2], row[4], len(trace)]
                                for i, (row, trace) in enumerate(zip(rows[:used], probes[:used]), 1)]
            require(commits[w] == expected_commits, 'ordered host commits differ')
            if not result['path']:
                require((used, data[1]) == (count, 6), 'missing complete empty-queue device exit')
                check_snapshot(packet, rows, z.read(f'full/audit-{stem}.bin'))
            else:
                require(used < count and data[1] == 1, 'unexpected successful candidate prefix')
            calls = {}
            requests = []
            exact_at = set()
            last_pop = 0
            for at, node, d, term, allowed in edges.get(w, []):
                require(1 <= at <= count and rows[at-1][0] == node and allowed == 1, 'unsupported geometry result')
                require(at >= last_pop and 0 <= d < 8 and term in (0, 1), 'invalid geometry order or kind')
                last_pop = at
                group = calls.setdefault(at, [])
                require(not group or d > group[-1][1], 'geometry directions out of order')
                group.append([node, d, term, allowed])
                requests.append((node, d, term))
                if term:
                    exact_at.add(at)
            masks = words(z.read(f'full/requests-{w}.bin'))
            verify_edges(rows[:used], masks, used, calls, checked[w])
            require(exact_pops == len(exact_at), 'terminal calls differ from callback ledger')
            met_edge = bool(result['border'])
            path = result['path']
            args = count, fresh_pops, met_edge, path, requests
            frame = receipt(*args, *b[3:5])
            require(decode_receipt(frame, *b[3:5]) == args, 'complete receipt changed')
            terminal = sum(term for _, _, term in requests)
            yield dict(window=w, phase=case['phase'], net=b[6], generation=b[7], seed_keys=b[26],
                       truncated=b[27], device_rows=used, device_stop=data[1], pops=count,
                       unstaged_pops=result['unstaged_pops'], unstaged_offers=result['unstaged_offers'],
                       stale_pops=result['stale'], pending_known=result['known_pending'], labels_known=result['labels'],
                       offers=sum(r[2] for r in rows), via_offers=result['via_offers'], offer_probes=sum(map(len, probes)),
                       via_calls=via_pops, via_checks=fresh_pops, illegal_memo_sites=result['blocked_sites'],
                       exact_checks=terminal, edge_lookups=len(requests)-terminal, edge_misses=miss_pops, parent_walk_pops=walks,
                       rekeys=rekeys, met_edge=int(met_edge), exit='goal' if path else 'empty',
                       path_nodes=len(path), source=path[0] if path else '', goal=path[-1] if path else '',
                       path_sha256=sha256(struct.pack(f'<{len(path)}I', *path)).hexdigest(),
                       selected_metal_path=int(w in selected_paths),
                       path_bytes=len(pack_path(path, *b[3:5])), frame_bytes=len(frame), ordered_sha256=digest)


if __name__ == '__main__':
    records = list(study())
    writer = csv.DictWriter(sys.stdout, records[0], lineterminator='\n')
    writer.writeheader()
    writer.writerows(records)
