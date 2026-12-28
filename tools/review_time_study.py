#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Prepare and score the six blind reviews of item 285. Only packet needs KiCad Python."""
import argparse
from collections import Counter, defaultdict
from datetime import datetime
import hashlib
import json
import math
from pathlib import Path
import re
import secrets
import statistics
import tempfile

import kicad_noswig as ns
import kicad_roundtrip as kr

STUDY = Path(__file__).resolve().parents[1] / "bench/sweeps/2026-12-28_item285-review-time"
IDS = tuple(f"P{i:02}" for i in range(1, 7))
ROUTES = ("designer", "hyperroute")
CATEGORIES = ("path", "via", "width", "clearance", "return_path", "access", "other")
HEX = re.compile("[0-9a-f]{64}")
LIMIT = "n = 6 boards. No inference to other boards or reviewers."


def require(condition, message):
    if not condition:
        raise ValueError(message)


def fields(obj, names):
    require(isinstance(obj, dict) and obj.keys() == set(names.split()), f"Expected fields: {names}")


def unique(items):
    data = dict(items)
    require(len(data) == len(items), "Duplicate JSON field")
    return data


def decode(raw, receipt=None):
    require(receipt is None or hashlib.sha256(raw).hexdigest() == receipt, "Wrong file digest")
    return json.loads(raw.decode("utf-8"), object_pairs_hook=unique)


def read(path, receipt=None):
    return decode(path.read_bytes(), receipt)


def encode(value):
    return (json.dumps(value, indent=2, sort_keys=True, allow_nan=False) + "\n").encode()


def digest(value):
    return hashlib.sha256(encode(value)).hexdigest()


def validate_boards(boards):
    require(isinstance(boards, list) and len(boards) == len(IDS), "Expected six boards")
    seen = set()
    for ident, board in zip(IDS, boards):
        fields(board, "board_id demo connections designer_open hyperroute_open new_drc "
                      "designer_drc hyperroute_drc source_sha256 project_sha256 session_sha256 routed_sha256")
        demo = board["demo"]
        require(board["board_id"] == ident and isinstance(demo, str)
                and re.fullmatch(r"[\w -]+/[\w -]+\.kicad_pcb", demo) and demo not in seen,
                "Invalid board list or order")
        seen.add(demo)
        for name, value in board.items():
            if name.endswith("_sha256"):
                require(isinstance(value, str) and HEX.fullmatch(value), f"Invalid digest for {name}")
            elif name not in ("board_id", "demo"):
                require(type(value) is int and value >= 0, f"Invalid count for {name}")
        require(board["connections"] and not (board["designer_open"] or board["hyperroute_open"]
                                               or board["new_drc"]), "Incomplete board or new violation")


def template(packet_digest=None):
    return {"packet_sha256": packet_digest, "reviewer_id": None,
            "boards": [{"board_id": ident, "preference": None,
                        "candidates": [{"label": label, "seconds": None, "edits": None,
                                        "completed_at": None} for label in "AB"]} for ident in IDS]}


def scrub(text):
    """Re-emit KiCad 10 atoms. Comments and whitespace between atoms never reach the packet."""
    root, = ns.parse_sexpr(text)
    require(root.head == "kicad_pcb" and root.find("segment"), "Expected a routed KiCad board")

    metadata = {"generator", "generator_version", "title_block", "comment", "author", "descr",
                "tags", "model", "path", "sheetname", "sheetfile", "embedded_files", "uuid", "tstamp"}

    def render(node):
        if not node.is_list:
            return text[node.start:node.end]
        return "(" + " ".join(render(item) for item in node.items if item.head not in metadata) + ")"

    # A custom footprint field can carry author information. Keep only the electrical labels.
    for fp in root.find_all("footprint"):
        fp.items = [item for item in fp.items if item.head != "property"
                    or item.atom(1) in ("Reference", "Value")]
    parts, copper = [], []
    for item in root.items[1:]:
        if item.head in metadata or item.head in ("property", "group"):
            continue
        (copper if item.head in ("segment", "via", "arc", "zone") else parts).append(render(item))
    result = "(kicad_pcb\n" + "\n".join(parts + sorted(copper)) + "\n)\n"
    require(not re.search(r"hyperroute|designer|autorout|freerout|\.kicad_pcb|\.ses\b",
                          result, re.I), "Possible route label in the board")
    return result.encode()


