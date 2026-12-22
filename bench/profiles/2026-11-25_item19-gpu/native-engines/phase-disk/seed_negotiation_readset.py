# SPDX-License-Identifier: AGPL-3.0-or-later
"""Bound negotiation pre-issue using the exact A* occupancy read set of every window."""
import argparse
import csv
from collections import Counter
import hashlib
import json
from pathlib import Path
import struct
import sys
from tempfile import TemporaryDirectory
from zipfile import ZipFile

import numpy as np

from seed_negotiation_values import (
    HORIZONS,
    ROOT,
    SCALAR_ARCHIVE,
    SESSION_SHA256,
    SNAPSHOT_ARCHIVE,
    earliest_per_horizon,
    load_dictionary,
    load_values,
    verify_stage,
    write_csv,
)

VALUES_ARCHIVE = ROOT / 'mac-negotiation-values.zip'


def load_readsets(path, expected_count, total_tiles):
    """Parse readset.bin -> dict[ordinal] = (flags, tile_ids_u32, cell_masks_u64)."""
    raw = path.read_bytes()
    view = memoryview(raw)
    pos = 0
    end = len(raw)
    out = {}
    for _ in range(expected_count):
        if pos + 12 > end:
            raise ValueError('truncated readset.bin header')
        ordinal, flags, count = struct.unpack_from('<III', view, pos)
        pos += 12
        need = count * 12
        if pos + need > end:
            raise ValueError(f'truncated readset payload at window {ordinal}')
        if ordinal in out:
            raise ValueError(f'duplicate window ordinal {ordinal}')
        if count:
            rec = np.frombuffer(view[pos:pos + need], dtype=np.dtype([('tile', '<u4'), ('mask', '<u8')]))
            tiles = rec['tile'].copy()
            masks = rec['mask'].copy()
            if np.any(tiles >= total_tiles) or (count > 1 and np.any(tiles[1:] <= tiles[:-1])):
                raise ValueError(f'invalid tile ordering at window {ordinal}')
            if np.any(masks == 0):
                raise ValueError(f'zero cell mask at window {ordinal}')
        else:
            tiles = np.empty(0, dtype=np.uint32)
            masks = np.empty(0, dtype=np.uint64)
        pos += need
        out[ordinal] = (flags, tiles, masks)
    if pos != end:
        raise ValueError(f'trailing bytes in readset.bin: {end - pos}')
    return out


def verify_readset_inside_box(tiles, masks, cols, rows, x0, y0, x1, y1):
    """Assert every marked read cell lies inside [x0..x1] x [y0..y1]."""
    if tiles.size == 0:
        return
    plane = cols * rows
    blocks = tiles % plane
    by = blocks // cols
    bx = blocks % cols
    by0, by1 = y0 // 8, y1 // 8
    bx0, bx1 = x0 // 8, x1 // 8
    if np.any(by < by0) or np.any(by > by1) or np.any(bx < bx0) or np.any(bx > bx1):
        raise ValueError('readset tile outside read-grown bounding box')
    # Check perimeter tiles' bitmasks against exact [x0..x1, y0..y1]
    perim = np.flatnonzero((by == by0) | (by == by1) | (bx == bx0) | (bx == bx1))
    for k in perim:
        ty, tx = int(by[k]), int(bx[k])
        bm = int(masks[k])
        ly0 = max(0, y0 - 8 * ty)
        ly1 = min(8, y1 - 8 * ty + 1)
        lx0 = max(0, x0 - 8 * tx)
        lx1 = min(8, x1 - 8 * tx + 1)
        allowed = 0
        row_bits = ((1 << (lx1 - lx0)) - 1) << lx0
        for dy in range(ly0, ly1):
            allowed |= row_bits << (dy * 8)
        if bm & ~allowed:
            raise ValueError('readset cell outside [x0..x1] x [y0..y1]')


def tile_pair_diff_mask(dict_tiles, code_a, code_b, map_index):
    """Return uint64 bitmask of cells (dy*8+dx) where dict_tiles[a, map_index] != dict_tiles[b, map_index].

    map_index: 0 for count_, 1 for count_m_, None for either.
    """
    ta = dict_tiles[code_a]
    tb = dict_tiles[code_b]
    if map_index is None:
        diff = (ta[0] != tb[0]) | (ta[1] != tb[1])
    else:
        diff = (ta[map_index] != tb[map_index])
    bits = np.flatnonzero(diff.ravel())
    m = 0
    for b in bits:
        m |= 1 << int(b)
    return m


