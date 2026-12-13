# SPDX-License-Identifier: AGPL-3.0-or-later
"""Replay window 19903's two activation packets in an isolated compiled queue fixture."""
import argparse
from hashlib import sha256
import json
import math
from pathlib import Path
import struct
import subprocess
from tempfile import TemporaryDirectory
from zipfile import ZipFile

from activation_stages import observed, split_clock
from handoff_budget import reconcile, source_windows
from mode_coverage import checked_windows
from rekey_field_check import PARAMS, QUERY, REPLY, verify
from seed_clock_coverage import trial_clocks
from window_budget import oracle

HERE = Path(__file__).resolve().parent
WINDOW = 19903
WORD = struct.Struct('<Q')
U32 = struct.Struct('<I')


def compile_fixture(directory):
    exe = directory / 'fixture'
    subprocess.run(['c++', '-std=c++20', '-O2', '-ffp-contract=off', '-fno-fast-math',
                    '-Wall', '-Wextra', '-Werror', '-I', HERE.parents[4]/'src',
                    HERE/'seed_deep_rekey.cpp', '-o', exe], check=True)
    return exe


def key(priority, node):
    bits, = U32.unpack(struct.pack('<f', priority + 0.0))
    ordered = bits ^ (0xffffffff if bits >> 31 else 0x80000000)
    return (ordered << 32) | node


def fixture(exe, dims, params, queries, old_keys, expanded=()):
    directory = exe.parent
    for name, data in [('params',params), ('queries',queries),
                       ('old_keys',b''.join(WORD.pack(v) for v in old_keys)),
                       ('expanded',b''.join(U32.pack(v) for v in expanded))]:
        (directory/name).write_bytes(data)
    output = subprocess.run([exe,*map(str,dims)], cwd=directory, check=True,
                            capture_output=True, text=True)
    sizes = list(map(int, output.stdout.split()))
    return sizes, (directory/'replacements').read_bytes(), (directory/'keys').read_bytes()


