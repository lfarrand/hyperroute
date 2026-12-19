#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Replay the 29 public native boards on temporary copies. No routing or DRC."""
from collections import Counter
from hashlib import sha256
import json
from pathlib import Path
import subprocess
import sys
import tempfile

import pcbnew
from test_native_board_checks import READBACKS

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from bench import DEMOS  # noqa: E402

VALUES = ("A", "B (rev 2)", 'Label "C" \\ test')


def inputs(demos):
    krt = ROOT / "bench/corpus/krt"
    manifest = json.loads((krt / "corpus.json").read_text(encoding="utf-8"))
    records = json.loads((krt / "PROVENANCE.json").read_text(encoding="utf-8"))
    hashes = {r["file"]: r["sha256"] for r in records["files"]}
    names = [r["file"] for r in manifest["boards"]]
    if len(DEMOS) != len(set(DEMOS)) or len(DEMOS) != 8 or len(names) != 21 or len(set(names)) != 21:
        raise ValueError("Expected 8 distinct demo paths and 21 distinct KRT paths")
    for name in DEMOS:
        yield demos / (name + ".kicad_pcb"), None
    for name in names:
        if not hashes.get(name):
            raise ValueError(f"Missing KRT SHA-256 for {name}")
        yield krt / name, hashes[name]


def track_key(track):
    start, end = track.GetStart(), track.GetEnd()
    key = (track.GetClass(), track.GetNetname(), start.x, start.y, end.x, end.y)
    if isinstance(track, pcbnew.PCB_VIA):
        # KiCad 10 requires a layer for a via diameter.
        top = track.TopLayer()
        return key + (top, track.BottomLayer(), track.GetWidth(top), track.GetDrillValue())
    if isinstance(track, pcbnew.PCB_ARC):
        mid = track.GetMid()
        key += (mid.x, mid.y)
    return key + (track.GetLayer(), track.GetWidth())


def load(path):
    board = pcbnew.LoadBoard(str(path))
    if board is None:
        raise ValueError(f"KiCad could not load {path.name}")
    pads = Counter()
    zones = Counter()
    for fp in board.GetFootprints():
        for pad in fp.Pads():
            pos = pad.GetPosition()
            key = (fp.GetReference(), pad.GetNumber(), pad.GetNetname(), pos.x, pos.y)
            pads[key] += 1
            zones[key, pad.GetLocalZoneConnection()] += 1
    tracks = Counter(track_key(t) for t in board.GetTracks())
    props = {str(k): str(v) for k, v in board.GetProperties().items()}
    if not pads:
        raise ValueError("KiCad found no pads")
    return pads, tracks, zones, props


def check_copies(original, copies):
    pads, tracks, zones, props = load(original)
    edits = []
    for mode, value in enumerate(VALUES):
        got, copper, overrides, properties = load(copies / f"{mode}.kicad_pcb")
        for field, expected, actual in (("pads", pads, got), ("tracks", tracks, copper)):
            if expected != actual:
                raise ValueError(f"edit {mode} {field} differ, first loss "
                                 f"{next(iter(expected - actual), None)}, first addition "
                                 f"{next(iter(actual - expected), None)}")
        if properties != {**props, "Revision": value}:
            raise ValueError(f"edit {mode} properties differ: {properties!r}")
        edits.append(overrides)
    # Identify the edited pad by the change from mode 0 to 1. The original
    # can already have any of the three modes.
    removed = list((edits[0] - edits[1]).elements())
    if len(removed) != 1:
        raise ValueError("Expected one pad override to change")
    key, _ = removed[0]
    base = edits[0] - Counter({(key, 0): 1})
    old = list((zones - base).elements())
    if len(old) != 1 or old[0][0] != key or base - zones:
        raise ValueError("Other pad overrides changed")
    for mode, actual in enumerate(edits):
        if actual != base + Counter({(key, mode): 1}):
            raise ValueError(f"edit {mode} wrong pad override on {key}")
    return sum(pads.values()), sum(tracks.values())


def replay(driver, demos):
    counts = dict(attempted=0, accepted=0, refused=0, skipped=0, failed=0, crashes=0,
                  readbacks=0, interop=0)
    for path, expected in inputs(demos):
        counts["attempted"] += 1
        if not path.is_file():
            counts["skipped"] += 1
            print(f"{path.name} missing", flush=True)
            continue
        try:
            with tempfile.TemporaryDirectory() as tmp:
                board = Path(tmp) / "input.kicad_pcb"
                copies = Path(tmp) / "edits"
                board.write_bytes(path.read_bytes())
                digest = sha256(board.read_bytes()).hexdigest()
                if expected is not None and digest != expected:
                    raise ValueError("KRT SHA-256 differs from its record")
                result = subprocess.run([driver, "--copies", board, copies], capture_output=True,
                                        text=True, encoding="utf-8", errors="replace", timeout=30)
                code = result.returncode
                if code or result.stdout.splitlines() != READBACKS:
                    if code < 0 or code >= 0x80000000:
                        counts["crashes"] += 1
                    elif code == 3 and ": refused: " in result.stderr and not result.stdout:
                        counts["refused"] += 1
                    else:
                        counts["failed"] += 1
                    print(f"{path.name} exit {code}: {result.stdout!r} {result.stderr!r}", flush=True)
                    continue
                counts["accepted"] += 1
                counts["readbacks"] += len(READBACKS)
                if sha256(board.read_bytes()).hexdigest() != digest:
                    raise ValueError("Driver changed its input")
                pads, tracks = check_copies(board, copies)
                counts["interop"] += len(VALUES)
                print(f"{path.name} {digest} pads={pads} tracks={tracks} OK", flush=True)
        except (OSError, ValueError, RuntimeError, subprocess.TimeoutExpired) as error:
            counts["failed"] += 1
            print(f"{path.name} failed: {error}", flush=True)
    print(json.dumps(counts))
    return counts == dict(attempted=29, accepted=29, refused=0, skipped=0, failed=0,
                          crashes=0, readbacks=116, interop=87)


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit("Supply the driver path and the KiCad demos directory.")
    version = pcbnew.GetBuildVersion()
    print(f"pcbnew {version}", flush=True)
    if version != "10.0.9":
        sys.exit("Use KiCad 10.0.9")
    sys.exit(0 if replay(Path(sys.argv[1]).resolve(), Path(sys.argv[2])) else 1)
