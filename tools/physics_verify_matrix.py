#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Build an offline part verification ledger and bench cards (item 566).

Run with BOARD.kicad_pcb FINDINGS.json CHECKS.json OUTPUT_DIR.
Keep the board, the item 481 report and the check definitions separate from
the output. Use --verify with the original inputs to detect changes.

CHECKS is a list. Each row has ref, physics and state. Omit a row to record
an unassessed cell, or give a reason for unassessed or ruled_out. Example:

  {"ref":"U1","physics":"steady_state","state":"simulated","claim":"vmax",
   "ports":["1","2"],"risk":"high",
   "model":{"source_V":[4.8,5.2],"series_ohm":10,"load_ohm":1000}}

Use the sense pin first and the return pin second. Use low, medium or high
risk. A parameter is a number or a pair of tolerance endpoints. For a
transient or signal_integrity check, add capacitance_F, sample_s and steps.
For thermal, replace the model with ambient_C, power_W and theta_C_per_W.
See docs/ARCHITECTURE.md for the limit format and the scope of each model.
"""
import argparse
import hashlib
from html import escape
from itertools import product
import json
import math
from pathlib import Path
import re
import sys

from kicad_noswig import parse_sexpr, read_net
from part_data_fetch import strict_json_loads


PHYSICS = ("steady_state", "transient", "signal_integrity", "thermal")
PHASES = ("unpowered", "power_up", "dc", "dynamic", "rf", "thermal", "stress")
RISKS = ("high", "medium", "low")
MEASURE = {
    "steady_state": ("dc", "Measure the DC voltage with a high impedance meter."),
    "transient": ("dynamic", "Record the step response with a rated differential probe."),
    "signal_integrity": ("rf", "Measure the receiver voltage at the specified sample time."),
    "thermal": ("thermal", "Measure the temperature with a calibrated sensor."),
}


def _text(value):
    return isinstance(value, str) and bool(value.strip())


def _number(value):
    return type(value) in (int, float) and math.isfinite(value)


def _parts(board):
    """Use the default assembly. Never infer the population from the checks."""
    roots = parse_sexpr(board)
    if len(roots) != 1 or roots[0].head != "kicad_pcb" or roots[0].find("module"):
        raise ValueError("Use a KiCad board with footprint records.")
    root = roots[0]
    nets = {int(n.atom(1)): n.atom(2) for n in root.find_all("net") if n.atom(1).isdigit()
            and not n.items[1].quoted}
    parts, dnp = {}, set()
    for fp in root.find_all("footprint"):
        refs = [p.atom(2) for p in fp.find_all("property") if p.atom(1) == "Reference"]
        if not refs:
            refs = [p.atom(2) for p in fp.find_all("fp_text") if p.atom(1) == "reference"]
        if len(refs) != 1 or not _text(refs[0]) or refs[0] in parts or refs[0] in dnp:
            raise ValueError("Each footprint needs one unique reference.")
        ref = refs[0]
        omitted = any(a.value == "dnp" for attr in fp.find_all("attr") for a in attr.items[1:])
        flags = fp.find_all("dnp")
        if len(flags) > 1:
            raise ValueError(f"Duplicate DNP flag on {ref}.")
        if flags:
            flag = flags[0]
            value = "yes" if len(flag.items) == 1 else flag.atom(1)
            if len(flag.items) > 2 or value not in ("yes", "no", "true", "false"):
                raise ValueError(f"Invalid DNP flag on {ref}.")
            omitted = value in ("yes", "true")
        if omitted:
            dnp.add(ref)
            continue
        pins = parts[ref] = {}
        for pad in fp.find_all("pad"):
            pin = pad.atom(1)
            net = read_net(pad.find("net"), nets, where=ref)
            if pin and pins.setdefault(pin, net) != net:
                raise ValueError(f"Conflicting nets on {ref} pin {pin}.")
    if not parts:
        raise ValueError("The board has no fitted parts.")
    return parts, sorted(dnp)


def _claims(report):
    if (not isinstance(report, dict) or report.get("schema") != "hyperroute-datasheet-claim-check"
            or report.get("schema_version") != 1 or not isinstance(report.get("findings"), list)):
        raise ValueError("Use an item 481 report, version 1.")
    claims = {}
    for finding in report["findings"]:
        key = finding.get("id") if isinstance(finding, dict) else None
        if not _text(key) or key in claims:
            raise ValueError("Each finding needs a unique id.")
        claims[key] = finding
    return claims


def _limit(row, pins, claims):
    """Only a verified, unambiguous limit can supply the grade threshold."""
    key, ports = row["claim"], row["ports"]
    finding = claims.get(key, {}) if _text(key) else {}
    claim = finding.get("claim")
    if (not isinstance(claim, dict) or claim.get("id") != key or claim.get("ref") != row["ref"]
            or finding.get("page_check") != "verified"
            or not _number(finding.get("actual"))
            or not all(_text(claim.get(k)) for k in ("order_code", "package", "document", "quotation"))
            or type(claim.get("page")) is not int or claim["page"] < 1
            or not isinstance(claim.get("sha256"), str)
            or not re.fullmatch("[0-9a-f]{64}", claim["sha256"])
            or finding.get("document_sha256") != claim["sha256"]):
        raise ValueError(f"Missing or unverified evidence for {key}.")
    if (not isinstance(ports, list) or len(ports) != 2 or not all(_text(p) and pins.get(p) for p in ports)
            or ports[0] != claim.get("pin") or pins[ports[0]] != claim.get("net")
            or pins[ports[0]] == pins[ports[1]]):
        raise ValueError(f"Check the sense and return ports for {key}.")
    quantity, unit = ("temperature", "C") if row["physics"] == "thermal" else ("voltage", "V")
    statement = claim["quotation"].strip()
    if "|" in statement:
        fields = [s.strip() for s in statement.split("|")]
        if (len(fields) != 4 or fields[:2] != [claim["order_code"], claim["package"]]
                or fields[2] != claim.get("revision", fields[2])):
            raise ValueError(f"Wrong data sheet row for {key}.")
        statement = fields[3]
    match = re.fullmatch(rf"(Maximum|Minimum) {quantity} (-?\d+(?:\.\d+)?) {unit}\.?", statement)
    if not match:
        raise ValueError(f"Use a single {quantity} limit in {unit} for {key}.")
    op = ">" if match[1] == "Maximum" else "<"
    limit = float(match[2])
    condition = claim.get("condition")
    if (not _number(limit) or not isinstance(condition, dict)
            or set(condition) != {"source", "fact", "op", "value"}
            or condition["op"] != op or condition["fact"] != f"{quantity}_{unit}"
            or not _number(condition["value"]) or condition["value"] != limit
            or condition["source"] not in ("net", row["ref"])):
        raise ValueError(f"The fault condition differs from the quotation for {key}.")
    actual = finding["actual"]
    fault = actual > limit if op == ">" else actual < limit
    expected = ("holds", "confirmed") if fault else ("does_not_hold", "not_confirmed")
    if (finding.get("circuit_check"), finding.get("status")) != expected:
        raise ValueError(f"The circuit evidence is inconsistent for {key}.")
    return dict(citation=claim, limit=limit, unit=unit, fault_op=op,
                circuit_check=finding["circuit_check"], actual=actual,
                nets=[pins[p] for p in ports])


def _corners(model, physics):
    """Run only these local models. No input can supply code, observations or grades."""
    thermal = physics == "thermal"
    timed = physics in ("transient", "signal_integrity")
    fields = ("ambient_C", "power_W", "theta_C_per_W") if thermal else (
        "source_V", "series_ohm", "load_ohm")
    steps = [0]
    if timed:
        fields += ("capacitance_F", "sample_s")
        count = model.get("steps") if isinstance(model, dict) else None
        if type(count) is not int or not 1 <= count <= 4096:
            raise ValueError("Use 1 to 4096 time steps.")
        steps = [count, count * 2]
    expected = set(fields) | ({"steps"} if timed else set())
    if not isinstance(model, dict) or set(model) != expected:
        raise ValueError(f"Use these model fields for {physics}: {sorted(expected)}")
    axes = []
    for name in fields:
        value = model[name]
        axis = value if isinstance(value, list) else [value]
        if (len(axis) not in (1, 2) or not all(_number(x) for x in axis)
                or axis[0] > axis[-1] or (name == "power_W" and axis[0] < 0)
                or (name not in ("ambient_C", "power_W", "source_V") and axis[0] <= 0)):
            raise ValueError(f"Invalid tolerance for {name}.")
        axes.append(axis)
    for inputs in product(*axes):
        for n in steps:
            if thermal:
                ambient, power, theta = inputs
                result = ambient + power * theta
            else:
                source, series, load = inputs[:3]
                if not _number(series + load):
                    raise ValueError("The total resistance is not finite.")
                target = source * (load / (series + load))
                result = target
                if timed:
                    # Backward Euler for a step from zero into a shunt capacitor.
                    capacitance, sample = inputs[3:]
                    tau = series * (load / (series + load)) * capacitance
                    dt = sample / n
                    if tau <= 0 or dt <= 0 or not _number(tau + dt):
                        raise ValueError("Invalid RC time scale.")
                    weight = dt / (tau + dt)
                    result = 0.0
                    for _ in range(n):
                        result += (target - result) * weight
            if not _number(result):
                raise ValueError("The model result is not finite.")
            yield dict(inputs=dict(zip(fields, inputs)), steps=n, value=result)


def _cell(row, pins, claims):
    base = {"ref", "physics", "state"}
    if row.get("state") in ("ruled_out", "unassessed"):
        if set(row) != base | {"reason"} or not _text(row["reason"]):
            raise ValueError("Give a reason for each exclusion or gap.")
        return dict(row, verdict="unresolved" if row["state"] == "unassessed" else None)
    if (row.get("state") != "simulated" or set(row) != base | {"claim", "ports", "risk", "model"}
            or row["risk"] not in RISKS):
        raise ValueError("Invalid check definition. Do not supply a result or a grade.")
    evidence = _limit(row, pins, claims)
    runs = list(_corners(row["model"], row["physics"]))
    values = [run["value"] for run in runs]
    low, high = min(values), max(values)
    limit = evidence["limit"]
    if evidence["fault_op"] == ">":
        safe, fault = high <= limit, low > limit
    else:
        safe, fault = low >= limit, high < limit
    grade = "satisfied" if safe else "violated" if fault else "unresolved"
    return dict(row, **evidence, runs=runs, interval=[low, high], verdict=grade)


def ledger(board, report, checks):
    parts, dnp = _parts(board)
    claims = _claims(report)
    if not isinstance(checks, list):
        raise ValueError("Use a list of checks.")
    cells = {}
    for row in checks:
        if (not isinstance(row, dict) or not _text(row.get("ref")) or row["ref"] not in parts
                or row.get("physics") not in PHYSICS):
            raise ValueError("Unknown fitted part or physics category.")
        key = row["ref"], row["physics"]
        if key in cells:
            raise ValueError(f"Duplicate cell {key}.")
        cells[key] = _cell(row, parts[row["ref"]], claims)
    matrix = []
    for ref in sorted(parts):
        for physics in PHYSICS:
            matrix.append(cells.get((ref, physics), dict(
                ref=ref, physics=physics, state="unassessed", verdict="unresolved",
                reason="No check definition.")))
    return dict(schema="hyperroute-physics-matrix", schema_version=1,
                board_sha256=hashlib.sha256(board.encode()).hexdigest(),
                fitted=sorted(parts), dnp=dnp, cells=matrix)


def _json(data):
    return (json.dumps(data, sort_keys=True, indent=2, allow_nan=False) + "\n").encode()


def bench_plan(record):
    """Make conditional cards. Keep the power off if any model predicts a fault."""
    cards = []
    faults = []
    for cell in record["cells"]:
        target = dict(ref=cell["ref"], physics=cell["physics"])
        if cell["verdict"] == "violated" or cell.get("circuit_check") == "holds":
            faults.append(target)
        if cell["verdict"] != "unresolved":
            continue
        if cell["state"] == "unassessed":
            cards.append(dict(target, phase="unpowered", risk="high", reason=cell["reason"],
                              action="Review the part and its limits. Resolve the gap before power-up."))
        else:
            phase, action = MEASURE[cell["physics"]]
            cards.append(dict(target, phase=phase, risk=cell["risk"], action=action,
                              **{k: cell[k] for k in ("ports", "nets", "claim", "limit",
                                                     "unit", "fault_op", "interval", "model")}))
    cards.sort(key=lambda c: (PHASES.index(c["phase"]), RISKS.index(c["risk"]),
                              c["ref"], PHYSICS.index(c["physics"])))
    if cards:
        cards.insert(0, dict(phase="unpowered", risk="high",
                             action="Disconnect all sources. Verify zero voltage. Check polarity and rail isolation."))
        powered = next((i for i, c in enumerate(cards) if c["phase"] != "unpowered"), None)
        if powered is not None:
            cards.insert(powered, dict(phase="power_up", risk="high",
                                       action="Use an approved current limit. Stop at abnormal current or heat."))
    for index, card in enumerate(cards):
        card["step"] = index + 1
        card["requires_pass"] = index or None
        card["fault_hold"] = bool(faults) and card["phase"] != "unpowered"
    return dict(schema="hyperroute-bench-plan", schema_version=1, cards=cards, faults=faults,
                ledger_sha256=hashlib.sha256(_json(record)).hexdigest(),
                warning="Keep power off until all prior checks pass. Stop before any rated limit. "
                        "Do not apply overloads. Correct all violations before power-up.")


def next_card(board, report, checks, passed):
    """Rebuild the plan. Require a sequence of operator records for this ledger."""
    plan = bench_plan(ledger(board, report, checks))
    cards = plan["cards"]
    if not isinstance(passed, list) or len(passed) > len(cards):
        raise ValueError("Each prior step must pass in sequence.")
    for i, result in enumerate(passed, 1):
        if (not isinstance(result, dict) or result.get("ledger_sha256") != plan["ledger_sha256"]
                or type(result.get("step")) is not int or result["step"] != i
                or result.get("passed") is not True or cards[i - 1]["fault_hold"]):
            raise ValueError(f"Step {i} needs a pass for this ledger.")
    if len(passed) == len(cards):
        return None
    card = cards[len(passed)]
    if card["fault_hold"]:
        raise ValueError("Keep power off. Correct the violations first.")
    return card


def _html(title, data, key, columns):
    def show(value):
        if isinstance(value, (dict, list)):
            value = json.dumps(value, sort_keys=True, ensure_ascii=False)
        return escape(str(value)) if value is not None else ""

    lines = ['<!doctype html><html lang="en"><meta charset="utf-8">',
             f"<title>{title}</title><h1>{title}</h1>",
             "<style>body{font:16px sans-serif}table{border-collapse:collapse}"
             "th,td{border:1px solid #aaa;padding:.4em;text-align:left}</style>"]
    for field, value in data.items():
        if field != key:
            lines.append(f"<p><b>{field}</b> {show(value)}</p>")
    lines.append("<table><tr>" + "".join(f"<th>{col}</th>" for col in columns) + "</tr>")
    for row in data[key]:
        lines.append("<tr>" + "".join(f"<td>{show(row.get(col))}</td>" for col in columns) + "</tr>")
    lines.append("</table></html>\n")
    return "\n".join(lines).encode()


def artifacts(board, report, checks):
    record = ledger(board, report, checks)
    plan = bench_plan(record)
    return {
        "ledger.json": _json(record),
        "ledger.html": _html("Part verification", record, "cells", (
            "ref", "physics", "state", "verdict", "reason", "interval", "unit",
            "ports", "nets", "risk", "actual", "circuit_check", "citation")),
        "bench.json": _json(plan),
        "bench.html": _html("Bench checks", plan, "cards", (
            "step", "requires_pass", "fault_hold", "phase", "risk", "ref", "physics", "action",
            "reason", "ports", "nets", "claim", "interval", "fault_op", "limit", "unit", "model")),
    }


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("board", type=Path)
    parser.add_argument("findings", type=Path)
    parser.add_argument("checks", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--verify", action="store_true", help="Repeat the run and compare all four files.")
    args = parser.parse_args(argv)
    try:
        files = artifacts(args.board.read_text(encoding="utf-8-sig"),
                          strict_json_loads(args.findings.read_text(encoding="utf-8")),
                          strict_json_loads(args.checks.read_text(encoding="utf-8")))
        if not args.verify:
            args.output.mkdir(parents=True, exist_ok=True)
        for name, expected in files.items():
            path = args.output / name
            if args.verify:
                if path.read_bytes() != expected:
                    raise ValueError(f"The replay differs from {name}.")
            else:
                path.write_bytes(expected)
    except (ValueError, OSError, OverflowError) as error:
        print(f"physics_verify_matrix: {error}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
