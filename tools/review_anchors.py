# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Read human notes and compare their targets in two review records (item 412)."""
from collections import defaultdict
import hashlib
import json
from pathlib import Path
import re

import visual_report as vr


class AnchorError(ValueError):
    """The tool cannot identify the revision or read the notes."""


def _json(value):
    return json.dumps(value, sort_keys=True, separators=(",", ":"), allow_nan=False)


def _hash(value):
    return hashlib.sha256(_json(value).encode()).hexdigest()


def _field(node, key):
    child = vr._child(node, key)
    return child[1] if child and len(child) > 1 else ""


def _uuid(node):
    return _field(node, "uuid") or _field(node, "tstamp") or None


def _reference(node):
    for key, name in (("property", "Reference"), ("fp_text", "reference")):
        for item in vr._children(node, key):
            if item[1] == name:
                return item[2]
    return ""


def _local(node):
    """Remove generated identities from the geometry, also in nested forms."""
    return [_local(x) if isinstance(x, list) else x for x in node
            if not (isinstance(x, list) and x and x[0] in ("uuid", "tstamp", "net"))]


def _object(view, document, kind, uuid, position, geometry, pins, copper, **identity):
    return dict(view=view, document=document, kind=kind, uuid=uuid,
                position=position, geometry=_hash(geometry), connectivity=_hash(pins),
                copper=_hash(copper), **identity)


def _pcb(board, document):
    root = board._root
    names = {n[1]: n[2] for n in vr._children(root, "net") if len(n) >= 3}
    nets = [n[-1] for n in vr._children(root, "net") if len(n) >= 2]
    pins, copper, by_ref = defaultdict(list), defaultdict(list), defaultdict(list)

    def net_of(node):
        net = vr._child(node, "net")
        if _field(node, "net_name") or not net:
            return _field(node, "net_name")
        if len(net) > 2 or isinstance(net[1], vr._Quoted):
            return net[-1]
        return names.get(net[1], net[1])

    for key in ("segment", "via", "arc", "zone"):
        for item in vr._children(root, key):
            net = net_of(item)
            if net:
                copper[net].append(_hash(_local(item)))
    parts = []
    for part in vr._children(root, "footprint") + vr._children(root, "module"):
        ref = _reference(part)
        at = (vr._child(part, "at") or [])[1:]
        pads = []
        for pad in vr._children(part, "pad"):
            number, net = pad[1], net_of(pad)
            shape = _hash([_field(part, "layer"), _local(pad)])
            pads.append((number, net, shape, _uuid(pad)))
            by_ref[ref].append((number, net))
            if net:
                pins[net].append((_json([ref, number]), at, shape))
        parts.append((part, ref, at, pads))

    # Compute the copper and the pin locations once for each net.
    net_hashes = {}
    objects = []
    # Keep duplicate declarations. A duplicate name cannot identify a single net.
    nets.extend((pins.keys() | copper.keys()) - set(nets))
    for net in sorted(filter(None, nets)):
        endpoints = sorted(pins[net])
        traces = sorted(copper[net])
        net_hashes[net] = (_hash(endpoints), _hash(traces))
        objects.append(_object("pcb", document, "net", None, [], endpoints,
                               [p[0] for p in endpoints], traces, net=net,
                               endpoints=[p[0] for p in endpoints]))

    def connected(pairs):
        hashes = [net_hashes[n] for n in sorted({net for _, net in pairs if net})]
        return _hash([pins for pins, _ in hashes]), [traces for _, traces in hashes]

    for part, ref, at, pads in parts:
        local = [x for x in part[1:] if not isinstance(x, list) or x[0] not in
                 ("at", "uuid", "tstamp", "path", "pad", "fp_text", "property")]
        props = [p[1:3] for p in vr._children(part, "property") if p[1] != "Reference"]
        pairs = sorted((number, net) for number, net, _, _ in pads)
        geometry = [_local(local), sorted(props), sorted(p[2] for p in pads)]
        neighbors, copper_hash = connected(pairs)
        objects.append(_object("pcb", document, "component", _uuid(part), at, geometry,
                               pairs, copper_hash, ref=ref, connected_net=neighbors))
        for number, net, shape, uid in pads:
            neighbors, copper_hash = connected([(number, net)])
            objects.append(_object("pcb", document, "pad", uid, at, shape, [number, net],
                                   copper_hash, ref=ref, pad=number, connected_net=neighbors))
    return objects, {ref: (sorted(pairs), connected(pairs)) for ref, pairs in by_ref.items()}


