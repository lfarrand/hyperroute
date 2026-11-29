# SPDX-License-Identifier: AGPL-3.0-or-later
"""Validate native forward wire packets and costs against the independent two-part windows."""
import csv
from hashlib import sha256
import json
from zipfile import ZipFile

from block_dictionary import ROOT, decode, pinned
from plane_packet_evidence import commits


def study(read, log):
    times = {}
    gathers = {}
    for line in log.splitlines():
        tag, _, tail = line.partition(" ")
        if tag in ("hr_forward_gather", "hr_forward_wire"):
            ordinal, part, *data = map(int, tail.split())
            table = gathers if tag == "hr_forward_gather" else times
            if (ordinal, part) in table:
                raise ValueError("duplicate forward clock")
            table[ordinal, part] = data
    with (ROOT / "block-dictionary-runs.csv").open() as f:
        expected = {(int(r["window"]), int(r["part"])): r for r in csv.DictReader(f)
                    if (r["direction"], r["width"], r["group"]) == ("forward", "16", "0")}
    rows = []
    with ZipFile(ROOT / "m4-current-labels.zip") as prior:
        pins = json.loads(prior.read("archive-sha256.json"))
        golden_log = pinned(prior, pins, "live/checks/video-0-metal.log").decode()
        if commits(log) != commits(golden_log):
            raise ValueError("queue handback or heuristic probes differ")
        for r in json.loads(pinned(prior, pins, "summary.json"))["samples"]:
            ordinal, part = r["ordinal"], r["part"]
            stem = f"{ordinal}-{part}"
            if part == 0:
                blocks = []
            wire = read("wire-" + stem + ".bin")
            model = expected.pop((ordinal, part))
            if len(wire) != int(model["wire_bytes"]) or sha256(wire).hexdigest() != model["wire_sha256"]:
                raise ValueError("native wire differs from independent encoder")
            field_packet = pinned(prior, pins, "packet-" + stem + ".bin")
            if decode(wire, blocks, 16) != field_packet:
                raise ValueError("reconstructed generation-filtered input differs")
            output = "tiles-" + stem + ".device"
            if read(output) != pinned(prior, pins, output):
                raise ValueError("complete device output differs")
            sent, relocation, setup, plane, encode, upload, sync, readback = times.pop((ordinal, part))
            if sent != len(wire) or min(relocation, setup, plane, encode, upload, sync, readback) < 0:
                raise ValueError("invalid native clocks or byte counts")
            gather, = gathers.pop((ordinal, part))
            rows.append(dict(phase=r["phase"], window=ordinal, part=part, holdout=int(r["holdout"]),
                             committed=r["committed"], literal=int(model["literal"]), dense_bytes=r["dense_bytes"],
                             field_bytes=len(field_packet), input_bytes=sent, dictionary_relocation_bytes=relocation,
                             gather_ns=gather, pipeline_setup_ns=setup, field_encode_ns=plane,
                             dictionary_encode_ns=encode, allocate_encode_commands_ns=upload,
                             command_sync_ns=sync, readback_ns=readback))
    if expected or times or gathers:
        raise ValueError("unmatched forward capture")
    return rows
