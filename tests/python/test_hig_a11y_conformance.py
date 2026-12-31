# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Headless HIG checks (item 524). Set KR_HIG_STRICT=1 to reject even audited legacy sites."""

import ast
from collections import Counter
from html.parser import HTMLParser
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest
import warnings

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import review_record
import route_pictures
import visual_report


def read(path):
    return (ROOT / path).read_text(encoding="utf-8")


# The optional ImGui shell still has a POSIX process picker. The native
# adapters have no exceptions. Match the existing expressions once each,
# never the whole source file or a count of arbitrary command names.
LEGACY_PICKER = (
    'return run_dialog_process({"osascript", "-e", script}, out_selected);',
    'std::vector<std::string> zenity_args = {"zenity", "--file-selection", "--title=" + (title.empty() ? "Select Path" : title)};',
    'std::vector<std::string> kdialog_args = {"kdialog"};',
)
SHELL = re.compile(r"\b(?:osascript|zenity|kdialog)\b", re.I)


def native_sites(source, path=""):
    # The second return is unreachable on macOS. Require the preceding
    # platform guard and the Mac return, so a moved binding is not exempt.
    if path == "src/native_shell.cpp":
        source = source.replace(
            'if (host == ShellHost::AppKitSwiftUI)\n'
            '        return pane == ShellPane::Sidebar ? "Ctrl+Cmd+S" : "Option+Cmd+I";\n'
            '    return pane == ShellPane::Sidebar ? "Ctrl+Shift+B" : "Ctrl+Shift+I";', "", 1)
    if path == "src/workbench_palette_drawer.cpp":
        source = source.replace(
            'return platform == Platform::MacOS ? "Cmd+K" : "Ctrl+K";', "", 1)
    if path == "src/gui_ai_quiet_canvas.cpp":
        source = source.replace(
            'if (chord == "Cmd+K" || chord == "Ctrl+K") return request(CanvasSurface::CommandBar, true);', "", 1)
    if path == "src/gui_local_ai_panel.cpp":
        source = source.replace(
            'ImGui::GetIO().ConfigMacOSXBehaviors ? "Cmd+K" : "Ctrl+K"', "", 2)
    if path == "src/keymap_presets.cpp":
        translator = 'if (command_primary_ && key.starts_with("Ctrl+")) key.replace(0, 4, "Cmd");'
        if translator in source:
            source = source.replace(translator, "", 1)
            source = re.sub(r"constexpr Command commands\[\] = \{.*?\};", "", source, count=1, flags=re.S)
    for line in source.splitlines():
        if not line.lstrip().startswith("//"):
            for match in SHELL.finditer(line):
                yield match.group().lower(), line.strip()
            for match in re.finditer(r'"Ctrl\+(?!Cmd\+)[^"]+"', line):
                yield "Ctrl-only shortcut", match.group(), line.strip()


def plugin_sites(source):
    tree = ast.parse(source)
    methods = [n for n in ast.walk(tree) if isinstance(n, ast.FunctionDef)]
    for node in ast.walk(tree):
        if isinstance(node, ast.Attribute) and node.attr in ("YES_NO", "STAY_ON_TOP"):
            method = next((m.name for m in reversed(methods)
                           if m.lineno <= node.lineno <= m.end_lineno), "<module>")
            yield "wx." + node.attr, method, source.splitlines()[node.lineno - 1].strip()
        if isinstance(node, ast.ImportFrom) and node.module == "wx":
            for name in node.names:
                if name.name in ("YES_NO", "STAY_ON_TOP"):
                    yield "wx." + name.name, "import", name.asname
        if isinstance(node, ast.Constant) and isinstance(node.value, str):
            for command in SHELL.findall(node.value):
                yield command, node.lineno


