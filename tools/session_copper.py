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

_ORDER = {"wire": 0, "via": 1, "shape": 2}  # tracks before vias in a result
_DRILL = re.compile(r"_([0-9]+(?:\.[0-9]+)?):([0-9]+(?:\.[0-9]+)?)_um$")
_END = " \t\r\n\f\v()"  # what ends a bare token
_BARE = re.compile(r"[^ \t\r\n\f\v()]*")
_SPACE = re.compile(r"[ \t\r\n\f\v]*")
_RESOLUTION = re.compile(r"\(resolution\s+(\S+)\s+([0-9.]+)\s*\)")


def _pin_close(text, at):
    """The index of the quote that closes a quoted pin id opened at `at`, or -1 when the quote
    at `at` is an ordinary character: the id must close on the same line and end the token."""
    close = text.find('"', at + 1)
    if close < 0 or text.find("\n", at + 1, close) >= 0:
        return -1
    return close if close + 1 >= len(text) or text[close + 1] in _END else -1


def _tokens(text):
    """Yield (kind, start, end, value) for every token of a Specctra text: kind is "(", ")",
    "atom" (a bare token) or "string" (one written with a quoted part; its value has the quotes
    dropped). The same reading as src/sexpr.cpp, so that this file and the router agree on where
    a string starts and ends:

    * a quote opens a string at the start of a token, and the string may span lines;
    * a pin reference with a quoted id is one token, its ids joined by their hyphen: `"TA-101"-1`,
      `P1-"A-1"`, `"R 7"-"A-1"` (a closing quote followed by a hyphen; an opening quote that
      follows a hyphen and closes on the same line at the end of the token);
    * any other quote inside a bare token is an ordinary character: KiCad writes the part
      reference Q"1 bare, as `Q"1-2`, and it must not open a string;
    * the one character after `(string_quote` is that header's value, not the start of a string.
      The quote character itself is always '"' here: KiCad writes no other.

    Raises ValueError for a string that never closes."""
    i, n = 0, len(text)
    opened, header = False, False  # the last token was "("; the last two were "(" and string_quote
    while True:
        i = _SPACE.match(text, i).end()
        if i >= n:
            return
        c = text[i]
        if c in "()":
            yield c, i, i + 1, c
            opened, header = c == "(", False
            i += 1
            continue
        start = i
        if header:  # (string_quote X): X is one raw character, usually the quote itself
            yield "atom", i, i + 1, c
            opened, header = False, False
            i += 1
            continue
        if c == '"':
            close = text.find('"', i + 1)
            if close < 0:
                raise ValueError("a quoted string never closes")
            value, i = text[i + 1:close], close + 1
            if i < n and text[i] == "-":  # "REF"-PIN and "REF"-"PIN"
                i += 1
                close = _pin_close(text, i) if i < n and text[i] == '"' else -1
                if close >= 0:
                    value, i = value + "-" + text[i + 1:close], close + 1
                else:
                    end = _BARE.match(text, i).end()
                    value, i = value + "-" + text[i:end], end
            yield "string", start, i, value
            opened, header = False, False
            continue
        end = _BARE.match(text, i).end()
        kind, value = "atom", None
        at = text.find('-"', start, end)
        while at >= 0:  # REF-"PIN"
            close = _pin_close(text, at + 1)
            if close >= 0:
                kind, value, end = "string", text[start:at + 1] + text[at + 2:close], close + 1
                break
            at = text.find('-"', at + 1, end)
        if value is None:
            value = text[start:end]
        yield kind, start, end, value
        header = opened and kind == "atom" and value == "string_quote"
        opened = False
        i = end


def tree(text):
    """A Specctra text as nested lists of strings, read as _tokens() reads it. A quoted token
    loses its quotes and keeps its spaces and parentheses; a pin reference with a quoted id is
    one string ("TA-101-1"). Raises ValueError on unbalanced parentheses and on a string that
    never closes."""
    stack, here = [], []
    for kind, _, _, value in _tokens(text):
        if kind == "(":
            stack.append(here)
            here = []
        elif kind == ")":
            if not stack:
                raise ValueError("unbalanced ')'")
            done, here = here, stack.pop()
            here.append(done)
        else:
            here.append(value)
    if stack:
        raise ValueError("unbalanced '('")
    return here


def _lists(text):
    """[(index, word, close)] for every list of a Specctra text, in the order they open: where
    its "(" is, the bare word that follows it directly ("" when none does), and the index just
    past its ")" (None for a list that never closes). Parentheses and words inside a quoted
    string are not seen: a net called "Net-(wiring 1)" opens nothing."""
    out, stack, last_open = [], [], None
    for kind, start, end, value in _tokens(text):
        if kind == "(":
            stack.append(len(out))
            out.append([start, "", None])
            last_open = start
            continue
        if kind == ")":
            if stack:
                out[stack.pop()][2] = end
        elif kind == "atom" and last_open is not None and start == last_open + 1:
            out[-1][1] = value
        last_open = None
    return out


def section(text, name):
    """The text of the last `(name ...)` list in `text` that is not inside a quoted string,
    parentheses balanced, or "" when there is none. A net called "Net-(wiring 1)" or
    "x (network_out y)" is a string, not a section, and neither the lone quote of the DSN's
    parser header, (string_quote "), nor the quote in a part called Q"1 opens one."""
    found = [(start, close) for start, word, close in _lists(text) if word == name]
    if not found:
        return ""
    start, close = found[-1]
    if close is None:
        raise ValueError("the (%s section never closes" % name)
    return text[start:close]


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
    for i, word, _ in _lists(text):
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


