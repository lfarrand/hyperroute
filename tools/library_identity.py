# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Validate the five UUID namespaces and compare complete library update sets."""
from collections import defaultdict
from datetime import date
import json
import math
from uuid import UUID


LAYERS = ("symbols", "components", "packages", "devices", "parts")
TYPES = {"input", "output", "bidirectional", "tri_state", "passive", "free", "unspecified",
         "power_in", "power_out", "open_collector", "open_emitter", "no_connect"}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def unique(pairs):
    result = {}
    for key, value in pairs:
        require(key not in result, f"Duplicate key {key}")
        result[key] = value
    return result


def text(value):
    return isinstance(value, str) and value.strip() == value and bool(value)


def mapping(value):
    return isinstance(value, dict) and value and all(map(text, value))


def read_manifest(data):
    doc = json.loads(data, object_pairs_hook=unique)
    require(isinstance(doc, dict) and type(doc.get("schema_version")) is int
            and doc["schema_version"] == 1, "Expected kr_library.json schema 1")
    require(set(doc) == {"schema_version", *LAYERS, "instances"}, "Invalid manifest fields")
    seen = set()
    for layer in LAYERS:
        require(mapping(doc[layer]), f"Missing {layer}")
        for uid, entry in doc[layer].items():
            parsed = UUID(uid)
            require(uid not in seen and str(parsed) == uid and parsed.int,
                    f"Invalid or repeated UUID {uid}")
            seen.add(uid)
            require(isinstance(entry, dict) and text(entry.get("name")), f"Invalid {layer} {uid}")
    require(mapping(doc["instances"]) and all(map(text, doc["instances"].values())),
            "Missing instance bindings")
    for layer in ("symbols", "packages"):
        ids = [item.get("lib_id") for item in doc[layer].values()]
        require(all(map(text, ids)) and len(ids) == len(set(ids)), f"Ambiguous {layer} library IDs")
    for uid, symbol in doc["symbols"].items():
        require(mapping(symbol.get("pins")) and all(text(unit) and unit.isdecimal()
                for unit in symbol["pins"].values()), f"Invalid pins on {uid}")
    for uid, package in doc["packages"].items():
        pads = package.get("pads")
        size = package.get("dimensions_mm")
        require(isinstance(pads, list) and pads and all(map(text, pads))
                and len(set(pads)) == len(pads), f"Invalid pads on {uid}")
        require(isinstance(size, list) and len(size) == 3
                and all(type(n) in (int, float) and math.isfinite(n) and n > 0 for n in size),
                f"Invalid package dimensions on {uid}")
    for uid, component in doc["components"].items():
        signals = component.get("signals")
        gates = component.get("gates")
        require(mapping(signals) and mapping(gates), f"Missing gates or signals on {uid}")
        for signal in signals.values():
            require(isinstance(signal, dict) and text(signal.get("name")) and signal.get("type") in TYPES,
                    f"Invalid electrical signal on {uid}")
        used = set()
        covered = defaultdict(set)
        for unit, gate in gates.items():
            require(unit.isascii() and unit.isdecimal() and int(unit) > 0 and isinstance(gate, dict)
                    and gate.get("symbol") in doc["symbols"] and mapping(gate.get("pins")),
                    f"Missing symbol or pins on {uid} gate {unit}")
            pins = doc["symbols"][gate["symbol"]]["pins"]
            require(set(gate["pins"]) == {n for n, u in pins.items() if u in ("0", unit)},
                    f"Incomplete graphic pin bindings on {uid} gate {unit}")
            used.update(gate["pins"].values())
            covered[gate["symbol"]].update(gate["pins"])
        require(used == set(signals), f"Incomplete signal bindings on {uid}")
        for symbol, numbers in covered.items():
            require(numbers == set(doc["symbols"][symbol]["pins"]), f"Missing gate on {uid}")
    for uid, part in doc["parts"].items():
        require(part.get("device") in doc["devices"] and text(part.get("manufacturer"))
                and text(part.get("mpn")), f"Invalid orderable part {uid}")
        alternates = part.get("alternates")
        require(isinstance(alternates, list) and uid not in alternates
                and len(set(alternates)) == len(alternates)
                and all(a in doc["parts"] and doc["parts"][a]["device"] == part["device"]
                        for a in alternates), f"Invalid alternate on {uid}")
        require(isinstance(part.get("sourcing"), list), f"Missing sourcing notes on {uid}")
        for note in part["sourcing"]:
            require(isinstance(note, dict) and text(note.get("note")) and text(note.get("date"))
                    and str(date.fromisoformat(note["date"])) == note["date"], f"Invalid note on {uid}")
    return doc


