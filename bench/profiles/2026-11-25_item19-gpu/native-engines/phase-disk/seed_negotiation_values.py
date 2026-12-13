# SPDX-License-Identifier: AGPL-3.0-or-later
"""Compare exact occupancy values at earlier negotiation batch boundaries against demand."""
import argparse
import csv
from collections import Counter
import hashlib
import json
from pathlib import Path
import struct
import sys
from zipfile import ZipFile

import numpy as np

ROOT = Path(__file__).resolve().parent
HORIZONS = (1, 2, 4, 8, 14)
SESSION_SHA256 = '4da8408e2ef04ce2257ec60f0d8bd2f098f00c3fe1af333f572a8114f7f1a6a7'
SCALAR_ARCHIVE = ROOT / 'studypc-window-clocks.zip'
SNAPSHOT_ARCHIVE = ROOT / 'studypc-negotiation-snapshot.zip'


def write_csv(path, rows):
    rows = list(rows)
    with path.open('w', newline='') as out:
        writer = csv.DictWriter(out, list(rows[0]), lineterminator='\n')
        writer.writeheader()
        writer.writerows(rows)


def non_time(obj):
    if isinstance(obj, dict):
        return {k: non_time(v) for k, v in obj.items() if 'seconds' not in k and not k.endswith('_ns')}
    if isinstance(obj, list):
        return [non_time(v) for v in obj]
    return obj


def load_dictionary(path):
    raw = path.read_bytes()
    if len(raw) == 0 or len(raw) % 256 != 0:
        raise ValueError(f'bad dictionary size {len(raw)}')
    n = len(raw) // 256
    tiles = np.frombuffer(raw, dtype='<u2').reshape(n, 2, 8, 8)
    if np.any(tiles[0] != 0):
        raise ValueError('dictionary entry 0 must be all zeros')
    # Verify collision-free interning across every 256-byte tile record.
    unique_count = len({raw[i:i + 256] for i in range(0, len(raw), 256)})
    if unique_count != n:
        raise ValueError(f'duplicate dictionary tiles: {n} entries, {unique_count} unique')
    return tiles


def load_values(path, expected_epochs, n_blocks, dict_size):
    raw = path.read_bytes()
    view = memoryview(raw)
    pos = 0
    end = len(raw)
    epochs = {}
    for expected in range(1, expected_epochs + 1):
        if pos + 8 > end:
            raise ValueError(f'truncated values.bin at epoch {expected}')
        epoch, count = struct.unpack_from('<II', view, pos)
        pos += 8
        if epoch != expected:
            raise ValueError(f'epoch mismatch: got {epoch}, expected {expected}')
        need = count * 20
        if pos + need > end:
            raise ValueError(f'truncated block payload at epoch {expected}')
        arr = np.frombuffer(view[pos:pos + need], dtype='<u4').reshape(count, 5)
        pos += need
        if count:
            blocks = arr[:, 0]
            if np.any(blocks >= n_blocks) or (count > 1 and np.any(blocks[1:] <= blocks[:-1])):
                raise ValueError(f'invalid block order at epoch {expected}')
            if np.any(arr[:, 1:] >= dict_size):
                raise ValueError(f'invalid dictionary code at epoch {expected}')
        epochs[epoch] = arr
    if pos != end:
        raise ValueError(f'trailing bytes in values.bin: {end - pos}')
    return epochs


