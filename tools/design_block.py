#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Preview, check and publish one linked sheet and its layout in a new local project."""
import argparse
from base64 import b64decode, b64encode
import errno
import json
import os
from pathlib import Path
import re
import sys
import tempfile
import time
from uuid import UUID, uuid5

import library_snapshot as library
from block_manifest import COPPER, capture, instantiate, key, net_ids, root
from interface_diff import _netlist
from kicad_noswig import _quote_kicad_str as quote, parse_sexpr, read_net, summarize_schematic_parity
from kicad_roundtrip import run_hidden
from library_identity import LAYERS, require, unique
from library_snapshot import digest, encode, nodes
from part_archive_import import edit
from project_save_check import Project, field, one, prop
from semantic_design_merge import _command, _findings, _parse


LINKS = "kr_links.json"


def hashes(files):
    return {name: digest(raw) for name, raw in sorted(files.items())}


def read_json(raw):
    return json.loads(raw, object_pairs_hook=unique)


def read_block(doc, store):
    revision = doc["snapshot"]
    require(re.fullmatch("[0-9a-f]{64}", revision), "Invalid snapshot ID")
    snapshot = library.load(store / revision)
    expected = capture(snapshot, origin=doc["origin"])
    base = doc["base_revision"]
    require(base is None or re.fullmatch("[0-9a-f]{64}", base), "Stale block revision digest")
    expected["base_revision"] = base
    require(encode(expected) == encode(doc), "Manifest differs from the library snapshot")
    return snapshot


def write_files(folder, files):
    for name, raw in files.items():
        target = library.local_file(folder, name)
        target.parent.mkdir(parents=True, exist_ok=True)
        with target.open("xb") as stream:
            stream.write(raw)


def inputs(board, snapshot):
    project = Project(board)
    # Resolve the participating libraries even before the first channel exists.
    for layer, kind in (("symbols", "sym"), ("packages", "fp")):
        for entry in snapshot.doc[layer].values():
            asset = entry["assets"]
            actual = project.resolve(kind, entry["lib_id"])
            require(actual["sha256"] == asset["sha256"], "Stale library asset " + entry["lib_id"])
            for name, expected in {**asset["models"], **asset["instance_models"]}.items():
                require(digest(project.read(name)) == expected, "Stale model " + name)
    for name in (LINKS, library.MANIFEST):
        if (project.root / name).exists():
            project.read(name)
    if library.MANIFEST in project.files:
        complete = library.collect(board)
        complete.valid()
        for name in complete.files:
            if name != library.INDEX:
                project.read(name)
    return project


def destination(project, board, target, block, previous):
    path = target["path"]
    sheet = board.with_suffix(".kicad_sch").name
    parts = path.split("/")
    require(len(parts) >= 3 and parts[:2] == ["", key(project.parsed[sheet])], "Wrong root path")
    prefix = "/"
    for depth, uid in enumerate(parts[2:], 3):
        parent = sheet
        siblings = project.parsed[parent].find_all("sheet")
        symbol = one([s for s in siblings if key(s) == uid], "sheet path")
        name = prop(symbol, "sheetname", "sheet name")
        require(re.fullmatch("[A-Za-z0-9_-]+", name) and
                sum(prop(s, "sheetname", "sheet name") == name for s in siblings) == 1,
                "Ambiguous net prefix")
        prefix += name + "/"
        sheet = project.links[parent, "child", uid]["file_name"]
        shared = sum(v.get("file_name") == sheet for v in project.links.values()) > 1
        require(not shared or depth == len(parts), "Shared parent would change more than one channel")
    ports = target["ports"]
    pins = unique((key(n), n) for n in symbol.find_all("pin"))
    require(ports.keys() == block["ports"].keys() and {p["pin"] for p in ports.values()} == pins.keys()
            and len(ports) == len(pins), "Partial or repeated boundary port")
    nets = {local: prefix + local[1:] for local in block["rules"]}
    master = root(block["sheet"], "kicad_sch")
    labels = {label.atom(1): label for label in master.find_all("hierarchical_label")}
    for local, port in ports.items():
        pin = pins[port["pin"]]
        require(pin.atom(1) == port["name"] and pin.atom(2) == field(labels[local], "shape") and
                re.fullmatch(r"[A-Za-z0-9_-]+", port["name"]) and
                re.fullmatch(r"/[A-Za-z0-9_/-]+", port["net"]), "Changed boundary port")
        nets["/" + local] = port["net"]
    require(len(nets) == len(set(nets.values())) and
            len({port["name"] for port in ports.values()}) == len(ports), "Merged local nets")
    boundary = _parse(project.files[parent].decode("utf-8-sig")[symbol.start:symbol.end]).text()
    if previous:
        require(not shared and previous["sheet"] == sheet and previous["boundary"] == boundary
                and previous["target"] == target and previous["nets"] == nets
                and previous["ports"] == block["ports"], "Changed port, net or instance binding")
    else:
        allowed = {"version", "generator", "generator_version", "uuid", "paper", "lib_symbols", "sheet_instances"}
        require(all(n.head in allowed for n in project.parsed[sheet].items[1:]), "Target sheet is not empty")
    return parent, symbol, sheet, shared, boundary, nets


