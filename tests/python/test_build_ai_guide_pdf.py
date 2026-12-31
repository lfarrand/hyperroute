#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Exercise the Local AI publication without a browser, network or model."""
import base64
from contextlib import redirect_stderr, redirect_stdout
import io
import json
from pathlib import Path
import re
import struct
import sys
import tempfile
import unittest
from unittest import mock
from urllib.parse import urljoin
import xml.etree.ElementTree as ET
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import build_ai_guide_pdf as guide  # noqa: E402

ASSETS = guide.DEFAULT_MD.parent / "images" / "ai-guide"
VERSION = guide.check_version.cmake_version((guide.ROOT / "CMakeLists.txt").read_text(encoding="utf-8"))
REPO = "https://github.com/lfarrand/hyperroute/blob/main/"
LEAKS = r"(?i)\x00|TOK\d+|```|file:/|[a-z]:[\\/](?:users|worktrees)[\\/]|/users/"


class PublishedGuideTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.source = guide.DEFAULT_MD.read_text(encoding="utf-8")
        cls.title, cls.body, cls.toc = guide.gui_pdf.md_to_html_body(cls.source, guide.DEFAULT_MD.parent)
        cls.html = guide.build_ai_html(guide.DEFAULT_MD, VERSION)

    def test_contents_and_unique_targets(self):
        self.assertEqual(self.title, "HyperRoute Local AI User Guide")
        self.assertEqual(len(self.toc), 14)
        online = self.source.split("## Contents\n", 1)[1].split("---", 1)[0]
        targets = [sid for sid, _ in self.toc]
        self.assertEqual(re.findall(r"\]\(#([^)]+)\)", online), targets)
        self.assertEqual(re.findall(r'href="#([^"]+)"', self.html), targets)
        for sid in targets:
            self.assertEqual(self.html.count(f'id="{sid}"'), 1, sid)
        # Check markup and visible text. Arbitrary base64 bytes can spell token names.
        markup = re.sub(r'data:image/[^"]+', "", self.html)
        self.assertNotRegex(markup, LEAKS)
        self.assertEqual(self.html.count('<section class="cover">'), 1)
        self.assertNotIn("HYPERROUTE DESKTOP", self.html)
        self.assertIn("th, td { overflow-wrap: normal; word-break: normal;", self.html)

    def test_assets_match_captions_and_portable_html(self):
        images = re.findall(r'<img src="([^"]+)" alt="([^"]+)">', self.body)
        files = {p.resolve().as_uri(): p for p in ASSETS.iterdir() if p.suffix in {".png", ".svg"}}
        self.assertEqual({uri for uri, _ in images}, set(files))
        self.assertEqual(len(images), 10)
        self.assertEqual(self.body.count("<figcaption>"), len(images))
        self.assertEqual(self.body.count("figure-shot"), 6)
        self.assertEqual(self.body.count("figure-svg"), 4)
        sources = re.findall(r'<img src="data:image/([^;]+);base64,([^"]+)"', self.html)
        self.assertEqual(len(sources), 1 + len(images))
        self.assertEqual(self.html.count("<img "), len(sources))
        hero = ASSETS / "ill-01-local-vs-frontier-ai.svg"
        for (mime, data), path in zip(sources, [hero] + [files[url] for url, _ in images]):
            with self.subTest(asset=path.name):
                self.assertEqual(mime, "png" if path.suffix == ".png" else "svg+xml")
                self.assertEqual(base64.b64decode(data, validate=True), path.read_bytes())

    def test_png_chunks_and_checksums(self):
        for path in ASSETS.glob("*.png"):
            with self.subTest(asset=path.name), path.open("rb") as stream:
                self.assertEqual(stream.read(8), b"\x89PNG\r\n\x1a\n")
                kinds = []
                while stream.peek(1):
                    size, kind = struct.unpack(">I4s", stream.read(8))
                    data = stream.read(size)
                    self.assertEqual(len(data), size)
                    self.assertEqual(zlib.crc32(kind + data), int.from_bytes(stream.read(4), "big"))
                    if kind == b"IHDR":
                        self.assertGreater(min(struct.unpack(">II", data[:8])), 0)
                    kinds.append(kind)
                self.assertEqual((kinds[0], kinds[-1]), (b"IHDR", b"IEND"))
                self.assertIn(b"IDAT", kinds)

    def test_vector_descriptions_and_local_references(self):
        ns = "{http://www.w3.org/2000/svg}"
        for path in ASSETS.glob("*.svg"):
            with self.subTest(asset=path.name):
                svg = ET.parse(path).getroot()
                self.assertEqual(svg.tag, ns + "svg")
                self.assertTrue(svg.findtext(ns + "title"))
                self.assertTrue(svg.findtext(ns + "desc"))
                self.assertIn("viewBox", svg.attrib)
                ids = {node.get("id") for node in svg.iter()}
                for node in svg.iter():
                    self.assertNotIn(node.tag, (ns + "script", ns + "image"))
                    for key, value in node.attrib.items():
                        if key.endswith("href"):
                            self.assertTrue(value.startswith("#"))
                            self.assertIn(value[1:], ids)

    def test_qualification_and_fixture_are_distinct(self):
        source = guide.ROOT / "bench/sweeps/2026-12-30_v8-optionb-r5-m5max/sealed_qualification.json"
        record = json.loads(source.read_text(encoding="utf-8"))
        self.assertEqual(record["nomination_passes"], 0)
        self.assertFalse(record["release_approved"])
        self.assertIn(f'qualified 0 of {len(record["results"])}', self.source)
        diagram = (ASSETS / "ill-04-sealed-qualification-self-improvement.svg").read_text(encoding="utf-8")
        for tier, result in record["results"].items():
            overall = result["overall"]
            self.assertRegex(diagram, rf'{tier}\s+{overall["candidate"]}/{overall["cases"]}\b')
        caption = next(line for line in self.source.splitlines() if "demo-gnn-" in line)
        for phrase in ("synthetic", "Ed25519", "release_approved: true", "item634_qualified: true",
                       "not a qualified Round 5"):
            self.assertIn(phrase, caption)

    def test_published_pdf_links_and_text(self):
        try:
            from pypdf import PdfReader
        except ImportError:
            self.skipTest("pypdf is optional")
        pdf = PdfReader(str(guide.DEFAULT_PDF))
        self.assertEqual(len(pdf.pages), len(self.toc) + 2)
        self.assertIn(self.title, pdf.metadata.title)
        self.assertIn(f"v{VERSION}", pdf.metadata.title)
        pages = [page.extract_text() for page in pdf.pages]
        self.assertNotRegex("\n".join(pages) + str(pdf.metadata), LEAKS)
        destinations = pdf.named_destinations
        toc_links = []
        external = set()
        for page_number, page in enumerate(pdf.pages):
            self.assertAlmostEqual(float(page.mediabox.width), 595, delta=2)
            self.assertAlmostEqual(float(page.mediabox.height), 842, delta=2)
            for ref in page.get("/Annots", []):
                link = ref.get_object()
                if link.get("/Subtype") != "/Link":
                    continue
                if "/Dest" in link:
                    self.assertEqual(page_number, 1)
                    key = str(link["/Dest"])
                    target = pdf.get_destination_page_number(destinations[key])
                    toc_links.append((key.lstrip("/"), target))
                else:
                    action = link["/A"]
                    self.assertEqual(action["/S"], "/URI")
                    external.add(str(action["/URI"]))
        self.assertEqual(toc_links, [(sid, i) for i, (sid, _) in enumerate(self.toc, 2)])
        for page, (_, label) in zip(pages[2:], self.toc):
            self.assertIn(label, " ".join(page.split()))
        urls = re.findall(r'(?<!!)\[[^\]]+\]\(([^#)][^)]*)\)', self.source)
        self.assertEqual(external, {urljoin(REPO + "docs/", url) for url in urls})
        for url in external:
            self.assertTrue(url.startswith(REPO))
            self.assertTrue((guide.ROOT / url[len(REPO):].split("#")[0]).is_file(), url)


