# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline checks for the KiCad plug-in guide and the committed print edition."""
import base64
from contextlib import redirect_stdout
import importlib.util
import io
import json
from pathlib import Path
import re
import struct
import sys
import tempfile
import unittest
from unittest import mock
import xml.etree.ElementTree as ET
import zlib

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

import build_kicad_plugin_guide_pdf as guide  # noqa: E402
import check_local_paths  # noqa: E402

ASSETS = guide.DEFAULT_MD.parent / "images" / "kicad-plugin-guide"
IPC = ROOT / "kicad_plugin" / "hyperroute_ipc"
VERSION = guide.check_version.cmake_version((ROOT / "CMakeLists.txt").read_text(encoding="utf-8"))


class PublishedGuideTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.source = guide.DEFAULT_MD.read_text(encoding="utf-8")
        cls.title, cls.body, cls.toc = guide.gui_pdf.md_to_html_body(cls.source, guide.DEFAULT_MD.parent)

    def test_contents_and_repository_links(self):
        self.assertEqual(len(self.toc), 15)
        contents = self.source.split("## Contents\n", 1)[1].split("---", 1)[0]
        self.assertEqual(re.findall(r"\]\(#([^)]+)\)", contents), [slug for slug, _ in self.toc])
        html = guide.build_plugin_html(guide.DEFAULT_MD, VERSION)
        self.assertEqual(html.count('<section class="cover">'), 1)
        self.assertIn(f"<h1>{self.title}</h1>", html)
        self.assertNotIn("HyperRoute Desktop GUI User Guide", html)
        for slug, _ in self.toc:
            self.assertEqual(html.count(f'id="{slug}"'), 1, slug)
            self.assertIn(f'href="#{slug}"', html)
        for target in re.findall(r"\]\(([^#)]+)(?:#[^)]*)?\)", self.source):
            self.assertTrue((guide.DEFAULT_MD.parent / target).is_file(), target)
        readme = (ROOT / "README.md").read_text(encoding="utf-8")
        reference = (ROOT / "docs" / "USER_GUIDE.md").read_text(encoding="utf-8")
        for path in (guide.DEFAULT_MD, guide.DEFAULT_PDF):
            self.assertIn(f"docs/{path.name}", readme)
            self.assertNotIn(f"](docs/{path.name})", readme)
            self.assertIn(f"]({path.name})", reference)

    def test_actions_and_default_buttons_match_the_manifest(self):
        manifest = json.loads((IPC / "plugin.json").read_text(encoding="utf-8"))
        self.assertIn(manifest["identifier"], self.source)
        rows = re.findall(r"^\| \*\*(HyperRoute: [^*]+)\*\* \| (Yes|No) \|", self.source, re.M)
        self.assertCountEqual(rows, [(a["name"], "Yes" if a["show-button"] else "No")
                                     for a in manifest["actions"] if "pcb" in a["scopes"]])
        self.assertEqual(len(rows), 7)
        self.assertIn("HYPERROUTE_PREVIEW=1", self.source.split("## Contents")[0])
        self.assertIn("HyperRoute: Open Copilot", self.source)
        self.assertIn("hidden by default", self.source)

    def test_inline_figures_match_the_local_assets(self):
        figures = re.findall(r'<img src="([^"]+)" alt="([^"]+)">', self.body)
        self.assertCountEqual([url for url, _ in figures], [p.as_uri() for p in ASSETS.iterdir()
                                                           if p.suffix in {".png", ".svg"}])
        self.assertEqual(self.body.count("figure-shot"), 6)
        self.assertEqual(self.body.count("figure-svg"), 4)
        self.assertEqual(re.findall(r"<figcaption>Figure (\d+)\.", self.body),
                         [str(n) for n in range(1, 11)])
        for path in ASSETS.glob("*.svg"):
            svg = ET.parse(path).getroot()
            self.assertTrue(svg.get("viewBox"), path)
            for tag in ("title", "desc"):
                self.assertTrue(svg.findtext("{http://www.w3.org/2000/svg}" + tag), path)
            self.assertNotRegex(path.read_text(encoding="utf-8"), r"<script|href=|@import")

    def test_native_screenshots_have_complete_png_chunks(self):
        for path in ASSETS.glob("*.png"):
            with self.subTest(path=path):
                data = path.read_bytes()
                self.assertEqual(data[:8], b"\x89PNG\r\n\x1a\n")
                offset = 8
                chunks = []
                while offset < len(data):
                    length, kind = struct.unpack_from(">I4s", data, offset)
                    end = offset + 8 + length
                    self.assertLessEqual(end + 4, len(data))
                    self.assertEqual(zlib.crc32(data[offset + 4:end]), struct.unpack_from(">I", data, end)[0])
                    chunks.append(kind)
                    offset = end + 4
                self.assertEqual(chunks[0], b"IHDR")
                self.assertIn(b"IDAT", chunks)
                self.assertEqual(chunks[-1], b"IEND")
                self.assertGreater(min(struct.unpack_from(">II", data, 16)), 0)

    def test_committed_pdf_and_destinations(self):
        data = guide.DEFAULT_PDF.read_bytes()
        self.assertTrue(data.startswith(b"%PDF-") and data.rstrip().endswith(b"%%EOF"))
        if importlib.util.find_spec("pypdf") is None:
            return  # Keep the CI test runnable with the standard library alone.
        from pypdf import PdfReader

        reader = PdfReader(io.BytesIO(data))
        pages = [" ".join(page.extract_text().split()) for page in reader.pages]
        self.assertIn(self.title, pages[0])
        self.assertIn("Contents", pages[1])
        text = "\n".join(pages)
        self.assertNotRegex(text, r"TOK\d+|```|file:/")
        self.assertNotRegex(text, check_local_paths.HOME)
        self.assertNotIn(str(ROOT).lower(), text.lower())
        names = {name.lstrip("/"): dest for name, dest in reader.named_destinations.items()}
        links = []
        for page in reader.pages:
            for ref in page.get("/Annots", []):
                annotation = ref.get_object()
                if annotation.get("/Subtype") != "/Link":
                    continue
                if "/Dest" in annotation:
                    links.append(annotation["/Dest"].lstrip("/"))
                else:
                    self.assertTrue(annotation["/A"]["/URI"].startswith(
                        "https://github.com/lfarrand/hyperroute/"))
        self.assertCountEqual(links, [slug for slug, _ in self.toc])
        for slug, heading in self.toc:
            index = reader.get_destination_page_number(names[slug])
            self.assertIn(index, range(2, len(pages)), slug)
            self.assertIn(heading, pages[index])