def signal_errors(component, graphics):
    errors = []
    for unit, gate in component["gates"].items():
        pins = graphics[gate["symbol"]]
        for pin, key in gate["pins"].items():
            signal = component["signals"][key]
            if pins.get(pin) != (signal["name"], signal["type"]):
                errors.append(f"Gate {unit} pin {pin} differs from signal {key}")
    return errors


def device_errors(doc, components, physical):
    """Check each dependent independently so one broken device cannot hide a second."""
    errors = {}
    for uid, device in doc["devices"].items():
        component = doc["components"].get(device.get("component"))
        package = doc["packages"].get(device.get("package"))
        pads = device.get("map")
        if (not component or not package or not mapping(pads) or not all(map(text, pads.values()))
                or not text(device.get("datasheet_revision"))):
            errors[uid] = ["Missing component, package, map or datasheet revision"]
            continue
        problems = components[device["component"]].copy()
        signals = component["signals"]
        actual = physical[device["package"]]
        if (set(pads) != set(signals) or set(pads.values()) != set(package["pads"])
                or len(set(pads.values())) != len(pads) or set(pads.values()) != actual):
            problems.append(f"Signal/pad mismatch. Missing pads {sorted(set(pads.values()) - actual)}, "
                            f"unmapped pads {sorted(actual - set(pads.values()))}")
        for unit, gate in component["gates"].items():
            for pin, key in gate["pins"].items():
                # A native schematic connects its emitted pin number to that exact pad.
                if pads.get(key) != pin:
                    problems.append(f"Gate {unit} pin {pin} rewired to {pads.get(key)}")
        if problems:
            errors[uid] = problems
    return errors


def dependents(doc):
    """Index both ends of each edge once, including parts with no placements yet."""
    parts, instances = defaultdict(set), defaultdict(set)
    for key, part in doc["parts"].items():
        parts[part["device"]].add(key)
    for path, target in doc["instances"].items():
        instances[target].add(path)
    for uid, device in doc["devices"].items():
        component = doc["components"].get(device.get("component"), {})
        deps = {uid, device.get("component"), device.get("package"), *parts[uid],
                *(gate["symbol"] for gate in component.get("gates", {}).values())}
        paths = {path for key in deps for path in instances[key]}
        yield uid, deps, paths


def compare(before, after):
    """Return semantic changes and the union of old and new dependents."""
    changes = []
    for layer in (*LAYERS, "instances"):
        a, b = before[layer], after[layer]
        for key in sorted(a.keys() | b.keys()):
            old, new = a.get(key), b.get(key)
            if old == new:
                continue
            if layer == "instances" or old is None or new is None:
                fields = {"binding": [old, new]}
            else:
                fields = {k: [old.get(k), new.get(k)] for k in sorted(old.keys() | new.keys())
                          if old.get(k) != new.get(k)}
            changes.append(dict(layer=layer, id=key, fields=fields,
                                impact="cosmetic" if set(fields) == {"name"} else "breaking"))
    changed = {c["id"] for c in changes}
    affected = {}
    for doc in (before, after):
        for uid, deps, paths in dependents(doc):
            if changed.intersection(deps | paths):
                affected.setdefault(uid, set()).update(paths)
    return changes, {uid: sorted(paths) for uid, paths in sorted(affected.items())}
