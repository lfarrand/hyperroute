# SPDX-License-Identifier: AGPL-3.0-or-later
"""Cross-check the 16-bin scan-length histogram of each build against its independent demand trace."""
from pathlib import Path
from zipfile import ZipFile
import argparse
import json


def summarize(log, reference):
    rows = [list(map(int, line.split()[1:])) for line in log.splitlines()
            if line.startswith('unit_mask_opportunity ')]
    previous = [list(map(int, line.split()[1:])) for line in reference.splitlines()
                if line.startswith('hr_square_demand ')]
    if not rows or len(rows) != len(previous):
        raise ValueError('different number of coarse builds')
    histogram = [0] * 16
    requests = scans = eligible = visited = 0
    for index, (r, old) in enumerate(zip(rows, previous), 1):
        if len(r) != 19 or len(old) != 10 or min(r) < 0:
            raise ValueError(f'invalid build record {index}')
        n, scanned, units, *bins = r
        if (n, scanned, units) != (old[4], old[6], old[9] if old[1] else 0):
            raise ValueError(f'scalar search work differs in build {index}')
        if sum(bins) > units or sum(j*v for j, v in enumerate(bins, 1)) > old[8]:
            raise ValueError(f'inconsistent cell-visit counts in build {index}')
        histogram = [a+b for a, b in zip(histogram, bins)]
        requests += n
        scans += scanned
        eligible += units
        visited += old[8]
    return dict(builds=len(rows), requests=requests, scans=scans, eligible_unit=eligible,
                original_visits=visited, certified_scans=sum(histogram),
                visits_in_certified_scans=sum(j*v for j, v in enumerate(histogram, 1)),
                scan_counts_by_visits_1_to_16=histogram)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('log', type=Path)
    p.add_argument('demand_archive', type=Path)
    args = p.parse_args()
    with ZipFile(args.demand_archive) as z:
        reference = z.read('video-0-metal.log').decode()
    print(json.dumps(summarize(args.log.read_text(), reference), indent=2))
