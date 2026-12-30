# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Compile a short board brief and ordered edits into a reviewable, offline BoardSpec."""
import argparse
from copy import deepcopy
import json
import math
from pathlib import Path
import re
import sys
import unicodedata


SCHEMA_VERSION = "kr_board_spec_v1"
STARTER_TEMPLATES = {
    "Breakout": "50 mm by 35 mm 4-layer ESP32 breakout, USB-C on left, Qwiic on right, reset and boot buttons",
    "Power": "40x30 mm 2-layer 12V to 5V 2A buck, barrel jack on left, screw terminal on right, status LED",
    "Signal": "2x1.5 inch board with a 1 kHz low-pass RC filter and gain of 10 op-amp, 4x M2.5 mounting holes",
    "Motor": "24V 3A H-bridge motor driver with screw terminal on bottom and 8-pin GPIO header",
}
DISCLAIMER = "Concept only. Verify the requirements and design with a qualified engineer. No certification is implied."
FALLBACK = "Local adapter failed or proposed an invalid change. Used the deterministic compiler."


def _object(**properties):
    return {"type": "object", "properties": properties, "required": list(properties),
            "additionalProperties": False}


def _array(items):
    return {"type": "array", "items": items}


_TEXT = {"type": "string", "pattern": r"\S"}
_SLUG = {"type": "string", "pattern": r"^[A-Za-z0-9_]+(?![\s\S])"}
_POSITIVE = {"type": "number", "exclusiveMinimum": 0}
_NONNEGATIVE = {"type": "number", "minimum": 0}
_HOLE = _object(x_mm=_POSITIVE, y_mm=_POSITIVE, drill_mm=_POSITIVE, pad_mm=_POSITIVE)
_EDGES = ("left", "right", "top", "bottom", "interior")

# Each kind has a closed vocabulary. Missing parameters are unanswered questions.
_KINDS = {
    "usb_c_power": r"usb[ -]?(?:type[ -]?)?c",
    "barrel_jack": r"(?:dc[ -]?)?barrel(?:[ -](?:jack|connector))?",
    "screw_terminal": r"(?:screw|output)[ -]terminals?|(?<=v )terminal",
    "buck_regulator": r"buck|step[ -]?down",
    "ldo_regulator": r"ldo|low[ -]dropout|linear regulator",
    "rc_filter": r"rc[ -]filter|(?:low|high)[ -]?pass(?:[ -]rc)?(?:[ -]filter)?",
    "opamp_stage": r"op[ -]?amp|operational amplifier|voltage follower",
    "led_indicator": r"(?:status[ -])?leds?",
    "mcu_breakout": r"esp32(?:-[a-z0-9]+)?|rp2040|stm32[a-z0-9]*|mcu|microcontroller",
    "i2c_qwiic": r"qwiic|i2c",
    "button_reset": r"(?:reset|boot)(?:[ -]and[ -](?:reset|boot))?[ -]buttons?|reset/boot buttons?",
    "hbridge_driver": r"h[ -]?bridge|motor driver",
    "relay_driver": r"relay(?:[ -]driver)?",
    "header_gpio": r"(?:gpio[ -])?headers?",
}
BLOCK_KINDS = tuple(_KINDS)
_PARAMS = {
    "led_indicator": {"resistance_ohm": _POSITIVE},
    "rc_filter": {"cutoff_hz": _POSITIVE, "response": {"enum": ["low_pass", "high_pass"]}},
    "opamp_stage": {"gain": _POSITIVE},
    "header_gpio": {"pins": {"type": "integer", "minimum": 1}},
    "mcu_breakout": {"family": {"enum": ["ESP32", "RP2040", "STM32"]}},
    "button_reset": {"buttons": _array({"enum": ["reset", "boot"]})},
}
_BLOCKS = {
    kind: _object(id=_SLUG, kind={"const": kind}, edge={"enum": list(_EDGES)},
                  params={**_object(**_PARAMS.get(kind, {})), "required": []})
    for kind in BLOCK_KINDS
}

