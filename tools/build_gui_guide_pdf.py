#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Build docs/GUI_USER_GUIDE.pdf offline from docs/GUI_USER_GUIDE.md.

Uses a self-contained Markdown-to-HTML compiler and local headless Chromium /
Chrome / Edge via Playwright (offline, no external CDN fonts or scripts) to
produce a print-ready PDF with cover page, running page numbers, embedded real
GUI screenshots, and crisp inline SVG illustrations.
"""
from __future__ import annotations

import argparse
from dataclasses import dataclass
import html
import os
from pathlib import Path
import re
import shutil
import sys
import tempfile

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_MD = ROOT / "docs" / "GUI_USER_GUIDE.md"
DEFAULT_PDF = ROOT / "docs" / "GUI_USER_GUIDE.pdf"

sys.path.insert(0, str(ROOT / "tools"))
import check_version  # noqa: E402


def slugify(text: str) -> str:
    s = re.sub(r"`([^`]+)`", r"\1", text).strip().lower()
    s = re.sub(r"[^a-z0-9\s-]", "", s)
    return re.sub(r"\s", "-", s)


def render_inline(text: str) -> str:
    """Convert inline Markdown (code, bold, italic, links, kbd) safely to HTML."""
    tokens: list[str] = []

    def stash(fragment: str) -> str:
        idx = len(tokens)
        tokens.append(fragment)
        return f"\x00TOK{idx}\x00"

    def repl_code(m: re.Match[str]) -> str:
        raw = m.group(1)
        if re.fullmatch(r"(?:(?:Ctrl|Cmd|Shift|Alt)\+)*(?:[A-Z0=+-]|Space|Esc|Delete|Backspace|Scroll|Click)", raw):
            return stash(f"<kbd>{html.escape(raw)}</kbd>")
        return stash(f"<code>{html.escape(raw)}</code>")

    text = re.sub(r"`([^`]+)`", repl_code, text)

    def repl_link(m: re.Match[str]) -> str:
        label = html.escape(m.group(1))
        href = html.escape(m.group(2), quote=True)
        if not href.startswith("#"):
            # Never embed a file URL from the temporary print directory.
            kind = "tree" if href.endswith("/") else "blob"
            href = f"https://github.com/lfarrand/hyperroute/{kind}/main/docs/{href}"
        return stash(f'<a href="{href}">{label}</a>')

    text = re.sub(r"\[([^\]]+)\]\(([^)]+)\)", repl_link, text)
    text = html.escape(text)
    text = re.sub(r"\*\*([^*]+)\*\*", r"<strong>\1</strong>", text)
    text = re.sub(r"\*([^*]+)\*", r"<em>\1</em>", text)

    for idx in range(len(tokens) - 1, -1, -1):
        text = text.replace(f"\x00TOK{idx}\x00", tokens[idx])
    return text


def md_to_html_body(md_text: str, base_dir: Path) -> tuple[str, str, list[tuple[str, str]]]:
    """Compile the structured GUI User Guide Markdown into semantic HTML."""
    lines = md_text.splitlines()
    out: list[str] = []
    toc: list[tuple[str, str]] = []
    title = "HyperRoute Desktop GUI User Guide"
    i = 0
    n = len(lines)
    skip_md_contents = False

    while i < n:
        line = lines[i]
        stripped = line.strip()

        if not stripped:
            i += 1
            continue

        if stripped == "---":
            if skip_md_contents:
                skip_md_contents = False
                i += 1
                continue
            out.append("<hr>")
            i += 1
            continue

        # Fenced code block
        if stripped.startswith("```"):
            lang = stripped[3:].strip()
            code_lines: list[str] = []
            i += 1
            while i < n and not lines[i].strip().startswith("```"):
                code_lines.append(lines[i])
                i += 1
            if i == n:
                raise ValueError("Unclosed code block")
            i += 1
            cls = f' class="lang-{html.escape(lang)}"' if lang else ""
            out.append(f"<pre><code{cls}>{html.escape(chr(10).join(code_lines))}</code></pre>")
            continue

        # Headings
        hm = re.match(r"^(#{1,4})\s+(.*)$", stripped)
        if hm:
            level = len(hm.group(1))
            raw_title = hm.group(2).strip()
            if level == 1:
                title = raw_title
                i += 1
                continue
            if level == 2 and raw_title.lower() == "contents":
                skip_md_contents = True
                i += 1
                continue
            if skip_md_contents and level == 2:
                skip_md_contents = False
            sid = slugify(raw_title)
            if level == 2:
                toc.append((sid, raw_title))
                cls = ' class="section-heading"'
            else:
                cls = ""
            out.append(f'<h{level} id="{sid}"{cls}>{render_inline(raw_title)}</h{level}>')
            i += 1
            continue

        if skip_md_contents:
            i += 1
            continue

        # Blockquote callout
        if stripped.startswith(">"):
            bq_lines: list[str] = []
            while i < n and lines[i].strip().startswith(">"):
                bq_lines.append(lines[i].strip().lstrip(">").strip())
                i += 1
            inner = "<br>".join(render_inline(x) for x in bq_lines if x)
            out.append(f'<aside class="callout">{inner}</aside>')
            continue

        # Standalone image + optional italic caption on next non-empty line
        im = re.fullmatch(r"!\[([^\]]*)\]\(([^)]+)\)", stripped)
        if im:
            alt = html.escape(im.group(1), quote=True)
            rel_src = im.group(2).strip()
            src_path = (base_dir / rel_src).resolve()
            if not src_path.is_file():
                raise FileNotFoundError(f"Image referenced by guide does not exist: {src_path}")
            caption_html = ""
            j = i + 1
            while j < n and not lines[j].strip():
                j += 1
            if j < n:
                cap_line = lines[j].strip()
                cm = re.fullmatch(r"\*([^*].*[^*])\*", cap_line)
                if cm:
                    caption_html = f"<figcaption>{render_inline(cm.group(1))}</figcaption>"
                    i = j
            fig_cls = "figure figure-svg" if src_path.suffix.lower() == ".svg" else "figure figure-shot"
            out.append(
                f'<figure class="{fig_cls}">'
                f'<img src="{src_path.as_uri()}" alt="{alt}">'
                f"{caption_html}</figure>"
            )
            i += 1
            continue

        # Pipe tables
        if stripped.startswith("|") and i + 1 < n and re.match(r"^\|[\s:|-]+\|$", lines[i + 1].strip()):
            def split_row(row_str: str) -> list[str]:
                inner = row_str.strip()
                if inner.startswith("|"):
                    inner = inner[1:]
                if inner.endswith("|") and not inner.endswith(r"\|"):
                    inner = inner[:-1]
                return [c.strip().replace(r"\|", "|") for c in re.split(r"(?<!\\)\|", inner)]

            headers = split_row(stripped)
            if len(split_row(lines[i + 1])) != len(headers):
                raise ValueError(f"Table separator has the wrong width on line {i + 2}")
            i += 2
            rows: list[list[str]] = []
            while i < n and lines[i].strip().startswith("|"):
                cells = split_row(lines[i])
                if len(cells) != len(headers):
                    raise ValueError(f"Expected {len(headers)} table cells on line {i + 1}")
                rows.append(cells)
                i += 1
            ths = "".join(f"<th>{render_inline(h)}</th>" for h in headers)
            body_rows = "".join(
                "<tr>" + "".join(f"<td>{render_inline(c)}</td>" for c in r) + "</tr>"
                for r in rows
            )
            out.append(
                f'<div class="table-wrap"><table><thead><tr>{ths}</tr></thead>'
                f"<tbody>{body_rows}</tbody></table></div>"
            )
            continue

        # Unordered or ordered lists (including 1-level indented sub-items)
        if re.match(r"^[-*]\s+", stripped) or re.match(r"^\d+\.\s+", stripped):
            ordered = bool(re.match(r"^\d+\.\s+", stripped))
            tag = "ol" if ordered else "ul"
            items: list[str] = []
            while i < n:
                cur = lines[i]
                cs = cur.strip()
                if not cs:
                    break
                if ordered and re.match(r"^\d+\.\s+", cs):
                    items.append(render_inline(re.sub(r"^\d+\.\s+", "", cs)))
                    i += 1
                elif not ordered and re.match(r"^[-*]\s+", cs):
                    indent = len(cur) - len(cur.lstrip(" "))
                    text = render_inline(re.sub(r"^[-*]\s+", "", cs))
                    if indent >= 2 and items:
                        items[-1] += f'<div class="sub-item">• {text}</div>'
                    else:
                        items.append(text)
                    i += 1
                elif cur.startswith("  ") and items:
                    items[-1] += " " + render_inline(cs)
                    i += 1
                else:
                    break
            lis = "".join(f"<li>{item}</li>" for item in items)
            out.append(f"<{tag}>{lis}</{tag}>")
            continue

        # Paragraph
        para_lines: list[str] = []
        while i < n:
            cur = lines[i].strip()
            if (
                not cur
                or cur == "---"
                or cur.startswith("#")
                or cur.startswith(">")
                or cur.startswith("```")
                or cur.startswith("|")
                or re.match(r"^[-*]\s+", cur)
                or re.match(r"^\d+\.\s+", cur)
                or re.fullmatch(r"!\[([^\]]*)\]\(([^)]+)\)", cur)
            ):
                break
            para_lines.append(cur)
            i += 1
        if not para_lines:
            raise ValueError(f"Unsupported Markdown on line {i + 1}: {stripped}")
        out.append(f"<p>{render_inline(' '.join(para_lines))}</p>")

    return title, "\n".join(out), toc


@dataclass(frozen=True)
class PrintEdition:
    """Guide-specific cover copy and page breaks for the shared A4 template."""
    badge: str
    subtitle: str
    hero_alt: str
    cards: tuple[tuple[str, str], ...]
    source: str
    page_starts: str
    extra_css: str = ""


DESKTOP = PrintEdition(
    badge="HYPERROUTE DESKTOP",
    subtitle="Route a board, trace copper across layers and check your results before fabrication.",
    hero_alt="HyperRoute Desktop Quick Start 2D and 3D workspace",
    cards=(
        ("Quick Start", "Open your design and run a local route."),
        ("Inspection", "Compare revisions in X-Ray and follow nets through the stack."),
        ("Board review", "Check the run log, review changes and prepare the order files."),
    ),
    source="docs/GUI_USER_GUIDE.md",
    page_starts='main h2:not([id^="1-"], [id^="2-"], [id^="10-"], [id^="13-"]),\n'
                '#inspect-the-layout-and-preview, #choose-a-preset, #find-an-option',
)


def build_html_document(title: str, body_html: str, toc: list[tuple[str, str]],
                        version: str, hero_image: Path, *, edition: PrintEdition = DESKTOP) -> str:
    cards = "\n".join(
        f'      <div class="cover-pill"><strong>{html.escape(label)}</strong>'
        f'<span>{html.escape(detail)}</span></div>' for label, detail in edition.cards
    )
    # Keep the introductory links and first-run advice with the contents.
    intro, start, sections = body_html.partition('<h2 ')
    body_html = start + sections
    toc_items = "\n".join(
        f'<li><a href="#{sid}">{render_inline(lbl)}</a></li>' for sid, lbl in toc
    )
    return f"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="color-scheme" content="light">
<title>{html.escape(title)} — v{html.escape(version)}</title>
<style>
*, *::before, *::after {{
  box-sizing: border-box;
  min-width: 0;
}}
:root {{
  --bg: oklch(100% 0 none);
  --surface: oklch(97.5% 0 none);
  --surface-tint: oklch(95.5% 0.012 250);
  --ink: oklch(20% 0 none);
  --ink-muted: oklch(44% 0 none);
  --border: oklch(87% 0 none);
  --accent: oklch(52% 0.16 254);
  --accent-soft: color-mix(in oklch, var(--accent) 11%, white);
  --accent-border: color-mix(in oklch, var(--accent) 32%, white);
  --code-bg: oklch(95% 0 none);
  --font-sans: "Segoe UI", -apple-system, BlinkMacSystemFont, "Helvetica Neue", Arial, sans-serif;
  --font-mono: "Cascadia Mono", "Consolas", "SFMono-Regular", Menlo, monospace;
  text-wrap: pretty;
  overflow-wrap: break-word;
  font-synthesis: none;
}}
@page {{
  size: A4 portrait;
  margin: 15mm 15mm 16mm;
  font: 8pt "Segoe UI", Arial, sans-serif;
  color: #53677d;
  @top-left {{ content: "{html.escape(title)}"; }}
  @bottom-left {{ content: "HyperRoute   /   v{html.escape(version)}"; }}
  @bottom-right {{ content: counter(page) "   /   " counter(pages); }}
}}
@page :first {{
  margin: 0;
  background: #101927;
  @top-left {{ content: none; }}
  @bottom-left {{ content: none; }}
  @bottom-right {{ content: none; }}
}}
body {{
  margin: 0;
  background: var(--bg);
  color: var(--ink);
  font-family: var(--font-sans);
  font-size: 10pt;
  line-height: 1.52;
}}
h1, h2, h3, h4 {{
  text-wrap: balance;
  color: oklch(16% 0 none);
}}
img, svg {{
  display: block;
  max-inline-size: 100%;
  block-size: auto;
}}

/* Cover Page */
.cover {{
  page-break-after: always;
  block-size: 297mm;
  display: flex;
  flex-direction: column;
  justify-content: space-between;
  background: linear-gradient(160deg, oklch(17% 0.02 255) 0%, oklch(12% 0.015 255) 100%);
  color: oklch(96% 0 none);
  padding-block: 18mm 15mm;
  padding-inline: 16mm;
}}
.cover-badge {{
  display: inline-block;
  padding-block: 0.3rem;
  padding-inline: 0.75rem;
  border-radius: 999px;
  background: color-mix(in oklch, oklch(62% 0.16 254) 22%, transparent);
  border: 1px solid color-mix(in oklch, oklch(68% 0.16 254) 55%, transparent);
  color: oklch(86% 0.08 250);
  font-family: var(--font-mono);
  font-size: 8.5pt;
  font-weight: 600;
  letter-spacing: 0.04em;
  margin-block-end: 0.8rem;
}}
.cover h1 {{
  margin-block: 0.6rem 1.2rem;
  font-size: 39pt;
  line-height: 1.12;
  color: oklch(99% 0 none);
  letter-spacing: -0.02em;
}}
.cover-sub {{
  margin-block: 0 2.2rem;
  max-inline-size: 52ch;
  font-size: 13pt;
  line-height: 1.5;
  color: oklch(82% 0 none);
}}
.cover-hero {{
  border-radius: 10px;
  overflow: clip;
  border: 1px solid oklch(34% 0.02 255);
  box-shadow: 0 14px 36px color-mix(in oklch, black 45%, transparent);
  margin-block: 0.6rem 1.2rem;
}}
.cover-grid {{
  display: grid;
  grid-template-columns: repeat(3, 1fr);
  gap: 0.8rem;
  margin-block-end: 1.2rem;
}}
.cover-pill {{
  background: oklch(21% 0.018 255);
  border: 1px solid oklch(31% 0.02 255);
  border-radius: 8px;
  padding-block: 0.65rem;
  padding-inline: 0.8rem;
}}
.cover-pill strong {{
  display: block;
  font-size: 9.5pt;
  color: oklch(96% 0 none);
  margin-block-end: 0.15rem;
}}
.cover-pill span {{
  font-size: 8.2pt;
  color: oklch(76% 0 none);
}}
.cover-footer {{
  display: flex;
  justify-content: space-between;
  border-block-start: 1px solid oklch(29% 0.015 255);
  padding-block-start: 0.7rem;
  font-size: 8.5pt;
  color: oklch(72% 0 none);
}}

/* TOC Page */
.toc-page {{
  page-break-after: always;
  padding-block-start: 2mm;
}}
.toc-page h2 {{
  margin-block: 0 0.8rem;
  font-size: 17pt;
  border-block-end: 2px solid var(--accent);
  padding-block-end: 0.35rem;
}}
.toc-list {{
  list-style: none;
  padding-inline-start: 0;
  margin-block: 1.35rem 0;
}}
.toc-list li {{
  break-inside: avoid;
  padding-block: 0.70rem;
  border-block-end: 1px solid var(--border);
  font-size: 11pt;
}}
.toc-list a {{ color: var(--accent); text-decoration: none; font-weight: 600; }}
a {{ color: var(--accent); }}
{edition.page_starts} {{
  break-before: page;
  margin-block-start: 0;
}}
main h2:first-child {{ margin-block-start: 0; }}
main li, main tr {{ break-inside: avoid; }}
main p {{ orphans: 3; widows: 3; }}

/* Main Guide Body */
main h2 {{
  font-size: 14.5pt;
  margin-block: 1.4rem 0.55rem;
  padding-block-end: 0.25rem;
  border-block-end: 1.5px solid var(--accent-border);
  break-after: avoid;
}}
main h3 {{
  font-size: 11pt;
  margin-block: 1.05rem 0.35rem;
  color: var(--accent);
  break-after: avoid;
}}
main p {{
  margin-block: 0 0.55rem;
}}
main ul, main ol {{
  margin-block: 0 0.65rem;
  padding-inline-start: 1.35rem;
}}
main li {{
  margin-block-end: 0.25rem;
}}
.sub-item {{
  margin-inline-start: 0.7rem;
  margin-block-start: 0.15rem;
  color: var(--ink-muted);
}}
hr {{ display: none; }}
.callout {{
  background: var(--accent-soft);
  border-inline-start: 3.5px solid var(--accent);
  border-radius: 6px;
  padding-block: 0.55rem;
  padding-inline: 0.85rem;
  margin-block: 0.6rem 0.9rem;
  font-size: 9pt;
  break-inside: avoid;
}}
code {{
  font-family: var(--font-mono);
  font-size: 8.4pt;
  background: var(--code-bg);
  border: 1px solid var(--border);
  border-radius: 4px;
  padding-block: 0.05rem;
  padding-inline: 0.28rem;
}}
kbd {{
  font-family: var(--font-mono);
  font-size: 8.1pt;
  font-weight: 600;
  background: var(--surface);
  border: 1px solid oklch(74% 0 none);
  border-block-end-width: 2px;
  border-radius: 4px;
  padding-block: 0.05rem;
  padding-inline: 0.32rem;
}}
pre {{
  background: oklch(16% 0.015 255);
  color: oklch(95% 0 none);
  border-radius: 7px;
  padding-block: 0.65rem;
  padding-inline: 0.9rem;
  margin-block: 0.45rem 0.75rem;
  white-space: pre-wrap;
  overflow-wrap: anywhere;
  break-inside: avoid;
}}
pre code {{
  background: transparent;
  border: 0;
  padding: 0;
  color: inherit;
  font-size: 8.5pt;
}}
.figure {{
  margin-block: 0.75rem 0.95rem;
  margin-inline: 0;
  padding: 0.45rem;
  background: var(--surface);
  border: 1px solid var(--border);
  border-radius: 8px;
  break-inside: avoid;
}}
.figure img {{
  inline-size: 100%;
  border-radius: 5px;
}}
.figure figcaption {{
  margin-block-start: 0.45rem;
  font-size: 8.3pt;
  line-height: 1.4;
  color: var(--ink-muted);
  text-align: center;
}}
.table-wrap {{ margin-block: 0.5rem 0.85rem; }}
kbd {{ white-space: nowrap; }}
td, th {{ overflow-wrap: anywhere; }}
p code, li code, td:first-child code {{ white-space: nowrap; }}
#global-controls ~ .table-wrap :is(td, th) {{ padding-block: 0.21rem; }}
table {{
  inline-size: 100%;
  border-collapse: collapse;
  font-size: 9pt;
}}
th, td {{
  padding-block: 0.30rem;
  padding-inline: 0.55rem;
  border: 1px solid var(--border);
  text-align: start;
  vertical-align: top;
}}
th {{
  background: var(--surface-tint);
  font-weight: 700;
  color: oklch(18% 0 none);
}}
tbody tr:nth-child(even) {{
  background: oklch(98.7% 0 none);
}}
{edition.extra_css}</style>
</head>
<body>
<section class="cover">
  <div>
    <span class="cover-badge">{html.escape(edition.badge)} · v{html.escape(version)}</span>
    <h1>{html.escape(title)}</h1>
    <p class="cover-sub">{html.escape(edition.subtitle)}</p>
    <div class="cover-hero">
      <img src="{hero_image.as_uri()}" alt="{html.escape(edition.hero_alt)}">
    </div>
  </div>
  <div>
    <div class="cover-grid">
{cards}
    </div>
    <div class="cover-footer">
      <span>Windows x86-64 · macOS arm64 · Linux x86-64</span>
      <span>{html.escape(edition.source)} · v{html.escape(version)}</span>
    </div>
  </div>
</section>

<section class="toc-page">
  <h2>Contents</h2>
  {intro}
  <ol class="toc-list">
    {toc_items}
  </ol>
</section>

<main>
{body_html}
</main>
</body>
</html>
"""


