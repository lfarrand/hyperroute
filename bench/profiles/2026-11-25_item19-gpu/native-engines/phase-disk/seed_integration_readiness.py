# SPDX-License-Identifier: AGPL-3.0-or-later
"""Rebuild the preselection image and replay its captured first commands offline."""
import argparse
import csv
from hashlib import sha256
from itertools import product
import json
import os
from pathlib import Path
import struct
import subprocess
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch
from zipfile import ZipFile

import seed_host_handback as hand
import seed_coupled_policy_replay as cp
import seed_combined_wire as wire
from test_seed_coupled_policy import CoupledPolicyTest, fixture, PRIORITY
from seed_request_packing import decode as decode_fixed
from seed_edge_evidence import check_snapshot
from corner_batch_bound import as_csv

ROOT = Path(__file__).resolve().parent
NAME = 'seed_integration_readiness'


def digest(data):
    return sha256(data).hexdigest()


def flags(packed, coupled, handback):
    for name, value in [('HR_PACKED_RETURN', packed), ('HR_COUPLED_SEED_POLICY', coupled),
                        ('HR_HOST_HANDBACK', handback)]:
        os.environ[name] = str(value)


def build(work):
    with ZipFile(ROOT/'seed_request_packing.zip') as archive:
        for name in archive.namelist():
            if name.startswith('source/'):
                archive.extract(name, work)
    source = work/'source'
    subprocess.run(['patch', '-s', '-F', '0', '-p1', '-i', ROOT/(NAME+'.patch')],
                   cwd=source, check=True)
    actual = {f.relative_to(source).as_posix(): digest(f.read_bytes())
              for f in source.rglob('*') if f.is_file()}
    assert actual == json.loads((ROOT/(NAME+'_source.json')).read_text()), 'composed source differs'
    output = work/'build'
    subprocess.run(['cmake', '-S', source, '-B', output, '-DKR_BUILD_TESTS=OFF',
                    '-DCMAKE_BUILD_TYPE=Release', '-DHR_OWNER_FIELD=ON', '-DHR_OWNER_AUDIT=OFF'],
                   check=True)
    subprocess.run(['cmake', '--build', output, '--target', 'hyperroute', 'item39_handback_fixture',
                    '--parallel', '4'], check=True)
    for exe, file in [('sparse', 'seed_portable_return_fixture.cpp'),
                      ('kernel', 'seed_coupled_policy_kernel.cpp')]:
        subprocess.run(['clang++', '-std=c++20', '-O1', '-g', '-ffp-contract=off',
                        '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-I', source/'src',
                        ROOT/file, '-o', work/exe], check=True)
    return output/'item39_handback_fixture'


def focused(work, exe):
    folder = work/'focused'
    folder.mkdir()
    flags(1, 1, 1)
    subprocess.run([work/'sparse'], check=True)
    # Keep the original negative cases, using the composed kernel for each.
    class ComposedKernel(CoupledPolicyTest):
        @classmethod
        def setUpClass(cls):
            cls.folder = folder
            cls.exe = work/'kernel'

    names = unittest.defaultTestLoader.getTestCaseNames(ComposedKernel)
    cases = unittest.TestSuite(ComposedKernel(n) for n in names if n != 'test_all_training_and_held_windows')
    assert unittest.TextTestRunner(verbosity=2).run(cases).wasSuccessful()
    result = cp.study(work/'kernel', folder)
    assert as_csv(result) == (ROOT/'seed_coupled_policy_replay.csv').read_text()
    # The same truncated, one-key input distinguishes the kernel modes even with
    # a fixed directory. The original kernel reports empty, the coupled kernel
    # reports the unseen minimum. Both return the same one row and zero requests.
    entry, bounds = fixture([1], floor=PRIORITY+2)
    for packed, coupled, hb in product((0, 1), repeat=3):
        flags(packed, coupled, hb)
        stop, rows, _, masks = cp.run_kernel(work/'kernel', folder, entry, bounds)
        assert (stop, [r[0] for r in rows], masks) == (2 if coupled else 6, [1], [0])

    with patch.object(hand, 'build', return_value=exe):
        for packed in (0, 1):
            flags(packed, 0, 1)
            cuts = work/f'cuts-{packed}'
            cuts.mkdir()
            assert hand.csv_text(list(hand.run(cuts))) == (ROOT/'seed_host_handback.csv').read_text()
    return result


def rows(name):
    with (ROOT/name).open(newline='') as file:
        return list(csv.DictReader(file))


