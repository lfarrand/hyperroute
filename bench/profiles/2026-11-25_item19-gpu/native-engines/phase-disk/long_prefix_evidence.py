# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check a longer live prefix against independent CPU expansions and price its heap handback."""
from heapq import heappush, heappop
from pathlib import Path
import struct
from zipfile import ZipFile

from patch_frontier_evidence import reopen_patch
from patch_long_prefix import LIMIT, selected


def queue_delta(initial, events):
    """Drop an original sorted prefix and insert only surviving new keys at handback."""
    consumed = pushes = pops = 0
    generated = []
    baseline = list(initial)
    for action, key in events:
        if action == "push":
            heappush(baseline, key)
            heappush(generated, key)
            pushes += 1
            continue
        if action != "pop" or heappop(baseline) != key:
            raise ValueError("per-operation heap disagrees with the accepted trace")
        pops += 1
        # Equal original and generated keys are interchangeable in this queue.
        if consumed < len(initial) and initial[consumed] == key:
            consumed += 1
        elif heappop(generated) != key:
            raise ValueError("split heap disagrees with the reference minimum")
    if sorted(initial[consumed:] + generated) != sorted(baseline):
        raise ValueError("deferred handback changes remaining heap keys")
    return dict(mirrored_pops=pops, mirrored_pushes=pushes, initial_pops=consumed,
                surviving_pushes=len(generated), internal_pairs=pushes-len(generated))


def check_slices(device_output, oracle_suffix, live_log):
    root = Path(__file__).resolve().parent
    samples = []
    events = iter(s.split() for s in live_log.splitlines() if s.startswith(("hr_patch_batch ", "hr_patch_commit ")))
    with (ZipFile(root/"m4-patch-frontier.zip") as fixed, ZipFile(root/"m4-priority-patch-tiles.zip") as sparse,
          ZipFile(root/"m4-patch-occupancy-halo.zip") as halo, ZipFile(root/"m4-pop-callbacks.zip") as callbacks):
        for before in selected():
            ordinal, part = before["ordinal"], before["part"]
            stem = f"tiles-{ordinal}-{part}"
            raw = sparse.read(stem+".bin")
            device = device_output(stem+".device")
            oracle = fixed.read(f"capture/patch-{ordinal}-{part}.oracle") + oracle_suffix(f"patch-{ordinal}-{part}.oracle")
            if not device[8:].startswith(halo.read(stem+".device")[8:]):
                raise ValueError("first 128 device expansions changed")
            mask = callbacks.read(f"callbacks-{ordinal}.bin")
            start = 8193 if part == 0 else 3*len(mask)//4
            operations = []
            sample, rows = reopen_patch(raw, oracle, device, mask, start, limit=LIMIT, queue_events=operations)
            sample["input_bytes"] = len(halo.read(stem+".bin"))
            batch = next(events)
            if batch != list(map(str, ("hr_patch_batch", ordinal, part, len(rows), sample["stop"], sample["input_bytes"]))):
                raise ValueError("live dispatch or input size differs")
            probes = 0
            for offset, row in enumerate(rows):
                event = next(events)
                if (event[:7] != list(map(str, ("hr_patch_commit", ordinal, part, start+offset, row[1]<<32|row[0],
                                                row[2], row[4]))) or len(event) != 8 or not row[2] <= int(event[7]) <= 11):
                    raise ValueError("committed key, offer, via or heuristic work differs")
                probes += int(event[7])
            nkeys, = struct.unpack_from("<I", raw, 26*4)
            initial = list(struct.unpack_from(f"<{nkeys}Q", raw, 30*4))
            queue = queue_delta(initial, operations)
            sample.update(queue=queue, phase=before["phase"], holdout=before["holdout"], heuristic_probes=probes)
            samples.append(sample)
    if next(events, None) is not None:
        raise ValueError("unexpected live commits")
    return samples


def transfer_budget(samples):
    """Price these actual inputs at a uniform integration allowance per eligible fine pop."""
    import json
    from collections import Counter
    from placement_cost import entry_choices
    from window_budget import oracle

    windows = oracle()
    eligible = Counter()
    for (_, identity), (family, choices) in zip(windows, entry_choices(windows), strict=True):
        if family in ("negotiation", "second chance"):
            eligible[family] += identity[-1] if choices["net fallback"] else max(0, identity[-1]-8192)
    trials = json.loads(Path(__file__).with_name("studypc-placement-cost.json").read_text())
    result = []
    for trial in trials:
        row = {k: trial[k] for k in ("round", "engine", "whole_s", "negotiation_s", "second_chance_s", "combined_s")}
        for phase, count in eligible.items():
            selected_phase = [s for s in samples if s["phase"] == phase]
            pops = sum(s["committed"] for s in selected_phase)
            payload = sum(s["input_bytes"] for s in selected_phase)
            allowance = trial["policies"][phase]["net fallback"]["all"]["headroom_with_2x_block_s"]
            if allowance <= 0:
                raise ValueError("no positive integration allowance in this phase")
            # 1 byte/ns = 1 decimal GB/s. Give all integration headroom
            # to moving the input; execution is assumed separately at 3x.
            ns_per_pop = allowance * 1e9 / count
            row[phase] = dict(eligible_pops=count, integration_ns_per_pop=ns_per_pop,
                              cold_input_bytes=payload, selected_pops=pops,
                              required_input_GB_s=payload/(ns_per_pop*pops))
        result.append(row)
    return result
