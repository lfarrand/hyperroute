# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""The action plugin: save, export a DSN from the saved board, run hyperroute with a progress
dialog the user can cancel, import the session into the open board and refill the pours.

The round-trip logic lives in kicad_roundtrip.py, shared with the benchmark harness. A
release zip bundles it next to this file; from a source checkout it is found in tools/.
"""
import os
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.realpath(__file__))  # realpath: works when the plugin folder is a symlink
for _cand in (HERE, os.path.join(HERE, "..", "..", "tools")):
    if os.path.exists(os.path.join(_cand, "kicad_roundtrip.py")):
        sys.path.insert(0, os.path.abspath(_cand))
        break

import kicad_roundtrip as rt  # noqa: E402

EXE = "hyperroute.exe" if os.name == "nt" else "hyperroute"


def find_router(env=None, here=HERE, which=shutil.which):
    """The hyperroute binary: $HYPERROUTE, then bin/ next to this plugin, then a
    build/ folder in a source checkout, then the PATH. None if it can't be found."""
    env = os.environ if env is None else env
    cands = [env.get("HYPERROUTE", ""),
             os.path.join(here, "bin", EXE),
             os.path.join(here, "..", "..", "build", EXE),
             os.path.join(here, "..", "..", "build", "Release", EXE)]
    for c in cands:
        if c and os.path.isfile(c) and os.access(c, os.X_OK):
            return os.path.abspath(c)
    return which("hyperroute")


def summary(report):
    """Short human summary of a hyperroute JSON report, with the reasons for anything missing."""
    lines = ["Routed %d of %d connections (%d of %d nets complete) in %.1f s." % (
        report["connections_routed"], report["connections"], report["nets_complete"], report["nets_to_route"],
        report["seconds"])]
    details = report.get("unrouted_details", [])
    if details:
        lines.append("")
        lines.append("Not routed:")
        for d in details[:15]:
            reasons = "; ".join(d.get("reasons", [])) or "see the report"
            lines.append("  %s (%d missing): %s" % (d["net"], d["missing"], reasons))
        if len(details) > 15:
            lines.append("  ... and %d more nets" % (len(details) - 15))
    notes = [n for n in report.get("notes", []) if n.startswith(("cancelled", "time limit", "verifier"))]
    if notes:
        lines.append("")
        lines.extend(notes)
    rule_notes = report.get("rule_notes", [])
    if rule_notes:
        lines.append("")
        lines.append("Custom rules the router could not apply (run DRC to check them):")
        lines.extend("  " + n for n in rule_notes[:10])
        if len(rule_notes) > 10:
            lines.append("  ... and %d more" % (len(rule_notes) - 10))
    return "\n".join(lines)


try:
    import pcbnew
    import wx

    class HyperRouteAction(pcbnew.ActionPlugin):
        def defaults(self):
            self.name = "HyperRoute"
            self.category = "Routing"
            self.description = "Hyper-accelerated heterogeneous routing for KiCad: route the board (keeps existing tracks; pour nets go to their pours)"
            self.show_toolbar_button = True
            icon = os.path.join(HERE, "icon.png")
            if os.path.exists(icon):
                self.icon_file_name = icon

        def Run(self):
            board = pcbnew.GetBoard()
            path = board.GetFileName()
            parent = wx.GetActiveWindow()
            router = find_router()
            if not router:
                wx.MessageBox("hyperroute was not found. Put it in the plugin's bin/ folder, on the "
                              "PATH, or set HYPERROUTE to its path.", "HyperRoute", wx.ICON_ERROR, parent)
                return
            if not path:
                wx.MessageBox("Save the board first.", "HyperRoute", wx.ICON_INFORMATION, parent)
                return
            if wx.MessageBox("The board will be saved, then routed, and the result added to it.\n"
                             "Existing tracks are kept. The saved file keeps the unrouted version\n"
                             "until you save again.\n\nRoute now?",
                             "HyperRoute", wx.YES_NO | wx.ICON_QUESTION, parent) != wx.YES:
                return
            if not pcbnew.SaveBoard(path, board):
                wx.MessageBox("Saving the board failed.", "HyperRoute", wx.ICON_ERROR, parent)
                return
            workdir = tempfile.mkdtemp(prefix="hyperroute-")
            cancel_file = os.path.join(workdir, "cancel")
            dlg = wx.ProgressDialog("HyperRoute", "Starting...", maximum=100, parent=parent,
                                    style=wx.PD_APP_MODAL | wx.PD_CAN_ABORT | wx.PD_ELAPSED_TIME)

            def on_progress(p):
                text = p["progress"]
                if p.get("pass"):
                    text = "Negotiation pass %d: %d nets in conflict" % (p["pass"], p["nets_in_conflict"])
                keep_going, _ = dlg.Pulse(text)
                if not keep_going and not os.path.exists(cancel_file):
                    open(cancel_file, "w").close()

            try:
                code, report, err = rt.route_live(board, path, router, workdir, router_args=["--time-limit-s", "300"],
                                                  on_progress=on_progress, cancel_file=cancel_file)
            except Exception as e:  # report, don't crash the editor
                dlg.Destroy()
                wx.MessageBox("Routing failed: %s" % e, "HyperRoute", wx.ICON_ERROR, parent)
                return
            dlg.Destroy()
            pcbnew.Refresh()
            if report is None:
                wx.MessageBox("hyperroute exited with code %d.\n\n%s" % (code, err[-1500:]), "HyperRoute",
                              wx.ICON_ERROR, parent)
                return
            wx.MessageBox(summary(report), "HyperRoute", wx.ICON_INFORMATION, parent)
            shutil.rmtree(workdir, ignore_errors=True)

except ImportError:  # outside KiCad (tests): the helpers above still import
    pass
