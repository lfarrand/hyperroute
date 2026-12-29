#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Build HyperRoute artwork. See assets/brand/BRAND_GUIDELINES.md for the export recipe."""
import argparse
import base64
from pathlib import Path
import struct

import gui_icon
import plugin_icons

ROOT = Path(__file__).resolve().parents[1]
BRAND = ROOT / "assets/brand"
SIZES = (16, 24, 32, 48, 64, 128, 256, 512, 1024, 2048)
DARK, LIGHT = "#0E1116", "#F7F8FA"

# Mirrored traces. The two parallel edges of the diagonal are 12 units
# apart. The inner circle is a cut-out, even over a transparent background.
TRACE = ("M20 22L25 17H32V45H33.515L57.515 21H63.608"
         "A12 12 0 1 1 63.608 33H62.485L38.485 57H20Z"
         "M69 27a5 5 0 1 0 10 0a5 5 0 1 0-10 0Z")
TILE = """<defs>
  <linearGradient id="base" x2="0" y2="1"><stop stop-color="#1E3449"/><stop offset="1" stop-color="#070F1B"/></linearGradient>
  <linearGradient id="rim" x2="0" y2="1"><stop stop-color="#6F96B2"/><stop offset="1" stop-color="#162A3E"/></linearGradient>
  <linearGradient id="signal" x2="0" y2="1"><stop stop-color="#70FDE6"/><stop offset="1" stop-color="#0FB9E1"/></linearGradient>
  <linearGradient id="copper" x2="0" y2="1"><stop stop-color="#FF8032"/><stop offset="1" stop-color="#FFCF63"/></linearGradient>
</defs>
<rect x="4" y="4" width="92" height="92" rx="21" fill="url(#rim)"/>
<rect x="4.9" y="4.9" width="90.2" height="90.2" rx="20.1" fill="url(#base)"/>"""


def svg(w, h, body, title="HyperRoute", view=None):
    return (f'<svg xmlns="http://www.w3.org/2000/svg" width="{w}" height="{h}" '
            f'viewBox="{view or f"0 0 {w} {h}"}" role="img">\n<title>{title}</title>\n'
            f'{body}\n</svg>\n')


def mark(first="#43E6DC", second="#FFAB48"):
    return (f'<path fill="{first}" fill-rule="evenodd" d="{TRACE}"/>\n'
            f'<path fill="{second}" fill-rule="evenodd" transform="rotate(180 50 50)" d="{TRACE}"/>')


def place(body, x, y, scale=1):
    return f'<g transform="translate({x} {y}) scale({scale})">\n{body}\n</g>'


# Original outlines, 70-unit cap height and 52-unit x-height. The H and R
# carry the same five-unit terminal cut as the uprights of the mark.
LETTERS = {
    "H": (65, "M0 5L5 0H13V28H44V0H57V65L52 70H44V40H13V70H0Z"),
    "y": (58, "M0 18H14L28 55L41 18H54L32 75Q27 91 12 91H5V80H11Q18 80 21 72L22 69Z"),
    "p": (63, "M0 18H12V25Q18 17 29 17C44 17 55 28 55 44S44 71 29 71Q18 71 12 63V90H0Z"
              "M12 44C12 65 42 65 42 44S12 23 12 44Z"),
    "e": (60, "M52 48H13C15 61 31 65 41 55L50 61Q42 71 27 71C11 71 0 60 0 44"
              "S11 17 27 17C43 17 54 29 52 48ZM13 39H40C38 23 16 23 13 39Z"),
    "r": (42, "M0 18H12V28Q18 16 33 17V30C19 29 13 36 13 48V70H0Z"),
    "R": (63, "M0 5L5 0H31C47 0 56 9 56 23Q56 39 40 44L59 70H43L26 46H13V70H0Z"
              "M13 12V34H30C47 34 47 12 30 12Z"),
    "o": (62, "M0 44C0 8 55 8 55 44S0 80 0 44ZM13 44C13 65 42 65 42 44S13 23 13 44Z"),
    "u": (56, "M0 18H13V47Q13 60 24 60Q36 60 36 46V18H49V70H37V63Q31 71 20 71"
              "Q0 71 0 49Z"),
    "t": (42, "M9 5H22V18H36V29H22V51Q22 59 29 59H36V70H27Q9 70 9 52V29H0V18H9Z"),
}


