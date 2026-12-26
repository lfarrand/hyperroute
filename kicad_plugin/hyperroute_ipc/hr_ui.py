# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""The IPC plugin's windows. An IPC plugin is its own process, so it brings its own toolkit:
wxPython when it can be imported, and otherwise no window at all (LogUi), with everything
written to a log file instead.

Both classes offer: info(text), error(text), progress(title) giving an object with
update(text) -> keep going?, pump() -> keep going? and close(); and table(title, columns,
rows, on_select), which returns when the user closes it.
"""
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


def _draw_preview_scene(wx, dc, scene, width, height):
    """Draw a route preview scene (original/proposed copper, highlighted pads, DRC) onto a wx.DC."""
    b = scene["bounds_mm"]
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
        dialog = wx.Dialog(None, title=title, size=(900, 420),
                           style=wx.DEFAULT_DIALOG_STYLE | wx.RESIZE_BORDER | wx.STAY_ON_TOP)
        listing = wx.ListCtrl(dialog, style=wx.LC_REPORT | wx.LC_SINGLE_SEL)
        _fill_list(wx, listing, columns, rows)
        listing.Bind(wx.EVT_LIST_ITEM_SELECTED, lambda event: on_select(event.GetIndex()))
        sizer = wx.BoxSizer(wx.VERTICAL)
        sizer.Add(listing, 1, wx.EXPAND | wx.ALL, 8)
        sizer.Add(dialog.CreateButtonSizer(wx.CLOSE), 0, wx.EXPAND | wx.ALL, 8)
        dialog.SetSizer(sizer)
        dialog.Bind(wx.EVT_BUTTON, lambda event: dialog.EndModal(wx.ID_CLOSE), id=wx.ID_CLOSE)
        dialog.ShowModal()
        dialog.Destroy()

    def preview(self, controller):
        """Interactive route preview dialog: copper diff overlay, joined/split pad groups,
        existing vs new DRC findings, and Apply / Discard actions."""
        import route_preview as rp
        wx = self.wx
        prev = controller.preview
        dialog = wx.Dialog(
            None,
            title="HyperRoute: Route Preview — %s" % controller.action_label,
            size=(1060, 740),
            style=wx.DEFAULT_DIALOG_STYLE | wx.RESIZE_BORDER | wx.STAY_ON_TOP,
        )
        root = wx.BoxSizer(wx.VERTICAL)

        summary_label = wx.StaticText(dialog, label=controller.format_summary(recheck_live=False))
        root.Add(summary_label, 0, wx.EXPAND | wx.ALL, 8)

        # Net filter bar
        bar = wx.BoxSizer(wx.HORIZONTAL)
        bar.Add(wx.StaticText(dialog, label="Overlay net:"), 0, wx.ALL, 4)
        net_choices = ["All changed nets"] + list(prev["all_nets"])
        net_choice = wx.Choice(dialog, choices=net_choices)
        net_choice.SetSelection(0)
        bar.Add(net_choice, 0, wx.ALL, 4)
        detail_label = wx.StaticText(dialog, label="Green=Added  Orange=Moved  Red=Removed  Cyan=Selected pads  Red X=New DRC")
        bar.Add(detail_label, 1, wx.EXPAND | wx.ALL, 4)
        root.Add(bar, 0, wx.EXPAND | wx.ALL, 4)

        # 2D Copper Diff Canvas
        canvas = wx.Panel(dialog, size=(980, 260))

        def on_paint(event):
            dc = wx.PaintDC(canvas)
            w, h = canvas.GetClientSize()
            _draw_preview_scene(wx, dc, controller.canvas_scene(), w, h)

        canvas.Bind(wx.EVT_PAINT, on_paint)
        root.Add(canvas, 1, wx.EXPAND | wx.ALL, 8)

        # Tabbed inspection tables: Pad Groups, Per-Net Copper, DRC Findings
        notebook = wx.Notebook(dialog)

        groups_list = wx.ListCtrl(notebook, style=wx.LC_REPORT | wx.LC_SINGLE_SEL)
        _fill_list(wx, groups_list, rp.PAD_GROUP_COLUMNS, rp.pad_group_table_rows(prev))
        notebook.AddPage(groups_list, "Joined & Split Pad Groups (%d)" % len(prev["changed_pad_groups"]))

        net_rows, ordered_nets = rp.net_copper_table_rows(prev)
        nets_list = wx.ListCtrl(notebook, style=wx.LC_REPORT | wx.LC_SINGLE_SEL)
        _fill_list(wx, nets_list, rp.NET_COPPER_COLUMNS, net_rows)
        notebook.AddPage(nets_list, "Net Copper Diff (%d)" % len(ordered_nets))

        drc_panel = wx.Panel(notebook)
        drc_sizer = wx.BoxSizer(wx.VERTICAL)
        drc_sizer.Add(wx.StaticText(drc_panel, label="New DRC violations (%d — blocks Apply):" % len(prev["drc"]["new"])),
                      0, wx.ALL, 4)
        new_drc_list = wx.ListCtrl(drc_panel, style=wx.LC_REPORT | wx.LC_SINGLE_SEL)
        _fill_list(wx, new_drc_list, rp.DRC_COLUMNS, rp.drc_table_rows(prev["drc"]["new"]))
        drc_sizer.Add(new_drc_list, 1, wx.EXPAND | wx.ALL, 4)
        drc_sizer.Add(wx.StaticText(drc_panel, label="Existing DRC violations (%d — already on board):" % len(prev["drc"]["existing"])),
                      0, wx.ALL, 4)
        existing_drc_list = wx.ListCtrl(drc_panel, style=wx.LC_REPORT | wx.LC_SINGLE_SEL)
        _fill_list(wx, existing_drc_list, rp.DRC_COLUMNS, rp.drc_table_rows(prev["drc"]["existing"]))
        drc_sizer.Add(existing_drc_list, 1, wx.EXPAND | wx.ALL, 4)
        drc_panel.SetSizer(drc_sizer)
        notebook.AddPage(drc_panel, "DRC Findings (%d new / %d existing)"
                         % (len(prev["drc"]["new"]), len(prev["drc"]["existing"])))
        root.Add(notebook, 1, wx.EXPAND | wx.ALL, 8)

        def sync_net_choice(net_name):
            idx = net_choices.index(net_name) if net_name in net_choices else 0
            net_choice.SetSelection(idx)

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
            if idx < 0 or idx >= len(prev["changed_pad_groups"]):
                return
            sel = controller.select_pad_group(idx)
            sync_net_choice(sel["net"])
            pads = ", ".join(p["label"] for p in sel["highlighted_pads"])
            detail_label.SetLabel("Highlighted %s pads on %s: %s"
                                  % (sel["group"]["change_kind"], sel["net"], pads))
            canvas.Refresh()

        def on_net_row_select(event):
            idx = event.GetIndex()
            if 0 <= idx < len(ordered_nets):
                net = ordered_nets[idx]
                controller.select_net(net)
                sync_net_choice(net)
                detail_label.SetLabel("Overlay net: %s" % net)
                canvas.Refresh()

        def on_drc_select(kind):
            def handler(event):
                idx = event.GetIndex()
                if idx < 0 or idx >= len(prev["drc"][kind]):
                    return
                finding = controller.select_drc_finding(kind, idx)
                if finding["nets"]:
                    sync_net_choice(finding["nets"][0])
                loc = finding.get("location_mm")
                where = "(%.3f, %.3f) mm" % (loc["x_mm"], loc["y_mm"]) if loc else "unknown location"
                detail_label.SetLabel("[%s DRC] %s at %s: %s" % (kind.upper(), finding["type"], where, finding["description"]))
                canvas.Refresh()
            return handler

        net_choice.Bind(wx.EVT_CHOICE, on_net_choice)
        groups_list.Bind(wx.EVT_LIST_ITEM_SELECTED, on_group_select)
        nets_list.Bind(wx.EVT_LIST_ITEM_SELECTED, on_net_row_select)
        new_drc_list.Bind(wx.EVT_LIST_ITEM_SELECTED, on_drc_select("new"))
        existing_drc_list.Bind(wx.EVT_LIST_ITEM_SELECTED, on_drc_select("existing"))

        # Apply / Discard / Why is this open? buttons
        btn_row = wx.BoxSizer(wx.HORIZONTAL)
        apply_btn = wx.Button(dialog, wx.ID_OK, "Apply")
        discard_btn = wx.Button(dialog, wx.ID_CANCEL, "Discard")
        why_btn = wx.Button(dialog, getattr(wx, "ID_ANY", -1), "Why is this open?")
        btn_row.Add(apply_btn, 0, wx.ALL, 6)
        btn_row.Add(discard_btn, 0, wx.ALL, 6)
        btn_row.Add(why_btn, 0, wx.ALL, 6)
        root.Add(btn_row, 0, wx.ALL, 6)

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
                finding = pe.explain_pad_from_preview(controller)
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

        canvas = wx.Panel(dialog, size=(800, 320))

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
        root.Add(btn_row, 0, wx.ALL, 6)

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
        root.Add(btn_row, 0, wx.ALL, 6)
        dialog.SetSizer(root)
        dialog.ShowModal()
        dialog.Destroy()
        return finding.get("status")

    def settings_tabs(self, controller):
        """Thin 8-tab wx.Notebook settings dialog driven by plugin_tabs.TAB_SPECIFICATIONS."""
        import plugin_tabs as pt
        wx = self.wx
        dialog = wx.Dialog(
            None,
            title="HyperRoute: Routing Settings",
            size=(920, 640),
            style=wx.DEFAULT_DIALOG_STYLE | wx.RESIZE_BORDER | wx.STAY_ON_TOP,
        )
        root = wx.BoxSizer(wx.VERTICAL)
        notebook = wx.Notebook(dialog)
        for spec in pt.TAB_SPECIFICATIONS:
            page = wx.Panel(notebook)
            sizer = wx.BoxSizer(wx.VERTICAL)
            sizer.Add(wx.StaticText(page, label=spec.description), 0, wx.EXPAND | wx.ALL, 6)
            tab_state = getattr(controller.settings, spec.key)
            rows = [(fld.label, str(getattr(tab_state, fld.name))) for fld in spec.fields]
            listing = wx.ListCtrl(page, style=wx.LC_REPORT | wx.LC_SINGLE_SEL)
            _fill_list(wx, listing, ("Setting", "Value"), rows)
            sizer.Add(listing, 1, wx.EXPAND | wx.ALL, 6)
            page.SetSizer(sizer)
            notebook.AddPage(page, spec.title)
        root.Add(notebook, 1, wx.EXPAND | wx.ALL, 8)
        btn_row = wx.BoxSizer(wx.HORIZONTAL)
        result = {"action": "cancelled"}
        preview_btn = wx.Button(dialog, wx.ID_OK, "Preview Route")
        close_btn = wx.Button(dialog, wx.ID_CANCEL, "Close")

        def on_preview(event):
            result["action"] = "preview"
            dialog.EndModal(wx.ID_OK)

        def on_close(event):
            dialog.EndModal(wx.ID_CANCEL)

        preview_btn.Bind(wx.EVT_BUTTON, on_preview)
        close_btn.Bind(wx.EVT_BUTTON, on_close)
        btn_row.Add(preview_btn, 0, wx.ALL, 6)
        btn_row.Add(close_btn, 0, wx.ALL, 6)
        root.Add(btn_row, 0, wx.ALL, 6)
        dialog.SetSizer(root)
        dialog.ShowModal()
        dialog.Destroy()
        return result["action"]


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
