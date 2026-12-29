# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Capture one local circuit from an item 602 snapshot and map its native records."""
from decimal import Decimal, InvalidOperation
import json
import re
from uuid import UUID, uuid5

from kicad_noswig import _quote_kicad_str as quote, parse_sexpr, read_net
from library_identity import require, unique
from library_snapshot import digest, encode, nodes
from project_save_check import field, one, prop
from semantic_design_merge import _parse


COPPER = {"segment", "arc", "via", "zone"}


def root(text, kind):
    node = one(parse_sexpr(text), kind)
    require(node.head == kind, f"Expected {kind}")
    return node


def key(node):
    value = field(node, "uuid")
    require(str(UUID(value)) == value and UUID(value).int, "Invalid UUID")
    return value


def number(value):
    try:
        n = Decimal(str(value))
    except InvalidOperation as error:
        raise ValueError("Invalid coordinate") from error
    require(n.is_finite() and abs(n) < 10000 and n == n.quantize(Decimal("0.000001")),
            "Expected a coordinate with nanometre precision")
    return n


def fmt(value):
    return format(value.normalize(), "f") if value else "0"


def transform(x, y, at, angle, mirror):
    # Positive rotation takes +X to -Y in board coordinates (item 101).
    x, y = number(x), number(y)
    require(type(angle) is int and angle in (0, 90, 180, 270) and type(mirror) is bool,
            "Expected quarter turns and a mirror flag")
    if mirror:
        y = -y
    for _ in range(angle // 90):
        x, y = y, -x
    return fmt(x + number(at[0])), fmt(y + number(at[1]))


def net_ids(pcb):
    pairs = [(int(n.atom(1)), n.atom(2)) for n in pcb.find_all("net") if len(n.items) == 3]
    result = unique(pairs)
    require(len(set(result.values())) == len(result), "Ambiguous board net")
    return result


def net_name(node, ids):
    name = read_net(one(node.find_all("net"), "net"), ids)
    require(name and field(node, "net_name", name) == name, "Missing or inconsistent net")
    return name


def render(node, rewrite, parent=""):
    """Only change named fields. Preserve quotes and nested data on all other fields."""
    atoms = [quote(t.value) if t.quoted else t.value for t in node.items[1:] if not t.is_list]
    replacement = rewrite(node, parent, atoms)
    if replacement is not None:
        return replacement
    children = [render(c, rewrite, node.head) for c in node.items[1:] if c.is_list]
    return "(" + " ".join([node.head, *atoms, *filter(None, children)]) + ")"


def world_position(item, node, parent):
    return (parent in ("segment", "arc") and node.head in ("start", "mid", "end")
            or parent in ("footprint", "via") and node.head == "at"
            or item.head == "zone" and node.head == "xy")


def scoped_rules(data, nets):
    """Only copy a local minimum bound to a single named net. Never copy a global rule."""
    rules = {}
    if data:
        version, *records = parse_sexpr(data.decode("utf-8-sig"))
        require(version.head == "version" and version.atom(1) == "1", "Expected rules version 1")
        for rule in records:
            name = rule.atom(1)
            match = re.fullmatch(r"A\.NetName == '(/[A-Za-z0-9_-]+)'", field(rule, "condition"))
            require(rule.head == "rule" and name and name not in rules and len(rule.items) == 4
                    and match and match[1] in nets, "Expected a unique local net rule")
            constraint = one(rule.find_all("constraint"), "constraint")
            minimum = field(constraint, "min")
            require(constraint.atom(1) in ("track_width", "clearance", "via_diameter")
                    and len(constraint.items) == 3 and re.fullmatch(r"[0-9]+(?:\.[0-9]+)?mm", minimum),
                    "Expected a local minimum in mm")
            rules[name] = dict(net=match[1], kind=constraint.atom(1), minimum=minimum)
    return rules


def capture(snapshot, base=None, origin=(0, 0)):
    """A block is a closed, single-sheet master. Each routed net has a local label."""
    snapshot.valid()
    files = snapshot.files
    stem = snapshot.board[:-len(".kicad_pcb")]
    sheet = root(files[stem + ".kicad_sch"].decode("utf-8-sig"), "kicad_sch")
    pcb = root(files[snapshot.board].decode("utf-8-sig"), "kicad_pcb")
    require(len(origin) == 2, "Expected a block origin")
    uid = key(sheet)
    require(not sheet.find("sheet") and not sheet.find("global_label")
            and not any(n.head == "power" for n in nodes(sheet)), "Use local nets on a leaf sheet")
    ids = net_ids(pcb)
    symbols = unique((prop(s, "reference"), key(s)) for s in sheet.find_all("symbol"))
    ports = unique((p.atom(1), key(p)) for p in sheet.find_all("hierarchical_label"))
    require(len(set(ports.values())) == len(ports), "Repeated port identity")
    labels = set(ports) | {n.atom(1) for n in sheet.find_all("label")}
    require(all(re.fullmatch(r"[A-Za-z0-9_-]+", name) for name in labels), "Invalid local label")
    pins, parts, items = {}, {}, {}
    shift = [-number(v) for v in origin]
    for item in pcb.items:
        if item.head not in COPPER | {"footprint"}:
            continue
        if item.head == "zone" and item.find("attr") and item.find("attr").find("teardrop"):
            continue  # Refill regenerates these polygons from their pad and via settings.
        item_id = key(item)
        require(item_id not in items and not item.find("keepout"), "Repeated item or non-local zone")
        if item.head == "footprint":
            ref = prop(item, "reference")
            require(ref in symbols and ref not in parts and
                    field(item, "path") in ("/" + symbols[ref], f"/{uid}/{symbols[ref]}"),
                    "Ambiguous block footprint")
            parts[ref] = snapshot.doc["instances"][f"/{uid}/{symbols[ref]}"]
            pins[ref] = unique((p.atom(1), net_name(p, ids)) for p in item.find_all("pad") if p.atom(1))

        def local(n, parent, atoms):
            if n.head == "net":
                name = read_net(n, ids)
                require(name and name.startswith("/") and name[1:] in labels, "Undeclared local net")
                return f"(net {quote(name)})"
            if n.head in ("filled_polygon", "fill_segments", "net_name"):
                return ""
            if world_position(item, n, parent):
                atoms[:2] = transform(*atoms[:2], shift, 0, False)
            return None

        items[item_id] = render(item, local)
    nets = {name for row in pins.values() for name in row.values()}
    require(parts and set(symbols) == set(parts) and nets == {"/" + name for name in labels},
            "Incomplete pin or label map")
    constraints = scoped_rules(files.get(stem + ".kicad_dru"), nets)
    settings = json.loads(files[stem + ".kicad_pro"], object_pairs_hook=unique)["net_settings"]
    require(not settings.get("netclass_patterns") and not any(c.get("nets") for c in settings["classes"]),
            "Use explicit net class assignments")
    classes = unique((c["name"], c) for c in settings["classes"])
    rules = {}
    for net in sorted(nets):
        assignment = (settings.get("netclass_assignments") or {}).get(net, "Default")
        name = one(assignment, "net class") if isinstance(assignment, list) else assignment
        rules[net] = {**classes["Default"], **classes[name]}
    if base:
        require(base["id"] == uid, "Different block identity")
    return dict(schema_version=1, id=uid, snapshot=snapshot.revision,
                base_revision=digest(encode(base)) if base else None, origin=list(origin),
                sheet=render(sheet, lambda *_: None), pins=pins, ports=ports, parts=parts,
                symbols=symbols, layout=items, rules=rules, constraints=constraints)


def instantiate(block, target, project, nets, ids):
    path = target["path"]
    namespace = uuid5(UUID(block["id"]), path)
    refs = target["references"]
    require(refs.keys() == block["parts"].keys() and len(set(refs.values())) == len(refs)
            and all(re.fullmatch(r"[A-Za-z]+[0-9]+", r) for r in refs.values()), "Invalid reference map")
    angle, mirror, at = target["rotation"], target["mirror"], target["at"]
    require(len(at) == 2, "Expected X and Y")

    def mapped(uid):
        return str(uuid5(namespace, uid))

    def common(n, parent, atoms):
        if n.head == "uuid":
            return f"(uuid {quote(mapped(n.atom(1)))})"
        if n.head == "property" and n.atom(1).lower() == "reference":
            atoms[1] = quote(refs[n.atom(2)])
        return None

    sheet = root(block["sheet"], "kicad_sch")

    def schematic(n, parent, atoms):
        if n.head == "lib_symbols":
            return block["sheet"][n.start:n.end]  # Keep library defaults and identifiers intact.
        if n.head in ("sheet_instances", "symbol_instances"):
            return ""
        if n.head == "instances" and parent == "symbol":
            owner = one([s for s in sheet.find_all("symbol") if s.find("instances") is n], "symbol")
            ref = refs[prop(owner, "reference")]
            return (f"(instances (project {quote(project)} (path {quote(path)} "
                    f"(reference {quote(ref)}) (unit {field(owner, 'unit')}))))")
        if n.head == "hierarchical_label":
            atoms[0] = quote(target["ports"][n.atom(1)]["name"])
        return common(n, parent, atoms)

    records = {}
    for uid, text in sorted(block["layout"].items()):
        item = one(parse_sexpr(text), "layout item")

        def layout(n, parent, atoms):
            if mirror and (n.head in ("chamfer", "rect_delta", "primitives", "padstack")
                           or n.head == "offset" and parent == "model" and n.find("xyz")
                           and any(number(v.value) for v in n.find("xyz").items[1:])):
                raise ValueError("Unsupported asymmetric mirror geometry")
            if n.head == "path" and parent == "footprint":
                symbol = block["symbols"][prop(item, "reference")]
                return f"(path {quote(path[path.index('/', 1):] + '/' + mapped(symbol))})"
            if n.head == "net":
                name = nets[n.atom(1)]
                if ids:
                    suffix = " " + quote(name) if parent == "pad" else ""
                    extra = f" (net_name {quote(name)})" if parent == "zone" else ""
                    return f"(net {ids[name]}{suffix}){extra}"
                return f"(net {quote(name)})"
            if n.head in ("sheetname", "sheetfile"):
                return ""
            if world_position(item, n, parent):
                atoms[:2] = transform(*atoms[:2], at, angle, mirror)
            elif mirror and item.head == "footprint" and n.head in ("at", "start", "end", "mid", "center",
                                                                   "xy", "offset") and atoms:
                atoms[1] = fmt(-number(atoms[1]))
            if n.head == "at" and parent in ("footprint", "pad", "property", "fp_text"):
                original = number(n.atom(3, "0"))
                atoms[2:] = [fmt(angle + (-original if mirror else original))]
            if mirror and n.head == "effects" and parent in ("property", "fp_text"):
                style = n.find("justify")
                flags = [t.value for t in style.items[1:]] if style else []
                if "mirror" in flags:
                    flags.remove("mirror")
                else:
                    flags.append("mirror")
                align = "(justify " + " ".join(flags) + ")" if flags else ""
                body = [text[c.start:c.end] for c in n.items[1:] if c != style]
                return "(effects " + " ".join([*body, align]) + ")"
            if mirror and n.head in ("layer", "layers"):
                for i, token in enumerate(n.items[1:]):
                    layer = token.value
                    if layer.startswith(("F.", "B.")):
                        atoms[i] = quote(("B" if layer[0] == "F" else "F") + layer[1:])
                    require(not re.match(r"In\d+\.Cu", layer), "Cannot mirror an internal layer")
                if parent == "via":
                    atoms.reverse()
            return common(n, parent, atoms)

        records[mapped(uid)] = _parse(render(item, layout)).text()
    bindings = {path + "/" + mapped(block["symbols"][ref]): part for ref, part in block["parts"].items()}
    return _parse(render(sheet, schematic)).text(), records, bindings
