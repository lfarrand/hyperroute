# SPDX-License-Identifier: AGPL-3.0-or-later
"""Replay the synthetic item 102 controls. Only the board goes to the reader."""

import argparse
import csv
from hashlib import sha256
import json
from pathlib import Path
import subprocess
import tempfile

import pcbnew


def circuit(row):
    kind = row["circuit"]
    supply, ret = row["supply"], row["return"]
    pins = [(supply, row["pin"])]
    parts = {}
    other = (ret, row["function"])
    if kind == "split":
        parts["U2"] = ("Processor", [other])
    else:
        pins.append(other)
    if kind == "phase":
        pins.append(("OUT_SW", "SW"))
    if kind in ("phase", "buck", "series", "tap"):
        switch = "OUT_SW" if kind == "phase" else ret
        parts["L1"] = ("1uH", [(switch, ""), ("OUT", "")])
    elif kind not in ("bare", "strap", "split"):
        raise ValueError(kind)
    if kind in ("series", "tap"):
        parts["R1"] = ("5.1", [(supply, ""), ("N3", "")])
    parts["C1"] = ("100n", [("N3" if kind == "series" else supply, ""), (ret, "")])
    parts["U1"] = ("Processor" if kind in ("strap", "split") else "Buck", pins)
    return parts


def write_board(path, parts, dnp):
    names = sorted({net for _, pads in parts.values() for net, _ in pads})
    nets = {name: i for i, name in enumerate(names, 1)}
    lines = ['(kicad_pcb (version 20240108) (generator "item102")',
             '(layers (0 "F.Cu" signal) (31 "B.Cu" signal))']
    lines.extend(f'(net {i} "{net}")' for net, i in nets.items())
    for x, (ref, (value, pads)) in enumerate(sorted(parts.items()), 1):
        attr = "smd dnp" if ref in dnp else "smd"
        lines.extend([f'(footprint "Test:Part" (layer "F.Cu") (at {5*x} 10)',
                      f'(property "Reference" "{ref}" (at 0 -2) (layer "F.SilkS"))',
                      f'(property "Value" "{value}" (at 0 -4) (layer "F.Fab"))',
                      f'(attr {attr})'])
        for i, (net, fn) in enumerate(pads, 1):
            function = f'(pinfunction "{fn}")' if fn else ""
            lines.append(f'(pad "{i}" smd rect (at 0 {2*i}) (size 1 1) (layers "F.Cu") '
                         f'(net {nets[net]} "{net}") {function})')
        lines.append(")")
    path.write_text("\n".join(lines + [")", ""]), encoding="utf-8")


def verify_input(path, parts, dnp):
    board = pcbnew.LoadBoard(str(path))
    footprints = list(board.GetFootprints())
    flags = {fp.GetReference() for fp in footprints if fp.IsDNP()}
    actual = {fp.GetReference(): (fp.GetValue(), sorted(
        (pad.GetNumber(), pad.GetNetname(), pad.GetPinFunction()) for pad in fp.Pads()))
        for fp in footprints}
    expected = {ref: (value, [(str(i), net, fn) for i, (net, fn) in enumerate(pads, 1)])
                for ref, (value, pads) in parts.items()}
    if len(footprints) != len(parts) or flags != dnp or actual != expected:
        raise ValueError(f"{path}: check synthetic input {actual}, DNP {flags}")


def compare(row, report):
    case = row["case"]
    if report["schema_version"] != 1:
        raise ValueError(f"{case}: check report format")
    nets = {n["name"]: n for n in report["nets"]}
    net = nets[row["return"]]
    evidence = {
        "name": ("switching_node", "switching-node net name"),
        "topology": ("switching_node", "topological inductor-to-switch bridge"),
        "digital": ("digital_signal", "default digital signal"),
    }
    if (net["role"], net["evidence"]) != evidence[row["evidence"]]:
        raise ValueError(f"{case}: check return classification {net}")
    for _, pads in circuit(row).values():
        for name, _ in pads:
            if name not in nets:
                raise ValueError(f"{case}: missing net {name}")
    expected = [("C1", "U1", row["supply"], row["return"])] if row["predicted"] == "yes" else []
    actual = [(r["cap_ref"], r["driver_ref"], r["supply_net"], r["switch_net"])
              for r in report.get("bootstrap", [])]
    if actual != expected:
        raise ValueError(f"{case}: expected {expected}, got {actual}")
    return {("yes", True): "match", ("yes", False): "miss",
            ("no", True): "false positive", ("no", False): "negative"}[row["intent"], bool(actual)]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reader", type=Path)
    args = parser.parse_args()
    if pcbnew.GetBuildVersion() != "10.0.9":
        raise ValueError("Use KiCad 10.0.9")
    table = Path(__file__).with_name("expected.tsv").read_text(encoding="utf-8")
    digest = "2ce8c15d3d6e30afb619ccd2011bee91c20844eabbed623ba076cd24dc07af04"
    if sha256(table.encode()).hexdigest() != digest:
        raise ValueError("Controls differ from commit b10c8749")
    rows = csv.DictReader(table.splitlines(), delimiter="\t")
    with tempfile.TemporaryDirectory() as folder:
        path = Path(folder) / "control.kicad_pcb"
        for row in rows:
            parts = circuit(row)
            dnp = set() if row["dnp"] == "-" else set(row["dnp"].split(","))
            write_board(path, parts, dnp)
            verify_input(path, parts, dnp)
            command = [args.reader.resolve(), path]
            raw = subprocess.check_output(command)
            if raw != subprocess.check_output(command):
                raise ValueError(f"{row['case']}: reports differ")
            print(row["case"], compare(row, json.loads(raw)), row["evidence"])


if __name__ == "__main__":
    main()
