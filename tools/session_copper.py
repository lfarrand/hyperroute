#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""What a Specctra session changes on the board its DSN was exported from, read without KiCad.

hyperroute repeats the DSN's wiring in its session, number for number, except the copper it
removed (--drop-dangling, --reroute-nets), and adds what it routed. So the difference between
the session's wires and vias and the DSN's wiring is exactly what has to be created on the
board and what has to be deleted from it. The KiCad IPC plugin applies that difference to the
open board as one commit; nothing here imports pcbnew.

  python3 tools/session_copper.py BOARD.dsn BOARD.ses     print the difference as JSON

Lengths in the result are KiCad's: nanometres, Y down (a DSN's Y axis points up).
"""
import collections
import json
import math
import re
import sys

# Nanometres in one of a Specctra file's length units.
UNIT_NM = {"um": 1000.0, "mm": 1000000.0, "mil": 25400.0, "inch": 25400000.0}

_TOKEN = re.compile(r'\(|\)|"[^"]*"|[^\s()"]+')
_ORDER = {"wire": 0, "via": 1, "shape": 2}  # tracks before vias in a result
_DRILL = re.compile(r"_([0-9]+(?:\.[0-9]+)?):([0-9]+(?:\.[0-9]+)?)_um$")


def tree(text):
    """A Specctra text as nested lists of strings. A quoted token loses its quotes and keeps
    its spaces and parentheses. Raises ValueError on unbalanced parentheses."""
    stack, here = [], []
    for tok in _TOKEN.findall(text):
        if tok == "(":
            stack.append(here)
            here = []
        elif tok == ")":
            if not stack:
                raise ValueError("unbalanced ')'")
            done, here = here, stack.pop()
            here.append(done)
        else:
            here.append(tok[1:-1] if tok.startswith('"') else tok)
    if stack:
        raise ValueError("unbalanced '('")
    return here


def _structure(text):
    """Yield (index, word) for every list opening "(word" in a Specctra text that is not inside
    a quoted string. The quote character is '"'; the lone quote of KiCad's parser header,
    (string_quote "), is read as the header's value, not as the start of a string."""
    i, n, quoted = 0, len(text), False
    while i < n:
        c = text[i]
        if quoted:
            if c == '"':
                quoted = False
            i += 1
        elif c == '"':
            quoted = True
            i += 1
        elif c == "(":
            m = _WORD.match(text, i + 1)
            word = m.group(0) if m else ""
            if word == "string_quote":
                close = text.find(")", m.end())  # its value is one character, the quote itself
                i = n if close < 0 else close + 1
                continue
            yield i, word
            i += 1
        else:
            i += 1


_WORD = re.compile(r'[^\s()"]+')
_RESOLUTION = re.compile(r"\(resolution\s+(\S+)\s+([0-9.]+)\s*\)")


def section(text, name):
    """The text of the last `(name ...)` list in `text` that is not inside a quoted string,
    parentheses balanced, or "" when there is none. A net called "Net-(wiring 1)" or
    "x (network_out y)" is a string, not a section. Reading one section keeps the DSN's parser
    header, with its lone quote character in (string_quote "), away from the tokeniser."""
    starts = [i for i, word in _structure(text) if word == name]
    if not starts:
        return ""
    depth, quoted = 0, False
    for i in range(starts[-1], len(text)):
        c = text[i]
        if c == '"':
            quoted = not quoted
        elif quoted:
            continue
        elif c == "(":
            depth += 1
        elif c == ")":
            depth -= 1
            if depth == 0:
                return text[starts[-1]:i + 1]
    raise ValueError("the (%s section never closes" % name)


def _llround(v):
    """v to the nearest integer, halves away from zero: std::llround, as src/ses_writer.cpp
    writes every session number. Python's round() takes halves to even."""
    return int(math.floor(v + 0.5)) if v >= 0 else -int(math.floor(-v + 0.5))


def resolution(text):
    """(unit, value) of the first (resolution UNIT VALUE) in a Specctra text that is not inside
    a quoted string. A session's coordinates are integers of 1/VALUE of the unit; a KiCad DSN
    writes the unit itself, with decimals. Both files carry the board's file name as a quoted
    identifier, so a board called "x (resolution um 1).kicad_pcb" must not set the scale.
    Raises ValueError when there is none or the unit is unknown."""
    m = None
    for i, word in _structure(text):
        if word == "resolution":
            m = _RESOLUTION.match(text, i)
            break
    if not m:
        raise ValueError("no (resolution UNIT VALUE)")
    if m.group(1) not in UNIT_NM or float(m.group(2)) <= 0:
        raise ValueError("unknown resolution: %s %s" % (m.group(1), m.group(2)))
    return m.group(1), float(m.group(2))


def _child(node, name):
    for c in node:
        if isinstance(c, list) and c and c[0] == name:
            return c
    return None


def _wire(node, scale):
    """A (wire ...) list as a comparable item in session units: its path with the direction
    made canonical, or the raw list for a shape that is not a path."""
    shape = node[1] if len(node) > 1 and isinstance(node[1], list) else None
    if shape and shape[0] in ("path", "polyline_path") and len(shape) >= 7 and len(shape) % 2 == 1 \
            and not any(isinstance(t, list) for t in shape):
        nums = [_llround(float(c) * scale) for c in shape[3:]]
        pts = tuple(zip(nums[0::2], nums[1::2]))
        return ("wire", shape[1], _llround(float(shape[2]) * scale), min(pts, pts[::-1]))
    return ("shape", json.dumps(shape, sort_keys=True))


def _via(node, scale):
    return ("via", node[1], _llround(float(node[2]) * scale), _llround(float(node[3]) * scale))


def dsn_nets(dsn_text):
    """The names of the nets in a DSN's (network ...): the only nets a session repeats."""
    network = section(dsn_text, "network")
    return {node[1] for node in (tree(network)[0][1:] if network else [])
            if isinstance(node, list) and node and node[0] == "net" and len(node) > 1}


def dsn_items(dsn_text):
    """{net: [item]} of a DSN's (wiring ...), in the session's units."""
    _, value = resolution(dsn_text)
    out = {}
    wiring = section(dsn_text, "wiring")
    for node in tree(wiring)[0][1:] if wiring else []:
        if not isinstance(node, list) or node[0] not in ("wire", "via"):
            continue
        net = _child(node, "net")
        name = net[1] if net and len(net) > 1 else ""
        out.setdefault(name, []).append(_wire(node, value) if node[0] == "wire" else _via(node, value))
    return out


def session_items(ses_text):
    """({net: [item]}, {padstack: (diameter, [layers])}) of a session, in its own units."""
    out, padstacks = {}, {}
    lib = section(ses_text, "library_out")
    for node in tree(lib)[0][1:] if lib else []:
        if isinstance(node, list) and node[0] == "padstack" and len(node) > 1:
            circles = [c[1] for c in node[2:] if isinstance(c, list) and c[0] == "shape" and len(c) > 1
                       and isinstance(c[1], list) and c[1][0] == "circle" and len(c[1]) >= 3]
            if circles:
                padstacks[node[1]] = (max(round(float(c[2])) for c in circles), [c[1] for c in circles])
    net_out = section(ses_text, "network_out")
    for node in tree(net_out)[0][1:] if net_out else []:
        if not isinstance(node, list) or node[0] != "net" or len(node) < 2:
            continue
        items = out.setdefault(node[1], [])
        for c in node[2:]:
            if isinstance(c, list) and c[0] in ("wire", "via"):
                items.append(_wire(c, 1.0) if c[0] == "wire" else _via(c, 1.0))
    return out, padstacks


def drill_nm(padstack):
    """The drill a KiCad via padstack name gives ("Via[0-1]_600:300_um" is 300 um), in nm, or
    None when the name does not follow that form."""
    m = _DRILL.search(padstack)
    return round(float(m.group(2)) * 1000) if m else None


def _board_items(net, item, to_nm, padstacks):
    """KiCad-side descriptions of one item: a track per path segment, or a via."""
    if item[0] == "wire":
        pts = [(to_nm(x), -to_nm(y)) for x, y in item[3]]
        return [{"kind": "track", "net": net, "layer": item[1], "width": to_nm(item[2]), "start": list(a), "end": list(b)}
                for a, b in zip(pts, pts[1:]) if a != b]
    diameter, layers = padstacks.get(item[1], (None, []))
    return [{"kind": "via", "net": net, "pos": [to_nm(item[2]), -to_nm(item[3])], "padstack": item[1],
             "diameter": None if diameter is None else to_nm(diameter), "drill": drill_nm(item[1]),
             "layers": list(layers)}]


def changes(dsn_text, ses_text):
    """What the session adds to and removes from the DSN's board:
    {"add": [item], "remove": [item], "kept": N, "skipped": [text]}.

    An item is {"kind": "track", "net", "layer", "width", "start": [x, y], "end": [x, y]} or
    {"kind": "via", "net", "pos": [x, y], "padstack", "diameter", "drill", "layers"}, in nm with
    KiCad's Y. "kept" counts the DSN's wires and vias the session repeats, and those it cannot
    repeat (no net, or a net the DSN's network does not list), which are never removed. "skipped" names
    what could not be turned into a track: a wire that is not a path."""
    unit, value = resolution(ses_text)
    dsn_unit, dsn_value = resolution(dsn_text)
    if (unit, value) != (dsn_unit, dsn_value):
        raise ValueError("the session's resolution (%s %g) is not the DSN's (%s %g)" % (unit, value, dsn_unit, dsn_value))
    nm = UNIT_NM[unit] / value

    def to_nm(v):
        return round(v * nm)

    before = dsn_items(dsn_text)
    after, padstacks = session_items(ses_text)
    nets = dsn_nets(dsn_text)
    result = {"add": [], "remove": [], "kept": 0, "skipped": []}
    for net in sorted(set(before) | set(after)):
        old = collections.Counter(before.get(net, []))
        new = collections.Counter(after.get(net, []))
        result["kept"] += sum((old & new).values())
        if net not in nets:
            # Copper with no net, or a net the network does not list: the router keeps it as an
            # obstacle but its session cannot repeat it, so its absence there removes nothing.
            result["kept"] += sum((old - new).values())
            old = new & old
        for key, side in (("add", new - old), ("remove", old - new)):
            for item in sorted(side.elements(), key=lambda i: (_ORDER[i[0]], repr(i))):
                if item[0] == "shape":
                    result["skipped"].append("%s: a wire of net %s that is not a path: %s" % (key, net, item[1][:80]))
                    continue
                result[key].extend(_board_items(net, item, to_nm, padstacks))
    return result


def main(argv):
    if len(argv) != 2:
        print(__doc__, file=sys.stderr)
        return 64
    with open(argv[0], encoding="utf-8") as f:
        dsn_text = f.read()
    with open(argv[1], encoding="utf-8") as f:
        ses_text = f.read()
    try:
        print(json.dumps(changes(dsn_text, ses_text), indent=1))
    except ValueError as e:
        print("error: %s" % e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
