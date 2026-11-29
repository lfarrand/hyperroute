# SPDX-License-Identifier: AGPL-3.0-or-later
"""Issue and independently replay two archived forward-prefix rollback certificates."""
from collections import defaultdict
from dataclasses import dataclass
from hashlib import sha256
import struct
from zipfile import ZipFile

from cold_seed_evidence import probe_rows
from corner_batch_bound import as_csv
from direct_refill_evidence import ROOT, ledger, words
from patch_frontier_evidence import decode_rows

# Kept rows, boundary cause, direction (255 for rekey), first discarded key.
HEADER = struct.Struct('<HBBQ')
NEAR, TERMINAL, REKEY = 1, 2, 3
CAUSE = {NEAR: 'near denial', TERMINAL: 'terminal denial', REKEY: 'rekey'}
CERT_BYTES = HEADER.size + sha256().digest_size


def pack(values):
    return struct.pack(f'<{len(values)}I', *values)


def key(row):
    return row[0] | row[1] << 32


@dataclass(frozen=True)
class Entry:
    # Packet includes net, generation, window, part, grid, queue and initial labels.
    packet: bytes
    start: int
    epoch: int  # Host token for the exact heuristic stage / invalidation epoch.
    rows: tuple
    probes: tuple
    masks: tuple
    stop: int

    def identity(self):
        if not 0 < len(self.rows) <= 65535 or len(self.rows) != len(self.probes) or len(self.rows) != len(self.masks):
            raise ValueError('invalid proposal length')
        h = sha256(b'HyperRoute/rollback/v1\0')
        h.update(sha256(self.packet).digest())
        h.update(pack((self.start, self.epoch, self.stop, len(self.rows))))
        for row, probes, mask in zip(self.rows, self.probes, self.masks, strict=True):
            if len(row) < 7 or len(row) != 7 + 6*row[2] or row[2] > 11 or len(probes) > 11 or not 0 <= mask <= 255:
                raise ValueError('invalid proposal row')
            h.update(pack((*row, len(probes), *probes, mask)))
        return h.digest()


@dataclass(frozen=True)
class Reference:
    rows: tuple
    probes: tuple
    edges: dict  # Absolute pop -> ordered (node, direction, terminal, allowed).
    rekey_before: int | None  # Absolute next pop, before taking any old-stage effects.


@dataclass(frozen=True)
class Retired:
    rows: tuple
    probes: tuple
    edges: tuple  # Ordered cache-affecting calls grouped by committed expansion.

    def writes(self):
        """Replay the host-visible write journal for the prefix, preserving repeated writes."""
        for row, probes, edges in zip(self.rows, self.probes, self.edges, strict=True):
            yield ('expand', key(row))  # debit one expansion and mark the node expanded
            for edge in edges:
                yield ('geometry', *edge)
            for node in probes:
                yield ('heuristic', node)
            for i in range(7, len(row), 6):
                node, priority, *label = row[i:i+6]
                yield ('label', node, *label)
                yield ('push', priority << 32 | node)
            yield ('via', row[3], row[4])  # assign validity, add miss count
            yield ('site', row[0], row[5], row[6])  # site indexed by node modulo plane size


def seal(entry, header, checked):
    # Checked includes the successful checks on the rejected row and the denial.
    # Those reads authenticate the boundary but retire no cache or counter writes.
    h = sha256(entry.identity() + header)
    for event in checked:
        h.update(pack(event))
    return header + h.digest()


def issue(entry, checked, rekey_before=None):
    """Issuer sees the candidate's read-only checks or its host invalidation event."""
    if rekey_before is None:
        if not checked or checked[-1][-1] != 0 or any(not e[-1] for e in checked[:-1]):
            raise ValueError('expected exactly one final denial')
        at, node, direction, terminal, _ = checked[-1]
        kept = at - entry.start
        cause = TERMINAL if terminal else NEAR
    else:
        kept, cause, direction = rekey_before - entry.start, REKEY, 255
    if not 0 <= kept < len(entry.rows):
        raise ValueError('boundary outside proposal')
    if cause != REKEY and node != entry.rows[kept][0]:
        raise ValueError('unexpected denial node')
    header = HEADER.pack(kept, cause, direction, key(entry.rows[kept]))
    return seal(entry, header, checked)


def replay(cert, entry, reference, live_packet, live_epoch, live_start):
    """Pure verifier. Exposes the complete accepted journal only after all checks pass."""
    if (len(cert) != CERT_BYTES or entry.packet != live_packet
            or (entry.epoch, entry.start) != (live_epoch, live_start)):
        raise ValueError('stale command identity or invalid certificate size')
    checked, edges = [], []
    for i, row in enumerate(entry.rows):
        at = entry.start + i
        if reference.rekey_before is not None and reference.rekey_before < at:
            raise ValueError('entry starts after rekey')
        if reference.rekey_before == at:
            # This is the discarded old-stage key, never the first fine-stage key.
            if i >= len(reference.rows) or key(row) != key(reference.rows[i]):
                raise ValueError('old-stage boundary key differs')
            cause, direction = REKEY, 255
            break
        if i >= len(reference.rows) or key(row) != key(reference.rows[i]):
            raise ValueError('scalar pop key differs')
        calls = reference.edges.get(at, ())
        requested = [d for d in range(8) if entry.masks[i] & (1 << d)]
        for j, (node, direction, terminal, allowed) in enumerate(calls):
            if (j >= len(requested) or requested[j] != direction or row[0] != node
                    or terminal not in (0, 1) or allowed not in (0, 1)):
                raise ValueError('request mask or scalar edge differs')
            checked.append((at, node, direction, terminal, allowed))
            if not allowed:
                cause = TERMINAL if terminal else NEAR
                break
        else:
            if len(requested) != len(calls):
                raise ValueError('extra requested edge')
            if (row != reference.rows[i] or i >= len(reference.probes)
                    or entry.probes[i] != reference.probes[i]):
                raise ValueError('retired label, counter, offer or probe differs from scalar')
            edges.append(tuple(calls))
            continue
        break
    else:
        raise ValueError('trusted replay found no rollback')
    expected = HEADER.pack(i, cause, direction, key(entry.rows[i]))
    if cert != seal(entry, expected, checked):
        raise ValueError('certificate differs from replay')
    return Retired(entry.rows[:i], entry.probes[:i], tuple(edges))


