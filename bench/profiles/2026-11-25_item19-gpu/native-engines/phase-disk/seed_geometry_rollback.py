# SPDX-License-Identifier: AGPL-3.0-or-later
"""Replay packed first-seed requests through their first invalid row."""
from collections import OrderedDict, defaultdict
from dataclasses import dataclass
import json
import struct
from zipfile import ZipFile

from cold_seed_evidence import probe_rows
from corner_batch_bound import as_csv
from direct_refill_evidence import ROOT, ledger, words
from patch_frontier_evidence import decode_rows
from seed_request_packing import decode, require
from seed_rollback import Entry, Reference, Retired, issue, key, replay


@dataclass(frozen=True)
class Decision:
    count: int
    calls: tuple
    certificate: bytes


def inspect(entry, lookup, rekey_before=None):
    """lookup only inspects geometry. It does not perform a retiring scalar call."""
    checked = []
    if rekey_before is not None and rekey_before < entry.start:
        raise ValueError('stale heuristic stage')
    for i, (row, mask) in enumerate(zip(entry.rows, entry.masks, strict=True)):
        pop = entry.start + i
        if pop == rekey_before:
            return Decision(i, tuple(checked), issue(entry, checked, pop))
        for direction in range(8):
            if mask & (1 << direction):
                kind, allowed = lookup(pop, row[0], direction)
                require(kind in (0, 1) and allowed in (0, 1), 'invalid geometry answer')
                checked.append((pop, row[0], direction, kind, allowed))
                if not allowed:
                    return Decision(i, tuple(checked), issue(entry, checked))
    return Decision(len(entry.rows), tuple(checked), b'')


def scalar_slice(ref, start, i, end):
    return Retired(ref.rows[i:end], ref.probes[i:end],
                   tuple(tuple(ref.edges.get(start+j, ())) for j in range(i, end)))


def verify(entry, ref, decision, packet, epoch, start):
    if decision.certificate:
        out = replay(decision.certificate, entry, ref, packet, epoch, start)
    else:
        require((packet, epoch, start) == (entry.packet, entry.epoch, entry.start), 'stale command')
        n = len(entry.rows)
        require(ref.rekey_before is None or ref.rekey_before >= start+n, 'missing rekey')
        oracle = scalar_slice(ref, start, 0, n)
        require(entry.rows == oracle.rows and entry.probes == oracle.probes, 'scalar row or probe')
        for mask, row, calls in zip(entry.masks, entry.rows, oracle.edges, strict=True):
            requested = [(row[0], d) for d in range(8) if mask & (1 << d)]
            require(requested == [(node, d) for node, d, _, _ in calls]
                    and all(kind in (0, 1) and ok == 1 for _, _, kind, ok in calls), 'scalar geometry')
        out = Retired(entry.rows, entry.probes, oracle.edges)
    require(len(out.rows) == decision.count, 'retirement count')
    checked = [(start+i, *event) for i, edges in enumerate(out.edges) for event in edges]
    boundary = start + decision.count
    if decision.count < len(entry.rows) and ref.rekey_before != boundary:
        for event in ref.edges[boundary]:
            checked.append((boundary, *event))
            if not event[-1]:
                break
    require(tuple(checked) == decision.calls, 'checked scalar transcript')
    return out


def group(log, tag):
    grouped = defaultdict(list)
    for window, *fields in ledger(log, tag):
        grouped[window].append(tuple(fields))
    return grouped


