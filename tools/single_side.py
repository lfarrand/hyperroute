#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Route a single copper side. Check the original pins through fitted insulated jumpers."""

import argparse
from collections import Counter, defaultdict
import csv
from itertools import combinations, islice, product
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

import kicad_noswig as ns
from kicad_roundtrip import violation_signature


# A separate symbol keeps the jumper independent of any resistor in the sheet library.
JUMPER = dict(lib_id="HyperRoute:InsulatedJumper", ref_prefix="JP", default_value="Insulated jumper",
              description="Insulated jumper", hide_pin_names=True,
              pins=[dict(number="1", at_x_mm=0, at_y_mm=3.81, angle_deg=270),
                    dict(number="2", at_x_mm=0, at_y_mm=-3.81, angle_deg=90)],
              polylines=[dict(pts_mm=[[0, 1.27], [0.76, 0.76], [0.76, -0.76], [0, -1.27]])])


# Only these records can omit a drawing layer. Board layer definitions and the
# stackup describe available materials. Neither puts copper in the artwork.
BOARD_INFO = set("""
    version generator generator_version host general paper page title_block
    property net net_class group variants embedded_fonts embedded_files
""".split())
FOOTPRINT_INFO = set("""
    uuid tstamp at locked placed descr tags path sheetname sheetfile attr model group
    autoplace_cost90 autoplace_cost180 solder_mask_margin solder_paste_margin solder_paste_ratio
    solder_paste_margin_ratio clearance zone_connect thermal_width thermal_gap private_layers
    duplicate_pad_numbers_are_jumpers net_tie_pad_groups allow_soldermask_bridges
    embedded_fonts embedded_files
""".split())
DRAWINGS = {"dimension", "target", "image", "table"} | {
    prefix + kind for prefix in ("gr_", "fp_")
    for kind in ("arc", "circle", "curve", "line", "poly", "rect", "text", "text_box")
}


def check_artwork(board, side):
    """Audit the original records, including items the DSN exporter cannot represent."""
    root = board["root"]
    if len(root.find_all("layers")) != 1 or board["text"][root.end:].strip():
        raise ValueError("Expected one board and one layer table.")
    non_copper = {n.atom(1) for n in root.find("layers").items[1:] if n.is_list
                  and n.atom(2) == "user" and n.atom(1) and not n.atom(1).endswith(".Cu")}

    def inspect(node, role=None):
        declarations = node.find_all("layer") + node.find_all("layers")
        if len(declarations) > 1 or (role and not declarations):
            raise ValueError(f"Missing or ambiguous layers on {node.head}.")
        for field in declarations:
            names = [item.value for item in field.items[1:] if not item.is_list]
            if not names or len(names) != len(field.items) - 1:
                raise ValueError(f"Invalid layer set on {node.head}.")
            if role == "mount":
                if field.head != "layer" or names not in (["F.Cu"], ["B.Cu"]):
                    raise ValueError("Invalid footprint side.")
            elif role == "track":
                if field.head != "layer" or names != [side]:
                    raise ValueError(f"A track must use {side} only.")
            elif role == "pad":
                if field.head != "layers" or names.count(side) != 1 or set(names) - non_copper - {side, "*.Mask"}:
                    raise ValueError(f"Unsupported pad layers on {side}.")
            else:
                if field.head == "layer" and names[1:] == ["knockout"]:
                    names.pop()
                if set(names) - non_copper or (field.head == "layer" and len(names) != 1):
                    raise ValueError(f"Copper graphics or unknown layers on {node.head} {names}.")
        for child in node.items[1:]:
            if not child.is_list or child.head in ("layer", "layers"):
                continue
            if child.head in ("layer_set", "layer_mask", "padstack", "zone", "via"):
                raise ValueError(f"Unsupported single-side record {child.head}.")
            if role == "mount":
                record(child, footprint=True)
            else:
                inspect(child)

    def record(item, footprint=False):
        tag = item.head
        if not footprint and tag in ("layers", "setup"):
            return
        if not footprint and tag in ("footprint", "module"):
            inspect(item, "mount")
        elif not footprint and tag in ("segment", "arc"):
            inspect(item, "track")
        elif footprint and tag == "pad":
            inspect(item, "pad")
        elif tag in DRAWINGS or (footprint and tag == "property"):
            inspect(item, "drawing")
        elif tag in (FOOTPRINT_INFO if footprint else BOARD_INFO):
            inspect(item)
        else:
            raise ValueError(f"Unsupported single-side record {tag}.")

    for item in root.items[1:]:
        record(item)


