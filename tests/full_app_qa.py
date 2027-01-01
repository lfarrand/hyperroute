# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2027 Lee Farrand
"""Run the two first-use audits against a GUI build. A skipped case cannot close a defect."""
from collections import Counter
from functools import cache
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
SUFFIX = ".exe" if os.name == "nt" else ""
CONVERTER = "test_easyeda_to_kicad EasyEdaToKiCadTests.test_native_archive_detection_and_passive_urls"
RENDER = "test_studio_render_hub StudioHubTests.test_standalone_render"
STUDIOS = "gui Quick Start publishes the working board to the studios"
PLACEMENT = "gui Applied placement is one undoable and saveable board edit"
PROJECT = "gui All project entries preserve the last valid selection"
FIRST = "gui First launch shows setup and Skip survives a restart"
PROBE = "gui Local probes are independent"
FOOTER = "gui Board matches and the footer fit both themes"
LABELS = "core One hardware recommendation locks verified precision"
TOOLBAR = "gui Scaled button groups keep their gaps"
EDITOR = "gui Compact Quick Start keeps dirty schematic close confirmation"
ISOLATION = "gui Only verified packs and qualified isolated workers"
PACK = "gui Missing tools"
SETUP = "gui First run and setup show only plain controls"

# Each entry selects an executable regression. One repair can close both reports.
CASES = {
    "AG-001": (PLACEMENT,),
    "AG-002": (RENDER, "core Studio output requires an independent render"),
    "AG-003": (FIRST, "gui ImGui opens a recent project"),
    "AG-004": (PROBE, PACK, SETUP, ISOLATION),
    "AG-005": (PROJECT, CONVERTER),
    "AG-006": (FOOTER,),
    "AG-007": (STUDIOS, PLACEMENT),
    "AG-008": (ISOLATION, "gui A worker without inference"),
    "AG-009": (CONVERTER,),
    "AG-010": (CONVERTER,),
    "AG-011": (STUDIOS, "gui Order panel presents the previous review"),
    "AG-012": (TOOLBAR, FOOTER) + (("capture themes",) if os.name == "nt" else ()),
    "AG-013": ("gui A cancelled placement job", "gui The placement panel renders"),
    "AG-014": ("core Built-in symbols have their own library identity", "gui The schematic workspace places"),
    "AG-015": ("test_prompt_studio_ui HTTPTest.test_local_page_and_templates",
               "test_prompt_studio_ui ControllerTest.test_cancellation_survives_locked_staging_folder"),
    "AG-016": ("test_studio_render_hub StudioHubTests.test_binding_and_authentication",),
    "AG-017": ("gui Empty enclosure gives the board path", STUDIOS),
    "AG-018": ("test_package_ai_runtime PackageTests.test_helper_usage", "core Worker handshake", CONVERTER),
    "AG-019": ("core CLI guidance is opt-in",
               "test_hyperroute_mcp_server HyperRouteMcpServerTests.test_listing_requires_successful_initialization"),
    "AG-020": (SETUP, LABELS, TOOLBAR, "gui The copilot shortcut leaves a focused text field active"),
    "AG-021": (TOOLBAR,),
    "AG-022": (EDITOR, "gui The schematic workspace places"),
    "CF-001": ("gui Double click enters an empty new child",),
    "CF-002": (PLACEMENT,),
    "CF-003": (PACK, ISOLATION, "gui A worker without inference"),
    "CF-004": (FOOTER,),
    "CF-005": (RENDER,),
    "CF-006": (FIRST,),
    "CF-007": (PROBE,),
    "CF-008": (PROJECT, CONVERTER),
    "CF-009": ("gui IPC registration resolves bare commands", "gui CF-009 Step 3", "gui CF-009 Resume",
               "gui ImGui opens a recent project", "setup mcp_onboarding_bridge.py"),
    "CF-010": ("gui ImGui opens a recent project",),
    "CF-011": ("gui CF-011",),
    "CF-012": ("core All preview modes load the same DSN",),
    "CF-013": ("gui CF-013",),
    "CF-014": ("core Quick View 2D camera fit", "core Quick View 3D fit constrains"),
    "CF-015": (EDITOR, "gui Double click enters an empty new child"),
    "CF-016": (STUDIOS,),
    "CF-017": ("gui Classifications are exact", "gui Order panel presents the previous review"),
    "CF-018": (STUDIOS,),
    "CF-019": (CONVERTER,),
    "CF-020": ("test_studio_render_hub StudioHubTests.test_client_disconnects_after_failed_reconnect",),
    "CF-021": ("test_studio_render_hub StudioHubTests.test_limits_and_bad_input",),
    "CF-022": (SETUP, LABELS, "gui Tier budgets keep the viewport reserve"),
    "CF-023": ("core Watch rounds the displayed distance",),
    "CF-024": (CONVERTER,),
}


