# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""The IPC plugin's windows. An IPC plugin is its own process, so it brings its own toolkit:
wxPython when it can be imported, and otherwise no window at all (LogUi), with everything
written to a log file instead.

Both classes offer: info(text), error(text), progress(title) giving an object with
update(text) -> keep going?, pump() -> keep going? and close(); and table(title, columns,
rows, on_select), which returns when the user closes it.
"""
import math
import os
import re
import sys
import tempfile

TITLE = "HyperRoute"
LOG_NAME = "hyperroute-ipc.log"


def log_path():
    return os.path.join(tempfile.gettempdir(), LOG_NAME)


class LogProgress:
    def __init__(self, ui):
        self.ui = ui

    def update(self, text):
        self.ui.write("progress: " + text)
        return True

    def pump(self):
        return True

    def close(self):
        pass


class LogUi:
    """No window: every message goes to the log file and to stdout. Cancel is not possible."""
    supports_preview = False

    def __init__(self, path=None, out=None):
        self.path = log_path() if path is None else path
        self.out = sys.stdout if out is None else out

    def write(self, text):
        print(text, file=self.out)
        try:
            with open(self.path, "a", encoding="utf-8") as f:
                f.write(text + "\n")
        except OSError:
            pass  # a log that cannot be written must not stop the route

    def info(self, text):
        self.write(text)

    def error(self, text):
        self.write("error: " + text)

    def progress(self, title):
        return LogProgress(self)

    def table(self, title, columns, rows, on_select):
        self.write(title)
        self.write(" | ".join(columns))
        for row in rows:
            self.write(" | ".join(row))

    def conflict_preview(self, scene):
        self.table(scene["title"], scene["columns"], scene["rows"], None)

    def preview(self, controller):
        """Log the full preview summary and discard safely (no interactive Apply without a window)."""
        self.write(controller.format_summary(recheck_live=True))
        controller.discard()
        return controller.status

    def corridor_preview(self, controller):
        """Log the pre-route guide corridor summary and start routing headlessly."""
        self.write(controller.format_summary())
        return controller.start()

    def pad_finding(self, finding, on_save=None):
        """Log a structured 'Why is this open?' pad explanation."""
        import pad_explain as pe
        self.write(pe.format_finding_text(finding))
        return finding.get("status")

    def settings_tabs(self, controller):
        """Log the active 8-tab settings summary (headless, no GUI)."""
        self.write(controller.format_summary())
        return "cancelled"

    def pair_tuner_preview(self, controller):
        """Log the Item 58/60 pair inspector and skew tuner summary and discard safely."""
        self.write(controller.format_summary())
        controller.discard()
        return controller.status


class WxProgress:
    def __init__(self, wx, title):
        self.wx = wx
        self.keep = True
        self.dialog = wx.ProgressDialog(title, "Starting...", maximum=100,
                                        style=wx.PD_APP_MODAL | wx.PD_CAN_ABORT | wx.PD_ELAPSED_TIME)

    def update(self, text):
        keep, _ = self.dialog.Pulse(text)
        self.keep = self.keep and bool(keep)
        return self.keep

    def pump(self):
        """Let the window handle its events (a click on Cancel); False once cancelled."""
        self.wx.YieldIfNeeded()
        self.keep = self.keep and not self.dialog.WasCancelled()
        return self.keep

    def close(self):
        self.dialog.Destroy()


def _fill_list(wx, listing, columns, rows):
    for i, name in enumerate(columns):
        listing.InsertColumn(i, name)
    for r, row in enumerate(rows):
        listing.InsertItem(r, row[0])
        for c, cell in enumerate(row[1:], 1):
            listing.SetItem(r, c, cell)
    for i in range(len(columns)):
        listing.SetColumnWidth(i, wx.LIST_AUTOSIZE_USEHEADER)


def compute_dialog_layout(display_size=(1920, 1080), dpi_scale=1.0, *, dense_board=False, kind="preview"):
    """Compute DPI-aware dialog and pane sizes that keep canvas and tables legible on dense
    boards and 100%-250% high-DPI displays without overflowing the screen."""
    disp_w = max(320, int(display_size[0]))
    disp_h = max(240, int(display_size[1]))
    scale = max(1.0, float(dpi_scale or 1.0))

    if kind == "conflict":
        base_w, base_h = (900, 560)
        min_w, min_h = (640, 450)
        canvas_ratio = 0.4
    elif kind == "settings":
        base_w, base_h = (980, 680)
        min_w, min_h = (720, 500)
        canvas_ratio = 0.0
    elif kind == "pair_tuner":
        base_w, base_h = (920, 620)
        min_w, min_h = (680, 460)
        canvas_ratio = 0.0
    else:
        base_w, base_h = (1200, 840) if dense_board else (1060, 740)
        min_w, min_h = (820, 580) if dense_board else (740, 520)
        canvas_ratio = 0.40 if dense_board else 0.36

    # Logical DIP targets stay legible under high DPI while clamping to 92% of physical display.
    max_w = int(round(disp_w * 0.92))
    max_h = int(round(disp_h * 0.92))
    factor = scale if kind in ("settings", "conflict") else min(scale, 1.35)
    target_w = round(base_w * factor)
    target_h = round(base_h * factor)
    if kind in ("settings", "conflict"):
        min_w, min_h = round(min_w * factor), round(min_h * factor)
    dlg_w = max(min(min_w, max_w), min(target_w, max_w))
    dlg_h = max(min(min_h, max_h), min(target_h, max_h))

    warnings = []
    if dlg_w < min_w or dlg_h < min_h:
        warnings.append(
            "display %dx%d at %.0f%% DPI is smaller than recommended minimum %dx%d"
            % (disp_w, disp_h, scale * 100.0, min_w, min_h)
        )

    if canvas_ratio > 0.0:
        if not dense_board and dlg_w == 1060 and dlg_h == 740:
            canvas_w, canvas_h = 980, 260
        else:
            canvas_w = max(320, dlg_w - 80)
            canvas_h = max(min(220, int(dlg_h * 0.45)), int(round(dlg_h * canvas_ratio)))
    else:
        canvas_w, canvas_h = max(320, dlg_w - 80), 0
    notebook_h = max(180, dlg_h - canvas_h - 150)

    return {
        "kind": kind,
        "dpi_scale": scale,
        "dense_board": bool(dense_board),
        "display_size": (disp_w, disp_h),
        "dialog_size": (dlg_w, dlg_h),
        "min_dialog_size": (min(min_w, max_w), min(min_h, max_h)),
        "canvas_min_size": (canvas_w, canvas_h),
        "notebook_min_size": (max(320, dlg_w - 48), notebook_h),
        "layout_ok": len(warnings) == 0,
        "warnings": warnings,
    }


def _display_size(wx):
    fn = getattr(wx, "GetDisplaySize", None)
    if callable(fn):
        sz = fn()
        if len(sz) >= 2 and sz[0] > 0 and sz[1] > 0:
            return int(sz[0]), int(sz[1])
    return (1920, 1080)


def _dpi_scale(wx):
    display = getattr(wx, "Display", None)
    if callable(display):
        return float(display(0).GetScaleFactor())
    return 1.0


def _preview_scale(bounds, width, height, zoom):
    """Use the same scale for drawing and dragging, including small boards."""
    span_x = max(bounds["x_max_mm"] - bounds["x_min_mm"], 2.0)
    span_y = max(bounds["y_max_mm"] - bounds["y_min_mm"], 2.0)
    return zoom * min(max(width - 36, 10) / span_x, max(height - 36, 10) / span_y)


def _draw_preview_scene(wx, dc, scene, width, height):
    """Draw a route preview scene (original/proposed copper, highlighted pads, DRC) onto a wx.DC."""
    b = scene["bounds_mm"]
    vp = scene.get("viewport") or {}
    zoom = max(0.25, min(16.0, float(vp.get("zoom", 1.0))))
    pan = vp.get("pan_mm") or (0.0, 0.0)
    pan_x, pan_y = float(pan[0]), float(pan[1])
    scale = _preview_scale(b, width, height, zoom)
    cx_mm = 0.5 * (b["x_min_mm"] + b["x_max_mm"]) + pan_x
    cy_mm = 0.5 * (b["y_min_mm"] + b["y_max_mm"]) + pan_y
    ox = 0.5 * float(width) - cx_mm * scale
    oy = 0.5 * float(height) - cy_mm * scale

    def pt(x_mm, y_mm):
        return int(round(ox + x_mm * scale)), int(round(oy + y_mm * scale))

    solid = getattr(wx, "PENSTYLE_SOLID", 100)
    dashed = getattr(wx, "PENSTYLE_SHORT_DASH", 103)
    dc.SetBackground(wx.Brush(wx.Colour(22, 24, 29)))
    dc.Clear()

    if "conflict_path" in scene:
        path = scene["conflict_path"]
        dc.SetPen(wx.Pen(wx.Colour(34, 211, 238), 3, dashed))
        dc.SetBrush(wx.TRANSPARENT_BRUSH)
        for a, b in zip(path, path[1:]):
            start = pt(a["x_mm"], a["y_mm"])
            if a["layer"] == b["layer"]:
                dc.DrawLine(*start, *pt(b["x_mm"], b["y_mm"]))
            else:
                dc.DrawCircle(*start, 5)
        dc.SetPen(wx.Pen(wx.Colour(255, 45, 85), 2, solid))
        dc.SetTextForeground(wx.Colour(255, 255, 255))
        labels = {}
        for i, marker in enumerate(scene["markers"], 1):
            pixel = pt(marker["x_mm"], marker["y_mm"])
            labels.setdefault(pixel, []).append(str(i))
        for (x, y), numbers in labels.items():
            dc.DrawCircle(x, y, 7)
            label = ", ".join(numbers)
            dx = 5 if x < width / 2 else -dc.GetTextExtent(label)[0] - 5
            dc.DrawText(label, x + dx, y - 17)
        return

    def draw_tracks(items, rgb, width_px=2, style=solid):
        if not items:
            return
        dc.SetPen(wx.Pen(wx.Colour(*rgb), width_px, style))
        for it in items:
            x0, y0 = pt(it["start_mm"][0], it["start_mm"][1])
            x1, y1 = pt(it["end_mm"][0], it["end_mm"][1])
            dc.DrawLine(x0, y0, x1, y1)

    def draw_vias(items, rgb, style=solid):
        if not items:
            return
        dc.SetPen(wx.Pen(wx.Colour(*rgb), 2, style))
        dc.SetBrush(wx.TRANSPARENT_BRUSH)
        for it in items:
            x, y = pt(it["pos_mm"][0], it["pos_mm"][1])
            r = max(3, int(round(((it.get("diameter_mm") or 0.6) * 0.5) * scale)))
            dc.DrawCircle(x, y, r)

    draw_tracks(scene["context_tracks"], (59, 66, 82), 1, solid)
    draw_vias(scene["context_vias"], (59, 66, 82), solid)
    draw_tracks(scene["unchanged_tracks"], (124, 140, 163), 2, solid)
    draw_vias(scene["unchanged_vias"], (124, 140, 163), solid)
    draw_tracks(scene["removed_tracks"], (239, 68, 68), 2, dashed)
    draw_vias(scene["removed_vias"], (239, 68, 68), dashed)
    draw_tracks(scene["moved_before_tracks"], (245, 158, 11), 2, dashed)
    draw_vias(scene["moved_before_vias"], (245, 158, 11), dashed)
    draw_tracks(scene["moved_after_tracks"], (251, 146, 60), 3, solid)
    draw_vias(scene["moved_after_vias"], (251, 146, 60), solid)
    draw_tracks(scene["added_tracks"], (34, 197, 94), 3, solid)
    draw_vias(scene["added_vias"], (34, 197, 94), solid)

    hi_ids = set(scene["highlighted_pad_ids"])
    for p in scene["pads"]:
        if p.get("x_mm") is None or p.get("y_mm") is None:
            continue
        x, y = pt(p["x_mm"], p["y_mm"])
        if p["pad_id"] in hi_ids:
            dc.SetPen(wx.Pen(wx.Colour(255, 255, 255), 2, solid))
            dc.SetBrush(wx.Brush(wx.Colour(56, 189, 248)))
            dc.DrawCircle(x, y, 7)
        else:
            dc.SetPen(wx.Pen(wx.Colour(148, 163, 184), 1, solid))
            dc.SetBrush(wx.Brush(wx.Colour(203, 213, 225)))
            dc.DrawCircle(x, y, 3)

    for m in scene["drc_markers"]:
        loc = m["location_mm"]
        x, y = pt(loc["x_mm"], loc["y_mm"])
        is_new = m["status"] == "new"
        rgb = (255, 45, 85) if is_new else (234, 179, 8)
        r = 10 if m["focused"] else (7 if is_new else 5)
        dc.SetPen(wx.Pen(wx.Colour(*rgb), 3 if m["focused"] else 2, solid))
        dc.SetBrush(wx.TRANSPARENT_BRUSH)
        dc.DrawCircle(x, y, r)
        if is_new:
            dc.DrawLine(x - r, y, x + r, y)
            dc.DrawLine(x, y - r, x, y + r)


def _draw_corridor_scene(wx, dc, preview, width, height):
    """Draw a pre-route guide corridor preview (centerline, half-width band, and pads) on a wx.DC."""
    b = preview["bounds_mm"]
    span_x = max(b["x_max_mm"] - b["x_min_mm"], 2.0)
    span_y = max(b["y_max_mm"] - b["y_min_mm"], 2.0)
    pad = 18.0
    draw_w = max(float(width) - 2.0 * pad, 10.0)
    draw_h = max(float(height) - 2.0 * pad, 10.0)
    scale = min(draw_w / span_x, draw_h / span_y)
    ox = pad + 0.5 * (draw_w - span_x * scale) - b["x_min_mm"] * scale
    oy = pad + 0.5 * (draw_h - span_y * scale) - b["y_min_mm"] * scale

    def pt(x_mm, y_mm):
        return int(round(ox + x_mm * scale)), int(round(oy + y_mm * scale))

    solid = getattr(wx, "PENSTYLE_SOLID", 100)
    dashed = getattr(wx, "PENSTYLE_SHORT_DASH", 103)
    dc.SetBackground(wx.Brush(wx.Colour(22, 24, 29)))
    dc.Clear()

    if preview.get("existing_tracks"):
        dc.SetPen(wx.Pen(wx.Colour(71, 85, 105), 1, solid))
        for t in preview["existing_tracks"]:
            x0, y0 = pt(t["start_mm"][0], t["start_mm"][1])
            x1, y1 = pt(t["end_mm"][0], t["end_mm"][1])
            dc.DrawLine(x0, y0, x1, y1)

    def draw_poly_outline(poly, rgb, width_px, style):
        if len(poly) < 2:
            return
        dc.SetPen(wx.Pen(wx.Colour(*rgb), width_px, style))
        for idx in range(len(poly)):
            x0, y0 = pt(poly[idx][0], poly[idx][1])
            x1, y1 = pt(poly[(idx + 1) % len(poly)][0], poly[(idx + 1) % len(poly)][1])
            dc.DrawLine(x0, y0, x1, y1)

    draw_poly_outline(preview.get("hard_polygon_mm") or (), (245, 158, 11), 2, dashed)
    draw_poly_outline(preview.get("corridor_polygon_mm") or (), (34, 211, 238), 2, solid)

    center = preview.get("centerline_mm") or ()
    if len(center) >= 2:
        dc.SetPen(wx.Pen(wx.Colour(56, 189, 248), 3, dashed))
        seg_count = len(center) if preview.get("closed") else (len(center) - 1)
        for idx in range(seg_count):
            x0, y0 = pt(center[idx][0], center[idx][1])
            x1, y1 = pt(center[(idx + 1) % len(center)][0], center[(idx + 1) % len(center)][1])
            dc.DrawLine(x0, y0, x1, y1)

    for p in preview.get("pads") or ():
        x, y = pt(p["x_mm"], p["y_mm"])
        is_target = p.get("net") == preview.get("net")
        if is_target:
            dc.SetPen(wx.Pen(wx.Colour(255, 255, 255), 2, solid))
            dc.SetBrush(wx.Brush(wx.Colour(34, 197, 94)))
            dc.DrawCircle(x, y, 6)
        else:
            dc.SetPen(wx.Pen(wx.Colour(148, 163, 184), 1, solid))
            dc.SetBrush(wx.Brush(wx.Colour(203, 213, 225)))
            dc.DrawCircle(x, y, 3)


def _draw_connection(wx, canvas, selection):
    """Candidate tracks and grid cells may have no corresponding KiCad item."""
    dc = wx.PaintDC(canvas)
    dc.SetBackground(wx.Brush(wx.Colour(22, 24, 29)))
    dc.Clear()
    dc.SetTextForeground(wx.Colour(235, 238, 243))
    if not selection or not selection.viewport:
        dc.DrawText("Select an open connection." if not selection else "No location reported.", 8, 6)
        return
    dc.DrawText("Pads in blue, blockers in red, diagnostic point in amber", 8, 6)
    width, height = canvas.GetClientSize()
    x0, y0, x1, y1 = selection.viewport
    scale = min(max(1, width - 40) / max(1, x1 - x0), max(1, height - 72) / max(1, y1 - y0))

    def pixel(point):
        x, y = point
        return (round(width / 2 + (x - (x0 + x1) / 2) * scale),
                round(height / 2 + 16 + (y - (y0 + y1) / 2) * scale))

    dc.SetBrush(wx.TRANSPARENT_BRUSH)
    for mark in selection.marks:
        colour = {"pad": (56, 189, 248), "diagnostic": (255, 185, 42)}.get(mark.kind, (255, 80, 85))
        dc.SetPen(wx.Pen(wx.Colour(*colour), 3))
        start = pixel(mark.points[0])
        if len(mark.points) == 2:
            dc.DrawLine(*start, *pixel(mark.points[1]))
        else:
            dc.DrawCircle(*start, 9 if mark.kind == "pad" else 5)


class WxUi:
    supports_preview = True

    def __init__(self, wx):
        self.wx = wx
        self.app = wx.App()

    def info(self, text):
        self.wx.MessageBox(text, TITLE, self.wx.OK | self.wx.ICON_INFORMATION)

    def error(self, text):
        self.wx.MessageBox(text, TITLE, self.wx.OK | self.wx.ICON_ERROR)

    def progress(self, title):
        return WxProgress(self.wx, title)

    def table(self, title, columns, rows, on_select):
        """A list of rows; selecting one calls on_select(row index). Returns when closed."""
        wx = self.wx
        dialog = wx.Dialog(None, title=title, size=(980, 540),
                           style=wx.DEFAULT_DIALOG_STYLE | wx.RESIZE_BORDER | wx.STAY_ON_TOP)
        listing = wx.ListCtrl(dialog, style=wx.LC_REPORT | wx.LC_SINGLE_SEL)
        _fill_list(wx, listing, columns, rows)
        canvas = wx.Panel(dialog)
        details = wx.TextCtrl(dialog, style=wx.TE_MULTILINE | wx.TE_READONLY)
        selection = None

        def select(event):
            nonlocal selection
            index = event.GetIndex()
            selection = on_select(index)
            details.SetValue(" | ".join(rows[index]))
            canvas.Refresh()

        listing.Bind(wx.EVT_LIST_ITEM_SELECTED, select)
        canvas.Bind(wx.EVT_PAINT, lambda event: _draw_connection(wx, canvas, selection))
        sizer = wx.BoxSizer(wx.VERTICAL)
        sizer.Add(listing, 1, wx.EXPAND | wx.ALL, 8)
        sizer.Add(details, 0, wx.EXPAND | wx.ALL, 8)
        sizer.Add(canvas, 1, wx.EXPAND | wx.ALL, 8)
        sizer.Add(dialog.CreateButtonSizer(wx.CLOSE), 0, wx.EXPAND | wx.ALL, 8)
        dialog.SetSizer(sizer)
        dialog.Bind(wx.EVT_BUTTON, lambda event: dialog.EndModal(wx.ID_CLOSE), id=wx.ID_CLOSE)
        dialog.ShowModal()
        dialog.Destroy()

    def conflict_preview(self, scene):
        """Display only. This dialog never receives a board or a commit controller."""
        wx = self.wx
        layout = compute_dialog_layout(_display_size(wx), _dpi_scale(wx), kind="conflict")
        dialog = wx.Dialog(None, title=scene["title"], size=layout["dialog_size"],
                           style=wx.DEFAULT_DIALOG_STYLE | wx.RESIZE_BORDER)
        root = wx.BoxSizer(wx.VERTICAL)
        if hasattr(dialog, "SetMinSize"):
            dialog.SetMinSize(layout["min_dialog_size"])
        canvas = wx.Panel(dialog, size=(320, 140))
        canvas.Bind(wx.EVT_PAINT, lambda event: _draw_preview_scene(
            wx, wx.PaintDC(canvas), scene, *canvas.GetClientSize()))
        root.Add(canvas, 2, wx.EXPAND | wx.ALL, 8)
        listing = wx.ListCtrl(dialog, style=wx.LC_REPORT)
        _fill_list(wx, listing, scene["columns"], scene["rows"])
        if hasattr(listing, "SetMinSize"):
            listing.SetMinSize((-1, 5 * listing.GetCharHeight() + 32))
        root.Add(listing, 1, wx.EXPAND | wx.ALL, 8)
        root.Add(wx.Button(dialog, wx.ID_CANCEL, "Close"), 0, wx.ALL, 8)
        dialog.SetSizer(root)
        dialog.ShowModal()
        dialog.Destroy()

    def preview(self, controller):
        """Interactive route preview dialog: copper diff overlay, joined/split pad groups,
        existing vs new DRC findings, optional multi-candidate comparison, pan/zoom controls,
        high-DPI dense-board sizing, and Apply / Discard actions."""
        import route_preview as rp
        wx = self.wx
        prev = controller.preview
        cu_tot = (prev.get("copper") or {}).get("totals") or {}
        dense_board = (
            len(prev.get("all_nets") or ()) >= 50
            or int(cu_tot.get("after_tracks", 0)) + int(cu_tot.get("after_vias", 0)) >= 500
        )
        layout = compute_dialog_layout(
            _display_size(wx),
            _dpi_scale(wx),
            dense_board=dense_board,
            kind="preview",
        )
        dialog = wx.Dialog(
            None,
            title="HyperRoute: Route Preview — %s" % controller.action_label,
            size=layout["dialog_size"],
            style=wx.DEFAULT_DIALOG_STYLE | wx.RESIZE_BORDER | wx.STAY_ON_TOP,
        )
        if callable(getattr(dialog, "SetMinSize", None)):
            dialog.SetMinSize(layout["min_dialog_size"])
        root = wx.BoxSizer(wx.VERTICAL)

        summary_label = wx.StaticText(dialog, label=controller.format_summary(recheck_live=False))
        root.Add(summary_label, 0, wx.EXPAND | wx.ALL, 8)

        # Net filter + optional multi-candidate selector + pan/zoom bar
        bar = wx.BoxSizer(wx.HORIZONTAL)
        candidate_labels = list(getattr(controller, "candidate_labels", ()))
        cand_choice = None
        if len(candidate_labels) > 1:
            bar.Add(wx.StaticText(dialog, label="Candidate:"), 0, wx.ALL, 4)
            cand_choice = wx.Choice(dialog, choices=candidate_labels)
            cand_choice.SetSelection(getattr(controller, "active_index", 0))
            bar.Add(cand_choice, 0, wx.ALL, 4)

        bar.Add(wx.StaticText(dialog, label="Overlay net:"), 0, wx.ALL, 4)
        net_choices = ["All changed nets"] + list(prev["all_nets"])
        net_choice = wx.Choice(dialog, choices=net_choices)
        net_choice.SetSelection(0)
        bar.Add(net_choice, 0, wx.ALL, 4)

        any_id = getattr(wx, "ID_ANY", -1)
        zoom_in_btn = wx.Button(dialog, any_id, "Zoom +")
        zoom_out_btn = wx.Button(dialog, any_id, "Zoom -")
        reset_view_btn = wx.Button(dialog, any_id, "Reset View")
        focus_btn = wx.Button(dialog, any_id, "Focus in KiCad")
        bar.Add(zoom_in_btn, 0, wx.ALL, 2)
        bar.Add(zoom_out_btn, 0, wx.ALL, 2)
        bar.Add(reset_view_btn, 0, wx.ALL, 2)
        bar.Add(focus_btn, 0, wx.ALL, 2)

        detail_label = wx.StaticText(dialog, label="Green=Added  Orange=Moved  Red=Removed  Cyan=Selected pads  Red X=New DRC")
        bar.Add(detail_label, 1, wx.EXPAND | wx.ALL, 4)
        root.Add(bar, 0, wx.EXPAND | wx.ALL, 4)

        # 2D Copper Diff Canvas
        canvas = wx.Panel(dialog, size=layout["canvas_min_size"])
        if callable(getattr(canvas, "SetMinSize", None)):
            canvas.SetMinSize(layout["canvas_min_size"])

        def on_paint(event):
            dc = wx.PaintDC(canvas)
            w, h = canvas.GetClientSize()
            _draw_preview_scene(wx, dc, controller.canvas_scene(), w, h)

        def on_drag(event):
            point = event.GetPosition()
            if event.Dragging() and event.LeftIsDown() and "point" in drag:
                scene = controller.canvas_scene()
                bounds = scene["bounds_mm"]
                vp = scene["viewport"]
                width, height = canvas.GetClientSize()
                scale = _preview_scale(bounds, width, height, vp["zoom"])
                controller.set_viewport(pan_mm=[
                    vp["pan_mm"][i] + (drag["point"][i] - point[i]) / scale for i in range(2)
                ])
                canvas.Refresh()
            drag["point"] = point
            event.Skip()

        drag = {}
        if hasattr(wx, "EVT_MOTION"):
            canvas.Bind(wx.EVT_MOTION, on_drag)
        canvas.Bind(wx.EVT_PAINT, on_paint)
        root.Add(canvas, 1, wx.EXPAND | wx.ALL, 8)

        # Tabbed inspection tables: Pad Groups, Per-Net Copper, DRC Findings, optional Candidates
        notebook = wx.Notebook(dialog)
        if callable(getattr(notebook, "SetMinSize", None)):
            notebook.SetMinSize(layout["notebook_min_size"])

        groups_list = wx.ListCtrl(notebook, style=wx.LC_REPORT | wx.LC_SINGLE_SEL)
        _fill_list(wx, groups_list, rp.PAD_GROUP_COLUMNS, rp.pad_group_table_rows(prev))
        notebook.AddPage(groups_list, "Joined & Split Pad Groups (%d)" % len(prev["changed_pad_groups"]))

        net_rows, ordered_nets = rp.net_copper_table_rows(prev)
        nets_list = wx.ListCtrl(notebook, style=wx.LC_REPORT | wx.LC_SINGLE_SEL)
        _fill_list(wx, nets_list, rp.NET_COPPER_COLUMNS, net_rows)
        notebook.AddPage(nets_list, "Net Copper Diff (%d)" % len(ordered_nets))

        drc_panel = wx.Panel(notebook)
        drc_sizer = wx.BoxSizer(wx.VERTICAL)
        drc_header = wx.BoxSizer(wx.HORIZONTAL)
        drc_header.Add(wx.StaticText(drc_panel, label="New DRC violations block Apply (errors and warnings)."),
                       1, wx.ALL, 4)
        show_warnings_cb = None
        if hasattr(wx, "CheckBox") and hasattr(wx, "EVT_CHECKBOX"):
            show_warnings_cb = wx.CheckBox(drc_panel, label="Show DRC warnings (display filter only)")
            show_warnings_cb.SetValue(True)
            drc_header.Add(show_warnings_cb, 0, wx.ALL, 4)
        drc_sizer.Add(drc_header, 0, wx.EXPAND | wx.ALL, 2)
        visible_new_drc = (controller.visible_drc_findings("new")
                           if callable(getattr(controller, "visible_drc_findings", None))
                           else list(prev["drc"]["new"]))
        visible_existing_drc = (controller.visible_drc_findings("existing")
                                if callable(getattr(controller, "visible_drc_findings", None))
                                else list(prev["drc"]["existing"]))
        new_drc_list = wx.ListCtrl(drc_panel, style=wx.LC_REPORT | wx.LC_SINGLE_SEL)
        _fill_list(wx, new_drc_list, rp.DRC_COLUMNS, rp.drc_table_rows(visible_new_drc))
        drc_sizer.Add(new_drc_list, 1, wx.EXPAND | wx.ALL, 4)
        drc_sizer.Add(wx.StaticText(drc_panel, label="Existing DRC violations"),
                      0, wx.ALL, 4)
        existing_drc_list = wx.ListCtrl(drc_panel, style=wx.LC_REPORT | wx.LC_SINGLE_SEL)
        _fill_list(wx, existing_drc_list, rp.DRC_COLUMNS, rp.drc_table_rows(visible_existing_drc))
        drc_sizer.Add(existing_drc_list, 1, wx.EXPAND | wx.ALL, 4)
        drc_panel.SetSizer(drc_sizer)
        new_drc_count_label = "unknown" if prev["drc"]["counts"]["new"] is None else str(len(prev["drc"]["new"]))
        ex_drc_count_label = "unknown" if prev["drc"]["counts"]["existing"] is None else str(len(prev["drc"]["existing"]))
        notebook.AddPage(drc_panel, "DRC Findings (%s new / %s existing)"
                         % (new_drc_count_label, ex_drc_count_label))

        cand_list = None
        if len(candidate_labels) > 1:
            cand_list = wx.ListCtrl(notebook, style=wx.LC_REPORT | wx.LC_SINGLE_SEL)
            _fill_list(wx, cand_list, rp.CANDIDATE_COLUMNS, controller.comparison_rows())
            notebook.AddPage(cand_list, "Compare Candidates (%d)" % len(candidate_labels))

        root.Add(notebook, 1, wx.EXPAND | wx.ALL, 8)

        state = {"prev": prev, "ordered_nets": ordered_nets}

        def sync_net_choice(net_name):
            idx = net_choices.index(net_name) if net_name in net_choices else 0
            net_choice.SetSelection(idx)

        def on_candidate_selected(idx):
            if idx < 0 or idx >= len(candidate_labels):
                return
            info = controller.select_candidate(idx)
            current = state["prev"] = controller.preview
            net_choices[:] = ["All changed nets"] + list(current["all_nets"])
            net_choice.SetItems(net_choices)
            sync_net_choice(controller.active_controller.selected_net)
            rows, state["ordered_nets"] = rp.net_copper_table_rows(current)
            drc = current["drc"]
            vis_new = (controller.visible_drc_findings("new")
                       if callable(getattr(controller, "visible_drc_findings", None)) else drc["new"])
            vis_ex = (controller.visible_drc_findings("existing")
                      if callable(getattr(controller, "visible_drc_findings", None)) else drc["existing"])
            for listing, columns, items in (
                (groups_list, rp.PAD_GROUP_COLUMNS, rp.pad_group_table_rows(current)),
                (nets_list, rp.NET_COPPER_COLUMNS, rows),
                (new_drc_list, rp.DRC_COLUMNS, rp.drc_table_rows(vis_new)),
                (existing_drc_list, rp.DRC_COLUMNS, rp.drc_table_rows(vis_ex)),
            ):
                listing.ClearAll()
                _fill_list(wx, listing, columns, items)
            notebook.SetPageText(0, "Joined & Split Pad Groups (%d)" % len(current["changed_pad_groups"]))
            notebook.SetPageText(1, "Net Copper Diff (%d)" % len(rows))
            new_lbl = "unknown" if drc["counts"]["new"] is None else str(len(drc["new"]))
            ex_lbl = "unknown" if drc["counts"]["existing"] is None else str(len(drc["existing"]))
            notebook.SetPageText(2, "DRC Findings (%s new / %s existing)" % (new_lbl, ex_lbl))
            for row, values in enumerate(controller.comparison_rows()):
                cand_list.SetItem(row, 0, values[0])
            summary_label.SetLabel(controller.format_summary(recheck_live=False))
            d = info["delta_vs_first"]
            drc_delta = "unknown" if d["new_drc"] is None else ("%+d" % d["new_drc"])
            detail_label.SetLabel(
                "Candidate %s | delta vs #1: DRC %s, Opens %+d, Vias %+d, Length %+.2f mm"
                % (info["label"], drc_delta, d["opens_after"], d["vias_after"], d["track_mm_after"])
            )
            if cand_choice is not None:
                cand_choice.SetSelection(idx)
            canvas.Refresh()

        def on_net_choice(event):
            idx = net_choice.GetSelection()
            net = None if idx <= 0 or idx >= len(net_choices) else net_choices[idx]
            ov = controller.select_net(net)
            c = ov["counts"]
            detail_label.SetLabel(
                "Overlay: %s | Added %dT/%dV, Moved %dT/%dV, Removed %dT/%dV, Unchanged %dT/%dV"
                % (net or "All changed nets", c["added_tracks"], c["added_vias"], c["moved_tracks"],
                   c["moved_vias"], c["removed_tracks"], c["removed_vias"], c["unchanged_tracks"],
                   c["unchanged_vias"])
            )
            canvas.Refresh()

        def on_group_select(event):
            idx = event.GetIndex()
            cur_prev = state["prev"]
            if idx < 0 or idx >= len(cur_prev["changed_pad_groups"]):
                return
            sel = controller.select_pad_group(idx)
            sync_net_choice(sel["net"])
            pads = ", ".join(p["label"] for p in sel["highlighted_pads"])
            detail_label.SetLabel("Highlighted %s pads on %s: %s"
                                  % (sel["group"]["change_kind"], sel["net"], pads))
            canvas.Refresh()

        def on_net_row_select(event):
            idx = event.GetIndex()
            cur_nets = state["ordered_nets"]
            if 0 <= idx < len(cur_nets):
                net = cur_nets[idx]
                controller.select_net(net)
                sync_net_choice(net)
                detail_label.SetLabel("Overlay net: %s" % net)
                canvas.Refresh()

        def on_drc_select(kind):
            def handler(event):
                idx = event.GetIndex()
                cur_prev = state["prev"]
                full = cur_prev["drc"][kind]
                vis = (controller.visible_drc_findings(kind)
                       if callable(getattr(controller, "visible_drc_findings", None)) else list(full))
                if idx < 0 or idx >= len(vis):
                    return
                target = vis[idx]
                real_idx = next((i for i, f in enumerate(full) if f is target), None)
                if real_idx is None:
                    real_idx = next((i for i, f in enumerate(full) if f == target), None)
                if real_idx is None:
                    return
                finding = controller.select_drc_finding(kind, real_idx)
                if finding["nets"]:
                    sync_net_choice(finding["nets"][0])
                loc = finding.get("location_mm")
                where = "(%.3f, %.3f) mm" % (loc["x_mm"], loc["y_mm"]) if loc else "unknown location"
                detail_label.SetLabel("[%s DRC] %s at %s: %s" % (kind.upper(), finding["type"], where, finding["description"]))
                canvas.Refresh()
            return handler

        def on_zoom(factor):
            def handler(event):
                cur_z = float((controller.canvas_scene().get("viewport") or {}).get("zoom", 1.0))
                if callable(getattr(controller, "set_viewport", None)):
                    vp = controller.set_viewport(zoom=cur_z * factor)
                    detail_label.SetLabel("Viewport zoom: %.2fx" % vp["zoom"])
                canvas.Refresh()
            return handler

        def on_reset_view(event):
            if callable(getattr(controller, "reset_viewport", None)):
                controller.reset_viewport()
            detail_label.SetLabel("Viewport reset to 1.00x")
            canvas.Refresh()

        def on_focus_kicad(event):
            focused = False
            if callable(getattr(controller, "focus_selected_in_kicad", None)):
                focused = bool(controller.focus_selected_in_kicad())
            detail_label.SetLabel(
                "Focused active item in KiCad." if focused else "Select a pad group or DRC finding first to focus in KiCad."
            )

        def on_toggle_warnings(event):
            if show_warnings_cb is None:
                return
            show = bool(show_warnings_cb.GetValue())
            if callable(getattr(controller, "set_drc_display_filter", None)):
                controller.set_drc_display_filter(show_warnings=show)
                vis_new = controller.visible_drc_findings("new")
                vis_ex = controller.visible_drc_findings("existing")
            else:
                cur_drc = state["prev"]["drc"]
                vis_new = cur_drc["new"] if show else [f for f in cur_drc["new"] if f.get("severity") != "warning"]
                vis_ex = cur_drc["existing"] if show else [f for f in cur_drc["existing"] if f.get("severity") != "warning"]
            for listing, items in ((new_drc_list, vis_new), (existing_drc_list, vis_ex)):
                listing.ClearAll()
                _fill_list(wx, listing, rp.DRC_COLUMNS, rp.drc_table_rows(items))
            canvas.Refresh()

        if show_warnings_cb is not None:
            show_warnings_cb.Bind(wx.EVT_CHECKBOX, on_toggle_warnings)

        if cand_choice is not None:
            cand_choice.Bind(wx.EVT_CHOICE, lambda e: on_candidate_selected(cand_choice.GetSelection()))
        if cand_list is not None:
            cand_list.Bind(wx.EVT_LIST_ITEM_SELECTED, lambda e: on_candidate_selected(e.GetIndex()))
        net_choice.Bind(wx.EVT_CHOICE, on_net_choice)
        groups_list.Bind(wx.EVT_LIST_ITEM_SELECTED, on_group_select)
        nets_list.Bind(wx.EVT_LIST_ITEM_SELECTED, on_net_row_select)
        new_drc_list.Bind(wx.EVT_LIST_ITEM_SELECTED, on_drc_select("new"))
        existing_drc_list.Bind(wx.EVT_LIST_ITEM_SELECTED, on_drc_select("existing"))
        zoom_in_btn.Bind(wx.EVT_BUTTON, on_zoom(1.25))
        zoom_out_btn.Bind(wx.EVT_BUTTON, on_zoom(0.8))
        reset_view_btn.Bind(wx.EVT_BUTTON, on_reset_view)
        focus_btn.Bind(wx.EVT_BUTTON, on_focus_kicad)

        # Apply / Discard / Why is this open? buttons
        btn_row = wx.BoxSizer(wx.HORIZONTAL)
        apply_btn = wx.Button(dialog, wx.ID_OK, "Apply")
        discard_btn = wx.Button(dialog, wx.ID_CANCEL, "Discard")
        why_btn = wx.Button(dialog, getattr(wx, "ID_ANY", -1), "Why is this open?")
        btn_row.Add(apply_btn, 0, wx.ALL, 6)
        btn_row.Add(discard_btn, 0, wx.ALL, 6)
        btn_row.Add(why_btn, 0, wx.ALL, 6)
        root.Add(btn_row, 0, wx.EXPAND | wx.ALL, 6)

        def on_apply(event):
            res = controller.apply()
            if res["applied"]:
                dialog.EndModal(wx.ID_OK)
            else:
                summary_label.SetLabel(controller.format_summary(recheck_live=False))
                self.error(res["message"])

        def on_discard(event):
            controller.discard()
            dialog.EndModal(wx.ID_CANCEL)

        def on_why_open(event):
            import pad_explain as pe
            try:
                finding = pe.explain_pad_from_preview(getattr(controller, "active_controller", controller))
            except ValueError as e:
                self.error(str(e))
                return
            self.pad_finding(
                finding,
                on_save=lambda path: pe.save_shared_finding(finding, path) if path else None,
            )

        apply_btn.Bind(wx.EVT_BUTTON, on_apply)
        discard_btn.Bind(wx.EVT_BUTTON, on_discard)
        why_btn.Bind(wx.EVT_BUTTON, on_why_open)

        dialog.SetSizer(root)
        dialog.ShowModal()
        if controller.status == "open":
            controller.discard()
        dialog.Destroy()
        return controller.status

    def corridor_preview(self, controller):
        """Show the guide corridor (centerline and half-width band) before routing starts."""
        wx = self.wx
        prev = controller.preview
        dialog = wx.Dialog(
            None,
            title="HyperRoute: Guide Corridor Preview — %s" % prev["net"],
            size=(860, 560),
            style=wx.DEFAULT_DIALOG_STYLE | wx.RESIZE_BORDER | wx.STAY_ON_TOP,
        )
        root = wx.BoxSizer(wx.VERTICAL)
        root.Add(wx.StaticText(dialog, label=controller.format_summary()), 0, wx.EXPAND | wx.ALL, 8)

        if hasattr(dialog, "SetMinSize"):
            dialog.SetMinSize(layout["min_dialog_size"])
        canvas = wx.Panel(dialog, size=(320, 140))

        def on_paint(event):
            dc = wx.PaintDC(canvas)
            w, h = canvas.GetClientSize()
            _draw_corridor_scene(wx, dc, prev, w, h)

        canvas.Bind(wx.EVT_PAINT, on_paint)
        root.Add(canvas, 1, wx.EXPAND | wx.ALL, 8)

        btn_row = wx.BoxSizer(wx.HORIZONTAL)
        start_btn = wx.Button(dialog, wx.ID_OK, "Start Route")
        cancel_btn = wx.Button(dialog, wx.ID_CANCEL, "Cancel")

        def on_start(event):
            controller.start()
            dialog.EndModal(wx.ID_OK)

        def on_cancel(event):
            controller.cancel()
            dialog.EndModal(wx.ID_CANCEL)

        start_btn.Bind(wx.EVT_BUTTON, on_start)
        cancel_btn.Bind(wx.EVT_BUTTON, on_cancel)
        btn_row.Add(start_btn, 0, wx.ALL, 6)
        btn_row.Add(cancel_btn, 0, wx.ALL, 6)
        root.Add(btn_row, 0, wx.EXPAND | wx.ALL, 6)

        dialog.SetSizer(root)
        dialog.ShowModal()
        if controller.status == "open":
            controller.cancel()
        dialog.Destroy()
        return controller.status

    def pad_finding(self, finding, on_save=None):
        """Show a 'Why is this open?' finding dialog with optional portable JSON export."""
        import pad_explain as pe
        wx = self.wx
        pad_label = finding.get("label") or finding.get("pad_id") or "pad"
        dialog = wx.Dialog(
            None,
            title="HyperRoute: Why is %s open?" % pad_label,
            size=(760, 420),
            style=wx.DEFAULT_DIALOG_STYLE | wx.RESIZE_BORDER | wx.STAY_ON_TOP,
        )
        root = wx.BoxSizer(wx.VERTICAL)
        body = wx.StaticText(dialog, label=pe.format_finding_text(finding))
        root.Add(body, 1, wx.EXPAND | wx.ALL, 8)
        btn_row = wx.BoxSizer(wx.HORIZONTAL)
        if on_save is not None:
            def on_save_click(event):
                if hasattr(wx, "FileDialog"):
                    raw_name = "%s_%s.finding.json" % (finding.get("board") or "board", pad_label)
                    safe_name = re.sub(r"[^A-Za-z0-9._-]+", "_", raw_name)
                    dlg = wx.FileDialog(
                        dialog,
                        message="Save shared HyperRoute finding",
                        defaultFile=safe_name,
                        wildcard="HyperRoute finding (*.json)|*.json",
                        style=getattr(wx, "FD_SAVE", 2) | getattr(wx, "FD_OVERWRITE_PROMPT", 4),
                    )
                    try:
                        if dlg.ShowModal() == wx.ID_OK:
                            on_save(dlg.GetPath())
                    finally:
                        dlg.Destroy()
                else:
                    on_save(None)

            save_btn = wx.Button(dialog, getattr(wx, "ID_ANY", -1), "Save Finding")
            save_btn.Bind(wx.EVT_BUTTON, on_save_click)
            btn_row.Add(save_btn, 0, wx.ALL, 6)
        close_btn = wx.Button(dialog, wx.ID_CLOSE, "Close")
        close_btn.Bind(wx.EVT_BUTTON, lambda event: dialog.EndModal(wx.ID_CLOSE))
        btn_row.Add(close_btn, 0, wx.ALL, 6)
        root.Add(btn_row, 0, wx.EXPAND | wx.ALL, 6)
        dialog.SetSizer(root)
        dialog.ShowModal()
        dialog.Destroy()
        return finding.get("status")

    @staticmethod
    def _format_editor_value(kind, value):
        if kind == "list":
            return ", ".join(str(x) for x in (value or ()))
        if kind == "map":
            return ", ".join("%s=%s" % (k, value[k]) for k in sorted(value or {}))
        return "" if value is None else str(value)

    @staticmethod
    def _parse_editor_value(field_spec, raw):
        kind = field_spec.kind
        if kind == "bool":
            if not isinstance(raw, bool):
                raise ValueError("expected a checkbox value")
            return raw
        if kind == "choice":
            return str(raw)
        text = str(raw).strip()
        def number(value):
            parsed = float(value)
            if not math.isfinite(parsed):
                raise ValueError("expected a finite number")
            return parsed

        if kind == "int":
            try:
                return int(text)
            except ValueError as exc:
                raise ValueError("expected an integer") from exc
        if kind == "float":
            return number(text)
        if kind == "str":
            return text
        if kind == "list":
            if not text:
                return []
            return [tok.strip() for tok in re.split(r"[\n,]+", text) if tok.strip()]
        if kind == "map":
            out = {}
            if not text:
                return out
            for part in re.split(r"[\n,]+", text):
                part = part.strip()
                if not part:
                    continue
                if "=" not in part:
                    raise ValueError("map entry %r must use key=value syntax" % (part,))
                k, v = part.split("=", 1)
                k = k.strip()
                v_s = v.strip()
                if field_spec.name == "stage_enabled" and v_s.lower() not in ("true", "false"):
                    raise ValueError("expected true or false for " + k)
                if v_s.lower() in ("true", "false"):
                    if field_spec.name == "layer_cost_multipliers":
                        raise ValueError("expected a numeric cost for " + k)
                    out[k] = v_s.lower() == "true"
                else:
                    out[k] = number(v_s)
            return out
        return raw

    def settings_tabs(self, controller):
        """Interactive 8-tab wx.Notebook settings dialog driven by plugin_tabs.TAB_SPECIFICATIONS,
        wired to Preview Route, --autoroute, and --plan actions."""
        import plugin_tabs as pt
        wx = self.wx
        layout = compute_dialog_layout(_display_size(wx), _dpi_scale(wx), kind="settings")
        dialog = wx.Dialog(
            None,
            title="HyperRoute: Routing Settings",
            size=layout["dialog_size"],
            style=wx.DEFAULT_DIALOG_STYLE | wx.RESIZE_BORDER | wx.STAY_ON_TOP,
        )
        if callable(getattr(dialog, "SetMinSize", None)):
            dialog.SetMinSize(layout["min_dialog_size"])
        root = wx.BoxSizer(wx.VERTICAL)
        notebook = wx.Notebook(dialog)
        interactive = all(hasattr(wx, cls) for cls in ("CheckBox", "Choice", "TextCtrl"))
        editors = []

        for spec in pt.TAB_SPECIFICATIONS:
            page = getattr(wx, "ScrolledWindow", wx.Panel)(notebook)
            if hasattr(page, "SetScrollRate"):
                page.SetScrollRate(8, 8)
            sizer = wx.BoxSizer(wx.VERTICAL)
            sizer.Add(wx.StaticText(page, label=spec.description), 0, wx.EXPAND | wx.ALL, 6)
            tab_state = getattr(controller.settings, spec.key)
            if interactive:
                for fld in spec.fields:
                    cur_val = getattr(tab_state, fld.name)
                    row = wx.BoxSizer(wx.HORIZONTAL)
                    label_text = "%s (%s)" % (fld.label, fld.unit) if fld.unit else fld.label
                    if fld.kind == "bool":
                        cb = wx.CheckBox(page, label=label_text)
                        cb.SetValue(bool(cur_val))
                        row.Add(cb, 1, wx.EXPAND | wx.ALL, 2)
                        editors.append((spec.key, fld, cb, "bool"))
                    elif fld.kind == "choice":
                        row.Add(wx.StaticText(page, label=label_text + ":"), 0, wx.ALL, 4)
                        ch = wx.Choice(page, choices=list(fld.choices))
                        idx = list(fld.choices).index(cur_val) if cur_val in fld.choices else 0
                        ch.SetSelection(idx)
                        row.Add(ch, 1, wx.EXPAND | wx.ALL, 2)
                        editors.append((spec.key, fld, ch, "choice"))
                    else:
                        row.Add(wx.StaticText(page, label=label_text + ":"), 0, wx.ALL, 4)
                        tc = wx.TextCtrl(page, value=self._format_editor_value(fld.kind, cur_val))
                        row.Add(tc, 1, wx.EXPAND | wx.ALL, 2)
                        editors.append((spec.key, fld, tc, "text"))
                    sizer.Add(row, 0, wx.EXPAND | wx.ALL, 2)
            else:
                rows = [(fld.label, str(getattr(tab_state, fld.name))) for fld in spec.fields]
                listing = wx.ListCtrl(page, style=wx.LC_REPORT | wx.LC_SINGLE_SEL)
                _fill_list(wx, listing, ("Setting", "Value"), rows)
                sizer.Add(listing, 1, wx.EXPAND | wx.ALL, 6)
            page.SetSizer(sizer)
            notebook.AddPage(page, spec.title)

        root.Add(notebook, 1, wx.EXPAND | wx.ALL, 8)
        btn_row = wx.BoxSizer(wx.HORIZONTAL)
        result = {"action": "cancelled"}
        if hasattr(wx, "WrapSizer"):
            btn_row = wx.WrapSizer(wx.HORIZONTAL)
        tools_row = getattr(wx, "WrapSizer", wx.BoxSizer)(wx.HORIZONTAL)
        any_id = getattr(wx, "ID_ANY", -1)
        compare_btn = wx.Button(dialog, any_id, "Compare Default and Autoroute")
        pair_btn = wx.Button(dialog, any_id, "Inspect Selected Pair")
        studio_btn = wx.Button(dialog, any_id, "Describe Your Board")
        preview_btn = wx.Button(dialog, wx.ID_OK, "Preview Route")
        autoroute_btn = wx.Button(dialog, any_id, "Run Autoroute (--autoroute)")
        plan_btn = wx.Button(dialog, any_id, "Run Plan (--plan)")
        close_btn = wx.Button(dialog, wx.ID_CANCEL, "Close")

        labels = {spec.key + "." + field.name: spec.title + " / " + field.label
                  for spec in pt.TAB_SPECIFICATIONS for field in spec.fields}

        def commit_editors():
            if not editors:
                return True
            candidate = pt.PluginTabSettings.from_dict(controller.settings.to_dict())
            try:
                for tab_key, fld, widget, wkind in editors:
                    if wkind == "bool":
                        raw = widget.GetValue()
                    elif wkind == "choice":
                        sel = widget.GetSelection()
                        raw = fld.choices[sel] if 0 <= sel < len(fld.choices) else fld.choices[0]
                    else:
                        raw = widget.GetValue()
                    field_path = tab_key + "." + fld.name
                    parsed = self._parse_editor_value(fld, raw)
                    setattr(getattr(candidate, tab_key), fld.name, parsed)
                candidate.validate()
            except (ValueError, TypeError, pt.ValidationError) as e:
                path = getattr(e, "field", field_path)
                label = next((title for key, title in labels.items() if path == key or
                              path.startswith((key + "[", key + "."))), path)
                self.error("Invalid setting value: %s: %s" % (label, getattr(e, "reason", str(e))))
                return False
            controller.settings = candidate
            controller.log.resize(candidate.log_plan.max_log_lines)
            return True

        def make_action(act_name):
            def handler(event):
                if not commit_editors():
                    return
                result["action"] = act_name
                dialog.EndModal(wx.ID_OK)
            return handler

        def on_close(event):
            dialog.EndModal(wx.ID_CANCEL)

        def on_studio(event):
            import prompt_studio
            try:
                prompt_studio.launch_studio()
            except OSError as exc:
                self.error(str(exc))

        studio_btn.Bind(wx.EVT_BUTTON, on_studio)
        tools_row.Add(studio_btn, 0, wx.ALL, 6)
        compare_btn.Bind(wx.EVT_BUTTON, make_action("compare"))
        pair_btn.Bind(wx.EVT_BUTTON, make_action("pair"))
        tools_row.Add(compare_btn, 0, wx.ALL, 6)
        tools_row.Add(pair_btn, 0, wx.ALL, 6)
        root.Add(tools_row, 0, wx.EXPAND | wx.ALL, 6)
        preview_btn.Bind(wx.EVT_BUTTON, make_action("preview"))
        autoroute_btn.Bind(wx.EVT_BUTTON, make_action("autoroute"))
        plan_btn.Bind(wx.EVT_BUTTON, make_action("plan"))
        close_btn.Bind(wx.EVT_BUTTON, on_close)
        btn_row.Add(preview_btn, 0, wx.ALL, 6)
        btn_row.Add(autoroute_btn, 0, wx.ALL, 6)
        btn_row.Add(plan_btn, 0, wx.ALL, 6)
        btn_row.Add(close_btn, 0, wx.ALL, 6)
        root.Add(btn_row, 0, wx.EXPAND | wx.ALL, 6)
        dialog.SetSizer(root)
        dialog.ShowModal()
        dialog.Destroy()
        return result["action"]

    def pair_tuner_preview(self, controller):
        """Interactive Item 58 differential-pair inspector + Item 60 skew tuner preview dialog
        before Apply, Discard, and single-step Undo."""
        import route_preview as rp
        wx = self.wx
        layout = compute_dialog_layout(_display_size(wx), _dpi_scale(wx), kind="pair_tuner")
        dialog = wx.Dialog(
            None,
            title="HyperRoute: Differential Pair Inspector & Skew Tuner — %s" % controller.pair_name,
            size=layout["dialog_size"],
            style=wx.DEFAULT_DIALOG_STYLE | wx.RESIZE_BORDER | wx.STAY_ON_TOP,
        )
        if callable(getattr(dialog, "SetMinSize", None)):
            dialog.SetMinSize(layout["min_dialog_size"])
        root = wx.BoxSizer(wx.VERTICAL)
        summary_label = wx.StaticText(dialog, label=controller.format_summary())
        root.Add(summary_label, 0, wx.EXPAND | wx.ALL, 8)
        detail_label = wx.StaticText(dialog, label="Select an inspector finding to highlight its board coordinates.")
        root.Add(detail_label, 0, wx.EXPAND | wx.ALL, 4)

        notebook = wx.Notebook(dialog)
        findings_list = wx.ListCtrl(notebook, style=wx.LC_REPORT | wx.LC_SINGLE_SEL)
        _fill_list(wx, findings_list, rp.PAIR_FINDING_COLUMNS, controller.finding_rows())
        notebook.AddPage(findings_list, "Pair Inspector Findings (%d)" % len(controller.finding_rows()))

        cand_list = wx.ListCtrl(notebook, style=wx.LC_REPORT | wx.LC_SINGLE_SEL)
        _fill_list(wx, cand_list, rp.TUNE_CANDIDATE_COLUMNS, controller.candidate_rows())
        notebook.AddPage(cand_list, "Skew Tuner Candidates (%d)" % len(controller.candidate_rows()))
        root.Add(notebook, 1, wx.EXPAND | wx.ALL, 8)

        def on_finding_select(event):
            idx = event.GetIndex()
            if 0 <= idx < len(controller.finding_rows()):
                f = controller.select_finding(idx)
                detail_label.SetLabel("[%s] %s: %s" % (f["status"], f["check"], f["detail"]))

        findings_list.Bind(wx.EVT_LIST_ITEM_SELECTED, on_finding_select)

        btn_row = wx.BoxSizer(wx.HORIZONTAL)
        apply_btn = wx.Button(dialog, wx.ID_OK, "Apply")
        discard_btn = wx.Button(dialog, wx.ID_CANCEL, "Discard")

        def on_apply(event):
            res = controller.apply()
            if res.get("applied"):
                dialog.EndModal(wx.ID_OK)
            else:
                self.error(res.get("message", "Could not apply tuning."))

        def on_discard(event):
            controller.discard()
            dialog.EndModal(wx.ID_CANCEL)

        apply_btn.Bind(wx.EVT_BUTTON, on_apply)
        discard_btn.Bind(wx.EVT_BUTTON, on_discard)
        btn_row.Add(apply_btn, 0, wx.ALL, 6)
        btn_row.Add(discard_btn, 0, wx.ALL, 6)
        root.Add(btn_row, 0, wx.EXPAND | wx.ALL, 6)
        dialog.SetSizer(root)
        dialog.ShowModal()
        if controller.status == "open":
            controller.discard()
        dialog.Destroy()
        return controller.status


# Where a Linux distribution keeps the wxPython that KiCad itself depends on. The plugin's
# virtual environment does not see it, so it is looked for by path, after everything else.
SYSTEM_SITE_DIRS = ("/usr/lib/python3/dist-packages",)


def import_wx(importer=__import__, site_dirs=SYSTEM_SITE_DIRS, path=None):
    """The wx module, or None. Tried as installed first (the plugin's requirements install it
    on Windows and macOS), then from the system's site folder, appended to the search path so
    that nothing in the environment is shadowed."""
    path = sys.path if path is None else path
    try:
        return importer("wx")
    except Exception:  # ImportError, or a wx built for another Python failing to load
        pass
    for folder in site_dirs:
        if os.path.isdir(os.path.join(folder, "wx")) and folder not in path:
            path.append(folder)
            try:
                return importer("wx")
            except Exception:
                path.remove(folder)
    return None


def make_ui(env=None, importer=__import__, site_dirs=SYSTEM_SITE_DIRS):
    """The windows to use: LogUi when HYPERROUTE_UI=none or wx cannot be had, else WxUi."""
    env = os.environ if env is None else env
    if env.get("HYPERROUTE_UI", "").lower() == "none":
        return LogUi()
    wx = import_wx(importer, site_dirs)
    if wx is None:
        ui = LogUi()
        ui.write("wxPython could not be imported: no window will be shown; messages are in " + ui.path)
        return ui
    try:
        return WxUi(wx)
    except (Exception, SystemExit) as e:  # no display, say: wx.App can call sys.exit when GTK cannot start
        ui = LogUi()
        ui.write("no window could be opened (%s); messages are in %s" % (e, ui.path))
        return ui