def word(ink):
    x, paths = 0, []
    for letter in "HyperRoute":
        advance, outline = LETTERS[letter]
        paths.append(f'  <path transform="translate({x})" d="{outline}"/>')
        x += advance
    return f'<g fill="{ink}" fill-rule="evenodd">\n' + "\n".join(paths) + "\n</g>"


# Small single-line lettering for the spaced caption on the social artwork.
CAPS = {
    "P": "M0 10V0H4C8 0 8 6 4 6H0", "R": "M0 10V0H4C8 0 8 6 4 6H0M3 6L7 10",
    "E": "M7 0H0V10H7M0 5H6", "C": "M7 2C6 -1 0 -1 0 4V6C0 11 6 11 7 8",
    "I": "M3.5 0V10", "S": "M7 2C6 -1 0 -1 0 2.5S7 4 7 7.5S1 11 0 8",
    "O": "M0 4C0 -1.5 7 -1.5 7 4V6C7 11.5 0 11.5 0 6Z", "N": "M0 10V0L7 10V0",
    "B": "M0 0H4C8 0 8 5 4 5H0H4C8 5 8 10 4 10H0Z", "U": "M0 0V6C0 11.5 7 11.5 7 6V0",
    "T": "M0 0H7M3.5 0V10", "G": "M7 2C6 -1 0 -1 0 4V6C0 11 7 12 7 6H4",
}
CAPTION = "PRECISION PCB ROUTING"


def banner():
    # Half-turn symmetry carries the signal across the canvas. Leave the
    # centre clear so the lettering survives narrow social crops.
    field = """<defs>
  <radialGradient id="field" cx=".5" cy=".4" r=".7">
    <stop stop-color="#173245"/><stop offset=".7" stop-color="#0C1826"/><stop offset="1" stop-color="#08111D"/>
  </radialGradient>
  <pattern id="pitch" width="24" height="24" patternUnits="userSpaceOnUse">
    <circle cx="12" cy="12" r=".9" fill="#416378" opacity=".36"/>
  </pattern>
</defs>
<rect width="1280" height="720" fill="url(#field)"/>
<rect width="1280" height="720" fill="url(#pitch)"/>"""
    parts = [field]
    for angle, colour in ((0, "#43E6DC"), (180, "#FFAB48")):
        parts.append(f'<g transform="rotate({angle} 640 360)" fill="none" stroke="{colour}">')
        for i, x in enumerate((396, 396, 444, 492, 372, 348)):
            y = 72 + i * 24
            opacity = ".52" if i == 3 else ".19"
            parts.append(f'  <path d="M0 {y + 144}H{108 + i * 12}l144 -144H{x - 5}" '
                         f'stroke-width="2" opacity="{opacity}"/>')
            parts.append(f'  <circle cx="{x}" cy="{y}" r="5" stroke-width="3" opacity="{opacity}"/>')
        parts.append('</g>')
    parts.extend([place(mark(), 490, 78, 3), place(word(LIGHT), 313.5, 380, 1.16)])
    parts.append('<g fill="none" stroke="#ACCAD9" stroke-width="1.45" stroke-linejoin="round">')
    for i, letter in enumerate(CAPTION):
        if letter != " ":
            parts.append(f'  <path transform="translate({423 + 21*i} 520) scale(2)" d="{CAPS[letter]}"/>')
    return "\n".join(parts + ["</g>"])


def vectors():
    app = TILE + "\n" + mark("url(#signal)", "url(#copper)")
    yield "mark-appicon", svg(1024, 1024, app, view="0 0 100 100")
    yield "mark", svg(512, 512, mark(), view="10 10 80 80")
    for mode, ink in (("dark", DARK), ("light", LIGHT)):
        yield f"mark-mono-{mode}", svg(512, 512, mark(ink, ink), view="10 10 80 80")
    for mode, ink, emblem in (("dark", LIGHT, mark()), ("light", DARK, mark("#00777C", "#B34D09"))):
        yield f"wordmark-{mode}", svg(728, 128, place(emblem, -6, -7, 1.4) + "\n" + place(word(ink), 148, 24))
        yield f"wordmark-stacked-{mode}", svg(640, 480, place(emblem, 130, -16, 3.8) + "\n" + place(word(ink), 38.5, 344))
    title = "HyperRoute — Precision PCB routing"
    yield "social-og", svg(1200, 630, banner(), title, "40 45 1200 630")
    yield "splash", svg(1280, 720, banner(), title)


