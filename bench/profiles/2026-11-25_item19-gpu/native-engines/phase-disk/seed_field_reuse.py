# SPDX-License-Identifier: AGPL-3.0-or-later
"""Replay chronological first-seed uploads against a bounded dictionary on each endpoint."""
from collections import Counter, OrderedDict, defaultdict
from copy import copy
from dataclasses import dataclass
import json
import struct
from zipfile import ZipFile

from block_dictionary import ROOT, pinned
from corner_batch_bound import as_csv
from direct_refill_evidence import ledger
from forward_residuals_evidence import PREVIOUS, restore_parent, unpack, words
from plane_packet_evidence import fields

SITE = ('via owner', 'site stamp', 'cached via occupancy', 'site occupancy', 'block occupancy', 'corridor')
NODE = ('g', 'relative parent', 'node stamp', 'flags and pad', 'static cell', 'track count', 'history', 'forbidden')
# Conservative validity for spatial state. A content-only hit still compares the actual
# packed value (format and every byte), including when any spatial state has expired.
BOARD, NET, GENERATION, WINDOW = 0, 1, 2, 4
LIFE = {**dict.fromkeys(('via owner',), NET),
        **dict.fromkeys(('site stamp', 'cached via occupancy', *NODE[:4]), GENERATION),
        **dict.fromkeys(('site occupancy', 'block occupancy', 'corridor', 'track count',
                         'history', 'forbidden', 'halo occupancy'), WINDOW),
        'static cell': BOARD}
CAPACITIES = (64, 256, 1024, 65536)
POLICIES = ('scoped', 'content')
VERSION = 0x53460001
COUNTS = ('dense_bytes', 'metadata_bytes', 'ref_bytes', 'cold_definition_bytes', 'new_definition_bytes',
          'avoided_definition_bytes', 'control_bytes', 'invalidation_bytes', 'new_definitions',
          'retained_definitions', 'local_refs', 'invalidated_slots', 'evicted_slots')


def pack(data):
    return struct.pack(f'<{len(data)}I', *data)


