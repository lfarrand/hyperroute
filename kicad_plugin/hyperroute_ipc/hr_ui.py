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


class WxUi:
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
        for i, name in enumerate(columns):
            listing.InsertColumn(i, name)
        for r, row in enumerate(rows):
            listing.InsertItem(r, row[0])
            for c, cell in enumerate(row[1:], 1):
                listing.SetItem(r, c, cell)
        for i in range(len(columns)):
            listing.SetColumnWidth(i, wx.LIST_AUTOSIZE_USEHEADER)
        listing.Bind(wx.EVT_LIST_ITEM_SELECTED, lambda event: on_select(event.GetIndex()))
        sizer = wx.BoxSizer(wx.VERTICAL)
        sizer.Add(listing, 1, wx.EXPAND | wx.ALL, 8)
        sizer.Add(dialog.CreateButtonSizer(wx.CLOSE), 0, wx.EXPAND | wx.ALL, 8)
        dialog.SetSizer(sizer)
        dialog.Bind(wx.EVT_BUTTON, lambda event: dialog.EndModal(wx.ID_CLOSE), id=wx.ID_CLOSE)
        dialog.ShowModal()
        dialog.Destroy()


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
