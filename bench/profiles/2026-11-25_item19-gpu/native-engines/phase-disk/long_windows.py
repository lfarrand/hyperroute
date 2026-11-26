# SPDX-License-Identifier: AGPL-3.0-or-later
"""Count video fine expansions still ahead at observable per-search thresholds."""
from collections import Counter, defaultdict
import json
from pathlib import Path
from zipfile import ZipFile


def read_windows(lines, phases):
    pending = None
    windows = defaultdict(list)
    for line in lines:
        if line.startswith("hr_window_phase\t"):
            if pending is not None:
                raise ValueError("unfinished window")
            _, pending, _ = line.split("\t")
        elif line.startswith("hr_live_indexed "):
            if pending is None:
                raise ValueError("missing window phase")
            _, net, x0, y0, x1, y1, count, digest = line.split()
            count = int(count)
            if count < 0 or len(bytes.fromhex(digest)) != 32:
                raise ValueError("invalid ordered pop trace")
            windows[pending].append((net, x0, y0, x1, y1, count, digest))
            pending = None
    if pending is not None:
        raise ValueError("unfinished window")
    actual = Counter({phase: sum(r[-2] for r in rows) for phase, rows in windows.items()})
    expected = Counter({p["phase"]: p["expansions"] - p["coarse_expansions"] for p in phases})
    if +actual != +expected:
        raise ValueError("window pops differ from phase work")
    return windows


def summarize(windows, thresholds=(1024, 8192, 32768)):
    rows = defaultdict(list)
    for phase, values in windows.items():
        target = "negotiation" if phase.startswith("negotiate ") else phase
        for entry in values:
            n = entry[-2]
            rows[target].append(n)
    result = {}
    for phase in ("negotiation", "second chance"):
        pops = rows[phase]
        total = sum(pops)
        if not total:
            raise ValueError(f"missing fine expansions for {phase}")
        top = sorted(pops, reverse=True)
        prefix = 0
        for i, n in enumerate(top, 1):
            prefix += n
            if prefix * 2 >= total:
                break
        result[phase] = dict(windows=len(pops), fine_pops=total, windows_for_half=i,
                             thresholds=[
            dict(after=k, windows=sum(n > k for n in pops),
                 remaining_pops=sum(max(n-k, 0) for n in pops)) for k in thresholds])
    return result


if __name__ == "__main__":
    d = Path(__file__).resolve().parent
    with ZipFile(d.parent / "indexed-search/m4-video-batches.zip") as z:
        report = json.loads(z.read("checks/video-0-metal.json"))
        windows = read_windows(z.read("checks/video-0-metal.log").decode().splitlines(), report["phases"])
        audit = json.loads(z.read("span.json"))["trace"]
        if sum(map(len, windows.values())) != audit["searches"]:
            raise ValueError("incomplete window trace")
    print(json.dumps(summarize(windows), indent=2))