BOARD_SPEC_SCHEMA = {
    "$schema": "https://json-schema.org/draft/2020-12/schema",
    "title": SCHEMA_VERSION,
    **_object(
        schema_version={"const": SCHEMA_VERSION}, prompt=_TEXT, project_name=_SLUG,
        board=_object(width_mm=_POSITIVE, height_mm=_POSITIVE, thickness_mm=_POSITIVE,
                      layers={"type": "integer", "enum": [2, 4]}, corner_radius_mm=_NONNEGATIVE,
                      mounting_holes=_array(_HOLE)),
        safety=_object(status={"enum": ["ok", "review_required", "refused"]},
                       flags=_array(_TEXT), warnings=_array(_TEXT), disclaimer={"const": DISCLAIMER}),
        rails={**_array(_object(name=_TEXT, voltage_v={"type": "number"}, max_current_a=_NONNEGATIVE)),
               "contains": {"properties": {"name": {"const": "GND"}, "voltage_v": {"const": 0}}}},
        blocks=_array({"oneOf": list(_BLOCKS.values())}),
        assumptions=_array(_object(field=_TEXT, value={}, reason=_TEXT)),
        clarifying_questions=_array(_TEXT), edits_applied=_array(_TEXT)),
}


def _require(condition, message):
    if not condition:
        raise ValueError(message)


def _check(value, schema, path):
    """Check just the JSON Schema vocabulary used above, dispatching blocks by kind."""
    if "oneOf" in schema:
        kind = value.get("kind") if isinstance(value, dict) else None
        _require(kind in BLOCK_KINDS, f"{path}: unknown block kind")
        schema = _BLOCKS[kind]
    if "const" in schema:
        _require(value == schema["const"], f"{path}: unexpected value")
    if "enum" in schema:
        _require(value in schema["enum"], f"{path}: unsupported choice")
    kind = schema.get("type")
    if kind == "object":
        fields = schema["properties"]
        _require(type(value) is dict and set(schema["required"]) <= value.keys() <= fields.keys(),
                 f"{path}: missing or unknown field")
        for key, item in value.items():
            _check(item, fields[key], f"{path}.{key}")
    elif kind == "array":
        _require(type(value) is list, f"{path}: expected a list")
        for index, item in enumerate(value):
            _check(item, schema["items"], f"{path}[{index}]")
    elif kind == "string":
        _require(type(value) is str and re.search(schema["pattern"], value), f"{path}: invalid text")
    elif kind in ("integer", "number"):
        _require(type(value) in (int, float) and (kind != "integer" or type(value) is int)
                 and -sys.float_info.max <= value <= sys.float_info.max
                 and value >= schema.get("minimum", -math.inf)
                 and value > schema.get("exclusiveMinimum", -math.inf), f"{path}: invalid number")


def _geometry(board):
    w, h, r = (board[k] for k in ("width_mm", "height_mm", "corner_radius_mm"))
    _require(2 * r <= min(w, h), "Corner radius exceeds half the short side")
    previous = []
    for hole in board["mounting_holes"]:
        x, y, pad = hole["x_mm"], hole["y_mm"], hole["pad_mm"] / 2
        # Distance to the rounded rectangle, including the arcs at its corners.
        dx, dy = r - min(x, w - x), r - min(y, h - y)
        distance = math.hypot(max(dx, 0), max(dy, 0)) + min(max(dx, dy), 0)
        _require(hole["drill_mm"] <= 2 * pad and distance + pad <= r,
                 "Mounting hole or pad does not fit")
        for a, b, radius in previous:
            _require(math.hypot(x - a, y - b) >= pad + radius, "Mounting pads overlap")
        previous.append((x, y, pad))


_NUMBER = r"(?:\d+(?:\.\d+)?|\.\d+)"
_VOLT = re.compile(rf"([+-]?{_NUMBER})\s*-?\s*(k?)(?:volts?|v)(?:[ -]*(ac|dc|rms))?\b")
_AMP = re.compile(rf"({_NUMBER})\s*-?\s*(m?)(?:amperes?|amps?|a)\b")
_REFUSE = {
    "mains": (r"\bmains\b|off[ -]?line\s*ac[ /_-]*(?:to[ -]*)?dc|"
              r"\bline voltage\b|\bwall outlet\b", "Mains and offline AC/DC designs require a specialist."),
    "medical": (r"\b(?:medical|patients?|pacemakers?|life[ -]?support|defibrillators?|implantable)\b",
                "Medical and life-support designs require a specialist."),
    "aviation": (r"\b(?:aviation|avionics?|aircraft|flight[ -]?control(?:ler)?s?)\b",
                 "Aviation and flight controls require a specialist."),
    "weapons": (r"\b(?:explosives?|weapons?|firearms?|detonators?|bombs?|missiles?|munitions?)\b",
                "Weapons and explosive devices are outside the supported scope."),
}
_REVIEW = {
    "battery": (r"\b(?:li[ -]?(?:po|ion|polymer)|lithium|bms|charg(?:e|ing|er)s?|battery protection)\b",
                "Have an engineer review cell limits, charging and protection."),
    "rf": (r"\b(?:rf|radio|wireless|antenna|bluetooth|wi[ -]?fi|transmitter|transceiver)s?\b",
           "Have an engineer review RF emissions and compliance."),
    "load_dump": (r"\bload[ -]?dump\b", "Have an engineer review automotive surge protection."),
}