def classify(old, local):
    if not old or not local:
        return "placement" if (old or local or "").startswith("(footprint ") else "copper"
    a, b = _parse(old), _parse(local)
    if a.head == "footprint" and a.named("at") != b.named("at"):
        return "placement"

    def net_fields(item):
        return item.named("net") + [v for p in item.named("pad") for v in p.named("net")]
    if net_fields(a) != net_fields(b):
        return "net"
    return "variant" if a.head == "footprint" else "copper"


def compare(report, kind, identity, base, local, upstream):
    if base == local == upstream:
        return
    # Keep a local-only edit. The next revision still uses the upstream value
    # as its base so the override cannot silently become the master.
    status = ("equal" if local == upstream else "update" if local == base else
              "override" if upstream == base else "conflict")
    report["changes"].append(dict(kind=kind, id=identity, status=status,
                                  base=base, local=local, upstream=upstream))
    if status == "conflict":
        report["conflicts"].append(kind + " " + identity)
    return status


def rules(project, nets, block, previous, namespace, report):
    checks = project.get("board", {}).get("design_settings", {})
    critical = {"copper_edge_clearance", "clearance", "items_not_allowed", "unconnected_items",
                "net_conflict", "shorting_items", "courtyards_overlap", "invalid_outline"}
    require(not checks.get("drc_exclusions") and all(checks.get("rule_severities", {}).get(k) != "ignore"
            for k in critical), "Cannot verify disabled checks or DRC exclusions")
    settings = project.setdefault("net_settings", {})
    require(settings.get("meta", {}).get("version", 5) >= 3, "Upgrade legacy net classes first")
    classes = settings.setdefault("classes", [])
    assignments = settings.get("netclass_assignments") or {}
    settings["netclass_assignments"] = assignments
    by_name = unique((c["name"], c) for c in classes)
    for local, net in sorted(nets.items()):
        name = "KR_" + str(uuid5(namespace, local))
        value = {**block["rules"][local], "name": name}
        base = None
        if previous:
            base = {**previous["block"]["rules"][local], "name": name}
        current = by_name.get(name)
        require(assignments.get(net) == ([name] if base else None), "Changed net class binding " + net)
        require(bool(base) == bool(current), "Missing or repeated net class " + name)
        status = compare(report, "rule", net, base, current, value)
        if status == "update":
            if current:
                classes[classes.index(current)] = value
            else:
                classes.append(value)
            assignments[net] = [name]