class BuildTests(unittest.TestCase):
    def test_html_only_uses_cmake_version_and_skips_browser(self):
        with tempfile.TemporaryDirectory() as tmp, mock.patch.object(guide.gui_pdf, "render_pdf") as render:
            out = Path(tmp) / "nested" / "guide.html"
            with redirect_stdout(io.StringIO()) as log:
                self.assertEqual(guide.main(["--input", str(guide.DEFAULT_MD), "--html-only", str(out)]), 0)
            render.assert_not_called()
            self.assertIn(str(out), log.getvalue())
            self.assertIn(f"HYPERROUTE LOCAL AI · v{VERSION}", out.read_text(encoding="utf-8"))
            self.assertNotIn(b"\r", out.read_bytes())

    def test_custom_input_and_output_paths(self):
        with tempfile.TemporaryDirectory() as tmp, mock.patch.object(guide.gui_pdf, "render_pdf") as render:
            md = Path(tmp) / "example.md"
            md.write_text("# Custom AI Guide\n\n## Read the board\n", encoding="utf-8")
            hero = Path(tmp) / "images/ai-guide/ill-01-local-vs-frontier-ai.svg"
            hero.parent.mkdir(parents=True)
            hero.write_bytes((ASSETS / hero.name).read_bytes())
            pdf = Path(tmp) / "new.pdf"
            render.side_effect = lambda html, path: path.write_bytes(b"%PDF")
            with redirect_stdout(io.StringIO()):
                self.assertEqual(guide.main(["--input", str(md), "--output", str(pdf)]), 0)
            render.assert_called_once()
            html, target = render.call_args.args
            self.assertEqual(target, pdf)
            self.assertIn("<h1>Custom AI Guide</h1>", html)

    def test_missing_version_prevents_render(self):
        with mock.patch.object(guide.check_version, "cmake_version", return_value=None):
            with self.assertRaisesRegex(ValueError, "CMakeLists"):
                guide.build_pdf()

    def test_missing_or_malformed_inputs(self):
        with tempfile.TemporaryDirectory() as tmp, mock.patch.object(guide.gui_pdf, "render_pdf") as render:
            md = Path(tmp) / "guide.md"
            with self.assertRaises(FileNotFoundError):
                guide.build_pdf(md)
            for source, error, reason in [
                ("no heading", ValueError, "title"),
                ("# Title\n```sh\nexample", ValueError, "Unclosed code"),
                ("# Title\n![missing](none.png)", FileNotFoundError, "Image referenced"),
                ("# Title\n", FileNotFoundError, "cover illustration"),
            ]:
                md.write_text(source, encoding="utf-8")
                with self.assertRaisesRegex(error, reason):
                    guide.build_pdf(md)
            render.assert_not_called()

    def test_changed_shared_template_and_unexpected_asset_fail(self):
        with mock.patch.object(guide.gui_pdf, "build_html_document", return_value="<body/>"):
            with self.assertRaisesRegex(ValueError, "shared print template"):
                guide.build_ai_html(guide.DEFAULT_MD, "test")
        with mock.patch.object(guide.gui_pdf, "md_to_html_body", return_value=(
                "Example", f'<img src="{guide.DEFAULT_MD.as_uri()}" alt="incorrect">', [])):
            with self.assertRaisesRegex(ValueError, "Unexpected guide image"):
                guide.build_ai_html(guide.DEFAULT_MD, "test")

    def test_render_error_propagates(self):
        with mock.patch.object(guide.gui_pdf, "render_pdf", side_effect=OSError("print failed")):
            with self.assertRaisesRegex(OSError, "print failed"):
                guide.build_pdf(version="test")

    def test_unknown_argument(self):
        with redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as error:
            guide.main(["--unknown"])
        self.assertEqual(error.exception.code, 2)


if __name__ == "__main__":
    unittest.main()