def check_side(board, side):
    if side not in ("F.Cu", "B.Cu") or side not in board["copper_canonical"]:
        raise ValueError("Select F.Cu or B.Cu on this board.")
    if board["vias"] or any(t["layer"] != side for t in board["tracks"]):
        raise ValueError(f"A via or a track outside {side} is present.")
    if any(p["cu_layers"] != [side] for p in board["pads"]):
        raise ValueError(f"Each pad must use {side} only.")
    check_artwork(board, side)


def check_plots(pcb, layers, side, work):
    """Require an empty KiCad 10.0.9 plot for every unused copper layer."""
    if (layers[:1] != ["F.Cu"] or layers[-1:] != ["B.Cu"] or len(layers) != len(set(layers))
            or any(not re.fullmatch(r"In[1-9][0-9]*\.Cu", name) for name in layers[1:-1])):
        raise ValueError("Cannot identify the copper stack.")
    unused = [name for name in layers if name != side]
    with tempfile.TemporaryDirectory(dir=work) as folder:
        run("kicad-cli", "pcb", "export", "gerbers", "--layers", ",".join(unused), "--precision", "6",
            "--no-protel-ext", "--no-x2", "--no-netlist", "--output", folder, pcb)
        plots = list(Path(folder).glob("*.gbr"))
        if len(plots) != len(unused):
            raise ValueError("KiCad did not plot each unused copper layer.")
        for name in unused:
            plot = Path(folder) / f"{pcb.stem}-{name.replace('.', '_')}.gbr"
            # DRC permits artwork on copper. Accept only the empty plot prologue
            # and end marker. A new command or format needs an explicit review.
            lines = plot.read_text(encoding="utf-8").splitlines()
            # The first '*' ends a comment. A command can follow it on the same line.
            commands = [s for s in lines if not re.fullmatch(r"G04 [^*]*\*", s)]
            if commands != ["%FSLAX46Y46*%", "%MOMM*%", "%LPD*%", "G01*", "M02*"]:
                raise ValueError(f"KiCad did not confirm an empty plot on {name}.")
    return unused


def pins(board):
    result = {}
    for p in board["pads"]:
        key = (p["ref"], p["number"])
        if key in result or not all(key):
            raise ValueError(f"Missing or duplicate pin identity {key}.")
        result[key] = p["net"]
    return result


def open_pins(original, routed, links, parts):
    """Count disconnected original pin groups. A net name alone never gives contact."""
    original_pins = pins(original)
    expected = original_pins.copy()
    refs = {fp["ref"]: fp for fp in routed["footprints"]}
    fitted = {row["reference"]: row for row in parts if row["fitted"]}
    edges = []
    for link in links:
        ref = link["reference"]
        first, second = link["terminals"]
        moved = tuple(link["moved_pin"])
        if expected.get(moved) != first["net"] or second["net"] in expected.values():
            raise ValueError(f"Invalid net split for {ref}.")
        expected[moved] = second["net"]
        a, b = (ref, "1"), (ref, "2")
        expected[a], expected[b] = first["net"], second["net"]
        fp = refs.get(ref)
        if not fp or fp["lib_id"] != link["footprint"] or fp["value"] != link["value"]:
            raise ValueError(f"Missing or incorrect footprint for {ref}.")
        actual = {p["number"]: list(p["pos_nm"]) for p in fp["pads"]}
        if actual != {t["pin"]: t["at_nm"] for t in link["terminals"]}:
            raise ValueError(f"Incorrect terminal location for {ref}.")
        if ref in fitted:
            if fitted[ref] != part_row(link):
                raise ValueError(f"Incorrect part for {ref}.")
            edges.append((a, b))
    if pins(routed) != expected:
        raise ValueError("The pin changes differ from the specified net splits.")

    # Each vertex is a pin. Copper islands and fitted parts supply the only edges.
    graph = defaultdict(set)
    for groups in ns.pad_components(routed).values():
        for group in groups:
            pads = [routed["pads"][i] for i in group]
            ids = [(p["ref"], p["number"]) for p in pads]
            edges.extend((ids[0], pin) for pin in ids[1:])
    for a, b in edges:
        graph[a].add(b)
        graph[b].add(a)
    seen = set()
    islands = defaultdict(int)
    for pin, net in original_pins.items():
        if net and pin not in seen:
            islands[net] += 1
            todo = [pin]
            while todo:
                vertex = todo.pop()
                if vertex not in seen:
                    seen.add(vertex)
                    todo.extend(graph[vertex] - seen)
    return {name: n - 1 for name, n in sorted(islands.items()) if n > 1}