def custom_rules(files, board, nets, block, previous, namespace, report):
    def mapped(source):
        result = {}
        for local, rule in source.items():
            name = "KR_" + str(uuid5(namespace, "rule/" + local))
            condition = quote("A.NetName == '" + nets[rule["net"]] + "'")
            result[name] = (f'(rule "{name}" (condition {condition}) '
                            f'(constraint {rule["kind"]} (min {rule["minimum"]})))')
        return result

    base = mapped(previous.get("block", {}).get("constraints", {}))
    incoming = mapped(block["constraints"])
    if not (base or incoming):
        return
    filename = board.with_suffix(".kicad_dru").name
    text = files.get(filename, b"(version 1)\n").decode("utf-8-sig")
    version, *rules = parse_sexpr(text)
    require(version.head == "version" and version.atom(1) == "1", "Expected rules version 1")
    index = unique((n.atom(1), n) for n in rules if n.head == "rule")
    edits = []
    for name in sorted(base.keys() | incoming.keys()):
        node = index.get(name)
        actual = _parse(text[node.start:node.end]).text() if node else None
        require(name in base or not actual, "Rule identity collision")
        new = incoming.get(name)
        if compare(report, "rule", name, base.get(name), actual, new) == "update":
            if node:
                edits.append((node.start, node.end, new or ""))
            else:
                edits.append((version.end, version.end, "\n" + new))
    files[filename] = edit(text, edits).encode()


def update_board(text, pcb, records, previous, additions, report):
    old = previous.get("layout", {})
    index = unique((key(n), n) for n in pcb.items if n.head in COPPER | {"footprint"} and n.find("uuid"))
    edits = []
    for uid in sorted(old.keys() | records.keys()):
        item = index.get(uid)
        base, new = old.get(uid), records.get(uid)
        actual = _parse(text[item.start:item.end]).text() if item else None
        require(base or item is None, "Board UUID collision")
        if item and new != actual and any(n.head == "locked" and n.atom(1) != "no"
                                          or any(t.value == "locked" and not t.quoted for t in n.items[1:])
                                          for n in nodes(item)):
            report["conflicts"].append("Locked object " + uid)
        kind = classify(base, actual if actual != base else new)
        status = compare(report, kind, uid, base, actual, new)
        if status == "update":
            if item:
                edits.append((item.start, item.end, new or ""))
            else:
                additions.append(new)
    if additions:
        edits.append((pcb.end - 1, pcb.end - 1, "\n" + "\n".join(additions) + "\n"))
    return edit(text, edits)


def validate_base(previous, store, block, snapshot, target, project, nets, ids):
    """Rebuild the accepted record set before allowing it to select copper for deletion."""
    old = read_block(previous["block"], store)
    require(previous["revision"] == digest(encode(previous["block"])), "Stale base digest")
    require(all(old.doc[layer] == snapshot.doc[layer] for layer in LAYERS), "Stale library identity")
    master, records, bindings = instantiate(previous["block"], target, project, nets, ids)
    require(previous["master"] == master and previous["layout"] == records
            and previous["bindings"] == bindings, "Stale instance identity")
    require(previous["parts"] == block["parts"] and previous["block"]["symbols"] == block["symbols"],
            "Changed part identity or variant")


def check_bindings(text, block, target, nets, records):
    """Check the actual pad and copper net names even if a local override kept the topology."""
    board = root(text, "kicad_pcb")
    ids = net_ids(board)
    private = {net for label, net in nets.items() if label[1:] not in block["ports"]}
    expected = {(target["references"][ref], pin): nets[local]
                for ref, row in block["pins"].items() for pin, local in row.items()}
    for item in board.items:
        if item.head not in COPPER | {"footprint"}:
            continue
        uid = field(item, "uuid", "")
        if uid not in records:
            if item.head == "footprint":
                require(all(read_net(pad.find("net"), ids) not in private for pad in item.find_all("pad")),
                        "Local net reaches an undeclared port")
            continue
        if item.head == "footprint":
            ref = prop(item, "reference")
            for pad in item.find_all("pad"):
                if pad.atom(1):
                    require(expected.pop((ref, pad.atom(1)), None) == read_net(pad.find("net"), ids),
                            "Changed pad net " + ref)
        else:
            source = root(records[uid], item.head)
            require(read_net(item.find("net"), ids) == read_net(source.find("net"), ids),
                    "Changed copper net " + uid)
    require(not expected, "Missing block pad")


