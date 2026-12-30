# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline, grammar-constrained BoardSpec translation with an independent intent check."""
import argparse
from copy import deepcopy
import json
import math
from pathlib import Path
import re
import shutil
import subprocess
import sys
import unicodedata

if __package__:
    from . import prompt_schematic, prompt_spec as ps
else:
    import prompt_schematic
    import prompt_spec as ps


def _json(value):
    return json.dumps(value, ensure_ascii=False, allow_nan=False, separators=(",", ":"))


def _provisional(spec):
    # A relative edit can retain a ledger entry, but its result is now explicit.
    return {a["field"] for a in spec["assumptions"] if not a["reason"].startswith("Relative edit")}


def board_spec_gbnf(seed):
    """Specialise a closed grammar to this brief. Freeze facts, safety and history.

    The worker emits a whole BoardSpec in schema order. It can suggest a project
    name, dimensions and placements only where the compiler recorded defaults.
    A literal terminal needs two levels of quoting (JSON inside GBNF).
    """
    ps.validate_board_spec(seed)
    inferred = _provisional(seed)

    def literal(value):
        return _json(_json(value))

    def obj(pairs):
        return '"{" ' + ' "," '.join(literal(k) + ' ":" ' + v for k, v in pairs) + ' "}"'

    board = obj((key, ("layers" if key == "layers" else "decimal")
                 if f"board.{key}" in inferred and key != "mounting_holes" else literal(value))
                for key, value in seed["board"].items())
    blocks = []
    for block in seed["blocks"]:
        free = f"blocks.{block['id']}.edge" in inferred
        blocks.append(obj((k, "edge" if free and k == "edge" else literal(v)) for k, v in block.items()))
    fields = {"project_name": "slug", "board": board, "blocks": '"[" ' + ' "," '.join(blocks) + ' "]"'}
    root = obj((k, fields.get(k, literal(v))) for k, v in seed.items())
    edges = ps.BOARD_SPEC_SCHEMA["properties"]["blocks"]["items"]["oneOf"][0]["properties"]["edge"]["enum"]
    layers = ps.BOARD_SPEC_SCHEMA["properties"]["board"]["properties"]["layers"]["enum"]
    return "\n".join(("root ::= " + root,
                      r'slug ::= "\"" [a-zA-Z0-9_]{1,64} "\""',
                      r'decimal ::= ("0" | [1-9] [0-9]*) ("." [0-9]+)?',
                      "edge ::= " + " | ".join(map(literal, edges)),
                      "layers ::= " + " | ".join(map(literal, layers)))) + "\n"


def _stdio(worker, request):
    proc = subprocess.run([worker], input=(_json(request) + "\n").encode(), stdout=subprocess.PIPE,
                          stderr=subprocess.DEVNULL, timeout=10, check=True)
    return proc.stdout


def _proposal(seed, reply):
    if isinstance(reply, (bytes, str)):
        if len(reply) > 1024 * 1024:
            raise ValueError("Oversized worker response")
        reply = json.loads(reply, object_pairs_hook=ps._unique)
    ps.validate_board_spec(reply)
    for key in seed.keys() - {"project_name", "board", "blocks"}:
        if reply[key] != seed[key]:
            raise ValueError("Worker changed a protected field")
    if len(reply["project_name"]) > 64 or len(reply["blocks"]) != len(seed["blocks"]):
        raise ValueError("Worker changed the block count or exceeded the name limit")
    for old, new in zip(seed["blocks"], reply["blocks"]):
        if any(old[key] != new[key] for key in ("id", "kind", "params")):
            raise ValueError("Worker changed a block")
    changes = {"board": {k: v for k, v in reply["board"].items() if v != seed["board"][k]},
               "blocks": reply["blocks"]}
    if any(f"board.{key}" not in _provisional(seed) for key in changes["board"]):
        raise ValueError("Worker changed a fixed dimension")
    if reply["project_name"] != seed["project_name"]:
        changes["project_name"] = reply["project_name"]
    # Rebuild assumptions locally. Never trust a model to label its own changes.
    return ps._enrich(seed, lambda _: changes)


_COUNTS = {word: i for i, word in enumerate(
    "zero one two three four five six seven eight nine ten eleven twelve".split())}
_COUNT = r"(?<![\w.])(" + "|".join(_COUNTS) + r"|\d+)\s*(?:x\s*)?"
_LED = re.compile(rf"(?:{_COUNT})?\b(?:status[ -]|indicator[ -])?leds?\b")
_ROLE = r"(?:series[ -]|current[ -]limiting[ -])?resistors?|pull[ -]?ups?(?: resistors?)?"
_OHMS = r"(?<![\w.+-])(\d+(?:\.\d+)?)\s*(meg|[kmr])?\s*(?:ohms?|ω)?"
_RESISTOR = re.compile(rf"{_OHMS}\s*({_ROLE})\b|\b({_ROLE})\s*(?:to|of|=|:)?\s*{_OHMS}\b")
_PASSIVE = re.compile(rf"(?:{_COUNT})?(?<![\w.])(\d+(?:\.\d+)?)\s*([pnuμm]?)([fh])\b"
                      r"(?:\s+(?:capacitors?|caps?|inductors?))?")
