# SPDX-License-Identifier: AGPL-3.0-or-later
"""Repeat the item 102 direct bootstrap check without routing."""
import argparse
from collections import defaultdict
import csv
from hashlib import sha256
import json
from pathlib import Path
import subprocess

import pcbnew

HERE = Path(__file__).resolve().parent


def read_inputs(folder):
    sources = (folder / "large-sources.json").read_bytes()
    if sha256(sources).hexdigest() != "546809811a62a37f379a49758f1d68260a6b846efc50a48c41e82f4bada06c57":
        raise ValueError("Use the original item 132 source list")
    text = (HERE / "expected.tsv").read_text(encoding="utf-8")
    if sha256(text.encode()).hexdigest() != "dcf8f966e35bce8469792e5b8c86ddaf0e34f32b06de7fd1b342776220f93fa8":
        raise ValueError("The recorded connections changed")
    rows = defaultdict(list)
    for row in csv.DictReader(text.splitlines(), delimiter="\t"):
        rows[row["board"]].append(row)

    inputs = []
    for name, source in json.loads(sources).items():
        board = folder / name
        for filename, digest in source["sha256"].items():
            path = board.parent / filename
            if sha256(path.read_bytes()).hexdigest() != digest:
                raise ValueError(f"Changed input: {path}")
        for ext in (".kicad_pro", ".kicad_dru"):
            path = board.with_suffix(ext)
            if path.exists() and path.name not in source["sha256"]:
                raise ValueError(f"Extra input: {path}")
        controls = rows.pop(board.parent.name)
        verify_pads(board, controls)
        inputs.append((board, controls))
    if rows:
        raise ValueError(f"Missing boards: {list(rows)}")
    return inputs


def verify_pads(path, rows):
    board = pcbnew.LoadBoard(str(path))
    pads = defaultdict(list)
    dnp = set()
    for part in board.GetFootprints():
        if part.IsDNP():
            dnp.add(part.GetReference())
        for pad in part.Pads():
            pads[part.GetReference(), pad.GetNumber()].append(
                (part.GetValue(), pad.GetPinFunction(), pad.GetNetname()))

    def check(ref, number, net, value=None, function=None):
        matches = pads[ref, number]
        if len(matches) != 1:
            raise ValueError(f"{path}: expected one pad for {ref}.{number}, got {len(matches)}")
        actual = matches[0]
        if (actual[2] != net or (value is not None and value != actual[0])
                or (function is not None and function != actual[1])):
            raise ValueError(f"{path}: check {ref}.{number} {actual}")

    for row in rows:
        driver, cap = row["driver"], row["capacitor"]
        check(driver, row["supply_pin"], row["supply_net"], row["device"], row["supply_function"])
        check(cap, row["supply_pad"], row["cap_net"], row["value"])
        check(cap, row["return_pad"], row["return_net"], row["value"])
        for pin in row["return_pin"].split("+"):
            check(driver, pin, row["return_net"], row["device"], row["return_function"])
        ref, pin = row["inductor"].split(".")
        check(ref, pin, row["power_net"])
        parts = {driver, cap, ref, row["series"]} - {"-"}
        excluded = parts if row["board"] == "lpddr4-test-board" and cap == "C191" else set()
        if dnp & parts != excluded:
            raise ValueError(f"{path}: check DNP flags for {parts}")
        if row["path"] == "phase":
            for pin in "56789":
                check(driver, pin, row["power_net"], row["device"], "SW_" + pin)
        if row["path"] == "series":
            check(row["series"], "1", row["supply_net"], "R_5R1_0402")
            check(row["series"], "2", row["cap_net"], "R_5R1_0402")


def compare(path, rows, report):
    if report["schema_version"] != 1:
        raise ValueError(f"{path}: check the report format")
    nets = {net["name"]: net for net in report["nets"]}
    for row in rows:
        for key in ("supply_net", "cap_net", "return_net", "power_net"):
            if row[key] not in nets:
                raise ValueError(f"{path}: missing {row[key]}")
        if nets[row["return_net"]]["role"] != "switching_node":
            raise ValueError(f"{path}: changed return role for {row['capacitor']}")
    expected = sorted((r["capacitor"], r["driver"], r["supply_net"], r["return_net"])
                      for r in rows if r["path"] == "direct")
    actual = sorted((r["cap_ref"], r["driver_ref"], r["supply_net"], r["switch_net"])
                    for r in report.get("bootstrap", []))
    if actual != expected:
        raise ValueError(f"{path}: review the change. Expected {expected}, got {actual}")
    for cap, _, _, switch in actual:
        print(path.stem, cap, switch, nets[switch]["evidence"])
    print(path.stem, len(expected), "direct matches,", len(rows) - len(expected), "other circuits")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reader", type=Path)
    parser.add_argument("folder", type=Path)
    args = parser.parse_args()
    if pcbnew.GetBuildVersion() != "10.0.9":
        raise ValueError("Use KiCad 10.0.9")
    for path, rows in read_inputs(args.folder):
        cmd = [args.reader, path]
        first = subprocess.check_output(cmd, creationflags=subprocess.CREATE_NO_WINDOW)
        if first != subprocess.check_output(cmd, creationflags=subprocess.CREATE_NO_WINDOW):
            raise ValueError(f"{path}: different reports")
        compare(path, rows, json.loads(first))


if __name__ == "__main__":
    main()
