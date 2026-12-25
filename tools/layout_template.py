#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Make layout templates from IC datasheets (plan item 388).

A template holds facts with a citation: the pins, the parts that the layout section names, the
nets that they join, and the copper that the section asks for. `hyperroute --layout-templates`
reads the file.

Rules of this module:
  * A value that the datasheet does not give is null, and `unknown` lists it. Nothing here
    calculates a dimension from the scale of a figure.
  * A figure gives only the positions of its text labels, without a unit. They can show the side of
    the IC on which a part is. They are not a distance.
  * A PDF is untrusted data. A child process reads it, with limits for size, pages, time and
    memory. Its text is never used as a path or a command.
  * A citation holds one sentence with 240 characters or fewer.
"""

from __future__ import annotations

import hashlib
import http.client
import ipaddress
import json
import math
import os
from pathlib import Path
import re
import socket
import ssl
import subprocess
import sys
import tempfile
import time
from typing import Any, Callable, Dict, Iterable, List, Optional, Sequence, Tuple
from urllib.parse import parse_qs, unquote, urljoin, urlsplit

TEMPLATE_KIND = "hyperroute_layout_templates"
TEMPLATE_SCHEMA_VERSION = 1
EXTRACTOR_VERSION = 1

MAX_PDF_BYTES = 64 * 1024 * 1024
MAX_PDF_PAGES = 2000
MAX_TEXT_CHARS = 24 * 1024 * 1024
MAX_LABELS = 400
MAX_CACHE_BYTES = 32 * 1024 * 1024
MAX_CITATION_CHARS = 240
READ_TIMEOUT_S = 300.0
READ_MEMORY_BYTES = 4 * 1024 * 1024 * 1024

PROVIDERS = ("local_pdf", "network_pdf", "user")
PIN_FUNCTIONS = ("supply_in", "ground", "switch", "boot", "feedback", "output", "enable", "power_good",
                 "crystal_in", "crystal_out", "amp_in", "supply_negative", "no_connect", "other")
PART_KINDS = ("capacitor", "resistor", "inductor", "diode", "transistor", "crystal")
TOPOLOGY_BASES = ("role_definition", "cited_text", "user")
COPPER_TYPES = ("path", "thermal_vias", "pour", "keepout", "separation")
PATH_STYLES = ("short_wide", "short", "kelvin")
VIA_PLACES = ("under_pad", "around", "at_parts", "positions")
BLOCKS = ("parts", "tracks", "vias")
POUR_LAYERS = ("same", "opposite", "inner")


class TemplateError(RuntimeError):
    """A datasheet or a template that this module cannot use. The message has no path."""


# ---------------------------------------------------------------------------
# Read a PDF in a child process
# ---------------------------------------------------------------------------


def _multiply(m: Sequence[float], n: Sequence[float]) -> List[float]:
    a, b, c, d, e, f = m
    g, h, i, j, k, l = n
    return [a * g + b * i, a * h + b * j, c * g + d * i, c * h + d * j, e * g + f * i + k, e * h + f * j + l]


def _finite(*values: float) -> bool:
    return all(math.isfinite(v) for v in values)


def _page_figures(reader: Any, page: Any) -> Tuple[List[dict], List[list]]:
    """Give the text labels of each form that the page draws, and the text of the page with its position."""
    from pypdf.generic import ContentStream

    def collect(out: List[list]):
        def visit(text: str, cm: Sequence[float], tm: Sequence[float], font: Any, size: float) -> None:
            text = " ".join(text.split())
            if not text or len(out) >= MAX_LABELS:
                return
            x = float(tm[4]) * float(cm[0]) + float(tm[5]) * float(cm[2]) + float(cm[4])
            y = float(tm[4]) * float(cm[1]) + float(tm[5]) * float(cm[3]) + float(cm[5])
            if _finite(x, y):
                out.append([round(x, 2), round(y, 2), text[:80]])
        return visit

    figures: List[dict] = []
    resources = page.get("/Resources")
    forms = resources.get_object().get("/XObject") if resources is not None else None
    contents = page.get_contents()
    if forms is not None and contents is not None:
        forms = forms.get_object()
        matrix, stack = [1.0, 0.0, 0.0, 1.0, 0.0, 0.0], []
        for operands, operator in ContentStream(contents, reader).operations:
            if operator == b"q":
                stack.append(matrix)
            elif operator == b"Q" and stack:
                matrix = stack.pop()
            elif operator == b"cm" and len(operands) == 6:
                matrix = _multiply([float(v) for v in operands], matrix)
            elif operator == b"Do" and operands and operands[0] in forms and len(figures) < 40:
                form = forms[operands[0]].get_object()
                if form.get("/Subtype") != "/Form":
                    continue
                labels: List[list] = []
                page.extract_xform_text(form, visitor_text=collect(labels))
                if labels and _finite(matrix[4], matrix[5]):
                    figures.append({"x": round(matrix[4], 2), "y": round(matrix[5], 2), "labels": labels})
    text: List[list] = []
    if figures:
        page.extract_text(visitor_text=collect(text))
    return figures, text


def _child_read(path: str) -> dict:
    from pypdf import PdfReader, __version__

    if int(__version__.split(".")[0]) < 5:
        raise TemplateError("The layout reader needs pypdf 5 or later")
    with open(path, "rb") as stream:
        if stream.read(5) != b"%PDF-":
            raise TemplateError("The file is not a PDF")
        stream.seek(0)
        reader = PdfReader(stream, strict=False)
        if reader.is_encrypted and not reader.decrypt(""):
            raise TemplateError("The PDF needs a password")
        if len(reader.pages) > MAX_PDF_PAGES:
            raise TemplateError(f"The PDF has more than {MAX_PDF_PAGES} pages")
        title = str((reader.metadata or {}).get("/Title") or "")
        pages, total = [], 0
        for page in reader.pages:
            text = page.extract_text(extraction_mode="layout")
            total += len(text)
            if total > MAX_TEXT_CHARS:
                raise TemplateError("The PDF has too much text")
            entry: Dict[str, Any] = {"text": text}
            if re.search(r"(?i)\blayout\b", text) and re.search(r"(?im)^\s*fig(?:ure|\.)\s*\d", text):
                try:
                    entry["figures"], entry["placed_text"] = _page_figures(reader, page)
                except Exception:  # A figure that cannot be read gives no labels. The text is still good.
                    entry["figures"], entry["placed_text"] = [], []
            pages.append(entry)
        return {"title": " ".join(title.split())[:200], "pages": pages}


def _child_main(path: str) -> int:
    try:
        import resource
        resource.setrlimit(resource.RLIMIT_AS, (READ_MEMORY_BYTES, READ_MEMORY_BYTES))
    except (ImportError, OSError, ValueError):
        pass  # Windows has no such limit. The size and time limits stay.
    try:
        result = {"ok": True, **_child_read(path)}
    except TemplateError as exc:
        result = {"ok": False, "error": str(exc)}
    except ImportError:
        result = {"ok": False, "error": "The layout reader needs pypdf. Install it with python -m pip install pypdf"}
    except BaseException as exc:  # Decoders raise many types, and RecursionError or MemoryError.
        result = {"ok": False, "error": f"The PDF cannot be read ({type(exc).__name__})"}
    sys.stdout.write(json.dumps(result))
    return 0


def read_pdf(path: Path, timeout_s: float = READ_TIMEOUT_S) -> dict:
    """Read the text and the figure labels. Each failure is a TemplateError that names the file."""
    try:
        size = path.stat().st_size
    except OSError as exc:
        raise TemplateError(f"{path.name}: cannot open the file ({type(exc).__name__})") from exc
    if size > MAX_PDF_BYTES:
        raise TemplateError(f"{path.name}: The file is larger than {MAX_PDF_BYTES // (1024 * 1024)} MiB")
    try:
        # pypdf writes warnings about damaged files to stderr. They can hold text of the file.
        proc = subprocess.run([sys.executable, str(Path(__file__).resolve()), "--read-pdf", str(path.resolve())],
                              stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                              timeout=timeout_s, check=False)
    except subprocess.TimeoutExpired as exc:
        raise TemplateError(f"{path.name}: The PDF was not read in {timeout_s:g} s") from exc
    try:
        result = json.loads(proc.stdout.decode("utf-8"))
    except (UnicodeDecodeError, ValueError) as exc:
        raise TemplateError(f"{path.name}: The PDF reader stopped (exit code {proc.returncode})") from exc
    if not result.get("ok"):
        raise TemplateError(f"{path.name}: {result.get('error')}")
    return result


# ---------------------------------------------------------------------------
# Pins
# ---------------------------------------------------------------------------

_DASHES = "-\u2013\u2014\u2212"
_PIN_NUMBER = r"(?:\d{1,4}|[A-Z]{1,2}\d{1,2})"
_PIN_LIST = re.compile(rf"{_PIN_NUMBER}(?:\s*,\s*{_PIN_NUMBER})*")
_PIN_NAME = re.compile(r"[A-Za-z+\-][A-Za-z0-9_/+\-]{0,15}")
EXPOSED = "EP"

# The first match wins. The names are those that manufacturers print in the pin table.
_FUNCTION_NAMES: Tuple[Tuple[str, str], ...] = (
    ("no_connect", r"N\.?C\.?|DNC|NIC"),
    ("ground", r"(?:P|A|D|S|C)?GND\d*|GROUND|VSS\w*|EP|PAD|EPAD|THERMALPAD"),
    ("switch", r"SW\d*|LX\d*|PH|PHASE|VSW"),
    ("boot", r"BOOT|V?BST|CBOOT|CB|BS"),
    ("feedback", r"V?FB|ADJ|VSENSE"),
    ("enable", r"EN\d*|EN/UVLO|EN/\w+|CE|SHDN|NSHDN"),
    ("power_good", r"PG|PGOOD|NRESET"),
    ("crystal_in", r"XIN|XI|XTAL_?IN|OSC_?IN|XTAL1|OSC1|X1"),
    ("crystal_out", r"XOUT|XO|XTAL_?OUT|OSC_?OUT|XTAL2|OSC2|X2"),
    ("amp_in", r"[+\-]IN\w?|IN\w?[+\-]|INP|INN"),
    ("supply_negative", r"V-|VEE|VS-"),
    ("supply_in", r"P?VIN\d*|AVIN|IN\d*|VCC\w*|VDD\w*|V\+|VS\+?|VBAT|VSUP"),
    ("output", r"V?OUT\d*|VOS|VO|SNS|SENSE"),
)


def pin_function(name: str) -> str:
    token = re.sub(r"\s+", "", name).upper().replace("\u2212", "-").replace("\u2013", "-")
    for function, pattern in _FUNCTION_NAMES:
        if re.fullmatch(pattern, token):
            return function
    return "other"


def _fields(line: str) -> List[str]:
    return [f.strip() for f in re.split(r"\s{2,}|\t", line.strip()) if f.strip()]


def _short(text: str) -> str:
    text = " ".join(text.split())
    return text if len(text) <= MAX_CITATION_CHARS else text[:MAX_CITATION_CHARS - 3].rstrip() + "..."


def _citation(page: int, text: str, section: str = "", figure: str = "") -> dict:
    return {"figure": figure, "page": page, "section": _short(section), "text": _short(text)}


def _exposed_row(line: str) -> bool:
    return re.match(r"\s*(?:exposed(?:\s+(?:thermal\s+)?pad)?|thermal\s+pad|powerpad)\b", line, re.I) is not None


def read_pins(pages: Sequence[str], package_codes: Iterable[str]) -> Tuple[List[dict], str]:
    """Read the pin table. Give the pins and the package code of the column that was used."""
    wanted = [c.upper() for c in package_codes if c]
    tables = []
    for page_no, text in enumerate(pages, 1):
        lines = text.splitlines()
        for i, line in enumerate(lines):
            fields = [re.sub(r"\(\d+\)$", "", f).strip() for f in _fields(line)]
            if not fields or fields[0].upper() not in ("NAME", "PIN NAME"):
                continue
            columns = [f.upper() for f in fields[1:]]
            single = [c for c in columns if c in ("NO.", "NO", "PIN NO.", "NUMBER", "PIN NUMBER", "PIN #")]
            if single:
                # A shared pin table can follow several labelled package drawings.
                # A suffix alone is not evidence of a package.
                drawings = set(re.findall(r"\b([A-Z][A-Z0-9-]{1,11})\s+Package\b", "\n".join(lines[:i])))
                selected = drawings.intersection(wanted)
                index = columns.index(single[0])
                code = next(iter(selected)) if len(selected) == 1 else ""
            else:
                codes = [c for c in columns if re.fullmatch(r"[A-Z0-9][A-Z0-9\-]{1,11}", c)
                         and c not in ("TYPE", "I/O", "DESCRIPTION", "FUNCTION")]
                chosen = [c for c in codes if c in wanted]
                if not codes:
                    continue
                if len(set(chosen)) != 1:
                    raise TemplateError("The pin table has the packages " + ", ".join(codes) +
                                        ". The part number does not select one of them")
                index, code = columns.index(chosen[0]), chosen[0]
            tables.append((page_no, lines[i + 1:], index + 1, code))
    for page_no, lines, index, code in tables:
        pins: Dict[str, dict] = {}
        for line in lines:
            if re.match(r"\s*(?:\(1\)\s|table\s+\d|figure\s+\d|copyright\b|\d+(?:\.\d+)*\s{1,3}[A-Z][a-z]+ [A-Z])", line, re.I):
                break
            fields = _fields(line)
            if _exposed_row(line):
                value = fields[index] if len(fields) > index else "Pad"
                if value.strip(_DASHES + " ") and EXPOSED not in pins:
                    pins[EXPOSED] = {"function": "ground", "name": "EP", "number": EXPOSED,
                                     "citation": _citation(page_no, line)}
                continue
            if len(fields) <= index or not _PIN_NAME.fullmatch(fields[0]) or not _PIN_LIST.fullmatch(fields[index]):
                continue
            for number in re.split(r"\s*,\s*", fields[index]):
                if number in pins:
                    raise TemplateError(f"The pin table on page {page_no} gives pin {number} two times")
                pins[number] = {"function": pin_function(fields[0]), "name": fields[0], "number": number,
                                "citation": _citation(page_no, line)}
        if len(pins) >= 2:
            return [pins[n] for n in sorted(pins, key=_pin_order)], code
    raise TemplateError("The PDF has no pin table that this reader knows")


def _pin_order(number: str) -> Tuple[int, int, str]:
    return (1 if number == EXPOSED else 0, len(number), number)


# ---------------------------------------------------------------------------
# The layout section
# ---------------------------------------------------------------------------

_HEADING = re.compile(
    r"\s*(?:(\d+(?:\.\d+)*)\.?\s+)?((?:(?:PCB|PC|Board|Circuit Board|Printed Circuit Board)\s+)?Lay-?out"
    r"(?:\s+(?:and|Guidelines?|Guide|Considerations?|Recommendations?|Examples?|Rules|Information|Checklist))*)\s*",
    re.I)
_NEXT_HEADING = re.compile(r"\s*\d+(?:\.\d+)*\s{1,6}[A-Z][A-Za-z][A-Za-z ,/()\-]{2,60}\s*")
_NOISE = re.compile(r"(?i)submit document|product folder|copyright|^\s*www\.|\bwww\.\S+\s|revised\s+\w+ \d{4}|^\s*\d+\s*$")
_CAPTION = re.compile(r"\s*(Fig(?:ure|\.)\s*\d+(?:[-.\u2013]\d+)*)\.?\s*(.*)", re.I)


class Sentence:
    __slots__ = ("page", "section", "text")

    def __init__(self, page: int, section: str, text: str) -> None:
        self.page, self.section, self.text = page, section, text


def layout_sentences(pages: Sequence[str]) -> Tuple[List[Sentence], List[dict]]:
    """Give the sentences of the layout section and the figures that its captions name."""
    sentences: List[Sentence] = []
    captions: List[dict] = []
    section, numbered, since = "", False, 0
    block: List[str] = []
    block_page = 0

    def flush() -> None:
        text = " ".join(" ".join(block).split())
        block.clear()
        for part in re.split(r"(?<=[.;])\s+(?=[A-Z])", text):
            if len(part.split()) >= 3:
                sentences.append(Sentence(block_page, section, part))

    for page_no, text in enumerate(pages, 1):
        if section:
            since += 1
            if since > (3 if numbered else 1):
                flush()
                section = ""
        for line in text.splitlines():
            if not line.strip():
                continue
            head = _HEADING.fullmatch(line)
            if head:
                flush()
                section = " ".join(line.split())
                numbered, since = bool(head[1]), 0
                continue
            if not section or _NOISE.search(line):
                continue
            if numbered and _NEXT_HEADING.fullmatch(line):
                flush()
                section = ""
                continue
            caption = _CAPTION.fullmatch(line)
            if caption:
                flush()
                captions.append({"figure": " ".join(caption[1].split()), "page": page_no,
                                 "text": _short(caption[2]), "section": section})
                continue
            bullet = re.match(r"\s*(?:[\u2022\u25cf\u25aa*]|\d{1,2}[.)]|[-\u2013])\s+(?=\S)", line)
            if bullet:
                flush()
                line = line[bullet.end():]
            if not block:
                block_page = page_no
            block.append(line.strip())
    flush()
    return sentences, captions


# ---------------------------------------------------------------------------
# Rules in the sentences
# ---------------------------------------------------------------------------

_ROLE_WORDS: Tuple[Tuple[str, str], ...] = (
    ("input_capacitor", r"\binput(?:\s+and\s+output)?\s+(?:(?:bypass?|decoupling|filter|ceramic)\s+)*capaci(?:tors?|tance)\b|\bC_?IN\b"),
    ("output_capacitor", r"\boutput\s+(?:(?:bypass|decoupling|filter|ceramic)\s+)*capaci(?:tors?|tance)\b|\bC_?OUT\b"),
    ("boot_capacitor", r"\b(?:boot(?:strap)?|boost|bst)\s+capacitor\b|\bcapacitor between BOOT and SW\b|\bC_?(?:BOOT|BST)\b"),
    ("supply_capacitor", r"\b(?:supply|bypass|decoupling)\s+capacitors?\b"),
    ("inductor", r"\binductor\b"),
    ("feedback_resistors", r"\bfeedback\s+(?:resist|divider|network)|\bresistor\s+divider\b|\bresistive\s+(?:voltage\s+)?divider\b"),
    ("load_capacitors", r"\bload\s+capacitors?\b"),
    ("crystal", r"\bcrystal\b"),
    ("catch_diode", r"\b(?:catch|freewheel(?:ing)?|schottky|rectifier)\s+diode\b"),
)
_CLOSE = re.compile(r"\b(?:clos(?:e|ely|er|est)|near|adjacent|next\s+to|beside|within|between)\b", re.I)
_SHORT = re.compile(r"\b(?:short(?:est)?|small(?:est)?)\b", re.I)
_WIDE = re.compile(r"\bwide\b", re.I)
_TRACK = re.compile(r"\b(?:traces?|paths?|connections?|connect(?:s|ed)?|wires?|tracks?|planes?|routing)\b", re.I)
_AWAY = re.compile(r"\b(?:away\s+from|not\s+(?:be\s+)?(?:routed\s+)?near(?:by)?|isolated?\s+from)\b", re.I)
_DISTANCE = re.compile(r"\bwithin\s+(?:about\s+)?(\d+(?:\.\d+)?)\s*(mm|mils?|inch(?:es)?|cm)\b", re.I)
_UNIT_MM = {"mm": 1.0, "cm": 10.0, "mil": 0.0254, "mils": 0.0254, "inch": 25.4, "inches": 25.4}
_LENGTH = r"(\d+(?:\.\d+)?)\s*-?\s*(mm|mils?)"


def _length_mm(value: str, unit: str) -> float:
    return round(float(value) * _UNIT_MM[unit.lower()], 4)


class _Pins:
    def __init__(self, pins: Sequence[dict]) -> None:
        self.pins = pins
        self.names = {re.sub(r"\s+", "", p["name"]).upper(): p["name"] for p in pins if p["number"] != EXPOSED}

    def node(self, *functions: str) -> Optional[str]:
        for function in functions:
            for prefer in ("PGND", "GND", "VIN", "IN", None):
                for p in self.pins:
                    if p["function"] == function and p["number"] != EXPOSED and prefer in (p["name"].upper(), None):
                        return p["name"]
        return None

    def named(self, text: str) -> List[str]:
        """Give the pin names in a sentence. A name of one or two letters needs the word `pin` after it."""
        found = []
        for token, name in self.names.items():
            tail = r"(?:['\u2019]s)?\s+(?:pins?|node|trace|net)\b" if len(token) <= 2 and pin_function(token) != "switch" else ""
            if re.search(rf"(?<![\w+\-]){re.escape(token)}(?![\w+\-]){tail}", text):
                found.append(name)
        return sorted(found)

    def aliases(self, label: str) -> Optional[str]:
        """Give the name in the table for a label of a figure. A label can use a different name for the same function."""
        token = re.sub(r"\s+", "", label).upper()
        if token in self.names:
            return self.names[token]
        function = pin_function(token)
        same = [p["name"] for p in self.pins if p["function"] == function and p["number"] != EXPOSED]
        return same[0] if function not in ("other", "no_connect") and len(set(same)) == 1 else None

    def numbers(self, names: Iterable[str]) -> List[str]:
        names = set(names)
        return [p["number"] for p in self.pins if p["name"] in names and p["number"] != EXPOSED]


def device_kind(pins: Sequence[dict]) -> str:
    functions = {p["function"] for p in pins}
    if "switch" in functions:
        return "switching_regulator"
    if {"crystal_in", "crystal_out"} <= functions:
        return "oscillator"
    if "amp_in" in functions:
        return "amplifier"
    if {"supply_in", "output", "ground"} <= functions:
        return "linear_regulator"
    return "other"


def _roles(pins: _Pins, kind: str) -> Dict[str, List[Tuple[str, str, str, str]]]:
    """The nets of each role: role -> [(part id, kind, node, node)]. The role itself defines them."""
    ground = pins.node("ground") or "GND"
    supply = pins.node("supply_in")
    out = pins.node("output")
    feedback = pins.node("feedback")
    switch = pins.node("switch")
    signal_ground = next((p["name"] for p in pins.pins if p["name"].upper() == "AGND"), ground)
    roles: Dict[str, List[Tuple[str, str, str, str]]] = {}

    def add(role: str, *parts: Tuple[str, str, Optional[str], Optional[str]]) -> None:
        if all(a and b for _, _, a, b in parts):
            roles[role] = [(i, k, str(a), str(b)) for i, k, a, b in parts]

    if kind == "switching_regulator":
        out = out or "VOUT"
        add("inductor", ("inductor", "inductor", switch, out))
        add("boot_capacitor", ("boot_capacitor", "capacitor", pins.node("boot"), switch))
        add("catch_diode", ("catch_diode", "diode", ground, switch))
    if kind in ("switching_regulator", "linear_regulator"):
        add("input_capacitor", ("input_capacitor", "capacitor", supply, ground))
        add("output_capacitor", ("output_capacitor", "capacitor", out, ground))
        add("feedback_resistors", ("feedback_top", "resistor", out, feedback),
            ("feedback_bottom", "resistor", feedback, signal_ground))
    elif kind == "oscillator":
        xin, xout = pins.node("crystal_in"), pins.node("crystal_out")
        add("crystal", ("crystal", "crystal", xin, xout))
        add("load_capacitors", ("load_capacitor_in", "capacitor", xin, ground),
            ("load_capacitor_out", "capacitor", xout, ground))
        add("supply_capacitor", ("supply_capacitor", "capacitor", supply, ground))
    elif kind == "amplifier":
        inverting = next((p["name"] for p in pins.pins if p["function"] == "amp_in" and "-" in p["name"]), None)
        add("supply_capacitor", ("supply_capacitor", "capacitor", supply, ground))
        add("feedback_resistors", ("feedback_resistor", "resistor", out, inverting))
    return roles


def _figure_labels(labels: Sequence[Sequence[Any]]) -> List[Tuple[float, float, str]]:
    """Join the pieces of a label: a subscript, or a second line below the first one."""
    out: List[Tuple[float, float, str]] = []
    last: Tuple[float, float] = (0.0, 0.0)
    for x, y, text in labels:
        x, y, text = float(x), float(y), str(text)
        if out:
            x0, y0, joined = out[-1]
            dx, dy = x - last[0], y - last[1]
            if len(joined) <= 2 and joined.isalpha() and 0.0 < dx <= 9.0 and -3.0 <= dy <= 0.5:
                out[-1] = (x0, y0, joined + text)
                last = (x, y)
                continue
            if abs(dx) <= 1.0 and -14.0 <= dy < -3.0 and joined.isupper() and len(joined) > 3 and not text.isdigit():
                out[-1] = (x0, y0, joined + " " + text)
                last = (x, y)
                continue
        out.append((x, y, text))
        last = (x, y)
    return out


def _match_figures(document: dict, captions: Sequence[dict]) -> List[dict]:
    """Give each caption the labels of the drawing above it on the page."""
    out = []
    for caption in captions:
        page = document["pages"][caption["page"] - 1]
        places = [t for t in page.get("placed_text", []) if str(t[2]).startswith(caption["figure"])]
        labels: List[Tuple[float, float, str]] = []
        if len(places) == 1:
            above = [f for f in page.get("figures", []) if f["y"] > places[0][1] - 1.0 and len(f["labels"]) >= 3]
            if above:
                labels = _figure_labels(min(above, key=lambda f: f["y"])["labels"])
        out.append({**caption, "labels": labels})
    return out


def _first_token(text: str) -> str:
    return text.split()[0] if text.split() else ""


def _apply_figure(figure: dict, pins: _Pins, parts: Dict[str, dict], roles: Dict[str, list], pin_rows: List[dict]) -> bool:
    """Add the label positions of the pins and of the parts. Skip a label that occurs more than once."""
    numbers = {p["number"] for p in pin_rows}
    pin_at: Dict[str, List[Tuple[float, float]]] = {}
    by_number: Dict[str, List[Tuple[float, float]]] = {}
    part_at: Dict[str, List[Tuple[float, float]]] = {}
    role_of = {role: [part[0] for part in entries] for role, entries in roles.items()}
    for x, y, text in figure["labels"]:
        token = _first_token(text)
        if token in numbers:
            by_number.setdefault(token, []).append((x, y))
            continue
        for role, pattern in _ROLE_WORDS:
            if role in role_of and re.search(pattern, text, re.I):
                for part_id in role_of[role]:
                    part_at.setdefault(part_id, []).append((x, y))
        if text == token:
            name = pins.aliases(token)
            same = pins.numbers([name]) if name else []
            if len(same) == 1:
                pin_at.setdefault(same[0], []).append((x, y))
    if len(by_number) >= 3:  # A pin name can also label a net beside the IC. A number cannot.
        pin_at = by_number
    pin_at = {n: p for n, p in pin_at.items() if len(p) == 1}
    if len(pin_at) < 3:
        return False
    for row in pin_rows:
        if row["number"] in pin_at:
            row["figure_xy"] = list(pin_at[row["number"]][0])
    for part_id, places in part_at.items():
        if len(places) == 1 and part_id in parts:
            parts[part_id]["figure_xy"] = list(places[0])
            parts[part_id]["citations"].append(
                _citation(figure["page"], figure["text"], figure["section"], figure["figure"]))
    return True


def _select_figure(figures: Sequence[dict], code: str) -> Optional[dict]:
    named = [f for f in figures if f["labels"]]
    if code:
        own = [f for f in named if re.search(rf"\b{re.escape(code)}\b", f["text"], re.I)]
        if own:
            return own[0] if len(own) == 1 else None
        if any(re.search(r"\bpackage\b", f["text"], re.I) for f in named):
            return None  # The figures are for other packages.
    return named[0] if len(named) == 1 else None


def build_template(document: dict, mpn: str, package_codes: Iterable[str], source: dict) -> dict:
    """Make one template from the text of a datasheet."""
    texts = [p["text"] for p in document["pages"]]
    pin_rows, code = read_pins(texts, package_codes)
    pins = _Pins(pin_rows)
    kind = device_kind(pin_rows)
    roles = _roles(pins, kind)
    sentences, captions = layout_sentences(texts)
    if not sentences and not captions:
        raise TemplateError("The PDF has no layout section that this reader knows")

    parts: Dict[str, dict] = {}
    copper: List[dict] = []

    def add_part(role: str, sentence: Sentence, near: List[str], limit: Optional[float]) -> None:
        for part_id, part_kind, a, b in roles[role]:
            row = parts.get(part_id)
            cite = _citation(sentence.page, sentence.text, sentence.section)
            own = [n for n in near if n in (a, b)]
            if row is None:
                row = parts[part_id] = {
                    "angle_deg": None, "citations": [], "figure_xy": None, "id": part_id, "kind": part_kind,
                    "max_distance_mm": None, "near_pins": [], "position_mm": None, "role": role, "side": None,
                    "terminals": [{"node": a}, {"node": b}], "topology_basis": "role_definition"}
            if len(row["citations"]) < 4 and cite not in row["citations"]:
                row["citations"].append(cite)
            row["near_pins"] = sorted(set(row["near_pins"]) | set(pins.numbers(own)), key=_pin_order)
            if limit is not None:
                row["max_distance_mm"] = min(limit, row["max_distance_mm"] or limit)

    def add_copper(entry: dict, sentence: Sentence) -> None:
        cite = _citation(sentence.page, sentence.text, sentence.section)
        for old in copper:
            if all(old.get(k) == v for k, v in entry.items()):
                return
        copper.append({**entry, "citations": [cite]})

    ground = pins.node("ground")
    switch = pins.node("switch")
    feedback = pins.node("feedback")
    out_node = pins.node("output") or ("VOUT" if kind == "switching_regulator" else None)

    has_pad = any(p["number"] == EXPOSED for p in pin_rows)
    previous: List[str] = []  # "These connections" means the pins of the sentence before.
    for s in sentences:
        text = s.text
        away = _AWAY.search(text)
        # The words after "away from" name the part that must be far away, not close.
        near_text = text[:away.start()] if away else text
        mentioned = [r for r, pattern in _ROLE_WORDS if r in roles and re.search(pattern, near_text, re.I)]
        if "output_capacitor" in roles and re.search(r"\binput\s+and\s+output\s+capaci", near_text, re.I):
            mentioned = sorted(set(mentioned) | {"output_capacitor"})
        if "supply_capacitor" in roles and "supply_capacitor" not in mentioned and "input_capacitor" in mentioned:
            mentioned.append("supply_capacitor")
        close = _CLOSE.search(near_text)
        limit = _DISTANCE.search(near_text)
        limit_mm = _length_mm(limit[1], limit[2]) if limit else None
        if close:
            # A part after "close to" is the target of the rule, unless the sentence is an instruction.
            instruction = re.match(r"(?:always\s+)?(?:place|put|locate|position|keep|mount)\b", near_text, re.I)
            subject = near_text if instruction and len(mentioned) == 1 else near_text[:close.start()]
            placed = [r for r in mentioned
                      if re.search(dict(_ROLE_WORDS)[r], subject, re.I)
                      or (r in ("output_capacitor", "supply_capacitor")
                          and re.search(r"input(?:\s+and\s+output)?\s+capaci", subject, re.I))]
            for role in placed:
                add_part(role, s, pins.named(near_text), limit_mm)
        names = pins.named(near_text)
        if not names and re.match(r"(?:this|these|those)\s+connections?\b", text, re.I):
            names = previous
        previous = names
        if _TRACK.search(near_text) and (_SHORT.search(near_text) or _WIDE.search(near_text)):
            style = "short_wide" if _WIDE.search(near_text) else "short"
            for name in names:
                add_copper({"node": name, "style": style, "type": "path", "width_mm": None}, s)
        if feedback and out_node and re.search(r"\bkelvin\b|\bseparate\b.*\bpath\b.*\bfeedback\b|\bfeedback\b.*\bseparate\b.*\bpath\b", text, re.I):
            node = ground if ground and re.search(r"\bkelvin\b.*\bGND\b", text) else out_node
            add_copper({"node": node, "style": "kelvin", "type": "path", "width_mm": None}, s)
        if away and feedback and re.search(r"\bfeedback\b|\bsens(?:e|itive)\b|\bFB\b", near_text, re.I) and switch:
            add_copper({"from_node": switch, "min_mm": None, "node": feedback, "type": "separation"}, s)
        if ground and re.search(r"\bvias?\b", text, re.I) and re.search(r"\bthermal\b|\bsufficient\b|\bheat\b", text, re.I):
            drill = re.search(_LENGTH + r"(?:\s+(?:diameter|drill|hole)\b|\s+(?:thermal\s+)?vias?\b)", text, re.I)
            pitch = re.search(r"\bpitch\s+of\s+" + _LENGTH + r"|" + _LENGTH + r"\s+pitch\b", text, re.I)
            count = re.search(r"\b(\d{1,3})\s+(?:\S+\s+){0,3}vias?\b", text, re.I)
            if count and drill and count.start(1) == drill.start(1):
                count = None
            in_pad = has_pad and re.search(r"\bunder|\bbeneath|\bpad\b", text, re.I)
            where = "under_pad" if in_pad else "at_parts" if re.search(r"\bcapacitors?\b", text, re.I) else "around"
            pitch_groups = [g for g in pitch.groups() if g] if pitch else []
            add_copper({"count": int(count[1]) if count else None,
                        "drill_mm": _length_mm(drill[1], drill[2]) if drill else None, "node": "EP" if in_pad else ground,
                        "pitch_mm": _length_mm(*pitch_groups) if pitch else None, "positions_mm": None,
                        "type": "thermal_vias", "where": where}, s)
        if re.search(r"\bcopper\s+(?:planes?|areas?|pours?|polygons?)\b|\bground\s+plane\b", text, re.I):
            on_pad = has_pad and re.search(r"\bpad\b", text, re.I)
            add_copper({"layer": None,
                        "node": "EP" if on_pad else ground if re.search(r"\bground\b|\bGND\b", text) else None,
                        "polygon_mm": None, "type": "pour"}, s)

    # The pin table can name a part that the layout section leaves out.
    if "boot_capacitor" in roles and "boot_capacitor" not in parts:
        for page_no, text in enumerate(texts, 1):
            flat = " ".join(text.split())
            found = re.search(r"Connect an? [^.]{0,20}(?:\.\d+)?[^.]{0,12}capacitor between \w+ and [^.]{0,12}pins?\.", flat)
            if found:
                add_part("boot_capacitor", Sentence(page_no, "Pin Functions", found[0]), pins.named(found[0]), None)
                break

    figure = _select_figure(_match_figures(document, captions), code)
    used_figure = None
    if figure:
        used_figure = {"page": figure["page"], "figure": figure["figure"], "section": figure["section"],
                       "text": figure["text"]}
        for role in roles:  # A label of the figure is also a citation for a part.
            pattern = dict(_ROLE_WORDS)[role]
            label = next((t for _, _, t in figure["labels"] if re.search(pattern, t, re.I)), None)
            if label and any(entry[0] not in parts for entry in roles[role]):
                add_part(role, Sentence(figure["page"], figure["section"], f"{figure['figure']}, label {label}"), [], None)
        _apply_figure(figure, pins, parts, roles, pin_rows)

    if not parts and not copper:
        raise TemplateError("The layout section names no part and no copper rule that this reader knows")

    order = [p[0] for r, _ in _ROLE_WORDS if r in roles for p in roles[r]]
    first_named = {}
    for i, s in enumerate(sentences):
        for role, pattern in _ROLE_WORDS:
            if re.search(pattern, s.text, re.I):
                first_named.setdefault(role, i)
    rank = {"input_capacitor": 0, "supply_capacitor": 0, "crystal": 1, "inductor": 1}
    template = {
        "copper": copper,
        "device_kind": kind,
        "document": {**source, "title": document.get("title", "")},
        "extractor_version": EXTRACTOR_VERSION,
        "figure": used_figure,
        "mpn": mpn,
        "package": code,
        "parts": sorted(parts.values(), key=lambda p: (rank.get(p["role"], 2), order.index(p["id"]))),
        "pins": pin_rows,
        "provider": source_provider(source),
        "reviewed": False,
    }
    template["document"].pop("provider", None)
    template["unknown"] = unknown_values(template)
    return canonical_template(template)


def source_provider(source: dict) -> str:
    return str(source.get("provider", "local_pdf"))


def unknown_values(template: dict) -> List[str]:
    """List each dimension that the source does not give."""
    out = []
    for part in template["parts"]:
        for name in ("position_mm", "angle_deg", "max_distance_mm"):
            if part.get(name) is None:
                out.append(f"parts.{part['id']}.{name}")
    for i, row in enumerate(template["copper"]):
        for name in ("width_mm", "count", "drill_mm", "pitch_mm", "positions_mm", "polygon_mm", "min_mm"):
            if name in row and row[name] is None:
                out.append(f"copper[{i}].{name}")
    return out


# ---------------------------------------------------------------------------
# Validation and the cache
# ---------------------------------------------------------------------------

_NUMBER_LIMIT_MM = 500.0


def _check(condition: bool, where: str, what: str) -> None:
    if not condition:
        raise TemplateError(f"{where}: {what}")


def _keys(row: Any, where: str, required: Iterable[str], optional: Iterable[str] = ()) -> None:
    _check(isinstance(row, dict), where, "must be an object")
    required, optional = set(required), set(optional)
    missing, extra = sorted(required - row.keys()), sorted(row.keys() - required - optional)
    _check(not missing, where, "missing " + ", ".join(missing))
    _check(not extra, where, "unknown key " + ", ".join(extra))


def _number(value: Any, where: str, low: float, high: float) -> float:
    _check(isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(value)
           and low <= value <= high, where, f"must be a number from {low:g} to {high:g}")
    return float(value)


def _point(value: Any, where: str, limit: float = _NUMBER_LIMIT_MM) -> List[float]:
    _check(isinstance(value, list) and len(value) == 2, where, "must be [x, y]")
    return [_number(v, where, -limit, limit) for v in value]


def _text(value: Any, where: str, limit: int, empty: bool = True) -> str:
    _check(isinstance(value, str) and len(value) <= limit and (empty or bool(value.strip())), where,
           f"must be text with {limit} characters or fewer")
    _check(not any(ord(c) < 32 for c in value), where, "must not have control characters")
    return value


def _citations(value: Any, where: str) -> List[dict]:
    _check(isinstance(value, list) and 1 <= len(value) <= 8, where, "needs 1 to 8 citations")
    for i, c in enumerate(value):
        at = f"{where}[{i}]"
        _keys(c, at, ("figure", "page", "section", "text"))
        _check(type(c["page"]) is int and 1 <= c["page"] <= MAX_PDF_PAGES, at, "page must be 1 or more")
        for name in ("figure", "section", "text"):
            _text(c[name], f"{at}.{name}", MAX_CITATION_CHARS)
        _check(bool(c["text"] or c["figure"]), at, "needs text or a figure")
    return value


def canonical_template(template: Any) -> dict:
    """Check a template and put it in the form that the cache keeps."""
    _keys(template, "template", ("copper", "device_kind", "document", "extractor_version", "figure", "mpn", "package",
                                 "parts", "pins", "provider", "reviewed", "unknown"))
    mpn = _text(template["mpn"], "mpn", 100, empty=False)
    at = f"template {mpn}"
    _text(template["package"], f"{at}.package", 60)
    _text(template["device_kind"], f"{at}.device_kind", 40)
    _check(template["provider"] in PROVIDERS, at, "provider must be " + ", ".join(PROVIDERS))
    _check(isinstance(template["reviewed"], bool), at, "reviewed must be true or false")
    _check(type(template["extractor_version"]) is int, at, "extractor_version must be an integer")
    doc = template["document"]
    _keys(doc, f"{at}.document", ("file", "revision", "sha256", "source_url", "title"))
    for name in doc:
        _text(doc[name], f"{at}.document.{name}", 500)
    _check(bool(doc["file"] or doc["source_url"] or doc["title"]), f"{at}.document", "must name the source")
    _check(doc["file"] == "" or not re.search(r"[/\\]", doc["file"]), f"{at}.document.file", "must be a file name")
    if template["figure"] is not None:
        _citations([template["figure"]], f"{at}.figure")

    _check(isinstance(template["pins"], list) and 2 <= len(template["pins"]) <= 2000, at, "needs 2 to 2000 pins")
    numbers, names = set(), set()
    for i, pin in enumerate(template["pins"]):
        where = f"{at}.pins[{i}]"
        _keys(pin, where, ("citation", "function", "name", "number"), ("figure_xy", "position_mm"))
        _text(pin["number"], f"{where}.number", 16, empty=False)
        _text(pin["name"], f"{where}.name", 40, empty=False)
        _check(pin["number"] not in numbers, where, "the pin number occurs two times")
        _check(pin["function"] in PIN_FUNCTIONS, where, "unknown function")
        _citations([pin["citation"]], f"{where}.citation")
        for name, limit in (("figure_xy", 1e5), ("position_mm", _NUMBER_LIMIT_MM)):
            if pin.get(name) is not None:
                _point(pin[name], f"{where}.{name}", limit)
        numbers.add(pin["number"])
        names.add(pin["name"])
    framed = sum(1 for p in template["pins"] if p.get("position_mm") is not None) >= 2

    _check(isinstance(template["parts"], list) and len(template["parts"]) <= 64, at, "parts must be a list of 64 or fewer")
    ids, nodes = set(), set(names)
    for i, part in enumerate(template["parts"]):
        where = f"{at}.parts[{i}]"
        _keys(part, where, ("angle_deg", "citations", "figure_xy", "id", "kind", "max_distance_mm", "near_pins",
                            "position_mm", "role", "side", "terminals", "topology_basis"))
        _check(isinstance(part["id"], str) and re.fullmatch(r"[a-z][a-z0-9_]{0,39}", part["id"]) is not None, where, "bad id")
        _check(part["id"] not in ids, where, "the id occurs two times")
        ids.add(part["id"])
        _text(part["role"], f"{where}.role", 40)
        _check(part["kind"] in PART_KINDS, where, "unknown kind")
        _check(part["topology_basis"] in TOPOLOGY_BASES, where, "unknown topology_basis")
        _check(part["side"] in (None, "same", "opposite"), where, "side must be same, opposite or null")
        _citations(part["citations"], f"{where}.citations")
        _check(isinstance(part["near_pins"], list) and set(map(str, part["near_pins"])) <= numbers, where,
               "near_pins must be pin numbers of the template")
        _check(isinstance(part["terminals"], list) and 2 <= len(part["terminals"]) <= 8, where, "needs 2 to 8 terminals")
        for k, terminal in enumerate(part["terminals"]):
            _keys(terminal, f"{where}.terminals[{k}]", ("node",), ("pad",))
            nodes.add(_text(terminal["node"], f"{where}.terminals[{k}].node", 40, empty=False))
            _text(terminal.get("pad", ""), f"{where}.terminals[{k}].pad", 16)
        if part["position_mm"] is not None:
            _point(part["position_mm"], f"{where}.position_mm")
            _check(framed, where, "position_mm needs position_mm of two or more pins")
        if part["angle_deg"] is not None:
            _number(part["angle_deg"], f"{where}.angle_deg", -360, 360)
            _check(part["position_mm"] is not None, where, "angle_deg needs position_mm")
        if part["figure_xy"] is not None:
            _point(part["figure_xy"], f"{where}.figure_xy", 1e5)
        if part["max_distance_mm"] is not None:
            _number(part["max_distance_mm"], f"{where}.max_distance_mm", 0.01, _NUMBER_LIMIT_MM)

    _check(isinstance(template["copper"], list) and len(template["copper"]) <= 64, at, "copper must be a list of 64 or fewer")
    for i, row in enumerate(template["copper"]):
        where = f"{at}.copper[{i}]"
        _check(isinstance(row, dict) and row.get("type") in COPPER_TYPES, where, "unknown type")
        fields = {"path": ("node", "style", "width_mm"), "pour": ("layer", "node", "polygon_mm"),
                  "thermal_vias": ("count", "drill_mm", "node", "pitch_mm", "positions_mm", "where"),
                  "keepout": ("blocks", "polygon_mm"), "separation": ("from_node", "min_mm", "node")}[row["type"]]
        _keys(row, where, ("type", "citations", *fields))
        _citations(row["citations"], f"{where}.citations")
        for name in ("node", "from_node"):
            if name in row and not (row["type"] == "pour" and row[name] is None):
                _check(row[name] in nodes, where, f"{name} must be a pin name or a node of a part")
        for name in ("width_mm", "drill_mm", "pitch_mm", "min_mm"):
            if row.get(name) is not None:
                _number(row[name], f"{where}.{name}", 0.01, _NUMBER_LIMIT_MM)
        if row["type"] == "path":
            _check(row["style"] in PATH_STYLES, where, "unknown style")
        if row["type"] == "pour":
            _check(row["layer"] in (None, *POUR_LAYERS), where, "unknown layer")
        if row["type"] == "keepout":
            _check(isinstance(row["blocks"], list) and row["blocks"] and set(row["blocks"]) <= set(BLOCKS), where, "bad blocks")
        if row["type"] == "thermal_vias":
            _check(row["where"] in VIA_PLACES, where, "unknown where")
            _check(row["count"] is None or (type(row["count"]) is int and 1 <= row["count"] <= 400), where, "bad count")
            _check((row["where"] == "positions") == (row["positions_mm"] is not None), where,
                   "positions_mm is necessary only if where is positions")
        for name, least in (("polygon_mm", 3), ("positions_mm", 1)):
            if row.get(name) is not None:
                _check(isinstance(row[name], list) and least <= len(row[name]) <= 400, where, f"bad {name}")
                for k, p in enumerate(row[name]):
                    _point(p, f"{where}.{name}[{k}]")
                _check(framed, where, f"{name} needs position_mm of two or more pins")
    _check(template["unknown"] == unknown_values(template), at, "unknown does not agree with the null values")
    return json.loads(json.dumps(template, sort_keys=True, allow_nan=False))


class LayoutTemplateCache:
    """Templates by part number and package. The file is canonical JSON, so the same input gives the same bytes."""

    def __init__(self) -> None:
        self.templates: Dict[Tuple[str, str], dict] = {}

    @staticmethod
    def key(template: dict) -> Tuple[str, str]:
        return template["mpn"].upper(), template["package"].upper()

    def load(self, path: Path) -> None:
        try:
            if path.stat().st_size > MAX_CACHE_BYTES:
                raise TemplateError("the layout cache is too large")
            doc = json.loads(path.read_text(encoding="utf-8"), object_pairs_hook=_no_duplicates,
                             parse_constant=_no_constant)
        except (OSError, UnicodeDecodeError, ValueError, RecursionError) as exc:
            raise TemplateError(f"cannot read the layout cache ({type(exc).__name__}: {exc})") from exc
        _keys(doc, "layout cache", ("kind", "schema_version", "templates"))
        _check(doc["kind"] == TEMPLATE_KIND, "layout cache", f"kind must be {TEMPLATE_KIND}")
        _check(doc["schema_version"] == TEMPLATE_SCHEMA_VERSION and type(doc["schema_version"]) is int,
               "layout cache", f"schema_version must be {TEMPLATE_SCHEMA_VERSION}")
        _check(isinstance(doc["templates"], list), "layout cache", "templates must be a list")
        loaded: Dict[Tuple[str, str], dict] = {}
        for row in doc["templates"]:
            template = canonical_template(row)
            _check(self.key(template) not in loaded, "layout cache", f"{template['mpn']} occurs two times")
            loaded[self.key(template)] = template
        self.templates = loaded

    def text(self) -> str:
        doc = {"kind": TEMPLATE_KIND, "schema_version": TEMPLATE_SCHEMA_VERSION,
               "templates": [self.templates[k] for k in sorted(self.templates)]}
        return json.dumps(doc, indent=1, sort_keys=True, ensure_ascii=False, allow_nan=False) + "\n"

    def save(self, path: Path) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        fd, name = tempfile.mkstemp(prefix=f".{path.name}.tmp.", dir=str(path.parent))
        try:
            with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as out:
                out.write(self.text())
            os.replace(name, path)
        except BaseException:
            Path(name).unlink(missing_ok=True)
            raise

    def find(self, mpn: str) -> List[dict]:
        return [t for (m, _), t in sorted(self.templates.items()) if m == mpn.upper()]

    def put(self, template: dict) -> bool:
        """Store a template. A template that a user corrected stays. Give False if nothing changes."""
        template = canonical_template(template)
        old = self.templates.get(self.key(template))
        if old is not None and (old["reviewed"] or old["provider"] == "user" or old == template):
            return False
        self.templates[self.key(template)] = template
        return True


def _no_duplicates(pairs: List[Tuple[str, Any]]) -> dict:
    out: Dict[str, Any] = {}
    for key, value in pairs:
        if key in out:
            raise ValueError(f"duplicate key {key[:40]}")
        out[key] = value
    return out


def _no_constant(token: str) -> Any:
    raise ValueError(f"{token} is not permitted")


# ---------------------------------------------------------------------------
# Look up one part number
# ---------------------------------------------------------------------------


def names_part(text: str, mpn: str) -> bool:
    """True if the text has the part number, or its base number: the part up to the last digit of a group."""
    upper = text.upper()
    for length in range(len(mpn), 0, -1):
        base = mpn[:length].upper()
        if length < len(mpn) and (length < 5 or not base[-1].isdigit() or mpn[length].isdigit()):
            continue
        if re.search(rf"(?<![A-Z0-9]){re.escape(base)}(?!\d)", upper):
            return True
    return False


def package_codes(texts: Sequence[str], mpn: str, order_rows: Any) -> List[str]:
    """Give the package codes for a part number: from its order row, or from the letters after the digits."""
    codes: List[str] = []
    for text in texts:
        for package, _ in order_rows(text, mpn.upper()):
            codes.extend(p for p in package[:2] if p)
    if codes:
        return sorted(set(codes))
    match = re.fullmatch(r"[A-Z]+\d+(.*)", mpn.upper())
    suffix = match[1] if match else ""
    return sorted({suffix[i:j] for i in range(len(suffix)) for j in range(i + 2, len(suffix) + 1)})


def template_from_pdf(path: Path, mpn: str, order_rows: Any, *, provider: str = "local_pdf", source_url: str = "",
                      timeout_s: float = READ_TIMEOUT_S) -> dict:
    document = read_pdf(path, timeout_s)
    texts = [p["text"] for p in document["pages"]]
    if not any(names_part(t, mpn) for t in texts):
        raise TemplateError(f"{path.name}: The PDF does not name {mpn}")
    revision = ""
    for text in texts[:3]:
        found = re.search(r"\b([A-Z]{3,6}\d?[A-Z0-9]{2,5})\s*[\u2013-]\s*[A-Z]+ \d{4}\s*[\u2013-]\s*REVISED\s*[A-Z]+ \d{4}", text)
        if found:
            revision = " ".join(found[0].split())
            break
    source = {"file": path.name, "provider": provider, "revision": revision,
              "sha256": hashlib.sha256(path.read_bytes()).hexdigest(), "source_url": source_url}
    try:
        return build_template(document, mpn, package_codes(texts, mpn, order_rows), source)
    except TemplateError as exc:
        raise TemplateError(f"{path.name}: {exc}") from exc


# ---------------------------------------------------------------------------
# Download (only if the user asks for it)
# ---------------------------------------------------------------------------

DOWNLOAD_TIMEOUT_S = 60.0
MAX_REDIRECTS = 6


def pdf_name(mpn: str) -> str:
    """Make a file name from a part number. No other text becomes a part of a path."""
    name = re.sub(r"[^A-Z0-9._\-]", "_", mpn.strip().upper()).lstrip(".")[:80]
    if not name:
        raise TemplateError("The part number gives no file name")
    return name + ".pdf"


def _checked_url(url: str) -> Tuple[str, str, str]:
    """Permit https on port 443 only. Give the URL, the host and the request target."""
    try:
        for _ in range(3):  # A distributor can wrap or percent-encode the address more than once.
            if re.match(r"https?%", url, re.I):
                url = unquote(url)
                continue
            inner = parse_qs(urlsplit(url).query).get("gotoUrl")
            if not inner:
                break
            url = inner[0]
        if url.lower().startswith("http://"):
            url = "https://" + url[7:]
        parts = urlsplit(url)
        port = parts.port
    except ValueError as exc:
        raise TemplateError("The datasheet address is not valid") from exc
    if (parts.scheme != "https" or not parts.hostname or port not in (None, 443) or parts.username is not None
            or re.search(r"[\x00-\x20\x7f-\uffff]", url)):
        raise TemplateError("The datasheet address must be a plain https address")
    return url, parts.hostname, (parts.path or "/") + (f"?{parts.query}" if parts.query else "")


def _public_address(host: str) -> str:
    try:
        found = {info[4][0] for info in socket.getaddrinfo(host, 443, type=socket.SOCK_STREAM)}
    except OSError as exc:
        raise TemplateError(f"Cannot find the host {host}") from exc
    if not found or not all(ipaddress.ip_address(a.split("%")[0]).is_global for a in found):
        raise TemplateError(f"The host {host} is not a public address")
    return sorted(found, key=lambda a: (":" in a, a))[0]


class _PinnedConnection(http.client.HTTPSConnection):
    """Connect to the address that was checked. A second lookup of the name could give a different one."""

    def __init__(self, host: str, address: str, timeout: float) -> None:
        super().__init__(host, 443, timeout=timeout, context=ssl.create_default_context())
        self._address = address

    def connect(self) -> None:
        raw = socket.create_connection((self._address, 443), self.timeout)
        self.sock = self._context.wrap_socket(raw, server_hostname=self.host)  # type: ignore[attr-defined]


def _open(host: str, timeout: float) -> http.client.HTTPSConnection:
    return _PinnedConnection(host, _public_address(host), timeout)


def download_pdf(url: str, folder: Path, mpn: str, *, timeout_s: float = DOWNLOAD_TIMEOUT_S,
                 connect: Callable[[str, float], Any] = _open) -> Tuple[Path, str]:
    """Save the PDF at an https address in `folder`. The request has no cookie, no account and no project data."""
    deadline = time.monotonic() + timeout_s
    for _ in range(MAX_REDIRECTS):
        url, host, target = _checked_url(url)
        connection = connect(host, min(20.0, timeout_s))
        try:
            connection.request("GET", target, headers={"Accept": "application/pdf", "User-Agent": "hyperroute-part-data"})
            reply = connection.getresponse()
            if reply.status in (301, 302, 303, 307, 308):
                url = urljoin(url, reply.getheader("Location") or "")
                continue
            if reply.status != 200:
                raise TemplateError(f"{host} gave HTTP {reply.status}. Put the PDF in a folder and use --datasheet-dir")
            chunks, size = [], 0
            while True:
                chunk = reply.read(65536)
                if not chunk:
                    break
                size += len(chunk)
                if size > MAX_PDF_BYTES:
                    raise TemplateError(f"The file from {host} is larger than {MAX_PDF_BYTES // (1024 * 1024)} MiB")
                if time.monotonic() > deadline:
                    raise TemplateError(f"The file from {host} was not complete in {timeout_s:g} s")
                chunks.append(chunk)
        except (OSError, http.client.HTTPException) as exc:
            raise TemplateError(f"Cannot read from {host} ({type(exc).__name__}). "
                                "Put the PDF in a folder and use --datasheet-dir") from exc
        finally:
            connection.close()
        data = b"".join(chunks)
        if not data.startswith(b"%PDF-"):
            raise TemplateError(f"{host} did not give a PDF. Put the PDF in a folder and use --datasheet-dir")
        folder.mkdir(parents=True, exist_ok=True)
        path = folder / pdf_name(mpn)
        fd, name = tempfile.mkstemp(prefix=".download.", dir=str(folder))
        try:
            with os.fdopen(fd, "wb") as out:
                out.write(data)
            os.replace(name, path)
        except BaseException:
            Path(name).unlink(missing_ok=True)
            raise
        return path, url
    raise TemplateError("The datasheet address has too many redirects")


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--read-pdf":
        raise SystemExit(_child_main(sys.argv[2]))
    print("Use tools/part_data_fetch.py --layout-cache FILE", file=sys.stderr)
    raise SystemExit(2)
