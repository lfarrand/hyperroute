# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reprice each pending corner from the entry snapshot and replay the ordered commit."""
from bisect import insort
from collections import Counter
import csv
from dataclasses import dataclass, field
import json
import math
import struct
from zipfile import ZipFile

from backward_global_evidence import f32, keys
from block_dictionary import ROOT, pinned
from packed_region_evidence import unpack
from radeon_split_evidence import study as split_study
from spatial_refill import RegionStore, addresses

EXITS = ("full", "priority", "origin", "square", "site", "limit", "stop")


def bits(value):
    return struct.unpack("<I", struct.pack("<f", value))[0]


def number(word):
    return struct.unpack("<f", struct.pack("<I", word))[0]


def rank_hash(ranked):
    value = 14695981039346656037
    for key, node in ranked:
        for word in (node, key):
            value = ((value ^ word)*1099511628211) & 0xffffffffffffffff
    return value


@dataclass
class Proposal:
    state: int = 0
    distance: float = 0.0
    actions: list = field(default_factory=list)


class Command:
    def __init__(self, store, raw, shape):
        self.store = store
        self.v, self.sq, self.cells, self.sites, self.occ = store.tables
        self.c = struct.unpack_from("<22i3I3f", raw)
        self.shape = shape
        self.spans = list(struct.iter_unpack("<3i", raw[-12*self.c[18]:])) if self.c[18] else []
        self.grid = self.c[5]
        self.plane = self.grid*self.c[23]

    def via(self, actions, layer, x, y):
        c = self.c
        index = layer*self.plane + y*self.grid+x
        _, _, _, _, price, cached, called, written = struct.unpack("<5f3I", self.sq[index])
        if cached:
            return price
        if math.isnan(price):
            price = math.inf
            x0, y0 = max(4*x, c[10]), max(4*y, c[11])
            for yy in range(y0, min(4*y+3, c[13])+1):
                for xx in range(x0, min(4*x+3, c[12])+1):
                    at = yy*4*self.grid+xx
                    eligible, occ, history = struct.unpack("<2If", self.cells[layer*16*self.plane+at])
                    if not eligible:
                        continue
                    flag = 1 << (4*(yy-y0)+xx-x0)
                    called |= flag
                    valid, value, owner = struct.unpack("<3I", self.sites[at])
                    if not valid:
                        value = 0 if owner else 65535
                        if owner and (c[19] or c[25] > 0):
                            for dy, left, right in self.spans:
                                sy = yy+dy
                                if 0 <= sy < self.shape[1]:
                                    for sx in range(max(0, xx+left), min(self.shape[0]-1, xx+right)+1):
                                        value = max(value, struct.unpack("<H", self.occ[sy*4*self.grid+sx])[0])
                            if c[19] and value:
                                value = 1
                        written |= flag
                        actions.append((2, at, min(value, 65534) if owner else 65535))
                    if not owner or (value == 65535 and not written & flag) or (c[19] and value):
                        continue
                    cost = f32(1+history)
                    if not c[19]:
                        cost = f32(cost*f32(1+f32(c[25]*max(occ,value))))
                    price = min(price, f32(c[26]*cost))
                    if price <= c[26]:
                        price = c[26]
                        break
                if price <= c[26]:
                    break
        actions.append((3, index, bits(price), called, written))
        return price

    def price(self, key, node):
        c = self.c
        if node not in self.v:
            return Proposal(1)
        _, flags, _, d, _ = struct.unpack("<3I2f", self.v[node])
        if flags & 4:
            return Proposal(4)
        layer, rem = divmod(node, self.plane)
        y, x = divmod(rem, self.grid)
        squares = [(xx, yy) for yy in range(max(c[7], y-1), min(c[9], y)+1)
                   for xx in range(max(c[6], x-1), min(c[8], x)+1)]
        if any(yy*self.grid+xx not in self.sq for xx, yy in squares):
            return Proposal(2)
        if flags & 1 or (c[21] and number(key) >= c[27]):
            return Proposal(3)
        p = Proposal(distance=d)
        if not (c[22] >> layer) & 1:
            for xx, yy in squares:
                h, v, diag, track = struct.unpack_from("<4f", self.sq[layer*self.plane+yy*self.grid+xx])
                if math.isfinite(track):
                    dx = 1 if x == xx else -1
                    dy = self.grid if y == yy else -self.grid
                    for step, scale in ((dx,h), (dy,v), (dx+dy,diag)):
                        p.actions.append((1, node+step, bits(f32(d+f32(scale*track)))))
        if c[20]:
            for xx, yy in squares:
                price = self.via(p.actions, layer, xx, yy)
                if not math.isfinite(price):
                    continue
                for dest in range(c[4]):
                    if dest == layer:
                        continue
                    target = dest*self.plane+rem
                    source = struct.unpack_from("<I", self.v[target], 4)[0] & 1
                    track = struct.unpack_from("<f", self.sq[dest*self.plane+yy*self.grid+xx], 12)[0]
                    if source or math.isfinite(track):
                        p.actions.append((1, target, bits(f32(d+price))))
        return p

    def conflict(self, proposal):
        for kind, index, *_ in proposal.actions:
            if kind == 2 and struct.unpack_from("<I", self.sites[index])[0]:
                return 4
            if kind == 3 and struct.unpack_from("<I", self.sq[index],20)[0]:
                return 3
        return 0

    def reconcile(self, proposal):
        """Merge redundant first-use writes, preserving exact price and memo bits."""
        actions = []
        sites = []
        saved = Counter()
        for action in proposal.actions:
            kind, index, *payload = action
            if kind == 2:
                sites.append(action)
                continue
            if kind == 1:
                if sites:
                    raise ValueError("site journal interrupted before square completion")
                actions.append(action)
                continue
            price, called, written = payload
            cached_price, cached = struct.unpack_from("<2I", self.sq[index], 16)
            if cached:
                if cached_price != price:
                    return 3, [], Counter()
                saved["square"] += 1
                saved["square_site"] += len(sites)
            else:
                y, x = divmod(index % self.plane, self.grid)
                x0, y0 = max(4*x, self.c[10]), max(4*y, self.c[11])
                for _, at, proposed in sites:
                    valid, value, owner = struct.unpack("<3I", self.sites[at])
                    if not valid:
                        actions.append((2, at, proposed))
                        continue
                    # A stored 65534 can represent a larger unsaturated occupancy
                    # used by the first evaluation. Keep that case on the retry path.
                    if value != proposed or (owner and value == 65534):
                        return 4, [], Counter()
                    yy, xx = divmod(at, 4*self.grid)
                    bit = 1 << (4*(yy-y0)+xx-x0)
                    if not (written & called & bit):
                        raise ValueError("unrecorded fine-site write")
                    written ^= bit
                    saved["site"] += 1
                actions.append((3,index,price,called,written))
            sites.clear()
        if sites:
            raise ValueError("incomplete square journal")
        return 0, actions, saved

    def execute(self, queue, width, merge):
        pops, journal, ledger = [], [], []
        attempts = Counter()
        reason = 0
        def mutate(kind, index, *payload):
            self.store.update(kind, index, struct.pack(f"<{len(payload)}I", *payload))
            journal.extend([(index<<2)|kind, *payload])

        while len(pops) < self.c[24] and not reason and queue:
            ranked = queue[:width]
            proposals = [self.price(*pair) for pair in ranked]
            attempts.update(a[0] for p in proposals for a in p.actions)
            mask = retired = exit_kind = 0
            for i, ((priority,node), p) in enumerate(zip(ranked, proposals, strict=True)):
                if queue[0] != (priority,node):
                    exit_kind = 1
                    break
                record = self.v.get(node)
                if record and struct.unpack_from("<I",record,4)[0] & 4:
                    queue.pop(0)
                    retired += 1
                    continue
                if p.state == 4:
                    exit_kind = 2
                    break
                if p.state:
                    reason, exit_kind = p.state, 6
                    break
                if record[12:16] != struct.pack("<f", p.distance):
                    exit_kind = 2
                    break
                if merge:
                    exit_kind, actions, saved = self.reconcile(p)
                    attempts.update(saved)
                else:
                    actions = p.actions
                    exit_kind = self.conflict(p)
                if exit_kind:
                    break
                queue.pop(0)
                retired += 1
                mask |= 1 << i
                pops.append((node,priority,bits(p.distance)))
                mutate(0,node)
                for kind, index, *payload in actions:
                    if kind != 1:
                        mutate(kind, index, *payload)
                        continue
                    dest, flags, _, previous, h = struct.unpack("<3I2f", self.v[index])
                    d = number(payload[0])
                    if not flags & 2 or d < previous:
                        key = bits(f32(d+h))
                        insort(queue,(key,dest))
                        mutate(1,index,payload[0],key)
                if len(pops) == self.c[24]:
                    exit_kind = 5
                    break
            if not retired and not reason:
                raise ValueError("unproductive speculative retry")
            ledger.append((len(ranked), retired, mask, exit_kind, rank_hash(ranked)))
        if not queue and len(pops)<self.c[24]:
            reason = 1
        status = (len(pops),reason,queue[0][1] if queue else 0xffffffff,len(queue))
        words = [*status,len(journal),*(w for pop in pops for w in pop),*journal]
        return struct.pack(f"<{len(words)}I", *words), ledger, attempts