def packet(exe, dims, params, queries, replies):
    count, finite = verify(params, queries, replies, *dims)
    # The capture starts at sorted unique live IDs. Old priorities have been lost.
    # Equal surrogate old priorities supply membership only. Do not report them as real.
    rows = list(QUERY.iter_unpack(queries))
    sizes, replacements, keys = fixture(exe, dims, params, queries, (key(0,r[0]) for r in rows))
    expected = bytearray()
    expected_keys = []
    for row, (h,priority) in zip(rows, REPLY.iter_unpack(replies), strict=True):
        expected.extend(U32.pack(row[0]) + REPLY.pack(h,priority))
        if math.isfinite(h):
            expected_keys.append(key(priority, row[0]))
    expected_keys.sort()
    if replacements != expected or keys != b''.join(map(WORD.pack, expected_keys)):
        raise ValueError('replacement, unique insertion order or heap order differs from Metal replies')
    if len(keys) != finite*8 or not expected_keys:
        raise ValueError('unexpected real finite count')
    p = PARAMS.unpack(params)
    squares, corners, fine = sizes
    nx, ny = dims
    square_tags, corner_samples = {}, {}
    for r in rows:
        l, x, y = r[0]//(nx*ny), r[1] >> p[17], r[2] >> p[17]
        square_tags[l,x,y] = r[5]
        for i in range(4):
            corner_samples[l,x+i%2,y+i//2] = r[6+2*i:8+2*i]
    if (squares,corners,fine) != (len(square_tags),len(corner_samples),count if p[22] else 0):
        raise ValueError('field address count differs')
    top = expected_keys[0]
    facts = dict(count=count, finite=finite, occupied_bitmap_words=len({r[0] >> 6 for r in rows}),
                 params_bytes=len(params), query_bytes=len(queries),
                 reply_bytes=len(replies), replacement_queue_bytes=len(keys), coarse_generation=p[18],
                 fine_generation=p[19], fine_active=p[22], goal_squares=squares, corners=corners,
                 fine_samples=fine, sampled_field_bytes_with_ids=8*squares+12*(corners+fine),
                 settled_corners=sum((tag & ~3) == (p[18] | 4) for _,tag in corner_samples.values()),
                 settled_fine=sum((r[-1] & ~3) == (p[19] | 4) for r in rows) if p[22] else 0,
                 goal_squares_in_generation=sum(g == p[18] for g in square_tags.values()),
                 min_key=top, min_node=top & 0xffffffff, min_priority_ties=sum(
                     k >> 32 == top >> 32 for k in expected_keys),
                 queue_sha256=sha256(keys).hexdigest(), replacements_sha256=sha256(replacements).hexdigest(),
                 input_sha256=[sha256(b).hexdigest() for b in (params,queries,replies)])
    return facts, square_tags, corner_samples, {r[0]:r[3] for r in rows}


def log(name, member):
    with ZipFile(HERE/name) as z:
        return z.read(member).decode().splitlines()


def drain_counts(modes, calls, bands, bitmaps, packets):
    # Counts repeat on nearby windows. Join chronologically, checking the independent
    # window totals against the sum of the individual bitmap rebuilds at every step.
    band_rows = iter(row for row in bands if row[-2])
    bitmap_rows = iter(enumerate(bitmaps))
    result = []
    for mode, window_calls in zip(modes, calls, strict=True):
        active = [c for c in window_calls if c[0] > 0 and c[2]]
        if not active:
            continue
        width, height, layers, _, fast, low, high, _, changes, total = next(band_rows, (0,)*10)
        if (width*height*layers, layers, fast+low+high, changes) != (
                mode['cells'], mode['layers'], mode['count'], len(active)):
            raise ValueError('priority-band window differs from activation trace')
        drained = 0
        for i in range(changes):
            index, (old, kept, unique, words, capacity) = next(bitmap_rows, (-1, (0,)*5))
            if index < 0 or not 0 <= words <= min(unique, capacity) or not unique <= kept <= old:
                raise ValueError('invalid bitmap counts')
            drained += old
            if mode['ordinal'] == WINDOW:
                if (unique, words) != (packets[i]['count'], packets[i]['occupied_bitmap_words']):
                    raise ValueError('bitmap differs from filtered field packet')
                result.append(dict(bitmap_ordinal=index, old_entries=old, unexpanded_occurrences=kept,
                                   expanded_entries_removed=old-kept, duplicate_occurrences_removed=kept-unique))
        if drained != total:
            raise ValueError('bitmap drains differ from independent window total')
    if next(bitmap_rows, None) is not None or next(band_rows, None) is not None or len(result) != 2:
        raise ValueError('unmatched rekey evidence')
    return result


def counters(path, member, marker):
    return [tuple(map(int, line.split()[1:])) for line in log(path, member) if line.startswith(marker+' ')]


def clock_parts(calls, stages, suffix, times):
    at, fine_at = (c[0] for c in calls)
    if ([(c[1],c[2]) for c in calls] != [(0,1),(1,1)] or at != 8192 or
            not at < fine_at or stages != [at, fine_at-at, 0, stages[-1]] or
            suffix != [0, fine_at-at, 0, stages[-1]] or stages[-1] <= 0):
        raise ValueError('activation boundaries differ from accepted mode counts')
    full, nested, tail, tail_nested = times
    if not (0 <= tail_nested <= tail <= full and 0 <= nested-tail_nested <= full-tail):
        raise ValueError('inconsistent clocks')
    activation = split_clock(calls, nested, tail_nested)
    if activation['mixed']:
        raise ValueError('ambiguous activation attribution')
    return dict(total_ns=full, nested_ns=nested, suffix_ns=tail, nested_suffix_ns=tail_nested,
                block_setup_ns=activation['block_only'], fine_setup_ns=activation['fine_only'],
                exclusive_pre_split_ns=full-tail-(nested-tail_nested), exclusive_suffix_ns=tail-tail_nested)


def run():
    ref, nx, ny = source_windows()
    handshake = log('m4-frontier-handoff.zip','checks/video-0-metal.log')
    state, = (s for s in reconcile(handshake,ref,nx,ny,4) if s['ordinal'] == WINDOW)
    events = log('m4-activation-stages.zip','audit/checks/video-0-metal.log')
    modes = list(checked_windows(events,ref))
    mode = modes[WINDOW]
    all_calls = observed(events,modes)
    calls = all_calls[WINDOW]
    field_log = log('m4-live-rekey-fields.zip','checks/video-0-metal.log')
    if list(checked_windows(field_log,ref))[WINDOW] != mode or not (mode['penalised'] and mode['forbid']):
        raise ValueError('field observation belongs to different window or mode')
    packets, old = [], None
    with TemporaryDirectory() as tmp, ZipFile(HERE/'m4-live-rekey-fields.zip') as fields:
        exe = compile_fixture(Path(tmp))
        for i in range(2):
            fs, sq, co, labels = packet(exe, (nx,ny), *(fields.read(f'rekey-{i}.'+ext)
                                               for ext in ('params','queries','replies')))
            stmt = f"hr_rekey_field {i} {WINDOW} {mode['net']} {mode['cells']} {fs['count']} {fs['finite']}"
            if field_log.count(stmt) != 1 or fs['fine_active'] != i:
                raise ValueError('field log or activation stage differs')
            fs['after_accepted'], _, _, fs['backward_expansions'] = calls[i]
            packets.append(fs)
            if i == 0:
                if fs['min_key'] != state['current_key'] or fs['finite'] != state['pending']+1:
                    raise ValueError('first rebuilt frontier differs from independent handoff')
                old = (sq, co, labels)
            else:
                sq0, co0, labels0 = old
                shared_labels = labels.keys() & labels0.keys()
                overlap = {}
                for name, a, b in [('goal_squares',sq0,sq), ('corners',co0,co)]:
                    common = a.keys() & b.keys()
                    if any(a[k] != b[k] for k in common):
                        raise ValueError('overlapping coarse samples changed')
                    overlap[name] = len(common)
                overlap.update(pending_ids=len(shared_labels), changed_g=sum(
                    labels[k] != labels0[k] for k in shared_labels))
    bands = counters('../indexed-search/m4-live-band-video.zip', 'checks/video-0-metal.log', 'hr_priority_band')
    bitmaps = counters('../rekey-scan/m4-bitmap-checks.zip', 'audit-checks/video-0-metal.log', 'hr_rekey_bits')
    pc_bitmaps = counters('../rekey-scan/studypc-bitmap-six-checks.zip', 'audit-checks/video-0-hip.log',
                          'hr_rekey_bits')
    if bitmaps != pc_bitmaps:
        raise ValueError('M4 and StudyPC bitmap logs differ')
    drains = drain_counts(modes, all_calls, bands, bitmaps, packets)
    clocks = []
    for (trial,engine),times in trial_clocks(oracle()):
        clocks.append(dict(trial=trial, engine=engine, **clock_parts(
            calls, mode['stages'], mode['suffix'], times[WINDOW])))
    return dict(window=WINDOW, identity=ref[WINDOW], grid=[nx,ny,4], stages=mode['stages'],
                handoff_at_8193=state, packets=packets, observed_drains=drains, overlap=overlap, clocks=clocks)


if __name__ == '__main__':
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--check', action='store_true', help='compare with the filed replay')
    args = ap.parse_args()
    report = json.dumps(run(), indent=2) + '\n'
    if args.check:
        if report != (HERE/'seed_deep_rekey.json').read_text():
            raise SystemExit('filed replay differs')
        print('both rekeys and all six clock joins match')
    else:
        print(report, end='')
