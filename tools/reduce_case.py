#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Reduce a board that HyperRoute cannot complete to a small case that a user can share.

Usage:
  python3 tools/reduce_case.py BOARD --router build/hyperroute --out DIR [options] [-- ROUTER OPTIONS]

BOARD is a Specctra DSN file or a .kicad_pcb file. The tool routes the board and selects one open
connection (or the error, if the router stops without a result). It replaces all names, then it
removes nets, parts, layers and other objects while the same failure stays. Each trial is a full
route. The result does not depend on --jobs or --threads, unless a trial reaches --trial-timeout.

DIR gets case.dsn, case.json and case.zip, which holds the two files. The case is written from
generated names, numbers and DSN keywords only. The geometry that remains is that of the board.

Exit status: 0 a case was written, 1 no case (no failure, or the failure did not stay), 64 a bad
command line.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import math
import os
from pathlib import Path
import re
import sys
import tempfile
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import kicad_roundtrip as rt  # noqa: E402

SCHEMA = "hyperroute.case.v1"
USAGE_EXIT = 64  # kExitUsage
SPACE = " \t\r\n\f\v"
NUMBER = re.compile(r"[-+]?(?:[0-9]+\.?[0-9]*|\.[0-9]+)(?:[eE][-+]?[0-9]+)?")
UNITS = ("um", "mm", "cm", "mil", "inch")
ALL_LAYERS = ("signal", "power", "pcb")  # reserved layer words of Specctra
SHAPES = ("circle", "rect", "polygon", "path", "polyline_path")
CLEARANCE_TYPES = ("default_smd", "smd_smd", "pad_pad", "smd_pad", "pad_smd", "via_via")
DEFAULT_CLASSES = ("kicad_default", "Default")  # KiCad's own names, which rules can refer to
VIA_SIZE = re.compile(r"_[0-9.]+:[0-9.]+_(?:um|mm|cm|mil|inch)$")  # the router reads the drill here
GRAPHIC = "kr_graphic|"
PAD_RULE = "HR_PAD_V1_"
KEYWORDS = frozenset(UNITS + ALL_LAYERS + SHAPES + CLEARANCE_TYPES + DEFAULT_CLASSES + (
    "pcb", "case", "parser", "string_quote", '"', "space_in_quoted_tokens", "on", "constant", "resolution",
    "unit", "structure", "layer", "type", "boundary", "keepout", "via_keepout", "wire_keepout", "window",
    "rule", "width", "clearance", "plane", "via", "placement", "component", "place", "front", "back",
    "library", "image", "pin", "rotate", "padstack", "shape", "network", "net", "pins", "class", "circuit",
    "use_via", "wiring", "wire", "protect", "fix", "route", "hole", "-"))
GENERATED = re.compile(
    r"[NUICPL][0-9]+|S[0-9]+B?|U[0-9]+-P[0-9]+(?:@[0-9@]*)?|P[0-9]+@[0-9@]*"
    r"|V[0-9]+(?:_[0-9.]+:[0-9.]+_(?:um|mm|cm|mil|inch))?|I[0-9]+B|HR_PAD_V1_[0-9]+"
    r"|kr_graphic\|(?:copper|mask)\|(?:board|U[0-9]+)\|layer(?:\|claim|\|net=[0-9a-f]+)?")
# Router options that name a net or a net class. The tool renames these.
PATTERN_OPTIONS = {"--net-width-um": "net", "--net-clearance-um": "net",
                   "--class-width-um": "class", "--class-clearance-um": "class"}
WORD_OPTIONS = {"--fab-tier": ("standard", "advanced", "hdi")}
OWN_OPTIONS = ("--input", "--output", "--report", "--threads", "--time-limit-s", "--explain-unrouted")


class CaseError(Exception):
    """No case can be made. The message is for the user."""


class Atom(str):
    """A DSN token. `dash` is the place of the hyphen in REF-PIN when quotes show it."""
    dash = None


def _token_pattern(quote):
    q, end = re.escape(quote), "(?=[%s()]|\\Z)" % SPACE
    bare = "(?!%s)" % q
    return re.compile(
        "(?P<paren>[()])"
        "|{q}(?P<text>[^{q}]*){q}(?P<tail>-(?:{q}(?P<pin>[^{q}\\n]*){q}{end}|(?P<bare_pin>[^{s}()]*)))?"
        "|{bare}(?P<ref>[^{s}()]*?)-{q}(?P<quoted_pin>[^{q}\\n]*){q}{end}"
        "|{bare}(?P<word>[^{s}()]+)".format(q=q, s=SPACE, end=end, bare=bare))


