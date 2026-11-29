# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reopen the CPU and gfx1201 checkpoint replays and reproduce their eight clock records."""
import argparse
import csv
from datetime import datetime
from hashlib import sha256
from io import BytesIO
import json
from pathlib import Path, PureWindowsPath
import sys
from tempfile import TemporaryDirectory
from zipfile import ZipFile

from seed_adaptive_resident_pack import source
from seed_adaptive_resident_verify import verify

ROOT = Path(__file__).resolve().parent
SEQUENCE = ('cpu-audit', 'hip-audit', 'r1-hip', 'r1-cpu', 'r2-cpu', 'r2-hip', 'r3-hip', 'r3-cpu')
STAGES = ('input_prepare_ns', 'allocate_upload_ready_ns', 'dispatch_and_polls_ns', 'result_return_ns',
          'exit_write_ns', 'audit_ns', 'state_write_ns')


def require(test, message):
    if not test:
        raise ValueError(message)


def host_observations(interval, samples, owner):
    """Distinguish a sampled resident process from its surrounding launcher interval."""
    start, end = (datetime.fromisoformat(interval[k]) for k in ('start', 'end'))
    require(start < end, 'invalid trial interval')
    resident = 'resident-' + interval['arm'] + '.exe'
    active = overlap = foreign = 0
    for sample in samples:
        if 'jobs' not in sample or not start <= datetime.fromisoformat(sample['utc']) <= end:
            continue
        require(sample['alive'] and sample['owner'] == owner, 'changed owner during trial')
        jobs = sample['jobs']
        for job in jobs:
            require(job['owned'] == (owner in job['ancestry']), 'inconsistent ancestry')
        running = any(job['owned'] and job['name'].lower() == resident for job in jobs)
        competitor = any(not job['owned'] for job in jobs)
        active += running
        overlap += running and competitor
        foreign += competitor
    return dict(owned_polls=active, overlap_polls=overlap, foreign_interval_polls=foreign)


