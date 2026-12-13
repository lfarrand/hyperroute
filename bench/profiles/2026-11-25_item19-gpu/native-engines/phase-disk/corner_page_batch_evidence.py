# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check all returned Metal prices and replay batched track demands in complete builds."""
from collections import Counter, OrderedDict
import hashlib
import json
import struct
from zipfile import ZipFile

from corner_batch_bound import ROOT, as_csv
from corner_page_evidence import square_bits


def check_packets(raw, original, log):
    """The original independent route supplies every address, gathered cell and scalar answer."""
    if [s for s in log.splitlines() if s.startswith("hr_resident_")] != ["hr_resident_page Apple M4 Pro 196608"]:
        raise ValueError("unexpected device, capacity or fallback")
    new = memoryview(raw)
    old = memoryview(original)
    previous = current = 0
    slots = {}
    builds = {}
    while previous < len(old):
        fields = struct.unpack_from("<16I", old, previous)
        build, _, _, _, _, _, hit, answer, slot, mode, size, x, y, net, hard, pressure = fields
        block = 64 + size * 4 + (0 if hit else 3072)
        if old[previous:previous+block] != new[current:current+block]:
            raise ValueError("request, patch or scalar price differs")
        current += block
        previous += block + 48
        if not hit:
            page = struct.unpack_from("<768I", new, current-3072)
            prices = struct.unpack_from("<16I", new, current)
            current += 64
            for i, price in enumerate(prices):
                params = (slot, mode, size, i%4, i//4, net, hard, pressure)
                if price != square_bits(page, params)[0]:
                    raise ValueError("returned page differs from scalar pricing")
            slots[slot] = prices
        if slots[slot][4*y+x] != answer:
            raise ValueError("consumed price differs from returned page")
        select, gather, encode, setup, submit, total = struct.unpack_from("<6Q", new, current)
        current += 48
        if (sum((select,gather,encode,setup,submit)) > total or bool(setup) != (len(builds)==0)
                or bool(submit) == bool(hit)):
            raise ValueError("inconsistent command clocks")
        row = builds.setdefault(str(build),Counter())
        row.update(requests=1, commands=1-hit, cached=hit, prices_returned=16*(1-hit),
                   page_bytes=4*size, argument_bytes=32*(1-hit+bool(mode)), price_bytes=64*(1-hit),
                   select_ns=select, gather_ns=gather, encode_ns=encode, setup_ns=setup,
                   submit_sync_ns=submit, total_ns=total)
    if previous != len(old) or current != len(new):
        raise ValueError("journal length differs")
    return {"builds": dict(builds)}


def replay(records, slots=64):
    """One command per missing track page, counting each host-dependent corner once."""
    cache = OrderedDict()
    track = commands = via = service = page_corners = via_corners = 0
    last_service = last_page = last_via = 0
    for pop, kind, layer, x, y, _ in records:
        if kind == 1:
            via += 1
            via_corners += pop != last_via
            last_via = pop
        elif kind == 0:
            track += 1
            tile = layer, x//4, y//4
            if tile in cache:
                cache.move_to_end(tile)
                continue
            if len(cache) == slots:
                cache.popitem(last=False)
            cache[tile] = None
            commands += 1
            page_corners += pop != last_page
            last_page = pop
        else:
            raise ValueError("unexpected price kind")
        service += pop != last_service
        last_service = pop
    return dict(track_requests=track, page_commands=commands, track_served_from_cache=track-commands,
                prices_computed=16*commands, via_requests=via, track_fault_corners=page_corners,
                fresh_via_corners=via_corners, host_service_corners=service)


def full_builds():
    rows, clocks = [], []
    with ZipFile(ROOT/"m4-corner-lanes.zip") as archive:
        pins = json.loads(archive.read("archive-sha256.json"))
        summary = json.loads(archive.read("summary.json"))
        for prior in summary["rows"]:
            name = f"corner-{prior['build']}.prices"
            raw = archive.read(name)
            if hashlib.sha256(raw).hexdigest() != pins[name]:
                raise ValueError("callback input pin differs")
            row = replay(struct.iter_unpack("<6I",raw))
            if (row["track_requests"] != prior["track_prices"] or row["via_requests"] != prior["via_prices"]
                    or row["host_service_corners"] > prior["fresh_corners"]
                    or row["prices_computed"] < row["track_requests"]):
                raise ValueError("full-build request counts differ")
            rows.append(dict(build=prior["build"],window=prior["window"],phase=prior["phase"],
                             settled=prior["settled"],fresh_corners=prior["fresh_corners"],**row))
            for trial in summary["clock_budgets"]:
                if trial["scope"] == str(prior["window"]):
                    clocks.append(dict(window=prior["window"], **{k:trial[k] for k in
                        ("engine","round","block_ns","negotiation_s","second_chance_s","combined_s","whole_s")},
                        host_service_corners=row["host_service_corners"],
                        ns_per_service_corner=trial["block_ns"]/(2*row["host_service_corners"])))
    if len(rows)!=9 or len(clocks)!=54:
        raise ValueError("incomplete build or clock join")
    return rows, clocks
