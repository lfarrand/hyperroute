#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Rebuild the four dated documentation charts offline. CI comparisons use benchmark_graph.py."""

import argparse
import json
from html import escape
from pathlib import Path
from statistics import median

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "docs/graphs"
SNAPSHOT = OUT / "2026-12-31.json"
INK, MUTED, LINE = "#102d46", "#405b71", "#dce7ee"
TEAL, BLUE, RUST = "#00796b", "#2460ab", "#ac481c"


class Chart:
    """Fixed layout, opaque paper and text labels that also work without colour."""

    def __init__(self, height, title, caption):
        self.body = [
            f'<svg xmlns="http://www.w3.org/2000/svg" width="1040" height="{height}" '
            f'viewBox="0 0 1040 {height}" role="img" aria-labelledby="title desc">',
            f'<title id="title">{escape(title)}</title><desc id="desc">{escape(caption)}</desc>',
            '<rect width="100%" height="100%" fill="#ffffff"/>',
            '<g font-family="DejaVu Sans, Arial, sans-serif">',
        ]
        self.box(0, 0, 1040, 94, INK)
        self.text(28, 40, title, 26, "#ffffff", bold=True)
        self.text(28, 73, caption, 17, "#ddecfa")

    def box(self, x, y, width, height, fill):
        self.body.append(f'<rect x="{x}" y="{y}" width="{width:.2f}" height="{height}" fill="{fill}"/>')

    def text(self, x, y, value, size=17, fill=INK, anchor="start", bold=False):
        self.body.append(f'<text x="{x}" y="{y}" text-anchor="{anchor}" font-size="{size}" '
                         f'font-weight="{700 if bold else 400}" fill="{fill}">{escape(str(value))}</text>')

    def finish(self):
        return "\n".join([*self.body, "</g>", "</svg>", ""]).encode("utf-8")


def baseline(data):
    rows = data["boards"]
    chart = Chart(382, "StudyPC   /   Default routing on 29 boards",
                  "31 Dec 2026   ·   Ryzen 9 9950X3D2   ·   Windows 11   ·   Ordinary pages   ·   KiCad 10.0.9")
    chart.text(28, 133, "Suite", fill=MUTED)
    for x, name in [(535, "Connected / total"), (655, "Open"), (756, "Full"), (868, "New DRC"), (1010, "Wall time")]:
        chart.text(x, 133, name, 16, MUTED, "end")
    for i, (suite, label) in enumerate([("demo", "KiCad demos"), ("krt", "KRT boards"), (None, "All boards")]):
        group = [r for r in rows if suite is None or r[0] == suite]
        routed, total, drc, seconds = (sum(r[j] for r in group) for j in (2, 3, 4, 5))
        full = sum(r[2] == r[3] and not r[4] for r in group)
        y = 172 + i * 64
        chart.text(28, y, label, 19, bold=True)
        chart.box(28, y + 10, 507, 9, LINE)
        chart.box(28, y + 10, 507 * routed / total, 9, TEAL)
        for x, value in [(535, f"{routed:,} / {total:,}"), (655, total - routed), (756, f"{full}/{len(group)}"),
                         (868, drc), (1010, f"{seconds:.2f} s")]:
            chart.text(x, y, value, 19, INK, "end", i == 2)
    chart.text(28, 359, "One pass after warm-up. Full = all connections made with no new design rule violations.", fill=MUTED)
    return chart.finish()


def screens(data):
    chart = Chart(516, "StudyPC   /   Selected workload timings",
                  "31 Dec 2026   ·   Ryzen 9 9950X3D2 + RX 9070 XT   ·   Ordinary pages   ·   Interleaved medians")
    chart.text(28, 130, "Slot", fill=MUTED)
    chart.text(92, 130, "Workload", fill=MUTED)
    chart.text(481, 130, "Reference time ÷ candidate time", fill=MUTED)
    for i, (slot, _item, name, ref, test) in enumerate(data["screens"]):
        y = 167 + i * 42
        ratio = ref / test
        colour = TEAL if ratio > 1 else RUST
        chart.text(42, y, slot, fill=MUTED)
        chart.text(92, y, name)
        chart.box(481, y - 15, 432, 17, LINE)
        chart.box(481, y - 15, 24 * ratio, 17, colour)
        chart.box(505, y - 19, 2, 25, INK)
        chart.text(1010, y, f"{ratio:.2f}×", 19, colour, "end", True)
    chart.text(28, 462, "Marker = 1×. Higher is faster for that workload. These ratios do not apply to a whole route.", fill=MUTED)
    seconds = data["studio_2048x1400_256spp_ms"] / 1000
    chart.text(28, 494, f"Studio   /   Vulkan ray queries at 2048 × 1400, 256 samples per pixel   ·   {seconds:.3f} s", bold=True)
    return chart.finish()


