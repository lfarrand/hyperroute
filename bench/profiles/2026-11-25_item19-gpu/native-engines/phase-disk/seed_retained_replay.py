# SPDX-License-Identifier: AGPL-3.0-or-later
"""Replay acknowledged retained input and geometry preflight against separate scalar captures."""
from collections import Counter, OrderedDict, defaultdict
from dataclasses import dataclass
from hashlib import sha256
import json
from zipfile import ZipFile

from block_dictionary import ROOT, pinned
from cold_seed_evidence import probe_rows
from corner_batch_bound import as_csv
from direct_refill_evidence import ledger, words
from patch_frontier_evidence import decode_rows
from seed_field_reuse import Bank, Layout, decode, encode
from seed_geometry_rollback import Decision, group, inspect, scalar_slice, verify
from seed_request_packing import decode as read_return, require
from seed_rollback import Entry, Reference, Retired, key


@dataclass(frozen=True, eq=False)
class Live:
    """One local host snapshot. Replacement invalidates outstanding work even on ABA."""
    geometry_epoch: int
    occupancy_epoch: int
    wire: bytes
    start: int


@dataclass
class Sent:
    live: Live
    bank: Bank
    packet: bytes
    counts: Counter


@dataclass
class Checked:
    sent: Sent
    bank: Bank
    edges: OrderedDict
    decision: Decision
    prefix: Retired
    hits: int
    evictions: int


class Replay:
    """Single owner. Only acknowledgment publishes field banks or scalar retirement."""
    def __init__(self, slots=1024, geometry_slots=37):
        require(geometry_slots > 0, 'geometry capacity')
        self.slots = slots
        self.geometry_slots = geometry_slots
        self.live = None
        self.epoch = None
        self.sender = Bank('content', slots)
        self.receiver = Bank('content', slots)
        self.edges = OrderedDict()

    def begin(self, wire, geometry_epoch=0, occupancy_epoch=0, start=1):
        if self.epoch != geometry_epoch:
            # Includes board, mapping, effective geometry/rules and format identity.
            self.sender = Bank('content', self.slots)
            self.receiver = Bank('content', self.slots)
            self.edges = OrderedDict()
            self.epoch = geometry_epoch
        self.live = Live(geometry_epoch, occupancy_epoch, wire, start)
        return self.live

    def send(self):
        require(self.live is not None, 'no live search')
        layout = Layout.parse(words(self.live.wire))
        definitions, bounds = layout.split_payload()
        bank = self.sender.snapshot()
        packet, by_field = encode(layout, definitions, bounds, bank)
        counts = Counter()
        for row in by_field.values():
            counts.update(row)
        return Sent(self.live, bank, packet, counts)

    def check(self, sent, entry, reference, observed, *, source_digest, rekey_before=None):
        require(sent.live is self.live, 'superseded input')
        receiver = self.receiver.snapshot()
        cold = decode(sent.packet, receiver)
        # Covers the auxiliary heuristic command, which is outside the dense image.
        require(cold == self.live.wire, 'receiver cold bytes')
        require(sha256(cold).digest() == source_digest, 'producer wire identity')
        layout = Layout.parse(words(cold))
        definitions, _ = layout.split_payload()
        dense = layout.dense(definitions)
        require(dense == entry.packet and self.live.start == entry.start
                and layout.prefix[4+22] == entry.epoch, 'proposal input or cursor')
        # An additional offline invariant checks every occupied slot and future LRU order.
        require(receiver.epoch == sent.bank.epoch and receiver.slots == sent.bank.slots
                and receiver.lru == sent.bank.lru, 'dictionary disagreement')

        net = layout.prefix[10]
        edges = self.edges.copy()
        observations = iter(observed)
        hits = evictions = 0

        def lookup(pop, node, direction):
            nonlocal hits, evictions
            call = next(observations, ())
            require(call[:3] == (pop, node, direction), 'preflight request')
            kind, current = call[3:]
            address = (net, node, direction, kind)
            if address in edges:
                answer = edges[address]
                require(answer == current, 'stale cached geometry')
                edges.move_to_end(address)
                hits += 1
            else:
                answer = current
                if len(edges) == self.geometry_slots:
                    edges.popitem(last=False)
                    evictions += 1
                edges[address] = answer
            return kind, answer

        decision = inspect(entry, lookup, rekey_before)
        require(next(observations, None) is None, 'extra preflight answer')
        prefix = verify(entry, reference, decision, dense, entry.epoch, self.live.start)
        return Checked(sent, receiver, edges, decision, prefix, hits, evictions)

    def retire(self, checked):
        # A real router needs this identity check and the scalar operations under
        # one owner. begin() models replacement of live host state before commit.
        require(self.live is checked.sent.live, 'stale or already retired')
        self.sender, self.receiver = checked.sent.bank, checked.bank
        self.edges = checked.edges
        self.live = None
        return checked.prefix


