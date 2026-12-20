# SPDX-License-Identifier: AGPL-3.0-or-later
"""Offline bounds and transactional replay for the two stages of video window 19903."""
import argparse
from collections import Counter, deque
import csv
from hashlib import sha256
from heapq import heappop, heappush
import json
from pathlib import Path
from struct import Struct
import subprocess
from tempfile import TemporaryDirectory
from zipfile import ZipFile

from prefix_key_dependencies import dependency_bounds
from seed_adaptive_resident_pack import pack

ROOT = Path(__file__).resolve().parent
ARCHIVE = ROOT / 'seed_adaptive_crossing.zip'
PIN = 'b93d8bdcb4dfae06b17f141b849488c849b9148b2cd9a8731556cdd71612379f'
WIDTHS = (4, 8, 16, 32, 64)
RESULT = ROOT / 'seed_adaptive_batches.json'
MASK = 0xffffffff
COLUMNS = ('lanes stage batches proposals raw accepted track_offers via_offers max_accepted '
           'stale_only_batches failed_proposals preempted label_conflict site_conflict cache_conflict '
           'unavailable_input barrier goal full').split()


def require(ok, why):
    if not ok:
        raise ValueError(why)


def keys(read, name):
    return [k for k, in Struct('<Q').iter_unpack(read(name))]


class DependencyRows:
    """Present just the observed key fields to the existing key-production estimator."""
    def __init__(self, accepted, offers):
        self.accepted = accepted
        self.offers = offers

    def __len__(self):
        return len(self.accepted)

    def __iter__(self):
        for k, edges in zip(self.accepted, self.offers, strict=True):
            row = [k & MASK, k >> 32, len(edges), 0, 0, 0, 0]
            for dest in edges:
                row.extend((dest & MASK, dest >> 32, 0, 0, 0, 0))
            yield row


def stage_bounds(initial, accepted, raw, offers, final, widths):
    """Find every admissible start's longest interval, then the shortest segmentation."""
    causal = dependency_bounds(initial, DependencyRows(accepted, offers))
    heap = list(initial)
    require(heap == sorted(heap), 'unordered entry heap')
    pending = Counter(heap)
    # Equal 64-bit keys do not carry insertion IDs. Keep one valid (FIFO)
    # attribution and a lower bound using the shallowest producer since the
    # last time the key was absent. Death of its last copy resets both.
    shallow = dict.fromkeys(heap, 0)
    oldest = shallow.copy()
    extra = {k: deque([0] * (n-1)) for k, n in pending.items() if n > 1}
    min_live_depth = fifo_depth = ambiguous = 0
    limit = max(widths)
    extent = []
    for i, (pops, edges) in enumerate(zip(raw, offers, strict=True)):
        # Deliberately optimistic: all stale work is free, all dependencies except
        # key availability vanish, and an oracle can pick arbitrary waiting keys.
        used = Counter()
        length = 0
        for k in accepted[i:i + limit]:
            used[k] += 1
            if used[k] > pending[k]:
                break
            length += 1
        require(length and pops and pops[-1] == accepted[i], 'accepted key or batch start')
        extent.append(length)
        for j, k in enumerate(pops):
            require(heappop(heap) == k, 'unexpected raw minimum')
            if j == len(pops)-1:
                lower, fifo = shallow[k]+1, oldest[k]+1
                min_live_depth = max(min_live_depth, lower)
                fifo_depth = max(fifo_depth, fifo)
                ambiguous += pending[k] > 1
            pending[k] -= 1
            if pending[k]:
                oldest[k] = extra[k].popleft()
                if not extra[k]:
                    del extra[k]
            else:
                del oldest[k], shallow[k]
        for k in edges:
            heappush(heap, k)
            if pending[k]:
                shallow[k] = min(shallow[k], lower)
                if k not in extra:
                    extra[k] = deque()
                extra[k].append(fifo)
            else:
                shallow[k], oldest[k] = lower, fifo
            pending[k] += 1
    require(sorted(heap) == final, 'terminal heap')
    # A later start can lose keys to stale pops. Evaluate all admissible
    # segmentations rather than assuming longest-prefix greedy is optimal.
    optimum = []
    for width in widths:
        dp = [0] * (len(extent) + 1)
        for i in reversed(range(len(extent))):
            dp[i] = 1 + min(dp[i+1:i+1+min(width, extent[i])])
        optimum.append(dict(lanes=width, min_batches=dp[0]))
    return dict(accepted=len(accepted), raw=sum(map(len, raw)), offers=sum(map(len, offers)),
                initial_keys=len(initial), final_keys=len(final), min_key_depth=causal['min_key_depth'],
                live_depth_lower=min_live_depth, fifo_depth=fifo_depth,
                accepted_with_multiple_copies=ambiguous,
                unlimited_ever_produced_batches=causal['min_contiguous_batches'], ordered=optimum)


