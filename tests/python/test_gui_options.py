# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Anti-drift verification: 100% of CLI options parsed by src/cli.cpp exist in src/gui_options.cpp,
and every CLI flag declared in src/gui_options.cpp is a real option parsed by src/cli.cpp."""
import io
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib
from contextlib import redirect_stdout

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import check_options as co  # noqa: E402
import gui_icon as gi  # noqa: E402

SPEC_FLAG = re.compile(r'SpecBuilder\(\s*"([^"]+)"\s*,\s*"(--?[a-z][a-z0-9-]*)"')
EXTRA_FLAG = re.compile(r'\.(?:alias|neg)\(\s*"(--?[a-z][a-z0-9-]*)"\s*\)')


def gui_catalog_entries(source_text):
    """Return (ids_list, flags_set) declared in src/gui_options.cpp."""
    ids = []
    flags = set()
    for m in SPEC_FLAG.finditer(source_text):
        ids.append(m.group(1))
        flags.add(m.group(2))
    for m in EXTRA_FLAG.finditer(source_text):
        flags.add(m.group(1))
    return ids, flags


class GuiOptionCatalogSync(unittest.TestCase):
    def test_gui_covers_all_cli_options_with_zero_drift(self):
        with open(os.path.join(ROOT, "src", "cli.cpp"), encoding="utf-8") as f:
            cli_src = f.read()
        with open(os.path.join(ROOT, "src", "gui_options.cpp"), encoding="utf-8") as f:
            gui_src = f.read()

        cli_flags = co.parsed_options(cli_src)
        ids, gui_flags = gui_catalog_entries(gui_src)

        self.assertGreaterEqual(len(cli_flags), 205)
        self.assertEqual(len(ids), len(set(ids)), "duplicate option id in src/gui_options.cpp")
        missing = sorted(cli_flags - gui_flags)
        extra = sorted(gui_flags - cli_flags)
        self.assertEqual(missing, [], f"CLI options missing from GUI catalog: {missing}")
        self.assertEqual(extra, [], f"GUI options not parsed by src/cli.cpp: {extra}")
        self.assertEqual(gui_flags, cli_flags)


class GuiLaunch(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        router = os.environ.get("KR_ROUTER")
        name = "hyperroute-gui.exe" if os.name == "nt" else "hyperroute-gui"
        default = Path(router).with_name(name) if router else Path(ROOT, "build", name)
        cls.gui = Path(os.environ.get("KR_GUI", default)).resolve()
        if not cls.gui.is_file():
            raise unittest.SkipTest("Set KR_GUI to the desktop executable")

    def launch(self, *args):
        return subprocess.run([self.gui, *args], capture_output=True, timeout=60)

    def test_worker_help_and_final_frame(self):
        worker = self.gui.with_name("hyperroute-ai-worker" + self.gui.suffix)
        if not worker.is_file():
            self.skipTest("Native worker not built")
        for arg, code in (("--help", 0), ("--unknown", 2)):
            result = subprocess.run([worker, arg], capture_output=True, timeout=15)
            self.assertEqual(result.returncode, code)
            self.assertIn(b"JSON", result.stdout + result.stderr)
        frame = json.dumps(dict(protocol_version=1, op="self_test", id="last")).encode()
        result = subprocess.run([worker, "--sandbox=off"], input=frame, capture_output=True, timeout=15)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(json.loads(result.stdout)["id"], "last")

    @unittest.skipIf(sys.platform.startswith("linux") and not
                     (os.getenv("DISPLAY") or os.getenv("WAYLAND_DISPLAY")), "Capture needs a display")
    def test_unicode_board_capture_for_each_view(self):
        source = Path(ROOT, "tests/fixtures/cross_format/dsn/hr_crossfmt_4l.dsn")
        with tempfile.TemporaryDirectory() as d:
            board = Path(d, "\u96fb\u8def \u0394.DSN")
            board.write_bytes(source.read_bytes())
            for mode in ("quickstart", "layers", "xray"):
                with self.subTest(mode=mode):
                    shot = board.with_suffix("." + mode + ".png")
                    result = self.launch("--demo-board", board, "--screenshot-" + mode, shot)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    self.assertTrue(shot.read_bytes().startswith(gi.PNG_SIGNATURE))

    def test_bad_arguments_give_one_diagnostic(self):
        for args in [("--width", "abc"), ("--width", "799"), ("--height", "-1"),
                     ("--exit-after-frames", "0"), ("--exit-after-frames", "2x"),
                     ("--zoom", "99"), ("--zoom",), ("--theme",), ("--xray-net", "")]:
            with self.subTest(args=args):
                result = self.launch(*args, "--version")
                self.assertEqual(result.returncode, 64, result.stderr)
                self.assertEqual(len(result.stderr.splitlines()), 1)
                self.assertIn(args[0].encode(), result.stderr)

    @unittest.skipIf(sys.platform.startswith("linux") and not
                     (os.getenv("DISPLAY") or os.getenv("WAYLAND_DISPLAY")), "Capture needs a display")
    def test_capture_requires_a_loadable_board_and_a_known_net(self):
        board = Path(ROOT, "tests/fixtures/cross_format/dsn/hr_crossfmt_4l.dsn")
        with tempfile.TemporaryDirectory() as d:
            broken = Path(d, "broken.kicad_pcb")
            broken.write_text("(kicad_pcb", encoding="utf-8")
            shot = Path(d, "capture.png")
            for mode in ("quickstart", "layers", "xray"):
                with self.subTest(mode=mode):
                    result = self.launch("--demo-board", broken, "--screenshot-" + mode, shot)
                    self.assertEqual(result.returncode, 1, result.stderr)
                    self.assertIn(b"unterminated", result.stderr)
                    self.assertFalse(shot.exists())
            result = self.launch("--demo-board", board, "--screenshot-xray", shot, "--xray-net", "absent")
            self.assertEqual(result.returncode, 1, result.stderr)
            self.assertIn(b"absent", result.stderr)
            self.assertFalse(shot.exists())
            result = self.launch("--screenshot-layers", shot, "--zoom", "250%")
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertTrue(shot.read_bytes().startswith(gi.PNG_SIGNATURE))


class GuiAppIconSync(unittest.TestCase):
    def test_macos_iconset_has_each_standard_and_retina_size(self):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d, "HyperRoute.iconset")
            self.assertEqual(gi.main(["--iconset", str(path)]), 0)
            expected = {f"icon_{size}x{size}{suffix}.png": size * scale
                        for size in (16, 32, 128, 256, 512) for suffix, scale in (("", 1), ("@2x", 2))}
            self.assertEqual({p.name for p in path.iterdir()}, set(expected))
            for name, pixels in expected.items():
                png = (path / name).read_bytes()
                self.assertTrue(png.startswith(gi.PNG_SIGNATURE), name)
                self.assertEqual(struct.unpack_from(">II", png, 16), (pixels, pixels), name)
            self.assertEqual((path / "icon_16x16.png").read_bytes(), gi.png_bytes(16))

    def test_release_checks_the_installed_macos_icon(self):
        cmake = Path(ROOT, "CMakeLists.txt").read_text(encoding="utf-8")
        for rule in ("MACOSX_BUNDLE TRUE", "MACOSX_BUNDLE_ICON_FILE HyperRoute.icns",
                     "MACOSX_PACKAGE_LOCATION Resources", "BUNDLE DESTINATION . COMPONENT GUI",
                     '"${KR_ICONUTIL}" -c icns', "DEPENDS tools/gui_icon.py"):
            self.assertIn(rule, cmake)
        release = Path(ROOT, ".github/workflows/release.yml").read_text(encoding="utf-8")
        build = release.split("\n  build:\n", 1)[1].split("\n  verify:\n", 1)[0]
        self.assertIn("os: macos-latest", build)
        self.assertIn("brew install glfw", build)
        self.assertIn("gui=ON", build)
        self.assertIn('-DKR_BUILD_GUI="$gui"', build)
        for check in ('cmake --install "$build" --component GUI', "hyperroute-gui.app/Contents",
                      "plutil -extract CFBundleIconFile", "$contents/Resources/HyperRoute.icns",
                      'cmp "$build/HyperRoute.icns" "$icon"', "iconutil -c iconset"):
            self.assertIn(check, build)

    def test_committed_ico_matches_generator(self):
        ico_path = os.path.join(ROOT, "src", "gui_icon.ico")
        with open(ico_path, "rb") as f:
            committed = f.read()
        generated = gi.ico_bytes()
        self.assertEqual(committed, generated, "src/gui_icon.ico is out of date; run python3 tools/gui_icon.py")

        entries = gi.parse_ico(committed)
        self.assertEqual([e["width"] for e in entries], list(gi.SIZES))
        self.assertEqual([e["height"] for e in entries], list(gi.SIZES))
        self.assertEqual([e["format"] for e in entries], ["bmp", "bmp", "bmp", "bmp", "bmp", "png"])
        for entry in entries:
            self.assertEqual(entry["bpp"], 32)
            self.assertEqual(entry["planes"], 1)

        # Verify the deterministic pure-Python DEFLATE stream inside the 256x256 PNG decodes
        # cleanly via zlib to the exact expected RGBA scanlines.
        png_data = entries[-1]["payload"]
        pos = len(gi.PNG_SIGNATURE)
        idat = bytearray()
        while pos < len(png_data):
            length, tag = struct.unpack(">I4s", png_data[pos:pos + 8])
            if tag == b"IDAT":
                idat += png_data[pos + 8:pos + 8 + length]
            pos += 12 + length
        raw_scanlines = zlib.decompress(bytes(idat))
        expected_rgba = gi.rgba_pixels(256)
        self.assertEqual(len(raw_scanlines), 256 * (1 + 256 * 4))
        reconstructed = b"".join(raw_scanlines[j * 1025 + 1:(j + 1) * 1025] for j in range(256))
        self.assertEqual(reconstructed, expected_rgba)

    def test_icon_rendering_and_cli(self):
        rgba = gi.rgba_pixels(32)
        self.assertEqual(len(rgba), 32 * 32 * 4)
        # Corners outside the rounded square are transparent.
        self.assertEqual(rgba[3], 0)
        # Center of bottom-left via hole (0.26, 0.72) is dark badge fill, not bright copper.
        hx, hy = int(0.26 * 32), int(0.72 * 32)
        h_idx = (hy * 32 + hx) * 4
        self.assertEqual(rgba[h_idx + 3], 255)
        self.assertLess(rgba[h_idx], 100)
        # Copper ring beside the via hole has high red/orange channel.
        rx = int((0.26 + 0.10) * 32)
        r_idx = (hy * 32 + rx) * 4
        self.assertGreater(rgba[r_idx], 180)

        # Exercise small-stride deterministic DEFLATE round-trip and error guards.
        sample = b"\x00\x01\x02\x03" * 20 + b"abcdef"
        self.assertEqual(zlib.decompress(gi._deterministic_zlib_compress(sample, 4)), sample)
        with self.assertRaises(ValueError):
            gi._encode_len(2)
        with self.assertRaises(ValueError):
            gi._encode_dist(0)

        with self.assertRaises(ValueError):
            gi.rgba_pixels(0)
        for bad in (b"", b"\x00\x00\x02\x00\x01\x00", b"\x00\x00\x01\x00\x01\x00\x10\x10",
                    b"\x00\x00\x01\x00\x01\x00" + b"\x10\x10\x00\x00\x01\x00\x20\x00\xff\x00\x00\x00\x16\x00\x00\x00"):
            with self.assertRaises(ValueError):
                gi.parse_ico(bad)

        with tempfile.TemporaryDirectory() as d, redirect_stdout(io.StringIO()) as out:
            dst = os.path.join(d, "test.ico")
            self.assertEqual(gi.main([dst]), 0)
            with open(dst, "rb") as f:
                self.assertEqual(f.read(), gi.ico_bytes())
        self.assertIn("6 sizes", out.getvalue())


if __name__ == "__main__":
    unittest.main()