def check_trial(trial, exe, stem, entry, edges, trusted, probes, expected, packed, hb):
    run = subprocess.run([exe, 'seed', '1', '0'], cwd=trial, capture_output=True, text=True)
    assert run.returncode == 0, (stem, run.stderr)
    (empty, used, _, replayed, offered, h_calls, fresh, _, heap, _, via_valid) = map(int, run.stdout.split())
    read = lambda name: (trial/name).read_bytes()
    data, p, m = (read(name) for name in ('proposal.bin', 'probes.bin', 'masks.bin'))
    packet, audit, actual_wire = (read(f'{kind}-{stem}.bin') for kind in ('return', 'audit', 'wire'))
    host = read('host.bin')
    grid = hand.words(entry)
    proposal, stop = hand.words(data)[:2]
    assert (used, proposal, stop) == expected
    actual_rows = hand.decode_rows(hand.words(data)[2:])
    actual_probes = hand.probe_rows(p)
    retired = trusted[:used]
    assert actual_rows[:used] == retired and actual_probes[:used] == probes[:used]
    assert empty == int(hb and stop == 6 and not grid[27] and used == proposal)
    assert fresh == sum(r[4] for r in retired)
    assert read('keys.bin') == b''.join(struct.pack('<Q', hand.key(r)) for r in retired)
    assert replayed == sum(1 for edge in edges if edge[0] <= used)
    frontier, expanded = hand.scalar_queue(entry, retired)
    if empty:
        assert host == entry and offered == h_calls == heap == 0
        assert all(expanded(k & 0xffffffff) for k in frontier)
        frontier = []
    else:
        check_snapshot(entry, retired, host)
        assert offered == sum(r[2] for r in retired)
        assert h_calls == sum(map(len, probes[:used]))
        if used:
            assert via_valid == retired[-1][3]
    assert read('heap.bin') == struct.pack(f'<{len(frontier)}Q', *frontier)
    check_snapshot(entry, actual_rows, audit)
    if packed:
        assert packet == wire.encode_return(data, p, m, grid)
        assert wire.decode_return(packet, grid) == (data, p, m)
    else:
        assert decode_fixed(packet) == (stop, actual_rows, actual_probes, bytes(hand.words(m)))
    result = dict(stop=stop, proposed=proposal, retired=used, empty=empty, packet_bytes=len(packet),
                  packet_sha256=digest(packet), audit_sha256=digest(audit), host_sha256=digest(host))
    return (data, p, m, audit, actual_wire), packet, result


def matrix(work, exe, kernel_stats):
    policies = {int(r['window']): r for r in rows('seed_coupled_policy_windows.csv') if r['policy'] == 'selected'}
    selected = {int(r['window']): r for r in kernel_stats if r['policy'] == 'selected'}
    sparse_pins = {(r['arm'], int(r['window'])): r['packet_sha256'] for r in rows('seed_portable_return.csv')}
    records = []
    directory = work/'matrix'
    directory.mkdir()
    with (ZipFile(ROOT/'m5-seed-edge-demand.zip') as original, ZipFile(ROOT/'seed_request_packing.zip') as base,
          ZipFile(ROOT/'seed_coupled_route.zip') as live):
        edges = hand.by_window(original.read('scalar/checks/video.log').decode(), 'hr_scalar_edge')
        cases = list(csv.DictReader(original.read('entries.csv').decode().splitlines()))
        cases += [dict(r, arm='selected81', committed=r['retired']) for r in rows('seed_coupled_route_windows.csv')]
        for case in cases:
            arm, w = case['arm'], int(case['window'])
            stem = f'{w}-0'
            def capture(name):
                return live.read(name) if arm == 'selected81' else original.read(f'{arm}/{name}')

            raw = capture(f'tiles-{stem}.bin')
            archived_wire = capture(f'wire-{stem}.bin')
            bounds = list(hand.words(archived_wire)[-16:])
            trusted = hand.decode_rows(hand.words(original.read(f'scalar/patch-{stem}.oracle')))
            probes = hand.probe_rows(original.read(f'scalar/patch-{stem}.probes'))
            (directory/'geometry.bin').write_bytes(hand.packed(tuple(v for row in edges[w] for v in row)))
            for coupled in {'full': (0, 1), 'selected81': (1,), 'ring': (0,)}[arm]:
                bound = bounds.copy()
                if coupled and arm == 'full':
                    policy = policies[w]
                    keys, floor = cp.seed_queue(raw)
                    kept, _ = cp.truncate(keys, floor, int(policy['cap']))
                    seeds = [(key & cp.U32, key >> 32) for key in kept]
                    tiles = cp.predicted_tiles(*bound[:2], seeds, int(policy['tiles']), int(policy['reach']))
                    entry, bound[8] = cp.clip(raw, tiles, int(policy['cap']))
                    expected = tuple(int(selected[w][k]) for k in ('retired', 'proposed', 'stop'))
                else:
                    entry = raw
                    expected = tuple(int(case[k]) for k in ('committed', 'proposed', 'kernel_stop'))
                grid = hand.words(entry)
                ntiles = grid[15]//8
                index = 30 + 2*grid[26] + 72 + 8*grid[5] + 3*grid[25] + (2*grid[20]+1)**2
                dense_bounds = bound + [t << 8 for t in grid[index:index+ntiles]]
                (directory/'entry.bin').write_bytes(entry)
                (directory/'bounds.bin').write_bytes(hand.packed(dense_bounds))
                common = None
                for packed, hb in product((0, 1), repeat=2):
                    flags(packed, coupled, hb)
                    with TemporaryDirectory(dir=directory) as tmp:
                        trial = Path(tmp)
                        for name in ('geometry.bin', 'entry.bin', 'bounds.bin'):
                            os.link(directory/name, trial/name)
                        files, packet, result = check_trial(trial, exe, stem, entry, edges[w], trusted,
                                                           probes, expected, packed, hb)
                    if common is None:
                        common = files
                    assert common == files, (arm, w, coupled, packed, hb)
                    if arm == 'selected81' or not coupled:
                        data, p, m, audit, command = files
                        assert (data, p, audit, command) == (capture(f'tiles-{stem}.device'),
                                capture(f'probes-{stem}.bin'), capture(f'audit-{stem}.bin'), archived_wire)
                        if arm == 'selected81':
                            fixed = capture(f'return-{stem}.bin')
                            assert hand.words(m) == tuple(decode_fixed(fixed)[-1])
                            if not packed:
                                assert packet == fixed
                        else:
                            assert m == capture(f'requests-{w}.bin')
                            if packed:
                                assert result['packet_sha256'] == sparse_pins[arm, w]
                            elif arm == 'full':
                                assert packet == base.read(f'return-{stem}.bin')
                    records.append(dict(window=w, arm=arm, coupled=coupled, packed=packed, handback=hb, **result))
    return records