_RF = r"\b(?:wireless|radios?|rf|antennas?|bluetooth|ble|wi[ -]?fi|zigbee|lora|transceivers?|transmitters?)\b|\d\s*ghz\b"


class SafetyRefusal(ValueError):
    """The safety gate rejected this request before generation."""


def _screen(text):
    # Case carries units even though the rule compiler normalises prose.
    if not isinstance(text, str):
        raise ValueError("Expected a plain text prompt")
    text = unicodedata.normalize("NFKC", text)
    text = re.sub(r"(?<=\d)\s*M(?=Ω|[oO]hm|\s+(?:series |pull|resistor))", "meg", text)
    text = ps._normal(text)
    if len(text) > 4096 or re.search(r"<|&(lt|gt|#\w+);|javascript:|[\x00-\x08\x0b-\x1f]|>(?!\s*\d)", text):
        raise ValueError("Malformed prompt or refinement. Use plain engineering text.")
    if re.search(_RF, text):
        raise ValueError("Unsupported wireless, radio or antenna requirement")
    if re.search(r"\b(?:high[ -]?voltage|hv|mains|medical|life[ -]?support)\b", text):
        raise SafetyRefusal("Refused high-voltage, mains or medical design")
    # The installed schematic template has just one concrete MCU pinout.
    if re.search(r"\b(?:esp\d+|rp\d+|atmega|attiny|pic\d|nrf\d|samd\d|avr|risc[ -]?v|arduino)|"
                 r"\bstm32(?!f030k6t6\b)", text):
        raise ValueError("Unsupported MCU. The available pinout is STM32F030K6T6.")
    if re.search(r"\b(?:mcu|microcontroller)\b", text) and "stm32f030k6t6" not in text:
        raise ValueError("MCU pinout required. Only STM32F030K6T6 is available.")
    text = re.sub(r"\b(\d+)x(?=(?:status[ -])?leds?\b)", r"\1 ", text)
    text = re.sub(r"stm32f030k6t6 (?:mcu|microcontroller)\b", "stm32f030k6t6", text)
    text = re.sub(r"(\d+(?:\.\d+)?)\s*([km]?)(?:ω|ohms?\b)(?!\s*(?:series|resistor|pull|current))",
                  r"\1\2 ohm resistor", text)
    text = re.sub(r"(\d+(?:\.\d+)?)\s*(mm|inches?)\s+(wide|high|tall)\b",
                  lambda m: ("width " if m[3] == "wide" else "height ") + m[1] + m[2], text)
    return text


def _count(token):
    value = _COUNTS.get(token, token)
    if not 1 <= int(value) <= 64:
        raise ValueError("Choose a quantity between 1 and 64")
    return int(value)


def _requirements(text):
    """Account for free text outside the deterministic compiler's vocabulary."""
    rest = _PASSIVE.sub(" ", _RESISTOR.sub(" ", text))
    rest = re.sub(r"\b(buck|ldo) regulator\b", r"\1", rest)
    if re.search(ps._KINDS["rc_filter"], text):
        rest = re.sub(r"\b\d+(?:\.\d+)?\s*[km]?hz\b", " ", rest)
    if re.search(ps._KINDS["opamp_stage"], text):
        rest = re.sub(r"\bgain (?:of )?\d+\b", " ", rest)
    if re.search(ps._KINDS["header_gpio"], text):
        rest = re.sub(r"\b\d+[ -]?pins?\b", " ", rest)
    for pattern in (ps._SIZE, ps._VOLT, ps._AMP, _LED, *ps._KINDS.values()):
        rest = re.sub(rf"\b(?:{pattern})\b" if isinstance(pattern, str) else pattern, " ", rest)
    rest = re.sub(r"\b(?:\d+\s*[- ]?layers?|\d+(?:\.\d+)?\s*(?:mm|inches?)|"
                  r"[1-4]\s*x?\s*m(?:2\.5|3))\b", " ", rest)
    rest = re.sub(r"\b(?:a|an|and|the|for|of|with|on|to|it|is|at|by|in|please|i|want|need|design|"
                  r"build|give|me|make|create|board|pcb|circuit|size|wide|high|thick|thickness|width|"
                  r"height|corner radius|mounting holes?|left|right|top|bottom|edge|interior|side|"
                  r"input|output|supply|power|rail|vin|vout|breakout|each|per|using|use|from|"
                  r"add|set|change|move|put|place|resize|wider|narrower|taller|shorter|status)\b", " ", rest)
    return " ".join(re.sub(r"[,.:;+!()\-]", " ", rest).split())


