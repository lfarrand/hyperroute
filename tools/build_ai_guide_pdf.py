#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Build docs/AI_USER_GUIDE.pdf from docs/AI_USER_GUIDE.md offline.

Reuses the local Markdown-to-HTML and headless Chromium PDF pipeline in
tools/build_gui_guide_pdf.py with a dedicated HyperRoute Local AI cover page,
running headers, and print-tuned table/pagination rules. No external network
requests are made.
"""
from __future__ import annotations

import argparse
import base64
import html
from pathlib import Path
import re
import sys
from urllib.parse import urlsplit
from urllib.request import url2pathname

TOOLS_DIR = Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import build_gui_guide_pdf as gui_pdf  # noqa: E402
import check_version  # noqa: E402

ROOT = Path(check_version.ROOT)
DEFAULT_MD = ROOT / "docs" / "AI_USER_GUIDE.md"
DEFAULT_PDF = ROOT / "docs" / "AI_USER_GUIDE.pdf"

AI_PRINT_CSS = """
@page { @top-left { content: "HyperRoute Local AI User Guide"; } }
main h2.section-heading { break-before: page; margin-block-start: 0; }
main hr { display: none; }
.toc-list li { padding-block: 0.76rem; }
main { overflow-wrap: normal; word-break: normal; }
main li { margin-bottom: 0.34rem; }
main .table-wrap { break-inside: avoid; }
table { table-layout: fixed; }
th, td { overflow-wrap: normal; word-break: normal; padding: 0.36rem 0.48rem; }
th:first-child { width: 26%; }
[id^="11-"] ~ .table-wrap th:nth-child(2):not(:last-child) { width: 11%; }
pre code { font-size: 8pt; }
.cover h1 { margin-top: 1.6rem; }
.cover-hero { margin-block-start: 4rem; }
.cover-hero img { width: 100%; }
.cover-grid { margin-block-end: 2rem; }
.figure-shot img { max-height: 106mm; object-fit: contain; }
"""


def build_ai_html(md_path: Path, version: str) -> str:
    """Compile the Local AI Markdown guide into self-contained print HTML."""
    md_path = md_path.resolve()
    md_text = md_path.read_text(encoding="utf-8")
    if not md_text.startswith("# "):
        raise ValueError("Expected a guide title on the first line")
    title, body_html, toc = gui_pdf.md_to_html_body(md_text, md_path.parent)
    hero_path = md_path.parent / "images" / "ai-guide" / "ill-01-local-vs-frontier-ai.svg"
    if not hero_path.is_file():
        raise FileNotFoundError(f"Missing cover illustration: {hero_path}")
    base_doc = gui_pdf.build_html_document(title, body_html, toc, version, hero_path)
    esc_ver = html.escape(version)
    cover = f"""<section class="cover">
  <div>
    <span class="cover-badge">HYPERROUTE LOCAL AI · v{esc_ver}</span>
    <h1>{html.escape(title)}</h1>
    <p class="cover-sub">Check a board fact, compare local and hosted models, and decide when a proposed change has enough evidence.</p>
    <div class="cover-hero">
      <img src="{hero_path.as_uri()}" alt="HyperRoute Local AI versus Frontier Cloud AI architecture comparison">
    </div>
  </div>
  <div>
    <div class="cover-grid">
      <div class="cover-pill"><strong>Start with the board</strong><span>Test the pad count on a tutorial net without installing a model.</span></div>
      <div class="cover-pill"><strong>Review the evidence</strong><span>Check citations, scope and rule results before applying an edit.</span></div>
      <div class="cover-pill"><strong>Check the release</strong><span>See why none of the four Round 5 language models qualified.</span></div>
    </div>
    <div class="cover-footer">
      <span>Engineering guide · 31 December 2026</span>
      <span>docs/AI_USER_GUIDE.md · v{esc_ver}</span>
    </div>
  </div>
</section>"""
    base_doc = base_doc.replace("</style>", AI_PRINT_CSS + "\n</style>", 1)
    before, marker, rest = base_doc.partition('<section class="cover">')
    _, end, after = rest.partition("</section>")
    if not marker or not end:
        raise ValueError("Missing cover in the shared print template")

    # The shared renderer uses local file URLs. Keep HTML exports portable too.
    def embed(match: re.Match[str]) -> str:
        asset = Path(url2pathname(urlsplit(match[1]).path)).resolve()
        if not asset.is_relative_to(hero_path.parent) or asset.suffix not in {".png", ".svg"}:
            raise ValueError(f"Unexpected guide image: {asset.name}")
        mime = "image/png" if asset.suffix == ".png" else "image/svg+xml"
        encoded = base64.b64encode(asset.read_bytes()).decode("ascii")
        return f'<img src="data:{mime};base64,{encoded}"'

    return re.sub(r'<img src="(file:[^"]+)"', embed, before + cover + after)


def build_pdf(
    md_path: Path = DEFAULT_MD,
    pdf_path: Path = DEFAULT_PDF,
    *,
    html_only: Path | None = None,
    version: str | None = None,
) -> Path:
    """Render docs/AI_USER_GUIDE.pdf offline using local Chromium/Playwright."""
    ver = version or check_version.cmake_version((ROOT / "CMakeLists.txt").read_text(encoding="utf-8"))
    if not ver:
        raise ValueError("no project(... VERSION x.y.z) in CMakeLists.txt")
    html_doc = build_ai_html(md_path, ver)
    if html_only is not None:
        html_only.parent.mkdir(parents=True, exist_ok=True)
        html_only.write_text(html_doc, encoding="utf-8", newline="\n")
        return html_only
    gui_pdf.render_pdf(html_doc, pdf_path)
    return pdf_path


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", type=Path, default=DEFAULT_MD, help="Input Markdown file")
    parser.add_argument("--output", type=Path, default=DEFAULT_PDF, help="Output PDF file")
    parser.add_argument("--html-only", type=Path, default=None, help="Write standalone HTML only (skip Chromium)")
    args = parser.parse_args(argv)
    out = build_pdf(args.input, args.output, html_only=args.html_only)
    print(f"Wrote {out} ({out.stat().st_size:,} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
