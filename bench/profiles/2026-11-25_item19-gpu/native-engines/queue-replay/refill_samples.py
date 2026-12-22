# SPDX-License-Identifier: AGPL-3.0-or-later
"""Count archived active StudyPC samples whose inline stack contains RadixHeap::pop."""
from collections import Counter
import gzip
import json
from pathlib import Path, PureWindowsPath
import sys
from zipfile import ZipFile

root = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(root / "field-profile"))
from resolve import attribute


def summarize():
    symbols = {}
    with gzip.open(root / "coarse-flags/inline-symbols.jsonl.gz", "rt") as stream:
        for row in map(json.loads, stream):
            address = int(row["Address"], 16)
            if address in symbols:
                raise ValueError("repeated symbol address")
            frames = [f for f in row["Symbol"]
                      if "RadixHeap::pop(" in (f["FunctionName"] or "")]
            label = ("other", "", 0)
            if frames:
                frame, = frames
                if PureWindowsPath(frame["FileName"]).name != "astar_heap.hpp" or not frame["Line"]:
                    raise ValueError("unknown pop source")
                label = ("pop", "astar_heap.hpp", frame["Line"])
            symbols[address] = label

    def lookup(addresses):
        if set(addresses) != set(symbols):
            raise ValueError("symbol archive differs from sample")
        return symbols

    with ZipFile(root / "field-profile/studypc-video-profile.zip") as archive:
        result = attribute(archive.read("video.raw").decode(), archive.read("video.log").decode(),
                           json.loads(archive.read("video.json")), lookup)
    total = Counter()
    phases = []
    for phase in result["phases"]:
        counts = {s["line"]: s["samples"] for s in phase["sites"] if s["function"] == "pop"}
        total.update(counts)
        phases.append(dict(phase=phase["phase"], active=phase["samples"], lines=counts))
    return dict(active=result["active_samples"], pop_samples=sum(total.values()), lines=total, phases=phases)


if __name__ == "__main__":
    print(json.dumps(summarize(), indent=2, sort_keys=True))
