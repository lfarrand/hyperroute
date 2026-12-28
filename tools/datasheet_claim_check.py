#!/usr/bin/env python3
"""Check local data sheet claims. Run with SNAPSHOT.json REVIEW.json.

The snapshot has parts keyed by reference and nets keyed by net name. Each
part has order_code (the MPN), package, optional revision, pins (pin to net)
and optional facts. Each net has facts. Include units in numeric fact names.

The review has claims and optional dismissals. A claim has id, ref, pin, net,
order_code, package, document (relative to the review), sha256, page (from 1),
quotation and condition, e.g. {"source":"R1","fact":"ohm","op":"<","value":1000}.
Use source "net" for a net fact. A part source must connect to this net.
The condition is the proposed fault predicate, supplied by the reviewer.
This tool checks it against facts. It does not infer limits from prose.

Use UTF-8 text with form feeds between pages or a PDF readable by the local
layout reader. Cite a full line or the exact statement after the first three
fields of an Item 432 row, Order code|Package|Revision|Statement. Leave the
revision field empty if unknown. Unstructured pages need manual review.

Copy id and dependency_sha256 from a confirmed finding and add a nonempty
reason to dismiss it. Expired dismissals remain visible in the report.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import operator
from pathlib import Path
import sys
import tempfile

import layout_template
from part_data_fetch import strict_json_loads


OPS = {"==": operator.eq, "!=": operator.ne, "<": operator.lt, "<=": operator.le,
       ">": operator.gt, ">=": operator.ge}


def _text(value):
    return isinstance(value, str) and bool(value.strip())


def _digest(value):
    data = json.dumps(value, sort_keys=True, separators=(",", ":"), allow_nan=False)
    return hashlib.sha256(data.encode()).hexdigest()


def _document(root, name):
    # Do not let a record select a URL, network share, drive, or linked file.
    if not _text(name) or any(c in name for c in "\\:\0"):
        return None, []
    path = root
    for segment in name.split("/"):
        if segment in ("", ".", ".."):
            return None, []
        path = path / segment
        if path.is_symlink() or (hasattr(path, "is_junction") and path.is_junction()):
            return None, []
    if not path.is_file():
        return None, []
    with path.open("rb") as stream:
        data = stream.read(layout_template.MAX_PDF_BYTES + 1)
    if len(data) > layout_template.MAX_PDF_BYTES:
        return None, []
    digest = hashlib.sha256(data).hexdigest()
    if path.suffix.lower() != ".pdf":
        return digest, data.decode("utf-8-sig").split("\f")
    # Give the existing PDF reader exactly the bytes that we hashed.
    with tempfile.TemporaryDirectory() as folder:
        copy = Path(folder) / "sheet.pdf"
        copy.write_bytes(data)
        return digest, [p["text"] for p in layout_template.read_pdf(copy)["pages"]]


def _page_check(claim, part, root):
    for key in ("order_code", "package"):
        if not _text(part.get(key)) or part[key] != claim.get(key):
            return "missing_or_wrong_" + key, None
    revision = part.get("revision", "")
    if not isinstance(revision, str) or claim.get("revision", revision) != revision:
        return "wrong_revision", None
    page, quote = claim.get("page"), claim.get("quotation")
    if type(page) is not int or page < 1 or not _text(quote):
        return "missing_page_or_quotation", None
    try:
        digest, pages = _document(root, claim.get("document"))
    except (OSError, UnicodeError, layout_template.TemplateError):
        return "unreadable_document", None
    if digest is None or digest != claim.get("sha256"):
        return "missing_or_wrong_document", digest
    if page > len(pages):
        return "missing_page", digest
    # A match elsewhere on the page cannot qualify another package's words.
    for line in pages[page - 1].splitlines():
        fields = line.split("|", 3)
        if len(fields) != 4 or not fields[3].strip():
            continue
        if [s.strip() for s in fields[:3]] != [part["order_code"], part["package"], revision]:
            continue
        if quote == line or quote == fields[3]:
            return "verified", digest
    return "quotation_not_found_for_part", digest


def _number(value):
    return type(value) is int or (type(value) is float and math.isfinite(value))


def _circuit_check(claim, part, parts, nets):
    pin, net = claim.get("pin"), claim.get("net")
    if not _text(pin) or not _text(net) or part.get("pins", {}).get(pin) != net:
        return "pin_net_unverified", None, None
    condition = claim.get("condition")
    if not isinstance(condition, dict) or set(condition) != {"source", "fact", "op", "value"}:
        return "missing_or_invalid_condition", None, None
    source, fact, op = (condition[k] for k in ("source", "fact", "op"))
    if not all(_text(k) for k in (source, fact, op)) or op not in OPS:
        return "missing_or_invalid_condition", None, None
    if source == "net":
        record = nets.get(net, {})
    else:
        record = parts.get(source, {})
        if net not in record.get("pins", {}).values():
            return "source_not_connected", None, None
    actual = record.get("facts", {}).get(fact)
    expected = condition["value"]
    if not ((_number(actual) and _number(expected)) or
            (_text(actual) and _text(expected) and op in ("==", "!="))):
        return "missing_or_incompatible_fact", None, None
    state = "holds" if OPS[op](actual, expected) else "does_not_hold"
    # The claim already names the verified pin, net and fact. Other pins on
    # the IC and independent measurements must not expire this decision.
    # Keep both ends of a separate component (for example a pull-up).
    connected = None
    if source not in ("net", claim["ref"]):
        connected = {k: v for k, v in record.items() if k != "facts"}
    return state, actual, connected


def _indexed(rows):
    result = {}
    if not isinstance(rows, list):
        raise ValueError("expected a list of records")
    for row in rows:
        if not isinstance(row, dict) or not _text(row.get("id")) or row["id"] in result:
            raise ValueError("each record needs a unique id")
        result[row["id"]] = row
    return result


def _records(rows):
    if not isinstance(rows, dict):
        raise ValueError("expected a map of local records")
    for key, record in rows.items():
        if (not _text(key) or not isinstance(record, dict)
                or not isinstance(record.get("facts", {}), dict)
                or not isinstance(record.get("pins", {}), dict)):
            raise ValueError("invalid local record")
    return rows


def check(snapshot, review, *, root):
    """Return all findings, the status of each dismissal and the unchecked references."""
    if not isinstance(snapshot, dict) or not isinstance(review, dict):
        raise ValueError("expected a snapshot and a review")
    parts = _records(snapshot.get("parts"))
    nets = _records(snapshot.get("nets", {}))
    claims = _indexed(review.get("claims"))
    decisions = _indexed(review.get("dismissals", []))
    for decision in decisions.values():
        if not _text(decision.get("reason")) or not _text(decision.get("dependency_sha256")):
            raise ValueError("each dismissal needs a reason and dependency_sha256")

    unchecked = set(parts)
    incomplete = set()
    findings = []
    current = set()
    for key, claim in sorted(claims.items()):
        ref = claim.get("ref")
        part = parts.get(ref, {}) if _text(ref) else {}
        evidence, digest = _page_check(claim, part, Path(root))
        circuit, actual, source = _circuit_check(claim, part, parts, nets)
        status = "unproven"
        dependency = None
        if evidence == "verified" and circuit in ("holds", "does_not_hold"):
            unchecked.discard(ref)
            status = "not_confirmed"
            if circuit == "holds":
                status = "confirmed"
                properties = {k: v for k, v in part.items() if k not in ("pins", "facts")}
                dependency = _digest([claim, digest, properties, source, actual])
                if key in decisions and decisions[key]["dependency_sha256"] == dependency:
                    current.add(key)
                    status = "dismissed"
        elif _text(ref) and ref in parts:
            incomplete.add(ref)
        findings.append(dict(id=key, claim=claim, status=status, page_check=evidence,
                             circuit_check=circuit, actual=actual, document_sha256=digest,
                             dependency_sha256=dependency))
    dismissals = [dict(row, state="current" if key in current else "expired")
                  for key, row in sorted(decisions.items())]
    return dict(schema="hyperroute-datasheet-claim-check", schema_version=1,
                findings=findings, dismissals=dismissals,
                unchecked_parts=sorted(unchecked | incomplete))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("snapshot", type=Path)
    parser.add_argument("review", type=Path)
    args = parser.parse_args(argv)
    try:
        report = check(strict_json_loads(args.snapshot.read_text(encoding="utf-8")),
                       strict_json_loads(args.review.read_text(encoding="utf-8")),
                       root=args.review.parent)
        print(json.dumps(report, sort_keys=True, indent=2, allow_nan=False))
    except (OSError, ValueError) as error:
        print(f"datasheet_claim_check: {error}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
