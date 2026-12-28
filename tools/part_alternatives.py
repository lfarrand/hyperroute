"""Compare local part records. Run python tools/part_alternatives.py FILE [--html].

In the JSON file, give qty, sellers (a list of names), max_age_seconds and
candidates (a list of parts). To find one exact order code, add mpn.
For an attribute search, omit mpn. In required, give the limits to check.
Use voltage_v, current_a, power_w, temperature_min_c, temperature_max_c
and tolerance_pct. Use integers or decimal text in these units. For an
exact match, use package, footprint and pin_map (pin number to signal name).

Each part has an mpn, the same attribute fields, lifecycle and stock.
Use one stock record per seller name for this part and destination.
Give source, status (live or cached), timestamp (UTC Unix seconds) and
available (units in stock). Do not include units that are on order.
The circle shows supply only. Check the differences before you select a part.
"""

from __future__ import annotations

import argparse
from decimal import Decimal
from html import escape
import json
from pathlib import Path
import re
import time

from part_data_fetch import strict_json_loads


MINIMUM = ("voltage_v", "current_a", "power_w", "temperature_max_c")
MAXIMUM = ("temperature_min_c", "tolerance_pct")
FIELDS = MINIMUM + MAXIMUM + ("package", "footprint", "pin_map")
ORDER = ("green", "amber", "gray", "red")
APPROVAL = "Review the evidence. Select and approve a part before you change the design."


def _text(value):
    return isinstance(value, str) and bool(value) and value.isprintable() and value == value.strip()


def _nonnegative_int(value):
    return type(value) is int and value >= 0


def _valid(field, value):
    if field == "pin_map":
        return isinstance(value, dict) and value and all(
            _text(pin) and _text(signal) for pin, signal in value.items())
    if field in ("package", "footprint"):
        return _text(value)
    if type(value) is not int and not (
            isinstance(value, str) and re.fullmatch(r"[+-]?[0-9]+(?:\.[0-9]+)?", value)):
        return False
    return field.startswith("temperature_") or Decimal(value) >= 0


def _differences(part, required):
    mismatches, missing = [], []
    for field, limit in required.items():
        value = part.get(field)
        if field == "pin_map" and isinstance(value, dict):
            for pin in sorted(limit.keys() | value.keys(), key=str):
                if not _text(pin) or not _text(value.get(pin)):
                    missing.append(f"pin_map.{pin}")
                elif limit.get(pin) != value[pin]:
                    mismatches.append(f"pin_map.{pin}")
        elif not _valid(field, value):
            missing.append(field)
        elif field in MINIMUM:
            if Decimal(value) < Decimal(limit):
                mismatches.append(field)
        elif field in MAXIMUM:
            if Decimal(value) > Decimal(limit):
                mismatches.append(field)
        elif value != limit:
            mismatches.append(field)
    return mismatches, missing


def _stock(record, qty, now, max_age):
    if not isinstance(record, dict) or not _text(record.get("source")):
        return "No source"
    stamp = record.get("timestamp")
    if not _nonnegative_int(stamp) or stamp > now:
        return "Unknown time"
    if now - stamp > max_age:
        return "Stale stock data"
    if record.get("status") not in ("live", "cached") or not _nonnegative_int(record.get("available")):
        return "Unknown stock"
    return "Shortage" if record["available"] < qty else "Sufficient stock"


def _supply(lifecycle, checks):
    if lifecycle == "obsolete":
        return "red", "Obsolete"
    if lifecycle == "nrnd":
        return "red", "Not recommended for new designs (NRND)"
    if lifecycle != "active":
        return "gray", "Unknown lifecycle"
    if "Shortage" in checks:
        return "amber", "At least one seller has insufficient stock"
    if all(reason == "Sufficient stock" for reason in checks):
        return "green", "All required sellers have sufficient stock"
    return "gray", "Stock data is incomplete or stale"