def replay(read, width, *, merge=False, device_merge=False):
    rows = []
    with ZipFile(ROOT/"m4-backward-prefetch.zip") as a:
        pins = json.loads(a.read("archive-sha256.json"))
        def original(name):
            return pinned(a, pins, name)
        report = json.loads(original("audit/checks/video-0-metal.json"))
        shape = report["grid_nx"], report["grid_ny"]
        for row in csv.DictReader(original("prefixes.csv").decode().splitlines()):
            b, part = int(row["build"]), int(row["dispatch"])
            if part == 1:
                store = RegionStore()
                queue = keys(original(f"global-{b}-initial.bin"))
            stem = f"{b}-part-{part}.bin"
            raw = original("region-"+stem)
            regions = [raw]+[original(f"extra-{b}-part-{part}-{i}.bin") for i in range(int(row["regions"])-1)]
            all_indices = [addresses(struct.unpack_from("<28I", data)) for data in regions]
            union = [set().union(*group) for group in zip(*all_indices, strict=True)]
            unpack(read("packed-"+stem),store,union)
            answer, ledger, attempts = Command(store,raw,shape).execute(queue,width,merge)
            if answer != read("answer-"+stem) or answer != original("changes-"+stem)[64:]:
                raise ValueError("independent priced mutations, keys, or status differ")
            if width == 32 and merge == device_merge and list(struct.iter_unpack("<4IQ",read("wave-"+stem))) != ledger:
                raise ValueError("device batch ledger differs")
            counts = Counter(EXITS[r[3]] for r in ledger)
            rows.append(dict(build=b, window=int(row["window"]), dispatch=part, width=width,
                             merge=int(merge), batches=len(ledger), proposed=sum(r[0] for r in ledger),
                             retired=sum(r[1] for r in ledger), settled=sum(r[2].bit_count() for r in ledger),
                             speculative_offers=attempts[1], speculative_sites=attempts[2],
                             speculative_squares=attempts[3], merged_squares=attempts["square"],
                             discarded_square_sites=attempts["square_site"], merged_sites=attempts["site"], **{k:counts[k] for k in EXITS}))
            if int(row["entry"])+int(row["settled"]) == 8448:
                if queue != keys(original(f"global-{b}-final.bin")):
                    raise ValueError("complete independently reconstructed queue differs")
    return rows


