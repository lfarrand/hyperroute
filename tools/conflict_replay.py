#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Compare negotiation passes. This tool reads diagnostic grid cells only."""

import argparse
import json
from pathlib import Path
import re
import sys

MAX_PASSES = 4096
MAX_CELLS = 65536
MAX_BYTES = 8 * 1024 * 1024


def integer(n, low=0):
    return type(n) is int and low <= n <= 2147483647


def replay(record, board_sha256=None, rules_sha256=None):
    """Keep each complete snapshot even when the preceding pass is missing."""
    if not isinstance(record, dict) or record.get("schema") != "kr.conflicts.v1":
        raise ValueError("Select a conflict record.")
    result = {"schema": "kr.conflict-diff.v1"}
    for key, expected in (("board_sha256", board_sha256), ("rules_sha256", rules_sha256)):
        value = record.get(key)
        if not isinstance(value, str) or not re.fullmatch("[0-9a-f]{64}", value):
            raise ValueError(f"Invalid {key}.")
        if expected is not None and value != expected:
            raise ValueError(f"The {key} values do not agree.")
        result[key] = value

    last, frames = record.get("last_pass"), record.get("passes")
    truncated = record.get("truncated")
    if (not integer(last) or type(truncated) is not bool or
            not isinstance(frames, list) or len(frames) > MAX_PASSES):
        raise ValueError("Invalid pass limits.")
    snapshots = {}
    remaining = MAX_CELLS
    for frame in frames:
        if not isinstance(frame, dict):
            raise ValueError("Invalid pass.")
        number, status, cells = frame.get("pass"), frame.get("status"), frame.get("cells")
        if (not integer(number, 1) or number > min(last, MAX_PASSES) or number in snapshots or
                status not in ("complete", "truncated", "missing_data") or not isinstance(cells, list)):
            raise ValueError("Invalid pass number, status or cells.")
        remaining -= len(cells)
        if remaining < 0:
            raise ValueError("The record exceeds the cell limit.")
        current = {}
        for row in cells:
            if (not isinstance(row, list) or len(row) != 6 or not all(map(integer, row[:4])) or
                    row[4] not in ("track", "via") or not integer(row[5], 1)):
                raise ValueError("Invalid conflict cell.")
            key = tuple(row[:5])
            if key in current:
                raise ValueError("Duplicate conflict cell.")
            current[key] = row[5]
        snapshots[number] = status, current

    # An unlocated cut can hide any pass. Do not infer a clear position.
    if truncated and last <= MAX_PASSES and not any(s == "truncated" for s, _ in snapshots.values()):
        snapshots = {n: ("missing_data", rows) for n, (_, rows) in snapshots.items()}

    steps = []
    previous = {}
    for number in range(1, min(last, MAX_PASSES) + 1):
        status, current = snapshots.get(number, ("missing_data", {}))
        complete = status == "complete"
        compare = complete and previous is not None
        counts = dict(new=0, persistent=0, cleared=0) if compare else None
        keys = current.keys() | previous.keys() if compare else current.keys()
        changes = []
        for key in sorted(keys):
            before = previous.get(key, 0) if compare else None
            after = current.get(key, 0)
            label = "missing_data"
            if compare:
                label = "cleared" if not after else "persistent" if before else "new"
                counts[label] += 1
            layer, x, y, net, kind = key
            changes.append(dict(layer=layer, x=x, y=y, net=net, kind=kind,
                                before=before, after=after, change=label))
        steps.append(dict(pass_number=number, source=status,
                          status="complete" if compare else "missing_data",
                          count=len(current) if complete else None, counts=counts, cells=changes))
        previous = current if complete else None

    if last > MAX_PASSES:
        steps.append(dict(pass_number=MAX_PASSES + 1, through=last, source="truncated",
                          status="missing_data", count=None, counts=None, cells=[]))
    result.update(steps=steps, truncated=truncated or any(s["source"] == "truncated" for s in steps))
    return result