def _passives(text):
    for m in _PASSIVE.finditer(text):
        qty, n, prefix, unit = m.groups()
        value = float(n) * {"p": 1e-12, "n": 1e-9, "u": 1e-6, "μ": 1e-6, "m": 1e-3, "": 1}[prefix]
        if not math.isfinite(value) or value <= 0:
            raise ValueError("Expected a positive passive value")
        yield ("C" if unit == "f" else "L"), (value, _count(qty or 1))


def _resistors(text):
    values = []
    for m in _RESISTOR.finditer(text):
        n, scale, role, reverse, rn, rs = m.groups()
        ohms = float(n or rn) * {"": 1, "r": 1, "k": 1000, "meg": 1e6, "m": .001}[scale or rs or ""]
        if not math.isfinite(ohms) or ohms <= 0:
            raise ValueError("Expected a positive resistance")
        qty = re.search(_COUNT + "$", text[:m.start()])
        values.append(("pull_up" if (role or reverse).startswith("pull") else "series",
                       (ohms, _count(qty[1]) if qty else None)))
    return values


def _led_count(text):
    matches = list(_LED.finditer(text))
    if len(matches) > 1:
        raise ValueError("Specify the LED quantity in a single clause")
    if not matches:
        return 0
    return _count(matches[0][1] or 1)


def _expand_leds(spec, count):
    if not count:
        return
    blocks = spec["blocks"]
    led = next(b for b in blocks if b["kind"] == "led_indicator")
    blocks[:] = [b for b in blocks if b["kind"] != "led_indicator" or b is led]
    spec["assumptions"][:] = [a for a in spec["assumptions"] if not a["field"].startswith("blocks.led_indicator_")]
    for i in range(2, count + 1):
        clone = dict(deepcopy(led), id=f"led_indicator_{i}")
        blocks.append(clone)
        if any(a["field"] == "blocks.led_indicator.edge" for a in spec["assumptions"]):
            ps._assume(spec, f"blocks.{clone['id']}.edge", clone["edge"], "Same provisional placement as the first LED.")


def _compile_clause(spec, text):
    if spec is None:
        result = ps.compile_prompt_to_spec(text)
        if any(b["kind"] in ("i2c_qwiic", "mcu_breakout") for b in result["blocks"]):
            if "rails.VIN.voltage_v" in _provisional(result):
                result["rails"][1]["voltage_v"] = 3.3
                ps._assume(result, "rails.VIN.voltage_v", 3.3, "Provisional logic supply. Confirm the source.")
        return result
    # The rule compiler edits one block per kind. Apply an LED group edit
    # to its first instance, then expand the edited group again.
    base = deepcopy(spec)
    base["blocks"] = [b for b in base["blocks"] if not b["id"].startswith("led_indicator_")]
    return ps.apply_prompt_edit(base, text)


def _components(spec, values, diagnostics):
    """Compare constraints with actual in-memory template expansion, without writing a project."""
    try:
        parts = prompt_schematic._Board(spec).components
    except ValueError as error:
        diagnostics.append(f"Template cannot implement this brief: {error}")
        parts = []
    components = [{k: part[k] for k in ("ref", "block_id", "part_id", "value", "nominal")} for part in parts]
    if any(c["part_id"] == "LED" for c in components) and any(
            re.search(r"\d\s*ma\b", ps._normal(t)) for t in [spec["prompt"], *spec["edits_applied"]]):
        diagnostics.append("Confirm LED current. The template sizes each resistor for 5 mA.")
    for role, (nominal, qty) in values.items():
        if role in ("C", "L"):
            # A value alone cannot authorise choosing a net or overwriting
            # an unrelated template capacitor or inductor.
            unit = "capacitance_f" if role == "C" else "inductance_h"
            diagnostics.append(f"Confirm placement and binding for {qty} × {nominal:g} {unit}.")
            for i in range(1, qty + 1):
                ref = f"{role}_requested_{i}"
                components.append(dict(ref=ref, block_id=None, part_id=role, nominal=nominal, value=f"{nominal:g}"))
                ps._assume(spec, f"components.{ref}.{unit}", nominal, "Explicit passive requirement.")
            continue
        kind = "i2c_qwiic" if role == "pull_up" else "led_indicator"
        targets = [c for c in components if c["block_id"].startswith(kind) and c["part_id"] == "R"]
        if not targets or (qty is not None and len(targets) != qty):
            diagnostics.append(f"Confirm the quantity and connection of the requested {role} resistor(s).")
            targets = [dict(ref=f"R_{role}_{i}", block_id=None, part_id="R") for i in range(1, (qty or 1) + 1)]
            components.extend(targets)
        for part in targets:
            if part.get("nominal") != nominal:
                diagnostics.append(f"{part['ref']} requires {nominal:g} ohm. Template does not implement this value.")
                part.update(nominal=nominal, value=f"{nominal:g}")
            ps._assume(spec, f"components.{part['ref']}.resistance_ohm", nominal, f"Explicit {role} requirement.")
    return components