def check_capture(path, scale, dark):
    # The desktop capture writer emits unfiltered 8-bit RGBA scanlines.
    data = path.read_bytes()
    width, height, depth, color = struct.unpack(">IIBB", data[16:26])
    if (width, height, depth, color) != (1280 * scale, 800 * scale, 8, 6):
        raise ValueError(f"Unexpected capture size or format in {path.name}")
    start = 8
    pixels = bytearray()
    while start < len(data):
        length = int.from_bytes(data[start:start + 4], "big")
        if data[start + 4:start + 8] == b"IDAT":
            pixels.extend(data[start + 8:start + 8 + length])
        start += length + 12
    raw = zlib.decompress(pixels)
    stride = width * 4 + 1
    if len(raw) != height * stride or any(raw[::stride]):
        raise ValueError("Invalid scanline data")

    def luminance(rgb):
        values = [v / 255 for v in rgb]
        return sum(weight * (v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4)
                   for weight, v in zip((0.2126, 0.7152, 0.0722), values))

    # Inspect the Quick Start heading and card labels. Ignore isolated edge pixels.
    colors = Counter(raw[i:i + 3] for y in range(90 * scale, 225 * scale)
                     for i in range(y * stride + 1 + 270 * scale * 4, y * stride + 1 + 490 * scale * 4, 4))
    background = luminance(colors.most_common(1)[0][0])
    ink = [luminance(rgb) for rgb, count in colors.items() if count >= 80 * scale and max(rgb) - min(rgb) < 35]
    text = max(ink) if dark else min(ink)
    ratio = (max(background, text) + 0.05) / (min(background, text) + 0.05)
    print(f"{path.name} contrast {ratio:.2f}")
    if (background < 0.5) != dark or ratio < 4.5:
        raise ValueError(f"Check the theme and text contrast in {path.name}")


@cache
def run(build, case):
    suite, name = case.split(" ", 1)
    if suite == "capture":
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for scale in (1, 2):
                dark, light = (root / f"{theme}-{scale}.png" for theme in ("dark", "light"))
                subprocess.run([build / ("hyperroute-gui" + SUFFIX), "--width", str(1280 * scale),
                                "--height", str(800 * scale), "--zoom", str(scale),
                                "--screenshot-dark", dark, "--screenshot-light", light],
                               env=dict(os.environ, APPDATA=tmp, LOCALAPPDATA=tmp), check=True, timeout=120)
                check_capture(dark, scale, True)
                check_capture(light, scale, False)
        return True
    if suite == "setup":
        bridge = build / "setup/kicad_plugin/hyperroute_ipc" / name
        cmd = [sys.executable, "-I", "-S", "-B", bridge, ROOT / "tests/fixtures/release_jobset"]
        tokens = subprocess.check_output(cmd, timeout=20)
        return 0 < int(tokens) < 2000
    if suite in ("core", "gui"):
        runner = "kr_gui_tests" if suite == "gui" else "kr_tests"
        cmd = [build / "tests" / (runner + SUFFIX), name + "*", "-r", "xml"]
    else:
        cmd = [sys.executable, ROOT / "tests/python" / (suite + ".py"), name]
    proc = subprocess.run(cmd, cwd=ROOT / "tests/fixtures", capture_output=True, timeout=120)
    if not proc.returncode:
        if suite in ("core", "gui"):
            cases = ET.fromstring(proc.stdout).find("OverallResultsCases")
            if cases is not None and int(cases.get("successes")) > 0 and not int(cases.get("skips", 0)):
                return True
        elif b"Ran 1 test" in proc.stderr and b"skipped=" not in proc.stderr:
            return True
    print(case, (proc.stdout + proc.stderr).decode(errors="replace"), file=sys.stderr)
    return False


def main(build):
    expected = {f"{prefix}-{i:03d}" for prefix, end in (("AG", 22), ("CF", 24)) for i in range(1, end + 1)}
    if CASES.keys() != expected or not all(CASES.values()):
        raise ValueError("Incomplete audit list")
    os.environ.update(KR_NATIVE_WORKER=str(build / ("hyperroute-ai-worker" + SUFFIX)),
                      KR_EASYEDA_CONVERTER=str(build / ("kr_easyeda_to_kicad" + SUFFIX)),
                      KR_STUDIO_EXECUTABLE=str(build / ("hyperroute" + SUFFIX)),
                      KR_STUDIO_BOARD=str(ROOT / "rules/pic_programmer-rules.kicad_pcb"))
    passed = 0
    for finding, checks in CASES.items():
        results = [run(build, case) for case in checks]
        print(finding, "PASS" if all(results) else "FAIL", flush=True)
        passed += all(results)
    print(f"{passed}/{len(expected)} audit cases passed")
    return int(passed != len(expected))


if __name__ == "__main__":
    sys.exit(main(Path(sys.argv[1]).resolve(strict=True)))