def parse_dsn(text):
    """The top-level lists of a DSN text, with the token rules of src/sexpr.cpp."""
    pattern, space = _token_pattern('"'), re.compile("[%s]*" % SPACE)
    stack, cur, pos = [], [], 0
    while True:
        pos = space.match(text, pos).end()
        if pos == len(text):
            break
        if cur == ["string_quote"]:
            cur.append(Atom(text[pos]))
            pattern = _token_pattern(text[pos])
            pos += 1
            continue
        m = pattern.match(text, pos)
        if m is None:
            raise ValueError("unterminated quoted string")
        pos = m.end()
        if m["paren"] == "(":
            stack.append(cur)
            cur = []
        elif m["paren"]:
            if not stack:
                raise ValueError("unbalanced ')'")
            stack[-1].append(cur)
            cur = stack.pop()
        elif m["word"] is not None:
            cur.append(Atom(m["word"]))
        else:
            ref, pin = (m["ref"], m["quoted_pin"]) if m["ref"] is not None else (
                m["text"], (m["pin"] if m["pin"] is not None else m["bare_pin"]) if m["tail"] else None)
            atom = Atom(ref if pin is None else ref + "-" + pin)
            if pin is not None:
                atom.dash = len(ref)
            cur.append(atom)
    if stack:
        raise ValueError("unterminated '('")
    return cur


def children(node, *heads):
    return [c for c in node if isinstance(c, list) and c and c[0] in heads]


def child(node, head):
    return next(iter(children(node, head)), [])


def atoms(node):
    return [a for a in node[1:] if not isinstance(a, list)]


def is_number(text):
    return NUMBER.fullmatch(text) is not None


def numbers(items):
    """The leading numbers of a list, as they are written."""
    out = []
    for item in items:
        if isinstance(item, list) or not is_number(item):
            break
        out.append(str(item))
    return out


def rule_text(node):
    """A (rule ...) with its widths and clearances only; "" when it has none."""
    out = []
    for item in children(node, "width", "clearance"):
        value = numbers(item[1:2])
        kind = child(item, "type")[1:2]
        if not value or (kind and kind[0] not in CLEARANCE_TYPES):
            continue
        out.append("(%s %s%s)" % (item[0], value[0], " (type %s)" % kind[0] if kind else ""))
    return "(rule %s)" % " ".join(out) if out else ""


def name_table(prefix, originals):
    """Generated names in the byte order of the originals: the router sorts by name in places,
    so the order must not change."""
    ordered = sorted(set(originals), key=lambda s: s.encode("utf-8", "surrogateescape"))
    width = len(str(len(ordered)))
    return {name: "%s%0*d" % (prefix, width, i) for i, name in enumerate(ordered, 1)}


def glob_match(pattern, text):
    """`*` and `?` only, in any letter case, as in Board's glob_match."""
    body = "".join(".*" if c == "*" else "." if c == "?" else re.escape(c) for c in pattern)
    return re.fullmatch(body, text, re.IGNORECASE | re.DOTALL) is not None


def class_match(pattern, name):
    """A class pattern matches the whole name or one part of a composite name "A,B"."""
    return any(glob_match(pattern, part) or (part.lower() == "kicad_default" and glob_match(pattern, "Default"))
               for part in [name] + [p for p in name.split(",") if p])