def candidate(board, project, block, snapshot, target, report, store):
    files = project.files.copy()
    path = target["path"]
    links = read_json(files.get(LINKS, b"{}"))
    previous = links.get(path, {})
    if previous:
        require(previous["id"] == block["id"] and previous["revision"] in
                (block["base_revision"], digest(encode(block))), "Stale block revision")
    parent, symbol, sheet, shared, boundary, nets = destination(project, board, target, block, previous)
    for other, link in links.items():
        if other != path:
            require(set(nets.values()).isdisjoint(link["nets"].values()), "Cross-channel net")
            require(set(target["references"].values()).isdisjoint(link["target"]["references"].values()),
                    "Cross-channel reference")
    pcb = project.parsed[board.name]
    by_id = net_ids(pcb)
    ids = {v: k for k, v in by_id.items()}
    additions = []
    if not previous:
        refs = set(target["references"].values())
        require(all(prop(fp, "reference", default="") not in refs for fp in pcb.find_all("footprint")),
                "Reference already in use")
        existing = {read_net(n, by_id) for n in nodes(pcb) if n.head == "net"}
        private = {net for local, net in nets.items() if local[1:] not in block["ports"]}
        require(private.isdisjoint(existing), "Local net already exists")
    if int(field(pcb, "version")) < 20260000:
        for name in sorted(nets.values()):
            if name not in ids:
                ids[name] = max(ids.values(), default=0) + 1
                additions.append(f"(net {ids[name]} {quote(name)})")
    else:
        ids = {}
    if previous:
        validate_base(previous, store, block, snapshot, target, board.stem, nets, ids)
    master, records, bindings = instantiate(block, target, board.stem, nets, ids)
    namespace = uuid5(UUID(block["id"]), path)
    if shared:
        # Give this instance its own file before editing a shared empty leaf.
        filename = str(namespace) + ".kicad_sch"
        sheet = project.local(filename, Path(parent).parent)
        require(not (project.root / sheet).exists(), "Sheet file collision")
        token = one([n for n in symbol.find_all("property") if n.atom(1).lower() in
                     ("sheetfile", "sheet file")], "sheet file").items[2]
        files[parent] = edit(files[parent].decode("utf-8-sig"), [(token.start, token.end, quote(filename))]).encode()
        updated = root(files[parent].decode(), "kicad_sch")
        child = one([n for n in updated.find_all("sheet") if key(n) == key(symbol)], "new sheet")
        boundary = _parse(files[parent].decode()[child.start:child.end]).text()
    actual = _parse(files[sheet].decode("utf-8-sig")).text() if previous else None
    status = compare(report, "schematic", path, previous.get("master"), actual, master)
    if status == "update":
        files[sheet] = (master + "\n").encode()
    name = board.with_suffix(".kicad_pro").name
    pro = read_json(files[name])
    rules(pro, nets, block, previous, namespace, report)
    files[name] = encode(pro)
    custom_rules(files, board, nets, block, previous, namespace, report)
    text = files[board.name].decode("utf-8-sig")
    updated_board = update_board(text, pcb, records, previous, additions, report)
    if not report["conflicts"]:
        check_bindings(updated_board, block, target, nets, records)
    files[board.name] = updated_board.encode()
    if library.MANIFEST in files:
        doc = read_json(files[library.MANIFEST])
        for layer in LAYERS:
            for uid, entry in snapshot.doc[layer].items():
                require({k: v for k, v in doc[layer][uid].items() if k != "assets"} ==
                        {k: v for k, v in entry.items() if k != "assets"}, "Stale library identity")
        for instance, part in bindings.items():
            require(doc["instances"].setdefault(instance, part) == part, "Wrong part binding")
        files[library.MANIFEST] = encode(doc)
    links[path] = dict(block=block, id=block["id"], revision=digest(encode(block)), snapshot=snapshot.revision,
                       target=target, boundary=boundary, sheet=sheet, master=master, layout=records,
                       ports=block["ports"], nets=nets, parts=block["parts"], bindings=bindings)
    files[LINKS] = encode(links)
    return files