def verify_stage(stage, phase):
    sys.path.insert(0, str(phase))
    from clock_modes import window_modes
    from handoff_budget import source_windows
    from mode_coverage import checked_windows
    from seed_versioned_crew_verify import session

    if session(stage / 'checks/video.ses') != SESSION_SHA256:
        raise ValueError('Mac value-capture session hash differs from canonical scalar')
    report = json.loads((stage / 'checks/video.json').read_bytes())
    with ZipFile(SCALAR_ARCHIVE) as z:
        scalar = json.loads(z.read('timings/video-1-cpu.json'))
    for key in ('board', 'connections', 'routed', 'unrouted', 'expansions', 'coarse_expansions',
                'searches', 'tracks', 'vias', 'stopped_early', 'grid'):
        if key in scalar and report.get(key) != scalar.get(key):
            raise ValueError(f'scalar report mismatch on {key}')
    for a, b in zip(report['phases'], scalar['phases'], strict=True):
        for key in ('phase', 'expansions', 'coarse_expansions', 'searches', 'repeats',
                    'batches', 'batched_nets', 'at_once_nets', 'solo_reroutes'):
            if a.get(key) != b.get(key):
                raise ValueError(f'phase mismatch on {a.get("phase")}.{key}')
    if report['work']['stamps'] != scalar['work']['stamps']:
        raise ValueError('stamp count mismatch')

    reference, nx, ny = source_windows()
    log = (stage / 'checks/video.log').read_text().splitlines()
    modes = list(checked_windows(log, reference))
    if modes != window_modes() or len(modes) != 22410:
        raise ValueError('ordered fine window trace mismatch')

    imp = json.loads((stage / 'import.json').read_bytes())
    if not (imp['kicad'] == '10.0.8' and imp['session'] == SESSION_SHA256
            and imp['new_violations'] == 0 and imp['routed_errors'] == 0
            and imp['score']['routed'] == 1347 and imp['score']['connections'] == 1458
            and imp['copper'] == dict(tracks=5371, vias=707, track_mm=27336.7)):
        raise ValueError('fresh KiCad import verification failed')

    mac_ledger = (stage / 'snapshot.tsv').read_bytes()
    with ZipFile(SNAPSHOT_ARCHIVE) as z:
        pc_ledger = z.read('snapshot.tsv')
    ledger_identical = (mac_ledger == pc_ledger)
    if not ledger_identical:
        raise ValueError('Mac snapshot.tsv differs from verified StudyPC snapshot.tsv')

    return report, imp, reference, nx, ny, modes[0]['layers'], hashlib.sha256(mac_ledger).hexdigest()


def border_cells_match(dict_tiles, code_a, code_b, bx0, by0, bx1, by1, x0, y0, x1, y1,
                       diff_mask, check_blk_nz):
    """Check whether all differing tiles only differ outside [x0..x1] x [y0..y1].

    diff_mask has shape (4, h_tiles, w_tiles) where True means code_a != code_b.
    If check_blk_nz is True, also require blk_nz_ and blk_nz_m_ on every differing border block to match.
    """
    _, ht, wt = diff_mask.shape
    # Any tile strictly inside the box covers only cells inside [x0..x1] x [y0..y1].
    # Even a perimeter tile may be fully covered if x0%8==0 etc.
    ys_full = np.ones(ht, dtype=bool)
    if y0 % 8 != 0:
        ys_full[0] = False
    if y1 % 8 != 7:
        ys_full[-1] = False
    xs_full = np.ones(wt, dtype=bool)
    if x0 % 8 != 0:
        xs_full[0] = False
    if x1 % 8 != 7:
        xs_full[-1] = False
    full_tile = ys_full[:, None] & xs_full[None, :]
    if np.any(diff_mask & full_tile[None, :, :]):
        return False

    # Every differing tile is a partial perimeter tile. Check exact cells inside [x0..x1, y0..y1].
    diff_blocks = np.argwhere(np.any(diff_mask, axis=0))
    for ty, tx in diff_blocks:
        by = by0 + int(ty)
        bx = bx0 + int(tx)
        ly0 = max(0, y0 - 8 * by)
        ly1 = min(8, y1 - 8 * by + 1)
        lx0 = max(0, x0 - 8 * bx)
        lx1 = min(8, x1 - 8 * bx + 1)
        # Check exact & margin counts on all 4 layers within the clipped box.
        for l in range(4):
            if not diff_mask[l, ty, tx]:
                continue
            ta = dict_tiles[code_a[l, ty, tx]]
            tb = dict_tiles[code_b[l, ty, tx]]
            if not np.array_equal(ta[:, ly0:ly1, lx0:lx1], tb[:, ly0:ly1, lx0:lx1]):
                return False
        if check_blk_nz:
            # Derived blk_nz_ and blk_nz_m_ depend on all 4 layers across the full 8x8 block.
            a4 = dict_tiles[code_a[:, ty, tx]]  # (4, 2, 8, 8)
            b4 = dict_tiles[code_b[:, ty, tx]]
            a_nz = int(np.count_nonzero(np.any(a4[:, 0] != 0, axis=0)))
            b_nz = int(np.count_nonzero(np.any(b4[:, 0] != 0, axis=0)))
            if a_nz != b_nz:
                return False
            a_m = int(np.count_nonzero(np.any(a4[:, 1] != 0, axis=0)))
            b_m = int(np.count_nonzero(np.any(b4[:, 1] != 0, axis=0)))
            if a_m != b_m:
                return False
    return True


