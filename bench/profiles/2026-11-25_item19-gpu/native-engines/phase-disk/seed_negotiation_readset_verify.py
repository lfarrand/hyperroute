# SPDX-License-Identifier: AGPL-3.0-or-later
"""Package or verify the Mac A* negotiation occupancy read-set archive."""
import argparse
import csv
import hashlib
from io import StringIO
import json
from pathlib import Path
from tempfile import TemporaryDirectory
from zipfile import ZipFile, ZIP_LZMA

from seed_negotiation_readset import (
    ROOT,
    VALUES_ARCHIVE,
    analyze_readset,
    summarize_and_deadlines,
)

ARCHIVE = ROOT / 'mac-negotiation-readset.zip'
MEMBERS = [
    'readset.bin',
    'snapshot.tsv',
    'process.json',
    'build.json',
    'import.json',
    'before-route.json',
    'during-route.json',
    'before-import.json',
    'checks/video.ses',
    'checks/video.json',
    'checks/video.log',
]


def sha256_bytes(data):
    return hashlib.sha256(data).hexdigest()


def rows_to_csv_bytes(rows):
    buf = StringIO()
    writer = csv.DictWriter(buf, list(rows[0]), lineterminator='\n')
    writer.writeheader()
    writer.writerows(rows)
    return buf.getvalue().encode()


def pack(stage, dest=ARCHIVE):
    manifest = {}
    with ZipFile(dest, 'w', compression=ZIP_LZMA) as z:
        for name in MEMBERS:
            data = (stage / name).read_bytes()
            manifest[name] = sha256_bytes(data)
            z.writestr(name, data)
        z.writestr('archive-sha256.json', json.dumps(manifest, indent=2) + '\n')
    return sha256_bytes(dest.read_bytes())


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

        window_rows, pass_validity, audit, clocks = analyze_readset(root, VALUES_ARCHIVE, ROOT)
        horizons, deadlines, whole_win_rows = summarize_and_deadlines(window_rows, pass_validity, clocks, ROOT)
        for name, data in (
            ('seed_negotiation_readset_windows.csv', rows_to_csv_bytes(window_rows)),
            ('seed_negotiation_readset_horizons.csv', rows_to_csv_bytes(horizons)),
            ('seed_negotiation_readset_deadlines.csv', rows_to_csv_bytes(deadlines)),
            ('seed_negotiation_readset_whole_windows.csv', rows_to_csv_bytes(whole_win_rows)),
            ('seed_negotiation_readset_audit.json', (json.dumps(audit, indent=2) + '\n').encode()),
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