def icns(images):
    """Pack standard and Retina PNG representations in big-endian ICNS chunks."""
    entries = ((b"icp4", 16), (b"icp5", 32), (b"icp6", 64), (b"ic07", 128),
               (b"ic08", 256), (b"ic09", 512), (b"ic10", 1024),
               (b"ic11", 32), (b"ic12", 64), (b"ic13", 256), (b"ic14", 512))

    def chunk(tag, data):
        return tag + struct.pack(">I", 8 + len(data)) + data

    return chunk(b"icns", b"".join(chunk(tag, images[size]) for tag, size in entries))


def sheet(art, images):
    """Proof the actual raster files alongside the vector lockups on both canvases."""
    parts = [f'<rect width="1280" height="960" fill="{DARK}"/>',
             f'<rect y="480" width="1280" height="480" fill="{LIGHT}"/>']

    def image(png, x, y, w, h):
        data = base64.b64encode(png).decode("ascii")
        parts.append(f'<image x="{x}" y="{y}" width="{w}" height="{h}" '
                     f'xmlns:xlink="http://www.w3.org/1999/xlink" xlink:href="data:image/png;base64,{data}"/>')

    image(images[512], 36, 44, 392, 392)
    for mode, y in (("dark", 0), ("light", 480)):
        image(art["wordmark-" + mode], 482, y + 100, 728, 128)
        image(art["mark-mono-" + ("light" if not y else "dark")], 502, y + 287, 96, 96)
        for size, x in zip((16, 24, 32, 48, 64, 128), (680, 736, 800, 880, 976, 1112)):
            image(images[size], x - size // 2, y + 335 - size // 2, size, size)
    image(art["wordmark-stacked-light"], 32, 570, 400, 300)
    return svg(1280, 960, "\n".join(parts))


def write_assets(folder, *, full=False):
    """Build the checked-in set without external dependencies, or a full export."""
    vectors_by_name = dict(vectors())
    for subdir in ("svg", "icons"):
        (folder / subdir).mkdir(parents=True, exist_ok=True)
    for name, source in vectors_by_name.items():
        (folder / "svg" / f"hyperroute-{name}.svg").write_bytes(source.encode())

    icons = folder / "icons"
    images = {size: gui_icon.png_bytes(size) for size in SIZES if size <= 1024}
    (icons / "hyperroute.icns").write_bytes(icns(images))
    (icons / "hyperroute-512.png").write_bytes(images[512])
    (icons / "pcm-64.png").write_bytes(images[64])
    (icons / "favicon.ico").write_bytes(gui_icon.ico_bytes((16, 24, 32, 48)))
    # The mobile OS applies its own corner mask. Extend the base to the edge.
    touch = bytearray(gui_icon.rgba_pixels(180))
    for i in range(0, len(touch), 4):
        if touch[i + 3] < 255:
            touch[i:i + 4] = bytes((15, 29, 45, 255))
    (icons / "apple-touch-icon.png").write_bytes(gui_icon.encode_png(180, touch))
    if not full:
        return

    from resvg_py import svg_to_bytes

    def render(source, width=None):
        return svg_to_bytes(svg_string=source, width=width, skip_system_fonts=True)

    (icons / "hyperroute.ico").write_bytes(gui_icon.ico_bytes())
    plugin_icons.main([str(icons)])
    images[2048] = render(vectors_by_name["mark-appicon"], 2048)
    for size, data in images.items():
        (icons / f"hyperroute-{size}.png").write_bytes(data)
    art = {name: render(source) for name, source in vectors_by_name.items()}
    previews = folder / "previews"
    previews.mkdir(exist_ok=True)
    for name, data in art.items():
        (previews / f"{name}.png").write_bytes(data)
    (previews / "brand_sheet.png").write_bytes(render(sheet(art, images)))
    (folder / "og-card.png").write_bytes(art["social-og"])
    (folder / "hero-2560x1440.png").write_bytes(render(vectors_by_name["splash"], 2560))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, help="export all sizes and previews to this folder")
    args = parser.parse_args()
    if args.out:
        write_assets(args.out, full=True)
    else:
        write_assets(BRAND)
        gui_icon.main([])
        plugin_icons.main([])


if __name__ == "__main__":
    main()