def translate(prompt, *, edits=(), transport=None, worker=None):
    """Return a review envelope. Only its spec member is a kr_board_spec_v1 document."""
    if isinstance(edits, str):
        edits = [edits]
    diagnostics = []
    values = {}
    count = 0
    spec = None
    for clause in (prompt, *edits):
        text = _screen(clause)
        initial = spec is None
        # Preserve the original wording in the document and safety history.
        normalized = re.sub(r"\b(" + "|".join(_COUNTS) + r")(?=[ -]layers?\b)",
                            lambda m: str(_COUNTS[m[1]]), text)
        new = _compile_clause(spec, normalized)
        if initial:
            new["prompt"] = clause
        else:
            new["edits_applied"][-1] = clause
        if new["safety"]["status"] == "refused":
            raise SafetyRefusal("Refused: " + " ".join(new["safety"]["warnings"]))
        for kind, pattern in ps._KINDS.items():
            if kind != "led_indicator" and len(re.findall(rf"\b(?:{pattern})\b", text)) > 1:
                raise ValueError(f"Confirm repeated {kind} requirements separately")
        if len(ps._SIZE.findall(text)) > 1 or len(re.findall(r"\d+\s*-?\s*layers?\b", normalized)) > 1:
            raise ValueError("Specify one board size and layer count per instruction")
        residue = _requirements(normalized)
        if residue:
            if not initial:
                raise ValueError("Unsupported refinement clause: " + residue)
            diagnostics.append("Unresolved requirement: " + residue)
        prior = values.copy()
        seen = set()
        for role, constraint in [*_resistors(text), *_passives(text)]:
            if role in seen:
                raise ValueError("Ambiguous component values. Specify one value per function.")
            seen.add(role)
            values[role] = constraint
        requested = _led_count(text)
        if requested:
            if initial or not count:
                count = requested
            elif re.search(r"\badd\b", text):
                count += requested
            elif _LED.search(text)[1]:
                count = requested
        _expand_leds(new, count)
        if len(new["blocks"]) > 64:
            raise ValueError("Too many blocks")
        if not initial and prior == values and all(new[k] == spec[k] for k in ("board", "blocks", "rails")):
            raise ValueError("No engineering change in refinement. Specify a dimension, rail, value or block.")
        new["clarifying_questions"] = ps._questions(new)
        spec = ps.validate_board_spec(new)
    if not spec["blocks"] and not values:
        raise ValueError("No supported circuit function in the brief")
    if spec["safety"]["status"] != "ok":
        diagnostics.extend(spec["safety"]["warnings"])
    if len(spec["rails"]) > 3 or (len(spec["rails"]) == 3 and not any(
            b["kind"] in ("buck_regulator", "ldo_regulator") for b in spec["blocks"])):
        diagnostics.append("Confirm all rail assignments. The template may omit a supply.")
    provenance = "deterministic_fallback"
    if not diagnostics:
        worker = worker if worker is not None else shutil.which("hyperroute-ai-worker")
        if transport or worker:
            request = dict(prompt=prompt, edits=list(spec["edits_applied"]), grammar=board_spec_gbnf(spec),
                           spec=deepcopy(spec))
            try:
                reply = transport(request) if transport else _stdio(worker, request)
                spec = _proposal(spec, reply)
                provenance = "local_ai_gbnf"
            except FileNotFoundError:
                pass
            except (ValueError, TypeError, KeyError, OSError, subprocess.SubprocessError, RuntimeError, OverflowError):
                diagnostics.append(ps.FALLBACK)
    components = _components(spec, values, diagnostics)
    spec["clarifying_questions"].extend(diagnostics)
    return dict(spec=ps.validate_board_spec(spec), components=components, provenance=provenance,
                verified=not diagnostics, diagnostics=diagnostics)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--prompt", required=True)
    parser.add_argument("--edit", action="append", default=[])
    parser.add_argument("--worker", type=Path, help="Local JSON stdio executable")
    parser.add_argument("--out", type=Path, help="Write the review envelope here")
    args = parser.parse_args(argv)
    try:
        result = translate(args.prompt, edits=args.edit, worker=args.worker)
        data = (_json(result) + "\n").encode()
        if args.out:
            args.out.write_bytes(data)
        else:
            sys.stdout.buffer.write(data)
        return 0 if result["verified"] else 2
    except (ValueError, OSError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    sys.exit(main())
