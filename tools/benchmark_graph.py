#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Build the README comparison from the two merged benchmark JSON files of one run."""
from __future__ import annotations

import json
import math
import os
import re
from dataclasses import dataclass
from html import escape
from pathlib import Path

from bench import DEMOS
from drc_physical_compare import evaluate_saved_drc


NAMES = {"hyperroute": "HyperRoute", "freerouting": "Freerouting", "fastroute": "fastroute",
         "autoroute": "AutoRoute", "krt": "KiCad Routing Tools", "pcb-routing": "pcb-routing",
         "tscircuit": "tscircuit", "tracemaker": "TraceMaker", "gpuroute": "gpuroute",
         "topola": "Topola", "gridless": "GridLess", "kelvin": "Kelvin"}


def suites():
    manifest = Path(__file__).resolve().parents[1] / "bench/corpus/krt/corpus.json"
    return {"demos": [Path(d).name for d in DEMOS],
            "krt-boards": [b["board"] for b in json.loads(manifest.read_bytes())["boards"]]}


@dataclass
class Result:
    total: int = 0
    routed: int = 0
    scored: int = 0
    clean: int = 0
    errors: int = 0
    timeouts: int = 0
    tracks: int = 0
    vias: int = 0
    seconds: float | None = 0.0
    version: str = ""


def summarize(boards, rows, *, require_physical=False):
    """Compare the full suite. Charge failed attempts but never invent missing times."""
    by_pair = {}
    for row in rows:
        key = row["label"], row["board"]
        if key in by_pair or key[0] not in NAMES or key[1] not in boards:
            raise ValueError(f"Unexpected or duplicate result for {key}")
        by_pair[key] = row
    results = {label: Result() for label in NAMES}
    for board in boards:
        ref = by_pair.get(("hyperroute", board), {})
        if "error" in ref or not ref.get("score"):
            raise ValueError(f"Missing HyperRoute score for {board}")
        baseline = ref["score"]
        for label, result in results.items():
            row = by_pair.get((label, board), {})
            result.total += baseline["connections"]
            result.timeouts += int(bool(row.get("timed_out") or row.get("error") == "timeout"))
            # Version strings originate in third-party build jobs. Keep only plain text.
            if row.get("router_version"):
                version = re.sub(r"[^A-Za-z0-9 ._()+-]", "", str(row["router_version"]))[:80]
                if result.version and result.version != version:
                    raise ValueError(f"Mixed versions for {label}")
                result.version = version
            seconds = row.get("route_seconds")
            if seconds is None or ("error" in row and seconds == 0):
                # bench.merge_rows fills in missing boards with a zero-second error.
                result.seconds = None
            elif type(seconds) not in (int, float) or not math.isfinite(seconds) or seconds < 0:
                raise ValueError(f"Invalid route time for {label} on {board}")
            elif result.seconds is not None:
                result.seconds += seconds
            if "error" in row or not row.get("score"):
                continue
            score = row["score"]
            ev = evaluate_saved_drc(row, allow_legacy=not require_physical)
            if (any(score.get(k) != baseline.get(k) for k in ("connections", "off_board"))
                    or ev.unknown
                    or any(type(n) is not int or n < 0 for n in
                           (score["connections"], row["copper"]["tracks"], row["copper"]["vias"]))
                    or type(score["routed"]) is not int or score["routed"] > score["connections"]):
                raise ValueError(f"Inconsistent or invalid score for {label} on {board}")
            result.scored += 1
            result.routed += score["routed"]
            result.errors += ev.count
            result.clean += int(score["routed"] == score["connections"]
                                and (ev.qualified if require_physical else ev.clean)
                                and (label != "kelvin" or row.get("status") == "complete"))
            result.tracks += row["copper"]["tracks"]
            result.vias += row["copper"]["vias"]
    if not any(r.scored for name, r in results.items() if name != "hyperroute"):
        raise ValueError("No competing router produced a score")
    return results