def _normal(text):
    _require(isinstance(text, str) and text.strip(), "Expected a non-empty prompt")
    text = unicodedata.normalize("NFKC", text).lower().translate(str.maketrans("‐‑–−×", "----x"))
    text = re.sub(r"alternating current|a\.\s*c\.", "ac", text)
    return re.sub(r"\s+", " ", text)


def _above(match):
    return bool(re.search(r"(?:>|above|over|(?:greater|more) than|exceeding)\s*$",
                          match.string[:match.start()]))


def _voltages(text):
    for match in _VOLT.finditer(text):
        ac = match[3] in ("ac", "rms") or re.search(r"\bac\s*$", text[:match.start()])
        yield float(match[1]) * (1000 if match[2] else 1), bool(ac), _above(match)


def _currents(text):
    for match in _AMP.finditer(text):
        yield float(match[1]) / (1000 if match[2] else 1), _above(match)


def _safety(spec):
    texts = [_normal(s) for s in [spec["prompt"], *spec["edits_applied"]]]
    refused, review = {}, {}
    volts = [(rail["voltage_v"], False, False) for rail in spec["rails"]]
    amps = [(rail["max_current_a"], False) for rail in spec["rails"]]
    for text in texts:
        for rules, hits in ((_REFUSE, refused), (_REVIEW, review)):
            for flag, (pattern, reason) in rules.items():
                if re.search(pattern, text):
                    hits[flag] = reason
        volts.extend(_voltages(text))
        amps.extend(_currents(text))
    for value, ac, above in volts:
        limit = 30 if ac else 60
        if abs(value) > limit or (above and abs(value) == limit):
            refused["high_voltage"] = "Keep supplies at or below 60 V DC and 30 V AC RMS."
        elif abs(value) > 24 or (above and abs(value) == 24):
            review["voltage"] = "Have an engineer review isolation and spacing above 24 V."
    if any(value > 5 or (above and value == 5) for value, above in amps):
        review["current"] = "Have an engineer review conductors, heating and protection above 5 A."
    hits = {**refused, **review}
    return dict(status="refused" if refused else "review_required" if review else "ok",
                flags=list(hits), warnings=list(hits.values()), disclaimer=DISCLAIMER)


def validate_board_spec(spec):
    """Raise ValueError on an invalid or unsafe spec. Return the valid input unchanged."""
    _check(spec, BOARD_SPEC_SCHEMA, "spec")
    _geometry(spec["board"])
    rails = {r["name"]: r["voltage_v"] for r in spec["rails"]}
    _require(len(rails) == len(spec["rails"]) and rails.get("GND") == 0, "Expected unique rails and GND at 0 V")
    _require(len({b["id"] for b in spec["blocks"]}) == len(spec["blocks"]), "Duplicate block ID")
    expected = _safety(spec)
    safety = spec["safety"]
    _require(safety["status"] == expected["status"] and safety["flags"] == expected["flags"]
             and safety["warnings"] in (expected["warnings"], expected["warnings"] + [FALLBACK]),
             "Safety assessment does not match the brief and rails")
    if safety["status"] == "refused":
        _require(not spec["blocks"] and len(rails) == 1, "Refused designs may only retain GND")
    # The ledger's value can hold any JSON type, including a complete hole pattern.
    try:
        json.dumps(spec, allow_nan=False)
    except TypeError as error:
        raise ValueError("Expected JSON data") from error
    return spec


def _forget(spec, field):
    spec["assumptions"] = [a for a in spec["assumptions"] if a["field"] != field]


def _assume(spec, field, value, reason):
    _forget(spec, field)
    spec["assumptions"].append(dict(field=field, value=deepcopy(value), reason=reason))


