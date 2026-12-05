# SPDX-License-Identifier: AGPL-3.0-or-later
"""Analyze one ordered tile ledger. Run from the checkout with Python 3 and NumPy."""
import argparse
import csv
from collections import Counter, defaultdict
import json
from pathlib import Path
import sys

import numpy as np

HORIZONS = (0, 1, 2, 4, 8)


def write_csv(path, rows):
    with path.open('w', newline='') as out:
        writer = csv.DictWriter(out, list(rows[0]), lineterminator='\n')
        writer.writeheader()
        writer.writerows(rows)


def footprint(live, private, boundary, box):
    """Count distinct layer tiles stamped since the source, before and after local rip-ups are applied."""
    if boundary is None:
        return '', ''
    return tuple(int(np.count_nonzero(grid[box] > boundary)) for grid in (live, private))


def analyze(stage, phase):
    if not __debug__:
        raise RuntimeError("ledger assertions require ordinary Python without -O")
    sys.path.insert(0, str(phase))
    from clock_modes import window_modes
    from handoff_budget import source_windows
    from mode_coverage import checked_windows
    reference, nx, ny = source_windows()
    log = (stage / 'checks/video-0-hip.log').read_text().splitlines()
    modes = list(checked_windows(log, reference))
    assert modes == window_modes() and len(modes) == 22410
    report = json.loads((stage / 'checks/video-0-hip.json').read_bytes())
    selected = {}
    with (phase / 'seed_deep_transfer_windows.csv').open() as src:
        for row in csv.DictReader(src):
            if row['family'] == 'negotiation':
                ordinal = int(row['ordinal'])
                assert ordinal not in selected
                selected[ordinal] = row
    clocks = [k for k in next(iter(selected.values())) if k.endswith('_suffix_ns')]
    assert len(selected) == 6276 and len(clocks) == 6
    cols, rows = (nx+7)//8, (ny+7)//8
    nl = modes[0]['layers']
    plane = cols*rows
    live = np.zeros((nl, rows, cols), dtype=np.int32)
    private = live.copy()
    # States before rip-ups of *all* batches remain addressable by global sequence.
    boundaries = [None]
    details, buckets = [], defaultdict(Counter)
    counts = Counter()
    batch_counts, net_counts, solo_nets = Counter(), Counter(), set()
    epoch = ordinal = active = 0
    seen_grid = False
    with (stage / 'snapshot.tsv').open() as ledger:
        for line in ledger:
            tag, *values = line.split()
            v = list(map(int, values))
            counts[tag] += 1
            if tag == 'G':
                assert not seen_grid and v[:3] == [nx, ny, nl] and v[3] >= 1
                reach = v[3]
                seen_grid = True
            elif tag == 'B':
                sequence, pass_id, index, start_epoch, *nets = v
                assert not active and sequence == len(boundaries) and epoch == start_epoch
                assert index == batch_counts[pass_id] and nets and len(nets) == len(set(nets))
                boundaries.append((pass_id, start_epoch))
                active, post_epoch = sequence, None
                private[:] = live
                batch_counts[pass_id] += 1
                net_counts[pass_id] += len(nets)
            elif tag == 'S':
                serial, net, delta, batch, *ids = v
                assert serial == epoch+1 and batch == active and delta in (-1, 1)
                assert len(set(ids)) == len(ids) and all(0 <= i < nl*plane for i in ids)
                epoch = serial
                if ids:
                    counts['tile_ids'] += len(ids)
                else:
                    counts['stamps_without_tiles'] += 1
                if active:
                    assert net in nets and delta == (-1 if post_epoch is None else 1)
                layer_tiles = np.asarray(ids, dtype=np.intp)
                live.flat[layer_tiles] = serial
                if active and post_epoch is not None:
                    private.flat[layer_tiles] = serial
            elif tag == 'R':
                assert active and post_epoch is None and v == [active, epoch]
                post_epoch = epoch
            elif tag == 'E':
                assert active and post_epoch is not None and v == [active, epoch]
                active = 0
            elif tag == 'W':
                i, e, net, batch, solo, x0, y0, x1, y1 = v
                assert seen_grid and (i, e, batch) == (ordinal, epoch, active)
                phase_name, identity = reference[i]
                _, expected_net, ax, ay, bx, by, pops, _ = identity.split()
                assert net == int(expected_net)
                assert [x0,y0,x1,y1] == [max(0,int(ax)-reach),max(0,int(ay)-reach),
                                         min(nx-1,int(bx)+reach),min(ny-1,int(by)+reach)]
                ordinal += 1
                assert bool(active) == phase_name.startswith('negotiate ')
                if active:
                    assert phase_name == f'negotiate {pass_id+1}' and net in nets and solo in (-1, net)
                    assert post_epoch is not None
                    if solo >= 0:
                        solo_nets.add((active, net))
                    else:
                        assert epoch == post_epoch
                else:
                    assert solo == -1
                if not active:
                    continue
                r = selected.get(i)
                if r:
                    assert (r['phase'], int(r['net']), int(r['remaining_pops'])) == (phase_name, net, int(pops)-8192)
                box = np.s_[:, y0//8:y1//8+1, x0//8:x1//8+1]
                observed = int(live[box].max())
                overlay = int(private[box].max())
                assert overlay <= observed <= epoch
                detail = dict(ordinal=i, net=net, mode=r['mode'] if r else '', selected=int(r is not None),
                              pass_number=pass_id+1, batch=active, solo=solo, epoch=epoch,
                              pre=start_epoch, post_rip=post_epoch, last_touch=observed, last_nonprivate_touch=overlay,
                              x0=x0, y0=y0, x1=x1, y1=y1, layer_tiles=live[box].size)
                for h in HORIZONS:
                    source = active-h
                    boundary = boundaries[source] if source > 0 else None
                    detail[f'H{h}_pre_epoch'] = boundary[1] if boundary else ''
                    raw, remaining = footprint(live, private, boundary[1] if boundary else None, box)
                    detail[f'H{h}_touched'] = raw
                    detail[f'H{h}_nonprivate_touched'] = remaining
                    if not r:
                        continue
                    for scenario, last, skipped in (('raw', observed, 0),
                                                   ('private rip-ups', overlay, post_epoch-start_epoch)):
                        if boundary is None:
                            verdict, crossing = 'no source', 'no source'
                        else:
                            src_pass, src_epoch = boundary
                            crossing = 'same pass' if src_pass == pass_id else 'cross pass'
                            if last > src_epoch:
                                verdict = 'touched'
                            elif epoch-src_epoch > skipped:
                                verdict = 'clear, other stamps'
                            else:
                                assert epoch-src_epoch == skipped
                                verdict = 'clear, no other stamps'
                        for mode in ('all', r['mode']):
                            cell = buckets[h, scenario, mode, crossing, verdict]
                            cell['windows'] += 1
                            for k in clocks:
                                cell[k] += int(r[k])
                detail.update({k:int(r[k]) if r else '' for k in clocks})
                details.append(detail)
            else:
                raise ValueError(f'unknown ledger tag {tag}')
    assert not active and epoch == counts['S'] == report['work']['stamps']
    assert ordinal == len(modes) and sum(r['selected'] for r in details) == len(selected)
    assert counts['R'] == counts['B'] == counts['E'] == len(boundaries)-1
    passes = [p for p in report['phases'] if p['phase'].startswith('negotiate ')]
    assert sorted(batch_counts) == list(range(len(passes)))
    for i, p in enumerate(passes):
        assert batch_counts[i] == p['batches'] and net_counts[i] == p['batched_nets'] and not p['at_once_nets']
        # A deferred solo reroute can do zero search windows. Only visible solo searches are required here.
        assert sum(1 for b,n in solo_nets if boundaries[b][0] == i) <= p['solo_reroutes']
    return (details, [dict(H=h,scenario=s,mode=m,source_pass=c,verdict=v,**cell)
                      for (h,s,m,c,v),cell in sorted(buckets.items())],
            dict(records=dict(counts), grid=[nx,ny,nl], read_reach=reach, passes=len(batch_counts),
                 distinct_solo_with_windows=len(solo_nets), negotiation_windows=len(details), selected=len(selected)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('stage', type=Path)
    parser.add_argument('--phase-dir', type=Path, default=Path(__file__).resolve().parent)
    args = parser.parse_args()
    rows, buckets, audit = analyze(args.stage, args.phase_dir)
    write_csv(args.stage / 'windows.csv', rows)
    write_csv(args.stage / 'horizons.csv', buckets)
    (args.stage / 'ledger-check.json').write_text(json.dumps(audit, indent=2)+'\n')


if __name__ == '__main__':
    main()