class BuildTests(unittest.TestCase):
    def test_html_only_embeds_assets_without_playwright(self):
        with tempfile.TemporaryDirectory() as folder, redirect_stdout(io.StringIO()) as status, \
                mock.patch.object(guide.gui_pdf, "render_pdf") as render:
            output = Path(folder) / "print" / "guide.html"
            self.assertEqual(guide.main(["--input", str(guide.DEFAULT_MD), "--html-only", str(output)]), 0)
            render.assert_not_called()
            self.assertIn(str(output.resolve()), status.getvalue())
            self.assertNotIn(b"\r", output.read_bytes())
            html = output.read_text(encoding="utf-8")
        self.assertIn(f"v{VERSION}", html)
        self.assertNotRegex(html, r'file:/|\x00|TOK\d+|<img src="(?!data:)|<script')
        embedded = re.findall(r'<img src="data:image/(?:png|svg\+xml);base64,([^"]+)"', html)
        self.assertEqual(len(embedded), 11)  # Cover repeats the preview screenshot.
        self.assertEqual({base64.b64decode(item, validate=True) for item in embedded},
                         {p.read_bytes() for p in ASSETS.iterdir() if p.suffix in {".png", ".svg"}})

    def test_output_uses_project_version_and_shared_offline_renderer(self):
        with tempfile.TemporaryDirectory() as folder, redirect_stdout(io.StringIO()), \
                mock.patch.object(guide.gui_pdf, "render_pdf") as render:
            output = Path(folder) / "print.pdf"
            render.side_effect = lambda html, path: path.write_bytes(b"test")
            self.assertEqual(guide.main(["--output", str(output)]), 0)
            html, target = render.call_args.args
            self.assertEqual(target, output)
            self.assertIn(f"HYPERROUTE KICAD PLUG-IN · v{VERSION}", html)
            self.assertIn('content: "HyperRoute KiCad Plug-in User Guide"', html)
            render.side_effect = RuntimeError("print failed")
            with self.assertRaisesRegex(RuntimeError, "print failed"):
                guide.build_pdf(pdf_path=output)

    def test_invalid_input_fails_before_printing(self):
        with tempfile.TemporaryDirectory() as folder, mock.patch.object(guide.gui_pdf, "render_pdf") as render:
            source = Path(folder) / "guide.md"
            with mock.patch.object(guide.check_version, "cmake_version", return_value=None), \
                    self.assertRaisesRegex(ValueError, "CMakeLists.txt"):
                guide.build_pdf()
            for markdown, error, message in [
                ("# Test", FileNotFoundError, "Hero screenshot missing"),
                ("![Missing](missing.png)", FileNotFoundError, "missing.png"),
                ("```text\nunfinished", ValueError, "Unclosed code block"),
            ]:
                source.write_text(markdown, encoding="utf-8")
                with self.subTest(markdown=markdown), self.assertRaisesRegex(error, message):
                    guide.main(["--input", str(source)])
            with mock.patch.object(guide.gui_pdf, "build_html_document", return_value="<html/>"), \
                    self.assertRaisesRegex(ValueError, "Missing cover"):
                guide.build_pdf()
            with mock.patch.object(Path, "read_text",
                                   return_value="![Unexpected](USER_GUIDE.md)"), \
                    self.assertRaisesRegex(ValueError, "Expected a PNG or SVG"):
                guide.build_plugin_html(guide.DEFAULT_MD, VERSION)
            render.assert_not_called()


if __name__ == "__main__":
    unittest.main()