# Item 520's native model did not change these wx dialogs on the 522 base.
# Each exception names its method, exact line and multiplicity. Remove the
# entry with the fix. A second occurrence in the same method must fail.
LEGACY_UI = {
    "src/gui_dialogs.cpp": [(SHELL.search(line).group(), line) for line in LEGACY_PICKER],
    "kicad_plugin/hyperroute/action.py": [
        ("wx.YES_NO", "Run", '"HyperRoute", wx.YES_NO | wx.ICON_QUESTION, parent) != wx.YES:')
    ],
    "kicad_plugin/hyperroute_ipc/hr_ui.py": [
        ("wx.STAY_ON_TOP", name, "style=wx.DEFAULT_DIALOG_STYLE | wx.RESIZE_BORDER | wx.STAY_ON_TOP"
         + (")" if name == "table" else ","))
        for name in ("table", "preview", "corridor_preview", "pad_finding", "settings_tabs", "pair_tuner_preview")
    ],
}


def enforce(path, violations, audited=()):
    actual = Counter(violations)
    known = Counter(audited)
    if os.environ.get("KR_HIG_STRICT") == "1":
        known.clear()
    if actual - known:
        raise AssertionError(f"{path}: HIG violations: {actual - known}")
    if actual:
        warnings.warn(f"{path}: audited HIG exceptions: {actual}", stacklevel=2)
    if (actual or path in LEGACY_UI) and known - actual:
        raise AssertionError(f"{path}: remove obsolete HIG exceptions: {known - actual}")


class Markup(HTMLParser):
    def __init__(self, html):
        super().__init__()
        self.ids = {}
        self.canvases = {}
        self.live = False
        self.unfocusable = []
        self.css = ""
        self.script = ""
        self.section = ""
        self.feed(html)
        self.close()

    def handle_starttag(self, tag, attrs):
        attr = dict(attrs)
        if tag in ("style", "script"):
            self.section = tag
        if "id" in attr:
            self.ids[attr["id"]] = attr
        if tag == "canvas":
            self.canvases[attr.get("id", "")] = attr
        if ("onclick" in attr or attr.get("role") == "button") and tag not in ("button", "input", "select"):
            if not (tag == "a" and attr.get("href")) and attr.get("tabindex") != "0":
                self.unfocusable.append(attr.get("id", tag))
        self.live |= attr.get("aria-live") in ("polite", "assertive")
        self.css += "\n" + attr.get("style", "")

    def handle_endtag(self, tag):
        if tag == self.section:
            self.section = ""

    def handle_data(self, data):
        if self.section == "style":
            self.css += data
        if self.section == "script":
            self.script += data


MEDIA = ("prefers-color-scheme:light", "prefers-color-scheme:dark", "prefers-contrast:more",
         "forced-colors:active", "prefers-reduced-motion:reduce")


def css_rules(css):
    css = re.sub(r"/\*.*?\*/", "", css, flags=re.S).lower()
    for query in MEDIA:
        feature, value = query.split(":")
        if not re.search(r"@media\s*\(\s*" + feature + r"\s*:\s*" + value + r"\s*\)\s*\{\s*[^}\s]", css):
            yield query
    if not re.search(r":focus-visible[^{]*\{[^}]*\boutline\s*:\s*(?!none\b|0\b)\S", css):
        yield ":focus-visible"
    for size in re.findall(r"\bfont(?:-size)?\s*:\s*(?:[\w-]+\s+)*([\d.]+)px", css):
        if float(size) < 12:
            yield "font " + size + "px"


def html_rules(page, canvases=(), statuses=()):
    yield from css_rules(page.css)
    for name in page.unfocusable:
        yield f"keyboard focus for {name}"
    if not page.live:
        yield "aria-live"
    for name in statuses:
        if name not in page.ids:
            yield f"missing status #{name}"
        elif page.ids[name].get("aria-live") != "polite":
            yield f"#{name} aria-live=polite"
    for name in canvases:
        if name not in page.canvases:
            yield f"missing canvas #{name}"
            continue
        attrs = page.canvases[name]
        if attrs.get("tabindex") != "0":
            yield f"canvas #{name} tabindex=0"
        if not attrs.get("aria-label", "").strip():
            yield f"canvas #{name} aria-label"