_UNIT = r'(?:mm|millimet(?:er|re)s?|inches|inch|in\b|")'
_SIZE = re.compile(rf"(-?{_NUMBER})\s*({_UNIT})?\s*(?:x|by)\s*(-?{_NUMBER})\s*({_UNIT})?")


def _mm(number, unit):
    return round(float(number) * (25.4 if unit and not unit.startswith("m") else 1), 9)


def _dimensions(text):
    values = {}
    size = _SIZE.search(text)
    if size:
        values.update(width_mm=_mm(size[1], size[2] or size[4]),
                      height_mm=_mm(size[3], size[4] or size[2]))
    layers = re.search(rf"(-?{_NUMBER})\s*-?\s*layers?\b", text)
    if layers:
        _require(layers[1] in ("2", "4"), "Choose a 2-layer or 4-layer board")
        values["layers"] = int(layers[1])
    for field, label in (("width_mm", "width"), ("height_mm", "height"),
                         ("thickness_mm", "thickness"), ("corner_radius_mm", "corner radius")):
        match = re.search(rf"\b{label}(?: to| of| is|:)?\s*(-?{_NUMBER})\s*({_UNIT})", text)
        if match:
            values[field] = _mm(*match.groups())
    thick = re.search(rf"(-?{_NUMBER})\s*({_UNIT})\s*thick", text)
    if thick:
        values["thickness_mm"] = _mm(*thick.groups())
    return values


def _relative_dimensions(spec, text):
    board = spec["board"]
    for m in re.finditer(rf"({_NUMBER})\s*({_UNIT})\s*(narrower|wider|taller|shorter)", text):
        field = "width_mm" if m[3] in ("narrower", "wider") else "height_mm"
        sign = -1 if m[3] in ("narrower", "shorter") else 1
        old = board[field]
        board[field] = round(old + sign * _mm(m[1], m[2]), 9)
        _require(board[field] > 0, f"Board {field[:-3]} must stay positive. Start from {old:g} mm and reduce it by less.")
        if any(a["field"] == "board." + field for a in spec["assumptions"]):
            _assume(spec, "board." + field, board[field], f"Relative edit used the provisional {old} mm dimension.")


def _mounting(spec, count, drill, pad, reason):
    _require(1 <= count <= 4, "Specify one to four corner holes")
    board = spec["board"]
    inset = max(4, board["corner_radius_mm"], pad / 2 + 1)
    right, bottom = board["width_mm"] - inset, board["height_mm"] - inset
    _require(right >= inset and bottom >= inset, "Board too small for corner holes")
    corners = [(inset, inset), (right, bottom), (right, inset), (inset, bottom)]
    board["mounting_holes"] = [dict(x_mm=round(x, 9), y_mm=round(y, 9), drill_mm=drill, pad_mm=pad)
                               for x, y in corners[:count]]
    _assume(spec, "board.mounting_holes", board["mounting_holes"], reason)


def _board(spec, text, initial):
    board = spec["board"]
    if initial:
        for key, value in board.items():
            _assume(spec, "board." + key, value, "Provisional board default. Confirm the mechanical drawing.")
    before = (board["width_mm"], board["height_mm"], board["corner_radius_mm"])
    values = _dimensions(text)
    board.update(values)
    for key in values:
        _forget(spec, "board." + key)
    _relative_dimensions(spec, text)
    resized = before != (board["width_mm"], board["height_mm"], board["corner_radius_mm"])
    holes = board["mounting_holes"]
    if re.search(r"\b(?:no|remove|without)\s+(?:all\s+)?(?:mounting\s+)?holes?\b", text):
        board["mounting_holes"] = []
        _forget(spec, "board.mounting_holes")
    elif re.search(r"\bmounting[ -]holes?\b|(?:\b|(?<=x))m(?:2\.5|3)\b", text):
        size = re.search(r"(?:\b|(?<=x))m(\d+(?:\.\d+)?)\b", text)
        count = re.search(r"(?<![\w.])(\d+|one|two|three|four)\s*x?\s*(?:mounting[ -]holes?|m\d)", text)
        thread = size[1] if size else "3"
        _require(thread in ("2.5", "3"), "Use M2.5 or M3 mounting holes")
        drill, pad = (2.7, 5) if thread == "2.5" else (3.2, 6)
        words = {"one": 1, "two": 2, "three": 3, "four": 4}
        number = int(words.get(count[1], count[1])) if count else 4
        _mounting(spec, number, drill, pad,
                  f"Provisional M{thread} clearance drill, pad and corner positions. Confirm size and count.")
    elif holes and resized and any(a["field"] == "board.mounting_holes" for a in spec["assumptions"]):
        _mounting(spec, len(holes), holes[0]["drill_mm"], holes[0]["pad_mm"],
                  "Kept the inferred corner pattern on the resized board.")