def study(read, log, *, merge=False):
    rows = split_study(read, log)
    schedule = replay(read,32,merge=merge,device_merge=merge)
    for row, measured in zip(rows,schedule,strict=True):
        if any(row[k] != measured[k] for k in ("build","dispatch","settled")):
            raise ValueError("wrong dispatch")
        row.update(measured, ledger_bytes=4+24*measured["batches"])
    return rows


def ranking_work(read, rows):
    """Count generated keys briefly removed and restored by the device's rank step."""
    import heapq
    from radeon_split_evidence import SplitQueue
    from resident_regions_evidence import records

    out = []
    for row in rows:
        b, part = row["build"], row["dispatch"]
        if part == 1:
            q = SplitQueue(keys(read(f"global-{b}-initial.bin")))
        stem = f"{b}-part-{part}.bin"
        pops, events, _ = records(bytes(64)+read("answer-"+stem))
        pop_keys = iter((k, n) for n, k, _ in struct.iter_unpack("<3I", pops))
        offers = []
        for kind, node, payload in events:
            if kind == 0:
                offers.append([])
            elif kind == 1:
                _, key = struct.unpack("<2I", payload)
                offers[-1].append((key,node))
        accepted = iter(offers)
        generated_ranked = generated_retired = pushes = 0
        for issued, retired, mask, _, digest in struct.iter_unpack("<4IQ",read("wave-"+stem)):
            ranked = q.ordered()[:issued]
            if rank_hash(ranked) != digest:
                raise ValueError("device ranked other keys")
            cursor = q.cursor
            for k in ranked:
                if cursor < len(q.seed) and q.seed[cursor] == k:
                    cursor += 1
                else:
                    generated_ranked += 1
            for i in range(retired):
                before = q.cursor
                if q.pop() != ranked[i]:
                    raise ValueError("device retired another key")
                generated_retired += before == q.cursor
                if mask & (1<<i):
                    if next(pop_keys) != ranked[i]:
                        raise ValueError("different settled key")
                    for key in next(accepted):
                        heapq.heappush(q.generated, key)
                        pushes += 1
        if (next(pop_keys,None) is not None or next(accepted,None) is not None or
                (len(q.generated),q.cursor)!=(row["generated_after"],row["seed_after"])):
            raise ValueError("incomplete queue journal")
        out.append(dict(build=b,window=row["window"],dispatch=part,merge=row["merge"],batches=row["batches"],
                        generated_rank_pop_reinsert_pairs=generated_ranked,
                        generated_committed_pops=generated_retired,generated_committed_pushes=pushes))
    return out
