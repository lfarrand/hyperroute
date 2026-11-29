# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check the live ranked refills against an independent queue, packed state and mutation stream."""
from hashlib import sha256
import json
import struct
from zipfile import ZipFile

from backward_prefetch import ROOT, WINDOWS, study as policies
from block_dictionary import pinned
from packed_region_evidence import unpack
from resident_regions_evidence import records, reference, verify_patch
from spatial_refill import RegionStore, addresses


def study(read, log):
    expected = [r for r in policies() if r["ahead"] == 256 and r["radius"] == 1]
    old_work = reference()
    native = {}
    for line in log.splitlines():
        tag, _, data = line.partition(" ")
        if tag in ("hr_prefetch", "hr_packed_rows", "hr_backward_patch", "hr_global_mirror"):
            build, part, *values = map(int, data.split())
            key = (build, part, tag)
            if key in native or min(values) < 0:
                raise ValueError("duplicate or invalid native event")
            native[key] = values
    rows = []
    with ZipFile(ROOT/"m4-backward-packed-rows.zip") as prior:
        pins = json.loads(prior.read("archive-sha256.json"))
        for build, window in WINDOWS.items():
            for side in ("initial", "final"):
                name = f"global-{build}-{side}.bin"
                if read(name) != pinned(prior, pins, name):
                    raise ValueError("initial or final heap differs")
            store = RegionStore()
            all_pops, all_changes = old_work[build]
            mutations = 0
            for model in (r for r in expected if r["window"] == window):
                seq = model["dispatch"]
                stem = f"{build}-part-{seq}"
                count, fetched, regions, rank_ns = native.pop((build, seq, "hr_prefetch"))
                rank = read("rank-"+stem+".bin")
                if (count != model["scanned"] or len(rank) != 8*count or not count <= fetched <= 2*count-1
                        or sha256(rank).hexdigest() != model["rank_sha256"] or regions != model["regions"]):
                    raise ValueError("causal pending keys or selected region count differ")
                raw = [read(f"region-{stem}.bin")] + [read(f"extra-{stem}-{i}.bin") for i in range(regions-1)]
                cfgs = [struct.unpack_from("<28I", data) for data in raw]
                if sha256(b"".join(data[:16] for data in raw)).hexdigest() != model["regions_sha256"]:
                    raise ValueError("selected rectangles differ")
                indices = [addresses(cfg) for cfg in cfgs]
                combined = [set().union(*group) for group in zip(*indices, strict=True)]
                wire = read("packed-"+stem+".bin")
                groups, sizes, _ = unpack(wire, store, combined)
                if sum(sizes.values())+4 != len(wire):
                    raise ValueError("packed size differs")
                for data, ids, cfg in zip(raw, indices, cfgs, strict=True):
                    pos = 112
                    for table, keys in zip(store.tables, ids, strict=True):
                        field = b"".join(table[k] for k in keys)
                        if data[pos:pos+len(field)] != field:
                            raise ValueError("decoded first-use or retained field differs")
                        pos += len(field)
                    if pos+12*cfg[18] != len(data) or data[pos:] != raw[0][-12*cfgs[0][18]:]:
                        raise ValueError("span table differs")
                changes = read("changes-"+stem+".bin")
                pops, events, (settled, reason, _, _) = records(changes)
                begin = model["settled_before"]
                if (settled != model["settled"] or pops != all_pops[12*begin:12*(begin+settled)]
                        or events != all_changes[mutations:mutations+len(events)]):
                    raise ValueError("ordered pops or mutations differ")
                verify_patch(raw[0], changes, indices[0], events)
                for e in events:
                    store.update(*e)
                mutations += len(events)
                entry, n, stop, sent, returned, gather, setup, host, sync, apply = native.pop((build, seq, "hr_backward_patch"))
                g, size, clear, pack, upload = native.pop((build, seq, "hr_packed_rows"))
                if ((entry,n,stop) != (8192+begin,settled,reason) or (g,size) != (groups,len(wire))
                        or sent != len(wire)+120+12*cfgs[0][18] or returned != len(changes)-64
                        or clear != (2*((cfgs[0][5]*cfgs[0][23]+3)//4)*4 if seq==1 else 0)
                        or rank_ns>gather or pack+upload!=host):
                    raise ValueError("native transfer or clocks differ")
                mirror, validate = native.pop((build, seq, "hr_global_mirror")) if settled else (0,0)
                rows.append(dict(window=window, build=build, dispatch=seq, entry=entry, settled=settled,
                                 regions=regions, gathered_bytes=sum(map(len,raw)), first_use_bytes=model["spatial_bytes"],
                                 keys_read=fetched, heap_bytes_read=8*fetched+4, input_bytes=sent, output_bytes=returned,
                                 device_clear_bytes=clear, mutations=len(events), gather_ns=gather, rank_within_gather_ns=rank_ns,
                                 setup_ns=setup, pack_ns=pack, upload_encode_ns=upload, command_sync_ns=sync,
                                 read_apply_ns=apply, mirror_ns=mirror, validation_ns=validate))
            if mutations != len(all_changes):
                raise ValueError("incomplete mutation stream")
    if native:
        raise ValueError("extra prefetch events")
    return rows


def clock_budgets(rows, read):
    """Allocate half of each original block clock by settlements, with serial transfers."""
    import csv

    link = json.loads((ROOT/"studypc-current-label-link.json").read_bytes())["one_way_GB_s_before_protocol"]
    def original(name):
        with (ROOT/name).open() as stream:
            return [r for r in csv.DictReader(stream) if (r["local_memo"],r["radius"]) == ("0","0")]

    lengths = {int(r["window"]): int(r["settled"]) for r in original("corner-refill-runs.csv")}
    result = []
    for trial in original("corner-refill-clocks.csv"):
        window = int(trial["window"])
        parts = [r for r in rows if r["window"] == window]
        if not parts:
            continue
        build = parts[0]["build"]
        # One complete key transfer on entry and exit, plus the four-byte count each way.
        start = len(read(f"global-{build}-initial.bin")) + 4
        end = len(read(f"global-{build}-final.bin")) + 4
        input_bytes = start + sum(r["input_bytes"] for r in parts)
        output_bytes = end + sum(r["heap_bytes_read"]+r["output_bytes"] for r in parts)
        budget = int(trial["block_ns"]) / 2 * sum(r["settled"] for r in parts) / lengths[window]
        ideal = (input_bytes + output_bytes)/link
        result.append(dict(window=window, **{k:trial[k] for k in
                           ("round","engine","whole_s","negotiation_s","second_chance_s","combined_s","block_ns")},
                           entry_bytes=start, final_bytes=end, host_to_device=input_bytes, device_to_host=output_bytes,
                           commands=len(parts), uniform_prefix_ns=budget, ideal_serial_transfer_ns=ideal,
                           remaining_ns_per_command=(budget-ideal)/len(parts)))
    if len(result) != 12:
        raise ValueError("missing original PC clocks")
    return result
