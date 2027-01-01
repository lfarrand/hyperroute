#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Build the CLI guide from local Markdown and images. Only PDF output needs Playwright."""
from __future__ import annotations

import argparse
import base64
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_MD = ROOT / "docs" / "CLI_USER_GUIDE.md"
DEFAULT_PDF = DEFAULT_MD.with_suffix(".pdf")

sys.path.insert(0, str(ROOT / "tools"))
import build_gui_guide_pdf as guide  # noqa: E402
import check_version  # noqa: E402


CLI = guide.PrintEdition(
    badge="HYPERROUTE CLI",
    subtitle="Route a KiCad board, check the copper and use the results in a build script.",
    hero_alt="PowerShell showing the environment check and a completed ten-connection route",
    cards=(
        ("First route", "Choose a file format and route the two-layer bus."),
        ("Board checks", "Read the audit, trace a finding and check the design in KiCad."),
        ("Automation", "Use JSON reports, job files and process exit codes."),
    ),
    source="docs/CLI_USER_GUIDE.md",
    page_starts='main h2:not([id^="1-"], [id^="2-"]), #inspect-the-copper, #screen-for-emc-risks',
    extra_css="""
.cover h1 { font-size: 48pt; max-inline-size: 13ch; }
.cover-sub { margin-block: 1.6rem 4rem; }
.cover-hero { margin-block-start: 3rem; }
.toc-list li { padding-block: 0.78rem; }
main { line-height: 1.43; }
main h2 { font-size: 16pt; }
main h3 { font-size: 12pt; margin-block-start: 0.9rem; }
main .figure { margin-block: 0.65rem; }
main pre { line-height: 1.35; }
main pre code { font-size: 9pt; }
main th, main td { overflow-wrap: normal; }
main th, main td:first-child, #exit-code-reference + .table-wrap td:nth-child(2),
main .table-wrap:first-of-type td:nth-child(2) { white-space: nowrap; }
main td code { overflow-wrap: anywhere; }
main .figure-shot { margin-inline: 2%; }
main p:has(+ pre) { break-after: avoid; }
""",
)


def build_html(source: Path) -> str:
    """Check the Markdown contents and embed local images in one portable HTML file."""
    source = source.resolve()
    version = check_version.cmake_version((ROOT / "CMakeLists.txt").read_text(encoding="utf-8"))
    if not version:
        raise ValueError("missing project version in CMakeLists.txt")
    md = source.read_text(encoding="utf-8")
    if not md.startswith("# HyperRoute CLI User Guide\n"):
        raise ValueError("missing CLI guide title")
    title, body, toc = guide.md_to_html_body(md, source.parent)
    contents = md.partition("## Contents\n")[2].partition("\n---")[0]
    links = re.findall(r"^\d+\. \[([^\]]+)\]\(#([^)]+)\)$", contents, re.MULTILINE)
    expected = [(label.removeprefix(f"{i}. "), sid) for i, (sid, label) in enumerate(toc, 1)]
    if not toc or links != expected:
        raise ValueError("Markdown contents must match the numbered section headings")
    images = source.parent / "images" / "cli-guide"
    hero = images / "01-cli-doctor-and-route.png"
    doc = guide.build_html_document(title, body, toc, version, hero, edition=CLI)
    ids = re.findall(r' id="([^"]+)"', doc)
    if len(ids) != len(set(ids)) or set(re.findall(r'href="#([^"]+)"', doc)) - set(ids):
        raise ValueError("duplicate heading or missing internal link destination")
    if re.search(r"\x00|TOK\d+|```", doc):
        raise ValueError("unrendered Markdown or placeholder in guide")

    assets = {p.as_uri(): p for p in images.glob("*") if p.suffix in {".png", ".svg"}}
    for uri in set(re.findall(r'<img src="([^"]+)"', doc)):
        if uri not in assets:
            raise ValueError(f"expected a local PNG or SVG in {images}: {uri}")
        path = assets[uri]
        mime = "image/png" if path.suffix == ".png" else "image/svg+xml"
        encoded = base64.b64encode(path.read_bytes()).decode("ascii")
        doc = doc.replace(f'src="{uri}"', f'src="data:{mime};base64,{encoded}"')
    return doc


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", type=Path, default=DEFAULT_MD, help="Markdown source")
    parser.add_argument("--output", type=Path, help="Destination (default docs/CLI_USER_GUIDE.pdf or .html)")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--check", action="store_true", help="Check the source, contents and images without writing")
    mode.add_argument("--html-only", action="store_true", help="Write standalone HTML without starting a browser")
    args = parser.parse_args(argv)
    if args.check and args.output:
        parser.error("--check does not write --output")

    suffix = ".html" if args.html_only else ".pdf"
    output = (args.output or DEFAULT_PDF.with_suffix(suffix)).resolve()
    if output.suffix.lower() != suffix or output == args.input.resolve():
        parser.error(f"choose a separate {suffix} output file")
    try:
        doc = build_html(args.input)
        if args.check:
            print("CLI guide source, contents and images checked.")
            return 0
        output.parent.mkdir(parents=True, exist_ok=True)
        if args.html_only:
            output.write_bytes(doc.encode("utf-8"))
        else:
            guide.render_pdf(doc, output)
        print(f"Wrote {output} ({output.stat().st_size:,} bytes)")
        return 0
    except (OSError, ValueError, ImportError) as exc:
        parser.exit(1, f"{parser.prog}: {exc}\n")


if __name__ == "__main__":
    raise SystemExit(main())
