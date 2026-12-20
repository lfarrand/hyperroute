# SPDX-License-Identifier: AGPL-3.0-or-later
"""Compare a single writable cell at each previously observed clean tile fault."""
from hashlib import sha256
import json
from zipfile import ZipFile

from patch_frontier_evidence import decode_rows, words
from planar_fringe_evidence import layout
from rank_refill_evidence import ROOT, study as replay
from refill_entry_sample import selection


def check_crop(wide, small, layers):
    """Independently crop the 3×3 input from the earlier 10×10 host snapshot."""
    x, y = small[:2]
    dx, dy = x-wide[0], y-wide[1]
    if not (0<=dx<8 and 0<=dy<8):
        raise ValueError('fault lies outside original tile')
    lanes = [10*(dy+row)+dx+col for row in range(3) for col in range(3)]
    expected = [x,y]
    offset = 2
    for width in [6, *([9]*layers)]:
        for lane in lanes:
            start = offset + width*lane
            expected.extend(wide[start:start+width])
        offset += 100*width
    if list(small)!=expected:
        raise ValueError('single-cell input disagrees with the larger capture')


def study(read):
    with ZipFile(ROOT/'m4-rank-refills.zip') as prior:
        baseline = {r['ordinal']:r for r in replay(prior.read) if r['resumed']}
        samples = [s for s in selection() if s['ordinal'] in baseline]
        # The four unchanged entry and checkpoint files are linked to their
        # original content. The new run independently recorded and hashed them.
        shared = json.loads(read('shared-files.json'))
        expected = {f"tiles-{s['ordinal']}-0{suffix}" for s in samples
                    for suffix in ('.bin','.fringe','.parents','.pending')}
        pins = {path:digest for digest,path in (line.split(maxsplit=1)
                for line in read('download-pins.txt').decode().splitlines())}
        if set(shared)!=expected:
            raise ValueError('missing entry or checkpoint reference')
        for path,digest in shared.items():
            if sha256(prior.read('live/'+path)).hexdigest()!=digest or pins[path]!=digest:
                raise ValueError('entry or retained checkpoint differs')

        def evidence(name):
            if name.startswith('oracle/'):
                return prior.read(name)
            path = name.removeprefix('live/')
            return prior.read(name) if path in shared else read(path)

        rows = replay(evidence, samples=samples, side=1)
        for row in rows:
            before = baseline[row['ordinal']]
            stem = f"tiles-{row['ordinal']}-0"
            if (not row['resumed'] or row['initial']!=before['initial']
                    or row['initial_result_bytes']!=before['initial_result_bytes']):
                raise ValueError('first dispatch changed')
            # The CPU oracle and queue verifier check every accepted row on
            # both sides of the handoff, including a refill with zero commits.
            check_crop(words(prior.read('live/'+stem+'.promotion')), words(read(stem+'.promotion')), 4)
            header = words(prior.read('live/'+stem+'.bin'))
            _, _, core, _ = layout(header, words(prior.read('live/'+stem+'.fringe')), 16)
            expansions = decode_rows(words(prior.read('live/'+stem+'.device'))[2:])
            continuation = expansions[before['initial']:]
            plane = header[3]*header[4]
            outside = [pop[0]%plane for pop in continuation if pop[0] not in core]
            row.update(wide_core_pops=len(continuation)-len(outside), wide_tile_pops=len(outside),
                       wide_distinct_tile_cells=len(set(outside)))
            row.update(wide_additional=before['additional'], wide_input_bytes=before['packed_bytes'],
                       wide_result_bytes=before['added_result_bytes'])
        return rows
