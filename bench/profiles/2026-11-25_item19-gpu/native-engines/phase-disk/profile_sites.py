# SPDX-License-Identifier: AGPL-3.0-or-later
"""Join original StudyPC sample timestamps to the via-disk loop's leaf instruction sites."""
import gzip
import json
from pathlib import Path, PureWindowsPath
import sys
from zipfile import ZipFile

engines = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(engines / "field-profile"))
from resolve import attribute


def sampled_phases(select_frame=None):
    symbols = {}
    with gzip.open(engines / "coarse-flags/inline-symbols.jsonl.gz", "rt") as f:
        for row in map(json.loads, f):
            pc = int(row["Address"], 16)
            if pc in symbols:
                raise ValueError("duplicate instruction address")
            frames = row["Symbol"]
            frame = select_frame(frames) if select_frame else frames[0]
            symbols[pc] = (frame["FunctionName"] or "", PureWindowsPath(frame["FileName"] or "").name,
                           frame["Line"] or 0)

    def lookup(addresses):
        if set(addresses) != set(symbols):
            raise ValueError("instruction and symbol sets differ")
        return symbols

    with ZipFile(engines / "field-profile/studypc-video-profile.zip") as z:
        result = attribute(z.read("video.raw").decode(), z.read("video.log").decode(),
                           json.loads(z.read("video.json")), lookup)
    return [p for p in result["phases"] if p["phase"].startswith("negotiate ") or p["phase"] == "second chance"]


def count_sites():
    return [dict(phase=p["phase"], active=p["samples"],
                 disk_max_line=sum(site["samples"] for site in p["sites"]
                                   if site["file"] == "router_search.cpp" and site["line"] == 697))
            for p in sampled_phases()]


if __name__ == "__main__":
    print(json.dumps(count_sites(), indent=2))
