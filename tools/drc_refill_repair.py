#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Try a local repair on a private copy of a routed KiCad board (item 548)."""
import argparse
from collections import Counter, defaultdict
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import uuid

import kicad_noswig as native
import kicad_roundtrip as rt


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def records(path):
    """Check IDs before KiCad can assign a new ID to a duplicate."""
    text = path.read_text(encoding="utf-8")
    root, = native.parse_sexpr(text)
    require(root.head == "kicad_pcb", "Invalid board")
    seen = set()
    todo = [root]
    while todo:
        node = todo.pop()
        if node.head == "uuid":
            key = str(uuid.UUID(node.atom(1)))
            require(key not in seen, "Ambiguous object ID " + key)
            seen.add(key)
        todo.extend(child for child in node.items if child.is_list)
    tracks = {}
    for item in root.items:
        if item.head in ("segment", "arc", "via"):
            ids = item.find_all("uuid")
            require(len(ids) == 1, "A copper object has no unique ID")
            tracks[ids[0].atom(1)] = item
    return text, tracks


def identity(path):
    text, tracks = records(path)
    return {key: text[t.start:t.end] for key, t in tracks.items()}


def layout(path):
    """Keep the same pads, rule areas, zone boundaries and fixed drawings."""
    tree, = native.parse_sexpr(path.read_text(encoding="utf-8"))

    def shape(node):
        if not node.is_list:
            return node.value
        return tuple(shape(child) for child in node.items if child.head not in
                     ("filled_polygon", "fill_segments", "island"))

    return Counter(shape(node) for node in tree.items
                   if node.head in ("footprint", "zone", "layers", "setup") or node.head.startswith("gr_"))


def geometry(path):
    def point(item, field):
        p = item.find(field)
        return tuple(round(p.num(i) * 1e6) for i in (1, 2))

    return {key: (point(item, "at"),) if item.head == "via" else
            (point(item, "start"), point(item, "end"))
            for key, item in records(path)[1].items()}


def preserve(before, after):
    for key, record in before.items():
        require(after.get(key) == record, "Protected copper changed for " + key)


def preserve_groups(before, after):
    membership = {pad: i for i, group in enumerate(after) for pad in group}
    for group in before:
        require(all(p in membership for p in group) and len({membership[p] for p in group}) == 1,
                f"Lost a pad connection in {group}")


def complete(data):
    require(data["kicad_version"] == "10.0.9" and data["coordinate_units"] == "mm",
            "Incorrect KiCad version or units")
    errors, opens = data["violations"], data["unconnected_items"]
    require(isinstance(errors, list) and isinstance(opens, list) and
            native.open_count(opens) is not None and not data.get("truncated") and
            not data.get("schematic_parity"), "Incomplete KiCad check")
    counts = Counter()
    for finding in errors:
        require(finding["severity"] in ("error", "warning", "exclusion", "ignore")
                and isinstance(finding["items"], list) and finding["description"], "Invalid finding")
        counts[finding["type"]] += 1
    for finding in opens:
        require(finding["severity"] in ("error", "warning", "exclusion", "ignore")
                and isinstance(finding["items"], list) and finding["description"], "Invalid finding")
    require(len(opens) < rt.drc_limit("unconnected_items")
            and all(n < rt.drc_limit(kind) for kind, n in counts.items()),
            "KiCad can have cut a list of findings short")
    return errors


def refill(path):
    report = path.with_suffix(".json")
    report.unlink(missing_ok=True)
    rt.run_hidden(["kicad-cli", "pcb", "drc", "--format", "json", "--units", "mm",
                   "--severity-all", "--all-track-errors", "--refill-zones", "--save-board",
                   "--output", str(report), str(path)], check=True, capture_output=True, text=True)
    return complete(json.loads(report.read_text(encoding="utf-8")))


def difference(current, baseline):
    """Count repeated errors separately. The order of items in a finding can change."""
    def signature(finding):
        return json.dumps(dict(finding, items=sorted(finding["items"], key=lambda x: x["uuid"])),
                          sort_keys=True)
    old = Counter(map(signature, baseline))
    result = []
    for finding in current:
        key = signature(finding)
        if old[key]:
            old[key] -= 1
        else:
            result.append(finding)
    return result


