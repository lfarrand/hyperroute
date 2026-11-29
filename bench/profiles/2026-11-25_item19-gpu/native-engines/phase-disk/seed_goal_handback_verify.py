# SPDX-License-Identifier: AGPL-3.0-or-later
"""Verify the archived complete portable route against independent scalar captures."""
from collections import defaultdict
from difflib import unified_diff
from hashlib import sha256
import json
from pathlib import Path
import struct
import sys
from tempfile import TemporaryDirectory
from zipfile import ZipFile

from cold_seed_evidence import probe_rows
from direct_refill_evidence import ROOT, ledger, words
from patch_frontier_evidence import decode_rows
from path_exit_check import paths
from seed_edge_evidence import by_window, verify_edges
from seed_host_handback import scalar_queue
from seed_request_packing import decode, logical_report, require, session_hash

CONTROLS = {
    'seed_coupled_route.zip': '780d8e12562ff4365e35b383016889e380db121cd195060ee79e9c0ab486e7b3',
    'm5-seed-edge-demand.zip': '5db0f00997f05e34e5ef43a5dd56cf55e30aee5043bc9af241e01c2504557602',
    'm4-pop-callbacks.zip': 'b6b97e5f020ca242e91712ee09466375c8f59a519e1e8a9e5bd57633867ae845',
    'm4-path-only-exit.zip': '6d49620907d98de5dda7d83851cd753710744b7d32ab3f80f69aa90332bca2a8',
}
CPU = 'window-path-oracle/explicit-cpu/'


def check_source(read, base):
    patch = (ROOT/'seed_goal_handback.patch').read_text()
    changed = [s.removeprefix('+++ b/') for s in patch.splitlines() if s.startswith('+++ b/')]
    names = set(base.namelist())
    diff = []
    for name in changed:
        member = 'source/' + name
        old = base.read(member).decode().splitlines(True) if member in names else []
        diff.extend(unified_diff(old, read(member).decode().splitlines(True),
                                 'a/'+name if member in names else '/dev/null', 'b/'+name))
    require(''.join(diff) == patch, 'source differs from published patch')
    for member in names:
        if member.startswith(('source/', 'original/')) and not member.endswith('/'):
            if member.removeprefix('source/') not in changed:
                require(read(member) == base.read(member), member)


def ordered(log):
    return [s for s in log.splitlines() if s.startswith(('hr_window_mode\t', 'hr_live_indexed '))]


