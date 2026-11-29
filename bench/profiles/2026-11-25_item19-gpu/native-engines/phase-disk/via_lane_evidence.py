# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check cross-layer via scan counts against the independent complete scalar route."""
from collections import Counter

FIELDS = ('audit mask_bytes requests scans original_visits visits shared empty reduced writes '
          'corridor no_via_or_own illegal occupied fresh').split()


def builds(log, demand, audit):
    current = [s.split('\t') for s in log.splitlines() if s.startswith('hr_via_lanes\t')]
    scalar = [list(map(int,s.split()[1:4])) for s in demand.splitlines() if s.startswith('via_square_demand ')]
    if not current or len(current) != len(scalar):
        raise ValueError('different number of via builds')
    rows = []
    for i, ((_, phase, counts), reference) in enumerate(zip(current, scalar), 1):
        r = dict(zip(FIELDS, map(int, counts.split()), strict=True))
        if r.pop('audit') != int(audit) or min(r.values()) < 0:
            raise ValueError('invalid via scan counters')
        if [r[k] for k in ('requests','scans','original_visits')] != reference:
            raise ValueError(f'original via demand differs at build {i}')
        saved = r['original_visits'] - r['visits']
        disabled = sum(r[k] for k in ('corridor','no_via_or_own','illegal','occupied'))
        if not (r['mask_bytes'] > 0 and r['mask_bytes']%2 == 0
                and r['empty'] <= r['reduced'] <= r['shared'] <= r['scans'] <= r['requests']
                and r['reduced'] <= saved <= 16*r['reduced']
                and r['fresh'] <= r['visits'] <= 16*(r['scans']-r['empty'])
                and r['writes'] <= disabled <= min(16*r['writes'],8*r['mask_bytes'],r['visits'])):
            raise ValueError(f'inconsistent lane reuse at build {i}')
        rows.append(dict(build=i,phase=phase,**r,saved=saved))
    return rows


def phase_totals(rows):
    totals = {}
    for row in rows:
        counts = totals.setdefault(row['phase'], Counter())
        counts['builds'] += 1
        counts['peak_mask_bytes'] = max(counts['peak_mask_bytes'],row['mask_bytes'])
        counts.update({k:v for k,v in row.items() if k not in ('build','phase')})
    return totals