def quoted(name):
    require(not any(ord(c) < 32 for c in name), "Invalid control character")
    return json.dumps(name, ensure_ascii=False)


def hits(findings, tracks, blockers=False):
    rows = []
    for finding in findings:
        items = []
        for item in finding["items"]:
            desc, key = item["description"], item["uuid"]
            if key not in tracks:
                require(blockers or not desc.startswith(("Track ", "Via ")), "Unknown object ID " + key)
                continue
            match = re.fullmatch(r"(Track|Via) \[(.*)\] on (.*?)(?:, length .*)?", desc)
            require(match is not None, "Cannot identify " + desc)
            kind, name, layer = match.groups()
            require((kind == "Via") == (tracks[key].head == "via"), "Incorrect copper type")
            if kind == "Via":
                span = tracks[key].find("layers")
                require(layer == f"{span.atom(1)} - {span.atom(2)}", "Incorrect via span")
            pos = item["pos"]
            items.append(f"{key} {quoted(rt.plain_net_name(name))} {quoted(layer.split(' - ')[0])} "
                         f"{round(pos['x'] * 1e6)} {round(pos['y'] * 1e6)}")
        if items or not blockers:
            rows.append(str(len(items)) + "\n" + "\n".join(items))
    return str(len(rows)) + "\n" + "\n".join(rows) + "\n"


def pair(name, nets=()):
    # Also accept explicit pair names for projects that use a different suffix.
    if re.search(r"(?:[+-]|[._/-][pn])\d*$", name, re.I):
        return True
    return any(name.endswith(end) and name[:-1] + other in nets
               for end, other in (("P", "N"), ("N", "P"), ("p", "n"), ("n", "p")))


def describe(api, board, fixed, pairs):
    """Use KiCad coordinates and layer names. Do not infer a contact from a net name."""
    rows = {}
    pads = list(board.GetPads())
    tracks = list(board.GetTracks())
    nets = {p.GetNetname() for p in pads} | {t.GetNetname() for t in tracks}
    for obj in tracks:
        key, name = obj.m_Uuid.AsString(), obj.GetNetname()
        via = obj.Type() == api.PCB_VIA_T
        generated = key not in fixed
        require(not generated or obj.Type() in (api.PCB_TRACE_T, api.PCB_VIA_T),
                "Cannot check a generated arc")
        layers = (obj.TopLayer(), obj.BottomLayer()) if via else (obj.GetLayer(), obj.GetLayer())
        a, b = obj.GetStart(), obj.GetEnd()
        movable = generated and not (obj.IsLocked() or name in pairs or pair(name, nets))
        anchors = contacts = 0
        if movable:
            for bit, pos, layer in zip((1, 2), (a, b), layers):
                if any(p.GetNetname() == name and p.IsOnLayer(layer) and p.HitTest(pos) for p in pads):
                    contacts |= bit
                if any(z.GetNetname() == name and z.IsOnLayer(layer) and not z.GetIsRuleArea()
                       and z.HitTestFilledArea(layer, pos) for z in board.Zones()):
                    anchors |= bit
                if any(t.GetNetname() == name and t.IsOnLayer(layer) and t.HitTest(pos)
                       and pos not in (t.GetStart(), t.GetEnd()) for t in tracks):
                    anchors |= bit
        rows[key] = (f"{key} {quoted(name)} {quoted(board.GetLayerName(layers[0]))} "
                     f"{quoted(board.GetLayerName(layers[1]))} {a.x} {a.y} {b.x} {b.y} "
                     f"{obj.GetWidth()} {obj.GetDrillValue() if via else 0} "
                     f"{int(movable)} {int(generated)} {anchors} {contacts}")
    return rows