class Design:
    """The parts of a DSN that src/dsn_reader.cpp uses, with a generated name for each name.

    `render(gone)` writes the design without the units in `gone`. A unit is ("net", i),
    ("part", i), ("item", i), ("layer", i) or ("outline", 0). An item is a keepout, a plane, a
    local pad clearance, or existing copper. Removing the outline puts its bounding box in its place."""

    def __init__(self, text, options=()):
        top = parse_dsn(text)
        if len(top) != 1 or not isinstance(top[0], list) or not top[0] or str(top[0][0]).lower() != "pcb":
            raise ValueError("not a Specctra design")
        root = top[0]
        structure, library, network = child(root, "structure"), child(root, "library"), child(root, "network")
        self.units = []
        for head in ("resolution", "unit"):
            node = child(root, head)
            if node:
                if node[1] not in UNITS:
                    raise ValueError("unknown unit")
                self.units.append("(%s)" % " ".join([head, node[1]] + numbers(node[2:3])))
        self.layers = [(str(n[1]), child(n, "type")[1:2] == ["power"]) for n in children(structure, "layer")]
        self.layer_index = {}
        for i, (name, _) in enumerate(self.layers):
            self.layer_index.setdefault(name, i)
        self.outline = [s for b in children(structure, "boundary") for s in map(self._outline_shape, b[1:]) if s]
        self.rule = rule_text(child(structure, "rule"))
        self._read_library(library)
        self._read_parts(child(root, "placement"))
        self._read_nets(network)
        self.vias = [v for v in atoms(child(structure, "via")) if v in self.padstacks]
        self._read_items(root, structure)
        self._name_everything()
        self._read_options(list(options))

    # Reading: keep only what is known, so an unknown field cannot reach the case.

    def _shape(self, node):
        """(kind, layer index or reserved word, numbers) or None."""
        if not isinstance(node, list) or len(node) < 3 or node[0] not in SHAPES or isinstance(node[1], list):
            return None
        layer = str(node[1]) if node[1] in ALL_LAYERS else self.layer_index.get(node[1])
        return None if layer is None else (str(node[0]), layer, numbers(node[2:]))

    @staticmethod
    def _outline_shape(node):
        if not isinstance(node, list) or node[0] not in ("path", "polygon", "rect"):
            return None
        return (str(node[0]), "pcb", numbers(node[2:]))

    def _keepout(self, node):
        graphic = None
        ident = str(node[1]) if len(node) > 1 and not isinstance(node[1], list) else ""
        fields = ident.split("|")
        if ident.startswith(GRAPHIC) and len(fields) >= 4 and fields[1] in ("copper", "mask"):
            net = next((f[4:] for f in fields[4:] if f.startswith("net=") and len(f) > 4), "")
            try:
                net = bytes.fromhex(net).decode("utf-8", "surrogateescape")
            except ValueError:
                net = ""
            graphic = (fields[1], fields[2], net, "claim" in fields[4:] and not net)
        windows = [[s for s in map(self._shape, w[1:]) if s] for w in children(node, "window")]
        return (str(node[0]), graphic, [s for s in map(self._shape, node[1:]) if s], windows,
                rule_text(child(node, "rule")))

    def _read_library(self, library):
        self.padstacks = {str(p[1]): [s for sh in children(p, "shape") for s in map(self._shape, sh[1:]) if s]
                          for p in children(library, "padstack")}
        self.images = {}
        for image in children(library, "image"):
            pins = []
            for pin in children(image, "pin"):
                stack, ident, x, y = atoms(pin)[:4]
                pins.append((str(stack), str(ident), *numbers([x, y]), (numbers(child(pin, "rotate")[1:2]) or ["0"])[0]))
            self.images[str(image[1])] = (pins, [self._keepout(k) for k in children(
                image, "keepout", "via_keepout", "wire_keepout")])

    def _read_parts(self, placement):
        self.parts, self.pin_ids = [], {}
        for component in children(placement, "component"):
            if str(component[1]) not in self.images:
                continue
            for place in children(component, "place"):
                fields = atoms(place)
                if len(numbers(fields[1:3])) < 2:
                    continue  # not placed: the router leaves it out too
                ref, image = str(fields[0]), str(component[1])
                self.parts.append((ref, image, *numbers(fields[1:3]), fields[3:4] == ["back"],
                                   (numbers(fields[4:5]) or ["0"])[0]))
                ids = {pin[1] for pin in self.images[image][0]}
                self.pin_ids.setdefault(ref, ids | {i.split("@")[0] for i in ids})

    def _resolve(self, token):
        """(ref, pin) of a REF-PIN token, by the rule of DsnReader::resolve_pin."""
        if token.dash is not None:
            return str(token[:token.dash]), str(token[token.dash + 1:])
        cuts = [(str(token[:m.start()]), str(token[m.end():])) for m in re.finditer("-", token)]
        return next((c for c in cuts if c[1] in self.pin_ids.get(c[0], ())), cuts[0] if cuts else (str(token), ""))

    def _read_nets(self, network):
        self.nets = [(str(n[1]), [self._resolve(t) for t in atoms(child(n, "pins"))]) for n in children(network, "net")]
        self.classes = []
        for node in children(network, "class"):
            via = child(child(node, "circuit"), "use_via")[1:2]
            self.classes.append((str(node[1]), [str(a) for a in atoms(node)[1:]], str(via[0]) if via else "",
                                 rule_text(child(node, "rule"))))

    def _read_items(self, root, structure):
        known = {name for name, _ in self.nets}
        items = [("keepout", self._keepout(k)) for k in children(structure, "keepout", "via_keepout", "wire_keepout")]
        for plane in children(structure, "plane"):
            shapes = [s for s in map(self._shape, plane[2:]) if s]
            if plane[1] in known and shapes:
                windows = [[s for s in map(self._shape, w[1:]) if s] for w in children(plane, "window")]
                items.append(("plane", (str(plane[1]), shapes[:1], windows)))
        for constant in children(child(root, "parser"), "constant"):
            if len(constant) > 2 and str(constant[1]).startswith(PAD_RULE):
                data = parse_dsn(str(constant[2]))[0]
                net = "" if data[1] == "-" else bytes.fromhex(data[1]).decode("utf-8", "surrogateescape")
                shapes = [(str(s[0]), "hole" if s[1] == "hole" else int(s[1]), numbers(s[2:]))
                          for s in children(data, *SHAPES)]
                items.append(("pad_rule", (numbers(data[:1])[0], net, shapes)))
        wiring = child(root, "wiring")
        for wire in children(wiring, "wire", "via"):
            net = child(wire, "net")[1:2]
            lock = child(wire, "type")[1:2]
            lock = str(lock[0]) if lock and lock[0] in ("protect", "fix", "route") else ""
            if not net or net[0] not in known:
                continue
            if wire[0] == "wire":
                items.append(("wire", (str(net[0]), lock, [s for s in map(self._shape, wire[1:]) if s])))
            elif wire[1] in self.padstacks:
                items.append(("via", (str(net[0]), lock, str(wire[1]), numbers(wire[2:4]))))
        self.items = items

    def _name_everything(self):
        refs = [p[0] for p in self.parts] + [ref for _, pins in self.nets for ref, _ in pins]
        pins = [p[1] for image, _ in self.images.values() for p in image] + [p for _, ps in self.nets for _, p in ps]
        self.net_names = name_table("N", [n for n, _ in self.nets])
        self.ref_names = name_table("U", refs)
        self.pin_names = name_table("P", [self._pin_base(p)[0] for p in pins])
        self.image_names = name_table("I", self.images)
        self.class_names = {c: c if c in DEFAULT_CLASSES else g
                            for c, g in name_table("C", [c[0] for c in self.classes]).items()}
        self.via_names, self.stack_names = {}, name_table("S", self.padstacks)
        for name, generated in name_table("V", self.padstacks).items():
            size = VIA_SIZE.search(name)
            self.via_names[name] = generated + (size[0] if size else "")

    @staticmethod
    def _pin_base(pin):
        """KiCad marks a further pad of number N as N@k. Keep the mark: the router reads it."""
        base, mark, copy = pin.partition("@")
        return (base, mark + copy) if re.fullmatch("[0-9@]*", copy) else (pin, "")

    def pin_name(self, pin):
        base, copy = self._pin_base(pin)
        return self.pin_names[base] + copy

    def pad_name(self, pad):
        """The generated REF-PIN of a pad in a router report."""
        ref, pin = self._resolve(Atom(pad))
        return self.ref_names[ref] + "-" + self.pin_name(pin)

    def _read_options(self, args):
        """Split router options into plain words and options that name a net or a class."""
        self.options, i = [], 0
        while i < len(args):
            flag, value = args[i], args[i + 1] if i + 1 < len(args) else None
            i += 1
            if not re.fullmatch("--[a-z][a-z0-9-]*", flag):
                raise CaseError("cannot rename the router argument %r; put it in the board or leave it out" % flag)
            if flag in OWN_OPTIONS:
                raise CaseError("%s is set by this tool; do not give it to the router" % flag)
            if flag in PATTERN_OPTIONS or flag == "--skip-net":
                pattern, _, size = (value or "").rpartition("=") if flag != "--skip-net" else (value or "", "", "")
                if not pattern or (flag != "--skip-net" and not is_number(size)):
                    raise CaseError("%s needs a value" % flag)
                self.options.append((flag, pattern, size))
                i += 1
            elif value is not None and (is_number(value) or value in WORD_OPTIONS.get(flag, ())):
                self.options.append((flag, None, value))
                i += 1
            else:
                self.options.append((flag, None, None))

    # Writing.

    def render(self, gone=frozenset()):
        """(DSN text, router options) of the design without the units in `gone`."""
        layers = [i for i in range(len(self.layers)) if ("layer", i) not in gone]
        parts = [p for i, p in enumerate(self.parts) if ("part", i) not in gone]
        lost = {p[0] for p in self.parts} - {p[0] for p in parts}
        nets = [n for i, n in enumerate(self.nets) if ("net", i) not in gone]
        alive = {name for name, _ in nets}
        items = [item for i, item in enumerate(self.items) if ("item", i) not in gone]

        def layer_name(layer, back=False):
            if isinstance(layer, str):
                return layer
            if back:  # the reader mirrors the stack of a part on the back
                layer = len(self.layers) - 1 - layer
                if layer not in layers:
                    return None
                layer = layers[len(layers) - 1 - layers.index(layer)]
            return "L%d" % (layer + 1) if layer in layers else None

        def shape(s, back=False):
            name = layer_name(s[1], back)
            return "(%s)" % " ".join([s[0], name] + s[2]) if name else ""

        def shapes(group, back=False):
            return " ".join(filter(None, (shape(s, back) for s in group)))

        def keepout(node, back=False):
            head, graphic, outer, windows, rule = node
            body = shapes(outer, back)
            if not body:
                return ""
            out = [head]
            if graphic:
                kind, scope, net, claim = graphic
                ident = "%s%s|%s|layer" % (GRAPHIC, kind, self.ref_names.get(scope, "board"))
                if net in alive:
                    ident += "|net=" + self.net_names[net].encode().hex()
                out.append('"%s%s"' % (ident, "|claim" if claim else ""))
            out.append(body)
            out += ["(window %s)" % w for w in (shapes(w, back) for w in windows) if w]
            return "(%s)" % " ".join(out + ([rule] if rule else []))

        def group(head, lines):
            return ["(" + head] + ["  " + line for line in lines if line] + [")"]

        structure = ["(layer L%d (type %s))" % (i + 1, "power" if self.layers[i][1] else "signal") for i in layers]
        structure += self._render_outline(("outline", 0) in gone)
        constants, wiring = [], []
        for number, (kind, data) in enumerate(items, 1):
            if kind == "keepout":
                structure.append(keepout(data))
            elif kind == "pad_rule":
                floor, net, copper = data
                body = " ".join("(%s)" % " ".join([k, "hole" if at == "hole" else str(layers.index(at))] + v)
                                for k, at, v in copper if at == "hole" or at in layers)
                if body:
                    owner = self.net_names[net].encode().hex() if net in alive else "-"
                    constants.append('(constant %s%d "(%s %s %s)")' % (PAD_RULE, number, floor, owner, body))
            elif data[0] in alive:
                net = self.net_names[data[0]]
                lock = " (type %s)" % data[1] if kind != "plane" and data[1] else ""
                if kind == "plane":
                    body = shapes(data[1])
                    holes = " ".join("(window %s)" % w for w in map(shapes, data[2]) if w)
                    structure.append("(plane %s %s %s)" % (net, body, holes) if body else "")
                elif kind == "wire":
                    body = shapes(data[2])
                    wiring.append("(wire %s (net %s)%s)" % (body, net, lock) if body else "")
                else:
                    wiring.append('(via "%s" %s (net %s)%s)' % (self.via_names[data[2]], " ".join(data[3]), net, lock))
        if self.vias:
            structure.append("(via %s)" % " ".join('"%s"' % self.via_names[v] for v in self.vias))
        structure.append(self.rule)

        placement, used, last = [], [], None
        for ref, image, x, y, back, rotation in parts:
            if (image, back) != last:
                if last:
                    placement.append(")")
                last = (image, back)
                placement.append("(component %s" % self._image_name(*last))
                if last not in used:
                    used.append(last)
            placement.append("  (place %s %s %s %s %s)" % (self.ref_names[ref], x, y, "back" if back else "front", rotation))
        if last:
            placement.append(")")

        library, stacks = [], {}
        for image, back in used:
            pins, blocked = self.images[image]
            lines = []
            for stack, ident, x, y, rotation in pins:
                turn = "" if rotation == "0" else " (rotate %s)" % rotation
                name = self.stack_names.get(stack, "S0") + ("B" if back else "")
                if stack in self.padstacks:
                    stacks[name] = (stack, back)
                lines.append("(pin %s%s %s %s %s)" % (name, turn, self.pin_name(ident), x, y))
            library += group("image " + self._image_name(image, back), lines + [keepout(k, back) for k in blocked])
        for name, (stack, back) in stacks.items():
            library += group("padstack " + name, ["(shape %s)" % t for t in (
                shape(s, back) for s in self.padstacks[stack]) if t])
        via_use = dict.fromkeys(self.vias + [c[2] for c in self.classes if c[2] in self.padstacks]
                                + [d[2] for k, d in items if k == "via" and d[0] in alive])
        for via in via_use:
            library += group('padstack "%s"' % self.via_names[via], ["(shape %s)" % t for t in map(
                shape, self.padstacks[via]) if t])

        network = ["(net %s (pins %s))" % (self.net_names[name], " ".join(
            "%s-%s" % (self.ref_names[r], self.pin_name(p)) for r, p in pins if r not in lost)) for name, pins in nets]
        for name, members, via, rule in self.classes:
            members = [self.net_names[m] for m in members if m in alive]
            if members:
                circuit = '(circuit (use_via "%s"))' % self.via_names[via] if via in self.padstacks else ""
                network.append("(class %s %s %s %s)" % (self.class_names[name], " ".join(members), circuit, rule))
        lines = group("parser", ['(string_quote ")', "(space_in_quoted_tokens on)"] + constants) + self.units
        for head, body in (("structure", structure), ("placement", placement), ("library", library),
                           ("network", network), ("wiring", wiring)):
            lines += group(head, body)
        return "(pcb case\n" + "\n".join("  " + line for line in lines) + "\n)\n", self._render_options(alive)

    def _image_name(self, image, back):
        return self.image_names[image] + ("B" if back else "")

    def _render_outline(self, boxed):
        if not boxed or not self.outline:
            return ["(boundary (%s))" % " ".join([kind, layer] + values) for kind, layer, values in self.outline]
        xs, ys = [], []
        for kind, _, values in self.outline:
            points = values if kind == "rect" else values[1:]
            xs += points[::2]
            ys += points[1::2]
        return ["(boundary (rect pcb %s %s %s %s))" % (min(xs, key=float), min(ys, key=float),
                                                       max(xs, key=float), max(ys, key=float))]

    def _render_options(self, alive):
        out, classes = [], {name: members for name, members, _, _ in self.classes}
        for flag, pattern, value in self.options:
            if pattern is None:
                out += [flag] if value is None else [flag, value]
            elif flag == "--skip-net":
                out += [flag, self.net_names[pattern]] if pattern in alive else []
            elif PATTERN_OPTIONS[flag] == "net":
                for name in sorted(n for n in alive if glob_match(pattern, n)):
                    out += [flag, "%s=%s" % (self.net_names[name], value)]
            else:
                for name in sorted(c for c in classes if class_match(pattern, c) and alive & set(classes[c])):
                    out += [flag, "%s=%s" % (self.class_names[name], value)]
        return out

    def size(self, gone=frozenset()):
        """Counts for the report."""
        count = {kind: sum((kind, i) not in gone for i in range(len(units))) for kind, units in (
            ("net", self.nets), ("part", self.parts), ("layer", self.layers), ("item", self.items))}
        return {"nets": count["net"], "parts": count["part"],
                "pads": sum(len(self.images[p[1]][0]) for i, p in enumerate(self.parts) if ("part", i) not in gone),
                "layers": count["layer"], "other_objects": count["item"],
                "bytes": len(self.render(gone)[0].encode("utf-8"))}

    # Order of the trials: the objects near the failure are the last to go.

    def _pads(self):
        """{(ref, pin): (x, y)} of the placed pads. It sets an order only, not a result."""
        out = {}
        for ref, image, x, y, back, rotation in self.parts:
            turn = math.radians(float(rotation))
            for _, ident, px, py, _ in self.images[image][0]:
                px, py = -float(px) if back else float(px), float(py)
                out.setdefault((ref, ident), (float(x) + px * math.cos(turn) - py * math.sin(turn),
                                              float(y) + px * math.sin(turn) + py * math.cos(turn)))
        return out

    def reduction_order(self, failure):
        """{kind: units, nearest to the failure first}, without the units of the failure itself."""
        pads = self._pads()
        target = self._resolve(Atom(failure["pad"])) if failure["kind"] == "open" else None
        origin = pads.get(target, (0.0, 0.0))
        blockers = failure.get("blockers", ())

        def distance(points):
            return min((math.dist(origin, p) for p in points), default=math.inf)

        def item_points(item):
            kind, data = item
            if kind == "via":
                return [tuple(map(float, data[3]))] if len(data[3]) == 2 else []
            out = []
            for name, _, values in data[1] if kind == "plane" else data[2]:
                v = [float(n) for n in (values if name == "rect" else values[1:])]
                out += zip(v[::2], v[1::2])
            return out

        nets = sorted((name not in blockers, distance(pads[p] for p in pins if p in pads), i)
                      for i, (name, pins) in enumerate(self.nets) if target is None or name != failure["net"])
        parts = sorted((distance([(float(p[2]), float(p[3]))]), i)
                       for i, p in enumerate(self.parts) if target is None or p[0] != target[0])
        items = sorted((distance(item_points(item)), i) for i, item in enumerate(self.items))
        return {"net": [("net", n[2]) for n in nets], "part": [("part", p[1]) for p in parts],
                "item": [("item", i[1]) for i in items], "layer": [("layer", i) for i in range(len(self.layers))],
                "outline": [("outline", 0)] if self.outline else []}