def normalize(path):
    """Read legacy boards with the same KiCad version that saved the imported route."""
    import pcbnew
    require(pcbnew.GetBuildVersion().split("-")[0] == "10.0.9", "Use KiCad 10.0.9")
    with tempfile.TemporaryDirectory() as tmp, kr.seeded_uuids(pcbnew, str(path)):
        dest = Path(tmp) / "copy.kicad_pcb"
        require(pcbnew.SaveBoard(str(dest), pcbnew.LoadBoard(str(path))), "KiCad cannot save the board")
        return dest.read_text(encoding="utf-8")


def candidates(board, demos, runs):
    source = demos / board["demo"]
    project = source.with_suffix(".kicad_pro")
    routed = runs / (source.stem + ".routed.kicad_pcb")
    session = runs / (source.stem + ".ses")
    for name, path in (("source", source), ("project", project), ("routed", routed), ("session", session)):
        require(kr.file_sha256(str(path)) == board[name + "_sha256"], f"Wrong {name} digest")
    pro = read(project)
    rules = encode({"board": {"design_settings": pro["board"]["design_settings"]},
                    "net_settings": pro["net_settings"]})
    pair = {"designer": scrub(normalize(source)), "hyperroute": scrub(routed.read_text(encoding="utf-8"))}
    require(pair["designer"] != pair["hyperroute"], "Identical routes")

    # scrub writes one expression per line. Only the routing can differ in this sample.
    def background(raw):
        return [line for line in raw.splitlines() if not line.startswith(
            (b"(segment ", b"(arc ", b"(via ", b"(zone "))]

    require(background(pair["designer"]) == background(pair["hyperroute"]), "Different board metadata")
    return pair, rules


def key_for(boards, seed, files):
    require(isinstance(seed, str) and HEX.fullmatch(seed), "Expected a 64-digit hex seed")
    order = sorted(IDS, key=lambda ident: digest([seed, ident]))
    mapping = {ident: dict(zip("AB", ROUTES if ident in order[:3] else ROUTES[::-1])) for ident in IDS}
    return {"seed": seed, "boards_sha256": digest(boards), "files": files, "routes": mapping}


def check_key(boards, key):
    fields(key, "seed boards_sha256 files routes")
    require(key == key_for(boards, key["seed"], key["files"]), "Wrong key or board list")
    names = {f"{ident}-Candidate {label}.{ext}" for ident in IDS for label in "AB"
             for ext in ("kicad_pcb", "kicad_pro")}
    files = key["files"]
    require(isinstance(files, dict) and files.keys() == names and
            all(isinstance(v, str) and HEX.fullmatch(v) for v in files.values()), "Invalid file list")


def check_packet(boards, out):
    key = read(out / "key.json")
    check_key(boards, key)
    folder = out / "reviewer"
    require({p.name for p in folder.iterdir()} == set(key["files"]) | {"form.json"},
            "Unexpected reviewer files")
    for name, expected in key["files"].items():
        require(kr.file_sha256(str(folder / name)) == expected, "Wrong candidate digest")
    require(read(folder / "form.json") == template(digest(key)), "Wrong reviewer form")
    return digest(key)


def packet(boards, demos, runs, out, seed):
    key = key_for(boards, seed, {})
    folder = out / "reviewer"
    out.mkdir()
    folder.mkdir()
    for board in boards:
        pair, rules = candidates(board, demos, runs)
        ident = board["board_id"]
        for label, route in key["routes"][ident].items():
            for ext, raw in (("kicad_pcb", pair[route]), ("kicad_pro", rules)):
                name = f"{ident}-Candidate {label}.{ext}"
                (folder / name).write_bytes(raw)
                key["files"][name] = hashlib.sha256(raw).hexdigest()
    (out / "key.json").write_bytes(encode(key))
    (folder / "form.json").write_bytes(encode(template(digest(key))))
    return check_packet(boards, out)