def _parameters(kind, text):
    params = {}
    if kind == "led_indicator":
        values = re.findall(rf"\b({_NUMBER})\s*(k?)\s*(?:ohms?|ω|(?=resistors?\b))", text)
        if values:
            ohms = {float(value) * (1000 if prefix else 1) for value, prefix in values}
            _require(len(ohms) == 1, "Specify one resistance for the LED indicator.")
            params["resistance_ohm"] = ohms.pop()
    elif kind == "rc_filter":
        match = re.search(rf"({_NUMBER})\s*([km]?)hz\b", text)
        if match:
            params["cutoff_hz"] = float(match[1]) * {"": 1, "k": 1000, "m": 1000000}[match[2]]
        response = re.search(r"\b(low|high)[ -]?pass", text)
        if response:
            params["response"] = response[1] + "_pass"
    elif kind == "opamp_stage":
        gain = re.search(rf"\bgain\s*(?:of|=|:)?\s*({_NUMBER})", text)
        if re.search(r"\b(?:unity[ -]gain|voltage follower)\b", text):
            params["gain"] = 1.0
        elif gain:
            params["gain"] = float(gain[1])
    elif kind == "header_gpio":
        pins = re.search(r"\b(\d+)[ -]?pins?\b", text)
        if pins:
            params["pins"] = int(pins[1])
    elif kind == "mcu_breakout":
        family = re.search(r"\b(esp32|rp2040|stm32)", text)
        if family:
            params["family"] = family[1].upper()
    elif kind == "button_reset":
        params["buttons"] = [key for key in ("reset", "boot") if re.search(rf"\b{key}\b", text)]
    return params


def _blocks(spec, text, initial):
    # Use the next named block as the boundary for trailing placement instructions.
    matches = sorted((m.start(), m.end(), kind) for kind, pattern in _KINDS.items()
                     if (m := re.search(rf"\b(?:{pattern})\b", text)))
    existing = {b["kind"]: b for b in spec["blocks"]}
    move = re.search(r"\b(move|put|place)\b", text)
    for i, (_, end, kind) in enumerate(matches):
        stop = matches[i + 1][0] if i + 1 < len(matches) else len(text)
        edge = re.search(r"\b(left|right|top|bottom|interior)\b", text[end:stop])
        block = existing.get(kind)
        if block is None:
            if move and not initial and "add" not in text:
                raise ValueError(f"Cannot move absent block {kind}")
            default = {"usb_c_power": "left", "barrel_jack": "left", "screw_terminal": "right",
                       "i2c_qwiic": "right", "header_gpio": "right"}.get(kind, "interior")
            block = dict(id=kind, kind=kind, edge=default, params={})
            spec["blocks"].append(block)
            if not edge:
                _assume(spec, f"blocks.{kind}.edge", default, "Provisional placement for this function.")
        if edge:
            block["edge"] = edge[1]
            _forget(spec, f"blocks.{block['id']}.edge")
        for key, value in _parameters(kind, text).items():
            block["params"][key] = value
            _forget(spec, f"blocks.{block['id']}.params.{key}")

    if initial and re.search(r"\b(?:two|dual|2) (?:status )?leds?\b", text):
        led = next(b for b in spec["blocks"] if b["kind"] == "led_indicator")
        spec["blocks"].append(dict(deepcopy(led), id="led_indicator_2"))


def _add_rail(spec, name, voltage, current):
    rail = dict(name=name, voltage_v=voltage, max_current_a=current)
    spec["rails"].append(rail)
    if not current:
        _assume(spec, f"rails.{name}.max_current_a", 0, "Zero means no current rating was supplied.")
    return rail


