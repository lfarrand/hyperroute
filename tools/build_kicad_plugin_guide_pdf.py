#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Build docs/KICAD_PLUGIN_USER_GUIDE.pdf from docs/KICAD_PLUGIN_USER_GUIDE.md offline.

Reuses the local Markdown-to-HTML and headless Chromium PDF pipeline in
tools/build_gui_guide_pdf.py with a dedicated KiCad Plug-in cover page,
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

TOOLS_DIR = Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import build_gui_guide_pdf as gui_pdf  # noqa: E402
import check_version  # noqa: E402

ROOT = Path(check_version.ROOT)
DEFAULT_MD = ROOT / "docs" / "KICAD_PLUGIN_USER_GUIDE.md"
DEFAULT_PDF = ROOT / "docs" / "KICAD_PLUGIN_USER_GUIDE.pdf"

PLUGIN_PRINT_CSS = """
.toc-list li { padding-block: 0.58rem; }
main { line-height: 1.44; }
main h2.section-heading, #read-the-route-preview-window, #what-each-tab-controls {
  break-before: page;
  margin-block-start: 0;
}
main h2:is([id^="4-"], [id^="15-"]) {
  break-before: auto;
  margin-block-start: 1.15rem;
}
main :is(th, td) { overflow-wrap: normal; }
main td code { white-space: nowrap; }
main th:first-child { width: 23%; }
h2[id^="4-"] + p + .table-wrap th:first-child { width: 31%; }
h2[id^="13-"] + p + .table-wrap th:first-child { width: 37%; }
h2[id^="12-"] ~ .figure-shot img {
  display: block;
  max-height: 136mm;
  object-fit: contain;
}
@media screen {
  body { max-width: 900px; margin-inline: auto; }
}
"""


def build_plugin_html(md_path: Path, version: str) -> str:
    """Compile the KiCad Plug-in Markdown guide into self-contained print HTML."""
    md_path = md_path.resolve()
    md_text = md_path.read_text(encoding="utf-8")
    title, body_html, toc = gui_pdf.md_to_html_body(md_text, md_path.parent)
    hero_path = md_path.parent / "images" / "kicad-plugin-guide" / "02-route-preview-dialog.png"
    if not hero_path.is_file():
        raise FileNotFoundError(f"Hero screenshot missing: {hero_path}")
    base_doc = gui_pdf.build_html_document(title, body_html, toc, version, hero_path)
    esc_ver = html.escape(version)
    cover = f"""<section class="cover">
  <div>
    <span class="cover-badge">HYPERROUTE KICAD PLUG-IN · v{esc_ver}</span>
    <h1>{html.escape(title)}</h1>
    <p class="cover-sub">Route a board, check proposed copper and find out why a connection is still open in KiCad 10.</p>
    <div class="cover-hero">
      <img src="{hero_path.as_uri()}" alt="HyperRoute KiCad 10 IPC Route Preview dialog">
    </div>
  </div>
  <div>
    <div class="cover-grid">
      <div class="cover-pill"><strong>KiCad 10 IPC API</strong><span>Install the plug-in and choose from six PCB Editor actions.</span></div>
      <div class="cover-pill"><strong>Preview &amp; Undo</strong><span>Review DRC errors and reverse a routing commit in one step.</span></div>
      <div class="cover-pill"><strong>Routing settings</strong><span>Compare routes, guide a net and inspect differential pairs.</span></div>
    </div>
    <div class="cover-footer">
      <span>Windows x86-64 · macOS arm64 · Linux x86-64</span>
      <span>docs/KICAD_PLUGIN_USER_GUIDE.md · v{esc_ver}</span>
    </div>
  </div>
</section>"""
    base_doc = base_doc.replace("HyperRoute Desktop GUI User Guide", "HyperRoute KiCad Plug-in User Guide", 1)
    base_doc = base_doc.replace("</style>", PLUGIN_PRINT_CSS + "\n</style>", 1)
    before, _, rest = base_doc.partition('<section class="cover">')
    _, end, after = rest.partition("</section>")
    if not end:
        raise ValueError("Missing cover section in the shared guide template")

    # The shared renderer resolves image sources to file URIs. Embed only this
    # guide's assets so the HTML is portable and contains no workstation paths.
    assets = {p.as_uri(): p for p in hero_path.parent.iterdir() if p.suffix in {".png", ".svg"}}

    def embed(match):
        image = assets.get(match[1])
        if image is None:
            raise ValueError("Expected a PNG or SVG in images/kicad-plugin-guide")
        mime = "image/png" if image.suffix == ".png" else "image/svg+xml"
        data = base64.b64encode(image.read_bytes()).decode("ascii")
        return f'<img src="data:{mime};base64,{data}"'

    return re.sub(r'<img src="([^"]+)"', embed, before + cover + after)


def build_pdf(
    md_path: Path = DEFAULT_MD,
    pdf_path: Path = DEFAULT_PDF,
    *,
    html_only: Path | None = None,
    version: str | None = None,
) -> Path:
    """Render docs/KICAD_PLUGIN_USER_GUIDE.pdf offline using local Chromium/Playwright."""
    ver = version or check_version.cmake_version((ROOT / "CMakeLists.txt").read_text(encoding="utf-8"))
    if ver is None:
        raise ValueError("no project(... VERSION x.y.z) in CMakeLists.txt")
    html_doc = build_plugin_html(md_path, ver)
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
    out = build_pdf(args.input, args.output, html_only=args.html_only).resolve()
    print(f"Wrote {out} ({out.stat().st_size:,} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
