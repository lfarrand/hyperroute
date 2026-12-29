#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check a local kr_multiboard.json assembly without changing any board."""
import argparse
import copy
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile

import cable_check as cable
import kicad_roundtrip as kr


def _parts(entry, root, router, cache):
    """Use the same board bytes for the revision, pad nets and fitted list."""
    pcb, variant = entry["pcb"], entry["variant"]
    if not isinstance(pcb, str) or not pcb.endswith(".kicad_pcb") or not isinstance(variant, str):
        raise ValueError("Give a local board and a variant.")
    path = (root / pcb).resolve()
    if not path.is_relative_to(root.resolve()) or Path(pcb).is_absolute():
        raise ValueError("Keep board files in the assembly folder.")
    key = path, variant, entry["revision"]
    if key not in cache:
        data = path.read_bytes()
        if hashlib.sha256(data).hexdigest() != entry["revision"]:
            raise ValueError("The board revision changed.")
        with tempfile.TemporaryDirectory() as tmp:
            board = Path(tmp) / path.name
            board.write_bytes(data)
            project = path.with_suffix(".kicad_pro")
            if project.is_file():
                board.with_suffix(".kicad_pro").write_bytes(project.read_bytes())
            cache[key] = cable._board(board, variant, router)
    return cache[key]


def _resolve(data, root, router):
    cache, parts, pins, identities = {}, {}, {}, {}
    resolved = copy.deepcopy(data)
    rails = cable._object(resolved.pop("rails", {}), "rails")
    for name, voltage in rails.items():
        cable._volts(voltage, name)
    for instance, entry in cable._object(data["boards"], "boards").items():
        cable._object(entry, instance, ("pcb", "variant", "revision", "solids", "transform", "signals"))
        parts[instance] = fitted = _parts(entry, root, router, cache)
        solids = cable._object(entry["solids"], "solids")
        if "pcb" in fitted or solids.keys() - fitted.keys() - {"pcb"}:
            raise ValueError("A solid has no unique footprint.")
        board = resolved["boards"][instance] = {"solids": {"pcb": solids["pcb"]}}
        if "transform" in entry:
            board["transform"] = entry["transform"]
        for ref, (reason, _) in fitted.items():
            if reason == "unfitted":
                continue
            if reason or ref not in solids:
                raise ValueError("A fitted part has no unique solid.")
            board["solids"][ref] = solids[ref]
        identities[instance] = {key: entry[key] for key in ("pcb", "variant", "revision")}

    for mate in cable._object(resolved["mates"], "mates").values():
        for side in ("a", "b"):
            end = mate[side]
            instance, ref = end["board"], end["ref"]
            reason, pads = parts[instance][ref]
            if reason:
                raise ValueError("A connector is absent or ambiguous.")
            entry = data["boards"][instance]
            aliases = entry.get("signals", {})
            if not isinstance(aliases, dict) or not isinstance(end["pins"], list):
                raise ValueError("Give a signal map and a physical pin order.")
            row = []
            for spec in end["pins"]:
                pad = spec.pop("pad")
                terminal = f"{instance}.{ref}.{pad}"
                if terminal in pins or pad not in pads or len(pads[pad]) != 1:
                    raise ValueError("A connector pad is absent or ambiguous.")
                net = next(iter(pads[pad]))
                if not net:
                    raise ValueError("A pad has no net.")
                pin = cable._pin(terminal, spec, rails)
                pin.update(instance=instance, variant=entry["variant"], net=net)
                pins[terminal] = pin
                row.append([pad, aliases.get(net, net)])
            if len(row) != len(pads):
                raise ValueError("The pin list does not cover all copper pads.")
            end["pins"] = row
    return resolved, pins, identities


def check(data, root, router, checker):
    resolved, pins, boards = _resolve(data, root, router)
    proc = kr.run_hidden([checker], input=json.dumps(resolved, allow_nan=False).encode(),
                         capture_output=True, check=True)
    report = json.loads(proc.stdout)
    report["boards"] = boards
    if "connections" not in report:
        return report
    wires = {str(i): {"from": a, "to": b} for i, (a, b) in enumerate(report.pop("connections"))}
    electrical = cable.check_connections({"wires": wires}, pins)
    report["electrical"] = electrical
    # A count mismatch has no complete wiring. A clean partial graph does
    # not establish an electrical pass for those connectors.
    if not electrical["findings"] and (2*len(wires) != len(pins) or
                                       any(pin["role"] == "unknown" for pin in pins.values())):
        electrical["status"] = "unassessed"
    if electrical["findings"]:
        report["status"] = "fail"
    elif electrical["status"] == "unassessed" and report["status"] == "pass":
        report["status"] = "unassessed"
        report["findings"].append({"code": "unknown_role"})
    return report


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("--router", default="hyperroute")
    parser.add_argument("--checker", default="kr_multiboard")
    args = parser.parse_args(argv)
    try:
        data = json.loads(args.manifest.read_bytes(), object_pairs_hook=cable._unique)
        report = check(data, args.manifest.parent, args.router, args.checker)
    except (OSError, ValueError, RuntimeError, TypeError, KeyError, AttributeError,
            OverflowError, subprocess.SubprocessError) as exc:
        print(f"multiboard_check: {exc}", file=sys.stderr)
        report = dict(schema_version=1, status="unassessed", pose_valid=False,
                      findings=[dict(code="missing_or_invalid_data")])
    print(json.dumps(report, sort_keys=True, indent=2, allow_nan=False))
    return {"pass": 0, "fail": 1, "unassessed": 2}[report["status"]]


if __name__ == "__main__":
    sys.exit(main())