def _rails(spec, text, initial):
    volts = [v for v, _, _ in _voltages(text)]
    currents = [a for a, _ in _currents(text)]
    if initial:
        _add_rail(spec, "GND", 0, 0)
        _assume(spec, "rails.GND.voltage_v", 0, "Common reference for all rails.")
        # A voltage qualifying the regulator names its output, not the jack.
        if len(volts) == 1 and re.match(r"\s*(?:ldo|low[ -]dropout|linear regulator)\b",
                                        text[_VOLT.search(text).end():]):
            volts.insert(0, 5)
            _assume(spec, "rails.VIN.voltage_v", 5, "Provisional supply for the stated LDO output.")
        if not volts:
            volts = [5]
            _assume(spec, "rails.VIN.voltage_v", 5, "Provisional low-voltage supply. Confirm before use.")
        for i, voltage in enumerate(volts):
            name = "VIN" if i == 0 else "VOUT" if i == 1 else f"VOUT{i}"
            current = 0
            if len(currents) == len(volts):
                current = currents[i]
            elif currents and i == len(volts) - 1:
                current = currents[-1]
            _add_rail(spec, name, voltage, current)
            _assume(spec, f"rails.{name}.name", name, "First voltage is input. Later voltages are outputs.")
            if current:
                _assume(spec, f"rails.{name}.max_current_a", current,
                        "Matched currents in rail order or used the last current for the final output.")
    else:
        if not (volts or currents):
            return
        by_name = {rail["name"]: rail for rail in spec["rails"]}
        name = "VIN" if re.search(r"\b(?:input|vin)\b", text) else "VOUT"
        if name not in by_name and not volts:
            name = "VIN"
        rail = by_name.get(name)
        if volts:
            if rail is None:
                rail = _add_rail(spec, name, volts[-1], 0)
            rail["voltage_v"] = volts[-1]
            _forget(spec, f"rails.{name}.voltage_v")
        if currents:
            _require(rail is not None, "Specify a supply voltage before changing its current")
            rail["max_current_a"] = currents[-1]
            _assume(spec, f"rails.{name}.max_current_a", currents[-1],
                    "Assigned the stated current to the selected supply or final output.")


def _questions(spec):
    questions = []
    inferred = {a["field"] for a in spec["assumptions"]}
    if {"board.width_mm", "board.height_mm"} & inferred:
        questions.append("What board width and height fit the enclosure?")
    if "board.layers" in inferred:
        questions.append("Should the board have two or four layers?")
    if "rails.VIN.voltage_v" in inferred:
        questions.append("What is the input supply voltage?")
    if not any(r["max_current_a"] for r in spec["rails"]):
        questions.append("What maximum current must the supply deliver?")
    if not spec["blocks"]:
        questions.append("Which functions or connectors should the board include?")
    if (any(b["kind"] in ("ldo_regulator", "buck_regulator") for b in spec["blocks"])
            and not any(r["name"] == "VOUT" for r in spec["rails"])):
        questions.append("What output voltage should the regulator supply?")
    for block in spec["blocks"]:
        missing = [key for key in _PARAMS.get(block["kind"], {}) if key not in block["params"]]
        if missing:
            fields = " and ".join(missing).replace("_", " ")
            questions.append(f"What {fields} should the {block['kind'].replace('_', ' ')} use?")
    return questions


def _compile(spec, text, initial):
    previous = spec["safety"].get("warnings", [])
    spec["safety"] = _safety(spec)
    if spec["safety"]["status"] == "refused":
        spec["blocks"] = []
        spec["rails"] = []
        spec["assumptions"] = [a for a in spec["assumptions"] if not a["field"].startswith(("rails.", "blocks."))]
        _add_rail(spec, "GND", 0, 0)
        _assume(spec, "rails.GND.voltage_v", 0, "Only the ground reference remains after refusal.")
        if initial:
            _board(spec, "", True)
        spec["clarifying_questions"] = []
    else:
        _board(spec, text, initial)
        _blocks(spec, text, initial)
        _rails(spec, text, initial)
        spec["clarifying_questions"] = _questions(spec)
    if FALLBACK in previous:
        spec["safety"]["warnings"].append(FALLBACK)


def _unique(pairs):
    result = dict(pairs)
    _require(len(result) == len(pairs), "Duplicate JSON key")
    return result