def trials(archive):
    capture = ROOT / 'seed_adaptive_crossing.zip'
    reference = json.loads((ROOT / 'seed_adaptive_resident.json').read_bytes())
    require(sha256(capture.read_bytes()).hexdigest() == reference['capture_sha256'], 'changed source capture')
    with ZipFile(archive) as run, TemporaryDirectory() as directory, source(capture) as scalar:
        files = json.loads(run.read('archive-sha256.json'))
        require(sorted(run.namelist()) == sorted([*files, 'archive-sha256.json']), 'archive contents differ')
        for name, digest in files.items():
            require(sha256(run.read(name)).hexdigest() == digest, f'archive hash differs for {name}')
        require(files['payload.zip'] == '544d2c071936bf15a58de016dd32447acc2632b187919529fbb5f90b734a7130',
                'different physical trial payload')
        device_listing = [line.split() for line in run.read('device-selection.txt').decode().splitlines()]
        require(device_listing == [['device#', '0'], ['Name:', 'AMD', 'Radeon', 'RX', '9070', 'XT'],
                                   ['gcnArchName:', 'gfx1201']], 'adapter visibility')
        cpu = json.loads(run.read('cpu.json'))
        require(cpu['NumberOfCores'] == 16 and cpu['NumberOfLogicalProcessors'] == 32 and
                '9950X3D2' in cpu['Name'], 'different StudyPC processor')
        with ZipFile(BytesIO(run.read('payload.zip'))) as kit:
            require(json.loads(kit.read('input-pins.json')) == json.loads(run.read('input-pins.json')), 'input pins')
            for entry in json.loads(kit.read('input-pins.json')):
                require(sha256(kit.read(entry['name'])).hexdigest() == entry['sha256'], entry['name'])
            for name, pin in reference['input']['files'].items():
                require(sha256(kit.read('input/' + name)).hexdigest() == pin['sha256'], name)
            for name in ('seed_adaptive_resident.cpp', 'seed_adaptive_resident.hpp', 'seed_adaptive_resident_launch.py'):
                require(kit.read(name) == (ROOT / name).read_bytes(), f'changed source {name}')
            sequence = json.loads(kit.read('sequence.json'))
            expected = json.loads(kit.read('expected.json'))
        require(tuple(row['name'] for row in sequence) == SEQUENCE, 'interleaving changed')
        require(expected['files'] == {n: row['sha256'] for n, row in reference['host_audit']['controls'].items()},
                'independent output pins differ')
        intervals = [json.loads(line) for line in run.read('intervals.jsonl').splitlines()]
        require(tuple(row['name'] for row in intervals) == SEQUENCE and
                all(a['end'] <= b['start'] for a, b in zip(intervals, intervals[1:])), 'trial intervals differ')
        samples = [json.loads(line) for line in run.read('host-samples.jsonl').splitlines()]
        owner = json.loads(run.read('owner.json'))['pid']
        images = set()
        for entry in json.loads(run.read('build-pins.json')):
            image = PureWindowsPath(entry['Path']).name
            if image.startswith('resident-'):
                require(files[image] == entry['Hash'].lower(), f'changed image {image}')
                images.add(image)
        require(images == {'resident-cpu.exe', 'resident-hip.exe'}, 'missing executable pin')
        for item, interval in zip(sequence, intervals, strict=True):
            name, arm, audit = (item[k] for k in ('name', 'arm', 'audit'))
            require(audit == name.endswith('-audit') and arm in name.split('-'), f'wrong controls at {name}')
            require(interval['arm'] == arm, f'wrong interval arm at {name}')
            def read(file):
                return run.read(name + '/' + file)
            state, clocks, process = (json.loads(read(n)) for n in ('state.json', 'clocks.json', 'process.json'))
            baseline = reference['host_audit']['state'] if audit else reference['host_no_audit']
            require(state == baseline, f'search output at {name}')
            require(state['quota'] == 1024 and state['status_poll_bytes'] == state['dispatches'] * 4, name)
            require(state['dispatches'] == (1404 if audit else 1319), f'dispatch count at {name}')
            expected_device = 'AMD Radeon RX 9070 XT' if arm == 'hip' else 'host'
            require(clocks['device'] == expected_device and (arm == 'cpu' or
                    clocks['gcnArchName'].split(':')[0] == 'gfx1201'), f'device at {name}')
            require(PureWindowsPath(process['command'][0]).name == f'resident-{arm}.exe'
                    and process['command'][1:] == ['input', name, '1024'] + (['--audit'] if audit else [])
                    and process['returncode'] == 0, f'process at {name}')
            require(all(clocks[k] >= 0 for k in STAGES) and clocks['dispatch_and_polls_ns'] > 0
                    and process['process_ns'] >= clocks['main_through_results_ns'] > 0, f'clocks at {name}')
            require(abs(sum(clocks[k] for k in STAGES) - clocks['main_through_results_ns']) <= len(STAGES)
                    and abs(clocks['input_through_ready_ns'] - sum(clocks[k] for k in STAGES[:2])) <= 2,
                    f'clock boundaries at {name}')
            require(sha256(read('exit')).hexdigest() == expected['files']['exit'], f'exit in {name}')
            if audit:
                out = Path(directory) / name
                out.mkdir()
                for member in (*expected['files'], 'state.json'):
                    (out / member).write_bytes(read(member))
                require(verify(scalar, out)['ok'], f'independent scalar replay at {name}')
            yield dict(trial=name, arm=arm, audit=int(audit), **clocks, process_ns=process['process_ns'],
                       dispatches=state['dispatches'], initial_upload_bytes=state['initial_buffer_upload_bytes'],
                       path_return_bytes=state['path_return_bytes'], audit_readback_bytes=state['audit_readback_bytes'],
                       **host_observations(interval, samples, owner))


def budget_comparison(rows):
    """Charge just this selected suffix against each entire serial execution budget."""
    with (ROOT / 'seed_deep_transfer_windows.csv').open(newline='') as stream:
        window, = [r for r in csv.DictReader(stream) if r['ordinal'] == '19903']
    require(window['family'] == 'second chance' and window['mode'] == 'penalised forbid',
            'window does not belong to the selected second-chance suffixes')
    timings = [row for row in rows if row['arm'] == 'hip' and not row['audit']]
    require(len(timings) == 3, 'missing unaudited device trial')
    fastest = min(row['dispatch_and_polls_ns'] for row in timings) / 1e9
    with (ROOT / 'seed_deep_transfer.csv').open(newline='') as stream:
        for ref in csv.DictReader(stream):
            if ref['scope'] not in ('whole', 'second chance'):
                continue
            allowance = float(ref['all_cost_s'])
            key = f"{ref['engine']}_{ref['trial']}_suffix_ns"
            yield dict(reference=ref['engine'], trial=ref['trial'], scope=ref['scope'],
                       selected_crossings=ref['crossings'], scalar_19903_suffix_s=int(window[key]) / 1e9,
                       all_selected_allowance_s=allowance, one_window_dispatch_s=fastest,
                       one_window_minus_all_allowance_s=fastest - allowance)


if __name__ == '__main__':
    args = argparse.ArgumentParser(description=__doc__)
    args.add_argument('archive', type=Path)
    args.add_argument('--budgets', action='store_true', help='compare the fastest HIP dispatch with all six budgets')
    options = args.parse_args()
    rows = list(trials(options.archive))
    if options.budgets:
        rows = list(budget_comparison(rows))
    writer = csv.DictWriter(sys.stdout, fieldnames=rows[0], lineterminator='\n')
    writer.writeheader()
    writer.writerows(rows)
