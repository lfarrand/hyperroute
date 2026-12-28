"""Compare part data for review. This tool cannot approve data or write a cache.

Run python tools/part_evidence_compare.py request.json [--datasheet FILE].
Use --fetch-pdf URL instead of --datasheet only to request one download.

The JSON request has a "part" object with order_code, package and revision.
Use "required" for a list of objects with attribute and limit. The optional
"distributor" and "manufacturer" lists contain rows. Each row must have
permitted = true, its own part object, attribute, limit (min, typical or max),
value (decimal text), unit, source and field or page. Give conditions as text.
If conditions are absent, the comparison cannot show agreement.

For a local text file, use a form feed between pages. A PDF needs pypdf 5 or
later. Use this table header on each page. Use pipes or tabs between cells.
Order code|Package|Revision|Attribute|Min|Typical|Max|Unit|Conditions
Leave an absent limit empty. A table can also use Limit|Value in place of
Min|Typical|Max. In this second format only, two or more spaces can
separate the cells. The reader does not infer a column or use a file name
as evidence. All rows, including data with cacheable = false, stay in memory.
"""

from __future__ import annotations

import argparse
from decimal import Decimal
import io
import json
from pathlib import Path
import re
import sys

import layout_template
from part_data_fetch import strict_json_loads
from service_isolation import Endpoint, Service, ServiceError, confirm


IDENTITY = ("order_code", "package", "revision")
LIMITS = ("min", "typical", "max")
PREFIX = {"": 0, "p": -12, "n": -9, "u": -6, "µ": -6, "μ": -6,
          "m": -3, "k": 3, "M": 6, "G": 9}
UNITS = {"V": "V", "A": "A", "F": "F", "W": "W", "H": "H", "Hz": "Hz",
         "s": "s", "Ohm": "Ohm", "ohm": "Ohm", "Ω": "Ohm"}
HEAD = ("order code", "package", "revision", "attribute")
TAIL = ("unit", "conditions")


def _text(value):
    if not isinstance(value, str) or not value.strip() or value != value.strip():
        raise ValueError("Supply nonempty text without outer spaces.")
    return value


def _identity(part):
    if not isinstance(part, dict):
        raise ValueError("Supply the part identity.")
    return {key: _text(part.get(key)) for key in IDENTITY}


def _key(row):
    if not isinstance(row, dict) or row.get("limit") not in LIMITS:
        raise ValueError("Select min, typical or max.")
    return _text(row.get("attribute")), row["limit"]


def _convert(value, unit):
    # Shift the decimal point without rounding a long limit to the context precision.
    if not re.fullmatch(r"[+-]?(?:[0-9]+(?:\.[0-9]*)?|\.[0-9]+)(?:[Ee][+-]?[0-9]{1,3})?", _text(value)):
        raise ValueError("Supply one decimal value.")
    prefix = "" if _text(unit) in UNITS else unit[0]
    base = UNITS.get(unit[len(prefix):])
    if base is None or prefix not in PREFIX:
        raise ValueError("Unknown unit.")
    sign, digits, power = Decimal(value).as_tuple()
    shift = PREFIX[prefix]
    number = Decimal((sign, digits, power + shift))
    return dict(value=value, unit=unit, scale_power_10=shift, si_value=str(number), si_unit=base)


def _evidence(row):
    result = _convert(row.get("value"), row.get("unit"))
    result["source"] = _text(row.get("source"))
    if "page" in row:
        if type(row["page"]) is not int or row["page"] < 1:
            raise ValueError("Use page numbers from 1.")
        result["page"] = row["page"]
    if "field" in row or "page" not in row:
        result["field"] = _text(row.get("field"))
    conditions = row.get("conditions")
    result["conditions"] = None if conditions in (None, "") else _text(conditions)
    return result


def _table(page, number, source, part, rows, errors):
    """Read only full rows under a known header on this page."""
    header = separator = None
    found = False
    for line_no, line in enumerate(page.splitlines(), 1):
        if not line.strip():
            continue
        sep = "|" if "|" in line else "\t" if "\t" in line else None
        fields = line.split(sep) if sep else re.split(r" {2,}", line.strip())
        cells = [cell.strip() for cell in fields]
        labels = tuple(cell.lower() for cell in cells)
        # Spaces cannot locate an empty cell in a table with three limits.
        if labels == HEAD + ("limit", "value") + TAIL or (sep and labels == HEAD + LIMITS + TAIL):
            header, separator = labels, sep
            found = True
            continue
        citation = dict(source=source, page=number, line=line_no)
        # A new or damaged header can change the order of the limits.
        # Never apply the old column numbers to the next table.
        if labels[0] == "order code" or labels[1:4] == HEAD[1:]:
            header = None
            found = True
            errors.append(citation)
            continue
        if header is None:
            continue
        if sep != separator or len(cells) != len(header) or not all(cells[:4]):
            header = None
            errors.append(citation)
            continue
        if cells[:3] != list(part.values()):
            continue
        record = dict(zip(header, cells))
        if "limit" in record:
            values = [(record["limit"].lower(), record["value"])]
        else:
            values = [(limit, record[limit]) for limit in LIMITS]
        for limit, value in values:
            if value in ("", "-", "–"):
                continue
            row = dict(record, value=value, limit=limit, source=source, page=number,
                       field=f"line {line_no}, {limit}")
            try:
                key = _key(row)
                item = _evidence(row)
            except ValueError:
                error = dict(citation, attribute=record["attribute"])
                if limit in LIMITS:
                    error["limit"] = limit
                errors.append(error)
            else:
                rows.setdefault(key, []).append(item)
    if not found:
        errors.append(dict(source=source, page=number))


