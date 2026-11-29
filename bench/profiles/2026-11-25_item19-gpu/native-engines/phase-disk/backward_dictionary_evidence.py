# SPDX-License-Identifier: AGPL-3.0-or-later
"""Verify the live dictionary against independent route inputs, mutations and payloads."""
import csv
from hashlib import sha256
import json
from zipfile import ZipFile

from block_dictionary import ROOT, nested_decode, pinned


def study(read, log):
    events = {}
    labels = {"hr_backward_patch", "hr_dict_cost", "hr_global_mirror"}
    for line in log.splitlines():
        label, _, values = line.partition(" ")
        if label in labels:
            build, part, *counts = map(int, values.split())
            key = build, part, label
            if key in events:
                raise ValueError("duplicate live dictionary record")
            events[key] = counts
    with (ROOT / "block-dictionary-runs.csv").open() as source:
        modeled = {(int(r["window"]), int(r["part"])): r for r in csv.DictReader(source)
                   if (r["direction"], r["width"], r["group"]) == ("backward", "16", "8")}
    rows = []
    with (ZipFile(ROOT / "m4-backward-global-queue.zip") as dense,
          ZipFile(ROOT / "m4-backward-mutations.zip") as mutations):
        pins = json.loads(dense.read("archive-sha256.json"))
        mpins = json.loads(mutations.read("archive-sha256.json"))
        for build in (614, 679):
            for side in ("initial", "final"):
                name = f"global-{build}-{side}.bin"
                if read(name) != pinned(dense, pins, name):
                    raise ValueError("pending key multiset differs")
        for r in csv.DictReader(pinned(dense, pins, "prefixes.csv").decode().splitlines()):
            build, window, part = [int(r[k]) for k in ("build", "window", "dispatch")]
            if part == 1:
                leaves, groups = [], []
            stem = f"{build}-part-{part}.bin"
            wire = read("wire-" + stem)
            expected = modeled.pop((window, part))
            if sha256(wire).hexdigest() != expected["wire_sha256"] or len(wire) != int(expected["wire_bytes"]):
                raise ValueError("actual transfer differs from independent host encoder")
            raw = pinned(dense, pins, "global-" + stem)
            if nested_decode(wire, 16, 8, leaves, groups) != raw[:int(r["input_bytes"])]:
                raise ValueError("decoded input differs")
            name = "changes-" + stem
            changes = read(name)
            if changes != pinned(mutations, mpins, name):
                raise ValueError("committed mutations or full output digest differ")
            entry, pops, reason, sent, returned, gather, setup, upload, sync, apply = events.pop((build, part, "hr_backward_patch"))
            if [entry, pops, reason] != [int(r[k]) for k in ("start", "pops", "reason")]:
                raise ValueError("live ordered settlements differ")
            if (sent, returned) != (len(wire), len(changes) - 64):
                raise ValueError("native payload accounting differs")
            relocated, stage, encode, dispatch = events.pop((build, part, "hr_dict_cost"))
            if stage + encode + dispatch != upload:
                raise ValueError("host cost accounting differs")
            mirror, verify = events.pop((build, part, "hr_global_mirror")) if pops else (None, None)
            rows.append(dict(build=build, window=window, dispatch=part, pops=pops,
                             original_bytes=int(r["input_bytes"]), input_bytes=sent, output_bytes=returned,
                             device_relocation_bytes=relocated, gather_ns=gather, setup_ns=setup, stage_allocate_ns=stage,
                             encode_store_ns=encode, encode_commands_ns=dispatch, command_sync_ns=sync,
                             read_apply_ns=apply, mirror_ns=mirror, validation_ns=verify))
    if events or modeled:
        raise ValueError("unmatched dictionary data")
    return rows