def _symbols(path, document, board_pins):
    roots = vr.parse_sexpr(path.read_text(encoding="utf-8"))
    if len(roots) != 1 or not roots[0] or roots[0][0] != "kicad_sch":
        raise AnchorError(f"Invalid schematic {document}")
    root = roots[0]
    library = {s[1]: _hash(_local(s)) for s in vr._children(vr._child(root, "lib_symbols") or [], "symbol")}
    # Without a netlist, a wire edit can affect any symbol on this sheet.
    wiring = _hash([_local(x) for x in root[1:] if isinstance(x, list) and x[0] in
                    ("wire", "bus", "bus_entry", "junction", "label", "global_label",
                     "hierarchical_label", "no_connect", "sheet")])
    for symbol in vr._children(root, "symbol"):
        lib = _field(symbol, "lib_id")
        geometry = [lib, library.get(lib), _field(symbol, "mirror"),
                    [p[1:3] for p in vr._children(symbol, "property") if p[1] != "Reference"]]
        at = (vr._child(symbol, "at") or [])[1:]
        instances = vr._child(symbol, "instances") or []
        paths = [p for project in vr._children(instances, "project") for p in vr._children(project, "path")]
        for instance in paths or [[]]:
            ref = _field(instance, "reference") or _reference(symbol)
            unit = _field(instance, "unit") or _field(symbol, "unit") or "1"
            pins, (neighbors, copper) = board_pins.get(ref, ([], (_hash([]), [])))
            connections = [wiring, pins, sorted(p[1] for p in vr._children(symbol, "pin"))]
            yield _object("schematic", document, "component", _uuid(symbol), at, geometry,
                          connections, copper, ref=ref, unit=unit, connected_net=neighbors,
                          instance_path=instance[1] if instance else "")


def catalog(folder, run, board, record, audit):
    files, name = run["files"], run["board"]
    document = name + ".routed.kicad_pcb"
    objects, board_pins = _pcb(board, document)
    sheets = {k: v for k, v in files.items() if k.startswith(name + ".schematic/") and k.endswith(".kicad_sch")}
    for sheet in sorted(sheets):
        objects.extend(_symbols(Path(folder) / sheet, sheet, board_pins))
    coverage = [record["not_shown"], audit.get("rule_coverage"), record["options"],
                record["drc"]["severities"], record["drc"]["checks_off"],
                record["versions"], record["audit"]["unverified_pad_shapes"],
                [(s["key"], s["not_checked"]) for s in record["audit"]["sections"]]]
    ruleset = [vr._child(board._root, "setup"), vr._child(board._root, "layers"), run["rule_options"],
               files.get(name + ".routed.kicad_pro"), files.get(name + ".routed.kicad_dru"),
               files.get(name + ".schematic/" + name + ".kicad_pro")]
    revision = dict(board=files[document], schematic=sheets, project=files.get(name + ".kicad_pro"),
                    rules=files.get(name + ".kicad_dru"), ruleset=_hash(ruleset), coverage=_hash(coverage))
    return dict(revision=revision, document=document, objects=sorted(objects, key=_json))