def _download(url, consent):
    """Keep the PDF in memory. Do not send the part record to the service."""
    service = Service(Endpoint(url, "pdf"), consent=consent)
    _, _, data = service.request(None, pdf=url, timeout=layout_template.DOWNLOAD_TIMEOUT_S)
    if not data.startswith(b"%PDF-") or len(data) > layout_template.MAX_PDF_BYTES:
        raise ValueError("The reply is not a permitted PDF.")
    try:
        from pypdf import PdfReader, __version__
        if int(__version__.split(".")[0]) < 5:
            raise ValueError("Use pypdf 5 or later.")
        pages = PdfReader(io.BytesIO(data), strict=True).pages
        if len(pages) > layout_template.MAX_PDF_PAGES:
            raise ValueError("Too many pages.")
        texts = []
        size = 0
        for page in pages:
            text = page.extract_text(extraction_mode="layout")
            size += len(text)
            if size > layout_template.MAX_TEXT_CHARS:
                raise ValueError("Too much text.")
            texts.append(text)
        return texts
    except Exception as exc:
        # A decoder can fail after it reads some pages. Discard all of them.
        raise ValueError(f"Cannot read the PDF ({type(exc).__name__}).") from exc


def _pages(path):
    if path.suffix.lower() == ".pdf":
        return [page["text"] for page in layout_template.read_pdf(path)["pages"]]
    return path.read_text(encoding="utf-8-sig").split("\f")


def _status(distributor, manufacturer, unreadable):
    # Compare each set of conditions separately. Keep all citations for duplicates.
    seen = {}
    for item in distributor + manufacturer:
        conditions = item["conditions"]
        reading = item["si_unit"], Decimal(item["si_value"])
        if seen.setdefault(conditions, reading) != reading:
            return "conflict"
    if distributor and manufacturer:
        if None in seen:
            if len(set(seen.values())) > 1:
                return "conflict"
        elif {d["conditions"] for d in distributor} != {m["conditions"] for m in manufacturer}:
            return "conflict"
    if unreadable:
        return "unreadable_table"
    if not distributor or not manufacturer or None in seen:
        return "missing"
    return "match"


def compare(request, *, datasheet=None, fetch_pdf=None, consent=None):
    """Return evidence for review. Only the caller can request a download."""
    if not isinstance(request, dict) or (datasheet is not None and fetch_pdf is not None):
        raise ValueError("Supply one request and at most one document.")
    part = _identity(request.get("part"))
    required = request.get("required")
    if not isinstance(required, list) or not required:
        raise ValueError("List the required attributes and limits.")
    keys = {_key(row) for row in required}
    evidence = {"distributor": {}, "manufacturer": {}}
    for side, rows in evidence.items():
        records = request.get(side, [])
        if not isinstance(records, list):
            raise ValueError("Supply a list of rows.")
        for row in records:
            if not isinstance(row, dict):
                raise ValueError("Supply a structured row.")
            if row.get("permitted") is not True or _identity(row.get("part")) != part:
                continue
            rows.setdefault(_key(row), []).append(_evidence(row))

    errors = []
    if datasheet is not None or fetch_pdf is not None:
        source = str(datasheet) if datasheet is not None else fetch_pdf
        try:
            pages = (_pages(Path(datasheet)) if datasheet is not None
                     else _download(fetch_pdf, consent))
        except (OSError, ValueError, layout_template.TemplateError) as exc:
            errors.append(dict(source=source, reason=str(exc)))
        else:
            for number, page in enumerate(pages or [""], 1):
                _table(page, number, source, part, evidence["manufacturer"], errors)

    results = []
    for attribute, limit in sorted(keys.union(*evidence.values())):
        key = attribute, limit
        sides = {side: rows.get(key, []) for side, rows in evidence.items()}
        unreadable = any(error.get("attribute", attribute) == attribute
                         and error.get("limit", limit) == limit for error in errors)
        status = _status(**sides, unreadable=unreadable)
        results.append(dict(attribute=attribute, limit=limit, status=status, **sides))
    return dict(part=part, results=results, unreadable_table=errors,
                review_required=True, accepted=False)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("request", type=Path)
    document = parser.add_mutually_exclusive_group()
    document.add_argument("--datasheet", type=Path)
    document.add_argument("--fetch-pdf", metavar="URL")
    args = parser.parse_args(argv)
    try:
        request = strict_json_loads(args.request.read_text(encoding="utf-8"))
        report = compare(request, datasheet=args.datasheet, fetch_pdf=args.fetch_pdf, consent=confirm)
    except (OSError, ValueError, ServiceError) as exc:
        parser.error(str(exc))
    print(json.dumps(report, sort_keys=True, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
