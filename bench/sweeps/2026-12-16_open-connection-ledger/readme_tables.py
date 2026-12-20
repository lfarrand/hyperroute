#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Print the tables of this folder's README from the JSON files beside it.

    python readme_tables.py            every table, each under its name
    python readme_tables.py NAME...     only the named tables
    python readme_tables.py --data-dir DIR    use a replay's JSON files

Nothing is measured here: the script reads the condensed benchmark output,
the ledgers, the screens and the probes of this folder, and the two benchmark
records under bench/history that the run is compared with.  It stops with an
error if a board differs from its record.
"""
import argparse
import collections
import glob
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
DATA_DIR = HERE
REPO = os.path.normpath(os.path.join(HERE, '..', '..', '..'))
CAUSES = ['no-terminal', 'boxed-in', 'fine-pitch', 'congestion', 'no-blocker', 'indeterminate']


def load(name):
    with open(os.path.join(DATA_DIR, name), encoding='utf-8') as handle:
        return json.load(handle)


def num(value):
    return f'{value:,}'


def sha(value):
    return f'`{value[:16]}`'


def table(head, align, rows):
    lines = ['| ' + ' | '.join(head) + ' |', '|' + '|'.join(align) + '|']
    lines += ['| ' + ' | '.join(str(cell) for cell in row) + ' |' for row in rows]
    return '\n'.join(lines)


def phase_expansions(phases):
    return {p['phase']: p.get('expansions', 0) for p in phases}


def count_of(value):
    return len(value) if isinstance(value, list) else int(value)


def agreement(bench_name, record_glob):
    """One row per board, checked field by field against the record."""
    record_file = glob.glob(os.path.join(REPO, 'bench', 'history', record_glob))
    if len(record_file) != 1:
        raise SystemExit(f'expected one record for {record_glob}, found {len(record_file)}')
    with open(record_file[0], encoding='utf-8') as handle:
        record = {r['board']: r for r in json.load(handle)['routers']['hyperroute']}
    rows, total, differences = [], collections.Counter(), []
    runs = load(bench_name)
    if collections.Counter(row['board'] for row in runs) != collections.Counter(record.keys()):
        raise SystemExit(f'{bench_name}: expected each board in {record_glob} exactly once')
    for row in runs:
        board, score, copper = row['board'], row['score'], row['copper']
        phases = phase_expansions(row['router']['phases'])
        explain = phases.pop('explain', 0)
        routing = row['router']['expansions'] - explain
        new_drc = count_of(row['new_violations'])
        rec = record[board]
        mine = {'connections': score['connections'], 'routed': score['routed'],
                'vias': copper['vias'], 'tracks': copper['tracks'],
                'new_violations': new_drc, 'expansions': routing}
        for key, value in mine.items():
            theirs = count_of(rec[key]) if key == 'new_violations' else rec[key]
            if theirs != value:
                differences.append(f'{board}: {key} is {value}, the record has {theirs}')
        rec_phases = phase_expansions(rec['phases'])
        for phase in sorted(set(phases) | set(rec_phases)):
            if phase != 'explain' and phases.get(phase, 0) != rec_phases.get(phase, 0):
                differences.append(f'{board}: phase {phase} has {phases.get(phase, 0)} expansions, '
                                   f'the record has {rec_phases.get(phase, 0)}')
        if row['timed_out'] or row['router']['stopped_early'] or row['open_not_reported']:
            differences.append(f'{board}: timed out, stopped early or has an unreported open connection')
        rows.append([board, num(score['connections']), num(score['routed']), num(rec['routed']),
                     num(score['unconnected']), num(copper['vias']), num(copper['tracks']), new_drc,
                     num(routing), num(explain), sha(row['ses_sha256'])])
        for key, value in (('c', score['connections']), ('r', score['routed']), ('q', rec['routed']),
                           ('o', score['unconnected']), ('v', copper['vias']), ('t', copper['tracks']),
                           ('d', new_drc), ('x', routing), ('e', explain)):
            total[key] += value
    if differences:
        raise SystemExit('the run differs from its record:\n  ' + '\n  '.join(differences))
    rows.append(['**Total**'] + [f'**{num(total[k])}**' for k in 'crqovtdxe'] + [''])
    return table(['Board', 'Connections', 'Routed', 'Record', 'Open', 'Vias', 'Tracks', 'New DRC',
                  'Routing expansions', 'Explain expansions', 'Session SHA-256 (first 16)'],
                 ['---'] + ['---:'] * 9 + ['---'], rows)


def causes_by_board():
    rows, grand = [], collections.Counter()
    complete = []
    for label, bench_name, ledger_name in (('8 demos', 'bench_demos.json', 'ledger_demos.json'),
                                           ('21 KRT boards', 'bench_krt.json', 'ledger_krt.json')):
        by_board = collections.defaultdict(collections.Counter)
        runs = load(bench_name)
        expected = {(row['board'], n) for row in runs for n in range(1, row['score']['unconnected'] + 1)}
        for line in load(ledger_name):
            key = line['board'], line['n']
            if key not in expected or line['cause'] not in CAUSES:
                raise SystemExit(f'{ledger_name}: unexpected connection {key} or cause {line["cause"]}')
            expected.remove(key)
            by_board[line['board']][line['cause']] += 1
        part = collections.Counter()
        for row in runs:
            board, score = row['board'], row['score']
            part['c'] += score['connections']
            part['r'] += score['routed']
            counts = by_board.get(board, {})
            if sum(counts.values()) != score['unconnected']:
                raise SystemExit(f'{board}: {sum(counts.values())} ledger rows, {score["unconnected"]} open')
            reported = dict(row['gap_counts'])
            if reported.pop('off-board', 0) != score['off_board']:
                raise SystemExit(f'{board}: off-board count differs from the benchmark score')
            if counts != reported:
                raise SystemExit(f'{board}: ledger causes differ from the benchmark gap report')
            if not score['unconnected']:
                complete.append(board)
                continue
            rows.append([board, f'{num(score["routed"])}/{num(score["connections"])}',
                         score['unconnected']] + [counts.get(c, 0) for c in CAUSES])
            part.update(counts)
        rows.append([f'**{label}**', f'**{num(part["r"])}/{num(part["c"])}**',
                     f'**{part["c"] - part["r"]}**'] + [f'**{part[c]}**' for c in CAUSES])
        grand.update(part)
    rows.append(['**All 29**', f'**{num(grand["r"])}/{num(grand["c"])}**',
                 f'**{grand["c"] - grand["r"]}**'] + [f'**{grand[c]}**' for c in CAUSES])
    text = table(['Board', 'Routed', 'Open'] + [f'`{c}`' for c in CAUSES[:5]] + ['unknown'],
                 ['---'] + ['---:'] * 8, rows)
    return text + f'\n\nComplete, with no row above ({len(complete)}): ' + ', '.join(complete) + '.'


def in_the_way(pad):
    blockers = pad.get('blockers') or []
    if not blockers:
        return f'none ({pad["path_mm"]:.1f} mm, {pad["path_vias"]} vias)'
    shown = [f'`{b["net"]}` ({b["cells"]}/{b["reverse_cells"]})' for b in blockers[:4]]
    if len(blockers) > 4:
        shown.append(f'{len(blockers) - 4} more')
    return ', '.join(shown)


def open_change(base, after, own=None):
    """Open connections by net, after minus before: (change of `own`, text for the others)."""
    change = {net: after.get(net, 0) - base.get(net, 0) for net in set(base) | set(after)}
    change = {net: delta for net, delta in change.items() if delta}
    mine = change.pop(own, 0) if own else 0
    others = ', '.join(f'`{net}` {delta:+d}' for net, delta in
                       sorted(change.items(), key=lambda item: (item[1], item[0])))
    return mine, change, others


def demo_baseline():
    return {row['board']: row for row in load('bench_demos.json')}


def demo_ledger():
    base = demo_baseline()
    results = load('probes_demos.json')
    probes = {(p['board'], p['net'], p['pad']): p for p in results if p.get('pad')}
    all_nets = {p['board']: p['open_by_net'] for p in results if p['probe'] == 'all'}
    rows = []
    for index, line in enumerate(load('ledger_demos.json'), 1):
        pad = line['pads'][0]
        cause = f'`{line["cause"]}`' + (', stripped pour' if line['stripped_pour_net'] else '')
        probe = probes[(line['board'], line['net'], pad['pad'])]
        before = base[line['board']]['drc']['unconnected_nets']
        mine, others, text = open_change(before, probe['open_by_net'], line['net'])
        lost = any(delta > 0 for delta in others.values())
        result = f'{num(probe["score"]["routed"])}: this net {mine:+d}' + (f', {text}' if text else '')
        if mine < 0 and not lost and not count_of(probe['new_violations']):
            result = f'**{result}**'
        if count_of(probe['new_violations']):
            result += f' ({count_of(probe["new_violations"])} new DRC)'
        rows.append([index, line['board'], f'`{line["net"]}`', pad['pad'], pad['footprint'],
                     f'{pad["gap_um"]}/{pad["space_um"]}', cause, in_the_way(pad), result,
                     all_nets[line['board']].get(line['net'], 0)])
    return table(['#', 'Board', 'Net', 'Pad', 'Footprint', 'Gap/needed (µm)', 'Cause',
                  'Blockers (forward/reverse cells)', 'Local reroute and change in opens', 'Opens after all-net probe'],
                 ['---:', '---', '---', '---', '---', '---:', '---', '---', '---', '---:'], rows)


def demo_probes():
    base = demo_baseline()
    rows = []
    for name, start in (('probes_demos.json', None), ('probes_interf_u_portfolio16.json', '`--portfolio 16`')):
        by_board = collections.defaultdict(list)
        for probe in load(name):
            by_board[probe['board']].append(probe)
        for board, probes in by_board.items():
            resume = next(p for p in probes if p['probe'] == 'resume')
            every = next(p for p in probes if p['probe'] == 'all')
            pads = [p for p in probes if p.get('pad')]
            connections = resume['score']['connections']
            if start:
                screen = next(s for s in load('screens_demos.json') if s['screen'] == 'portfolio-16')
                first = next(b for b in screen['boards'] if b['board'] == board)
                before, routed = first['open_by_net'], first['routed']
            else:
                before, routed = base[board]['drc']['unconnected_nets'], base[board]['score']['routed']
            clean = 0
            for probe in pads:
                mine, others, _ = open_change(before, probe['open_by_net'], probe['net'])
                clean += mine < 0 and not any(delta > 0 for delta in others.values()) and not probe['new_violations']
            drc = sum(count_of(p['new_violations']) for p in probes)
            same = all(p['dsn_body_same_as_benchmark'] for p in probes)
            moved = len(every['rerouted'])
            nets = 'net' if moved == 1 else 'nets'
            rows.append([board + (f' after {start}' if start else ''), f'{num(routed)}/{num(connections)}',
                         f'{num(resume["score"]["routed"])}/{num(connections)}',
                         f'{clean} of {len(pads)}',
                         f'{num(every["score"]["routed"])}/{num(connections)} ({moved} {nets})',
                         len(probes), drc, 'yes' if same else 'NO'])
    return table(['Board', 'Start', 'Resume', 'Pad probes that close with nothing lost',
                  'All open nets and the nets in their way', 'Probes', 'New DRC', 'DSN equals the benchmark\'s'],
                 ['---', '---:', '---:', '---:', '---:', '---:', '---:', '---'], rows)


def opens(board):
    return ', '.join(f'`{net}`' + (f' x{count}' if count > 1 else '')
                     for net, count in sorted(board['open_by_net'].items())) or 'none'


def demo_screens():
    screens = load('screens_demos.json')
    default = {b['board']: b for b in screens[0]['boards']}
    rows = []
    for screen in screens:
        boards = {b['board']: b for b in screen['boards']}
        cells = [f'`{screen["router_args"]}`' if screen['router_args'] else '(default)']
        for name in ('StickHub', 'interf_u'):
            b = boards[name]
            same = ' =' if screen['router_args'] and b['ses_sha256'] == default[name]['ses_sha256'] else ''
            routed = f'{b["routed"]}/{b["connections"]}'
            cells += [(f'**{routed}**' if not b['open'] else routed) + same, num(b['expansions']), opens(b)]
        cells.append(sum(count_of(boards[n]['new_violations']) for n in ('StickHub', 'interf_u')))
        rows.append(cells)
    return table(['Options', 'StickHub', 'Expansions', 'Open', 'interf_u', 'Expansions', 'Open', 'New DRC'],
                 ['---', '---:', '---:', '---', '---:', '---:', '---', '---:'], rows)


def args_of(screen):
    return f'`{screen["router_args"]}`' if screen['router_args'] else '(default)'


def screen_boards(name):
    """Each screen of a file against its first screen (default settings), board by board."""
    screens = load(name)
    default = {b['board']: b for b in screens[0]['boards']}
    others = [(s, {b['board']: b for b in s['boards']}) for s in screens[1:]]
    run = [b['board'] for b in screens[0]['boards'] if any(b['board'] in boards for _, boards in others)]
    head, rows, total = ['Board', 'Default'], [], collections.Counter()
    for screen, _ in others:
        head += [args_of(screen), 'New DRC']
    for board in run:
        d = default[board]
        cells = [board, f'{num(d["routed"])}/{num(d["connections"])}']
        total['r'] += d['routed']
        total['c'] += d['connections']
        for index, (_, boards) in enumerate(others):
            b = boards.get(board)
            if b is None:
                cells += ['not run', '']
                continue
            delta = b['routed'] - d['routed']
            same = ' =' if b['ses_sha256'] == d['ses_sha256'] else ''
            text = num(b['routed']) + (f' ({delta:+d})' if delta else '') + same
            cells += [f'**{text}**' if not b['open'] and d['open'] else text, count_of(b['new_violations'])]
            total[index, 'r'] += b['routed']
            total[index, 'd'] += count_of(b['new_violations'])
            total[index, 'n'] += 1
        rows.append(cells)
    last = [f'**{len(run)} boards**', f'**{num(total["r"])}/{num(total["c"])}**']
    for index in range(len(others)):
        delta = total[index, 'r'] - total['r']
        whole = total[index, 'n'] == len(run)
        last += [f'**{num(total[index, "r"])} ({delta:+d})**' if whole else 'incomplete', f'**{total[index, "d"]}**']
    rows.append(last)
    return table(head, ['---', '---:'] + ['---:'] * (2 * len(others)), rows)


def screen_causes(name):
    """Causes after each screen, summed over the boards the screens ran on."""
    screens = load(name)
    run = set()
    for screen in screens[1:]:
        run |= {b['board'] for b in screen['boards']}
    rows = []
    for screen in screens:
        boards = [b for b in screen['boards'] if b['board'] in run]
        tally = collections.Counter()
        for b in boards:
            tally.update(b['causes'])
        routed = sum(b['routed'] for b in boards)
        connections = sum(b['connections'] for b in boards)
        rows.append([args_of(screen), len(boards), f'{num(routed)}/{num(connections)}', connections - routed]
                    + [tally.get(c, 0) for c in CAUSES]
                    + [sum(count_of(b['new_violations']) for b in boards), sum(b['escalated_nets'] for b in boards)])
    return table(['Options', 'Boards', 'Routed', 'Open'] + [f'`{c}`' for c in CAUSES[:5]]
                 + ['unknown', 'New DRC', 'Nets stepped down'], ['---'] + ['---:'] * 11, rows)


def krt_resume():
    base = {row['board']: row for row in load('bench_krt.json')}
    cause_of = collections.defaultdict(collections.Counter)
    for line in load('ledger_krt.json'):
        cause_of[line['board'], line['net']][line['cause']] += 1
    rows, gain, drc = [], 0, 0
    for probe in load('probes_krt_resume.json'):
        board = probe['board']
        start = base[board]
        _, change, _ = open_change(start['drc']['unconnected_nets'], probe['open_by_net'])
        closed = ', '.join(f'`{net}` {delta:+d} ({", ".join(sorted(cause_of[board, net]))})'
                           for net, delta in sorted(change.items()))
        delta = probe['score']['routed'] - start['score']['routed']
        gain += delta
        drc += count_of(probe['new_violations'])
        rows.append([board, f'{num(start["score"]["routed"])}/{num(start["score"]["connections"])}',
                     num(probe['score']['routed']), f'{delta:+d}', count_of(probe['new_violations']),
                     closed or 'no change'])
    rows.append([f'**{len(rows)} boards**', '', '', f'**{gain:+d}**', f'**{drc}**', ''])
    return table(['Board', 'Benchmark', 'Resume', 'Change', 'New DRC', 'Open connections changed (causes of the net\'s rows)'],
                 ['---', '---:', '---:', '---:', '---:', '---'], rows)


def krt_parts(least=5):
    """Where the open pads are: by cause, board and part."""
    tally, split, rules = collections.Counter(), collections.Counter(), collections.defaultdict(collections.Counter)
    for line in load('ledger_krt.json'):
        pad = line['pads'][0] if line['pads'] else {}
        footprint = pad.get('footprint') or '(no pad matched)'
        rows_in = pad.get('rows_from_edge')
        tally[line['cause'], line['board'], pad.get('ref', ''), footprint, pad.get('pads_on_footprint', ''),
              pad.get('pitch_um', ''), pad.get('gap_um', ''), pad.get('space_um', '')] += 1
        split[line['cause'], 'none' if rows_in is None else 'behind' if rows_in else 'outer'] += 1
        rules[line['board']][pad.get('space_um', 'none')] += 1
    rows, rest = [], collections.Counter()
    for key, count in sorted(tally.items(), key=lambda item: (CAUSES.index(item[0][0]), -item[1], item[0][1:3])):
        if count < least:
            rest[key[0]] += count
            continue
        cause, board, ref, footprint, pads, pitch, gap, space = key
        rows.append([f'`{cause}`', board, ref, footprint, pads, pitch, gap, space, count])
    parts = table(['Cause', 'Board', 'Part', 'Footprint', 'Pads', 'Pitch (um)', 'Gap (um)', 'Needed (um)', 'Open'],
                  ['---', '---', '---', '---', '---:', '---:', '---:', '---:', '---:'], rows)
    parts += f'\n\nGroups smaller than {least} account for ' + ', '.join(
        f'`{cause}` {rest[cause]}' for cause in CAUSES if rest[cause]) + '.'
    arrays = table(['Cause', 'Open', 'Pad in the outer row of its part', 'Pad behind the outer row', 'Row not measured'],
                   ['---', '---:', '---:', '---:', '---:'],
                   [[f'`{c}`', sum(split[c, k] for k in ('outer', 'behind', 'none')), split[c, 'outer'],
                     split[c, 'behind'], split[c, 'none']] for c in CAUSES])
    needed = table(['Board', 'Open', 'One track and two clearances (um): open pads'], ['---', '---:', '---'],
                   [[board, sum(seen.values()), ', '.join(f'{space}: {count}' for space, count in sorted(seen.items(), key=str))]
                    for board, seen in sorted(rules.items())])
    return arrays + '\n\n' + parts + '\n\n' + needed


def krt_blockers():
    """For the rows blocked by other nets: which nets are most often in the way."""
    rows = []
    by_board = collections.defaultdict(lambda: collections.defaultdict(collections.Counter))
    count = collections.Counter()
    for line in load('ledger_krt.json'):
        if line['cause'] not in ('congestion', 'fine-pitch') or not line['pads']:
            continue
        count[line['board'], line['cause']] += 1
        for blocker in line['pads'][0].get('blockers') or []:
            by_board[line['board']][line['cause']][blocker['net']] += 1
    for board in sorted(by_board):
        for cause in ('congestion', 'fine-pitch'):
            seen = by_board[board][cause]
            if seen:
                rows.append([board, f'`{cause}`', count[board, cause],
                             ', '.join(f'`{net}` {rows_in}' for net, rows_in in seen.most_common(4)), len(seen)])
    return table(['Board', 'Cause', 'Open', 'Nets most often in the way (open pads they block)', 'Nets in the way'],
                 ['---', '---', '---:', '---', '---:'], rows)


TABLES = {
    'agreement-demos': lambda: agreement('bench_demos.json', os.path.join('pc', '0026_*.json')),
    'agreement-krt': lambda: agreement('bench_krt.json', os.path.join('krt-boards', '0019_*.json')),
    'causes-by-board': causes_by_board,
    'demo-ledger': demo_ledger,
    'demo-screens': demo_screens,
    'demo-probes': demo_probes,
    'repair-demos': lambda: screen_boards('screens_repair_demos.json'),
    'repair-krt': lambda: screen_boards('screens_repair_krt.json'),
    'krt-parts': krt_parts,
    'krt-blockers': krt_blockers,
    'krt-resume': krt_resume,
    'krt-screens': lambda: screen_boards('screens_krt.json'),
    'krt-screen-causes': lambda: screen_causes('screens_krt.json'),
}


def main(argv):
    global DATA_DIR
    sys.stdout.reconfigure(encoding='utf-8')
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--data-dir', default=HERE)
    parser.add_argument('tables', nargs='*')
    args = parser.parse_args(argv[1:])
    DATA_DIR = args.data_dir
    for name in args.tables or TABLES:
        if name not in TABLES:
            parser.error(f'unknown table {name}')
        print(f'=== {name}')
        print(TABLES[name]())
        print()
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
