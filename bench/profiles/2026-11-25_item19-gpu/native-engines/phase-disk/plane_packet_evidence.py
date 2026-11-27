# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check compact uploads against the raw fields and live commits from independent routes."""
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
from zipfile import ZipFile

from long_prefix_evidence import transfer_budget
from patch_frontier_evidence import words


def fields(raw):
    """Map each destination offset to its logical identity and traversal in the dense input."""
    nt, nl, nh = raw[15]//8, raw[5], raw[12]
    directory = 30 + 2*raw[26] + 72 + 8*nl + 3*raw[25] + (2*raw[20]+1)**2
    sites = directory + nt
    nodes = sites + nt*64*6
    halo_ids = nodes + nl*nt*64*9
    halo_base = halo_ids + nh
    copies = nl if raw[17] and not raw[16] else 1
    if raw[0] != 3 or halo_base + nh*(1+64*copies) != len(raw):
        raise ValueError("invalid original packet size")
    def runs(start, count):
        for i in range(0, count, 64):
            yield start+i, (1, min(64, count-i), None, "directory and constants")
    yield from runs(0, sites)
    for tile, identity in enumerate(raw[directory:sites]):
        for field in range(6):
            key = ("site", identity, field)
            yield sites+6*64*tile+field, (6, 64, key, "site")
        for layer in range(nl):
            for field in range(9):
                key = ("node", identity, layer, field)
                category = "labels" if field < 4 else "heuristic" if field == 8 else "board and prices"
                yield nodes+9*64*(layer*nt+tile)+field, (9, 64, key, category)
    yield from runs(halo_ids, nh)
    for tile, identity in enumerate(raw[halo_ids:halo_base]):
        base = halo_base + tile*(1+64*copies)
        yield base, (1, 1, None, "halo occupancy")
        for layer in range(copies):
            yield base+1+64*layer, (1, 64, ("halo", identity, layer), "halo occupancy")


def verify_packet(packet, raw, previous=None):
    encoded, original = words(packet), words(raw)
    destination = dict(fields(original))
    n = encoded[0]
    if n != len(destination) or len(encoded) < 1+3*n:
        raise ValueError("descriptor count differs")
    payload = encoded[1+3*n:]
    cursor = reused = avoided = checked = 0
    mechanisms, sizes = Counter(), Counter()
    sizes["directory and constants"] = 4
    for i in range(n):
        base, info, value = encoded[1+3*i:4+3*i]
        stride, length, key, category = destination.pop(base)
        if info & 127 != length or (info>>7)&31 != stride:
            raise ValueError("logical field extent differs")
        mode, bits, distinct = (info>>12)&3, (info>>16)&15, info>>20
        count = 0
        if mode == 0:
            decoded = payload[cursor:cursor+length]
            count = length
        elif mode == 1:
            decoded = (value,)*length
        elif mode == 2:
            if bits not in (1,2,4) or not 1 < distinct <= 1<<bits:
                raise ValueError("invalid palette")
            palette = payload[cursor:cursor+distinct]
            packed = payload[cursor+distinct:cursor+distinct+(length*bits+31)//32]
            decoded = tuple(palette[(packed[j*bits//32]>>(j*bits%32))&((1<<bits)-1)] for j in range(length))
            count = distinct + (length*bits+31)//32
        else:
            if key is None or previous is None or previous[1].get(value) != (stride, length, key, category):
                raise ValueError("reference to a different prior tile, layer or field")
            decoded = previous[0][value:value+stride*length:stride]
            unique = len(set(decoded))
            if unique < 2:
                raise ValueError("reuse should not cost more than a constant")
            width = 1 if unique==2 else 2 if unique<=4 else 4
            avoided += min(length, unique+(length*width+31)//32) if unique<=16 else length
            reused += 1
        if mode in (0,2) and value != cursor:
            raise ValueError("payload offset differs")
        if decoded != original[base:base+length*stride:stride]:
            raise ValueError("decoded field differs from independent original input")
        checked += length
        cursor += count
        mechanisms[("literal","constant","palette","previous")[mode]] += 1
        sizes[category] += 4*(3+count)
    if destination or checked!=len(original) or cursor!=len(payload) or sum(sizes.values())!=len(packet):
        raise ValueError("incomplete input or unused payload")
    return dict(dense_bytes=len(raw), packet_bytes=len(packet), cold_bytes=len(packet)+4*avoided,
                reused_fields=reused, descriptors=n, mechanisms=mechanisms, field_bytes=sizes)


def commits(log):
    grouped = defaultdict(list)
    for line in log.splitlines():
        if line.startswith(("hr_patch_batch ", "hr_patch_commit ")):
            _, ordinal, part, *_ = line.split()
            grouped[int(ordinal),int(part)].append(line)
    return grouped


def check_run(packet_file, log):
    root = Path(__file__).resolve().parent
    records = [list(map(int,s.split()[1:])) for s in log.splitlines() if s.startswith("hr_plane_packet ")]
    live = commits(log)
    if len(records)!=36 or len(live)!=36:
        raise ValueError("expected two dispatches in each of 18 windows")
    prior = None
    previous_id = None
    results = []
    with ZipFile(root/"m4-patch-occupancy-halo.zip") as halo, ZipFile(root/"m4-long-patch-prefix.zip") as extended:
        original = json.loads(halo.read("summary.json"))["samples"]
        old = commits(halo.read("audit/checks/video-0-metal.log").decode())
        more = commits(extended.read("live/checks/video-0-metal.log").decode())
        for row, record in zip(original, records, strict=True):
            ordinal, part, descriptors, size, cold, reused, dense = record
            key = ordinal, part
            if key != (row["ordinal"],row["part"]) or (part==1 and previous_id!=(ordinal,0)):
                raise ValueError("out of order dispatch")
            previous_id = key
            raw = halo.read(f"tiles-{ordinal}-{part}.bin")
            name = f"packet-{ordinal}-{part}.bin"
            packet = packet_file(name)
            metrics = verify_packet(packet, raw, prior if part else None)
            if (descriptors,size,cold,reused,dense) != tuple(metrics[k] for k in
                    ("descriptors","packet_bytes","cold_bytes","reused_fields","dense_bytes")):
                raise ValueError("native and independent packet accounts disagree")
            previous = more[key] if key in more else old[key]
            if live[key] != previous:
                raise ValueError("device output committed to the route differs")
            results.append(dict(ordinal=ordinal,part=part,phase=row["phase"],holdout=row["holdout"],
                                committed=len(previous)-1,packet_sha256=hashlib.sha256(packet).hexdigest(),**metrics))
            if not part:
                unpacked = words(raw)
                prior = unpacked,dict(fields(unpacked))
            else:
                prior = None
    return results


def budgets(results):
    # Use the same 14 cases as the prior 1,024-pop study for a paired comparison.
    chosen = [dict(**r, input_bytes=r["packet_bytes"]) for r in results if r["committed"]>=128]
    if len(chosen)!=14:
        raise ValueError("extended set differs")
    return transfer_budget(chosen)