def find_browser() -> str | None:
    candidates = [
        os.environ.get("KR_CHROME"),
        shutil.which("chromium"),
        shutil.which("google-chrome"),
        shutil.which("chrome"),
        shutil.which("msedge"),
        r"C:\Program Files\Google\Chrome\Application\chrome.exe",
        r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe",
        "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
    ]
    for cand in candidates:
        if cand and Path(cand).is_file():
            return str(Path(cand))
    return None


def render_pdf(html_text: str, out_pdf: Path) -> None:
    from playwright.sync_api import sync_playwright

    browser_path = find_browser()
    out_pdf.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        html_path = Path(tmp) / "gui_user_guide.html"
        html_path.write_text(html_text, encoding="utf-8")
        with sync_playwright() as p:
            launch_kwargs = {"executable_path": browser_path} if browser_path else {}
            browser = p.chromium.launch(**launch_kwargs)
            try:
                page = browser.new_page(offline=True)
                page.goto(html_path.as_uri(), wait_until="load")
                page.evaluate("() => Promise.all(Array.from(document.images, img => img.decode()))")
                page.evaluate("() => document.fonts.ready")
                page.pdf(path=str(out_pdf), format="A4", prefer_css_page_size=True,
                         print_background=True, outline=True, tagged=True)
            finally:
                browser.close()


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description="Build HyperRoute GUI User Guide PDF from Markdown.")
    ap.add_argument("--input", type=Path, default=DEFAULT_MD, help="Path to GUI_USER_GUIDE.md")
    ap.add_argument("--output", type=Path, default=DEFAULT_PDF, help="Path to output PDF")
    args = ap.parse_args(argv)

    md_path = args.input.resolve()
    md_text = md_path.read_text(encoding="utf-8")
    version = check_version.cmake_version((ROOT / "CMakeLists.txt").read_text(encoding="utf-8"))
    if version is None:
        raise ValueError("no project(... VERSION x.y.z) in CMakeLists.txt")
    title, body_html, toc = md_to_html_body(md_text, md_path.parent)
    hero_image = (md_path.parent / "images" / "gui-guide" / "01-quickstart-2d3d-dark.png").resolve()
    if not hero_image.is_file():
        raise FileNotFoundError(f"Hero screenshot missing: {hero_image}")
    html_text = build_html_document(title, body_html, toc, version, hero_image)
    render_pdf(html_text, args.output.resolve())
    print(f"Wrote {args.output.resolve()} ({args.output.resolve().stat().st_size:,} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