def verify_private_subtraction_identity(dict_tiles, pre_src, pre_cur, post_cur):
    """Explicitly check that (pre_src - (pre_cur - post_cur)) == post_cur iff pre_src == pre_cur."""
    a = dict_tiles[pre_src].astype(np.int32)
    b = dict_tiles[pre_cur].astype(np.int32)
    c = dict_tiles[post_cur].astype(np.int32)
    delta = b - c
    if np.any(delta < 0):
        raise ValueError('rip-up delta had negative cell count')
    priv = a - delta
    if np.any(priv < 0):
        raise ValueError('private rip-up underflowed earlier snapshot')
    exact_equal = np.array_equal(priv, c)
    code_equal = np.array_equal(pre_src, pre_cur)
    if exact_equal != code_equal:
        raise ValueError('private subtraction algebraic identity violated')
    if exact_equal:
        # Also verify derived site_occ_, site_m_nz_, blk_nz_, blk_nz_m_ match.
        if not np.array_equal(priv[:, 0].max(axis=0), c[:, 0].max(axis=0)):
            raise ValueError('site_occ mismatch')
        if not np.array_equal((priv[:, 1] != 0).sum(axis=0), (c[:, 1] != 0).sum(axis=0)):
            raise ValueError('site_m_nz mismatch')


def earliest_per_horizon(valid_mask, b):
    """Given boolean valid_mask of length b (indices 0..b-1), return earliest valid batch for each horizon."""
    # For horizon h, search range is [max(0, b-h), b-1]. Default is b (current batch).
    out = {}
    valid_idx = np.flatnonzero(valid_mask)
    if valid_idx.size == 0:
        for h in HORIZONS:
            out[h] = b
        out['pass'] = b
        return out
    out['pass'] = int(valid_idx[0])
    for h in HORIZONS:
        lo = max(0, b - h)
        pos = np.searchsorted(valid_idx, lo)
        out[h] = int(valid_idx[pos]) if pos < valid_idx.size else b
    return out