def compare(request, *, now=None):
    """Return a table for review. Keep excluded parts and their evidence separate."""
    if not isinstance(request, dict):
        raise ValueError("Supply a request.")
    qty, sellers = request.get("qty"), request.get("sellers")
    age = request.get("max_age_seconds")
    if not _nonnegative_int(qty) or not qty or not _nonnegative_int(age):
        raise ValueError("Supply a positive quantity and a maximum age of zero or more seconds.")
    if (not isinstance(sellers, list) or not sellers or not all(map(_text, sellers))
            or len(set(sellers)) != len(sellers)):
        raise ValueError("List each required seller once.")
    required = request.get("required")
    if (not isinstance(required, dict) or not required
            or any(k not in FIELDS or not _valid(k, v) for k, v in required.items())):
        raise ValueError("Supply valid limits or physical attributes.")
    low, high = "temperature_min_c", "temperature_max_c"
    if low in required and high in required and Decimal(required[low]) > Decimal(required[high]):
        raise ValueError("Check the required temperature range.")
    parts = request.get("candidates")
    if not isinstance(parts, list) or ("mpn" in request and not _text(request["mpn"])):
        raise ValueError("Supply a list of parts and check the search code.")

    now = int(time.time()) if now is None else now
    if not _nonnegative_int(now):
        raise ValueError("Supply the check time in UTC Unix seconds.")
    matches, excluded = [], []
    for part in parts:
        if not isinstance(part, dict) or not _text(part.get("mpn")):
            raise ValueError("Give each part an exact order code.")
        if "mpn" in request and part["mpn"] != request["mpn"]:
            continue
        mismatches, missing = _differences(part, required)
        lifecycle = part.get("lifecycle")
        lifecycle = lifecycle.casefold() if _text(lifecycle) else "unknown"
        stock = part.get("stock")
        stock = stock if isinstance(stock, dict) else {}
        checks = {name: _stock(stock.get(name), qty, now, age) for name in sellers}
        color, label = _supply(lifecycle, checks.values())
        if color == "red":
            mismatches.append("lifecycle")
        elif lifecycle != "active":
            missing.append("lifecycle")
        for name, reason in checks.items():
            if reason not in ("Shortage", "Sufficient stock"):
                missing.append(f"stock.{name}")
        row = dict(evidence=part, mismatches=mismatches, missing=missing, sellers=checks,
                   circle="●", color=color, label=label, review_required=True)
        if mismatches or missing:
            excluded.append(row)
        else:
            matches.append(row)

    matches.sort(key=lambda row: (ORDER.index(row["color"]), row["evidence"]["mpn"]))
    return dict(qty=qty, sellers=sellers, max_age_seconds=age, checked_at=now,
                required=required, matches=matches, excluded=excluded,
                instruction=APPROVAL, selection_required=True, approval_required=True)


def render_html(report):
    """Show the supply reason in text, including when color is not available."""
    def show(value):
        return escape(json.dumps(value, ensure_ascii=False, sort_keys=True))

    lines = ['<!doctype html><html lang="en"><meta charset="utf-8">',
             '<title>Part comparison</title>', f"<p>{APPROVAL}</p>",
             f"<p>Quantity {report['qty']}. Maximum age {report['max_age_seconds']} s. "
             f"Check time {report['checked_at']} (Unix seconds).</p>",
             f"<p>Required attributes {show(report['required'])}</p>"]
    for key, title in (("matches", "Matches"), ("excluded", "Excluded parts")):
        lines.append(f"<table><caption>{title}</caption><tr><th>Part</th><th>Supply</th>"
                     "<th>Sellers</th><th>Differences</th><th>Missing evidence</th>"
                     "<th>Part evidence</th></tr>")
        for row in report[key]:
            color = "#d99000" if row["color"] == "amber" else row["color"]
            lines.append(f'<tr><th scope="row">{escape(row["evidence"]["mpn"])}</th>'
                         f'<td><span aria-hidden="true" style="color:{color}">{row["circle"]}</span> '
                         f'{row["label"]}</td><td>{show(row["sellers"])}</td>'
                         f'<td>{show(row["mismatches"])}</td><td>{show(row["missing"])}</td>'
                         f'<td>{show(row["evidence"])}</td></tr>')
        lines.append("</table>")
    return "\n".join(lines + ["</html>"])


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("request", type=Path)
    parser.add_argument("--html", action="store_true", help="Show the tables in HTML.")
    args = parser.parse_args(argv)
    try:
        report = compare(strict_json_loads(args.request.read_text(encoding="utf-8")))
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    print(render_html(report) if args.html else json.dumps(report, indent=2, sort_keys=True))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