def write_trial(source, target, changes):
    """Keep all fields of the source objects except the coordinates and new IDs."""
    text, tracks = records(source)
    for key, track in sorted(tracks.items(), key=lambda item: -item[1].start):
        pieces = []
        for index, (x, y, u, v) in enumerate(changes.get(key, [])):
            fields = {"at": (x, y)} if track.head == "via" else {"start": (x, y), "end": (u, v)}
            replacements = {}
            for field, (px, py) in fields.items():
                point = track.find(field)
                if (round(point.num(1) * 1e6), round(point.num(2) * 1e6)) != (px, py):
                    replacements[point] = f"({field} {px / 1e6:.6f} {py / 1e6:.6f})"
            if index:
                uid = uuid.uuid5(uuid.UUID(key), str((index, x, y, u, v)))
                replacements[track.find("uuid")] = f'(uuid "{uid}")'
            part = text[track.start:track.end]
            for node, value in sorted(replacements.items(), key=lambda item: -item[0].start):
                part = part[:node.start-track.start] + value + part[node.end-track.start:]
            pieces.append(part)
        text = text[:track.start] + "\n".join(pieces) + text[track.end:]
    target.write_text(text, encoding="utf-8")


def exchange(process, request, evaluate, report):
    process.stdin.write(request)
    process.stdin.flush()
    accepted = False
    for line in process.stdout:
        if line.startswith("trial "):
            changes = defaultdict(list)
            for row in process.stdout:
                if row == "end\n":
                    break
                key, *coords = row.split()
                changes[key].append(tuple(map(int, coords)))
            else:
                raise ValueError("Incomplete repair trial")
            reason, blockers = evaluate(changes)
            accepted = not reason
            process.stdin.write(quoted(reason) + "\n" + blockers)
            process.stdin.flush()
        elif line.startswith("reject "):
            report["rejections"].append(line[7:].strip())
        else:
            tag, ok, expansions = line.split()
            require(tag == "result" and ok == str(int(accepted)), "Invalid repair result")
            report["expansions"] = int(expansions)
            require(process.wait() == 0, "The repair program failed")
            return accepted
    raise ValueError("The repair program stopped before the check")


def snapshot(path):
    result = rt.zone_fill_snapshot(str(path))
    # Two pads can have the same number, position and net. Check each UUID.
    board = rt._pcbnew().LoadBoard(str(path))
    board.BuildConnectivity()
    graph = board.GetConnectivity()
    pads = {int(p.this): p.m_Uuid.AsString() for p in board.GetPads()}
    seen = set()
    groups = []
    for pad in board.GetPads():
        key = pad.m_Uuid.AsString()
        if key in seen:
            continue
        peers = {pads[int(item.this)] for item in graph.GetConnectedItems(pad)
                 if int(item.this) in pads and item.GetNetCode() == pad.GetNetCode()}
        peers.add(key)
        groups.append(sorted(peers))
        seen.update(peers)
    result["uuid groups"] = sorted(groups)
    return result


def confirm(path, baseline, protected, groups, tracks):
    candidate = identity(path)
    positions = geometry(path)
    expected = layout(path)
    new = difference(refill(path), baseline)
    require(layout(path) == expected, "The first refill changed a protected object")
    require(positions == geometry(path), "The first refill changed the trial geometry")
    preserve(protected, identity(path))
    preserve({k: v for k, v in tracks.items() if candidate.get(k) == v}, identity(path))
    if new:
        # A trial can give a stub the old ID. Only unchanged objects that
        # touch a rejected replacement in the same finding can block it.
        changed = {key for key, value in candidate.items() if value != tracks.get(key)}
        adjacent = [f for f in new if any(item["uuid"] in changed for item in f["items"])]
        unchanged = {k: v for k, v in records(path)[1].items() if k not in changed and k not in protected}
        return json.dumps(new, sort_keys=True), hits(adjacent, unchanged, blockers=True)
    first = snapshot(path)
    for previous in groups:
        preserve_groups(previous, first["uuid groups"])
    before = identity(path)
    remaining = difference(refill(path), baseline)
    require(not remaining, f"The second refill found {remaining}")
    require(before == identity(path), "The second refill changed a track or via")
    require(layout(path) == expected, "The second refill changed a protected object")
    final = snapshot(path)
    require(first["uuid groups"] == final["uuid groups"], "The second refill changed a pad group")
    change = rt.first_fill_difference(first, final)
    require(not change, f"The second refill changed copper or a pad group {change}")
    return "", "0\n"