def validate_form(form, packet_digest):
    fields(form, "reviewer_id packet_sha256 boards")
    reviewer = form["reviewer_id"]
    require(isinstance(reviewer, str) and re.fullmatch(r"[A-Za-z0-9_-]{1,40}", reviewer),
            "Invalid reviewer ID")
    require(form["packet_sha256"] == packet_digest, "Wrong packet digest")
    rows = form["boards"]
    require(isinstance(rows, list) and len(rows) == len(IDS), "Expected six reviews")
    for ident, row in zip(IDS, rows):
        fields(row, "board_id candidates preference")
        require(row["board_id"] == ident and row["preference"] in ("A", "B", "tie"),
                "Wrong board list or preference")
        pair = row["candidates"]
        require(isinstance(pair, list) and len(pair) == 2, "Expected a pair")
        for label, entry in zip("AB", pair):
            fields(entry, "label seconds edits completed_at")
            require(entry["label"] == label, "Wrong candidate")
            seconds = entry["seconds"]
            require(type(seconds) in (int, float) and 0 < seconds < math.inf, "Expected positive seconds")
            stamp = entry["completed_at"]
            require(isinstance(stamp, str) and re.fullmatch(r"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ", stamp),
                    "Expected a UTC timestamp")
            datetime.strptime(stamp, "%Y-%m-%dT%H:%M:%SZ")
            require(isinstance(entry["edits"], list), "Expected an edit list")
            for edit in entry["edits"]:
                fields(edit, "category text")
                require(edit["category"] in CATEGORIES and isinstance(edit["text"], str)
                        and edit["text"].strip(), "Invalid edit")


def score(boards, key, forms):
    check_key(boards, key)
    require(len(forms) == 2, "Two reviewers are necessary")
    for form in forms:
        validate_form(form, digest(key))
    require(forms[0]["reviewer_id"].lower() != forms[1]["reviewer_id"].lower(), "Duplicate reviewer")
    times = {route: [] for route in ROUTES}
    votes = Counter(dict.fromkeys((*ROUTES, "tie"), 0))
    edits = defaultdict(set)
    table = []
    for index, board in enumerate(boards):
        ident = board["board_id"]
        mapping = key["routes"][ident]
        for form in forms:
            row = form["boards"][index]
            vote = mapping.get(row["preference"], "tie")
            votes[vote] += 1
            result = {"reviewer_id": form["reviewer_id"], "board_id": ident,
                      "demo": board["demo"], "preference": vote}
            for entry in row["candidates"]:
                route = mapping[entry["label"]]
                result[route] = entry
                times[route].append(entry["seconds"])
                for edit in entry["edits"]:
                    edits[route, edit["category"]].add(ident)
            table.append(result)
    proposed = [{"route": route, "category": category, "board_count": len(ids), "board_ids": sorted(ids)}
                for (route, category), ids in sorted(edits.items()) if len(ids) >= 2]
    return {"n": len(boards), "reviewers": 2, "scope": LIMIT, "table": table, "preferences": votes,
            "median_seconds": {k: statistics.median(v) for k, v in times.items()},
            "proposed_items": proposed}


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    make = commands.add_parser("packet")
    for name in ("demos", "runs", "out"):
        make.add_argument(name, type=Path)
    make.add_argument("--repeat-key", type=Path)
    commands.add_parser("check").add_argument("out", type=Path)
    submit = commands.add_parser("receipt")
    submit.add_argument("form", type=Path)
    report = commands.add_parser("score")
    report.add_argument("key", type=Path)
    report.add_argument("submissions", nargs=4, metavar="FORM_OR_SHA256")
    archive = commands.add_parser("archive")
    archive.add_argument("--no-second-reviewer", action="store_true", required=True)
    args = parser.parse_args(argv)
    boards = read(STUDY / "board_list.json")
    validate_boards(boards)
    blank = read(STUDY / "review_form_template.json")
    require(blank == template(), "Wrong blank form")
    if args.action == "packet":
        seed = read(args.repeat_key)["seed"] if args.repeat_key else secrets.token_hex(32)
        print(packet(boards, args.demos, args.runs, args.out, seed))
    elif args.action == "check":
        print(check_packet(boards, args.out))
    elif args.action == "receipt":
        raw = args.form.read_bytes()
        form = decode(raw)
        stamp = form.get("packet_sha256") if isinstance(form, dict) else None
        require(isinstance(stamp, str) and HEX.fullmatch(stamp), "Missing packet digest")
        validate_form(form, stamp)
        print(hashlib.sha256(raw).hexdigest())
    elif args.action == "archive":
        print(json.dumps({"status": "closed without a second reviewer", "boards_sha256": digest(boards),
                          "blank_form": blank}, indent=2))
    else:
        a, sha_a, b, sha_b = args.submissions
        result = score(boards, read(args.key), [read(Path(a), sha_a), read(Path(b), sha_b)])
        print(encode(result).decode(), end="")


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, KeyError) as error:
        raise SystemExit(str(error)) from error