def masked_cells_equal(dict_tiles, codes_a, codes_b, masks, map_index):
    """Check whether all cells with bit=1 in masks match between codes_a and codes_b."""
    diff_pos = np.flatnonzero(codes_a != codes_b)
    for k in diff_pos:
        ca, cb = int(codes_a[k]), int(codes_b[k])
        bm = int(masks[k])
        if tile_pair_diff_mask(dict_tiles, ca, cb, map_index) & bm:
            return False
    return True


def build_exact_code_map(dict_tiles):
    """Map each (count_, count_m_) dictionary code to its count_-only canonical code."""
    seen = {}
    out = np.empty(len(dict_tiles), dtype=np.uint32)
    for i in range(len(dict_tiles)):
        key = dict_tiles[i, 0].tobytes()
        code = seen.get(key)
        if code is None:
            code = len(seen)
            seen[key] = code
        out[i] = code
    return out, len(seen)


def analyze_readset(stage, values_archive=VALUES_ARCHIVE, phase=ROOT):
    report, imp, reference, nx, ny, nl, ledger_sha = verify_stage(stage, phase)
    cols, rows = (nx + 7) // 8, (ny + 7) // 8
    plane = cols * rows
    total_tiles = nl * plane

    with TemporaryDirectory() as tmp, ZipFile(values_archive) as z:
        manifest = json.loads(z.read('archive-sha256.json'))
        for name in ('dictionary.bin', 'values.bin', 'snapshot.tsv'):
            data = z.read(name)
            if hashlib.sha256(data).hexdigest() != manifest[name]:
                raise ValueError(f'corrupt {name} in values archive')
            (Path(tmp) / name).write_bytes(data)
        if hashlib.sha256((Path(tmp) / 'snapshot.tsv').read_bytes()).hexdigest() != ledger_sha:
            raise ValueError('readset snapshot.tsv differs from values archive')
        dict_tiles = load_dictionary(Path(tmp) / 'dictionary.bin')
        epoch_values = load_values(Path(tmp) / 'values.bin', report['work']['stamps'], plane, len(dict_tiles))

    exact_map, unique_exact_tiles = build_exact_code_map(dict_tiles)
    readsets = load_readsets(stage / 'readset.bin', 19225, total_tiles)

    selected = {}
    with (phase / 'seed_deep_transfer_windows.csv').open() as src:
        for row in csv.DictReader(src):
            if row['family'] == 'negotiation':
                selected[int(row['ordinal'])] = row
    clocks = [k for k in next(iter(selected.values())) if k.endswith('_suffix_ns')]

    live_codes = np.zeros(total_tiles, dtype=np.uint32)
    live_epoch = np.zeros(total_tiles, dtype=np.int32)
    last_net_stamp = {}

    pass_id_cur = -1
    pass_start_epoch = 0
    pass_pre_codes = []
    pass_pre_epochs = []
    pass_pre_tile_epoch = None

    active = 0
    active_nets = []
    post_epoch = None
    epoch = 0
    ordinal = 0

    pass_validity = {}
    window_rows = []
    flag_counts = Counter()
    total_box_tiles = 0
    total_read_tiles = 0
    total_read_cells = 0
    selected_box_tiles = 0
    selected_read_tiles = 0
    selected_read_cells = 0

    # Bit-popcount lookup for uint64 masks via bytes
    pop_lut = np.array([bin(i).count('1') for i in range(256)], dtype=np.uint32)

    with (stage / 'snapshot.tsv').open() as ledger:
        for line in ledger:
            tag, *vals = line.split()
            v = list(map(int, vals))
            if tag == 'G':
                if v[:3] != [nx, ny, nl]:
                    raise ValueError('grid mismatch')
            elif tag == 'B':
                seq, pid, idx, start_epoch, *nets = v
                if pid != pass_id_cur:
                    pass_id_cur = pid
                    pass_start_epoch = start_epoch
                    pass_pre_codes = []
                    pass_pre_epochs = []
                    pass_validity[f'negotiate {pid + 1}'] = []
                pass_pre_codes.append(live_codes.copy())
                pass_pre_epochs.append(start_epoch)
                pass_pre_tile_epoch = live_epoch.copy()
                active = seq
                active_nets = nets
                post_epoch = None
                cur_batch_chains = {n: [] for n in nets}
                b_idx = idx
                priv_valid = np.ones(b_idx, dtype=bool)
                for b_src in range(b_idx):
                    e_src = pass_pre_epochs[b_src]
                    if not all(last_net_stamp.get(n, 0) <= e_src for n in nets):
                        priv_valid[b_src] = False
            elif tag == 'S':
                serial, net, delta, batch, *ids = v
                epoch = serial
                last_net_stamp[net] = serial
                if len(ids):
                    live_epoch[np.asarray(ids, dtype=np.intp)] = serial
                arr = epoch_values[serial]
                if len(arr):
                    blocks = arr[:, 0]
                    for l in range(nl):
                        live_codes[l * plane + blocks] = arr[:, 1 + l]
            elif tag == 'R':
                post_epoch = epoch
            elif tag == 'E':
                pass_validity[f'negotiate {pass_id_cur + 1}'].append([cur_batch_chains[n] for n in active_nets])
                active = 0
            elif tag == 'W':
                i, e, net, batch, solo, x0, y0, x1, y1 = v
                ordinal += 1
                if not active:
                    continue
                b_idx = len(pass_pre_epochs) - 1
                flags, tiles_w, masks_w = readsets[i]
                corr_on = bool(flags & 1)
                pres_pos = bool(flags & 2)
                margin_on = bool(flags & 4)
                flag_counts[(pass_id_cur + 1, corr_on, pres_pos, margin_on)] += 1
                verify_readset_inside_box(tiles_w, masks_w, cols, rows, x0, y0, x1, y1)

                by0, by1 = y0 // 8, y1 // 8
                bx0, bx1 = x0 // 8, x1 // 8
                box_layer_tiles = 4 * (by1 - by0 + 1) * (bx1 - bx0 + 1)
                n_read_tiles = int(tiles_w.size)
                n_read_cells = int(pop_lut[masks_w.view(np.uint8)].sum()) if n_read_tiles else 0
                total_box_tiles += box_layer_tiles
                total_read_tiles += n_read_tiles
                total_read_cells += n_read_cells
                r = selected.get(i)
                if r is not None:
                    selected_box_tiles += box_layer_tiles
                    selected_read_tiles += n_read_tiles
                    selected_read_cells += n_read_cells

                map_idx = 1 if margin_on else 0
                priv_read_tile_v = np.zeros(b_idx, dtype=bool)
                priv_read_tile_active_v = np.zeros(b_idx, dtype=bool)
                priv_read_cell_both_v = np.zeros(b_idx, dtype=bool)
                priv_read_cell_active_v = np.zeros(b_idx, dtype=bool)
                priv_read_cell_pres_v = np.zeros(b_idx, dtype=bool)

                if b_idx > 0:
                    target_priv = pass_pre_codes[b_idx]
                    touched_in_pass = (pass_pre_tile_epoch[tiles_w] > pass_start_epoch) if n_read_tiles else np.empty(0, dtype=bool)
                    if not np.any(touched_in_pass):
                        priv_read_tile_v[:] = priv_valid
                        priv_read_tile_active_v[:] = priv_valid
                        priv_read_cell_both_v[:] = priv_valid
                        priv_read_cell_active_v[:] = priv_valid
                    else:
                        t_sub = tiles_w[touched_in_pass]
                        m_sub = masks_w[touched_in_pass]
                        tgt_sub = target_priv[t_sub]
                        tgt_ex = exact_map[tgt_sub] if map_idx == 0 else None
                        # Vectorized whole-tile check across all b_src in 0..b_idx-1
                        snap_mat = np.vstack([pass_pre_codes[b_src][t_sub] for b_src in range(b_idx)])
                        tile_eq = np.all(snap_mat == tgt_sub[None, :], axis=1) & priv_valid
                        priv_read_tile_v[:] = tile_eq
                        priv_read_tile_active_v[:] = tile_eq
                        priv_read_cell_both_v[:] = tile_eq
                        priv_read_cell_active_v[:] = tile_eq

                        # For b_src where whole-tile (count, count_m) differed, refine to active-map tile and masked cells.
                        if map_idx == 0:
                            active_tile_eq = np.all(exact_map[snap_mat] == tgt_ex[None, :], axis=1) & priv_valid
                            priv_read_tile_active_v[:] = active_tile_eq
                            priv_read_cell_active_v[:] = active_tile_eq

                        need_both = np.flatnonzero(priv_valid & ~tile_eq)
                        for b_src in need_both:
                            row_codes = snap_mat[b_src]
                            if masked_cells_equal(dict_tiles, row_codes, tgt_sub, m_sub, None):
                                priv_read_cell_both_v[b_src] = True
                                priv_read_cell_active_v[b_src] = True
                            elif not priv_read_cell_active_v[b_src]:
                                if masked_cells_equal(dict_tiles, row_codes, tgt_sub, m_sub, map_idx):
                                    priv_read_cell_active_v[b_src] = True

                    if not pres_pos:
                        # Pass 1 (pres_ == 0): occupancy does not enter node_cost or via_check.
                        priv_read_cell_pres_v[:] = priv_valid
                    else:
                        priv_read_cell_pres_v[:] = priv_read_cell_active_v

                    if not (np.all(priv_read_tile_active_v[priv_read_tile_v])
                            and np.all(priv_read_cell_both_v[priv_read_tile_v])
                            and np.all(priv_read_cell_active_v[priv_read_cell_both_v])
                            and np.all(priv_read_cell_active_v[priv_read_tile_active_v])
                            and np.all(priv_read_cell_pres_v[priv_read_cell_active_v])):
                        raise ValueError(f'implication violated at window {i}')

                masks_dict = dict(
                    priv_read_tile=priv_read_tile_v,
                    priv_read_tile_active=priv_read_tile_active_v,
                    priv_read_cell_both=priv_read_cell_both_v,
                    priv_read_cell_active=priv_read_cell_active_v,
                    priv_read_cell_pres=priv_read_cell_pres_v,
                )
                rec = dict(ordinal=i, net=net, mode=r['mode'] if r else '', selected=int(r is not None),
                           pass_number=pass_id_cur + 1, batch_global=active, batch_in_pass=b_idx,
                           corr_on=int(corr_on), pres_pos=int(pres_pos), margin_on=int(margin_on),
                           box_layer_tiles=box_layer_tiles, read_layer_tiles=n_read_tiles, read_cells=n_read_cells)
                for mname, arr_v in masks_dict.items():
                    ep = earliest_per_horizon(arr_v, b_idx)
                    for h in (*HORIZONS, 'pass'):
                        rec[f'{mname}_H{h}_src'] = ep[h]
                    for h in HORIZONS:
                        rec[f'{mname}_at_H{h}'] = int(arr_v[b_idx - h]) if b_idx >= h else -1
                rec.update({k: int(r[k]) if r else '' for k in clocks})
                window_rows.append(rec)
                cur_batch_chains[net].append((i, r is not None, b_idx, masks_dict))

    audit = dict(
        ledger_sha256=ledger_sha,
        readset_bin_sha256=hashlib.sha256((stage / 'readset.bin').read_bytes()).hexdigest(),
        unique_exact_tiles=unique_exact_tiles,
        negotiation_windows=len(window_rows),
        selected_windows=sum(r['selected'] for r in window_rows),
        all_read_tile_fraction=total_read_tiles / total_box_tiles,
        selected_read_tile_fraction=selected_read_tiles / selected_box_tiles,
        all_read_cells=total_read_cells,
        selected_read_cells=selected_read_cells,
        flag_summary={str(k): v for k, v in sorted(flag_counts.items())},
        import_check=imp,
    )
    return window_rows, pass_validity, audit, clocks