def unknown_words(text):
    """Words of a case that are not a keyword, a number or a generated name. Always empty for
    render(); main() checks it before it writes a file."""
    out, todo = [], list(parse_dsn(text))
    while todo:
        node = todo.pop()
        if isinstance(node, list):
            if len(node) == 3 and node[0] == "constant" and not isinstance(node[2], list):
                node = node[:2] + parse_dsn(str(node[2]))
            todo += node
        elif not (node in KEYWORDS or is_number(node) or GENERATED.fullmatch(node)
                  or re.fullmatch("(?:4e[0-9a-f]{2,})", node)):  # a generated net name in hexadecimal
            out.append(str(node))
    return out


class LimitReached(Exception):
    pass


class Reducer:
    """Delta debugging over the units of a design. `check(text, options)` routes a candidate and
    says if the failure stays. Candidates run at the same time, but the first in order that
    passes wins, and only the candidates up to it count: --jobs changes neither the case nor the
    count of trials."""

    def __init__(self, design, order, check, limit, jobs=1, progress=lambda reducer: None):
        self.design, self.order, self.check, self.progress = design, order, check, progress
        self.limit, self.jobs = limit, jobs
        self.gone, self.trials, self.known, self.counted = frozenset(), 0, {}, set()

    def _first(self, pool, candidates):
        for start in range(0, len(candidates), self.jobs):
            batch = []
            for gone in candidates[start:start + self.jobs]:
                text, options = self.design.render(gone)
                batch.append((gone, hashlib.sha256("\0".join([text] + options).encode()).digest(), text, options))
            if self.trials >= self.limit and batch[0][1] not in self.counted:
                raise LimitReached
            new = {key: (text, options) for _, key, text, options in batch if key not in self.known}
            self.known.update(zip(new, pool.map(lambda case: self.check(*case), new.values())))
            for offset, (_, key, _, _) in enumerate(batch):
                if key not in self.counted:
                    if self.trials >= self.limit:
                        raise LimitReached
                    self.trials += 1
                    self.counted.add(key)
                if self.known[key]:
                    return start + offset
        return None

    def _shrink(self, pool, kind, grow):
        def left():
            return [u for u in self.order[kind] if u not in self.gone]

        alive = left()
        spare = 1 if kind == "layer" else 0  # a board needs one layer
        if grow and len(alive) > 4:
            keep, n = [spare], 1
            while n < len(alive):
                keep.append(n)
                n *= 2
            candidates = [self.gone.union(alive[k:]) for k in dict.fromkeys(keep)]
            hit = self._first(pool, candidates)
            if hit is not None:
                self.gone = candidates[hit]
                alive = left()
                self.progress(self)
        size = len(alive)
        while size:
            alive = left()
            rest = [alive[max(0, end - size):end] for end in range(len(alive), 0, -size)]
            while rest:
                rest = [c for c in rest if len(left()) - len(c) >= spare]
                hit = self._first(pool, [self.gone.union(c) for c in rest])
                if hit is None:
                    break
                self.gone = self.gone.union(rest[hit])
                rest = rest[hit + 1:]
            size //= 2

    def run(self):
        """Reduce until no single unit can go. False if the trials ran out first."""
        with ThreadPoolExecutor(self.jobs) as pool:
            try:
                first, before = True, None
                while self.gone != before:
                    before = self.gone
                    for kind in ("net", "part", "item", "layer", "outline"):
                        self._shrink(pool, kind, first)
                        self.progress(self)
                    first = False
            except LimitReached:
                return False
        return True