def _wire(node, scale, canonicalize=True):
    """A (wire ...) list as a comparable item in session units: its path with the direction
    made canonical (when canonicalize is True) or in original session order, or the raw list
    for a shape that is not a path."""
    shape = node[1] if len(node) > 1 and isinstance(node[1], list) else None
    if shape and shape[0] in ("path", "polyline_path") and len(shape) >= 7 and len(shape) % 2 == 1 \
            and not any(isinstance(t, list) for t in shape):
        nums = [_llround(float(c) * scale) for c in shape[3:]]
        pts = tuple(zip(nums[0::2], nums[1::2]))
        return ("wire", shape[1], _llround(float(shape[2]) * scale), min(pts, pts[::-1]) if canonicalize else pts)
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


def session_items(ses_text, canonicalize=True):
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
                items.append(_wire(c, 1.0, canonicalize=canonicalize) if c[0] == "wire" else _via(c, 1.0))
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


def _canonical_item(item):
    """Order-independent key for a wire/via/shape item (matches _wire(..., canonicalize=True))."""
    if item[0] == "wire":
        pts = item[3]
        return ("wire", item[1], item[2], min(pts, pts[::-1]))
    return item


def _segment_key(board_item):
    """Order-independent key for one KiCad 2-point track segment (or None for a via)."""
    if board_item["kind"] != "track":
        return None
    a, b = tuple(board_item["start"]), tuple(board_item["end"])
    return (board_item["layer"], board_item["width"], min((a, b), (b, a)))


def changes(dsn_text, ses_text):
    """What the session adds to and removes from the DSN's board:
    {"add": [item], "remove": [item], "kept": N, "skipped": [text]}.

    An item is {"kind": "track", "net", "layer", "width", "start": [x, y], "end": [x, y]} or
    {"kind": "via", "net", "pos": [x, y], "padstack", "diameter", "drill", "layers"}, in nm with
    KiCad's Y. "kept" counts the DSN's wires and vias the session repeats (plus surviving
    segments of a trimmed polyline), and those it cannot repeat (no net, or a net the DSN's
    network does not list), which are never removed. "skipped" names what could not be turned into
    a track: a wire that is not a path."""
    unit, value = resolution(ses_text)
    dsn_unit, dsn_value = resolution(dsn_text)
    if (unit, value) != (dsn_unit, dsn_value):
        raise ValueError("the session's resolution (%s %g) is not the DSN's (%s %g)" % (unit, value, dsn_unit, dsn_value))
    nm = UNIT_NM[unit] / value

    def to_nm(v):
        return round(v * nm)

    before = dsn_items(dsn_text)
    # Read session wires without reversing endpoint order so newly created tracks keep the
    # orientation written in the .ses (matching KiCad ImportSpecctraSES), while still comparing
    # against DSN wiring canonically.
    after_raw, padstacks = session_items(ses_text, canonicalize=False)
    nets = dsn_nets(dsn_text)
    result = {"add": [], "remove": [], "kept": 0, "skipped": []}
    for net in sorted(set(before) | set(after_raw)):
        old = collections.Counter(before.get(net, []))
        raw_by_canon = {}
        new = collections.Counter()
        for raw_item in after_raw.get(net, []):
            citem = _canonical_item(raw_item)
            new[citem] += 1
            raw_by_canon.setdefault(citem, []).append(raw_item)
        result["kept"] += sum((old & new).values())
        if net not in nets:
            # Copper with no net, or a net the network does not list: the router keeps it as an
            # obstacle but its session cannot repeat it, so its absence there removes nothing.
            result["kept"] += sum((old - new).values())
            old = new & old
        net_add = []
        for citem in sorted((new - old).elements(), key=lambda i: (_ORDER[i[0]], repr(i))):
            raw_item = raw_by_canon[citem].pop(0)
            if raw_item[0] == "shape":
                result["skipped"].append("add: a wire of net %s that is not a path: %s" % (net, raw_item[1][:80]))
                continue
            net_add.extend(_board_items(net, raw_item, to_nm, padstacks))
        net_remove = []
        for citem in sorted((old - new).elements(), key=lambda i: (_ORDER[i[0]], repr(i))):
            if citem[0] == "shape":
                result["skipped"].append("remove: a wire of net %s that is not a path: %s" % (net, citem[1][:80]))
                continue
            net_remove.extend(_board_items(net, citem, to_nm, padstacks))
        # KiCad stores 2-point tracks, not polylines: when --drop-dangling trims a segment off a
        # multi-segment DSN polyline, cancel surviving segments that appear in both add and remove
        # so unchanged tracks stay untouched on the board with their original UUID and orientation.
        add_segs = collections.Counter(k for t in net_add if (k := _segment_key(t)) is not None)
        rem_segs = collections.Counter(k for t in net_remove if (k := _segment_key(t)) is not None)
        common = add_segs & rem_segs
        if common:
            result["kept"] += sum(common.values())
            drop_add = collections.Counter(common)
            filtered_add = []
            for item in net_add:
                k = _segment_key(item)
                if k is not None and drop_add[k] > 0:
                    drop_add[k] -= 1
                    continue
                filtered_add.append(item)
            net_add = filtered_add
            drop_rem = collections.Counter(common)
            filtered_rem = []
            for item in net_remove:
                k = _segment_key(item)
                if k is not None and drop_rem[k] > 0:
                    drop_rem[k] -= 1
                    continue
                filtered_rem.append(item)
            net_remove = filtered_rem
        result["add"].extend(net_add)
        result["remove"].extend(net_remove)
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
