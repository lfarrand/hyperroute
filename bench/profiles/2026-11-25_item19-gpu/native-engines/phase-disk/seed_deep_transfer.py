# SPDX-License-Identifier: AGPL-3.0-or-later
"""Charge a single continuing-search handoff at the four-mode video crossings."""
import csv
from hashlib import sha256
import json
from math import fsum, isclose
import struct
from zipfile import ZipFile

from activation_stages import observed
from handoff_budget import reconcile, source_windows
from mode_coverage import checked_windows
from plane_packet_evidence import fields, words
from seed_clock_coverage import trial_clocks
from seed_deep_selection import ROOT, SCOPES, SPECIAL, SPLIT, crossings
from window_budget import oracle, specialised_modes

MODES = (*SPECIAL, 'hard open', 'soft open')
U24 = (1 << 24) - 1
U32 = (1 << 32) - 1
LOG = 'audit/checks/video-0-metal.log'


def table(name):
    with (ROOT / name).open(newline='') as f:
        return list(csv.DictReader(f))


def archived_lines(archive, member):
    with ZipFile(ROOT / archive) as z:
        return z.read(member).decode().splitlines()


def check_layout(generation, nodes):
    if not 0 < nodes <= U24 or not 0 < generation <= U32:
        raise ValueError('board or generation does not fit')


def compact_labels(rows, generation, nodes):
    """Store two 24-bit IDs, the g bit pattern and four tail bytes. Generation is shared."""
    check_layout(generation, nodes)
    wire = bytearray()
    for node, g, parent, seen, tail in rows:
        if not 0 <= node < nodes or seen != generation or not (parent == U32 or 0 <= parent < nodes):
            raise ValueError('wrong generation or node address')
        wire.extend(node.to_bytes(3, 'little'))
        wire.extend(struct.pack('<I', g))
        wire.extend((U24 if parent == U32 else parent).to_bytes(3, 'little'))
        wire.extend(struct.pack('<I', tail))
    return wire


def restore_labels(wire, generation, nodes):
    check_layout(generation, nodes)
    if len(wire) % 14:
        raise ValueError('truncated label')
    for a, g, b, tail in struct.iter_unpack('<3sI3sI', wire):
        node, parent = int.from_bytes(a, 'little'), int.from_bytes(b, 'little')
        if node >= nodes or (parent != U24 and parent >= nodes):
            raise ValueError('bad wire address')
        yield node, g, U32 if parent == U24 else parent, generation, tail