def analyze_stage(stage, phase=ROOT):
    report, imp, reference, nx, ny, nl, ledger_sha = verify_stage(stage, phase)
    cols, rows = (nx + 7) // 8, (ny + 7) // 8
    n_blocks = cols * rows
    dict_tiles = load_dictionary(stage / 'dictionary.bin')
    epoch_values = load_values(stage / 'values.bin', report['work']['stamps'], n_blocks, len(dict_tiles))

    selected = {}
    with (phase / 'seed_deep_transfer_windows.csv').open() as src:
        for row in csv.DictReader(src):
            if row['family'] == 'negotiation':
                selected[int(row['ordinal'])] = row
    clocks = [k for k in next(iter(selected.values())) if k.endswith('_suffix_ns')]

    live_codes = np.zeros((nl, rows, cols), dtype=np.uint32)
    live_epoch = np.zeros((nl, rows, cols), dtype=np.int32)
    last_net_stamp = {}

    pass_id_cur = -1
    pass_start_epoch = 0
    pass_pre_codes = []   # list of (nl, rows, cols) uint32 snapshots at pre(b)
    pass_pre_epochs = []  # list of int pre(b) epochs
    pass_pre_tile_epoch = None  # live_epoch at pre(b) of current batch

    active = 0
    active_nets = []
    post_epoch = None
    epoch = 0
    ordinal = 0

    private_proof_checked = 0
    private_proof_violations = 0
    private_identity_spot_checks = 0
    non_monotonic_events = Counter()
    window_rows = []
    # Store full validity bitmasks per pass/batch/net/window for exact deadline modeling (including non-monotonic net conjunction).
    pass_validity = {}  # pass_name -> list of batches -> list of net chains -> list of dicts

    with (stage / 'snapshot.tsv').open() as ledger:
        for line in ledger:
            tag, *vals = line.split()
            v = list(map(int, vals))
            if tag == 'G':
                if v[:3] != [nx, ny, nl]:
                    raise ValueError('grid mismatch')
                reach = v[3]
            elif tag == 'B':
                seq, pid, idx, start_epoch, *nets = v
                if active or epoch != start_epoch:
                    raise ValueError('batch boundary mismatch')
                if pid != pass_id_cur:
                    pass_id_cur = pid
                    pass_start_epoch = start_epoch
                    pass_pre_codes = []
                    pass_pre_epochs = []
                    pass_validity[f'negotiate {pid + 1}'] = []
                if idx != len(pass_pre_epochs):
                    raise ValueError('batch index mismatch')
                pass_pre_codes.append(live_codes.copy())
                pass_pre_epochs.append(start_epoch)
                pass_pre_tile_epoch = live_epoch.copy()
                active = seq
                active_nets = nets
                post_epoch = None
                cur_batch_chains = {n: [] for n in nets}
                # Check private rip-up validity against every earlier same-pass batch.
                b_idx = idx
                priv_valid = np.ones(b_idx, dtype=bool)
                for b_src in range(b_idx):
                    e_src = pass_pre_epochs[b_src]
                    ok = all(last_net_stamp.get(n, 0) <= e_src for n in nets)
                    private_proof_checked += 1
                    if not ok:
                        priv_valid[b_src] = False
                        private_proof_violations += 1
            elif tag == 'S':
                serial, net, delta, batch, *ids = v
                if serial != epoch + 1 or batch != active:
                    raise ValueError('stamp mismatch')
                epoch = serial
                last_net_stamp[net] = serial
                arr = epoch_values[serial]
                # Cross-verify exact block set against snapshot.tsv's layer-tile IDs.
                plane = cols * rows
                expected_blocks = sorted({tid % plane for tid in ids})
                if arr[:, 0].tolist() != expected_blocks:
                    raise ValueError(f'values.bin block set differs from snapshot.tsv at epoch {serial}')
                if len(ids):
                    lt = np.asarray(ids, dtype=np.intp)
                    live_epoch.flat[lt] = serial
                if len(arr):
                    blocks = arr[:, 0]
                    by = blocks // cols
                    bx = blocks % cols
                    for l in range(nl):
                        live_codes[l, by, bx] = arr[:, 1 + l]
            elif tag == 'R':
                if not active or post_epoch is not None or v != [active, epoch]:
                    raise ValueError('R mismatch')
                post_epoch = epoch
            elif tag == 'E':
                if not active or post_epoch is None or v != [active, epoch]:
                    raise ValueError('E mismatch')
                pass_validity[f'negotiate {pass_id_cur + 1}'].append([cur_batch_chains[n] for n in active_nets])
                active = 0
            elif tag == 'W':
                i, e, net, batch, solo, x0, y0, x1, y1 = v
                if i != ordinal or e != epoch or batch != active:
                    raise ValueError('W mismatch')
                ordinal += 1
                if not active:
                    continue
                if solo != -1 or epoch != post_epoch:
                    raise ValueError('unexpected solo negotiation window')

                b_idx = len(pass_pre_epochs) - 1
                by0, by1 = y0 // 8, y1 // 8
                bx0, bx1 = x0 // 8, x1 // 8
                box = (slice(None), slice(by0, by1 + 1), slice(bx0, bx1 + 1))

                # 1. Stamp-based validity across 0..b_idx-1
                pre_ep_arr = np.asarray(pass_pre_epochs[:b_idx], dtype=np.int32)
                max_raw_stamp = int(live_epoch[box].max())
                max_priv_stamp = int(pass_pre_tile_epoch[box].max())
                raw_stamp_v = (pre_ep_arr >= max_raw_stamp)
                priv_stamp_v = priv_valid & (pre_ep_arr >= max_priv_stamp)

                # 2. Exact whole-tile value equality across 0..b_idx-1
                target_raw = live_codes[box]
                target_priv = pass_pre_codes[b_idx][box]

                raw_tile_v = np.zeros(b_idx, dtype=bool)
                priv_tile_v = np.zeros(b_idx, dtype=bool)
                raw_blk_v = np.zeros(b_idx, dtype=bool)
                priv_blk_v = np.zeros(b_idx, dtype=bool)
                raw_cell_v = np.zeros(b_idx, dtype=bool)
                priv_cell_v = np.zeros(b_idx, dtype=bool)

                if b_idx > 0:
                    # Fast filter: only tiles stamped after pass_start_epoch can differ across pass_pre_codes.
                    raw_touched = (live_epoch[box] > pass_start_epoch)
                    priv_touched = (pass_pre_tile_epoch[box] > pass_start_epoch)
                    # For raw, any tile stamped during batch b's rip-ups is in live_epoch > pass_start_epoch.
                    if not np.any(raw_touched):
                        raw_tile_v[:] = True
                        raw_blk_v[:] = True
                        raw_cell_v[:] = True
                    else:
                        rt_idx = np.nonzero(raw_touched)
                        t_vals = target_raw[rt_idx]
                        for b_src in range(b_idx):
                            if raw_stamp_v[b_src]:
                                raw_tile_v[b_src] = True
                                raw_blk_v[b_src] = True
                                raw_cell_v[b_src] = True
                                continue
                            snap_box = pass_pre_codes[b_src][box]
                            if np.array_equal(snap_box[rt_idx], t_vals):
                                raw_tile_v[b_src] = True
                                raw_blk_v[b_src] = True
                                raw_cell_v[b_src] = True
                            else:
                                diff_mask = (snap_box != target_raw)
                                if border_cells_match(dict_tiles, snap_box, target_raw, bx0, by0, bx1, by1,
                                                      x0, y0, x1, y1, diff_mask, check_blk_nz=False):
                                    raw_cell_v[b_src] = True
                                    if border_cells_match(dict_tiles, snap_box, target_raw, bx0, by0, bx1, by1,
                                                          x0, y0, x1, y1, diff_mask, check_blk_nz=True):
                                        raw_blk_v[b_src] = True

                    if not np.any(priv_touched):
                        priv_tile_v[:] = priv_valid
                        priv_blk_v[:] = priv_valid
                        priv_cell_v[:] = priv_valid
                    else:
                        pt_idx = np.nonzero(priv_touched)
                        tp_vals = target_priv[pt_idx]
                        for b_src in range(b_idx):
                            if not priv_valid[b_src]:
                                continue
                            if priv_stamp_v[b_src]:
                                priv_tile_v[b_src] = True
                                priv_blk_v[b_src] = True
                                priv_cell_v[b_src] = True
                                continue
                            snap_box = pass_pre_codes[b_src][box]
                            if np.array_equal(snap_box[pt_idx], tp_vals):
                                priv_tile_v[b_src] = True
                                priv_blk_v[b_src] = True
                                priv_cell_v[b_src] = True
                                if private_identity_spot_checks < 250:
                                    verify_private_subtraction_identity(dict_tiles, snap_box, target_priv, target_raw)
                                    private_identity_spot_checks += 1
                            else:
                                diff_mask = (snap_box != target_priv)
                                if border_cells_match(dict_tiles, snap_box, target_priv, bx0, by0, bx1, by1,
                                                      x0, y0, x1, y1, diff_mask, check_blk_nz=False):
                                    priv_cell_v[b_src] = True
                                    if border_cells_match(dict_tiles, snap_box, target_priv, bx0, by0, bx1, by1,
                                                          x0, y0, x1, y1, diff_mask, check_blk_nz=True):
                                        priv_blk_v[b_src] = True

                    # Sanity checks: stamp-clean => tile-value-equal => blk-equal => cell-equal
                    if not (np.all(raw_tile_v[raw_stamp_v]) and np.all(raw_blk_v[raw_tile_v]) and np.all(raw_cell_v[raw_blk_v])):
                        raise ValueError(f'raw implication violated at window {i}')
                    if not (np.all(priv_tile_v[priv_stamp_v]) and np.all(priv_blk_v[priv_tile_v]) and np.all(priv_cell_v[priv_blk_v])):
                        raise ValueError(f'private implication violated at window {i}')
                    # Track non-monotonicity (valid at earlier b_src, invalid at a later b_src < b_idx)
                    for name, arr_v in (('raw_tile', raw_tile_v), ('priv_tile', priv_tile_v),
                                        ('raw_blk', raw_blk_v), ('priv_blk', priv_blk_v),
                                        ('raw_cell', raw_cell_v), ('priv_cell', priv_cell_v)):
                        idx_t = np.flatnonzero(arr_v)
                        if idx_t.size and not np.all(arr_v[idx_t[0]:]):
                            non_monotonic_events[name] += 1

                # Also check H=0 raw (pre(b) vs post_rip(b))
                h0_raw_tile = int(np.array_equal(target_priv, target_raw))
                if h0_raw_tile:
                    h0_raw_blk = h0_raw_cell = 1
                else:
                    dm0 = (target_priv != target_raw)
                    h0_raw_cell = int(border_cells_match(dict_tiles, target_priv, target_raw, bx0, by0, bx1, by1,
                                                         x0, y0, x1, y1, dm0, check_blk_nz=False))
                    h0_raw_blk = int(h0_raw_cell and border_cells_match(dict_tiles, target_priv, target_raw, bx0, by0, bx1, by1,
                                                                        x0, y0, x1, y1, dm0, check_blk_nz=True))

                r = selected.get(i)
                rec = dict(ordinal=i, net=net, mode=r['mode'] if r else '', selected=int(r is not None),
                           pass_number=pass_id_cur + 1, batch_global=active, batch_in_pass=b_idx,
                           pre=pass_pre_epochs[b_idx], post_rip=post_epoch,
                           x0=x0, y0=y0, x1=x1, y1=y1, layer_tiles=int(target_raw.size),
                           h0_raw_tile_eq=h0_raw_tile, h0_raw_blk_eq=h0_raw_blk, h0_raw_cell_eq=h0_raw_cell)
                masks = dict(raw_stamp=raw_stamp_v, priv_stamp=priv_stamp_v,
                             raw_tile=raw_tile_v, priv_tile=priv_tile_v,
                             raw_blk=raw_blk_v, priv_blk=priv_blk_v,
                             raw_cell=raw_cell_v, priv_cell=priv_cell_v)
                for mname, arr_v in masks.items():
                    ep = earliest_per_horizon(arr_v, b_idx)
                    for h in (*HORIZONS, 'pass'):
                        rec[f'{mname}_H{h}_src'] = ep[h]
                    # Also record exact boolean validity at b_idx - h for h in (1, 2, 4, 8, 14)
                    for h in HORIZONS:
                        rec[f'{mname}_at_H{h}'] = int(arr_v[b_idx - h]) if b_idx >= h else -1
                rec.update({k: int(r[k]) if r else '' for k in clocks})
                window_rows.append(rec)
                cur_batch_chains[net].append((i, r is not None, b_idx, masks))
            else:
                raise ValueError(f'unknown tag {tag}')

    if active or ordinal != 22410 or len(window_rows) != 19225:
        raise ValueError('incomplete ledger traversal')

    audit = dict(
        ledger_sha256=ledger_sha,
        values_bin_sha256=hashlib.sha256((stage / 'values.bin').read_bytes()).hexdigest(),
        dictionary_bin_sha256=hashlib.sha256((stage / 'dictionary.bin').read_bytes()).hexdigest(),
        unique_tiles=len(dict_tiles),
        stamps=epoch,
        negotiation_windows=len(window_rows),
        selected_windows=sum(r['selected'] for r in window_rows),
        private_proof_pairs_checked=private_proof_checked,
        private_proof_violations=private_proof_violations,
        private_identity_spot_checks=private_identity_spot_checks,
        non_monotonic_windows=dict(non_monotonic_events),
        import_check=imp,
    )
    return window_rows, pass_validity, audit, clocks