class Router:
    """Runs HyperRoute on a case and names the failure."""

    def __init__(self, path, threads, timeout):
        self.path, self.threads, self.timeout, self.timeouts = path, threads, timeout, 0

    def version(self):
        code, out, _ = rt.run_tree([self.path, "--version"], 30)
        if code != 0:
            raise CaseError("cannot run the router %s" % self.path)
        return out.strip()

    def route(self, text, options):
        """(exit code or None on a timeout, report or {}, stderr)."""
        with tempfile.TemporaryDirectory(prefix="hr-case-") as tmp:
            dsn, report = os.path.join(tmp, "case.dsn"), os.path.join(tmp, "case.route.json")
            Path(dsn).write_text(text, encoding="utf-8", errors="surrogateescape", newline="\n")
            code, _, err = rt.run_tree([self.path, "--input", dsn, "--output", os.path.join(tmp, "case.ses"),
                                        "--report", report, "--explain-unrouted", "--threads", str(self.threads)]
                                       + options, self.timeout)
            result = {}
            if code is not None and os.path.exists(report):
                with open(report, encoding="utf-8", errors="surrogateescape") as f:
                    result = json.load(f)
        if code is None:
            self.timeouts += 1
        return code, result, err


def open_connections(report):
    """The open connections with a cause that a repeated run gives again. A pad that is blocked by
    other nets, with no blocker, is a path that the router missed: a different failure."""
    return [{"kind": "open", "net": d["net"], "pad": e["pad"], "cause": e["kind"],
             "has_blockers": bool(e.get("blockers")), "blockers": [b["net"] for b in e.get("blockers", [])]}
            for d in report.get("unrouted_details", []) for e in d.get("explain", [])
            if not e["kind"].startswith("not checked")]


