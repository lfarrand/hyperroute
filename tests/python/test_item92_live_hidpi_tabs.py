# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Exercise the real wx settings dialog and pcbnew IPC on disposable coldfire copies."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
DEMO = "kit-dev-coldfire-xilinx_5213"
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "kicad_plugin/hyperroute_ipc")]


def connect(folder):
    import kipy
    import ipc_headless_check as ipc
    source = Path(shutil.which("kicad-cli")).resolve().parents[1] / "share/kicad/demos" / DEMO
    for suffix in (".kicad_pcb", ".kicad_pro", ".kicad_dru"):
        path = source / (DEMO + suffix)
        if path.exists():
            shutil.copyfile(path, folder / path.name)
    pcb = folder / (DEMO + ".kicad_pcb")
    editor = ipc.Editor(str(pcb), str(folder))
    home = str(folder / "config")
    ipc.write_config(home, "10.0")
    proc = subprocess.Popen(["pcbnew", pcb], env=dict(os.environ, KICAD_CONFIG_HOME=home))
    editor.procs.append(proc)
    try:
        deadline = time.monotonic() + 90
        last = "no socket"
        while proc.poll() is None and time.monotonic() < deadline:
            for url in ipc.socket_candidates(proc.pid):
                if not Path(url.removeprefix("ipc://")).is_socket():
                    continue
                try:
                    client = kipy.KiCad(socket_path=url, timeout_ms=30000)
                    board = client.get_board()
                    if (Path(board.get_project().path) / board.name).resolve() == pcb.resolve():
                        editor.kicad, editor.board = client, board
                        return editor
                except Exception as exc:
                    last = str(exc)
            time.sleep(0.25)
        raise RuntimeError(last)
    except BaseException:
        editor.stop()
        raise


def geometry(wx, parent, widgets, issues):
    """Record parent-relative pixels. Scrollable overflow is distinct from clipping."""
    records = []
    client = parent.GetClientSize()
    virtual = parent.GetVirtualSize()
    for w in widgets:
        rect = w.GetRect()
        best = w.GetBestSize()
        label = w.GetLabel() if not isinstance(w, wx.TextCtrl) else ""
        record = dict(kind=type(w).__name__, label=label, rect=list(rect), best=list(best),
                      client=list(w.GetClientSize()))
        flags = []
        if not w.IsShownOnScreen() or min(rect.width, rect.height) <= 0:
            flags.append("hidden")
        if rect.x < 0 or rect.y < 0 or rect.right >= virtual.width or rect.bottom >= virtual.height:
            flags.append("outside virtual area")
        if rect.width < best.width or rect.height < best.height:
            flags.append("below best size")
        if label:
            # GTK strips mnemonic markers such as the & in the audit caption.
            extent = w.GetTextExtent(w.GetLabelText())
            record["text"] = list(extent)
            if extent.width > rect.width or extent.height > rect.height:
                flags.append("label clipped")
        if isinstance(w, wx.Button) and not wx.GetClientDisplayRect().Contains(w.GetScreenRect()):
            flags.append("off screen")
        for previous in records:
            if rect.Intersects(wx.Rect(*previous["rect"])):
                flags.append("overlaps " + str(previous["rect"]))
        if flags:
            issues.append(dict(widget=record, flags=flags))
        records.append(record)
    return dict(client=list(client), virtual=list(virtual), controls=records)