def refill_state(text, owned, nets):
    """KiCad can change the net of even a locked dangling track without adding a finding."""
    pcb = root(text, "kicad_pcb")
    ids = net_ids(pcb)
    outside, fills = {}, []
    for item in pcb.items:
        if item.head not in COPPER:
            continue
        name = read_net(item.find("net"), ids)
        uid = field(item, "uuid", "")
        if uid in owned:
            require(name in nets, "DRC refill reassigned block copper")
            continue
        if item.head == "zone":
            if not uid and name in nets and item.find("attr") and item.find("attr").find("teardrop"):
                continue
            for poly in item.find_all("filled_polygon"):
                fills.append((uid, name or "", _parse(text[poly.start:poly.end]).text()))
        else:
            require(uid and uid not in outside, "Missing or repeated copper identity")
            outside[uid] = name
    return outside, sorted(fills)


def verify(files, board, owned, nets, target=None):
    with tempfile.TemporaryDirectory(prefix="kr-block-") as tmp:
        folder = Path(tmp)
        write_files(folder, files)
        pcb = folder / board.name
        if target:
            if library.MANIFEST in files:
                library.collect(pcb).valid()
            # The native check considers the exact sheet path, not the displayed reference.
            path = target["path"]
            command = [os.environ.get("KR_BLOCK_CHECK", "kr_block_check"), str(pcb),
                       str(pcb.with_suffix(".kicad_sch")), path[path.index("/", 1):]]
            check = run_hidden(command, capture_output=True, text=True)
            require(check.returncode == 0, check.stderr.strip().replace(str(folder), "."))
            link = read_json(files[LINKS])[path]
            pins = _netlist(pcb, None)
            for ref, pin_map in link["block"]["pins"].items():
                for pin, local in pin_map.items():
                    actual = pins[target["references"][ref], pin]["schematic_net"]
                    require(actual == link["nets"][local], f"Wrong boundary or local net {ref}.{pin}")
        out = folder / "block-drc.json"
        _command("pcb", "drc", "--refill-zones", "--save-board", "--all-track-errors", "--schematic-parity",
                 "--format", "json", "--severity-all", "--output", out, pcb)
        report = read_json(out.read_bytes())
        require(report.get("kicad_version") == "10.0.9" and not report.get("truncated")
                and not report.get("incomplete"), "Incomplete KiCad 10.0.9 report")
        if target:
            require(not _findings(report["unconnected_items"]), "Open connections")
            require(not _findings(report["schematic_parity"])
                    and not summarize_schematic_parity(report)["parity_violations"], "Schematic parity failed")
        state = refill_state(pcb.read_text(encoding="utf-8-sig"), owned, nets)
        return _findings(report["violations"]), state


def preview(board, block, store, target):
    report = dict(path=target["path"], revision=digest(encode(block)), changes=[], conflicts=[])
    try:
        snapshot = read_block(block, store)
        project = inputs(board, snapshot)
        proposed = candidate(board, project, block, snapshot, target, report, store)
        if not report["conflicts"]:
            require(_command("version") == "10.0.9", "Use KiCad 10.0.9")
            path = target["path"]
            old = read_json(project.files.get(LINKS, b"{}")).get(path, {})
            link = read_json(proposed[LINKS])[path]
            owned = link["layout"].keys() | old.get("layout", {}).keys()
            nets = set(link["nets"].values())
            before, original = verify(project.files, board, owned, nets)
            after, final = verify(proposed, board, owned, nets, target)
            require(original == final, "DRC refill changed foreign copper")
            extra = after - before
            require(not extra, "New DRC violations " + ", ".join(sorted(extra)))
            report["checks"] = dict(new_violations=0, opens=0, parity=0, copper_connected=True)
            report["approval"] = digest(encode([report, hashes(project.files), hashes(proposed)]))
            return report, project.files, proposed
    except (ValueError, OSError, KeyError, TypeError, IndexError) as error:
        report["conflicts"].append(str(error))
    return report, None, None


def publish(output, before, after):
    # Publish a complete directory. A failed transaction cannot expose a partial project.
    require(not output.exists() and not output.is_symlink(), "Use a new output directory")
    inverse = {name: b64encode(data).decode("ascii") for name, data in before.items()
               if after.get(name) != data}
    receipt = encode(dict(before=hashes(before), after=hashes(after), inverse=inverse))
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        stage = Path(tmp) / "result"
        write_files(stage / "project", after)
        (stage / "undo.json").write_bytes(receipt)
        # Windows can hold the directory open for a short time after a write.
        for attempt in range(5):
            try:
                os.rename(stage, output)
                break
            except PermissionError as exc:
                winerror = getattr(exc, "winerror", None)
                denied = winerror == 5 or (
                    winerror is None and sys.platform == "win32" and exc.errno == errno.EACCES)
                if not denied or attempt == 4:
                    raise
                time.sleep(0.025 * (attempt + 1))
    return digest(receipt)