def summarize_and_deadlines(window_rows, pass_validity, clocks, phase=ROOT):
    sys.path.insert(0, str(phase))
    from seed_clock_coverage import trial_clocks
    from seed_negotiation_deadlines import earliest_finish, priced_passes, table, topology
    from seed_negotiation_issue import ordered_finish
    from window_budget import oracle

    criteria = ('priv_read_tile', 'priv_read_tile_active', 'priv_read_cell_both',
                'priv_read_cell_active', 'priv_read_cell_pres')
    sel = [r for r in window_rows if r['selected']]
    horizons = []
    for crit in criteria:
        for h in (*HORIZONS, 'pass'):
            early = [r for r in sel if r[f'{crit}_H{h}_src'] < r['batch_in_pass']]
            row = dict(criterion=crit, horizon=str(h), scope='any_within_horizon',
                       selected_total=len(sel), early_windows=len(early),
                       all_windows_early=sum(r[f'{crit}_H{h}_src'] < r['batch_in_pass'] for r in window_rows))
            for k in clocks:
                row[k] = sum(int(r[k]) for r in early)
            horizons.append(row)
        for h in HORIZONS:
            avail = [r for r in sel if r[f'{crit}_at_H{h}'] >= 0]
            exact = [r for r in avail if r[f'{crit}_at_H{h}'] == 1]
            row = dict(criterion=crit, horizon=str(h), scope='exact_distance',
                       selected_total=len(avail), early_windows=len(exact),
                       all_windows_early=sum(r[f'{crit}_at_H{h}'] == 1 for r in window_rows))
            for k in clocks:
                row[k] = sum(int(r[k]) for r in exact)
            horizons.append(row)

    identities = oracle()
    phases = topology(identities)
    selected = {int(r['ordinal']): r for r in table('seed_deep_transfer_windows.csv') if r['family'] == 'negotiation'}
    budgets = {(r['engine'], int(r['trial']), r['scope']): r for r in table('seed_deep_transfer.csv')}

    deadlines = []
    with ZipFile(SCALAR_ARCHIVE) as ref:
        for (trial, engine), t_clocks in trial_clocks(identities):
            durations = {p['phase']: p['seconds']
                         for p in json.loads(ref.read(f'timings/video-{trial}-{engine}.json'))['phases']}
            field = f'{engine}_{trial}_suffix_ns'
            costs = {i: int(r[field]) for i, r in selected.items()}
            passes, _ = priced_passes(phases, t_clocks, selected, field, durations)
            master_s = sum(s for s, _ in passes) / 1e9
            phase_target = sum(durations[name] for name in phases) / 2
            all_budget = float(budgets[engine, trial, 'whole']['all_cost_s'])

            for crit in criteria:
                for whole_net in (False, True):
                    for horizon in (*HORIZONS, 'pass'):
                        observed = []
                        for pname in phases:
                            p_jobs = []
                            for b_idx, chains in enumerate(pass_validity[pname]):
                                lo = 0 if horizon == 'pass' else max(0, b_idx - horizon)
                                b_jobs = []
                                for chain in chains:
                                    if not chain:
                                        b_jobs.append([])
                                        continue
                                    if whole_net:
                                        if b_idx > lo:
                                            conj = np.ones(b_idx - lo, dtype=bool)
                                            for _, _, _, m in chain:
                                                conj &= m[crit][lo:b_idx]
                                            hits = np.flatnonzero(conj)
                                            r_net = int(lo + hits[0]) if hits.size else b_idx
                                        else:
                                            r_net = b_idx
                                        b_jobs.append([(r_net, costs[i]) for i, is_sel, _, _ in chain if is_sel])
                                    else:
                                        c_jobs = []
                                        for i, is_sel, _, m in chain:
                                            if not is_sel:
                                                continue
                                            if b_idx > lo:
                                                hits = np.flatnonzero(m[crit][lo:b_idx])
                                                r_win = int(lo + hits[0]) if hits.size else b_idx
                                            else:
                                                r_win = b_idx
                                            c_jobs.append((r_win, costs[i]))
                                        b_jobs.append(c_jobs)
                                p_jobs.append(b_jobs)
                            observed.append(p_jobs)
                        early = [(b - r, cost) for jobs in observed for b, chains in enumerate(jobs)
                                 for chain in chains for r, cost in chain if r < b]
                        h_unconstrained = 10**9 if horizon == 'pass' else horizon
                        for workers, speed in ((1, 1), (4, 1), (7, 1), (None, 1), (1, 3), (4, 3)):
                            floor = 0.0
                            for (serial, batches), jobs in zip(passes, observed, strict=True):
                                bound = ordered_finish([b.master_ns for b in batches], jobs, workers, speed)
                                if bound + 1e-3 < earliest_finish(batches, workers or float('inf'), h_unconstrained, speed):
                                    raise ValueError('restricted issue improved unconstrained deadline')
                                floor += max(serial, bound)
                            phase_s = floor / 1e9
                            exposed = phase_s - master_s
                            deadlines.append(dict(
                                engine=engine, trial=trial, criterion=crit,
                                one_snapshot_per_net=int(whole_net), max_lead_batches=str(horizon),
                                workers=workers or 'unlimited', worker_speed=speed,
                                early_windows=len(early),
                                early_suffix_s=sum(c for _, c in early) / 1e9,
                                negotiation_target_s=phase_target, negotiation_floor_s=phase_s,
                                exposed_negotiation_s=exposed,
                                whole_floor_other_instant_s=41.997 - all_budget + exposed,
                            ))

    # Also compute the strict whole-window (pop 0 to finish, zero non-fine overhead) critical path
    # across all 19,225 negotiation windows for unlimited 1x and 7x1x workers at H = pass.
    whole_win_rows = []
    with ZipFile(SCALAR_ARCHIVE) as ref:
        for (trial, engine), t_clocks in trial_clocks(identities):
            durations = {p['phase']: p['seconds']
                         for p in json.loads(ref.read(f'timings/video-{trial}-{engine}.json'))['phases']}
            total_neg = sum(durations[name] for name in phases)
            phase_target = total_neg / 2
            fine_total = sum(t_clocks[i][0] for group in phases.values() for b in group for ch in b for i in ch) / 1e9
            non_fine = total_neg - fine_total
            for crit in criteria:
                for workers in (7, None):
                    crit_ns = 0.0
                    early_ns = 0.0
                    blocked_ns = 0.0
                    for pname in phases:
                        p_jobs = []
                        pv = pass_validity[pname]
                        for b_idx, chains in enumerate(pv):
                            b_jobs = []
                            for chain in chains:
                                c_jobs = []
                                for i, _, _, m in chain:
                                    if b_idx > 0:
                                        hits = np.flatnonzero(m[crit][:b_idx])
                                        r_win = int(hits[0]) if hits.size else b_idx
                                    else:
                                        r_win = b_idx
                                    c_ns = t_clocks[i][0]
                                    if r_win < b_idx:
                                        early_ns += c_ns
                                    else:
                                        blocked_ns += c_ns
                                    c_jobs.append((r_win, c_ns))
                                b_jobs.append(c_jobs)
                            p_jobs.append(b_jobs)
                        crit_ns += ordered_finish([0.0] * len(pv), p_jobs, workers, 1)
                    crit_s = crit_ns / 1e9
                    whole_win_rows.append(dict(
                        engine=engine, trial=trial, criterion=crit,
                        workers=workers or 'unlimited',
                        negotiation_total_s=total_neg,
                        negotiation_target_s=phase_target,
                        all_fine_windows_s=fine_total,
                        non_fine_overhead_s=non_fine,
                        early_fine_s=early_ns / 1e9,
                        blocked_fine_s=blocked_ns / 1e9,
                        fine_critical_path_s=crit_s,
                        fine_plus_non_fine_s=crit_s + non_fine,
                    ))
    return horizons, deadlines, whole_win_rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('stage', type=Path)
    parser.add_argument('--out-dir', type=Path, default=ROOT)
    args = parser.parse_args()
    window_rows, pass_validity, audit, clocks = analyze_readset(args.stage, VALUES_ARCHIVE, ROOT)
    horizons, deadlines, whole_win_rows = summarize_and_deadlines(window_rows, pass_validity, clocks, ROOT)
    write_csv(args.out_dir / 'seed_negotiation_readset_windows.csv', window_rows)
    write_csv(args.out_dir / 'seed_negotiation_readset_horizons.csv', horizons)
    write_csv(args.out_dir / 'seed_negotiation_readset_deadlines.csv', deadlines)
    write_csv(args.out_dir / 'seed_negotiation_readset_whole_windows.csv', whole_win_rows)
    (args.out_dir / 'seed_negotiation_readset_audit.json').write_text(json.dumps(audit, indent=2) + '\n')
    print(json.dumps(audit, indent=2))


if __name__ == '__main__':
    main()