@dataclass
class Layout:
    prefix: tuple
    refs: tuple
    payload: tuple
    names: tuple
    metadata: dict
    copies: int
    tiles: int
    halos: int

    @classmethod
    def parse(cls, w):
        head = w[4:34]
        if len(head) != 30 or w[0] != 1 or head[:1] != (3,) or head[2] or head[5] != 4:
            raise ValueError('expected first-seed vector layout')
        if not head[3] or not head[4] or head[14] != 8 or head[15] % 8 or not 1 <= head[15]//8 <= 81:
            raise ValueError('bad tile dimensions')
        tiles, halos = head[15]//8, head[12]
        copies = 4 if head[17] and not head[16] else 1
        metadata = {'wire header': 4, 'seed header': 30, 'seed keys': 2*head[26],
                    'bend and direction tables': 72+8*head[5], 'via spans': 3*head[25],
                    'via spacing disk': (2*head[20]+1)**2, 'tile ids': tiles,
                    'halo ids': halos, 'halo block occupancy': halos}
        first_ref = sum(metadata.values())
        refs_per_tile = len(SITE) + 4*len(NODE)
        if (w[2]+4+2*halos != first_ref or w[3] != first_ref + tiles*refs_per_tile + halos*copies
                or w[3] > len(w) or w[1] != w[2]+tiles*64*(6+4*9)+halos*(2+64*copies)):
            raise ValueError('unexpected vector extent')
        names = (SITE + NODE*4)*tiles + ('halo occupancy',)*(halos*copies)
        return cls(w[:first_ref], w[first_ref:w[3]], w[w[3]:], names, metadata, copies, tiles, halos)

    def split_payload(self):
        defs = {}
        cursor = 0
        for ref in self.refs:
            if ref in defs:
                continue
            if ref & PREVIOUS or (ref & (PREVIOUS-1)) != cursor:
                raise ValueError('nonlocal cold reference')
            mode = ref >> 27
            _, length = unpack(self.payload, cursor, mode)
            definition = self.payload[cursor:cursor+length]
            if len(definition) != length:
                raise ValueError('truncated definition')
            defs[ref] = (mode, definition)
            cursor += length
        tail = self.bounds(cursor)
        return defs, tail

    def bounds(self, cursor):
        # radeon_prefix_host appends a separate heuristic command after the vector payload.
        tail = self.payload[cursor:]
        if (len(tail) < 16 or tail[:2] != self.prefix[7:9] or tail[8] != self.tiles
                or tail[9] & 0x7fffffff != 4 or tail[15] or tail[10] not in (0, 1)):
            raise ValueError('invalid first-seed bound header')
        size = 16
        if tail[10]:
            if tail[9] >> 31:
                size += self.tiles
                for descriptor in tail[16:16+self.tiles]:
                    if descriptor >> 12 != size-16:
                        raise ValueError('invalid bound descriptor')
                    size += 4 + (descriptor & 4095).bit_count()
            else:
                size += self.tiles*16
        if len(tail) != size:
            raise ValueError('bound extent')
        return tail

    def dense(self, definitions):
        """Scatter the decoded eight fields per layer; the ninth audit word is zero."""
        w = self.prefix
        prefix = w[2]
        nx, ny = w[7:9]
        bx = (nx+7)//8
        raw = [0]*w[1]
        raw[:prefix] = w[4:4+prefix]
        ids = prefix+self.tiles*64*(6+4*9)
        raw[ids:ids+self.halos] = w[4+prefix:4+prefix+self.halos]
        step = 1+64*self.copies
        raw[ids+self.halos::step] = w[4+prefix+self.halos:]
        decoded = {r: unpack(data, 0, mode)[0] for r, (mode, data) in definitions.items()}
        refs = iter(self.refs)
        for base, (stride, _, key, _) in fields(raw):
            if key is None or (key[0] == 'node' and key[-1] == 8):
                continue
            values = decoded[next(refs)]
            if key[0] == 'node' and key[-1] == 1:
                _, tile, layer, _ = key
                x, y = (tile%bx)*8, (tile//bx)*8
                values = [restore_parent(v, (layer*ny+min(ny-1,y+i//8))*nx+min(nx-1,x+i%8))
                          for i, v in enumerate(values)]
            raw[base:base+64*stride:stride] = values
        if next(refs, None) is not None:
            raise ValueError('unused reference')
        return pack(raw)


class Bank:
    """First references update LRU in wire order; local aliases already have a definition."""
    def __init__(self, policy, capacity):
        if policy not in POLICIES or not 0 < capacity < PREVIOUS:
            raise ValueError('unsupported bank')
        self.policy = policy
        self.capacity = capacity
        self.epoch = (0, 0, 0)
        self.lru = OrderedDict()
        self.slots = {}
        self.free = []
        self.next_slot = 0
        self.live_bytes = 0
        self.peak_window_bytes = 0

    def snapshot(self):
        # Slot values and LRU keys are immutable. A rejected replay leaves the old bank usable.
        clone = copy(self)
        clone.slots = self.slots.copy()
        clone.lru = self.lru.copy()
        clone.free = self.free.copy()
        return clone

    def begin(self, layout, stats):
        w = layout.prefix
        epoch = (w[5], w[10], w[11])  # ordinal, net, search generation
        prior, net, generation = self.epoch
        if epoch[0] <= prior:
            raise ValueError('nonchronological packet')
        mask = 0
        if prior and self.policy == 'scoped':
            mask = WINDOW
            if epoch[1] != net:
                mask |= NET
            if epoch[2] != generation or epoch[1] != net:
                mask |= GENERATION
        self.peak_window_bytes = self.live_bytes
        if mask:
            for slot, (key, field) in list(self.slots.items()):
                if mask & LIFE[field]:
                    stats[field]['invalidated_slots'] += 1
                    self.live_bytes -= 4*len(key[1][1])
                    del self.slots[slot], self.lru[key]
                    self.free.append(slot)
        self.epoch = epoch
        return (VERSION + POLICIES.index(self.policy), self.capacity, prior, mask)

    def key(self, field, definition):
        return (field if self.policy == 'scoped' else None, definition)

    def touch(self, field, definition, stats):
        key = self.key(field, definition)
        if key in self.lru:
            self.lru.move_to_end(key)
            return
        if self.free:
            slot = self.free.pop()
        elif self.next_slot < self.capacity:
            slot = self.next_slot
            self.next_slot += 1
        else:
            old_key, slot = self.lru.popitem(last=False)
            self.live_bytes -= 4*len(old_key[1][1])
            stats[self.slots[slot][1]]['evicted_slots'] += 1
        self.slots[slot] = (key, field)
        self.lru[key] = slot
        self.live_bytes += 4*len(definition[1])
        self.peak_window_bytes = max(self.peak_window_bytes, self.live_bytes)


def encode(layout, definitions, bounds, bank):
    stats = defaultdict(Counter)
    header = bank.begin(layout, stats)
    stats['dictionary control'].update(control_bytes=12, invalidation_bytes=4)
    for name, count in layout.metadata.items():
        stats[name].update(metadata_bytes=count*4, dense_bytes=0 if name=='wire header' else count*4)
    stats['audit zero padding']['dense_bytes'] = layout.tiles*4*64*4
    stats['heuristic command']['metadata_bytes'] = 4*len(bounds)
    seen = set()
    refs, payload = [], []
    for field, ref in zip(layout.names, layout.refs, strict=True):
        row = stats[field]
        row.update(ref_bytes=4, dense_bytes=256)
        if ref in seen:
            refs.append(ref)
            row['local_refs'] += 1
            continue
        seen.add(ref)
        definition = definitions[ref]
        size = len(definition[1])*4
        row['cold_definition_bytes'] += size
        slot = bank.lru.get(bank.key(field, definition))
        if slot is None:
            refs.append(ref)
            payload.extend(definition[1])
            row.update(new_definitions=1, new_definition_bytes=size)
        else:
            refs.append(PREVIOUS | slot)
            row.update(retained_definitions=1, avoided_definition_bytes=size)
        bank.touch(field, definition, stats)
    return pack((*header, *layout.prefix, *refs, *payload, *bounds)), stats


def decode(packet, device):
    bank = device.snapshot()
    w = words(packet)
    layout = Layout.parse(w[4:])
    if w[:4] != bank.begin(layout, defaultdict(Counter)):
        raise ValueError('dictionary epoch, reset or capacity mismatch')
    refs, payload = [], []
    seen = set()
    cursor = 0
    for field, ref in zip(layout.names, layout.refs, strict=True):
        if ref in seen:
            refs.append(ref)
            continue
        if ref & PREVIOUS:
            slot = ref ^ PREVIOUS
            if slot not in bank.slots:
                raise ValueError('absent retained slot')
            (domain, definition), _ = bank.slots[slot]
            if domain is not None and field != domain:
                raise ValueError('wrong field domain')
            mode, data = definition
            ref = (mode << 27) | len(payload)
        else:
            if (ref & (PREVIOUS-1)) != len(payload):
                raise ValueError('invalid original definition offset')
            mode = ref >> 27
            _, length = unpack(layout.payload, cursor, mode)
            data = layout.payload[cursor:cursor+length]
            cursor += length
            if len(data) != length:
                raise ValueError('incomplete definition')
        refs.append(ref)
        seen.add(ref)
        payload.extend(data)
        bank.touch(field, (mode, data), defaultdict(Counter))
    bounds = layout.bounds(cursor)
    result = pack((*layout.prefix, *refs, *payload, *bounds))
    device.__dict__.update(vars(bank))
    return result


def study():
    windows, totals = [], defaultdict(Counter)
    with ZipFile(ROOT/'m5-cold-seed-tiles.zip') as archive:
        pins = json.loads(archive.read('archive-sha256.json'))
        cases = json.loads(pinned(archive, pins, 'sample.json'))
        if Counter(c['phase'] for c in cases) != {'negotiation': 12, 'second chance': 12}:
            raise ValueError('expected both 12-window strata')
        for arm in ('full', 'ring'):
            banks = {(p, c): (Bank(p, c), Bank(p, c)) for p in POLICIES for c in CAPACITIES}
            clocks = ledger(pinned(archive, pins, arm+'/checks/video.log').decode(), 'hr_fused_bounds')
            previous = previous_net = previous_generation = 0
            for case, event in zip(cases, clocks, strict=True):
                phase, ordinal = case['phase'], case['window']
                wire = pinned(archive, pins, f'{arm}/wire-{ordinal}-0.bin')
                dense = pinned(archive, pins, f'{arm}/tiles-{ordinal}-0.bin')
                layout = Layout.parse(words(wire))
                definitions, bounds = layout.split_payload()
                if event != [ordinal, 0, len(wire)//4-len(bounds), bounds[10], len(bounds), 0, layout.tiles]:
                    raise ValueError('native bound offset differs')
                if layout.prefix[5] != ordinal or layout.dense(definitions) != dense:
                    raise ValueError(f'{arm} {ordinal}: dense reconstruction differs')
                net, generation = layout.prefix[10:12]
                if len(set(definitions.values())) != len(definitions):
                    raise ValueError('duplicate cold definitions would confound cross-window hits')
                changes = []
                if net != previous_net:
                    changes.append('net')
                if generation != previous_generation:
                    changes.append('generation')
                boundary = (' and '.join(changes) or 'window only') if previous else 'first sample'
                for (policy, capacity), (host, device) in banks.items():
                    prior_slots = len(host.slots)
                    data, stats = encode(layout, definitions, bounds, host)
                    if decode(data, device) != wire:
                        raise ValueError(f'{arm} {ordinal}: cold wire reconstruction differs')
                    total = Counter()
                    for field, counts in stats.items():
                        totals[arm, phase, boundary, policy, capacity, field].update(counts)
                        total.update(counts)
                    if (host.epoch != device.epoch or host.lru != device.lru or host.free != device.free
                            or host.slots != device.slots or host.live_bytes != device.live_bytes
                            or host.live_bytes != sum(4*len(key[1][1]) for key in host.lru)
                            or len(host.slots) > capacity
                            or len(host.slots) != prior_slots + total['new_definitions']
                               - total['invalidated_slots'] - total['evicted_slots']):
                        raise ValueError('dictionary state or slot accounts differ')
                    if (len(layout.refs) != total['local_refs']+total['retained_definitions']+total['new_definitions']
                            or 4*len(layout.refs) != total['ref_bytes'] or len(dense) != total['dense_bytes']
                            or len(wire) != total['metadata_bytes']+total['ref_bytes']+total['cold_definition_bytes']
                            or len(data) != total['metadata_bytes']+total['ref_bytes']+total['new_definition_bytes']
                               +total['control_bytes']+total['invalidation_bytes']
                            or total['cold_definition_bytes'] != total['new_definition_bytes']+total['avoided_definition_bytes']):
                        raise ValueError('field charges differ from packet')
                    windows.append(dict(arm=arm, phase=phase, window=ordinal, net=net, generation=generation,
                                        prior_sample=previous, boundary=boundary, policy=policy,
                                        slots=capacity, live_slots=len(device.slots),
                                        peak_definition_bytes=host.peak_window_bytes, reset_mask=words(data[:16])[3],
                                        original_wire_bytes=len(wire), modeled_wire_bytes=len(data),
                                        **{k: total[k] for k in COUNTS}))
                previous, previous_net, previous_generation = ordinal, net, generation
    field_rows = [dict(arm=arm, phase=phase, boundary=boundary, policy=p, slots=cap, field=f,
                       lifetime={0:'board', 1:'net/class', 2:'search generation', 4:'window'}.get(LIFE.get(f), 'packet'),
                       **{k: counts[k] for k in COUNTS})
                  for (arm, phase, boundary, p, cap, f), counts in sorted(totals.items())]
    return windows, field_rows


if __name__ == '__main__':
    for suffix, rows in zip(('windows', 'fields'), study(), strict=True):
        (ROOT/f'seed_field_reuse_{suffix}.csv').write_text(as_csv(rows))
