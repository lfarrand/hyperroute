# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reconcile device updates with the sampled pops, original ordered keys and CPU paths."""
from collections import Counter
import hashlib
import json
from pathlib import Path
import sys
from zipfile import ZipFile
from clock_modes import window_modes
from handoff_budget import source_windows
from mode_coverage import checked_windows
from node_access import selected_windows
from path_exit_check import paths


def count_dispatches(lines, selected):
    result = {i: Counter() for i in selected}
    last = {}
    ordinal = 0
    for line in lines:
        if line.startswith("hr_live_indexed "):
            ordinal += 1
        elif line.startswith("hr_live_relax "):
            i, pop, offer, pushed, invalid, clamp, pathmax = map(int, line.split()[1:])
            if i != ordinal or i not in selected or pop <= last.get(i, 0):
                raise ValueError("dispatch window or pop order differs")
            late = selected[i]["pops"] * 3 // 4
            if not (8193 <= pop < 8321 or late <= pop < late + 128):
                raise ValueError("dispatch outside selected pop interval")
            if (not 0 < offer < 256 or not 0 <= pushed <= 255 or pushed & ~offer
                    or invalid < 0 or clamp < 0 or (invalid | clamp) & ~pushed
                    or pathmax not in (0,1) or (clamp and not pathmax)):
                raise ValueError("inconsistent lane masks")
            last[i] = pop
            r = result[i]
            r.update(dispatches=1, offers=offer.bit_count(), pushed=pushed.bit_count(),
                     invalidations=invalid.bit_count(), clamped=clamp.bit_count(),
                     pathmax_dispatches=pathmax)
    if len(last) != len(selected):
        raise ValueError("a selected window had no device work")
    return result


def verify(folder):
    root = Path(__file__).resolve().parent
    lines = (folder/"audit/checks/video-0-metal.log").read_text().splitlines()
    for prefix in ("hr_relax_device", "hr_path_device"):
        if [s for s in lines if s.startswith(prefix)] != [prefix+" Apple M4 Pro"]:
            raise ValueError("unexpected Metal device")
    windows = list(checked_windows(lines, source_windows()[0]))
    if windows != window_modes():
        raise ValueError("observed modes differ from original full route")
    selected = {r["ordinal"]: r for r in selected_windows() + selected_windows(holdout=True)}
    counters = count_dispatches(lines, selected)
    exits = {int(s.split()[1]): s for s in lines if s.startswith("hr_path_exit ")}
    if set(exits) != set(selected) or sum(s.startswith("hr_path_exit ") for s in lines) != len(exits):
        raise ValueError("wrong sparse exit windows")
    with ZipFile(root/"m4-path-only-exit.zip") as z:
        index = json.loads(z.read("original-streams.json"))
        raw = z.read(index["pathname"])
        if hashlib.sha256(raw).hexdigest() != index["sha256"]:
            raise ValueError("CPU parent path reference differs")
        board = json.loads(z.read("summary.json"))["board_nodes"]
    summary = {}
    for i, path in enumerate(paths(raw, len(windows), board)):
        if i not in selected:
            continue
        _, seq, size, generation, goal, touched, pages, slabs, length, dispatches, words = exits[i].split()
        data = folder/f"path-{i}.bin"
        if (int(size) != board or int(generation) != i+1 or int(length)*4 != len(path)
                or int(touched) > int(pages)*64 or int(slabs) != (int(pages)+255)//256):
            raise ValueError("wrong path exit extent")
        if path:
            if data.read_bytes() != path or int(goal) != int.from_bytes(path[-4:],"little"):
                raise ValueError("device exit path differs")
        elif data.exists() or int(goal) != -1 or int(dispatches) or int(words):
            raise ValueError("unexpected data at failed exit")
        r = selected[i]
        r.update(counters[i], path_nodes=int(length))
        summary.setdefault(windows[i]["family"], Counter()).update(counters[i])
    return dict(original_windows=len(windows), windows=list(selected.values()), phases=summary)


if __name__ == "__main__":
    print(json.dumps(verify(Path(sys.argv[1])), indent=2))
