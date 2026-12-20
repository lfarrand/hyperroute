"""Add two witness tracks to separate copies. Check error signatures and open nets."""
import csv
import json
from pathlib import Path
import shutil
import sys
import tempfile

from inputs import HERE
from ledger import pcbnew, rt


def check(root, row):
    name = row["board"]
    source = root / "krt" / f"{name}.routed.kicad_pcb"
    with tempfile.TemporaryDirectory() as work:
        copy = Path(work) / source.name
        shutil.copyfile(source, copy)
        for ext in (".kicad_pro", ".kicad_dru"):
            if source.with_suffix(ext).exists():
                shutil.copyfile(source.with_suffix(ext), copy.with_suffix(ext))
        before = rt.drc(str(copy), str(copy.parent / "before.json"))
        board = pcbnew.LoadBoard(str(copy))
        pad, = [p for fp in board.GetFootprints() for p in fp.Pads()
                if fp.GetReference() + "-" + p.GetNumber() == row["pad"]
                and rt.plain_net_name(p.GetNetname()) == row["net"]]
        track = pcbnew.PCB_TRACK(board)
        track.SetNetCode(pad.GetNetCode())
        track.SetLayer(board.GetLayerID(row["layer"]))
        track.SetWidth(round(float(row["stub_um"]) * 1000))

        def point(i):
            return pcbnew.VECTOR2I(round(float(row[f"x{i}_um"]) * 1000), -round(float(row[f"y{i}_um"]) * 1000))

        track.SetStart(point(0))
        track.SetEnd(point(1))
        if not pad.HitTest(track.GetStart()) or not pad.IsOnLayer(track.GetLayer()):
            raise ValueError(f"{name} start outside pad")
        board.Add(track)
        if not pcbnew.SaveBoard(str(copy), board):
            raise ValueError(f"{name} save failed")
        saved = pcbnew.LoadBoard(str(copy))
        if not any(t.m_Uuid == track.m_Uuid and t.GetNetCode() == pad.GetNetCode()
                   and t.GetStart() == point(0) and t.GetEnd() == point(1)
                   and t.GetWidth() == track.GetWidth() and t.GetLayer() == track.GetLayer()
                   for t in saved.GetTracks()):
            raise ValueError(f"{name} track did not survive reload")
        after = rt.drc(str(copy), str(copy.parent / "after.json"))
        delta = rt.new_violations(after, before)
        if delta or before["unconnected_nets"] != after["unconnected_nets"]:
            raise ValueError(f"{name} DRC or open nets changed: {delta}")
        return dict(board=name, pad=row["pad"], new_errors=delta, errors_before=before["violations"],
                    errors_after=after["violations"], open_before=before["unconnected"], open_after=after["unconnected"])


if __name__ == "__main__":
    if pcbnew.GetBuildVersion() != "10.0.9":
        raise ValueError("Use KiCad 10.0.9")
    with (HERE / "ledger.csv").open(encoding="utf-8", newline="") as stream:
        rows = list(csv.DictReader(stream))
    for board, pad in [("haasoscope_pro_max_test", "U3-C3"), ("rp2350_fpga_eensy_prePlane", "RN1-2")]:
        row, = [r for r in rows if r["board"] == board and r["pad"] == pad]
        print(json.dumps(check(Path(sys.argv[1]), row)))