def oracle(read):
    meta = Struct('<14I2f2d104f').unpack(read('meta'))
    first, second = meta[11:13]
    stream = keys(read, 'accepted')
    raw = [[] for _ in stream[first:]]
    pushes = [[] for _ in raw]
    for row, n, hi in Struct('<3I').iter_unpack(read('raw')):
        require(first < row <= len(stream), 'raw row')
        raw[row-first-1].append(hi << 32 | n)
    for row, n, hi, _g, parent, *_ in Struct('<3IfiI4B').iter_unpack(read('offers')):
        require(first < row <= len(stream) and parent == stream[row-1] & MASK, 'offer source')
        pushes[row-first-1].append(hi << 32 | n)
    out = []
    for stage, (a, b, final) in enumerate(((first,second,'pre2'), (second,len(stream),'exit-queue')),1):
        out.append(stage_bounds(keys(read, f'post{stage}'), stream[a:b], raw[a-first:b-first],
                                pushes[a-first:b-first], keys(read, final), WIDTHS))
    return out


# Redirect every resident label access, including via-spacing ancestor reads,
# through a first-touch journal. Geometry and directed offers use the resident code.
TRACKED = """
struct Touch { int index; Label before, after; };
struct TrackedLabels {
    Label* store;
    std::vector<Touch>* journal;
    Label& operator[](int i) const {
        for (const auto& t : *journal) if (t.index == i) return store[i];
        journal->push_back({i,store[i],{}});
        return store[i];
    }
};
"""


def prepare(read, dest):
    with ZipFile(ROOT/'m4-live-rekey-fields.zip') as rekeys:
        pack(read, dest, rekeys)
    for name in ('accepted','raw','offers','pre1','post1','pre2','post2',
                 'exit-queue','exit-labels','exit-flags','exit-sites','exit'):
        (dest/name).write_bytes(read(name))
    source = (ROOT/'seed_adaptive_resident.hpp').read_text()
    require(source.count('struct Work {') == source.count('Label* labels;') == 1, 'resident journal hook')
    (dest/'tracked.hpp').write_text(source.replace('struct Work {', TRACKED + '\nstruct Work {')
                                .replace('Label* labels;', 'TrackedLabels labels;'))
    subprocess.run(['c++','-O2','-std=c++20','-ffp-contract=off','-iquote',str(dest),
                    str(ROOT/'seed_adaptive_batches.cpp'),'-o',str(dest/'check')], check=True)


def online(dest, width):
    result = subprocess.check_output([dest/'check', dest, str(width)], text=True)
    rows = [dict(zip(COLUMNS, map(int,row), strict=True)) for row in csv.reader(result.splitlines())]
    require(len(rows) == 2 and all(r['lanes'] == width and r['stage'] == i for i,r in enumerate(rows,1)),
            'stage accounting')
    for r in rows:
        require(sum(r[k] for k in COLUMNS[-8:]) == r['batches'], 'batch exit accounting')
    return rows


def collect():
    require(sha256(ARCHIVE.read_bytes()).hexdigest() == PIN, 'capture checksum')
    with TemporaryDirectory() as tmp, ZipFile(ARCHIVE) as archive:
        dest = Path(tmp)
        bounds = oracle(archive.read)
        prepare(archive.read, dest)
        actual = [r for width in WIDTHS for r in online(dest, width)]
    for r in actual:
        b = bounds[r['stage']-1]
        require((b['accepted'],b['raw'],b['offers']) ==
                (r['accepted'],r['raw'],r['track_offers']+r['via_offers']), 'stream totals')
        require(r['batches'] >= b['ordered'][WIDTHS.index(r['lanes'])]['min_batches'], 'oracle inequality')
    return dict(window=19903, capture_sha256=PIN, oracle=bounds, online=actual)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--check',action='store_true')
    args = parser.parse_args()
    result = collect()
    if args.check:
        require(result == json.loads(RESULT.read_bytes()), 'filed results differ')
        print('Both oracle stages and all five transactional widths match.')
    else:
        print(json.dumps(result,indent=2))