def html_report(report):
    """Use only validated integers, fixed labels and hexadecimal digits in the page."""
    yield """<!doctype html><html lang="en"><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Negotiation conflicts</title>
<style>
body{font:1rem/1.5 system-ui;margin:auto;padding:1rem;max-width:70rem;color:#15273b}
code{overflow-wrap:anywhere}section{border-top:2px solid #42566a;padding:1rem 0}
a{color:#164e91;padding:.5rem}a:focus{outline:3px solid #ac4600}
svg{width:100%;max-height:26rem;background:#f3f6fa}
table{border-collapse:collapse;width:100%}td,th{padding:.35rem;text-align:left;border-bottom:1px solid #789}
div{overflow:auto}.new{fill:#a23800}.cleared{fill:#096449}.persistent{fill:#254bb1}
.missing_data{fill:#50425b}
</style><main><h1>Negotiation conflicts</h1><p>For review only. Coordinates are grid indices.
Counts show other nets at each position. A dash means that the count is unknown.</p>"""
    for name in ("board_sha256", "rules_sha256"):
        yield f'<p>{name} <code>{report[name]}</code></p>'
    if report["truncated"]:
        yield '<p><strong>The record is truncated.</strong></p>'
    if not report["steps"]:
        yield '<p>No passes in this record.</p>'
    extent = max((max(r["x"], r["y"]) for s in report["steps"] for r in s["cells"]), default=0) or 1
    for index, step in enumerate(report["steps"]):
        number = step["pass_number"]
        title = f'Pass {number}' + (f' to {step["through"]}' if "through" in step else "")
        yield f'<section id="p{number}" tabindex="-1"><h2>{title}</h2><nav aria-label="{title}">'
        if index:
            yield f'<a href="#p{number - 1}">Previous pass</a>'
        if index + 1 < len(report["steps"]):
            yield f'<a href="#p{number + 1}">Next pass</a>'
        yield '</nav>'
        if step["count"] is not None:
            yield f'<p>Contested positions by net and type {step["count"]}</p>'
        if step["counts"] is None:
            yield f'<p><strong>missing_data</strong>. Pass record {step["source"]}. No comparison.</p>'
        else:
            yield '<p>' + ' · '.join(f'{k} {v}' for k, v in step["counts"].items()) + '</p>'
        rows = step["cells"]
        if rows:
            # Use one scale for all passes. The table identifies coincident points.
            yield from plot(rows, title, extent)
            yield f'<div><table><caption>{title} by layer and net</caption><thead><tr>'
            for label in ("Layer", "X", "Y", "Net", "Type", "Before", "After", "Change"):
                yield f'<th scope="col">{label}</th>'
            yield '</tr></thead><tbody>'
            for row in rows:
                yield '<tr>' + ''.join(f'<td>{v if v is not None else "–"}</td>' for v in row.values()) + '</tr>'
            yield '</tbody></table></div>'
        yield '</section>'
    yield '</main></html>'


def plot(rows, title, extent):
    yield ('<svg role="img" viewBox="-10 -10 420 420" xmlns="http://www.w3.org/2000/svg">'
           f'<title>{title} conflict map</title><desc>Squares show tracks. Circles show vias. '
           'The table gives all layers, counts and changes.</desc>')
    for row in rows:
        x, y = (row[k] * 400 // extent for k in ("x", "y"))
        label = f'{row["change"]}, layer {row["layer"]}, net {row["net"]}, {row["kind"]}, {row["after"]} other nets'
        yield f'<g class="{row["change"]}" transform="translate({x} {y})"><title>{label}</title>'
        yield '<circle r="5"/>' if row["kind"] == "via" else '<rect x="-4" y="-4" width="8" height="8"/>'
        yield '</g>'
    yield '</svg>'


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("record", type=Path)
    parser.add_argument("--board-sha256", required=True)
    parser.add_argument("--rules-sha256", required=True)
    parser.add_argument("--html", type=Path, help="Write a separate offline HTML file.")
    parser.add_argument("--json", type=Path, help="Write the summary to this file. The default is stdout.")
    args = parser.parse_args(argv)
    try:
        for path, suffix in ((args.html, ".html"), (args.json, ".json")):
            if path and (path.suffix.lower() != suffix or path.resolve() == args.record.resolve()):
                raise ValueError(f"Select a separate {suffix} file.")
        with args.record.open("rb") as stream:
            data = stream.read(MAX_BYTES + 1)
        if len(data) > MAX_BYTES:
            raise ValueError("The record exceeds 8 MiB.")
        report = replay(json.loads(data), args.board_sha256, args.rules_sha256)
        if args.html:
            with args.html.open("w", encoding="utf-8", newline="\n") as stream:
                stream.writelines(html_report(report))
        if args.json:
            with args.json.open("w", encoding="utf-8", newline="\n") as stream:
                json.dump(report, stream, sort_keys=True)
                stream.write("\n")
        else:
            json.dump(report, sys.stdout, sort_keys=True)
            print()
    except (OSError, ValueError, RecursionError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    main()