def execute(original, target, helper, pairs, limits, work, report):
    api = rt._pcbnew()
    version = rt.run_hidden(["kicad-cli", "version"], check=True, capture_output=True, text=True)
    require(version.stdout.strip() == api.GetBuildVersion().split("-")[0] == "10.0.9",
            "Use KiCad 10.0.9 for both tools")
    base, source, trial = (work / f"{name}.kicad_pcb" for name in ("base", "source", "trial"))
    for path, src in ((base, original), (source, target), (trial, target)):
        shutil.copyfile(src, path)
        rt.copy_project_rules(str(original), str(path))
        records(path)
    baseline = refill(base)
    findings = difference(refill(source), baseline)
    report["findings"] = findings
    require(findings, "No new finding")
    fixed = identity(base)
    current = identity(source)
    preserve(fixed, current)
    require(layout(base) == layout(source), "A protected object differs from the input")
    groups = [snapshot(p)["uuid groups"] for p in (base, source)]
    preserve_groups(*groups)
    board = api.LoadBoard(str(source))
    rows = describe(api, board, fixed, pairs)
    _, tracks = records(source)
    require(rows.keys() == tracks.keys(), "KiCad changed the object IDs")
    protected = {k: current[k] for k, row in rows.items() if row.rsplit(" ", 4)[1] == "0"}
    static = api.LoadBoard(str(base))
    rt.strip_for_routing(api, static, keep_pours=True, keep_tracks=True)
    rt.export_dsn(api, static, str(work / "input.dsn"))
    request = (" ".join(map(str, limits)) + f" {len(rows)}\n" + "\n".join(rows[k] for k in sorted(rows))
               + "\n" + hits(findings, tracks))

    def evaluate(changes):
        write_trial(source, trial, changes)
        return confirm(trial, baseline, protected, groups, current)

    with (tempfile.TemporaryFile(dir=work) as errors,
          rt.popen_hidden([str(helper.resolve())], cwd=work, text=True, encoding="utf-8",
                          stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=errors) as process):
        try:
            return trial if exchange(process, request, evaluate, report) else None
        finally:
            if process.poll() is None:
                process.kill()
            process.wait()
            errors.seek(0)
            detail = errors.read().decode("utf-8", errors="replace").strip()
            if detail:
                report["rejections"].append(detail)


def repair(original, target, helper, pairs=(), limits=(8, 2000000, 4, 128)):
    """Replace the routed target only after all checks. The input supplies the rules."""
    require(not target.is_symlink() and not original.samefile(target), "Use separate board files")
    for ext in (".kicad_pro", ".kicad_dru"):
        rules = target.with_suffix(ext)
        if rules.exists():
            require(rules.read_bytes() == original.with_suffix(ext).read_bytes(),
                    "The project rules differ for " + ext)
    saved = target.read_bytes()
    report = dict(accepted=False, findings=[], rejections=[])
    try:
        with tempfile.TemporaryDirectory(dir=target.parent) as folder:
            trial = execute(original, target, helper, pairs, limits, Path(folder), report)
            if trial is not None:
                require(target.read_bytes() == saved, "The target changed during the repair")
                os.replace(trial, target)
                report["accepted"] = True
    except (OSError, ValueError, TypeError, KeyError, RuntimeError, ImportError, SystemExit,
            subprocess.SubprocessError) as err:
        report["rejections"].append(str(err))
        if isinstance(err, subprocess.CalledProcessError) and err.stderr:
            report["rejections"].append(err.stderr.strip())
    finally:
        if not report["accepted"]:
            report["rollback"] = target.read_bytes() == saved
            require(report["rollback"], "The target bytes changed")
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path, help="Board before routing, with project rules")
    parser.add_argument("target", type=Path, help="Routed copy to replace on success")
    parser.add_argument("--helper", type=Path, required=True, help="Path to kr_drc_refill_repair")
    parser.add_argument("--pair-net", action="append", default=[], help="Protect this additional pair net")
    parser.add_argument("--rounds", type=int, default=8)
    parser.add_argument("--radius-nm", type=int, default=2000000)
    parser.add_argument("--nets", type=int, default=4)
    parser.add_argument("--expansions", type=int, default=128)
    args = parser.parse_args()
    report = repair(args.input, args.target, args.helper, args.pair_net,
                    (args.rounds, args.radius_nm, args.nets, args.expansions))
    print(json.dumps(report, indent=2))
    return 0 if report["accepted"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
