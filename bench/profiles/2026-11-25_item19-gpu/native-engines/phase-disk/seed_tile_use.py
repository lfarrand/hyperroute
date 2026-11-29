# SPDX-License-Identifier: AGPL-3.0-or-later
"""Map first-seed trace addresses and score causal tile directories against scalar rows."""
from collections import Counter, defaultdict
import json
from zipfile import ZipFile

from cold_seed_evidence import probe_rows, seed_directory
from corner_batch_bound import as_csv
from direct_refill_evidence import ROOT, ledger, words
from patch_frontier_evidence import decode_rows
from seed_edge_evidence import by_window, check_snapshot, verify_edges
from write_journal_evidence import directories


DIRECTIONS = ((1, 0), (1, 1), (0, 1), (-1, 1), (-1, 0), (-1, -1), (0, -1), (1, -1))


def edge_tile(node, direction, grid):
    nx, ny, layers = grid
    if not 0 <= direction < len(DIRECTIONS):
        raise ValueError('invalid geometry direction')
    dx, dy = DIRECTIONS[direction]
    if not (0 <= node % nx + dx < nx and 0 <= node // nx % ny + dy < ny):
        raise ValueError('geometry edge outside grid')
    return tile_id(node + dy * nx + dx, nx, ny, layers)


def request_tiles(rows, masks, grid):
    result = []
    for row, mask in zip(rows, masks, strict=True):
        if not 0 <= mask <= 255:
            raise ValueError('invalid direction mask')
        result.append(tuple(edge_tile(row[0], d, grid) for d in range(8) if mask & (1 << d)))
    return result


def tile_id(node, nx, ny, layers):
    if not 0 <= node < nx * ny * layers:
        raise ValueError('node outside captured grid')
    y, x = divmod(node % (nx * ny), nx)
    return (y // 8) * ((nx + 7) // 8) + x // 8


def tile_rows(rows, probes, grid):
    """Preserve multiplicity, event kind and row order, collapsing only the layer."""
    return [((tile_id(row[0], *grid),),
             tuple(tile_id(n, *grid) for n in row[7::6]),
             tuple(tile_id(n, *grid) for n in trace))
            for row, trace in zip(rows, probes, strict=True)]


def planar_tiles(rows, packet, directions=DIRECTIONS):
    """Corridor reads before any destination pruning in the portable kernel's expand."""
    nx, ny, layers = packet[3:6]
    x0, y0, x1, y1 = packet[8:12]
    no_tracks = packet[23]
    if not (0 <= x0 <= x1 < nx and 0 <= y0 <= y1 < ny):
        raise ValueError('invalid search bounds')
    result = []
    for row in rows:
        node = row[0]
        layer, point = divmod(node, nx * ny)
        y, x = divmod(point, nx)
        if not (0 <= layer < layers and x0 <= x <= x1 and y0 <= y <= y1):
            raise ValueError('popped node outside search bounds')
        tiles = []
        if not no_tracks & (1 << layer):
            for dx, dy in directions:
                xx, yy = x + dx, y + dy
                if x0 <= xx <= x1 and y0 <= yy <= y1:
                    tiles.append((yy // 8) * ((nx + 7) // 8) + xx // 8)
        result.append(tuple(tiles))
    return result


def counts_by_tile(rows):
    counts = defaultdict(Counter)
    for row in rows:
        for kind, tiles in zip(('pop', 'offer', 'probe'), row, strict=True):
            for tile in tiles:
                counts[tile][kind] += 1
    return counts


def predicted_tiles(nx, ny, keys, budget, reach):
    """Grow Manhattan rings around seed tiles and a ray along decreasing seed priority.

    keys are (node, ordered priority word) pairs in ascending (priority, node)
    order. Layers sharing a point in an extreme priority group get one spatial vote.
    reach is measured in 8-cell tiles along the dominant axis.
    """
    bx, by = (nx + 7) // 8, (ny + 7) // 8
    if not keys or budget < 1 or reach < 0 or min(nx, ny) < 1:
        raise ValueError('invalid seed tile policy inputs')
    if any((p, n) > (q, m) for (n, p), (m, q) in zip(keys, keys[1:])):
        raise ValueError('unordered seed keys')
    points = [(n % nx, n // nx % ny, p) for n, p in keys]
    anchors = list(dict.fromkeys((y // 8) * bx + x // 8 for x, y, _ in points))[:40]

    def centroid(priority):
        group = {(x, y) for x, y, p in points if p == priority}
        return tuple(sum(point[i] for point in group) // len(group) for i in (0, 1))

    x, y = centroid(keys[0][1])
    last_x, last_y = centroid(keys[-1][1])
    dx, dy = x - last_x, y - last_y
    norm = max(abs(dx), abs(dy))
    if norm:
        for step in range(1, reach + 1):
            xx, yy = x + (8 * step * dx) // norm, y + (8 * step * dy) // norm
            if not (0 <= xx < nx and 0 <= yy < ny):
                break
            tile = (yy // 8) * bx + xx // 8
            if tile not in anchors:
                anchors.append(tile)
    goal = min(budget, bx * by)
    chosen = set(anchors[:goal])
    radius = 0
    while len(chosen) < goal:
        radius += 1
        for tile in anchors:
            cy, cx = divmod(tile, bx)
            for dy in range(-radius, radius + 1):
                span = radius - abs(dy)
                for dx in sorted({-span, span}):
                    xx, yy = cx + dx, cy + dy
                    if 0 <= xx < bx and 0 <= yy < by:
                        chosen.add(yy * bx + xx)
                        if len(chosen) == goal:
                            return chosen
    return chosen


def address_score(rows, chosen, planar):
    kernel_prefix = 0
    covered_prefix = 0
    hits = Counter()
    totals = Counter()
    touched = set()
    for at, (row, neighbours) in enumerate(zip(rows, planar, strict=True)):
        complete = True
        for kind, tiles in zip(('pop', 'offer', 'probe'), row, strict=True):
            totals[kind] += len(tiles)
            for tile in tiles:
                if tile in chosen:
                    hits[kind] += 1
                    touched.add(tile)
                else:
                    complete = False
        if complete and kernel_prefix == at and all(t in chosen for t in neighbours):
            kernel_prefix += 1
        if complete and covered_prefix == at:
            covered_prefix += 1
    return dict(oracle_rows=len(rows), tiles=len(chosen), touched=len(touched),
                address_prefix=covered_prefix, capped_address_prefix=min(480, covered_prefix),
                capped_planar_prefix=min(480, kernel_prefix),
                **{f'{k}_{field}': count[k] for k in ('pop', 'offer', 'probe')
                   for field, count in [('inside', hits), ('total', totals)]})


def read_rows(read, stem):
    out = words(read(f'tiles-{stem}.device'))
    rows = decode_rows(out[2:])
    probes = probe_rows(read(f'probes-{stem}.bin'))
    if out[0] != len(rows) or len(rows) != len(probes):
        raise ValueError('proposal row counts differ')
    return rows, probes, out[1]


def record_run(case, archive, arm, core, halo, addresses, accepted, stop,
               requests, first_tile, details, planar, checked, grid, stop_planar=()):
    retired = counts_by_tile(addresses[:accepted])
    suffix = counts_by_tile(addresses[accepted:])
    observed = retired.keys() | suffix.keys()
    retired_edges = Counter(t for row in requests[:accepted] for t in row)
    suffix_edges = Counter(t for row in requests[accepted:] for t in row)
    known = observed | retired_edges.keys() | suffix_edges.keys() | {first_tile}
    retired_planar = Counter(t for row in planar[:accepted] for t in row)
    suffix_planar = Counter(t for row in planar[accepted:] for t in row)
    stop_reads = Counter(stop_planar)
    known |= retired_planar.keys() | suffix_planar.keys() | stop_reads.keys()
    validated = Counter(edge_tile(n, d, grid) for _, n, d, _, _ in checked)
    denied = Counter(edge_tile(n, d, grid) for _, n, d, _, ok in checked if not ok)
    if not validated.keys() <= known or not known <= core:
        raise ValueError('proposal address outside staged core')
    tag = dict(**case, capture=archive, arm=arm)
    for tile in sorted(known):
        details.append(dict(**tag, tile=tile, **{
            f'{part}_{kind}': hist.get(tile, {}).get(kind, 0)
            for part, hist in [('retired', retired), ('suffix', suffix)]
            for kind in ('pop', 'offer', 'probe')},
            retired_edge_to=retired_edges[tile], suffix_edge_to=suffix_edges[tile],
            first_key=int(tile == first_tile), retired_planar=retired_planar[tile],
            suffix_planar=suffix_planar[tile], stop_planar=stop_reads[tile],
            checked_edge_to=validated[tile], denied_edge_to=denied[tile]))
    return dict(**tag, stop=stop, core=len(core), halo=len(halo), proposed=len(addresses),
                retired=accepted, retired_tiles=len(retired), suffix_tiles=len(suffix),
                suffix_only_tiles=len(suffix.keys() - retired.keys()), observed=len(observed),
                core_unobserved=len(core - observed), known_core=len(known),
                core_without_known_access=len(core - known), halo_unobserved=len(halo - known))


def collect_window(cold, edge, case, count, proposal_logs, scalar_edges, checks, runs, details):
    w = case['window']
    stem = f'{w}-0'
    oracle_stem = f'scalar/patch-{stem}'
    for ext in ('.oracle', '.probes'):
        if cold.read(oracle_stem + ext) != edge.read(oracle_stem + ext):
            raise ValueError('independent oracle differs across runs')
    oracle = decode_rows(words(edge.read(oracle_stem + '.oracle')))
    probes = probe_rows(edge.read(oracle_stem + '.probes'))
    if len(oracle) != min(1024, count):
        raise ValueError('incomplete scalar oracle')
    decisions = defaultdict(list)
    for at, *decision in scalar_edges:
        decisions[at].append(decision)
    selection = {}
    for arm in ('full', 'ring'):
        def read(name):
            return edge.read(f'{arm}/{name}')

        blob = read(f'tiles-{stem}.bin')
        if blob != cold.read(f'{arm}/tiles-{stem}.bin'):
            raise ValueError('cold and edge inputs differ')
        packet = words(blob)
        grid = packet[3:6]
        end = 30 + 2 * packet[26]
        keys = tuple(zip(packet[30:end:2], packet[31:end:2], strict=True))
        if arm == 'full':
            first_grid, first_keys = grid, keys
        elif (grid, keys) != (first_grid, first_keys):
            raise ValueError('initial keys or grid differ between layouts')
        core, halo = directories(packet)
        _, ids = seed_directory(packet, arm == 'ring')
        if (core != set(ids) or len(core) != packet[15]//8 or len(halo) != packet[12]
                or core & halo or packet[1:3] != (w, 0) or grid[2] != 4
                or keys[0] != oracle[0][:2]):
            raise ValueError('invalid first-seed directory or minimum key')
        selection[arm] = core
        first_tile = tile_id(keys[0][0], *grid)
        cold_rows, cold_probes, stop = read_rows(lambda n: cold.read(f'{arm}/{n}'), stem)
        if cold_rows or cold_probes or stop != 3:
            raise ValueError('unexpected cold terminal exit')
        if blob != cold.read(f'{arm}/audit-{stem}.bin'):
            raise ValueError('cold stop changed state')
        rows, trace, stop = read_rows(read, stem)
        proposed, used, logged_stop, _ = proposal_logs[arm][w]
        if (len(rows) != proposed or not 0 <= used <= proposed or stop != logged_stop
                or rows[:used] != oracle[:used] or trace[:used] != probes[:used]):
            raise ValueError('retirement differs from scalar or proposal ledger')
        check_snapshot(blob, rows, read(f'audit-{stem}.bin'))
        masks = words(read(f'requests-{w}.bin'))
        validated = checks[arm].pop(w, [])
        verify_edges(rows, masks, used, decisions, validated)
        node, direction, terminal, _ = decisions[1][0]
        if (not masks or not masks[0] or node != keys[0][0] or not terminal
                or (masks[0] & -masks[0]) != (1 << direction)):
            raise ValueError('cold terminal boundary differs from first edge request')
        stop_planar, = planar_tiles(oracle[:1], packet, DIRECTIONS[:direction+1])
        runs.append(record_run(case, 'cold', arm, core, halo, [], 0, 3, [], first_tile,
                               details, [], [], grid, stop_planar))
        requests = request_tiles(rows, masks, grid)
        runs.append(record_run(case, 'edge', arm, core, halo, tile_rows(rows, trace, grid),
                               used, stop, requests, first_tile, details, planar_tiles(rows, packet),
                               validated, grid))

    addresses = tile_rows(oracle, probes, grid)
    counts = counts_by_tile(addresses)
    edges = Counter()
    for at, node, direction, _, _ in scalar_edges:
        if not 1 <= at <= len(oracle) or oracle[at-1][0] != node:
            raise ValueError('scalar edge outside its recorded pop')
        edges[edge_tile(node, direction, grid)] += 1
    denials = Counter(edge_tile(n, d, grid) for _, n, d, _, ok in scalar_edges if not ok)
    for tile in sorted(counts.keys() | edges.keys()):
        details.append(dict(**case, capture='scalar', arm='oracle', tile=tile,
                            **{f'retired_{k}': counts[tile][k] for k in ('pop', 'offer', 'probe')},
                            suffix_pop=0, suffix_offer=0, suffix_probe=0,
                            retired_edge_to=edges[tile], suffix_edge_to=0, first_key=int(tile == first_tile),
                            retired_planar='', suffix_planar='', stop_planar='', checked_edge_to=edges[tile],
                            denied_edge_to=denials[tile]))
    return first_grid, first_keys, selection, addresses, planar_tiles(oracle, packet)


def study(cold, edge):
    sample = json.loads(cold.read('sample.json'))
    if sample != json.loads(edge.read('sample.json')):
        raise ValueError('mismatched sample')
    proposal_logs = {}
    checks = {}
    for arm in ('full', 'ring'):
        log = edge.read(f'{arm}/checks/video.log').decode()
        records = ledger(log, 'hr_seed_proposal')
        checks[arm] = by_window(log, 'hr_checked_edge')
        if [r[0] for r in records] != [s['window'] for s in sample]:
            raise ValueError('proposal ledger does not match sample order')
        proposal_logs[arm] = {window: data for window, *data in records}
    scalar_edges = by_window(edge.read('scalar/checks/video.log').decode(), 'hr_scalar_edge')
    runs, details, scores = [], [], []
    reaches = (0, 2, 4, 8)
    for phase in ('negotiation', 'second chance'):
        cases = [s for s in sample if s['phase'] == phase]
        if len(cases) != 12 or any(a['window'] >= b['window'] for a, b in zip(cases, cases[1:])):
            raise ValueError('expected twelve ordered strata per phase')
        training = Counter()
        for i, s in enumerate(cases):
            case = dict(phase=phase, stratum=i+1, window=s['window'])
            grid, keys, selection, addresses, planar = collect_window(
                cold, edge, case, s['count'], proposal_logs, scalar_edges[s['window']], checks, runs, details)
            held = i >= 6
            # Freeze each phase's choice after its sixth window. Ties favour the shorter ray.
            chosen = max(reaches, key=lambda r: training[r]) if held else None
            for r in ((chosen,) if held else reaches):
                tiles = predicted_tiles(*grid[:2], keys, 81, r)
                if r == 0 and tiles != selection['full']:
                    raise ValueError('zero-reach control differs from original directory')
                selection[f'ray-{r}'] = tiles
            for policy, tiles in selection.items():
                score = address_score(addresses, tiles, planar)
                if not held and policy.startswith('ray-'):
                    training[int(policy[4:])] += score['capped_address_prefix']
                scores.append(dict(**case, split='held' if held else 'train', policy=policy, **score))
    if any(checks.values()):
        raise ValueError('unaccounted validated edges')
    return runs, details, scores


def results():
    with (ZipFile(ROOT / 'm5-cold-seed-tiles.zip') as cold,
          ZipFile(ROOT / 'm5-seed-edge-demand.zip') as edge):
        return study(cold, edge)


if __name__ == '__main__':
    rows = results()
    for name, data in zip(('runs', 'addresses', 'scores'), rows, strict=True):
        (ROOT / f'seed_tile_use_{name}.csv').write_text(as_csv(data))