def captures():
    with ZipFile(ROOT/'seed_request_packing.zip') as packed, ZipFile(ROOT/'m5-seed-edge-demand.zip') as original:
        packed_pins, original_pins = (json.loads(z.read('archive-sha256.json')) for z in (packed, original))
        live = pinned(packed, packed_pins, 'checks/video.log').decode()
        scalar = pinned(original, original_pins, 'scalar/checks/video.log').decode()
        calls = group(live, 'hr_checked_edge')
        commits = group(live, 'hr_patch_commit')
        entries = group(live, 'hr_neighbor_entry')
        oracle_edges = group(scalar, 'hr_scalar_edge')
        proposals = ledger(live, 'hr_seed_proposal')
        sample = json.loads(pinned(original, original_pins, 'sample.json'))
        for case, (w, n, accepted, stop, _) in zip(sample, proposals, strict=True):
            stem = f'{w}-0'
            cold = pinned(original, original_pins, f'full/wire-{stem}.bin')
            dense = pinned(packed, packed_pins, f'tiles-{stem}.bin')
            raw = pinned(packed, packed_pins, f'return-{stem}.bin')
            code, rows, probes, masks = read_return(raw)
            require(case['window'] == w and entries[w] == [(0, 1, n)]
                    and (n, stop) == (len(rows), code), 'window mismatch')
            header = words(dense[:120])
            require(header[1:3] == (w, 0), 'dense identity')
            entry = Entry(dense, 1, header[22], tuple(rows), tuple(probes), tuple(masks), code)
            edges = defaultdict(list)
            for pop, *event in oracle_edges[w]:
                edges[pop].append(tuple(event))
            reference = Reference(
                tuple(decode_rows(words(pinned(original, original_pins, f'scalar/patch-{stem}.oracle')))),
                tuple(probe_rows(pinned(original, original_pins, f'scalar/patch-{stem}.probes'))), edges, None)
            producer_wire = pinned(packed, packed_pins, f'wire-{stem}.bin')
            yield case, cold, entry, reference, calls[w], commits[w], accepted, len(raw), sha256(producer_wire).digest()


def study():
    session = Replay()
    rows = []
    for case, cold, entry, ref, observed, commits, accepted, return_bytes, source_digest in captures():
        w = case['window']
        session.begin(cold, occupancy_epoch=w)
        sent = session.send()
        checked = session.check(sent, entry, ref, observed, source_digest=source_digest)
        out = session.retire(checked)
        require(len(out.rows) == accepted, 'retired count')
        actual = [(0, j, key(r), r[2], r[4], len(p))
                  for j, (r, p) in enumerate(zip(out.rows, out.probes, strict=True), 1)]
        require(actual == commits, 'captured retiring host')
        retired = list(out.writes())
        tail = scalar_slice(ref, entry.start, accepted, len(ref.rows))
        require(retired + list(tail.writes()) == list(scalar_slice(ref, entry.start, 0, len(ref.rows)).writes()),
                'scalar continuation')
        rows.append(dict(phase=case['phase'], window=w, net=session.sender.epoch[1],
                         generation=session.sender.epoch[2], cold_bytes=len(cold), retained_bytes=len(sent.packet),
                         definition_hits=sent.counts['retained_definitions'],
                         definition_misses=sent.counts['new_definitions'], definition_evictions=sent.counts['evicted_slots'],
                         packed_return_bytes=return_bytes, rollback_certificate_bytes=len(checked.decision.certificate),
                         proposed=len(entry.rows), retired=accepted, discarded=len(entry.rows)-accepted,
                         readonly_calls=len(checked.decision.calls), geometry_hits=checked.hits,
                         geometry_evictions=checked.evictions, retiring_calls=sum(map(len, out.edges)),
                         journal_events=len(retired), scalar_tail_rows=len(tail.rows)))
    return rows


if __name__ == '__main__':
    print(as_csv(study()), end='')