def summarize_horizons(window_rows, clocks):
    """Aggregate exact counts and six-trial suffix seconds for selected windows at each horizon."""
    sel = [r for r in window_rows if r['selected']]
    metrics = ('raw_stamp', 'raw_tile', 'raw_blk', 'raw_cell',
               'priv_stamp', 'priv_tile', 'priv_blk', 'priv_cell')
    out = []
    for metric in metrics:
        for h in (*HORIZONS, 'pass'):
            early = [r for r in sel if r[f'{metric}_H{h}_src'] < r['batch_in_pass']]
            row = dict(criterion=metric, horizon=str(h), scope='any_within_horizon',
                       selected_total=len(sel), early_windows=len(early),
                       all_windows_early=sum(r[f'{metric}_H{h}_src'] < r['batch_in_pass'] for r in window_rows))
            for k in clocks:
                row[k] = sum(int(r[k]) for r in early)
            out.append(row)
        for h in HORIZONS:
            avail = [r for r in sel if r[f'{metric}_at_H{h}'] >= 0]
            exact = [r for r in avail if r[f'{metric}_at_H{h}'] == 1]
            row = dict(criterion=metric, horizon=str(h), scope='exact_distance',
                       selected_total=len(avail), early_windows=len(exact),
                       all_windows_early=sum(r[f'{metric}_at_H{h}'] == 1 for r in window_rows))
            for k in clocks:
                row[k] = sum(int(r[k]) for r in exact)
            out.append(row)
    return out