# Inventory of the pre-523 templates at bb27e528b. Keep the missing features
# explicit, including font sizes. Accept only a clean page or the exact
# audited set. A partial fix must remove the corresponding exceptions.
CSS_DEBT = (*MEDIA, ":focus-visible")
LIVE = "src/live_view.cpp"
SCENE = "src/live_scene.cpp"
GERBER = "src/gerber_view.cpp"
AUDIT = "src/audit_report.cpp"
VISUAL = "tools/visual_report.py"
PAGES = {
    LIVE: (("board", "board3d"), ("stage", "net-info", "bom-sel-info")),
    SCENE: (("",), ("scene-ref", "scene-proj-badge")),
    GERBER: (("board",), ("status",)),
    VISUAL: (("diff-canvas",), ("diff-selection-info",)),
    AUDIT: ((), ()),
}
LEGACY_HTML = {
    LIVE: (*CSS_DEBT, "aria-live", "#stage aria-live=polite", "#net-info aria-live=polite",
           "#bom-sel-info aria-live=polite", "canvas #board tabindex=0", "canvas #board aria-label",
           "canvas #board3d tabindex=0", "canvas #board3d aria-label",
           *["font 11px"] * 12, *["font 10px"] * 2, *["font 10.5px"] * 2),
    SCENE: (*CSS_DEBT, "canvas # tabindex=0", *["font 11px"] * 4, *["font 10px"] * 2,
            "progress aria-live", "warning aria-live", "H intercepts text input"),
    GERBER: (*CSS_DEBT, "aria-live", "#status aria-live=polite", "canvas #board tabindex=0",
             "canvas #board aria-label"),
    VISUAL: (*CSS_DEBT, "aria-live", "#diff-selection-info aria-live=polite",
             "canvas #diff-canvas tabindex=0", *["font 11px"] * 5, *["font 11.5px"] * 2, "font 10.5px"),
    AUDIT: tuple(q for q in CSS_DEBT if q != "prefers-color-scheme:dark") + ("aria-live",),
    "tools/dashboard/index.html": (*MEDIA, "aria-live", "font 11px", "font 11px", "font 10px"),
    "tools/route_pictures.py": (*CSS_DEBT, "font 11.5px"),
    "tools/assembly_checklist.html": CSS_DEBT,
    "tools/cable_assembly.html": CSS_DEBT,
    "tools/review_record.py": CSS_DEBT,
    "tools/model_check.py": CSS_DEBT,
    "src/emc_audit.cpp": CSS_DEBT,
    "src/spice_sim.cpp": CSS_DEBT,
    "src/dc_cases.cpp": CSS_DEBT,
}


def style_block(text):
    return re.search(r"<style>(.*?)</style>", text, re.S).group(1)


def scene_markup(script):
    return re.search(r"panel\.innerHTML\s*=\s*\x60(.*?)\x60", script, re.S).group(1)


def scene_rules(markup, source):
    if not re.search(r'<output\b[^>]*aria-live="polite"', markup):
        yield "progress aria-live"
    warning = source.split("note.id='scene-warning';", 1)[1].split("nav.append", 1)[0]
    if not re.search(r"note\.setAttribute\('aria-live',\s*'polite'\)", warning):
        yield "warning aria-live"
    handler = source.split("panel.onkeydown", 1)[1].split("hide()", 1)[0]
    if not re.search(r"if\s*\(editing\(e\)\)\s*return", handler):
        yield "H intercepts text input"


def viewer_pages():
    binary = os.environ.get("KR_TESTS")
    if binary:
        with tempfile.TemporaryDirectory() as directory:
            subprocess.run([str(Path(binary).resolve()), "[.hig-export]"], cwd=directory,
                           env=dict(os.environ, KR_HIG_EXPORT="1"), check=True)
            def page(name):
                return (Path(directory) / (name + ".html")).read_text(encoding="utf-8")
            return {LIVE: page("live"), SCENE: scene_markup(page("scene")),
                    GERBER: page("gerber"), AUDIT: page("audit")}
    # A standalone source check needs no CMake build. CTest always passes
    # KR_TESTS and examines the assembled documents above.
    live = read(LIVE)
    gerber = re.sub(r'"\s*<<\s*"', '', read(GERBER)).replace('\\"', '"')
    audit = read(AUDIT).replace('\\"', '"')
    return {LIVE: live[live.index("<!"):live.index("<script>")],
            SCENE: scene_markup(read(SCENE)),
            GERBER: "<style>" + style_block(gerber) + "</style>" + gerber[gerber.index("<canvas"):],
            AUDIT: "<style>" + style_block(audit) + "</style>" + audit[audit.index("<body>"):]}


