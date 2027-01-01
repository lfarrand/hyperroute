"""Run the native KiCad checks on the two Item 969 boards."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys

import pcbnew
import wx


def run(*args):
    return subprocess.run(args, check=True, capture_output=True, text=True).stdout.strip()


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def check(router, root, name):
    source = root / (name + "-bare.kicad_pcb")
    dsn = source.with_suffix(".dsn")
    board = pcbnew.LoadBoard(str(source))
    pcbnew.ExportSpecctraDSN(board, str(dsn))
    assert '(host_version "10.0.9")' in dsn.read_text()
    session = root / (name + ".ses")
    target = root / (name + "-cli.kicad_pcb")
    drc = root / (name + "-cli.json")
    args = [router, "--input", dsn, "--pcb-in", source, "--output", session, "--pcb-out", target]
    run(*args, "--threads", "1")
    control = pcbnew.LoadBoard(str(target))
    assert sum(isinstance(t, pcbnew.PCB_VIA) for t in control.GetTracks()) == 2
    hashes = set()
    for threads in ("1", "4"):
        for _ in range(3):
            run(*args, "--threads", threads, "--topological-cdt")
            hashes.add((digest(target), digest(session)))
    assert len(hashes) == 1
    result = pcbnew.LoadBoard(str(target))
    assert sum(isinstance(t, pcbnew.PCB_ARC) for t in result.GetTracks()) == 16
    assert not any(isinstance(t, pcbnew.PCB_VIA) for t in result.GetTracks())
    for path in (target, root / (name + ".kicad_pcb")):
        run("kicad-cli", "pcb", "drc", "--all-track-errors", "--format", "json", "--output", drc, path)
        report = json.loads(drc.read_text())
        assert not report["violations"] and not report["unconnected_items"], report
    print(name, *hashes.pop())


if __name__ == "__main__":
    app = wx.App(False)
    assert pcbnew.GetBuildVersion() == run("kicad-cli", "version") == "10.0.9"
    for case in ("field", "bus"):
        check(sys.argv[1], Path(sys.argv[2]), case)