def check_ledger(ledger):
    """Every sampled window has the eight full-input switch settings and both other directories."""
    groups = {}
    for r in ledger:
        key = r['arm'], int(r['coupled']), int(r['packed']), int(r['handback'])
        window = int(r['window'])
        group = groups.setdefault(key, {})
        assert window not in group, (key, window)
        group[window] = r
    windows = set(groups['full', 0, 0, 0])
    assert len(windows) == 24
    expected = {(arm, c, p, h) for p, h in product((0, 1), repeat=2)
                for arm, c in [('full', 0), ('ring', 0), ('full', 1), ('selected81', 1)]}
    assert set(groups) == expected and all(set(group) == windows for group in groups.values())
    for (arm, c, p, h), group in groups.items():
        for w, r in group.items():
            other_codec = groups[arm, c, 1-p, h][w]
            control = groups[arm, c, p, 0][w]
            for field in ('stop', 'proposed', 'retired', 'audit_sha256'):
                assert r[field] == other_codec[field] == control[field], (w, field)
            assert r['host_sha256'] == other_codec['host_sha256']
            assert r['packet_sha256'] != other_codec['packet_sha256']
            assert r['packet_sha256'] == control['packet_sha256']
            complete = arm == 'full' and not c and h and w == 20316
            assert int(r['empty']) == int(complete)
            assert (r['host_sha256'] != control['host_sha256']) == bool(complete)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--replay', type=Path, metavar='NEW_DIR',
                        help='build and replay in a new directory, retaining the regenerated ledger')
    args = parser.parse_args()
    if not __debug__:
        parser.error('verification requires Python assertions')
    for name, expected in json.loads((ROOT/(NAME+'_pins.json')).read_text()).items():
        assert digest((ROOT/name).read_bytes()) == expected, name
    check_ledger(rows(NAME+'.csv'))
    print('Verified pins and all 384 stored rows across 24 windows.', flush=True)
    if args.replay:
        work = args.replay.resolve()
        work.mkdir()
        os.environ.pop('HR_COLD_SEED_RING', None)
        exe = build(work)
        records = matrix(work, exe, focused(work, exe))
        check_ledger(records)
        ledger = work/(NAME+'.csv')
        ledger.write_bytes(as_csv(records).encode())
        assert ledger.read_bytes() == (ROOT/ledger.name).read_bytes(), 'recorded matrix differs'
        print('Reproduced all 384 rows byte for byte.')


if __name__ == '__main__':
    main()