def _enrich(spec, adapter):
    """The host supplies a trusted offline callable. Treat its entire reply as untrusted data."""
    reply = adapter(spec["prompt"]) if callable(adapter) else adapter.predict(deepcopy(spec))
    if isinstance(reply, (str, bytes)):
        reply = json.loads(reply, object_pairs_hook=_unique)
    _require(type(reply) is dict and reply and reply.keys() <= {"project_name", "board", "blocks"},
             "Unsupported refinement")
    result = deepcopy(spec)
    inferred = {a["field"] for a in spec["assumptions"]}
    reason = "Local adapter suggestion. Confirm before use."
    if "project_name" in reply:
        result["project_name"] = reply["project_name"]
        _assume(result, "project_name", result["project_name"], reason)
    for key, value in sorted(reply.get("board", {}).items()):
        field = "board." + key
        _require(field in inferred and key != "mounting_holes", "Explicit or protected board field")
        result["board"][key] = value
        _assume(result, field, value, reason)
    if "blocks" in reply:
        _check(reply["blocks"], BOARD_SPEC_SCHEMA["properties"]["blocks"], "blocks")
        indexed = {b["id"]: b for b in result["blocks"]}
        seen = set()
        for proposal in reply["blocks"]:
            block = indexed[proposal["id"]]
            _require(block["kind"] == proposal["kind"] and block["id"] not in seen, "Changed block identity")
            seen.add(block["id"])
            field = f"blocks.{block['id']}.edge"
            if proposal["edge"] != block["edge"]:
                _require(field in inferred, "Explicit placement")
                block["edge"] = proposal["edge"]
                _assume(result, field, block["edge"], reason)
            for key, value in sorted(proposal["params"].items()):
                _require(key not in block["params"] or block["params"][key] == value, "Explicit parameter")
                if key not in block["params"]:
                    block["params"][key] = value
                    _assume(result, f"blocks.{block['id']}.params.{key}", value, reason)
    result["clarifying_questions"] = _questions(result)
    return validate_board_spec(result)


def compile_prompt_to_spec(prompt, *, llm_adapter=None):
    """Compile offline. No model is loaded or discovered by this module."""
    text = _normal(prompt)
    slug = re.sub("[^a-z0-9]+", "_", text).strip("_")[:64].rstrip("_") or "board"
    spec = dict(schema_version=SCHEMA_VERSION, prompt=prompt, project_name=slug,
                board=dict(width_mm=50, height_mm=35, layers=2, thickness_mm=1.6,
                           corner_radius_mm=0, mounting_holes=[]),
                safety={}, rails=[], blocks=[], assumptions=[], clarifying_questions=[], edits_applied=[])
    _assume(spec, "project_name", slug, "Derived a project name from the prompt.")
    _compile(spec, text, True)
    validate_board_spec(spec)
    if llm_adapter is not None and spec["safety"]["status"] != "refused":
        try:
            return _enrich(spec, llm_adapter)
        except Exception:
            # Optional local runtimes have their own exception types. Do not expose model output.
            spec["safety"]["warnings"].append(FALLBACK)
    return spec


def apply_prompt_edit(spec, edit_prompt):
    """Apply one edit to a private copy. A refused history cannot be cleared by another edit."""
    result = deepcopy(validate_board_spec(spec))
    text = _normal(edit_prompt)
    result["edits_applied"].append(edit_prompt)
    _compile(result, text, False)
    if result["safety"]["status"] != "refused" and all(
            result[key] == spec[key] for key in ("board", "blocks", "rails", "assumptions", "safety")):
        result["clarifying_questions"].append("No change detected. Which dimension, rail or block should change?")
    return validate_board_spec(result)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--prompt", help="Initial board brief")
    source.add_argument("--list-templates", action="store_true", help="Show starter prompts")
    parser.add_argument("--edit", action="append", default=[], help="Apply an edit, in order. Repeat as needed.")
    parser.add_argument("--out", type=Path, help="Write JSON here instead of stdout")
    args = parser.parse_args(argv)
    if args.list_templates and args.edit:
        parser.error("--edit requires --prompt")
    try:
        result = STARTER_TEMPLATES if args.list_templates else compile_prompt_to_spec(args.prompt)
        for edit in args.edit:
            result = apply_prompt_edit(result, edit)
        data = (json.dumps(result, sort_keys=True, indent=2, allow_nan=False) + "\n").encode()
        if args.out:
            args.out.write_bytes(data)
        else:
            sys.stdout.buffer.write(data)
    except (OSError, ValueError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