def _unique(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise AnchorError(f"Duplicate JSON key {key}")
        result[key] = value
    return result


def _read(path):
    try:
        data = json.loads(Path(path).read_text(encoding="utf-8"), object_pairs_hook=_unique)
        _json(data)  # Reject non-finite numbers, also in an object fingerprint.
    except ValueError as exc:
        raise AnchorError(f"Cannot read {Path(path).name}: {exc}") from exc
    if not isinstance(data, dict):
        raise AnchorError("The file must contain a JSON object")
    return data


def _text(value):
    return isinstance(value, str) and bool(value.strip())


def _digest(value):
    return isinstance(value, str) and re.fullmatch("[0-9a-f]{64}", value)


def _baseline(path, record, candidate):
    base = _read(path)
    catalog = base.get("review_anchors")
    if (base.get("schema") != record["schema"] or base.get("schema_version") != record["schema_version"]
            or not isinstance(catalog, dict) or not isinstance(catalog.get("objects"), list)
            or not isinstance(catalog.get("revision"), dict) or not isinstance(base.get("files"), dict)):
        raise AnchorError("Use a baseline review record with --review-anchors")
    revision = catalog["revision"]
    files = base["files"]
    if (revision.keys() != candidate["revision"].keys()
            or not isinstance(revision["schematic"], dict)
            or not all(_digest(v) for v in revision["schematic"].values())
            or not all(_digest(revision[k]) for k in ("board", "ruleset", "coverage"))):
        raise AnchorError("Invalid baseline revision")
    for key, field in (("board", "output_board"), ("project", "project"), ("rules", "custom_rules")):
        entry = files.get(field)
        if key != "board" and entry is None and revision[key] is None:
            continue
        if (not isinstance(entry, dict) or not _digest(revision[key]) or entry.get("sha256") != revision[key]
                or (key == "board" and (not _text(entry.get("name")) or entry["name"] != catalog.get("document")))):
            raise AnchorError(f"revision_changed: incorrect baseline {key}")
    for obj in catalog["objects"]:
        if not _valid_object(obj, catalog):
            raise AnchorError("Invalid baseline object")
    return catalog


def _valid_object(obj, catalog):
    if not isinstance(obj, dict):
        return False
    keys = {"view", "kind", "document", "uuid", "position", "geometry", "connectivity", "copper"}
    hashes = {"geometry", "connectivity", "copper"}
    lists = {"position"}
    if obj.get("view") == "schematic":
        if (obj.get("kind") != "component" or not _text(obj.get("document"))
                or obj["document"] not in catalog["revision"]["schematic"]):
            return False
        keys.update(("instance_path", "unit"))
    elif obj.get("view") != "pcb" or obj.get("document") != catalog["document"]:
        return False
    if obj.get("kind") == "net":
        keys.update(("net", "endpoints"))
        lists.add("endpoints")
    elif obj.get("kind") in ("component", "pad"):
        keys.update(("ref", "connected_net"))
        hashes.add("connected_net")
        if obj["kind"] == "pad":
            keys.add("pad")
    else:
        return False
    return (keys == obj.keys() and all(_digest(obj[k]) for k in hashes)
            and all(isinstance(obj[k], list) and all(isinstance(s, str) for s in obj[k]) for k in lists)
            and all(isinstance(obj[k], str) or (k == "uuid" and obj[k] is None) for k in keys - lists))


def _point(anchor, document):
    return (set(anchor) - {"layer"} == {"kind", "view", "document", "x_mm", "y_mm"}
            and anchor["view"] == "pcb" and anchor["document"] == document
            and ("layer" not in anchor or _text(anchor["layer"]))
            and all(type(anchor[k]) in (int, float) for k in ("x_mm", "y_mm")))


def _validate(data, baseline):
    if (set(data) != {"schema", "schema_version", "revision", "notes"}
            or data["schema"] != "hyperroute-review-notes" or type(data["schema_version"]) is not int
            or data["schema_version"] != 1 or not isinstance(data["notes"], list)):
        raise AnchorError("Invalid review notes. Use version 1")
    if data["revision"] != baseline["revision"]:
        raise AnchorError("revision_changed: the notes do not match the specified revision")
    known = {_json(obj) for obj in baseline["objects"]}
    for i, row in enumerate(data["notes"]):
        if (not isinstance(row, dict) or not isinstance(row.get("anchor"), dict)
                or not row.keys() <= {"anchor", "note", "disposition"} or len(row) == 1
                or any(not _text(row[k]) for k in row.keys() - {"anchor"})):
            raise AnchorError(f"Invalid note at index {i}")
        anchor = row["anchor"]
        if anchor.get("kind") == "point":
            if not _point(anchor, baseline["document"]):
                raise AnchorError(f"Invalid board coordinates at index {i}")
        elif _json(anchor) not in known:
            raise AnchorError(f"Unknown anchor or incorrect fingerprint at index {i}")


def _scope(obj):
    return (obj["view"], obj["document"], obj["kind"], obj.get("instance_path"))


def _fallback(obj):
    return tuple(obj.get(k) for k in ("ref", "unit", "pad", "geometry", "connectivity"))


def _match(old, objects):
    """Return one target or an explicit refusal. Never use the first of several matches."""
    pool = [o for o in objects if _scope(o) == _scope(old)]
    if old["kind"] == "net":
        if sum(o["net"] == old["net"] for o in pool) > 1:
            return None, "multiple_matches"
        endpoints = set(old["endpoints"])
        linked = [o for o in pool if endpoints.intersection(o["endpoints"])]
        if len(linked) > 1:
            return None, "split_net"
        matches = [o for o in pool if o["net"] == old["net"] and (not endpoints or o in linked)]
    else:
        matches = [o for o in pool if old["uuid"] and o["uuid"] == old["uuid"]]
        if not matches and old["ref"]:
            matches = [o for o in pool if _fallback(o) == _fallback(old)]
    if len(matches) > 1:
        return None, "multiple_matches"
    if not matches:
        return None, "no_match"
    return matches[0], None


def _migrate(old, candidate, baseline, changes):
    reasons = [key + "_changed" for key in ("project", "rules", "ruleset", "coverage") if key in changes]
    if old["kind"] == "point":
        target = old if old["document"] == candidate["document"] else None
        refusal = None if target else "document_missing"
        if "board" in changes:
            reasons.append("board_changed_at_unverified_point")
    else:
        target, refusal = _match(old, baseline["objects"])
        if not refusal:
            target, refusal = _match(old, candidate["objects"])
        if target and target["uuid"] != old["uuid"]:
            sources = [o for o in baseline["objects"] if _scope(o) == _scope(old)]
            if target["uuid"] and any(o["uuid"] == target["uuid"] for o in sources):
                target, refusal = None, "uuid_belongs_to_another_object"
            elif sum(_fallback(o) == _fallback(old) for o in sources) > 1:
                target, refusal = None, "multiple_matches"
    if refusal:
        state = "ambiguous" if refusal == "multiple_matches" else "orphaned"
        reasons.append(refusal)
    else:
        for field, reason in (("position", "moved"), ("ref", "renamed"), ("uuid", "uuid_changed"),
                              ("unit", "unit_changed"), ("pad", "pad_changed"), ("geometry", "geometry_changed"),
                              ("connectivity", "connectivity_changed"), ("connected_net", "connected_net_changed"),
                              ("copper", "connected_copper_changed")):
            if old.get(field) != target.get(field):
                reasons.append(reason)
        state = "moved" if "moved" in reasons else "changed_underneath" if reasons else "current"
    return dict(state=state, target=target, orphaned=target is None, stale=bool(reasons), reasons=reasons)


def review(folder, run, board, record, audit, notes_path, baseline_path):
    candidate = catalog(folder, run, board, record, audit)
    if not notes_path:
        if baseline_path:
            raise AnchorError("--baseline-review requires --review-notes")
        return candidate
    baseline = _baseline(baseline_path, record, candidate) if baseline_path else candidate
    data = _read(notes_path)
    _validate(data, baseline)
    changes = sorted(k for k, v in candidate["revision"].items() if baseline["revision"].get(k) != v)
    rows = [_migrate(note["anchor"], candidate, baseline, changes) for note in data["notes"]]
    return dict(candidate, history=data, revision_changed=bool(changes), changed_inputs=changes, results=rows)


def html(section, table):
    if not section or "history" not in section:
        return ""
    rows = []
    for note, result in zip(section["history"]["notes"], section["results"]):
        old = note["anchor"]
        label = {k: old[k] for k in ("document", "instance_path", "ref", "unit", "pad", "net",
                                     "x_mm", "y_mm", "layer", "position", "uuid") if k in old}
        target = result["target"]
        state = "ambiguous (orphaned)" if result["state"] == "ambiguous" else result["state"]
        rows.append((label, note.get("note"), note.get("disposition"), state,
                     {k: target[k] for k in label} if target else None,
                     "Stale. Review again." if result["stale"] else "Current", ", ".join(result["reasons"])))
    return ("<h2>Review notes</h2><p>These decisions apply only to the specified targets.</p>"
            + ("<p>revision_changed</p>" if section["revision_changed"] else "")
            + table(("Original target", "Note", "Prior decision", "State", "New target", "Review", "Reasons"), rows))
