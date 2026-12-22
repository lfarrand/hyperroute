# SPDX-License-Identifier: AGPL-3.0-or-later
"""Locate the reordered predicates in the saved field-enabled StudyPC instruction sample."""
import gzip
import json
from collections import Counter
from pathlib import Path, PureWindowsPath
import sys
from zipfile import ZipFile

here = Path(__file__).resolve().parent
sys.path.insert(0, str(here.parent / "field-profile"))
from resolve import attribute


def observations():
    # Line numbers in StudyPC router_search.cpp, SHA-256
    # 5fe3a00fdd92f90f55cc18944b74df1296503e53d2cbe1d646101851080bc4b0.
    groups = {1404: "corridor", 1405: "corridor", 1406: "corridor", 1409: "forbid",
              1413: "seen", 1414: "seen", 1415: "first bound", 1416: "history bound"}
    symbols = {}
    with gzip.open(here.parent / "coarse-flags/inline-symbols.jsonl.gz", "rt") as stream:
        for line in stream:
            row = json.loads(line)
            address = int(row["Address"], 16)
            if address in symbols:
                raise ValueError("duplicate symbolized instruction")
            hits = {frame["Line"] for frame in row["Symbol"]
                    if PureWindowsPath(frame["FileName"] or "").name == "router_search.cpp"
                    and frame["Line"] in groups}
            if len(hits) > 1:
                raise ValueError("instruction attributed to two predicate lines")
            number = next(iter(hits), 0)
            symbols[address] = (groups.get(number, "other"), "", number)

    def lookup(addresses):
        if set(addresses) != set(symbols):
            raise ValueError("symbolized sites differ from observed instructions")
        return symbols

    with ZipFile(here.parent / "field-profile/studypc-video-profile.zip") as z:
        result = attribute(z.read("video.raw").decode(), z.read("video.log").decode(),
                           json.loads(z.read("video.json")), lookup)
    phases = {}
    total = Counter()
    for phase in result["phases"]:
        counts = Counter()
        for site in phase["sites"]:
            if site["line"] in groups:
                counts[site["function"]] += site["samples"]
        total.update(counts)
        phases[phase["phase"]] = dict(active=phase["samples"], predicates=dict(counts))
    return dict(active=result["active_samples"], predicates=dict(total), phases=phases)


if __name__ == "__main__":
    print(json.dumps(observations(), indent=2))
