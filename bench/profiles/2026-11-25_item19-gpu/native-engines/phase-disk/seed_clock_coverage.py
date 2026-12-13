# SPDX-License-Identifier: AGPL-3.0-or-later
"""Join first-seed work to the original StudyPC video clock intervals."""
import csv
from collections import Counter, defaultdict
from dataclasses import dataclass
import hashlib
import json
from pathlib import Path
from zipfile import ZipFile

from clock_modes import window_modes
from direct_refill_evidence import ledger
from placement_cost import entry_choices
from seed_edge_evidence import study as verify_proposals
from window_budget import oracle, reconcile

ROOT = Path(__file__).resolve().parent
PHASES = ('negotiation', 'second chance')
ARMS = ('full', 'ring')
CAP = 480
FEATURES = ('seed_keys', 'centers', 'prior_pops')


def eligible_pool(identities, modes):
    """Only an earlier window may supply the estimate of this window's length."""
    exact, last_net = {}, {}
    pool = defaultdict(list)
    for i, ((phase, key), (family, choices), mode) in enumerate(zip(
            identities, entry_choices(identities), modes, strict=True)):
        if (mode['ordinal'], mode['phase'], mode['net'], mode['count']) != (i, phase, key[0], key[-1]):
            raise ValueError('mode identity differs')
        bounds_key, net_key = (family, *key[:-1]), (family, key[0])
        previous = exact.get(bounds_key, last_net.get(net_key, 0))
        if (previous > 8192) != choices['net fallback']:
            raise ValueError('prior placement differs')
        shape = (mode['layers'], mode['disk'], mode['neck'], mode['count_dom'])
        if family in PHASES and previous > 8192 and shape == (4, 1, 0, 0):
            pool[family].append(dict(phase=family, window=i, rank=len(pool[family]),
                                     window_pops=key[-1], prior_pops=previous))
        exact[bounds_key] = last_net[net_key] = key[-1]
    return pool


def prefix_upper(count, committed, full, coarse, suffix, nested):
    if not (0 <= committed <= min(count, CAP) and 0 <= nested <= min(suffix, coarse)
            and coarse - nested <= full - suffix and (count > 8192 or suffix == 0)):
        raise ValueError('inconsistent prefix or clock')
    return full - coarse - (suffix - nested) if committed else 0


@dataclass(frozen=True)
class Rule:
    feature: str
    threshold: int = 0
    above: bool = True

    def select(self, row):
        if self.feature in ('all', 'none'):
            return self.feature == 'all'
        return (row[self.feature] >= self.threshold) == self.above

    def __str__(self):
        if self.feature in ('all', 'none'):
            return self.feature
        return f'{self.feature} {">=" if self.above else "<"} {self.threshold}'