def drive(wx, action, result, errors):
    import plugin_tabs as tabs
    dialog = next(w for w in wx.GetTopLevelWindows() if isinstance(w, wx.Dialog) and w.IsModal())
    try:
        book = next(w for w in dialog.Children if isinstance(w, wx.Notebook))
        buttons = [w for w in dialog.Children if isinstance(w, wx.Button)]
        assert book.GetPageCount() == len(tabs.TAB_SPECIFICATIONS) == 8
        assert len(buttons) == 7
        issues = result.setdefault("issues", {})
        result.update(dialog=list(dialog.GetScreenRect()), notebook=list(book.GetRect()),
                      scale=wx.Display(0).GetScaleFactor(), font=list(dialog.GetTextExtent("Measure")))
        result["actions"] = geometry(wx, dialog, buttons, issues.setdefault("actions", []))
        assert wx.GetClientDisplayRect().Contains(dialog.GetScreenRect())
        for i, spec in enumerate(tabs.TAB_SPECIFICATIONS):
            book.SetSelection(i)
            page = book.GetPage(i)
            wx.Yield()
            assert book.GetSelection() == i and book.GetPageText(i) == spec.title and page.IsShownOnScreen()
            children = list(page.Children)
            editors = [w for w in children if isinstance(w, (wx.CheckBox, wx.TextCtrl, wx.Choice))]
            assert len(editors) == len(spec.fields)
            assert all(w.IsEnabled() and (not isinstance(w, wx.TextCtrl) or w.IsEditable()) for w in editors)
            # GTK can focus a field at the right edge and scroll labels out
            # of sight on entry. Preserve the original coordinates separately.
            initial = [list(w.GetRect()) for w in children]
            page.Scroll(0, 0)
            wx.Yield()
            measurements = geometry(wx, page, children, issues.setdefault(spec.title, []))
            measurements["initial"] = initial
            measurements["editors"] = len(editors)
            width = page.GetClientSize().width
            measurements["initial_horizontal_overflow"] = [
                n for n, (x, _, w, _) in enumerate(initial) if x < 0 or x + w > width
            ]
            if page.GetVirtualSize().width > page.GetClientSize().width:
                page.Scroll(10000, 0)
                wx.Yield()
                right = max(w.GetRect().right for w in children)
                measurements["right_after_scroll"] = right
                if right >= page.GetClientSize().width:
                    issues[spec.title].append(dict(right_unreachable=right))
            result.setdefault("pages", {})[spec.title] = measurements
            for field, control in zip(spec.fields, editors):
                if field.name == "threads":
                    control.SetValue("2")
            # Verify the last row is reachable, even on tall pages.
            page.Scroll(0, 10000)
            wx.Yield()
            last = children[-1].GetRect()
            if last.bottom >= page.GetClientSize().height or last.y < 0:
                issues[spec.title].append(dict(last_row_after_scroll=list(last)))
            page.Scroll(0, 0)
        button = next(b for b in buttons if "--" + action in b.GetLabel())
        event = wx.CommandEvent(wx.EVT_BUTTON.typeId, button.Id)
        event.SetEventObject(button)
        button.GetEventHandler().ProcessEvent(event)
    except BaseException as exc:
        errors.append(exc)
        dialog.EndModal(wx.ID_CANCEL)


class CommandReady(Exception):
    """Stop at the process boundary, after real settings, copy and export."""


def exercise(wx, ui, live, folder, action):
    import hr_core
    data, errors, beats = {}, [], []
    raw = hr_core.export_dsn_async

    def export(*args, **kwargs):
        timer = wx.Timer()
        timer.Bind(wx.EVT_TIMER, lambda event: beats.append(time.monotonic()))
        start = time.monotonic()
        timer.Start(15)
        try:
            value = raw(*args, **kwargs)
        finally:
            timer.Stop()
        end = time.monotonic()
        stamps = [start, *beats, end]
        data.update(export_ms=round(1000 * (end - start)), timer_events=len(beats),
                    max_gap_ms=round(1000 * max(b - a for a, b in zip(stamps, stamps[1:]))),
                    dsn_bytes=Path(args[1]).stat().st_size)
        assert beats and data["dsn_bytes"] > 100000 and data["max_gap_ms"] < 1000
        return value

    def capture(cmd, *args):
        assert "--" + action in cmd and "--plan-report" in cmd
        if action == "plan":
            plan = json.loads(Path(cmd[cmd.index("--plan") + 1]).read_bytes())
            assert any(stage.get("options", {}).get("threads") == 2 for stage in plan["stages"])
        else:
            assert cmd[cmd.index("--threads") + 1] == "2"
        data["argv"] = [Path(arg).name if os.path.isabs(arg) else arg for arg in cmd]
        raise CommandReady

    folder.mkdir()
    wx.CallLater(200, drive, wx, action, data, errors)
    with patch.object(hr_core, "export_dsn_async", export), patch.object(hr_core, "_run_with_cancel", capture):
        try:
            hr_core.run_with_settings_tabs(live, ui, dict(os.environ, HYPERROUTE=os.environ["KR_ROUTER"]),
                                           str(folder), poll_s=0.025)
        except CommandReady:
            return data
        if errors:
            raise errors[0]
        raise AssertionError("No command")