def error_failure(code, err):
    """The failure of a run without a result: its exit code and the input fault code, if any."""
    fault = re.search(r"\binput\.[a-z_]+", err)
    return {"kind": "error", "exit_code": code, "fault": fault[0] if fault else ""}


def find_failure(outcome, net=None, pad=None):
    """The failure to keep: the first open connection that matches, or the error of the router."""
    code, report, err = outcome
    if code is None:
        raise CaseError("the router did not finish in the trial timeout")
    if "unrouted_details" not in report:
        if code in (0, USAGE_EXIT):
            raise CaseError("the router gave no report (exit %d): %s" % (code, err.strip()[-500:]))
        return error_failure(code, err)
    found = [f for f in open_connections(report) if net in (None, f["net"]) and pad in (None, f["pad"])]
    if not found:
        raise CaseError("the router reports no open connection%s" % (
            " that matches --net and --pad" if net is not None or pad is not None else ""))
    return found[0]


def same_failure(failure, outcome):
    """True if a run shows `failure` again: the same pad of the same net is open for the same
    cause, with or without blockers as before, or the router stops with the same exit code and
    fault code."""
    code, report, err = outcome
    if code is None:
        return False
    if failure["kind"] == "error":
        return "unrouted_details" not in report and error_failure(code, err) == failure
    return any(all(f[k] == failure[k] for k in ("net", "pad", "cause", "has_blockers")) for f in open_connections(report))


