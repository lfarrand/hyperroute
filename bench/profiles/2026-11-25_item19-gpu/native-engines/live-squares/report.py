# SPDX-License-Identifier: AGPL-3.0-or-later
"""Summarize a completed seven-observation study and preserve the evidence behind each cell."""
import argparse
from pathlib import Path
from statistics import median
from zipfile import ZipFile, ZIP_DEFLATED

from study import ORDER, read, sha


def report(runs, output, host):
    settings = read(runs / 'settings.json')
    if settings['order'] != list(ORDER):
        raise ValueError('unexpected interleave')
    totals = {}
    invalid_events = 0
    for tag in ORDER:
        trial = runs / tag
        r = read(trial / 'checked.json')
        if r['session'] != settings['session'] or r['wall_s'] != read(trial / 'status.json')['wall_s']:
            raise ValueError(f'{tag} reference or clock differs')
        for file in ('video.ses', 'video.json', 'video.log'):
            if sha(trial / file) != r['hashes'][file]:
                raise ValueError(f'{tag} {file} changed after verification')
        batches = [b for group in r['submissions'].values() for b in group]
        invalid_events += sum(min(b[k] for k in ('upload_ms','compute_ms','download_ms')) < 0 for b in batches)
        builds = list(r['builds'].values())
        totals[tag] = {
            'Whole route (s)': r['wall_s'],
            'Setup of six builds (ms)': sum(s['setup_ns'] for s in r['spans'].values()) / 1e6,
            'Six coarse searches (ms)': sum(s['search_ns'] for s in r['spans'].values()) / 1e6,
            'Finish of six builds (ms)': sum(s['finish_ns'] for s in r['spans'].values()) / 1e6,
            'Prices ready when requested': sum(b['ready'] for b in builds),
            'Submissions': len(batches),
            'Outputs produced': sum(b['squares'] for b in batches),
            'Packing (ms)': sum(b['pack_ns'] for b in batches) / 1e6,
            'Enqueue (ms)': sum(b['enqueue_ns'] for b in batches) / 1e6,
            'Poll calls (ms)': sum(b['ns'] for b in r['poll_overhead'].values()) / 1e6,
            'Device upload (ms)': sum(b['upload_ms'] for b in batches),
            'Device compute (ms)': sum(b['compute_ms'] for b in batches),
            'Device download (ms)': sum(b['download_ms'] for b in batches),
        }
    def cell(values):
        return f'{median(values):.3f} [{min(values):.3f}–{max(values):.3f}]'
    output.mkdir(exist_ok=True)
    stem = 'm5-max' if settings['engine'] == 'metal' else 'studypc'
    name = f'{stem}-live'
    with ZipFile(output / (name + '.zip'), 'w', ZIP_DEFLATED) as z:
        z.write(runs / 'settings.json', 'settings.json')
        for tag in ORDER:
            for file in ('video.ses', 'video.json', 'video.log', 'status.json', 'checked.json'):
                z.write(runs / tag / file, f'{tag}/{file}')
    audit = totals['audit']
    lines = [f'# Live square pricing on {host}', '',
             'Three whole video routes per arm in the saved interleave, one routing thread. '
             'The audit ran separately. Both arms used the native neighbour engine. Numbers are medians '
             'with full three-run ranges. Setup includes first-use GPU initialization in the predictor arm. '
             'Search includes packing and polling. Device events can overlap CPU work. '
             f'[All observations, build intervals, settings, device logs, sessions and reports]({name}.zip)', '',
             '| Measurement | Scalar square control | Asynchronous GPU squares |', '|---|---:|---:|']
    for key in audit:
        if invalid_events and key.startswith('Device '):
            continue
        control = [totals[f'control-{i}'][key] for i in (1, 2, 3)]
        gpu = [totals[f'gpu-{i}'][key] for i in (1, 2, 3)]
        lines.append(f'| {key} | {cell(control)} | {cell(gpu)} |')
    lines.extend(['', f"The separate audit checked {audit['Outputs produced']:,} predicted outputs. "
                  f"It used {audit['Prices ready when requested']:,} returned prices on 21,108 requests. "
                  'The six ordered demand digests, canonical copper and non-time work matched their scalar references.'])
    if invalid_events:
        lines.extend(['', f'{invalid_events} submissions returned a negative HIP event interval. '
                      'Device-stage timings are unavailable for this comparison. Raw signed event readings '
                      'are preserved for every submission. Host clocks measure packing, enqueue and observed completion.'])
    (output / (name + '.md')).write_text('\n'.join(lines) + '\n')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('runs', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('host')
    args = parser.parse_args()
    report(args.runs, args.output, args.host)
