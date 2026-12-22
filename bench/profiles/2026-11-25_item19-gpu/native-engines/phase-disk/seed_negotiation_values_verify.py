# SPDX-License-Identifier: AGPL-3.0-or-later
"""Package or verify the Mac negotiation occupancy-value capture archive."""
import argparse
import csv
import hashlib
from io import StringIO
import json
from pathlib import Path
from tempfile import TemporaryDirectory
from zipfile import ZipFile, ZIP_LZMA

from seed_negotiation_values import (
    ROOT,
    analyze_stage,
    compute_deadlines,
    summarize_horizons,
)

ARCHIVE = ROOT / 'mac-negotiation-values.zip'
MEMBERS = [
    'dictionary.bin',
    'values.bin',
    'snapshot.tsv',
    'process.json',
    'build.json',
    'import.json',
    'before-route.json',
    'during-route.json',
    'before-import.json',
    'journal-review.json',
    'checks/video.ses',
    'checks/video.json',
    'checks/video.log',
]


def sha256_bytes(data):
    return hashlib.sha256(data).hexdigest()


def pack(stage, dest=ARCHIVE):
    manifest = {}
    with ZipFile(dest, 'w', compression=ZIP_LZMA) as z:
        for name in MEMBERS:
            data = (stage / name).read_bytes()
            manifest[name] = sha256_bytes(data)
            z.writestr(name, data)
        z.writestr('archive-sha256.json', json.dumps(manifest, indent=2) + '\n')
    return sha256_bytes(dest.read_bytes())


def rows_to_csv_bytes(rows):
    buf = StringIO()
    writer = csv.DictWriter(buf, list(rows[0]), lineterminator='\n')
    writer.writeheader()
    writer.writerows(rows)
    return buf.getvalue().encode()


def verify(archive=ARCHIVE):
    with TemporaryDirectory() as tmp, ZipFile(archive) as z:
        expected = set(MEMBERS) | {'archive-sha256.json'}
        if set(z.namelist()) != expected:
            raise ValueError('unexpected archive membership')
        manifest = json.loads(z.read('archive-sha256.json'))
        if set(manifest) != set(MEMBERS):
            raise ValueError('unexpected manifest keys')
        root = Path(tmp)
        for name in MEMBERS:
            data = z.read(name)
            if sha256_bytes(data) != manifest[name]:
                raise ValueError(f'corrupt archive member {name}')
            dest = root / name
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes(data)

        window_rows, pass_validity, audit, clocks = analyze_stage(root, ROOT)
        horizons = summarize_horizons(window_rows, clocks)
        deadlines = compute_deadlines(pass_validity, ROOT)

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

        for name, data in (
            ('seed_negotiation_values_windows.csv', rows_to_csv_bytes(window_rows)),
            ('seed_negotiation_values_horizons.csv', rows_to_csv_bytes(horizons)),
            ('seed_negotiation_values_deadlines.csv', rows_to_csv_bytes(deadlines)),
            ('seed_negotiation_values_audit.json', (json.dumps(audit, indent=2) + '\n').encode()),
        ):
            if (ROOT / name).read_bytes() != data:
                raise ValueError(f'published {name} differs from regenerated archive output')
        return dict(archive_sha256=sha256_bytes(archive.read_bytes()), audit=audit)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--pack', type=Path, default=None)
    parser.add_argument('--archive', type=Path, default=ARCHIVE)
    args = parser.parse_args()
    if args.pack is not None:
        sha = pack(args.pack, args.archive)
        print(json.dumps(dict(packed=str(args.archive), sha256=sha, bytes=args.archive.stat().st_size), indent=2))
    else:
        res = verify(args.archive)
        print(json.dumps(res, indent=2))