def check_goal(receipt, logged, window_path, rows, probes, dense, checked, effects, indexed):
    window, prefix, key, length, border = logged
    last = rows[-1]
    require(len(rows) == len(probes) == prefix + 1 and key == (last[1] << 32 | last[0])
            and not (last[2] or last[4] or probes[-1]), 'scalar goal pop')
    require(len(window_path) == 4*length and length > 0 and
            receipt == struct.pack('<III', last[0], last[1], length) + window_path.tobytes(),
            'returned goal key, length or path')
    remaining, _ = scalar_queue(dense, rows)
    nx, ny = struct.unpack_from('<II', dense, 12)
    x0, y0, x1, y1 = struct.unpack_from('<4I', dense, 32)
    met_edge = any(r[0] % nx in (x0, x1) or r[0] // nx % ny in (y0, y1) for r in rows)
    require(border == int(met_edge), 'border accounting')
    ordered_keys = b''.join(struct.pack('<II', r[0], r[1]) for r in rows)
    require(indexed.split()[-2:] == [str(len(rows)), sha256(ordered_keys).hexdigest()], 'scalar pop digest')
    terminal = sum(r[-2] for r in checked)
    require(all(r[-1] for r in checked) and effects ==
            [window, len(rows), sum(r[4] for r in rows), terminal, len(checked)-terminal, 0],
            'complete host effects')
    return dict(window=window, prefix=prefix, key=key, path_nodes=length, source=words(window_path)[0],
                goal=last[0], border=border, remaining_keys=len(remaining),
                offers=sum(r[2] for r in rows), probes=sum(map(len, probes)), effects=effects[1:])


def check(read, *, imported=True):
    for name, pin in CONTROLS.items():
        require(sha256((ROOT/name).read_bytes()).hexdigest() == pin, name)
    with (ZipFile(ROOT/'seed_coupled_route.zip') as prev, ZipFile(ROOT/'m5-seed-edge-demand.zip') as scalar,
          ZipFile(ROOT/'m4-path-only-exit.zip') as oracle):
        check_source(read, prev)
        new = read('checks/video.log').decode()
        old = prev.read('checks/video.log').decode()
        ref = scalar.read('scalar/checks/video.log').decode()
        settings = json.loads(read('settings.json'))
        before = json.loads(prev.read('settings.json'))
        start = json.loads(read('started.json'))
        proc = json.loads(read('process.json'))
        names = {'hyperroute', 'fused-router', 'kicad-cli'}
        require(not any(p['name'] in names for p in json.loads(read('processes-before-route.json'))),
                'Mac lane occupied before route')
        active = [p for p in json.loads(read('processes-during-route.json')) if p['name'] in names]
        require(active == [dict(name='hyperroute', pid=start['pid'], ppid=start['parent'],
                                command=' '.join(settings['command']))], 'route ancestry')
        require(proc['returncode'] == 2 and proc['command'] == settings['command'] and
                before['command'][1:] == settings['command'][1:] and settings['host'] == before['host'] and
                settings['board_pins'] == before['board_pins'] and settings['env'] == before['env'] and
                sha256(read('build/hyperroute')).hexdigest() == settings['binary'], 'binary or control')
        report = json.loads(read('checks/video.json'))
        require(report['workers'] == 1 and report['large_pages']['status'] == 'unsupported', 'route settings')
        with TemporaryDirectory() as tmp:
            path = Path(tmp)/'video.ses'
            for fetch, stem in ((read, 'checks/video'), (prev.read, 'original/video-1-cpu'),
                                (prev.read, 'checks/video'), (scalar.read, 'scalar/checks/video'),
                                (oracle.read, CPU+'checks/video-0-cpu')):
                require(logical_report(json.loads(fetch(stem+'.json'))) == logical_report(report), 'full report')
                path.write_bytes(fetch(stem+'.ses'))
                require(session_hash(path) == settings['board_pins']['session'], 'canonical scalar copper')
        require(len(ordered(new)) == 2*22410 and ordered(new) == ordered(ref) == ordered(old),
                'ordered window modes and digests')
        indexed = [s for s in ordered(new) if s.startswith('hr_live_indexed ')]
        orig_log = oracle.read(CPU+'checks/video-0-cpu.log').decode()
        require(indexed == [s for s in orig_log.splitlines() if s.startswith('hr_live_indexed ')],
                'original scalar window digests')
        meta = json.loads(oracle.read('original-streams.json'))
        raw = read('seed_goal_handback_paths.bin')
        require(raw == oracle.read(meta['pathname']) and sha256(raw).hexdigest() == meta['sha256'], 'path stream')
        summary = json.loads(oracle.read('summary.json'))
        all_paths = list(paths(raw, len(indexed), summary['board_nodes']))
        goals = ledger(new, 'hr_seed_goal')
        effects = ledger(new, 'hr_goal_effects')
        proposals = [r[:-1] for r in ledger(new, 'hr_seed_proposal')]
        require(len(proposals) == 24 and proposals == [r[:-1] for r in ledger(old, 'hr_seed_proposal')],
                'ordered proposals')
        goal_windows = [w for w, proposed, accepted, stop in proposals if stop == 5 and accepted == proposed]
        require(goal_windows == [16982] == [r[0] for r in goals] == [r[0] for r in effects]
                and not ledger(new, 'hr_seed_empty'), 'extra or missing complete handback')
        for tag in ('hr_checked_edge', 'hr_neighbor_entry', 'hr_cold_seed'):
            require(ledger(old, tag) == ledger(new, tag), tag)
        for tag in ('hr_patch_batch', 'hr_patch_commit'):
            require(ledger(new, tag) == [r for r in ledger(old, tag) if r[0] not in goal_windows], tag)
        with ZipFile(ROOT/'m4-pop-callbacks.zip') as callbacks:
            callback_log = callbacks.read('audit/checks/video-0-metal.log').decode()
        require(indexed == [s for s in callback_log.splitlines() if s.startswith('hr_live_indexed ')],
                'callback window digests')
        counters = by_window(callback_log, 'hr_callbacks')
        requests = defaultdict(lambda: defaultdict(list))
        for w, at, *edge in ledger(ref, 'hr_scalar_edge'):
            requests[w][at].append(edge)
        checks = by_window(new, 'hr_checked_edge')
        handbacks, denials = [], []
        for w, proposed, accepted, stop in proposals:
            stem = f'{w}-0'
            for name in (f'tiles-{stem}.bin', f'audit-{stem}.bin', f'probes-{stem}.bin',
                         f'tiles-{stem}.device', f'wire-{stem}.bin'):
                require(read(name) == prev.read(name), name)
            name = f'return-{stem}.bin'
            prior = prev.read(name)
            frame = read(name)
            require(frame.startswith(prior), 'proposal bytes changed')
            code, rows, probes, masks = decode(prior)
            reference = decode_rows(words(scalar.read(f'scalar/patch-{stem}.oracle')))
            h = probe_rows(scalar.read(f'scalar/patch-{stem}.probes'))
            require(code == stop and len(rows) == proposed and rows[:accepted] == reference[:accepted]
                    and probes[:accepted] == h[:accepted], 'scalar prefix')
            checked = checks.pop(w, [])
            verify_edges(rows, masks, accepted, requests[w], checked)
            dense = read(f'tiles-{stem}.bin')
            if w in goal_windows:
                i = goal_windows.index(w)
                handbacks.append(check_goal(frame[len(prior):], goals[i], all_paths[w], reference, h,
                                            dense, checked, effects[i], indexed[w]))
                require(goals[i][1] == accepted, 'goal acceptance count')
                counts, = counters[w]
                require(counts[0] == effects[i][1] and counts[1] == effects[i][-1] and
                        counts[4] == effects[i][2] and counts[5:7] == [0, 0], 'original scalar callbacks')
            else:
                require(frame == prior, 'unexpected goal receipt')
            if accepted < proposed:
                heap, expanded = scalar_queue(dense, rows[:accepted])
                successor = next(k for k in heap if not expanded(k & 0xffffffff))
                r = reference[accepted]
                require(successor == (r[1] << 32 | r[0]), 'next scalar key after denial')
                denials.append(dict(window=w, retained=accepted, rejected=proposed-accepted,
                                    denied=checked[-1], next_key=successor))
        require(not checks and len(denials) == 1 and denials[0]['window'] == 4956, 'extra or missing cut')
        imported_result = None
        if imported:
            imported_result = json.loads(read('import.json'))
            require(imported_result == json.loads(scalar.read('scalar/import.json')) ==
                    dict(kicad='10.0.8', **settings['board_pins']) ==
                    dict(kicad='10.0.8', **json.loads(oracle.read(CPU+'imports/video.json'))), 'fresh KiCad import')
        negotiation = sum(p['seconds'] for p in report['phases'] if p['phase'].startswith('negotiate '))
        chance, = (p['seconds'] for p in report['phases'] if p['phase'] == 'second chance')
        return dict(windows=len(all_paths), succeeded=sum(bool(p) for p in all_paths),
                    exhausted_or_failed=sum(not p for p in all_paths), path_sha256=meta['sha256'],
                    goals=handbacks, denials=denials, proposed=sum(v[1] for v in proposals)+len(goals),
                    retired=sum(v[2] for v in proposals)+len(goals), discarded=sum(v[1]-v[2] for v in proposals),
                    expansions=report['expansions'], scalar_copper=settings['board_pins']['session'],
                    fresh_import=imported_result, negotiation_s=negotiation, second_chance_s=chance,
                    phase_sum_s=negotiation+chance, router_s=report['seconds'], whole_s=proc['wall_ns']/1e9)


if __name__ == '__main__':
    path = Path(sys.argv[1])
    if path.is_dir():
        result = check(lambda n: (path/n).read_bytes(), imported='--before-import' not in sys.argv)
    else:
        pins = json.loads((ROOT/'seed_goal_handback_pins.json').read_bytes())
        require(sha256(path.read_bytes()).hexdigest() == pins['archive_sha256'], 'archive pin')
        with ZipFile(path) as z:
            result = check(z.read)
    print(json.dumps(result, indent=2))