def field_times(folder, case):
    """Use only the retained exclusive case. The in-use M1 Max 129 grid is excluded."""
    record = json.loads((ROOT / "bench/sweeps" / folder / "item546_fdtd.json").read_bytes())
    if case == "large":
        rows = [r for r in record["samples"] if r["case"] == case]
        arms = ("scalar", "neon", "metal")
    else:
        rows = record["cases"][case]["runs"]
        arms = ("A", "B", "C")
    if len({r["sha256"] for r in rows}) != 1 or any(sum(r["arm"] == a for r in rows) != 5 for a in arms):
        raise ValueError(f"{folder}: expected five matching field results per arm")
    return [median(r["ms"] if "ms" in r else r["seconds"] * 1000
                   for r in rows if r["arm"] == arm) for arm in arms]


def metal():
    chart = Chart(448, "Apple Silicon   /   Binary64 field updates",
                  "30 Dec 2026   ·   Item 546   ·   One warm-up, five rounds   ·   Scalar CPU median ÷ same-Mac median")
    systems = [("M1 Max", "m1max-exclusive-metal-546-212-217", "128"),
               ("M4 Pro", "m4pro-exclusive-metal-546-212-217", "128"),
               ("M5 Max", "m5max-exclusive-metal-202-546-212-217-919", "large")]
    for i, (host, source, case) in enumerate(systems):
        scalar, neon, gpu = field_times("2026-12-30_" + source, case)
        top = 136 + i * 92
        chart.text(28, top + 8, host, 20, bold=True)
        chart.text(28, top + 36, "129 × 129 × 65" if case == "large" else "128 × 128 × 64", 16, MUTED)
        for j, (name, value, colour) in enumerate([("Metal", gpu, BLUE), ("NEON", neon, TEAL)]):
            y = top + j * 32
            chart.text(233, y, name)
            chart.box(318, y - 15, 585, 17, LINE)
            chart.box(318, y - 15, 450 * scalar / value, 17, colour)
            chart.box(768, y - 19, 2, 25, INK)
            chart.text(1010, y, f"{scalar / value:.2f}×", 19, colour, "end", True)
    chart.text(28, 420, "Marker = scalar on that Mac (1×). Grids differ. Compare arms within each host only.", fill=MUTED)
    return chart.finish()


def scaling(data):
    rows = data["scaling"]
    chart = Chart(648, "Tiled video   /   Connections and peak memory",
                  "ub-4   ·   Linux x86-64   ·   Item 294   ·   Repeat and thread parity   ·   Functional scaling only")
    for top, col, unit, limit, colour in [(142, 1, "Input connections", 50000, TEAL),
                                          (389, 4, "Peak RSS in MiB · higher of two 4-thread runs", 10000, BLUE)]:
        chart.text(28, top, unit, 19, bold=True)
        for level in (0, limit // 2, limit):
            y = top + 190 - 140 * level // limit
            chart.text(99, y + 5, f"{level:,}", 15, MUTED, "end")
            chart.box(114, y, 890 if level == 0 else 16, 1, LINE)
        points = [(154 + 160 * i, top + 190 - 140 * row[col] / limit) for i, row in enumerate(rows)]
        curve = " ".join(f"{x},{y:.2f}" for x, y in points)
        chart.body.append(f'<polyline points="{curve}" stroke="{colour}" stroke-width="3" fill="none"/>')
        for (x, y), row in zip(points, rows):
            chart.body.append(f'<circle cx="{x}" cy="{y:.2f}" r="6" fill="{colour}"/>')
            value = f"{row[col]:,.2f}" if col == 4 else f"{row[col]:,}"
            chart.text(x, round(y) - 23, value, 17, INK, "middle", True)
            chart.text(x, top + 216, f"{row[0]}×", 16, MUTED, "middle")
    chart.text(28, 635, "Each step doubles the tile count. The cell limit coarsens the grid as the board grows.", fill=MUTED)
    return chart.finish()


def main(argv=None, out=OUT):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="reject stale or missing SVGs without writing")
    args = parser.parse_args(argv)
    data = json.loads(SNAPSHOT.read_bytes())
    charts = {"studypc-baseline": baseline(data), "studypc-workloads": screens(data),
              "apple-fields": metal(), "video-scaling": scaling(data)}
    stale = []
    for name, image in charts.items():
        path = out / (name + ".svg")
        if args.check:
            if not path.is_file() or path.read_bytes() != image:
                stale.append(path.name)
        else:
            path.write_bytes(image)
    if stale:
        parser.error("regenerate with python tools/qualification_graphs.py: " + ", ".join(stale))


if __name__ == "__main__":
    main()