def part_row(link):
    return {key: link[key] for key in ("reference", "value", "footprint")} | {"fitted": True}


def run(*cmd, partial=False):
    proc = subprocess.run(cmd, text=True, capture_output=True)
    if proc.returncode and not (partial and proc.returncode == 2):
        raise RuntimeError(f"{cmd[0]} exited with {proc.returncode}. {proc.stderr or proc.stdout}")
    return proc.stdout


def route(router, pcb, side, work, path=None):
    board = ns.parse_board(pcb)
    check_side(board, side)
    # Keep both layers in the KiCad file. Only the DSN input loses a layer.
    edits = [(n.start, n.end, "") for n in board["root"].find("layers").items
             if n.is_list and n.atom(1).endswith(".Cu") and n.atom(1) != side]
    projected = ns._apply_span_edits(pcb, edits)
    dsn = work / "input.dsn"
    dsn.write_text(ns.export_dsn_text(projected, dsn.name, board_path=path), encoding="utf-8")
    with tempfile.TemporaryDirectory(dir=work) as attempt:
        ses = Path(attempt) / "output.ses"
        run(router, "--input", dsn, "--output", ses, "--threads", "1", "--max-iterations", "8", partial=True)
        text = ns.import_ses_text(pcb, ses.read_text(encoding="utf-8"))
    routed = ns.parse_board(text)
    check_side(routed, side)
    return text, routed


def symbol_id(root, ref):
    matches = [s.find("uuid").atom(1) for s in root.find_all("symbol") if ns._footprint_reference(s) == ref]
    if len(matches) != 1:
        raise ValueError(f"Expected one schematic symbol for {ref}.")
    return matches[0]


def drc(pcb, report):
    parity = ns.run_schematic_parity(str(pcb), str(report), require_schematic=True)
    if not parity["passed"]:
        raise ValueError(f"Schematic parity failed. {parity['detail']} {parity['violations']}")
    data = json.loads(report.read_text(encoding="utf-8"))
    count = ns.open_count(data["unconnected_items"])
    if count is None:
        raise ValueError("KiCad reached the report limit for open connections.")
    return data["violations"], count


def _point(point):
    return (isinstance(point, list) and len(point) == 2 and
            all(type(n) is int and abs(n) <= 1_000_000 for n in point))


def validate(board, schematic, plan):
    if set(plan) != {"side", "parts", "sites_um", "splits", "limit"}:
        raise ValueError("Specify side, parts, sites_um, splits and limit.")
    check_side(board, plan["side"])
    if (board["tracks"] or board["zones"] or board["shapes"] or not board["inline_nets"]
            or len(board["outers"]) != 1 or board["outline_skipped"] or board["outline_gaps"]
            or schematic.find("sheet") or any(fp["rule_areas"] for fp in board["footprints"])):
        raise ValueError("Use an unrouted KiCad 10 board without zones and a single schematic sheet.")
    if type(plan["limit"]) is not int or not 1 <= plan["limit"] <= 256:
        raise ValueError("Set the trial limit from 1 to 256.")
    if any(not isinstance(plan[k], list) or len(plan[k]) > 256 for k in ("parts", "sites_um", "splits")):
        raise ValueError("Each list can contain up to 256 entries.")
    if not all(_point(p) for p in plan["sites_um"]):
        raise ValueError("Use integer coordinates in micrometers.")
    names = set()
    for part in plan["parts"]:
        if (set(part) != {"footprint", "length_um", "pad_um", "clearance_um"}
                or not re.fullmatch(r"[A-Za-z0-9_.-]+", part["footprint"])
                or part["footprint"] in names
                or any(type(part[k]) is not int for k in ("length_um", "pad_um", "clearance_um"))
                or not 0 < part["pad_um"] < part["length_um"] <= 100_000
                or not 0 <= part["clearance_um"] <= 100_000):
            raise ValueError("Invalid or duplicate insulated jumper footprint.")
        names.add(part["footprint"])
    original = pins(board)
    used = set()
    for split in plan["splits"]:
        if (set(split) != {"net", "moved_pin", "label_um", "symbol_um"}
                or not _point(split["symbol_um"]) or not _point(split["label_um"])
                or not re.fullmatch(r"/[A-Za-z0-9_.+-]+", split["net"])
                or not isinstance(split["moved_pin"], list) or len(split["moved_pin"]) != 2
                or split["net"] in used or original.get(tuple(split["moved_pin"])) != split["net"]
                or list(original.values()).count(split["net"]) < 2):
            raise ValueError("Invalid or duplicate net split.")
        used.add(split["net"])
        label_node(schematic, split)