def sample_labels(raw, crossing, state, board_shape):
    """Only the part-zero core contains actual values for a subset of these checkpoint labels."""
    nx, ny, nl, net, gen = raw[3:8]
    if ((nx, ny, nl) != board_shape or raw[1:3] != (crossing.ordinal, 0) or net != crossing.net or
            tuple(state['bounds']) != raw[8:12] or (raw[31] << 32 | raw[30]) != state['current_key']):
        raise ValueError('sample and checkpoint identity differ')
    found = {}
    for base, (stride, _, key, _) in fields(raw):
        if key is None or key[0] != 'node' or key[-1] != 0:
            continue
        _, tile, layer, _ = key
        ty, tx = divmod(tile, (nx + 7) // 8)
        for lane in range(64):
            x, y = min(nx-1, 8*tx + lane%8), min(ny-1, 8*ty + lane//8)
            if not (raw[8] <= x <= raw[10] and raw[9] <= y <= raw[11]):
                continue
            offset = base + stride*lane
            g, parent, seen, tail = raw[offset:offset+4]
            if seen == gen:
                node = (layer*ny + y)*nx + x
                item = (node, g, parent, seen, tail)
                if found.setdefault(node, item) != item:
                    raise ValueError('clipped duplicate differs')
    rows = sorted(found.values())
    wire = compact_labels(rows, gen, nx*ny*nl)
    if list(restore_labels(wire, gen, nx*ny*nl)) != rows or not 0 < len(rows) <= state['seen']:
        raise ValueError('sample did not round-trip')
    return len(rows)


def callback_counts(lines, reference):
    got = {}
    ordinal = 0
    for line in lines:
        if line.startswith('hr_live_indexed '):
            if ordinal >= len(reference) or line != reference[ordinal][1]:
                raise ValueError('callback route differs')
            ordinal += 1
        if not line.startswith('hr_callbacks '):
            continue
        r = list(map(int, line.split()[1:]))
        if (len(r) != 48 or ordinal >= len(reference) or r[0] != ordinal or ordinal in got or
                r[1] != int(reference[ordinal][1].split()[-2])):
            raise ValueError('callback identity differs')
        remaining = max(0, r[1]-SPLIT)
        all_marked, geometry = remaining-r[28], remaining-r[43]
        if not 0 <= geometry <= all_marked <= remaining:
            raise ValueError('invalid suffix callback counts')
        got[ordinal] = (all_marked, geometry)
    if ordinal != len(reference):
        raise ValueError('incomplete callback route')
    return got


def valid_event(row, link):
    """Exclude events inconsistent with the enclosing host interval or physical link."""
    ns = int(row['h2d_event_ns'])
    decode = int(row['decode_event_ns'])
    size = int(row['pinned_upload_bytes'])
    return (ns > 0 and decode >= 0 and ns+decode <= int(row['submit_through_sync_ns'])
            and 0 < size <= link*ns)


def samples(chosen, states, link, board_shape):
    result = []
    with (ZipFile(ROOT/'m4-rank-refills.zip') as original,
          ZipFile(ROOT/'studypc-border-decode.zip') as native):
        clocks = list(csv.DictReader(native.read('entries.csv').decode().splitlines()))
        pins = json.loads(native.read('download-pins.json'))
        arena = {int(r['window']): r for r in table('field-arena-runs.csv')}
        occ = {int(r['window']): r for r in table('occupancy-atlas-runs.csv')}
        previous_epoch = 0
        for r in clocks:
            i = int(r['window'])
            a = arena[i]
            o = occ[i]
            epoch = int(a['epoch'])
            reset = epoch != previous_epoch
            previous_epoch = epoch  # The recorded bank also processed unselected samples.
            if i not in chosen:
                continue
            c = chosen[i]
            name = f'tiles-{i}-0.bin'
            raw = original.read('live/'+name)
            size = sum(int(r[k]) for k in ('core_bytes', 'border_bytes', 'parent_bytes'))
            if (size != int(r['pinned_upload_bytes']) or sha256(raw).hexdigest() != pins[name] or
                    c.phase != r['phase'] or c.phase != a['phase'] or
                    int(r['core_bytes']) != int(a['wire_bytes']) or a['phase'] != o['phase'] or
                    int(o['core_wire_bytes']) != int(r['core_bytes'])):
                raise ValueError('field packet or upload differs')
            verified = sample_labels(words(raw), c, states[i], board_shape)
            result.append(dict(phase=c.phase, ordinal=i, mode=c.mode, sampled_seen=verified,
                core_B=int(r['core_bytes']), border_B=int(r['border_bytes']), parent_B=int(r['parent_bytes']),
                transfer_B=int(r['pinned_upload_bytes']), prepare_ns=int(r['prepare_to_ready_ns']),
                submit_sync_ns=int(r['submit_through_sync_ns']), h2d_event_ns=int(r['h2d_event_ns']),
                decode_event_ns=int(r['decode_event_ns']), usable_event=valid_event(r, link),
                arena_epoch=epoch, arena_reset=int(reset), core_cold_B=int(a['cold_bytes']),
                g_definition_B=int(a['g_first_use_bytes']), parent_definition_B=int(a['parent_first_use_bytes']),
                fresh_definition_B=int(a['new_definition_bytes']), dirty_tiles=int(o['dirty_hits']),
                fresh_tiles=int(o['fresh_tiles']), clean_tiles=int(o['clean_hits']),
                changed_pairs=int(o['changed_pairs']), restored_zeros=int(o['zero_replacements']),
                occupancy_run_B=int(o['run_bytes'])))
    return result


def budgets(windows, times, sampled, board_B, link):
    result = []
    rates = {}
    for phase in SCOPES[:-1]:
        good = [r for r in sampled if r['phase'] == phase and r['usable_event']]
        if not good:
            raise ValueError(f'no usable HIP event for {phase}')
        rates[phase] = sum(r['transfer_B'] for r in good)/sum(r['h2d_event_ns'] for r in good)
    models = table('seed_deep_ownership.csv')
    checks = {(int(r['trial']),r['engine'],r['scope']):r for r in table('seed_deep_selection.csv')
              if r['policy'] == 'two specialised + both open'}
    for b in models:
        trial, engine, scope = int(b['trial']), b['engine'], b['scope']
        group = [w for w in windows if scope == 'whole' or w['family'] == scope]
        covered = [w for w in group if w['sparse_B'] is not None]
        sample = [r for r in sampled if scope == 'whole' or r['phase'] == scope]
        n = len(group)
        suffix = sum(times[trial, engine][w['ordinal']] for w in group)/1e9
        # Keep the scalar prefix and credit half of disjoint block-only time once.
        headroom = float(b['target_s']) - float(b['measured_s']) + float(b['block_s'])/2 + suffix
        check = checks[trial,engine,scope]
        if (n != int(check['starts']) or not isclose(suffix, float(check['selected_suffix_s'])) or
                not isclose(headroom, float(check['scalar_prefix_headroom_s']))):
            raise ValueError('selected scope differs from original budget')
        sparse = sum(w['sparse_B'] for w in covered)
        compact = sum(w['compact_B'] for w in covered)
        price = sum(w['cells']*4 for w in group)
        # Rates apply only to known phase checkpoints. No arithmetic estimate for missing phases.
        raw_s, small_s = (fsum(w[key]/rates[w['family']] for w in covered)/1e9
                          for key in ('sparse_B','compact_B'))
        slack20 = headroom - suffix/20
        result.append(dict(trial=trial, engine=engine, scope=scope, crossings=n,
            checkpointed=len(covered), exclusive_suffix_s=suffix, block_credit_s=float(b['block_s'])/2,
            all_cost_s=headroom, us_per_start_instant=headroom*1e6/n,
            us_per_start_3x=(headroom-suffix/3)*1e6/n, us_per_start_20x=slack20*1e6/n,
            known_sparse_B=sparse, known_compact_B=compact, sparse_ideal_link_s=sparse/link/1e9,
            compact_ideal_link_s=compact/link/1e9, dense_one_plane_B=price,
            dense_plane_ideal_link_s=price/link/1e9, static_once_B=board_B if scope=='whole' else None,
            observed_rate_GB_s=rates.get(scope), known_sparse_s_at_sample_rate=raw_s,
            known_compact_s_at_sample_rate=small_s, slack_20x_after_known_sparse_s=slack20-raw_s,
            slack_20x_after_known_compact_s=slack20-small_s,
            sampled_upload_entries=len(sample), sampled_prepare_s=sum(r['prepare_ns'] for r in sample)/1e9,
            sampled_submit_sync_s=sum(r['submit_sync_ns'] for r in sample)/1e9))
    return result


def study():
    ref, nx, ny = source_windows()
    board_nodes = nx*ny*4
    if board_nodes > U24:
        raise ValueError('compact layout needs wider node IDs')
    identities = oracle()
    states = {r['ordinal']:r for r in reconcile(archived_lines('m4-frontier-handoff.zip',
              'checks/video-0-metal.log'), ref, nx, ny, 4)}
    lines = archived_lines('m4-pop-callbacks.zip', LOG)
    modes = list(checked_windows(lines, ref))
    callbacks = callback_counts(lines, ref)
    lines = archived_lines('m4-activation-stages.zip', LOG)
    if list(checked_windows(lines, ref)) != modes:
        raise ValueError('heuristic route differs')
    calls = observed(lines, modes)
    chosen = {c.ordinal:c for c in crossings(identities, modes, specialised_modes(), states) if c.mode in MODES}
    link = json.loads((ROOT/'studypc-current-label-link.json').read_text())['one_way_GB_s_before_protocol']
    matched = samples(chosen, states, link, (nx, ny, 4))
    clocks = {k:[suffix-nested for _,_,suffix,nested in times] for k,times in trial_clocks(identities)}
    windows = []
    for i,c in chosen.items():
        state = states.get(i)
        seen_B = flag_B = key_B = compact_B = sparse_B = None
        if state is not None:
            seen_B, flag_B, key_B = 20*c.seen, 5*c.flags_only, 8*(1+c.pending)
            sparse_B = seen_B+flag_B+key_B
            compact_B = 16 + 14*c.seen + flag_B + key_B  # generation and three counts
            if sparse_B != state['sparse_bytes'] or i not in callbacks:
                raise ValueError('missing checkpoint or callbacks')
        events = [a for a in calls[i] if a[0] >= SPLIT+1]
        windows.append(dict(ordinal=i, phase=identities[i][0], family=c.phase, net=c.net, mode=c.mode,
            cells=c.cells, remaining_pops=identities[i][1][-1]-SPLIT, seen=c.seen, flags_only=c.flags_only,
            pending=c.pending, seen_B=seen_B, flags_B=flag_B, keys_B=key_B, sparse_B=sparse_B, compact_B=compact_B,
            native_price_size_eligible=int(256 <= c.cells <= 65536),
            suffix_block_calls=sum(1 for a in events if not a[1]), suffix_fine_calls=sum(a[1] for a in events),
            marked_pops=callbacks.get(i,(None,None))[0], geometry_pops=callbacks.get(i,(None,None))[1],
            **{f'{engine}_{trial}_suffix_ns':t[i] for (trial,engine),t in clocks.items()}))
    return windows, matched, budgets(windows, clocks, matched, board_nodes*4, link)


def write(name, rows):
    with (ROOT / f'seed_deep_transfer{name}.csv').open('w', newline='') as f:
        out = csv.DictWriter(f, fieldnames=rows[0], lineterminator='\n')
        out.writeheader()
        out.writerows(rows)


if __name__ == '__main__':
    windows, matched, costs = study()
    write('_windows', windows)
    write('_samples', matched)
    write('', costs)
