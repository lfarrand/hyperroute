# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the portable brand sources and the icon payloads used by releases."""
import importlib.util
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from xml.etree import ElementTree

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

import build_brand_assets as brand
import gui_icon
import plugin_icons


def dimensions(data):
    if not data.startswith(gui_icon.PNG_SIGNATURE):
        raise ValueError("Expected a PNG")
    return struct.unpack_from(">II", data, 16)


class Brand(unittest.TestCase):
    def test_toolbar_colours_on_both_studio_canvases(self):
        def luminance(rgb):
            def linear(channel):
                value = channel / 255
                return value / 12.92 if value <= 0.04045 else ((value + 0.055) / 1.055) ** 2.4

            return sum(weight * linear(c) for weight, c in zip((0.2126, 0.7152, 0.0722), rgb))

        for name, ink in plugin_icons.COLOURS.items():
            for canvas in (brand.DARK, brand.LIGHT):
                lo, hi = sorted((luminance(ink), luminance(bytes.fromhex(canvas[1:]))))
                self.assertGreaterEqual((hi + 0.05) / (lo + 0.05), 3, (name, canvas))
            for size in plugin_icons.SIZES:
                path = ROOT / "kicad_plugin/hyperroute_ipc" / f"{name}_{size}.png"
                self.assertEqual(path.read_bytes(), plugin_icons.png(size, ink))

    def test_vector_sources_are_standalone_and_current(self):
        names = {"mark", "mark-appicon", "social-og", "splash"}
        for mode in ("light", "dark"):
            names.update({f"mark-mono-{mode}", f"wordmark-{mode}", f"wordmark-stacked-{mode}"})
        artwork = dict(brand.vectors())
        self.assertEqual(set(artwork), names)
        for name, source in artwork.items():
            path = brand.BRAND / "svg" / f"hyperroute-{name}.svg"
            self.assertEqual(path.read_bytes(), source.encode())
            root = ElementTree.fromstring(source)
            self.assertTrue(root.find("{*}title").text.startswith("HyperRoute"))
            for node in root.iter():
                self.assertNotIn(node.tag.split("}")[-1], {"text", "image", "script", "use"})
            if "mono" in name:
                self.assertEqual(len({n.attrib["fill"] for n in root.findall("{*}path")}), 1)

    def test_committed_icons_and_exports(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            # The normal build and CTest need only Python. With the optional
            # renderer installed, also check every web and proof-sheet size.
            full = importlib.util.find_spec("resvg_py") is not None
            brand.write_assets(out, full=full)
            for path in (brand.BRAND / "icons").iterdir():
                self.assertEqual(path.read_bytes(), (out / "icons" / path.name).read_bytes(), path.name)
            if full:
                for size in brand.SIZES:
                    path = out / "icons" / f"hyperroute-{size}.png"
                    self.assertEqual(dimensions(path.read_bytes()), (size, size))
                for name, size in (("og-card.png", (1200, 630)), ("hero-2560x1440.png", (2560, 1440)),
                                   ("previews/brand_sheet.png", (1280, 960))):
                    self.assertEqual(dimensions((out / name).read_bytes()), size)
                self.assertEqual((out / "icons/hyperroute.ico").read_bytes(), (ROOT / "src/gui_icon.ico").read_bytes())

    def test_platform_sizes(self):
        icons = brand.BRAND / "icons"
        for name, size in (("hyperroute-512", 512), ("pcm-64", 64), ("apple-touch-icon", 180)):
            self.assertEqual(dimensions((icons / (name + ".png")).read_bytes()), (size, size))
        entries = gui_icon.parse_ico((icons / "favicon.ico").read_bytes())
        self.assertEqual([entry["width"] for entry in entries], [16, 24, 32, 48])
        data = (icons / "hyperroute.icns").read_bytes()
        self.assertEqual(struct.unpack_from(">4sI", data), (b"icns", len(data)))
        pos, chunks = 8, {}
        while pos < len(data):
            tag, length = struct.unpack_from(">4sI", data, pos)
            self.assertGreater(length, 8)
            chunks[tag] = dimensions(data[pos + 8:pos + length])
            pos += length
        self.assertEqual(pos, len(data))
        expected = {b"icp4": 16, b"icp5": 32, b"icp6": 64, b"ic07": 128, b"ic08": 256, b"ic09": 512,
                    b"ic10": 1024, b"ic11": 32, b"ic12": 64, b"ic13": 256, b"ic14": 512}
        self.assertEqual(chunks, {tag: (n, n) for tag, n in expected.items()})

    def test_vias_and_gap_survive_at_minimum_size(self):
        pixels = gui_icon.rgba_pixels(16)

        def pixel(x, y):
            i = (16 * y + x) * 4
            return pixels[i:i + 4]

        self.assertEqual(pixel(0, 0)[3], 0)
        for x, y in ((4, 11), (11, 4), (7, 8), (8, 7)):
            self.assertLess(max(pixel(x, y)[:3]), 100)
        self.assertGreater(pixel(4, 5)[1], 180)
        self.assertGreater(pixel(11, 10)[0], 200)


if __name__ == "__main__":
    unittest.main()