def from_log(entry, observations, capacity):
    # A fresh cache per packet fixes net, grid, width/rules and geometry epoch.
    # The archived endpoint flags select kind through the observed call. A hit
    # still consumes that observation to check the answer against the live run.
    observed = iter(observations)
    cache = OrderedDict()
    hits = 0

    def lookup(pop, node, direction):
        nonlocal hits
        call = next(observed, ())
        require(call[:3] == (pop, node, direction), 'unexpected read-only request')
        kind, allowed = call[3:]
        address = (node, direction, kind)
        if address in cache:
            answer = cache[address]
            require(answer == allowed, 'cached answer disagrees')
            cache.move_to_end(address)
            hits += 1
            return kind, answer
        if capacity:
            if len(cache) == capacity:
                cache.popitem(last=False)
            cache[address] = allowed
        return kind, allowed

    decision = inspect(entry, lookup)
    require(next(observed, None) is None, 'unconsumed preflight answers')
    return decision, hits


def study():
    results = []
    with ZipFile(ROOT/'seed_request_packing.zip') as packed, ZipFile(ROOT/'m5-seed-edge-demand.zip') as source:
        live = packed.read('checks/video.log').decode()
        scalar = source.read('scalar/checks/video.log').decode()
        answers = group(live, 'hr_checked_edge')
        oracle = group(scalar, 'hr_scalar_edge')
        commits = group(live, 'hr_patch_commit')
        entries = group(live, 'hr_neighbor_entry')
        proposals = ledger(live, 'hr_seed_proposal')
        for case, (w, n, accepted, stop, _) in zip(json.loads(source.read('sample.json')), proposals, strict=True):
            stem = f'{w}-0'
            packet = packed.read(f'tiles-{stem}.bin')
            fields = struct.unpack_from('<30I', packet)
            code, rows, probes, masks = decode(packed.read(f'return-{stem}.bin'))
            require(case['window'] == w and fields[1:3] == (w, 0) and entries[w] == [(0, 1, n)]
                    and (code, len(rows)) == (stop, n), 'entry identity')
            entry = Entry(packet, 1, fields[22], tuple(rows), tuple(probes), tuple(masks), code)
            calls = defaultdict(list)
            for at, *event in oracle[w]:
                calls[at].append(tuple(event))
            ref = Reference(tuple(decode_rows(words(source.read(f'scalar/patch-{stem}.oracle')))),
                            tuple(probe_rows(source.read(f'scalar/patch-{stem}.probes'))), calls, None)

            decision, _ = from_log(entry, answers[w], 0)
            cached, hits = from_log(entry, answers[w], 37)
            require(decision == cached and decision.count == accepted, 'packed preflight cut')
            out = verify(entry, ref, decision, packet, entry.epoch, entry.start)
            require(commits[w] == [(0, j, key(r), r[2], r[4], len(p)) for j, (r, p) in
                                   enumerate(zip(out.rows, out.probes, strict=True), 1)], 'live commit')
            # Compare the whole captured scalar continuation as well. No speculative
            # operation from a discarded pop may appear before the shared scalar tail.
            tail = scalar_slice(ref, 1, accepted, len(ref.rows))
            prefix_writes = list(out.writes())
            require(prefix_writes + list(tail.writes()) ==
                    list(scalar_slice(ref, 1, 0, len(ref.rows)).writes()), 'scalar journal')
            bits = sum(mask.bit_count() for mask in masks)
            reads = len(decision.calls)
            edges = [e for events in out.edges for e in events]
            last = decision.calls[-1][0] if reads else 0
            results.append(dict(phase=case['phase'], window=w, proposed=n, retired=accepted,
                                discarded=n-accepted, proposed_requests=bits, readonly_checks=reads,
                                skipped_requests=bits-reads, cache37_hits=hits, last_checked_pop=last,
                                trailing_retired_without_requests=max(0, accepted-last),
                                cut_checks=reads-len(edges), retired_terminal=sum(e[2] for e in edges),
                                retired_near=sum(1-e[2] for e in edges), probes=sum(map(len, out.probes)),
                                offers=sum(r[2] for r in out.rows), via_misses=sum(r[4] for r in out.rows),
                                journal_events=len(prefix_writes), scalar_continuation_rows=len(tail.rows),
                                certificate_hex=decision.certificate.hex()))
    return results


if __name__ == '__main__':
    print(as_csv(study()), end='')