def write_case(out, text, record):
    """case.dsn, case.json, and case.zip with the same bytes on each platform."""
    files = {"case.dsn": text, "case.json": json.dumps(record, indent=2) + "\n"}
    out.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(out / "case.zip", "w") as archive:
        for name, body in files.items():
            (out / name).write_text(body, encoding="utf-8", newline="\n")
            entry = zipfile.ZipInfo(name)  # a fixed date
            entry.create_system = 3
            entry.external_attr = 0o644 << 16
            archive.writestr(entry, body)


def load_board(path, keep_pours):
    """(DSN text, router options of the project) of a DSN or a KiCad board."""
    if path.suffix != ".kicad_pcb":
        return path.read_text(encoding="utf-8", errors="surrogateescape"), []
    with tempfile.TemporaryDirectory(prefix="hr-case-") as tmp:
        made = rt.prepare(str(path), tmp, keep_pours=keep_pours)
        skip = [arg for net in (made[2] if keep_pours else []) for arg in ("--skip-net", net)]
        return (Path(made[1]).read_text(encoding="utf-8", errors="surrogateescape"),
                rt.project_rules(str(path)) + skip)


def show_progress(reducer):
    size = reducer.design.size(reducer.gone)
    print("trial %d: %d nets, %d parts, %d layers, %d other objects" % (
        reducer.trials, size["nets"], size["parts"], size["layers"], size["other_objects"]), file=sys.stderr, flush=True)


