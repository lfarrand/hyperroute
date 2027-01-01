# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline tests for the desktop guide and its print builder."""
from contextlib import redirect_stdout
import io
from pathlib import Path
import re
import sys
import tempfile
import unittest
from unittest import mock
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))

import build_gui_guide_pdf as guide  # noqa: E402
import check_options  # noqa: E402


class MarkdownTests(unittest.TestCase):
    def test_inline_escaping_and_keyboard_labels(self):
        text = guide.render_inline("**`Ctrl+K`** *or* `Cmd+K` <&> `READY` `A`")
        self.assertEqual(text, "<strong><kbd>Ctrl+K</kbd></strong> <em>or</em> "
                         "<kbd>Cmd+K</kbd> &lt;&amp;&gt; <code>READY</code> <kbd>A</kbd>")
        self.assertEqual(guide.render_inline("`<b>**R**</b>`"), "<code>&lt;b&gt;**R**&lt;/b&gt;</code>")

    def test_links_use_the_document_or_repository(self):
        links = guide.render_inline("[`--help`](#flags) [FAQ](faq.md) [Images](images/)")
        self.assertIn('<a href="#flags"><code>--help</code></a>', links)
        self.assertIn('/blob/main/docs/faq.md">FAQ</a>', links)
        self.assertIn('/tree/main/docs/images/">Images</a>', links)
        self.assertNotIn("TOK", links)

    def test_contents_do_not_duplicate_the_body(self):
        for divider in ("---\n", ""):
            with self.subTest(divider=divider):
                source = ("# Test & print\n## Contents\n1. [Skip](#skip)\n" + divider +
                          "## 1. A & `B`\n### More\nfirst line\nsecond line\n---\n> Tip\n> **Note**")
                title, body, contents = guide.md_to_html_body(source, ROOT)
                self.assertEqual(title, "Test & print")
                self.assertEqual(contents, [("1-a--b", "1. A & `B`")])
                self.assertNotIn("Skip", body)
                self.assertIn('<h3 id="more">More</h3>', body)
                self.assertIn("<p>first line second line</p>\n<hr>", body)
                self.assertIn('class="callout">Tip<br><strong>Note</strong>', body)

    def test_lists_preserve_continuation_and_nested_items(self):
        _, body, _ = guide.md_to_html_body(
            "1. first\n   continued\n2. next\n- entry\n  - child\n- last\n\nEnd", ROOT)
        self.assertIn("<ol><li>first continued</li><li>next</li></ol>", body)
        self.assertIn('<ul><li>entry<div class="sub-item">• child</div></li><li>last</li></ul>', body)
        self.assertTrue(body.endswith("<p>End</p>"))

    def test_fences_and_escaped_table_pipes(self):
        _, body, _ = guide.md_to_html_body(
            "```sh\na < b && c\n```\n```\n## literal\n```\n"
            "| Flag | Meaning |\n|:---|---:|\n| `dark\\|light` | **Theme** |", ROOT)
        self.assertIn('<code class="lang-sh">a &lt; b &amp;&amp; c</code>', body)
        self.assertIn("<pre><code>## literal</code></pre>", body)
        self.assertIn("<tr><td><code>dark|light</code></td><td><strong>Theme</strong></td></tr>", body)

    def test_malformed_structure_fails_instead_of_hanging_or_dropping_cells(self):
        for source, error in [
            ("| malformed", "line 1"), ("##### invalid", "line 1"),
            ("```sh\ncommand", "Unclosed code block"),
            ("| A | B |\n|---|", "line 2"),
            ("| A | B |\n|---|---|\n| value |", "line 3"),
        ]:
            with self.subTest(source=source), self.assertRaisesRegex(ValueError, error):
                guide.md_to_html_body(source, ROOT)

    def test_figure_paths_captions_and_alt_text(self):
        with tempfile.TemporaryDirectory() as folder:
            base = Path(folder)
            image = base / "my image.svg"
            image.touch()
            source = '![A "quote"](my image.svg)'
            _, body, _ = guide.md_to_html_body(source + "\n\n*An **image**.*", base)
            self.assertIn('class="figure figure-svg"', body)
            self.assertIn(f'src="{image.resolve().as_uri()}" alt="A &quot;quote&quot;"', body)
            self.assertIn("<figcaption>An <strong>image</strong>.</figcaption>", body)
            for suffix in ("", "\nText"):
                self.assertNotIn("figcaption", guide.md_to_html_body(source + suffix, base)[1])
            with self.assertRaisesRegex(FileNotFoundError, "missing.png"):
                guide.md_to_html_body("![Missing](missing.png)", base)


class PublishedGuideTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.source = guide.DEFAULT_MD.read_text(encoding="utf-8")
        cls.title, cls.body, cls.toc = guide.md_to_html_body(cls.source, guide.DEFAULT_MD.parent)

    def test_github_and_print_contents_match(self):
        self.assertEqual(len(self.toc), 16)
        online = self.source.split("## Contents\n", 1)[1].split("---", 1)[0]
        self.assertEqual(re.findall(r"\]\(#([^)]+)\)", online), [sid for sid, _ in self.toc])
        html = guide.build_html_document(self.title, self.body, self.toc, "test", guide.DEFAULT_MD)
        self.assertEqual(html.count('<section class="cover">'), 1)
        self.assertEqual(html.count('<a href="#'), len(re.findall(r"\]\(#", self.source)))
        for target in re.findall(r'href="#([^"]+)"', html):
            self.assertEqual(html.count(f'id="{target}"'), 1, target)
        self.assertNotRegex(html, r"\x00|TOK\d+|<img src=\"https?://")
        self.assertIn("<code>--theme dark|light|system</code>", html)

    def test_assets_are_local_complete_and_described(self):
        figures = re.findall(r'<img src="([^"]+)" alt="([^"]+)">', self.body)
        self.assertEqual(self.body.count("<figcaption>"), 12)
        self.assertEqual(len(figures), 12)
        folder = guide.DEFAULT_MD.parent / "images" / "gui-guide"
        self.assertEqual({url for url, _ in figures}, {p.as_uri() for p in folder.iterdir()
                                                       if p.suffix in {".png", ".svg"}})
        self.assertEqual(self.body.count("figure-shot"), 8)
        self.assertEqual(self.body.count("figure-svg"), 4)
        for svg in folder.glob("*.svg"):
            root = ET.parse(svg).getroot()
            self.assertTrue(root.findtext("{http://www.w3.org/2000/svg}desc"), svg)

    def test_launch_table_matches_desktop_parser(self):
        cpp = (ROOT / "src/gui_main.cpp").read_text(encoding="utf-8")
        parsed = set(re.findall(r'\ba == "(-[a-z-]+)"', cpp))
        launch = self.source.split("## 15. ", 1)[1].split("## 16. ", 1)[0]
        flags = set()
        for line in launch.splitlines():
            if line.startswith("| `"):
                flags.update(check_options.OPTION.findall(line.split(" | ", 1)[0]))
        self.assertIn("--exit-after-frames", parsed)
        self.assertEqual(flags, parsed)

    def test_counts_distinguish_controls_from_option_names(self):
        cpp = (ROOT / "src/gui_options.cpp").read_text(encoding="utf-8")
        primary = re.findall(r'add\(SpecBuilder\("[^"]+",\s*"([^"]+)"', cpp)
        extra = re.findall(r'\.(?:neg|alias)\("([^"]+)"\)', cpp)
        cli = check_options.parsed_options((ROOT / "src/cli.cpp").read_text(encoding="utf-8"))
        self.assertEqual(set(primary + extra), cli)
        self.assertIn(f"{len(primary)} GUI settings", self.source)
        self.assertIn(f"{len(cli)} option names", self.source)


class BuildTests(unittest.TestCase):
    def test_browser_override_and_playwright_fallback(self):
        with mock.patch.dict("os.environ", {"KR_CHROME": sys.executable}):
            self.assertEqual(guide.find_browser(), str(Path(sys.executable)))
        with mock.patch("shutil.which", return_value=None), mock.patch.object(Path, "is_file", return_value=False):
            self.assertIsNone(guide.find_browser())

    def test_browser_is_offline_and_closes_even_if_print_fails(self):
        for executable, fails in [(None, False), ("test-browser", True)]:
            with self.subTest(executable=executable), tempfile.TemporaryDirectory() as folder:
                module = mock.MagicMock()
                chromium = module.sync_playwright.return_value.__enter__.return_value.chromium
                browser = chromium.launch.return_value
                page = browser.new_page.return_value
                if fails:
                    page.pdf.side_effect = RuntimeError("print failed")
                output = Path(folder) / "subdir" / "guide.pdf"
                with mock.patch.dict(sys.modules, {"playwright": mock.Mock(), "playwright.sync_api": module}), \
                        mock.patch.object(guide, "find_browser", return_value=executable):
                    if fails:
                        with self.assertRaisesRegex(RuntimeError, "print failed"):
                            guide.render_pdf("<p>test</p>", output)
                    else:
                        guide.render_pdf("<p>test</p>", output)
                chromium.launch.assert_called_once_with(**({"executable_path": executable} if executable else {}))
                browser.new_page.assert_called_once_with(offline=True)
                self.assertTrue(page.goto.call_args.args[0].startswith("file:"))
                self.assertTrue(output.parent.is_dir())
                self.assertEqual(page.pdf.call_args.kwargs["path"], str(output))
                self.assertTrue(page.pdf.call_args.kwargs["prefer_css_page_size"])
                self.assertTrue(page.pdf.call_args.kwargs["print_background"])
                browser.close.assert_called_once_with()

    def test_main_uses_project_version_and_local_hero(self):
        def capture(html, path):
            self.assertIn("v" + version, html)
            self.assertIn("01-quickstart-2d3d-dark.png", html)
            self.assertIn("HyperRoute Desktop GUI User Guide", html)
            path.write_bytes(b"test")

        version = guide.check_version.cmake_version((ROOT / "CMakeLists.txt").read_text(encoding="utf-8"))
        with tempfile.TemporaryDirectory() as folder, redirect_stdout(io.StringIO()) as status, \
                mock.patch.object(guide, "render_pdf", side_effect=capture):
            output = Path(folder) / "print.pdf"
            self.assertEqual(guide.main(["--output", str(output)]), 0)
            self.assertIn(str(output.resolve()), status.getvalue())
            self.assertIn("4 bytes", status.getvalue())

    def test_main_rejects_missing_version_or_cover_before_launch(self):
        with tempfile.TemporaryDirectory() as folder, mock.patch.object(guide, "render_pdf") as render:
            source = Path(folder) / "empty.md"
            source.write_text("# Test", encoding="utf-8")
            with mock.patch.object(guide.check_version, "cmake_version", return_value=None), \
                    self.assertRaisesRegex(ValueError, "CMakeLists.txt"):
                guide.main(["--input", str(source)])
            with self.assertRaisesRegex(FileNotFoundError, "Hero screenshot missing"):
                guide.main(["--input", str(source)])
            render.assert_not_called()


if __name__ == "__main__":
    unittest.main()
