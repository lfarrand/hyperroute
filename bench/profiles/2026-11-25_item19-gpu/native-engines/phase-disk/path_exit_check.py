# SPDX-License-Identifier: AGPL-3.0-or-later
"""Compare each selected Metal path and failed window to the original CPU parent walk."""
from collections import Counter
import hashlib
import struct

from path_exit import selected_nets


def paths(raw, count, board_nodes):
    cursor = 0
    view = memoryview(raw)
    for n in range(count):
        if len(raw) - cursor < 8:
            raise ValueError("incomplete path header")
        seq, length = struct.unpack_from("<II", view, cursor)
        cursor += 8
        end = cursor + length * 4
        if seq != n or length > board_nodes or end > len(raw):
            raise ValueError("invalid scalar path extent or ordinal")
        yield view[cursor:end]
        cursor = end
    if cursor != len(raw):
        raise ValueError("extra scalar path records")


def outcomes(windows, raw, board_nodes):
    phases = {}
    for w, path in zip(windows, paths(raw, len(windows), board_nodes), strict=True):
        group = phases.setdefault(w["phase"], {"success": Counter(), "failure": Counter()})
        group["success" if path else "failure"].update(windows=1, pops=w["count"], path_nodes=len(path)//4)
    return phases


def compare(windows, lines, original, read_path, board_nodes, nets=None):
    nets = selected_nets() if nets is None else nets
    events = iter(line for line in lines if line.startswith("hr_path_exit "))
    result = []
    totals = {phase: Counter() for phase in nets}
    for win, expected in zip(windows, paths(original, len(windows), board_nodes), strict=True):
        phase = "negotiate" if win["phase"].startswith("negotiate ") else win["phase"]
        if win["net"] not in nets.get(phase, ()):
            continue
        fields = next(events, "").split()
        if len(fields) != 11:
            raise ValueError("missing or incomplete device exit")
        ordinal, size, generation, goal, touched, pages, slabs, length, dispatches, words = map(int, fields[1:])
        if (ordinal != win["ordinal"] or generation != ordinal+1 or size != board_nodes
                or not 0 <= pages <= touched <= min(size, pages*64)
                or slabs != (pages+255)//256 or len(expected) != length*4 or length > touched):
            raise ValueError("window identity, pages or path length differs")
        if length:
            payload = read_path(ordinal)
            if (payload != expected or goal != struct.unpack_from("<I", expected, len(expected)-4)[0]
                    or goal >= size or dispatches != 1 + int(length > 512)
                    or words != 1 + min(touched, 512) + (length + 1 if dispatches == 2 else 0)):
                raise ValueError("device path, goal or dispatch allocation differs")
        elif goal != -1 or dispatches or words:
            raise ValueError("failed window returned device data")
        group = totals[phase]
        group.update(windows=1, successful=int(length > 0), failed=int(length == 0),
                     expansions=win["count"], labels=touched, path_nodes=length,
                     dispatches=dispatches, retries=int(dispatches == 2),
                     returned_bytes=length*4, output_allocated_bytes=words*4,
                     exit_input_bytes=(8*(pages+slabs) if length else 0))
        result.append(dict(ordinal=ordinal, phase=win["phase"], net=win["net"], pops=win["count"],
                           touched=touched, pages=pages, slabs=slabs, goal=goal, path_nodes=length,
                           dispatches=dispatches, allocated_path_words=words,
                           path_sha256=hashlib.sha256(expected).hexdigest()))
    if next(events, None) is not None:
        raise ValueError("extra device exit")
    return dict(phases=totals, windows=result)


def reopen(archive):
    import json
    from zipfile import ZipFile
    from handoff_budget import source_windows
    from mode_coverage import checked_windows

    with ZipFile(archive) as z:
        expected = json.loads(z.read("summary.json"))
        source = json.loads(z.read("original-streams.json"))
        raw = z.read(source["pathname"])
        if hashlib.sha256(raw).hexdigest() != expected["original_paths_sha256"] or source["sha256"] != expected["original_paths_sha256"]:
            raise ValueError("original window path digest differs")
        root = "sparse-path-exit/"
        lines = z.read(root + "audit/checks/video-0-metal.log").decode().splitlines()
        windows = list(checked_windows(lines, source_windows()[0]))
        board = expected["board_nodes"]
        if len(windows) != expected["original_windows"] or expected["selection"] != selected_nets():
            raise ValueError("original window count or selection differs")
        result = compare(windows, lines, raw, lambda n: z.read(root + f"path-{n}.bin"), board)
        if (result["phases"] != expected["phases"] or result["windows"] != expected["windows"]
                or outcomes(windows, raw, board) != expected["outcomes"]):
            raise ValueError("published device windows or original outcomes differ")
        return result["phases"]


if __name__ == "__main__":
    import json
    from pathlib import Path
    print(json.dumps(reopen(Path(__file__).with_name("m4-path-only-exit.zip")), indent=2))