def fit(training):
    """Classify a half-command yield with at most one entry-time comparison."""
    candidates = [Rule('none'), Rule('all')]
    for feature in FEATURES:
        values = sorted({r[feature] for r in training})
        for threshold in values[1:]:
            candidates.extend((Rule(feature, threshold), Rule(feature, threshold, False)))

    def score(rule):
        selected = [rule.select(row) for row in training]
        hits = sum(start == (row['committed'] >= CAP // 2)
                   for start, row in zip(selected, training, strict=True))
        return hits, -sum(selected)
    return max(candidates, key=score)


def capture(pool):
    result = []
    with ZipFile(ROOT/'m5-seed-edge-demand.zip') as z:
        audited = {(r['arm'], r['window']): r for r in verify_proposals(z.read)}
        cases = json.loads(z.read('sample.json'))
        for arm in ARMS:
            seeds = ledger(z.read(arm+'/checks/video.log').decode(), 'hr_cold_seed')
            for case, seed in zip(cases, seeds, strict=True):
                phase, w, rank = case['phase'], case['window'], case['rank']
                facts = pool[phase][rank]
                if (seed[0], facts['window'], facts['window_pops'], len(pool[phase])) != (
                        w, w, case['count'], case['pool']):
                    raise ValueError('sample or seed queue differs')
                work = audited.pop((arm, w))
                result.append(dict(**facts, arm=arm, seed_keys=seed[1], centers=seed[2],
                                   truncated=seed[4], proposed=work['proposed'], committed=work['committed']))
    if audited:
        raise ValueError('unmatched proposals')
    for phase in PHASES:
        for arm in ARMS:
            rows = [r for r in result if (r['phase'], r['arm']) == (phase, arm)]
            if [r['rank'] for r in rows] != [(2*i+1)*len(pool[phase])//24 for i in range(12)]:
                raise ValueError('chronological strata differ')
            rule = fit(rows[:6])
            for i, row in enumerate(rows):
                row.update(split='train' if i < 6 else 'test', rule=str(rule),
                           selected=int(rule.select(row)), short_window=int(row['window_pops'] <= 8192),
                           half_command=int(row['committed'] >= CAP//2))
    return result


def pct(numerator, denominator):
    return f'{100*numerator/denominator:.8f}' if denominator else ''


def trial_clocks(identities):
    seen = set()
    with ZipFile(ROOT/'studypc-window-clocks.zip') as z:
        for trial in map(json.loads, z.read('timings/runs.jsonl').splitlines()):
            trial_id = (trial['round'], trial['mode'])
            stem = 'timings/video-%d-%s' % trial_id
            raw = z.read(stem+'.stderr')
            report = json.loads(z.read(stem+'.json'))
            if (hashlib.sha256(raw).hexdigest() != trial['stderr_sha256'] or report['workers'] != 1
                    or trial_id in seen):
                raise ValueError('duplicate trial, clock hash or worker count differs')
            seen.add(trial_id)
            lines = [s for s in raw.decode().splitlines() if s.startswith('hr_window_clock\t')]
            reconcile(lines, identities, report['phases'])
            times = [tuple(map(int, line.split()[-4:])) for line in lines]
            yield trial_id, times
    if seen != {(i, mode) for i in (1, 2, 3) for mode in ('cpu', 'hip')}:
        raise ValueError('missing original trial')


def study():
    identities = oracle()
    pool = eligible_pool(identities, window_modes())
    entries = capture(pool)
    joined, gaps = [], []
    for trial_id, times in trial_clocks(identities):
        budgets = Counter()
        for (family, choices), (full, coarse, suffix, nested) in zip(entry_choices(identities), times, strict=True):
            budgets[family] += full-coarse if choices['net fallback'] else suffix-nested
        trial_fields = dict(round=trial_id[0], engine=trial_id[1])
        for row in entries:
            count, committed = row['window_pops'], row['committed']
            full, coarse, suffix, nested = times[row['window']]
            upper = prefix_upper(count, committed, full, coarse, suffix, nested)
            eligible = full-coarse  # Every sampled window qualified from its first seed.
            joined.append(dict(**trial_fields, **row, window_pct=pct(committed, count), full_ns=full,
                               coarse_ns=coarse, suffix_ns=suffix, suffix_coarse_ns=nested,
                               window_eligible_ns=eligible, phase_eligible_ns=budgets[row['phase']],
                               prefix_lower_ns=0, prefix_upper_ns=upper, eligible_upper_pct=pct(upper, eligible)))
        for phase in PHASES:
            # A gap is the half-open range of eligible-pool ranks between adjacent captures.
            ranks = [r['rank'] for r in entries if r['phase'] == phase and r['arm'] == 'full']
            for left, right in zip([-1, *ranks], [*ranks, len(pool[phase])], strict=True):
                unseen = pool[phase][left+1:right]
                gaps.append(dict(**trial_fields, phase=phase, rank_start=left+1, rank_stop=right,
                                 after_fit=int(left >= ranks[5]), windows=len(unseen),
                                 short_windows=sum(r['window_pops'] <= 8192 for r in unseen),
                                 window_eligible_ns=sum(times[r['window']][0]-times[r['window']][1] for r in unseen),
                                 prefix_pop_upper=sum(min(CAP, r['window_pops']) for r in unseen),
                                 prefix_upper_ns=sum(prefix_upper(r['window_pops'], min(CAP, r['window_pops']),
                                                                  *times[r['window']]) for r in unseen)))
    return joined, gaps


def write_csv(path, rows):
    with path.open('w', newline='') as stream:
        out = csv.DictWriter(stream, fieldnames=rows[0], lineterminator='\n')
        out.writeheader()
        out.writerows(rows)


if __name__ == '__main__':
    windows, gaps = study()
    write_csv(ROOT/'seed_clock_coverage.csv', windows)
    write_csv(ROOT/'seed_clock_coverage_gaps.csv', gaps)