def zone_check(editor, live):
    import hr_kicad
    import kicad_roundtrip as rt

    def inspect(name):
        path = editor.save_copy(name + ".kicad_pcb")
        report = path + ".json"
        subprocess.run(["kicad-cli", "pcb", "drc", "--refill-zones", "--severity-all",
                        "--format", "json", "--output", report, path], check=True, capture_output=True)
        data = json.loads(Path(report).read_bytes())
        return dict(signatures=[rt.violation_signature(v) for v in data["violations"]],
                    opens=len(data["unconnected_items"]))

    assert live.supports_native_zone_commit()
    before = inspect("before")
    ids = {z.id.value for z in editor.board.get_zones()}
    zones = hr_kicad.extract_native_zones(Path(editor.out, "before.kicad_pcb").read_text())
    zone = next(z for z in zones if z["layers"] == ["In1.Cu"] and "protected" not in z)
    create, remove, notes = live.plan(dict(add=[dict(zone, name="Item92")], remove=[zone]))
    counts = live.apply(create, remove, "Item 92 zone replacement")
    assert not notes and counts == (1, 1)
    changed = list(editor.board.get_zones())
    assert len(changed) == len(ids) and any(z.name == "Item92" for z in changed)
    assert len(ids - {z.id.value for z in changed}) == 1
    after = inspect("applied")
    editor.undo()
    assert {z.id.value for z in editor.board.get_zones()} == ids
    undone = inspect("undone")
    delta = rt.new_violations(after, before)
    assert not delta and not rt.new_violations(undone, before), (delta, before, after, undone)
    assert before["opens"] == after["opens"] == undone["opens"]
    return dict(zones=len(ids), new=delta, restored_ids=True,
                violations=[len(x["signatures"]) for x in (before, after, undone)], opens=before["opens"])


def probe(dpi, output):
    subprocess.run(["xrdb", "-merge"], input=f"Xft.dpi: {dpi}\n", text=True, check=True)
    import wx
    import hr_ui
    import hr_kicad
    with tempfile.TemporaryDirectory() as tmp:
        folder = Path(tmp)
        editor = connect(folder)
        try:
            version = str(editor.kicad.get_version())
            assert "10.0.9" in version, version
            ui = hr_ui.WxUi(wx)
            live = hr_kicad.LiveBoard(editor.kicad)
            data = dict(dpi=dpi, kicad=version, wx=wx.version(), display=list(wx.GetDisplaySize()),
                        tracks=len(editor.board.get_tracks()), vias=len(editor.board.get_vias()))
            for action in ("autoroute", "plan"):
                data[action] = exercise(wx, ui, live, folder / action, action)
            data["zone"] = zone_check(editor, live)
            assert data["tracks"] > 2000 and data["vias"] > 200
            output.write_text(json.dumps(data, indent=2) + "\n")
        finally:
            editor.stop()


@unittest.skipUnless(os.getenv("KR_RELEASE_UX") == "1", "opt in to the live Linux editor")
class LiveTabs(unittest.TestCase):
    def test_displays(self):
        with tempfile.TemporaryDirectory() as tmp:
            widths = []
            for dpi in (96, 144, 192):
                with self.subTest(dpi=dpi):
                    output = Path(os.getenv("KR_UX_RECORD", tmp)) / f"wx-{dpi}.json"
                    cmd = ["xvfb-run", "-a", "-s", f"-screen 0 1920x1080x24 -noreset -dpi {dpi}",
                           sys.executable, __file__, "--probe", str(dpi), output]
                    env = dict(os.environ, NO_AT_BRIDGE="1", DBUS_SESSION_BUS_ADDRESS="disabled:",
                               GDK_SCALE="1", GDK_DPI_SCALE="1")
                    subprocess.run(cmd, env=env, timeout=240, check=True)
                    data = json.loads(output.read_bytes())
                    widths.append(data["plan"]["font"][0])
                    for action in ("plan", "autoroute"):
                        defects = {k: v for k, v in data[action]["issues"].items() if v}
                        self.assertFalse(defects, defects)
                        overflow = [k for k, v in data[action]["pages"].items()
                                    if v["initial_horizontal_overflow"]]
                        if overflow:
                            print(f"{dpi} DPI {action} needs horizontal scrolling on {overflow}")
            self.assertEqual(len(widths), 3)
            for value, factor in zip(widths, (1, 1.5, 2)):
                self.assertAlmostEqual(value / widths[0], factor, delta=0.08)


if __name__ == "__main__":
    if sys.argv[1:2] == ["--probe"]:
        probe(int(sys.argv[2]), Path(sys.argv[3]))
    else:
        unittest.main()