class HigConformance(unittest.TestCase):
    def test_native_paths(self):
        for folder in ("src", "include", "kicad_plugin"):
            for file in sorted((ROOT / folder).rglob("*")):
                if file.suffix not in {".py", ".cpp", ".hpp", ".mm", ".h", ".cc"}:
                    continue
                path = file.relative_to(ROOT).as_posix()
                source = read(path)
                sites = plugin_sites(source) if file.suffix == ".py" else native_sites(source, path)
                with self.subTest(path=path):
                    enforce(path, sites, LEGACY_UI.get(path, ()))

    def test_viewers(self):
        pages = viewer_pages()
        board = visual_report.parse_kicad_pcb(
            "(kicad_pcb (version 20260206) (layers (0 F.Cu signal) (2 B.Cu signal)) "
            "(gr_rect (start 0 0) (end 32 20) (layer Edge.Cuts)))")
        pages[VISUAL] = visual_report.build_report_html(
            board, interactive_diff=visual_report.compute_interactive_diff(board, board))
        for path, html in pages.items():
            with self.subTest(path=path):
                page = Markup(html)
                self.assertTrue(page.css, path)
                if path == SCENE:
                    # The scene dialog inherits the live page's color scheme.
                    page.css += "\n".join(re.findall(
                        r"@media\s*\(prefers-color-scheme:[^)]+\)\s*\{[^}]+\}", style_block(pages[LIVE])))
                if path == VISUAL:
                    self.assertRegex(page.script, r"key\s*===\s*['\"]Escape['\"]\)\s*selectChange\(-1\)")
                if path == GERBER and os.environ.get("KR_TESTS"):
                    self.assertRegex(page.script, r"toLowerCase\(\)\s*===\s*['\"]f['\"][^;{}\n]*\bfit\(\)")
                issues = list(html_rules(page, *PAGES[path]))
                if path == SCENE:
                    issues.extend(scene_rules(html, read(SCENE)))
                enforce(path, issues, LEGACY_HTML[path])

    def test_preserved_shortcuts_and_announcements(self):
        scene = read(SCENE)
        for path in (SCENE, GERBER, VISUAL):
            self.assertIn("keydown", read(path), path)
        self.assertRegex(read(GERBER), r"toLowerCase\(\)\s*===\s*['\"]f['\"][^;{}\n]*\bfit\(\)")
        handler = scene[scene.index("panel.onkeydown"):scene.index("button.onclick=()=>{", scene.index("panel.onkeydown"))]
        self.assertRegex(handler, r"key\.toLowerCase\(\)\s*===\s*['\"]h['\"]")
        self.assertIn("hide()", handler)
        self.assertIn("e.shiftKey", handler)
        for key in ("ArrowLeft", "ArrowRight", "ArrowUp", "ArrowDown", "+", "=", "-"):
            self.assertRegex(scene, "['\"]" + re.escape(key) + "['\"]", f"{SCENE}: keyboard {key}")
        self.assertRegex(scene, r"note\.id='scene-error';\s*note\.role='alert';")
        for path, transitions in (("src/live_view_3d.cpp", ("animateTransition", "toggleFlythrough")),
                                  (SCENE, ("transitionTo2D", "transitionTo3D", "toggleFlythrough"))):
            source = read(path)
            missing = []
            for name in transitions:
                body = source.split("function " + name + "(", 1)[1].split("\n  }", 1)[0]
                if "reducedMotion.matches" not in body:
                    missing.append(name + " reduced motion")
            with self.subTest(path=path):
                enforce(path, missing, [name + " reduced motion" for name in transitions])

    def test_other_offline_pages(self):
        # publish_dashboard ships dashboard/index.html. The other static
        # reports have no changing status to announce.
        for path in ("tools/dashboard/index.html", "tools/assembly_checklist.html", "tools/cable_assembly.html"):
            with self.subTest(path=path):
                enforce(path, html_rules(Markup(read(path))), LEGACY_HTML[path])
        index = route_pictures.build_index_html(dict(
            base_commit="", head_commit="", kicad_version="", boards=[],
            counts=dict(total=0, changed=0, unchanged=0, failed=0)))
        styles = {"tools/route_pictures.py": style_block(index), "tools/review_record.py": review_record._STYLE}
        for path in ("src/dc_cases.cpp", "src/emc_audit.cpp", "src/spice_sim.cpp", "tools/model_check.py"):
            styles[path] = style_block(read(path))
        for path, css in styles.items():
            with self.subTest(path=path):
                enforce(path, css_rules(css), LEGACY_HTML[path])

    def test_seeded_violations(self):
        for flag in ("YES_NO", "STAY_ON_TOP"):
            with self.assertRaisesRegex(AssertionError, "plugin.py.*wx." + flag):
                enforce("plugin.py", plugin_sites(f"style = wx . {flag}"))
            with self.assertRaisesRegex(AssertionError, "plugin.py.*wx." + flag):
                enforce("plugin.py", plugin_sites(f"from wx import {flag} as style"))
        for name in ("osascript", "zenity", "kdialog"):
            with self.assertRaisesRegex(AssertionError, "native.cpp.*" + name):
                enforce("native.cpp", native_sites(f'run("/usr/bin/{name}");'))
        with self.assertRaisesRegex(AssertionError, "mac.mm.*Ctrl-only"):
            enforce("mac.mm", native_sites('shortcut("Ctrl+K");'))
        path = "src/native_shell.cpp"
        with self.assertRaisesRegex(AssertionError, "native_shell.cpp.*Ctrl-only"):
            enforce(path, native_sites(read(path).replace("Ctrl+Cmd+S", "Ctrl+S"), path))
        for path, needle in (
            ("src/gui_ai_quiet_canvas.cpp", 'chord == "Cmd+K" || '),
            ("src/gui_local_ai_panel.cpp", 'ImGui::GetIO().ConfigMacOSXBehaviors ? "Cmd+K" : '),
            ("src/keymap_presets.cpp", 'if (command_primary_ && key.starts_with("Ctrl+")) key.replace(0, 4, "Cmd");'),
        ):
            with self.assertRaisesRegex(AssertionError, re.escape(path) + ".*Ctrl-only"):
                enforce(path, native_sites(read(path).replace(needle, ""), path))
        with self.assertRaisesRegex(AssertionError, "gui_dialogs.cpp.*osascript"):
            path = "src/gui_dialogs.cpp"
            enforce(path, native_sites(read(path) + "\n" + LEGACY_PICKER[0]), LEGACY_UI[path])
        css = "".join("@media (" + q + "){body{transition:none}}" for q in MEDIA)
        css += ":focus-visible{outline:2px solid black}button{font-size:12px}"
        html = ('<style>' + css + '</style><output id="status" aria-live="polite"></output>'
                '<canvas id="board" tabindex="0" aria-label="Plot"></canvas>')
        def check(text):
            enforce("plot.html", html_rules(Markup(text), *PAGES[GERBER]))
        check(html)
        with self.assertRaisesRegex(AssertionError, "plot.html.*keyboard focus"):
            check(html + '<div onclick="toggle()">Toggle</div>')
        for old, new, rule in (("prefers-reduced-motion", "unused", "prefers-reduced-motion"),
                               ("12px", "10.5px", "font 10.5px"), ("outline:2px", "outline:none", "focus-visible"),
                               ("polite", "off", "aria-live"), ('tabindex="0"', "", "tabindex=0"),
                               ("<canvas", "<div", "missing canvas")):
            with self.assertRaisesRegex(AssertionError, "plot.html.*" + rule):
                check(html.replace(old, new))


if __name__ == "__main__":
    unittest.main()