def archived(denial):
    """Read the independent scalar and issuer observations from different route arms."""
    window, arm, fname = ((4956, 'full', 'm5-seed-edge-demand.zip') if denial else
                          (19950, 'fused', 'm5-fused-bound-rekey.zip'))
    stem = f'{window}-0'
    with ZipFile(ROOT / fname) as run:
        def read(name):
            return run.read(f'{arm}/{name}')
        live = read('checks/video.log').decode()
        scalar = run.read('scalar/checks/video.log').decode()
        packet = read(f'tiles-{stem}.bin')
        data = words(read(f'tiles-{stem}.device'))
        rows = tuple(decode_rows(data[2:]))
        probes = tuple(probe_rows(read(f'probes-{stem}.bin')))
        [(w, part, start, count)] = [v for v in ledger(live, 'hr_neighbor_entry') if v[0] == window]
        fields = struct.unpack_from('<30I', packet)
        if (w, part) != fields[1:3] or count != data[0] or len(rows) != count:
            raise ValueError('entry identity or proposal length differs')
        edges = defaultdict(list)
        if denial:
            masks = words(read(f'requests-{window}.bin'))
            checked = [tuple(v[1:]) for v in ledger(live, 'hr_checked_edge') if v[0] == window]
            for w, at, *edge in ledger(scalar, 'hr_scalar_edge'):
                if w == window:
                    edges[at].append(tuple(edge))
            original = tuple(decode_rows(words(run.read(f'scalar/patch-{stem}.oracle'))))
            probe_ref = tuple(probe_rows(run.read(f'scalar/patch-{stem}.probes')))
            observed_rekey = trusted_rekey = None
        else:
            [(w, at, used, ready, slots)] = ledger(live, 'hr_transition_enter')
            [(sw, scalar_at, *empty)] = ledger(scalar, 'hr_transition_enter')
            if ((w, ready, at, slots) != (window, count, start + used - 1, fields[15]//8)
                    or sw != window or empty != [0, 0, 0]
                    or ledger(live, 'hr_transition_fine') != [[window, 0, 0, 0]]):
                raise ValueError('unexpected transition or surviving directory')
            observed_rekey, trusted_rekey = at + 1, scalar_at + 1
            # This older arm has no speculative geometry requests. The original CPU
            # capture starts at expansion 8193; the forced trigger occurs after 8226.
            with ZipFile(ROOT / 'm4-patch-frontier.zip') as old:
                original = tuple(decode_rows(words(old.read(f'capture/patch-{stem}.oracle')))[start-8193:])
            # Each offer requires a probe. Commit counts independently establish that
            # these two rows have no extra probes, so their destinations follow the offers.
            probe_ref = tuple(row[7::6] for row in original)
            masks, checked = (0,)*count, []
        entry = Entry(packet, start, fields[22], rows, probes, masks, data[1])
        control = Reference(original, probe_ref, edges, trusted_rekey)
        cert = issue(entry, checked, observed_rekey)
        journal = replay(cert, entry, control, packet, entry.epoch, start)
        commits = [v for v in ledger(live, 'hr_patch_commit') if v[0] == window]
        if commits != [[window, part, start+i, key(r), r[2], r[4], len(p)]
                       for i, (r, p) in enumerate(zip(journal.rows, journal.probes, strict=True))]:
            raise ValueError('host retired different writes or boundary')
    return entry, control, cert, journal


def study():
    result = []
    for denial in (True, False):
        entry, _, cert, journal = archived(denial)
        keep, cause, direction, boundary = HEADER.unpack_from(cert)
        p = struct.unpack_from('<30I', entry.packet)
        result.append(dict(window=p[1], part=p[2], net=p[6], generation=p[7], epoch=entry.epoch,
                           start=entry.start, proposed=len(entry.rows), retired=keep, discarded=len(entry.rows)-keep,
                           cause=CAUSE[cause], boundary_key=boundary, direction='' if cause == REKEY else direction,
                           retired_edges=sum(map(len, journal.edges)), offers=sum(r[2] for r in journal.rows),
                           probes=sum(map(len, journal.probes)), via_misses=sum(r[4] for r in journal.rows),
                           write_events=sum(1 for _ in journal.writes()), certificate_bytes=len(cert),
                           certificate_hex=cert.hex()))
    return result


if __name__ == '__main__':
    print(as_csv(study()), end='')
