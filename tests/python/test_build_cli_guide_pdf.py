# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the CLI guide, its offline builder and the published PDF without launching Chrome."""
import base64
from contextlib import redirect_stderr, redirect_stdout
import html
import io
import json
from pathlib import Path
import re
import sys
import tempfile
import unittest
from unittest import mock
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

import build_cli_guide_pdf as cli  # noqa: E402
import check_local_paths  # noqa: E402
import check_options  # noqa: E402


def version():
    return cli.check_version.cmake_version((ROOT / "CMakeLists.txt").read_text(encoding="utf-8"))


class GuideTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.md = cli.DEFAULT_MD.read_text(encoding="utf-8")
        cls.doc = cli.build_html(cli.DEFAULT_MD)
        cls.assets = cli.DEFAULT_MD.parent / "images" / "cli-guide"

    def test_contents_and_fenced_examples(self):
        sections = re.findall(r"^## (\d+\. .+)$", self.md, re.MULTILINE)
        self.assertEqual(len(sections), 15)
        targets = re.findall(r'<a href="#([^"]+)">', self.doc)
        self.assertEqual(targets, [cli.guide.slugify(label) for label in sections])
        for target in targets:
            self.assertEqual(self.doc.count(f'id="{target}"'), 1)
        fences = re.findall(r"^```\w+\n(.*?)\n```$", self.md, re.MULTILINE | re.DOTALL)
        blocks = re.findall(r"<pre><code[^>]*>(.*?)</code></pre>", self.doc, re.DOTALL)
        self.assertEqual([html.unescape(block) for block in blocks], fences)
        self.assertGreater(len(blocks), len(sections))
        self.assertNotRegex(self.md, r"(?m)^[ \t]+```")
        self.assertNotRegex(self.doc, r"\x00|```|TOK\d+|file://|HYPERROUTE DESKTOP")
        self.assertIn("HYPERROUTE CLI · v" + version(), self.doc)
        self.assertIn('content: "HyperRoute CLI User Guide"', self.doc)

    def test_every_image_is_embedded_with_a_description(self):
        images = re.findall(r'<img src="data:image/([^;]+);base64,([^"]+)" alt="([^"]+)">', self.doc)
        self.assertEqual(len(images), 11)  # Ten figures and the repeated cover screenshot.
        self.assertEqual(self.doc.count("<figcaption>"), 10)
        self.assertEqual(self.doc.count("<img "), len(images))
        self.assertEqual(images[0][2], cli.CLI.hero_alt)
        for kind, count, suffix in (("png", 7, ".png"), ("svg+xml", 4, ".svg")):
            data = [base64.b64decode(b, validate=True) for mime, b, _ in images if mime == kind]
            self.assertEqual(len(data), count)
            self.assertEqual(set(data), {path.read_bytes() for path in self.assets.glob("*" + suffix)})
        for path in self.assets.glob("*.svg"):
            root = ET.parse(path).getroot()
            for field in ("title", "desc"):
                self.assertTrue(root.findtext("{http://www.w3.org/2000/svg}" + field), path)

    def test_relative_links_and_release_readme(self):
        for target in re.findall(r"\]\(([^)#]+)\)", self.md):
            self.assertTrue((cli.DEFAULT_MD.parent / target).exists(), target)
        readme = (ROOT / "README.md").read_text(encoding="utf-8")
        reference = (ROOT / "docs" / "USER_GUIDE.md").read_text(encoding="utf-8")
        for path in (cli.DEFAULT_MD, cli.DEFAULT_PDF):
            self.assertIn(f"`docs/{path.name}`", readme)
            self.assertNotIn(f"](docs/{path.name})", readme)
            self.assertIn(f"]({path.name})", reference)

    def test_option_names_in_examples_and_diagrams_match_the_cli(self):
        source = (ROOT / "src" / "cli.cpp").read_text(encoding="utf-8")
        options = check_options.parsed_options(source)
        self.assertEqual(options, check_options.usage_options(source))
        self.assertIn(f"{len(options)} option names", self.md)
        self.assertIn(f"{sum(name.startswith('--') for name in options)} long names", self.md)
        for example in re.findall(r"^hyperroute .*", self.md.replace("\\\n", " "), re.MULTILINE):
            self.assertFalse(set(check_options.OPTION.findall(example)) - options, example)
        for svg in self.assets.glob("*.svg"):
            labels = " ".join(node.text or "" for node in ET.parse(svg).iter("{http://www.w3.org/2000/svg}text"))
            self.assertFalse(set(check_options.OPTION.findall(labels)) - options, svg)

    def test_exit_table_matches_header(self):
        header = (ROOT / "include" / "kr" / "cli.hpp").read_text(encoding="utf-8")
        constants = re.findall(r"constexpr int (kExit\w+) = (\d+);", header)
        self.assertEqual(len(constants), 6)
        for name, value in constants:
            self.assertIn(f"| {value} | `{name}` |", self.md)

    def test_tutorial_job_includes_native_rules_and_distinct_outputs(self):
        job = json.loads(self.md.split("```json\n")[1].split("```")[0])
        self.assertEqual((job["schema"], job["v"]), ("kr.job.v1", 1))
        args = job["args"]
        self.assertIn("--require-complete", args)
        self.assertNotIn("--checkpoint", args)
        for key in ("--input", "--pcb-in"):
            name = args[args.index(key) + 1]
            self.assertTrue((ROOT / "examples" / "tutorial" / "02_two_layer_bus" / name).is_file())
        self.assertEqual(len({job["result_path"], args[args.index("--output") + 1],
                              args[args.index("--report") + 1]}), 3)


class BuildTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)
        self.source = self.folder / "guide.md"
        self.text = "# HyperRoute CLI User Guide\n\n## Contents\n\n1. [Start](#1-start)\n\n---\n\n## 1. Start\n"
        self.source.write_text(self.text, encoding="utf-8")
        self.hero = self.folder / "images" / "cli-guide" / "01-cli-doctor-and-route.png"
        self.hero.parent.mkdir(parents=True)
        self.hero.write_bytes((cli.DEFAULT_MD.parent / self.hero.relative_to(self.folder)).read_bytes())

    def test_check_and_html_only_never_launch_a_browser(self):
        output = self.folder / "preview" / "guide.html"
        with mock.patch.object(cli.guide, "render_pdf") as render, redirect_stdout(io.StringIO()):
            args = ["--input", str(self.source)]
            self.assertEqual(cli.main(args + ["--check"]), 0)
            self.assertFalse(output.parent.exists())
            self.assertEqual(cli.main(args + ["--html-only", "--output", str(output)]), 0)
            render.assert_not_called()
        doc = output.read_bytes()
        self.assertNotIn(b"\r", doc)
        self.assertIn(b"data:image/png;base64,", doc)
        self.assertNotIn(b"file://", doc)

    def test_pdf_output_uses_version_and_destination(self):
        output = self.folder / "print" / "guide.pdf"

        def capture(doc, path):
            self.assertEqual(output.resolve(), path)
            self.assertIn("v" + version(), doc)
            self.assertIn('href="#1-start"', doc)
            path.write_bytes(b"test")

        with mock.patch.object(cli.guide, "render_pdf", side_effect=capture), redirect_stdout(io.StringIO()) as out:
            self.assertEqual(cli.main(["--input", str(self.source), "--output", str(output)]), 0)
            self.assertIn("4 bytes", out.getvalue())

    def test_bad_arguments_cannot_overwrite_the_pdf_or_source(self):
        for args in (["--check", "--html-only"], ["--check", "--output", "file.pdf"],
                     ["--html-only", "--output", "file.pdf"], ["--output", str(self.source)]):
            with self.subTest(args=args), redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as exc:
                cli.main(args)
            self.assertEqual(exc.exception.code, 2)
        self.assertEqual(self.source.read_text(encoding="utf-8"), self.text)

    def test_bad_source_is_rejected(self):
        for text, reason in (
            (self.text.replace("CLI User Guide", "Other"), "title"),
            (self.text.replace("#1-start", "#missing"), "contents"),
            (self.text + "### Same\n### Same\n", "duplicate"),
            (self.text + "[link](#absent)\n", "destination"),
            (self.text + "TOK42\n", "placeholder"),
            (self.text + "```bash\nopen\n", "Unclosed"),
            (self.text + "![file](guide.md)\n", "local PNG or SVG"),
        ):
            self.source.write_text(text, encoding="utf-8")
            with self.subTest(reason=reason), self.assertRaisesRegex(ValueError, reason):
                cli.build_html(self.source)
        with mock.patch.object(cli.check_version, "cmake_version", return_value=None), \
                self.assertRaisesRegex(ValueError, "CMakeLists"):
            cli.build_html(self.source)

    def test_missing_image_is_an_actionable_cli_error(self):
        self.hero.unlink()
        with redirect_stderr(io.StringIO()) as err, self.assertRaises(SystemExit) as exc:
            cli.main(["--input", str(self.source), "--check"])
        self.assertEqual(exc.exception.code, 1)
        self.assertIn(self.hero.name, err.getvalue())


class PrintedGuideTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        try:
            from pypdf import PdfReader
        except ImportError:
            raise unittest.SkipTest("PDF inspection needs pypdf")
        cls.pdf = PdfReader(io.BytesIO(cli.DEFAULT_PDF.read_bytes()))
        cls.text = [p.extract_text() for p in cls.pdf.pages]

    def test_tagged_cover_and_complete_text(self):
        catalog = self.pdf.trailer["/Root"]
        self.assertTrue(catalog["/MarkInfo"]["/Marked"])
        self.assertIn("/StructTreeRoot", catalog)
        self.assertIn("/Outlines", catalog)
        self.assertEqual(catalog["/Lang"], "en")
        self.assertIn("HYPERROUTE CLI · v" + version(), self.text[0])
        self.assertNotIn("HyperRoute / v", self.text[0])
        self.assertIn("Contents", self.text[1])
        text = "\n".join(self.text)
        self.assertNotRegex(text, r"TOK\d+|```|file://")
        self.assertIsNone(check_local_paths.HOME.search(text))
        self.assertEqual(sorted(map(int, re.findall(r"Figure (\d+)\. ", text))), list(range(1, 11)))
        for word in ("hyperroute.exe", "./hyperroute", "Code Constant", "kExitDrcFailed", "kExitSimulationFailed"):
            self.assertIn(word, text)

    def test_printed_figures_retain_the_markdown_descriptions(self):
        def descriptions(node):
            item = node.get_object() if hasattr(node, "get_object") else node
            if isinstance(item, list):
                for child in item:
                    yield from descriptions(child)
            elif isinstance(item, dict):
                # Chromium tags both the image and its surrounding figure with caption.
                if item.get("/S") == "/Figure" and "/Alt" in item:
                    yield item["/Alt"]
                if "/K" in item:
                    yield from descriptions(item["/K"])

        source = cli.DEFAULT_MD.read_text(encoding="utf-8")
        expected = [cli.CLI.hero_alt, *re.findall(r"^!\[([^\]]+)\]", source, re.MULTILINE)]
        self.assertEqual(list(descriptions(self.pdf.trailer["/Root"]["/StructTreeRoot"])), expected)

    def test_contents_links_reach_the_correct_heading(self):
        links = [a.get_object() for a in self.pdf.pages[1]["/Annots"]]
        destinations = [str(link["/Dest"]).lstrip("/") for link in links if "/Dest" in link]
        md = cli.DEFAULT_MD.read_text(encoding="utf-8")
        headings = re.findall(r"^## (\d+\. .+)$", md, re.MULTILINE)
        self.assertEqual(destinations, [cli.guide.slugify(h) for h in headings])
        named = {str(n).lstrip("/"): d for n, d in self.pdf.named_destinations.items()}
        for name, heading in zip(destinations, headings):
            page = self.pdf.get_destination_page_number(named[name])
            self.assertGreaterEqual(page, 2)
            self.assertIn(heading, " ".join(self.text[page].split()), name)
        for page in self.pdf.pages:
            for annotation in page.get("/Annots", []):
                link = annotation.get_object()
                if "/Dest" in link:
                    self.assertIn(str(link["/Dest"]).lstrip("/"), named)
                elif "/A" in link:
                    self.assertTrue(link["/A"]["/URI"].startswith("https://github.com/"))


if __name__ == "__main__":
    unittest.main()