def compute_deadlines(pass_validity, phase=ROOT):
    sys.path.insert(0, str(phase))
    from seed_clock_coverage import trial_clocks
    from seed_negotiation_deadlines import earliest_finish, priced_passes, table, topology
    from seed_negotiation_issue import ordered_finish
    from window_budget import oracle

    identities = oracle()
    phases = topology(identities)
    selected = {int(r['ordinal']): r for r in table('seed_deep_transfer_windows.csv') if r['family'] == 'negotiation'}
    budgets = {(r['engine'], int(r['trial']), r['scope']): r for r in table('seed_deep_transfer.csv')}

    # Cross-check exact pass/batch/chain topology match with seed_negotiation_issue.
    for pname, group in phases.items():
        pv = pass_validity[pname]
        if len(pv) != len(group):
            raise ValueError(f'batch count mismatch in {pname}')
        for b_idx, (chains_ref, chains_val) in enumerate(zip(group, pv, strict=True)):
            got = [[w[0] for w in c] for c in chains_val]
            if got != chains_ref:
                raise ValueError(f'chain mismatch in {pname} batch {b_idx}')

    criteria = ('raw_stamp', 'raw_tile', 'raw_blk', 'raw_cell',
                'priv_stamp', 'priv_tile', 'priv_blk', 'priv_cell')
    deadline_rows = []
    with ZipFile(SCALAR_ARCHIVE) as ref:
        for (trial, engine), clocks in trial_clocks(identities):
            durations = {p['phase']: p['seconds']
                         for p in json.loads(ref.read(f'timings/video-{trial}-{engine}.json'))['phases']}
            field = f'{engine}_{trial}_suffix_ns'
            costs = {i: int(r[field]) for i, r in selected.items()}
            passes, _ = priced_passes(phases, clocks, selected, field, durations)
            master_s = sum(s for s, _ in passes) / 1e9
            phase_target = sum(durations[name] for name in phases) / 2
            all_budget = float(budgets[engine, trial, 'whole']['all_cost_s'])

            for criterion in criteria:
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
                                        # Exact non-monotonic conjunction: earliest b_src in [lo, b_idx) valid for ALL windows in chain.
                                        if b_idx > lo:
                                            conj = np.ones(b_idx - lo, dtype=bool)
                                            for _, _, _, masks in chain:
                                                conj &= masks[criterion][lo:b_idx]
                                            hits = np.flatnonzero(conj)
                                            r_net = int(lo + hits[0]) if hits.size else b_idx
                                        else:
                                            r_net = b_idx
                                        b_jobs.append([(r_net, costs[i]) for i, is_sel, _, _ in chain if is_sel])
                                    else:
                                        c_jobs = []
                                        for i, is_sel, _, masks in chain:
                                            if not is_sel:
                                                continue
                                            if b_idx > lo:
                                                hits = np.flatnonzero(masks[criterion][lo:b_idx])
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
                            deadline_rows.append(dict(
                                engine=engine, trial=trial, criterion=criterion,
                                one_snapshot_per_net=int(whole_net), max_lead_batches=str(horizon),
                                workers=workers or 'unlimited', worker_speed=speed,
                                early_windows=len(early),
                                early_suffix_s=sum(c for _, c in early) / 1e9,
                                negotiation_target_s=phase_target, negotiation_floor_s=phase_s,
                                exposed_negotiation_s=exposed,
                                whole_floor_other_instant_s=41.997 - all_budget + exposed,
                            ))
    return deadline_rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('stage', type=Path)
    parser.add_argument('--out-dir', type=Path, default=ROOT)
    args = parser.parse_args()
    window_rows, pass_validity, audit, clocks = analyze_stage(args.stage, ROOT)
    horizons = summarize_horizons(window_rows, clocks)
    deadlines = compute_deadlines(pass_validity, ROOT)

    # Cross-check stamp rows against published seed_negotiation_issue.csv!
    published = {}
    with (ROOT / 'seed_negotiation_issue.csv').open() as f:
        for r in csv.DictReader(f):
            key = (r['engine'], int(r['trial']), 'priv_stamp' if int(r['private_ripups']) else 'raw_stamp',
                   int(r['one_snapshot_per_net']), r['max_lead_batches'], r['workers'], int(r['worker_speed']))
            published[key] = r
    matched_pub = 0
    for r in deadlines:
        key = (r['engine'], r['trial'], r['criterion'], r['one_snapshot_per_net'],
               r['max_lead_batches'], str(r['workers']), r['worker_speed'])
        if key in published:
            p = published[key]
            if (r['early_windows'] != int(p['early_windows'])
                    or abs(r['negotiation_floor_s'] - float(p['negotiation_floor_s'])) > 1e-9):
                raise ValueError(f'stamp cross-check failed on {key}')
            matched_pub += 1
    audit['published_stamp_deadline_rows_matched'] = matched_pub

    write_csv(args.out_dir / 'seed_negotiation_values_windows.csv', window_rows)
    write_csv(args.out_dir / 'seed_negotiation_values_horizons.csv', horizons)
    write_csv(args.out_dir / 'seed_negotiation_values_deadlines.csv', deadlines)
    (args.out_dir / 'seed_negotiation_values_audit.json').write_text(json.dumps(audit, indent=2) + '\n')
    print(json.dumps(audit, indent=2))


if __name__ == '__main__':
    main()