def reduce_board(args, router_options):
    router = Router(args.router, args.threads, args.trial_timeout)
    version = router.version()
    text, rules = load_board(args.board, args.keep_pours)
    options = rules + router_options
    try:
        design = Design(text, options)
    except (ValueError, IndexError, KeyError) as e:
        raise CaseError("cannot read the design: %s" % e) from e
    failure = find_failure(router.route(text, options), args.net, args.pad)
    shown = dict(failure)
    if failure["kind"] == "open":
        shown.update(net=design.net_names[failure["net"]], pad=design.pad_name(failure["pad"]))
        print("failure: net %s, pad %s: %s" % (failure["net"], failure["pad"], failure["cause"]))
    else:
        print("failure: the router stops with exit %s %s" % (failure["exit_code"], failure["fault"]))
    if not same_failure(shown, router.route(*design.render())):
        raise CaseError("the failure does not stay when the names are replaced; no case was written")

    reducer = Reducer(design, design.reduction_order(failure),
                      lambda case, opts: same_failure(shown, router.route(case, opts)), args.max_trials, args.jobs, show_progress)
    complete = reducer.run()
    case, case_options = design.render(reducer.gone)
    unknown = unknown_words(case)
    if unknown:
        raise CaseError("the case has %d words that are not generated; no case was written" % len(unknown))
    shown.pop("blockers", None)
    before, after = design.size(), design.size(reducer.gone)
    record = {"schema": SCHEMA, "router": version, "failure": shown,
              "command": ["hyperroute", "--input", "case.dsn", "--output", "case.ses", "--report", "case.route.json",
                          "--explain-unrouted"] + case_options,
              "before": before, "after": after, "outline_replaced_by_box": ("outline", 0) in reducer.gone,
              "trials": reducer.trials, "max_trials": args.max_trials,
              "stopped": "no more units can go" if complete else "trial limit",
              "timeouts": router.timeouts, "case_sha256": hashlib.sha256(case.encode()).hexdigest()}
    write_case(args.out, case, record)
    if args.names:
        tables = {"nets": design.net_names, "parts": design.ref_names, "pins": design.pin_names}
        args.names.write_text(json.dumps({k: {g: o for o, g in t.items()} for k, t in tables.items()}, indent=2) + "\n",
                              encoding="utf-8", newline="\n")
    for key in before:
        print("%-14s %8d -> %d" % (key.replace("_", " "), before[key], after[key]))
    print("%d trials (limit %d), %s, %d timeouts" % (reducer.trials, args.max_trials, record["stopped"], router.timeouts))
    print("wrote %s: read it, then attach it to the defect report" % (args.out / "case.zip"))


def positive(text):
    value = int(text)
    if value < 1:
        raise argparse.ArgumentTypeError("must be 1 or more")
    return value


def main(argv=None):
    argv = sys.argv[1:] if argv is None else list(argv)
    cut = argv.index("--") if "--" in argv else len(argv)
    cores = os.cpu_count() or 1
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("board", type=Path, help="a .dsn or .kicad_pcb file")
    ap.add_argument("--router", required=True, help="the hyperroute binary")
    ap.add_argument("--out", type=Path, required=True, help="a new or empty folder for the case")
    ap.add_argument("--net", help="keep an open connection of this net (default: the first one)")
    ap.add_argument("--pad", help="keep the open connection of this pad, REF-PIN")
    ap.add_argument("--max-trials", type=positive, default=500, help="stop after this many trials (default 500)")
    ap.add_argument("--trial-timeout", type=positive, default=600,
                    help="seconds for one trial; a slower trial counts as a lost failure (default 600)")
    ap.add_argument("--jobs", type=positive, default=min(4, cores), help="trials at the same time (default 4)")
    ap.add_argument("--threads", type=positive, default=max(1, cores // min(4, cores)),
                    help="router threads for each trial")
    ap.add_argument("--keep-pours", action="store_true", help="for a .kicad_pcb: keep its copper pours")
    ap.add_argument("--names", type=Path, help="write the generated and original names here. This file is private")
    try:
        args = ap.parse_args(argv[:cut])
        if args.out.exists() and (not args.out.is_dir() or any(args.out.iterdir())):
            ap.error("--out must be a new or empty folder")
        if args.names and args.out.resolve() in args.names.resolve().parents:
            ap.error("--names is private; put it outside --out")
    except SystemExit as e:
        return USAGE_EXIT if e.code else 0
    try:
        reduce_board(args, argv[cut + 1:])
    except (CaseError, OSError) as e:
        print("error: %s" % e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