def label_node(schematic, split):
    matches = [label for label in schematic.find_all("label") if label.atom(1) == split["net"][1:]
               and [ns._mm_to_nm(label.find("at").num(i)) for i in (1, 2)] ==
               [n * 1000 for n in split["label_um"]]]
    if len(matches) != 1:
        raise ValueError(f"Expected one local label for {split['net']} at {split['label_um']}.")
    return matches[0].items[1]


def obstacles(board):
    boxes = [p["shape"]["bbox"] for p in board["pads"]]
    for fp in board["footprints"]:
        polys = []
        for item in fp["node"].items:
            if item.is_list and (layer := item.find("layer")) and layer.atom(1).endswith(".CrtYd"):
                shape = ns._graphic_to_polygons_nm(item, *fp["pos_nm"], fp["rot_deg"])
                if not shape:
                    raise ValueError(f"Cannot read the courtyard of {fp['ref']}.")
                polys.extend(shape)
        if polys:
            boxes.append(ns._bbox_of_polys(polys))
    return boxes


def clear(board, boxes, link):
    """The square pads and the insulated body occupy one rectangle. Tracks can cross below it."""
    a, b = [t["at_nm"] for t in link["terminals"]]
    r = link["pad_um"] * 500 + link["clearance_um"] * 1000
    x, y, u, v = min(a[0], b[0]) - r, min(a[1], b[1]) - r, max(a[0], b[0]) + r, max(a[1], b[1]) + r
    box = (x, y, u, v)
    if any(ns._boxes_overlap_nm(box, other) for other in boxes):
        return False
    corners = [(x, y), (u, y), (u, v), (x, v)]
    if not ns._point_in_ring((x, y), board["outers"][0]):
        return False
    if any(ns._point_in_ring((x, y), ring) for ring in board["holes"]):
        return False
    for ring in board["outers"] + board["holes"]:
        if ns._point_in_ring(ring[0], corners):
            return False
        if any(ns._seg_seg_dist(c, d, p, q) <= ns.GRAPHIC_ARC_NM
               for c, d in zip(corners, corners[1:] + corners[:1]) for p, q in zip(ring, ring[1:] + ring[:1])):
            return False
    boxes.append(box)
    return True