def render(groups, revision, run_url):
    """Only trusted names and validated numbers go into the image. Keep the table readable as text."""
    width, header, row_h = 1040, 80, 42
    panel = 83 + row_h * len(NAMES)
    height = header + len(groups) * panel + 87
    svg = [f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {width} {height}" '
           f'width="{width}" height="{height}" role="img" aria-labelledby="title desc">',
           '<title id="title">HyperRoute and eleven other autorouters</title>',
           '<desc id="desc">KiCad connections, clean boards, new DRC errors, timeouts and routing time. '
           'The accompanying table gives the values and versions.</desc>',
           '<rect width="100%" height="100%" fill="#ffffff"/>',
           '<g font-family="DejaVu Sans, Arial, sans-serif" font-size="16" fill="#152e43">']

    def text(x, y, value, size=16, color="#152e43", weight=400, anchor="start"):
        svg.append(f'<text x="{x}" y="{y}" font-size="{size}" fill="{color}" font-weight="{weight}" '
                   f'text-anchor="{anchor}">{escape(str(value))}</text>')

    def bar(x, y, length, h, color):
        svg.append(f'<rect x="{x}" y="{y}" width="{length:.2f}" height="{h}" rx="4" fill="{color}"/>')

    bar(0, 0, width, header, "#112e43")
    text(26, 36, "Autorouter comparison", 26, "#ffffff", 700)
    text(27, 61, "KiCad connectivity and design rule checks", 16, "#c9dde6")
    text(1012, 48, f"HyperRoute  /  {revision[:8]}", 17, "#76ead7", 700, "end")
    md = ["# Autorouter comparison", "", f"HyperRoute {revision[:8]} · [Benchmark run]({run_url})", ""]
    for index, (title, count, off, results) in enumerate(groups):
        top = header + index * panel
        text(26, top + 32, title, 21, weight=700)
        text(1012, top + 31, f"{count} boards   ·   {off:,} off-board connections excluded",
             15, "#486076", anchor="end")
        text(27, top + 64, "Router", 15, "#486076", 700)
        text(230, top + 64, "Connected / total", 15, "#486076", 700)
        for x, name in [(613, "Clean"), (718, "New DRC"), (808, "Scored"), (904, "Timeouts"), (1011, "Time (s)")]:
            text(x, top + 64, name, 15, "#486076", 700, "end")
        md.extend([f"## {title}", "", f"{count} boards. {off:,} off-board connections excluded.", "",
                   "| Router | Version | Scored | Connected / total | Clean | New DRC | Timeouts | Time (s) | Tracks | Vias |",
                   "|---|---|---:|---:|---:|---:|---:|---:|---:|---:|"])
        for i, (label, r) in enumerate(results.items()):
            y = top + 76 + i * row_h
            ours = label == "hyperroute"
            color = "#006859" if ours else "#152e43"
            weight = 700 if ours else 400
            if ours or i % 2 == 0:
                bar(14, y, 1012, row_h - 2, "#dcf7ee" if ours else "#f2f6fa")
            text(27, y + 26, NAMES[label], 17, color, weight)
            if r.scored:
                ratio = r.routed / r.total if r.total else 0
                bar(230, y + 14, 137, 12, "#dce4ed")
                bar(230, y + 14, 137 * max(0, ratio), 12, "#007d6b" if ours else "#6987a6")
                text(551, y + 26, f"{r.routed:,}/{r.total:,}  {ratio:.1%}", 15, color, weight, "end")
            else:
                text(230, y + 26, "No result", 16, "#526477")
            errors = f"{r.errors:,}" if r.scored else "—"
            seconds = f"{r.seconds:,.1f}" if r.seconds is not None else "—"
            clean = r.clean if r.scored else "—"
            for x, value in [(613, clean), (718, errors), (808, f"{r.scored}/{count}"),
                             (904, r.timeouts), (1011, seconds)]:
                text(x, y + 26, value, 16, "#a43216" if x == 718 and r.errors else color, weight, "end")
            version = revision[:8] if ours else r.version or "—"
            connected = f"{r.routed}/{r.total}" if r.scored else "No result"
            md.append(f"| {NAMES[label]} | {version} | {r.scored}/{count} | {connected} | {clean} | "
                      f"{errors} | {r.timeouts} | {seconds} | {r.tracks if r.scored else '—'} | "
                      f"{r.vias if r.scored else '—'} |")
        md.append("")
    notes = ["Clean boards have all connections and no new DRC errors. DRC counts cover scored boards only.",
             "Missing boards add no connections. Times include failed attempts and timeouts (1,200 s cap per board).",
             "Each router ran on separate shared GitHub runners. A dash means the measurement is incomplete."]
    for i, note in enumerate(notes):
        text(26, height - 61 + i * 23, note, 15, "#42586d")
    svg.append("</g></svg>")
    md.extend(notes + ["", "A timed-out router can still score if it saved usable copper. "
                       "Tracks and vias count the scored boards only. Times include startup and exclude KiCad "
                       "export, import and DRC. They do not measure speed on the PC. "
                       "The run summary lists each board and runner."])
    return "\n".join(svg) + "\n", "\n".join(md) + "\n"


def build(folder, output, revision, repository, run_id):
    groups = []
    for suite, boards in suites().items():
        rows = json.loads((folder / f"benchmark-{suite}.json").read_bytes())
        results = summarize(boards, rows)
        off = sum(r["score"]["off_board"] for r in rows if r["label"] == "hyperroute")
        groups.append(("KiCad demos" if suite == "demos" else "KiCad Routing Tools corpus", len(boards), off, results))
    svg, table = render(groups, revision, f"https://github.com/{repository}/actions/runs/{run_id}")
    output.mkdir(parents=True, exist_ok=True)
    (output / "summary.svg").write_text(svg, encoding="utf-8")
    (output / "README.md").write_text(table, encoding="utf-8")


if __name__ == "__main__":
    build(Path.cwd(), Path("chart"), os.environ["GITHUB_SHA"], os.environ["GITHUB_REPOSITORY"],
          os.environ["GITHUB_RUN_ID"])
