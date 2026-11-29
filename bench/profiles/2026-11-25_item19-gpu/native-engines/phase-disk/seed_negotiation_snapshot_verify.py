# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reopen the StudyPC archive, compare the scalar route and reproduce both footprint tables."""
import argparse
import hashlib
import io
import json
from pathlib import Path
import tarfile
import tempfile
from zipfile import ZipFile

from seed_negotiation_snapshot_patch import patch
from seed_goal_handback_verify import ordered
from seed_request_packing import logical_report
from seed_negotiation_snapshot import analyze, write_csv

ROOT = Path(__file__).resolve().parent
RAW = 'checks/video-0-hip'


def digest(data):
    return hashlib.sha256(data).hexdigest()


def check(condition, label):
    if not condition:
        raise ValueError(label)


def copper(data):
    return b''.join(line for line in data.splitlines(keepends=True)
                    if not line.lstrip().startswith((b'(session ', b'(base_design ')))


def verify(stage):
    read = lambda name: (stage / name).read_bytes()
    pins = json.loads(read('download-pins.json'))
    remote_only = {'image/amd_comgr.dll', 'image/amdhip64_7.dll', 'image/hr_gpu_hip.dll'}
    image = {p['Path'].replace('\\', '/').rsplit('/', 1)[1]:p['Hash'].lower()
             for p in json.loads(read('image-pins.json'))}
    for name, sha in pins.items():
        if name in remote_only:
            check(image[name.split('/')[-1]] == sha, name)
        else:
            check(digest(read(name)) == sha, name)
    with tarfile.open(fileobj=io.BytesIO(read('candidate.tar.gz'))) as payload:
        get = lambda name: payload.extractfile(name).read()
        check(get('source-pins.json') == read('source-pins.json'), 'payload pins')
        for p in json.loads(read('source-pins.json')):
            if not p['Path'].startswith('../'):
                check(digest(get(p['Path'])) == p['Hash'].lower(), p['Path'])
        scalar_import = json.loads(get('capture/scalar.json'))
        check(get('patch.py') == (ROOT / 'seed_negotiation_snapshot_patch.py').read_bytes(), 'patch script')
        with ZipFile(ROOT/'studypc-seed-edge-demand.zip') as prev, tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp)
            with tarfile.open(fileobj=io.BytesIO(prev.read('candidate.tar.gz'))) as base:
                for member in base:
                    if member.isfile() and member.name.startswith('source/'):
                        dest = src / member.name
                        dest.parent.mkdir(parents=True, exist_ok=True)
                        dest.write_bytes(base.extractfile(member).read())
            patch(src/'source')
            for f in (src/'source').rglob('*'):
                if f.is_file():
                    check(f.read_bytes() == get(f.relative_to(src).as_posix()), f.name)
    check(json.loads(read('import.json')) == dict(board=scalar_import, kicad='10.0.8', host='StudyPC'),
          'fresh KiCad import')
    preflight = json.loads(read('preflight.jsonl').splitlines()[-1])
    check(preflight['host'] == 'STUDYPC' and preflight['cpu'] == 32 and
          not preflight['exists'] and not preflight['state']['jobs'], 'clear preflight')
    owner = json.loads(read('owner.json'))['pid']
    guards = list(map(json.loads, read('guard.jsonl').splitlines()))
    check(len(guards) >= 3 and all(g['alive'] and g['owner'] == owner and
                                    all(j['owned'] for j in g['jobs']) for g in (guards[0], *guards[-2:])),
          'pre-build, pre-route and pre-import guards')
    samples = [json.loads(read('process-samples.jsonl').splitlines()[0])]
    samples.extend(s['state'] for s in map(json.loads, read('status-samples.jsonl').splitlines()))
    check(all(s['alive'] and s['owner'] == owner and all(j['owned'] for j in s['jobs']) and
              sum(j['name'] == 'hyperroute.exe' for j in s['jobs']) == 1 for s in samples),
          'observed process ancestry')
    closed = json.loads(read('closed-state.json'))
    check(closed['owner'] == owner and not closed['alive'] and not closed['jobs'], 'host released')
    report = json.loads(read(RAW+'.json'))
    ses = read(RAW+'.ses')
    check(digest(copper(ses)) == scalar_import['session'], 'scalar session')
    check(report['workers'] == 1 and report['large_pages']['status'] == 'ok', 'route settings')
    journal, = map(json.loads, read('checks/runs.jsonl').splitlines())
    settings = json.loads(read('checks/settings.json'))
    check(settings['router'] == image['hyperroute.exe'] and settings['module'] == image['hr_gpu_hip.dll'],
          'recorded image')
    log = read(RAW+'.log').decode()
    check('HyperRoute GPU hip on AMD Radeon RX 9070 XT' in log and
          'hr_prefix_device AMD Radeon RX 9070 XT gfx1201' in log and journal['device_opened'] and
          journal['consumed'] > 0 and journal['dsn_sha256'] == scalar_import['dsn_sha256'], 'physical device')
    with ZipFile(ROOT/'seed_coupled_route.zip') as scalar, ZipFile(ROOT/'studypc-seed-edge-demand.zip') as hip:
        check(logical_report(report) == logical_report(json.loads(scalar.read('original/video-1-cpu.json'))) ==
              logical_report(json.loads(hip.read(RAW+'.json'))), 'complete logical report')
        check(ses == hip.read(RAW+'.ses') and copper(ses) == copper(scalar.read('original/video-1-cpu.ses')),
              'scalar or previous HIP session')
        reference = json.loads(hip.read('checks/runs.jsonl'))
        # The asynchronous native price worker can consume different batches with identical routing work.
        check(journal.keys() == reference.keys() and
              all(journal[k] == reference[k] for k in reference if k not in ('batches', 'consumed')), 'control journal')
        check(f"native GPU prices {journal['batches']} batches, {journal['consumed']} consumed" in log,
              'native dispatch journal')
        check(ordered(log) == ordered(hip.read(RAW+'.log').decode()), 'ordered work')
        check(json.loads(read('process.json'))['command'][1:] ==
              json.loads(hip.read('process.json'))['command'][1:], 'control arguments')
        for n in hip.namelist():
            if n.startswith(('requests-', 'tiles-', 'wire-', 'audit-', 'probes-')):
                check(read(n) == hip.read(n), n)
    check(read('work.log').decode().splitlines()[-1].strip() == 'Snapshot diagnostic and import complete',
          'completion')
    return analyze(stage, ROOT)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('archive', nargs='?', type=Path, default=ROOT/'studypc-negotiation-snapshot.zip')
    args = parser.parse_args()
    with ZipFile(args.archive) as archive, tempfile.TemporaryDirectory() as tmp:
        stage = Path(tmp)
        pins = json.loads(archive.read('archive-sha256.json'))
        check(sorted(archive.namelist()) == sorted([*pins, 'archive-sha256.json']), 'archive membership')
        for name, pin in pins.items():
            check(digest(archive.read(name)) == pin, name)
        archive.extractall(stage)
        rows, groups, audit = verify(stage)
        for key, data in (('windows', rows), ('horizons', groups)):
            dest = stage / (key+'.csv')
            write_csv(dest, data)
            check(dest.read_bytes() == (ROOT / f'seed_negotiation_snapshot_{key}.csv').read_bytes(), key)
        check(audit == json.loads((ROOT/'seed_negotiation_snapshot_counts.json').read_bytes()), 'counts')
        print(json.dumps(audit, sort_keys=True))


if __name__ == '__main__':
    main()
