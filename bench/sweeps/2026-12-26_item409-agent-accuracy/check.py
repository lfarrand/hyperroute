# SPDX-License-Identifier: AGPL-3.0-or-later
"""Prepare separate local inputs, or score two sealed replies for item 409."""

import argparse
from collections import Counter
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import xml.etree.ElementTree as ET

HERE = Path(__file__).resolve().parent
TOOLS = HERE.parents[2] / "tools"
PROJECTS = ("pic_programmer", "StickHub", "complex_hierarchy")
SERVER = ("design_query_mcp", "kicad_noswig", "kicad_roundtrip", "session_copper",
          "review_record", "interface_diff", "review_anchors", "visual_report")
VERSION = "10.0.9"
HIDDEN = subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def snapshot(folder):
    return {p.relative_to(folder).as_posix(): digest(p) for p in folder.rglob("*") if p.is_file()}


def tasks():
    rows = {}
    counts = Counter()
    for line in (HERE / "TASK.md").read_text(encoding="utf-8").splitlines():
        if line.startswith("## "):
            project = line[3:]
        elif line[:1] in ("P", "S", "H") and line[1:3].isdigit():
            qid, kind, *args = line.split()
            if qid in rows or len(args) != {"part": 1, "pin": 3, "net": 2}[kind]:
                raise ValueError(line)
            rows[qid] = project, kind, args
            counts[project, kind] += 1
    if counts != {(p, k): 3 for p in PROJECTS for k in ("part", "pin", "net")}:
        raise ValueError("Check the task count for each project and category.")
    return rows


def one(items):
    item, = items
    if item is None or item == "":
        raise ValueError("KiCad returned an empty field.")
    return item


def evidence(project, folder, judge, pcbnew):
    # KiCad can create side files. Use the private copy for both readers.
    copy = shutil.copytree(folder, judge / project)
    xml = judge / (project + ".xml")
    subprocess.run(["kicad-cli", "sch", "export", "netlist", "--format", "kicadxml",
                    "--output", xml, copy / (project + ".kicad_sch")], check=True, creationflags=HIDDEN)
    root = ET.parse(xml)
    board = pcbnew.LoadBoard(str(copy / (project + ".kicad_pcb")))
    pads = [(fp.GetReference(), pad.GetNumber(), pad.GetNetname())
            for fp in board.GetFootprints() for pad in fp.Pads()]
    key = {}
    for qid, (name, kind, args) in tasks().items():
        if name != project:
            continue
        ref = args[0]
        if kind == "part":
            value = one(c.findtext("value") for c in root.findall("components/comp") if c.get("ref") == ref)
            if value != one(fp.GetValue() for fp in board.GetFootprints() if fp.GetReference() == ref):
                raise ValueError(f"{qid}: PCB and schematic values differ.")
            key[qid] = value
            continue
        number = args[1]
        net = one(n for n in root.findall("nets/net")
                  if any((p.get("ref"), p.get("pin")) == (ref, number) for p in n))
        pad_net = one(n for r, pin, n in pads if (r, pin) == (ref, number))
        if net.get("name") != pad_net:
            raise ValueError(f"{qid}: PCB and schematic net names differ.")
        if kind == "net":
            key[qid] = pad_net
        else:
            target = args[2]
            pin = one(p.get("pin") for p in net if p.get("ref") == target)
            if pin != one(num for r, num, n in pads if r == target and n == pad_net):
                raise ValueError(f"{qid}: PCB and schematic pin numbers differ.")
            key[qid] = pin
    return key


def answer_key(work):
    import pcbnew

    cli = subprocess.check_output(["kicad-cli", "version"], text=True, creationflags=HIDDEN).strip()
    module = pcbnew.GetBuildVersion()
    if cli != VERSION or module != VERSION:
        raise ValueError(f"Need KiCad {VERSION}. CLI {cli}, pcbnew {module}.")
    key = {}
    with tempfile.TemporaryDirectory() as tmp:
        for project in PROJECTS:
            key.update(evidence(project, work / "raw" / project, Path(tmp), pcbnew))
    if key.keys() != tasks().keys():
        raise ValueError("The key does not cover all tasks.")
    return key


def prepare(demos, work):
    work.mkdir()
    for project in PROJECTS:
        src = demos / project.lower()
        dest = work / "raw" / project
        dest.mkdir(parents=True)
        for path in [src / (project + ".kicad_pcb"), *src.glob("*.kicad_sch")]:
            shutil.copyfile(path, dest / path.name)
    shutil.copytree(work / "raw", work / "mcp")
    server = work / "mcp" / "tools"
    server.mkdir()
    for name in SERVER:
        shutil.copyfile(TOOLS / (name + ".py"), server / (name + ".py"))
    for arm in ("raw", "mcp"):
        shutil.copyfile(HERE / "TASK.md", work / arm / "TASK.md")


def check_inputs(work):
    frozen = json.loads((HERE / "frozen.json").read_text(encoding="utf-8"))
    raw = snapshot(work / "raw")
    mcp = snapshot(work / "mcp")
    if raw != {k: v for k, v in mcp.items() if not k.startswith("tools/")} or mcp != frozen["files"]:
        raise ValueError("The files differ from the frozen inputs.")
    if digest(HERE / "TASK.md") != raw["TASK.md"]:
        raise ValueError("The task text changed.")
    key = answer_key(work)
    if hashlib.sha256(json.dumps(key, sort_keys=True).encode()).hexdigest() != frozen["key_sha256"]:
        raise ValueError("The key differs from the frozen key.")
    return key


def unique(pairs):
    obj = dict(pairs)
    if len(obj) != len(pairs):
        raise ValueError("Duplicate ID.")
    return obj


def score(key, reply):
    if not isinstance(reply, dict) or reply.keys() - key.keys():
        raise ValueError("Expected one object with task IDs only.")
    counts = {}
    verdicts = {}
    for qid, (project, kind, _) in tasks().items():
        if qid not in reply:
            verdict = "missing"
        elif reply[qid] is None or reply[qid] == "":
            verdict = "unknown"
        elif not isinstance(reply[qid], str):
            raise ValueError(f"{qid}: expected a string or null.")
        else:
            verdict = "correct" if reply[qid] == key[qid] else "false"
        verdicts[qid] = verdict
        for group in ("total", project, kind):
            tally = counts.setdefault(group, dict.fromkeys(("correct", "false", "unknown", "missing"), 0))
            tally[verdict] += 1
    return {"counts": counts, "verdicts": verdicts}


def reduction(raw, mcp):
    return mcp["false"] < raw["false"] and mcp["correct"] > raw["correct"]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("work", type=Path)
    actions = parser.add_mutually_exclusive_group()
    actions.add_argument("--prepare", type=Path, metavar="DEMOS")
    actions.add_argument("--score", type=Path, nargs=2, metavar=("RAW", "MCP"))
    args = parser.parse_args()
    if args.prepare:
        prepare(args.prepare, args.work)
    key = check_inputs(args.work)
    if not args.score:
        print("Inputs and key match. No replies scored.")
        return
    results = {}
    for arm, path in zip(("raw", "mcp"), args.score):
        reply = json.loads(path.read_text(encoding="utf-8-sig"), object_pairs_hook=unique)
        results[arm] = score(key, reply)
        results[arm]["reply_sha256"] = digest(path)
    raw, mcp = (results[a]["counts"]["total"] for a in ("raw", "mcp"))
    results["reduction"] = reduction(raw, mcp)
    print(json.dumps(results, indent=2))


if __name__ == "__main__":
    main()