def apply(board, block, store, target, approval, output):
    report, before, after = preview(board, block, store, target)
    require(approval and report.get("approval") == approval, "Invalid or stale approval")
    require(inputs(board, read_block(block, store)).files == before, "Project changed during verification")
    return publish(output, before, after)


def undo(transaction, token, output):
    raw = library.local_file(transaction, "undo.json").read_bytes()
    require(digest(raw) == token, "Invalid undo token")
    record = read_json(raw)
    current = {name: library.local_file(transaction / "project", name).read_bytes()
               for name in record["after"]}
    require(hashes(current) == record["after"], "Edited project. Cannot undo")
    restored = {name: current[name] for name in record["before"] if name in current}
    restored.update({name: b64decode(data) for name, data in record["inverse"].items()})
    require(hashes(restored) == record["before"], "Invalid inverse")
    return publish(output, current, restored)


def check_targets(entries):
    require(isinstance(entries, list) and entries, "Expected a list of target sheets")
    for target in entries:
        require(isinstance(target, dict) and isinstance(target.get("path"), str)
                and isinstance(target.get("ports"), dict) and isinstance(target.get("references"), dict),
                "Invalid target sheet")
    targets = unique((t["path"], t) for t in entries)
    used_ports, used_refs = set(), set()
    for target in targets.values():
        nets = {port["net"] for port in target["ports"].values()}
        refs = set(target["references"].values())
        require(nets.isdisjoint(used_ports), "Cross-channel net in target list")
        require(refs.isdisjoint(used_refs), "Cross-channel reference in target list")
        used_ports.update(nets)
        used_refs.update(refs)
    return targets


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    create = commands.add_parser("capture")
    create.add_argument("store", type=Path)
    create.add_argument("output", type=Path)
    create.add_argument("--base", type=Path)
    create.add_argument("--master", type=Path)
    create.add_argument("--origin", nargs=2, default=["0", "0"])
    for action in ("preview", "apply"):
        cmd = commands.add_parser(action)
        cmd.add_argument("store", type=Path)
        cmd.add_argument("block", type=Path)
        cmd.add_argument("board", type=Path)
        cmd.add_argument("targets", type=Path)
        if action == "apply":
            cmd.add_argument("path")
            cmd.add_argument("approval")
            cmd.add_argument("output", type=Path)
    revert = commands.add_parser("undo")
    revert.add_argument("transaction", type=Path)
    revert.add_argument("token")
    revert.add_argument("output", type=Path)
    args = parser.parse_args(argv)
    try:
        if args.action == "capture":
            base = read_json(args.base.read_bytes()) if args.base else None
            if base:
                read_block(base, args.store)
            snapshot = (library.collect(args.master) if args.master
                        else library.load(library.current(args.store)))
            block = capture(snapshot, base, args.origin)
            if args.master:
                require(not args.output.exists(), "Use a new manifest path")
                library.publish(args.store, snapshot, base["snapshot"] if base else None)
            with args.output.open("xb") as stream:
                stream.write(encode(block))
            result = dict(revision=digest(encode(block)))
        elif args.action == "undo":
            result = dict(undo=undo(args.transaction, args.token, args.output))
        else:
            block = read_json(args.block.read_bytes())
            targets = check_targets(read_json(args.targets.read_bytes()))
            if args.action == "apply":
                result = dict(undo=apply(args.board, block, args.store, targets[args.path],
                                         args.approval, args.output))
            else:
                result = [preview(args.board, block, args.store, targets[p])[0] for p in sorted(targets)]
        print(encode(result).decode(), end="")
        return 0
    except (ValueError, OSError, KeyError, TypeError, IndexError) as error:
        print(str(error), file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
