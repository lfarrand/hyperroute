# SPDX-License-Identifier: AGPL-3.0-or-later
"""Audit optimistic terminal and near-edge requests against ordered scalar decisions."""
from collections import defaultdict
import json
from zipfile import ZipFile

from cold_seed_evidence import probe_rows, sample
from direct_refill_evidence import ROOT, ledger, words
from patch_frontier_evidence import decode_rows


def by_window(log, tag):
    groups = defaultdict(list)
    for window, *data in ledger(log, tag):
        groups[window].append(data)
    return groups


def verify_edges(rows, masks, accepted, scalar, observed):
    """Check every retired pop and the scalar decision that rejected the next row."""
    if not 0 <= accepted <= len(rows) or len(masks) != len(rows) or any(mask > 255 for mask in masks):
        raise ValueError('invalid proposal size or direction mask')
    checked = []
    denied = accepted < len(rows)
    for at in range(1, accepted + int(denied) + 1):
        calls = scalar.get(at, [])
        node = rows[at-1][0]
        dirs = [d for d in range(8) if masks[at-1] & (1 << d)]
        for i, direction in enumerate(dirs):
            if i >= len(calls) or calls[i][:2] != [node, direction]:
                raise ValueError('requested edge differs from scalar')
            checked.append([at, *calls[i]])
            if not calls[i][3]:
                if at <= accepted:
                    raise ValueError('denied edge in retired row')
                break
        else:
            if at > accepted or len(calls) != len(dirs):
                raise ValueError('missing denial or missing geometry request')
    if checked != observed:
        raise ValueError('validated edge trace differs from scalar')
    return sum(v[-2] for v in checked), len(checked)


def check_snapshot(packet, rows, snapshot):
    """Replay the proposal into the original dense tile image, including unretired rows."""
    state = list(words(packet))
    nx, ny = state[3:5]
    tile_count = state[15] // 8
    directory = 30 + 2*state[26] + 72 + 8*state[5] + 3*state[25] + (2*state[20]+1)**2
    site_start = directory + tile_count
    area = tile_count*64
    node_start = site_start + 6*area
    slots = {tile: i for i, tile in enumerate(state[directory:site_start])}

    def location(node):
        layer, point = divmod(node, nx*ny)
        y, x = divmod(point, nx)
        tile = (y//8)*((nx+7)//8) + x//8
        if layer >= state[5] or tile not in slots:
            raise ValueError('proposed write outside patch')
        lane = 64*slots[tile] + (y%8)*8 + x%8
        return node_start + 9*(layer*area + lane), site_start + 6*lane

    for row in rows:
        node, site = location(row[0])
        state[node+3] |= 0x1000
        state[site+1:site+3] = row[5:7]
        for offset in range(7, len(row), 6):
            dest, _ = location(row[offset])
            state[dest:dest+4] = row[offset+2:offset+6]
    if tuple(state) != words(snapshot):
        raise ValueError('proposed state differs from recorded writes')


def study(read):
    cases = sample()
    if cases != json.loads(read('sample.json')):
        raise ValueError('causal sample differs')
    scalar = defaultdict(lambda: defaultdict(list))
    for w, at, node, direction, terminal, allowed in ledger(read('scalar/checks/video.log').decode(), 'hr_scalar_edge'):
        scalar[w][at].append([node, direction, terminal, allowed])
    results = []
    with ZipFile(ROOT / 'm5-cold-seed-tiles.zip') as base:
        for arm in ('full', 'ring'):
            log = read(arm+'/checks/video.log').decode()
            edges = by_window(log, 'hr_checked_edge')
            commits = by_window(log, 'hr_patch_commit')
            batches = ledger(log, 'hr_patch_batch')
            entries = ledger(log, 'hr_neighbor_entry')
            proposals = ledger(log, 'hr_seed_proposal')
            for case, record, batch, entry in zip(cases, proposals, batches, entries, strict=True):
                w, ready, used, stop, ns = record
                stem = f'{w}-0'
                prefix = arm + '/'
                if w != case['window'] or batch[:4] != [w, 0, used, stop] or entry != [w, 0, 1, ready]:
                    raise ValueError('unexpected proposal or handoff')
                for name in ('wire-'+stem+'.bin', 'tiles-'+stem+'.bin'):
                    if read(prefix+name) != base.read(prefix+name):
                        raise ValueError('first-seed input changed')
                oracle_name = 'scalar/patch-'+stem
                for ext in ('.oracle', '.probes'):
                    if read(oracle_name+ext) != base.read(oracle_name+ext):
                        raise ValueError('independent scalar answers changed')
                scalar_rows = decode_rows(words(read(oracle_name+'.oracle')))
                scalar_probes = probe_rows(read(oracle_name+'.probes'))
                data = words(read(prefix+'tiles-'+stem+'.device'))
                rows = decode_rows(data[2:])
                probes = probe_rows(read(prefix+'probes-'+stem+'.bin'))
                if (data[:2] != (ready, stop) or len(rows) != ready or len(probes) != ready
                        or rows[:used] != scalar_rows[:used] or probes[:used] != scalar_probes[:used]):
                    raise ValueError('speculative prefix retirement differs from scalar')
                check_snapshot(read(prefix+'tiles-'+stem+'.bin'), rows, read(prefix+'audit-'+stem+'.bin'))
                masks = words(read(prefix+f'requests-{w}.bin'))
                checked = edges.pop(w, [])
                n_terminal, n_checked = verify_edges(rows, masks, used, scalar[w], checked)
                expected = [[0, i+1, (r[1]<<32) | r[0], r[2], r[4], len(probes[i])]
                            for i, r in enumerate(rows[:used])]
                if commits.pop(w, []) != expected:
                    raise ValueError('host consumed a different prefix')
                results.append(dict(phase=case['phase'], window=w, arm=arm, proposed=ready, committed=used,
                                    discarded=ready-used, kernel_stop=stop, checked_edges=n_checked,
                                    terminal_checks=n_terminal, near_checks=n_checked-n_terminal,
                                    denied_terminal=checked[-1][-2] if used < ready else 0,
                                    denied_near=1-checked[-1][-2] if used < ready else 0,
                                    offers=sum(row[2] for row in rows[:used]), probes=sum(map(len, probes[:used])),
                                    input_bytes=len(read(prefix+'wire-'+stem+'.bin')), request_bytes=4*ready,
                                    validation_with_trace_ns=ns))
            if commits or edges:
                raise ValueError('unaccounted geometry requests or committed expansions')
    return results