def trials(board, plan):
    # Count rejected sites too. Do not materialize the Cartesian product of assignments.
    parts = sorted(plan["parts"], key=lambda p: (p["length_um"], p["footprint"]))
    sites = plan["sites_um"]
    if not sites or not parts:
        return
    refs = {fp["ref"] for fp in board["footprints"]}
    nets = set(pins(board).values())
    available = (f"JP{i}" for i in range(1, len(refs) + len(nets) + len(plan["splits"]) + 1)
                 if f"JP{i}" not in refs and f"/HR_JP{i}" not in nets)
    references = [next(available) for _ in plan["splits"]]
    choices = range(min(plan["limit"], len(parts) * len(sites) * 4))
    for count in range(1, len(plan["splits"]) + 1):
        for splits in combinations(plan["splits"], count):
            for indexes in product(choices, repeat=count):
                links = []
                for ref, split, index in zip(references, splits, indexes):
                    i, direction = divmod(index, 4)
                    part, site = parts[i // len(sites)], sites[i % len(sites)]
                    dx, dy = ((1, 0), (0, 1), (-1, 0), (0, -1))[direction]
                    half = part["length_um"] * 500
                    terminals = [dict(pin=str(pin), net=net,
                                      at_nm=[site[0] * 1000 + sign * dx * half, site[1] * 1000 + sign * dy * half])
                                 for pin, sign, net in ((1, -1, split["net"]), (2, 1, "/HR_" + ref))]
                    links.append(dict(part, **split, reference=ref, value="Insulated jumper", terminals=terminals))
                yield links


def make_footprint(side, link, uid, sheet):
    ref = link["reference"]
    face = side[0]
    x, y = link["terminals"][0]["at_nm"]
    dx, dy = [b - a for a, b in zip((x, y), link["terminals"][1]["at_nm"])]
    pad = link["pad_um"] * 1000
    radius = pad // 2 + link["clearance_um"] * 1000
    mm = ns._nm_to_mm
    identity = ns._deterministic_uuid
    pads = []
    for terminal, px, py in zip(link["terminals"], (0, dx), (0, dy)):
        pads.append(f'(pad "{terminal["pin"]}" smd rect (at {mm(px)} {mm(py)}) '
                    f'(size {mm(pad)} {mm(pad)}) (layers "{side}" "{face}.Mask") '
                    f'(net "{terminal["net"]}") (pintype "passive") '
                    f'(uuid "{identity(uid + "/" + terminal["pin"])}"))')
    return f"""
    (footprint "{link["footprint"]}" (layer "{side}") (uuid "{identity(uid)}")
      (at {mm(x)} {mm(y)})
      (property "Reference" "{ref}" (at 0 0) (layer "{face}.Fab") (hide yes))
      (property "Value" "{link["value"]}" (at 0 0) (layer "{face}.Fab") (hide yes))
      (property "Description" "{link["value"]}" (at 0 0) (layer "{face}.Fab") (hide yes))
      (path "/{uid}") (sheetname "/") (sheetfile {ns._quote_kicad_str(sheet)}) (attr smd)
      (fp_rect (start {mm(min(dx, 0) - radius)} {mm(min(dy, 0) - radius)})
               (end {mm(max(dx, 0) + radius)} {mm(max(dy, 0) + radius)})
               (stroke (width 0.05) (type solid)) (fill no) (layer "{face}.CrtYd")
               (uuid "{identity(uid + "/courtyard")}"))
      {" ".join(pads)})
"""


def insert(router, board, side, source, target, links, work):
    raw = source.read_text(encoding="utf-8")
    sch = ns.parse_sexpr(raw)[0]
    labels, symbols, edits = [], [], []
    for link in links:
        label = label_node(sch, link)
        edits.append((label.start, label.end, ns._quote_kicad_str(link["terminals"][1]["net"][1:])))
        x, y = link["symbol_um"]
        symbols.append(dict(lib_id=JUMPER["lib_id"], reference=link["reference"], value=link["value"],
                            description=link["value"],
                            footprint=link["footprint"], x_mm=x / 1000, y_mm=y / 1000))
        for t, offset in zip(link["terminals"], (-3810, 3810)):
            labels.append(dict(text=t["net"][1:], x_mm=x / 1000, y_mm=(y + offset) / 1000))
    temp = work / source.name
    temp.write_text(ns._apply_span_edits(raw, edits), encoding="utf-8")
    edit = dict(target_sheet=source.name, add_lib_symbols=[JUMPER], add_symbols=symbols, add_labels=labels)
    spec = work / "edit.json"
    spec.write_text(json.dumps(dict(schema_version=1, sheets=[edit])), encoding="utf-8")
    run(router, "--sch-in", temp, "--sch-edit", spec, "--sch-out", target.parent)
    changed = ns.parse_sexpr(target.read_text(encoding="utf-8"))[0]
    edits = []
    end = board["root"].end - 1
    for link in links:
        uid = symbol_id(changed, link["reference"])
        pad = next(p for p in board["pads"] if [p["ref"], p["number"]] == link["moved_pin"])
        net = pad["node"].find("net")
        edits.append((net.start, net.end, f'(net "{link["terminals"][1]["net"]}")'))
        edits.append((end, end, make_footprint(side, link, uid, source.name)))
    return ns._apply_span_edits(board["text"], edits)


def read_parts(path):
    with path.open(encoding="utf-8-sig", newline="") as f:
        rows = [dict(row, fitted=True) for row in csv.DictReader(f)]
    if len({r["reference"] for r in rows}) != len(rows):
        raise ValueError("Duplicate reference in the parts list.")
    return rows


def score(opens, links):
    return sum(opens.values()), len(links), sum(link["length_um"] for link in links)


def solve(router, source, plan, output):
    if output.suffix.lower() == ".ses":
        raise ValueError("A session cannot add parts. Specify a new project directory.")
    if source.suffix != ".kicad_pcb" or output.exists():
        raise ValueError("Specify a KiCad board and a new directory.")
    sheet = source.with_suffix(".kicad_sch")
    original = ns.parse_board(source.read_text(encoding="utf-8"), board_path=str(source))
    validate(original, ns.parse_sexpr(sheet.read_text(encoding="utf-8"))[0], plan)
    side = plan["side"]
    boxes = obstacles(original)
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        work = Path(tmp)
        project = work / "project"
        project.mkdir()
        pcb, sch = project / source.name, project / sheet.name
        for ext in (".kicad_pcb", ".kicad_sch", ".kicad_pro", ".kicad_dru"):
            file = source.with_suffix(ext)
            if file.is_file():
                shutil.copyfile(file, project / file.name)
        report = work / "check.json"
        before, _ = drc(pcb, report)
        if any(v["severity"] == "error" for v in before):
            raise ValueError(f"Correct the input board errors. {before}")
        baseline = Counter(map(violation_signature, before))
        attempts = []
        best = None
        # The empty assignment always runs first and costs no site trials.
        for links in _assignments(original, plan):
            trial = {"references": [link["reference"] for link in links]}
            attempts.append(trial)
            occupied = boxes.copy()
            if not all(clear(original, occupied, link) for link in links):
                trial["status"] = "blocked"
                continue
            text = insert(router, original, side, sheet, sch, links, work) if links else original["text"]
            text, routed = route(router, text, side, work, str(source))
            pcb.write_text(text, encoding="utf-8")
            findings, disconnected = drc(pcb, report)
            new = Counter(map(violation_signature, findings)) - baseline
            if new:
                if not links:
                    raise ValueError(f"New DRC violations on the control board. {findings}")
                trial.update(status="drc", violations=sorted(new))
                continue
            parts_file = project / "parts.csv"
            run("kicad-cli", "sch", "export", "bom", "--exclude-dnp", "--fields", "Reference,Value,Footprint",
                "--labels", "reference,value,footprint", "-o", parts_file, sch)
            parts = read_parts(parts_file)
            if any(part_row(link) not in parts for link in links):
                raise ValueError("A jumper is missing from the fitted parts list.")
            opens = open_pins(original, routed, links, parts)
            rank = score(opens, links)
            if disconnected != rank[0]:
                trial.update(status="open_terminal", kicad_opens=disconnected, original_opens=rank[0])
                if not links:
                    raise ValueError(f"KiCad and the original pins disagree. {trial}")
                continue
            omitted = {}
            for link in links:
                ref = link["reference"]
                remaining = [r for r in parts if r["reference"] != ref]
                omitted[ref] = open_pins(original, routed, links, remaining)
            if any(omitted[link["reference"]].get(link["net"], 0) != opens.get(link["net"], 0) + 1
                   for link in links):
                trial["status"] = "unused_jumper"
                continue
            trial.update(status="checked", score=rank)
            if best is None or rank < best:
                best = rank
                result = dict(side=side, open_connections=rank[0], open_nets=opens, jumpers=links,
                              total_length_um=rank[2], omitted=omitted, kicad_opens=disconnected)
                winner = {f: f.read_bytes() for f in (pcb, sch, parts_file)}
            # Single jumpers come first, shortest first within each split.
            if rank[0] == 0 and (not links or rank[2] == min(p["length_um"] for p in plan["parts"])):
                break
        result["attempts"] = attempts
        # Publish only the winning files. KiCad also writes local editor state in project.
        final = work / "final"
        final.mkdir()
        for path, data in winner.items():
            (final / path.name).write_bytes(data)
        for ext in (".kicad_pro", ".kicad_dru"):
            file = source.with_suffix(ext)
            if file.is_file():
                shutil.copyfile(file, final / file.name)
        # Plot the winning bytes in the scratch project. KiCad writes a local
        # editor file beside the board, which must stay out of the result.
        pcb.write_bytes(winner[pcb])
        selected = ns.parse_board(winner[pcb].decode("utf-8"))
        check_side(selected, side)
        result["empty_copper_plots"] = check_plots(pcb, selected["copper_canonical"], side, work)
        (final / "report.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
        final.rename(output)
        return result


def _assignments(board, plan):
    yield []
    yield from islice(trials(board, plan), plan["limit"])


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("board", type=Path)
    parser.add_argument("plan", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--router", required=True)
    args = parser.parse_args(argv)
    try:
        plan = json.loads(args.plan.read_text(encoding="utf-8"))
        result = solve(args.router, args.board, plan, args.output)
    except (ValueError, RuntimeError, OSError, TypeError, KeyError) as error:
        parser.error(str(error))
    print(json.dumps(result))
    return 2 if result["open_connections"] else 0


if __name__ == "__main__":
    raise SystemExit(main())
