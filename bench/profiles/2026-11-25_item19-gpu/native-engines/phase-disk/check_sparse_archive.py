# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reopen both live sparse captures, their prior slices, records, paths and work."""
import hashlib
import json
from pathlib import Path
from zipfile import ZipFile

from handoff_budget import source_windows
from mode_coverage import checked_windows
from node_access import selected_windows
from sparse_archive import WIDTH, decode
from sparse_page_check import verify
from sparse_pair import rebuild


def checked_hash(data, expected):
    if hashlib.sha256(data).hexdigest() != expected:
        raise ValueError("archive SHA-256 differs")
    return data


def check(directory):
    reference = source_windows()[0]
    chosen = selected_windows() + selected_windows(holdout=True)
    with ZipFile(directory / "m4-sparse-node-pages.zip") as meta:
        index = json.loads(meta.read("arrays.json"))
        usage = {}
        for arm in ("sparse-pages", "sparse-page-flags"):
            rows = json.loads(meta.read(arm + "/verified-usage.json"))
            usage[arm] = {r["ordinal"]: r for r in rows}
            lines = meta.read(arm + "/audit/checks/video-0-metal.log").decode().splitlines()
            windows = list(checked_windows(lines, reference))
            events = [list(map(int, s.split()[1:])) for s in lines if s.startswith("hr_sparse_pages ")]
            if sorted(r["event"] for r in rows) != events:
                raise ValueError("sparse window observations differ")
            for r in rows:
                window = windows[r["ordinal"]]
                if (r["cells"], r["pops"], r["phase"]) != (window["cells"], window["count"], window["phase"]):
                    raise ValueError("sparse window geometry or phase differs")
            for name in ("source-pins.txt", "audit/pins.txt"):
                for line in meta.read(arm + "/" + name).decode().splitlines():
                    h, member = line.split(maxsplit=1)
                    checked_hash(meta.read(arm + "/" + member), h)

        original = usage["sparse-pages"]
        split = usage["sparse-page-flags"]
        if set(original) != {r["ordinal"] for r in chosen} or set(split) != {3775, 11422, 19950, 20411}:
            raise ValueError("window selection differs")
        for choice in chosen:
            n = choice["ordinal"]
            row = original[n]
            if any(row[k] != v for k, v in choice.items()):
                raise ValueError("original ordered window differs")
            prior = "m4-long-window-node-access.zip" if row["stratum"] == "weighted" else "m4-node-access-holdout.zip"
            with ZipFile(directory / prior) as z:
                earlier = z.read(f"nodes-{n}.bin")
            stem = f"pages-{n}"
            arrays = []
            for kind, width in WIDTH.items():
                item = index["arrays"][f"{stem}.{kind}"]
                with ZipFile(directory / item["shard"]) as z:
                    data = checked_hash(z.read(item["member"]), item["encoded_sha256"])
                arrays.append(checked_hash(decode(data, width), item["sha256"]))
            actual = verify(row["event"], *arrays, earlier)
            if any(row[k] != v for k, v in actual.items()):
                raise ValueError("original sparse result differs")
            if n in split:
                if stem in index["spans"]:
                    delta = meta.read(f"sparse-page-flags/{stem}.spans")
                    arrays[:2] = rebuild(*arrays[:2], checked_hash(delta, index["spans"][stem]))
                for kind, data in zip(WIDTH, arrays):
                    checked_hash(data, index["split_sha256"][f"{stem}.{kind}"])
                actual = verify(split[n]["event"], *arrays, earlier)
                if any(split[n][k] != v for k, v in actual.items()):
                    raise ValueError("split sparse result differs")
            print(n, row["touched"], flush=True)


if __name__ == "__main__":
    check(Path(__file__).resolve().parent)
