#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Run the KiCad IPC plugin against a real PCB editor with no screen (plan item 7).

Usage:
  python3 tools/ipc_headless_check.py --router build/hyperroute [--part Q1] [--dx MM] [--dy MM]
      [--out DIR] [--json out.json] [--plugin-python PYTHON] [--max-seconds S] BOARD.kicad_pcb

Starts Xvfb and KiCad's PCB editor on a copy of the board, with the API server switched on in
a configuration folder of its own (yours is not read or written), and then, through the API:
  1. removes every track and via (one commit), so there is something to route;
  2. runs the plugin's "Route unrouted" as KiCad would start it (the action's script, with
     KICAD_API_SOCKET set and HYPERROUTE_UI=none), and checks that copper arrived, that
     KiCad's DRC finds no violation the stripped board did not have, that the board is the one
     KiCad's own session import makes from the same session (track for track, and as many
     unconnected), and that ONE undo takes all of it back and one redo restores it;
  3. moves a part, selects it, runs "Re-route selected parts", and checks the same: no new
     violation against the moved board, no more unrouted than before the move, one undo;
  4. runs "Explain unrouted" and checks that it changes nothing.
Prints a JSON summary; exit status 1 when a check fails, 3 when KiCad's API server could not
be reached at all (no Xvfb, no pcbnew, no kicad-python).

This is a check of the plugin's flow through KiCad's real API. It is not the GUI check the
plan asks for: no window of the plugin is opened, no toolbar button is pressed, and the
plugin runs in this interpreter (or --plugin-python), not in the environment KiCad builds.
"""
import argparse
import json
import os
import posixpath
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import incremental_check as ic  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402

PLUGIN = os.path.join(HERE, "..", "kicad_plugin", "hyperroute_ipc")
SOCKET_DIR = "/tmp/kicad"  # where KiCad puts its API socket on Linux
NO_SERVER = 3


def write_config(home, version):
    """A KiCad configuration folder that starts the API server and asks nothing: no first-run
    wizard (it appears when a library table is missing) and no one-time prompts."""
    folder = os.path.join(home, version)
    os.makedirs(folder, exist_ok=True)
    common = {"api": {"enable_server": True, "interpreter_path": ""},
              "do_not_show_again": {k: True for k in (
                  "data_collection_prompt", "env_var_overwrite_warning", "migrate_wrl_prompt",
                  "scaled_3d_models_warning", "update_check_prompt", "zone_fill_warning")}}
    with open(os.path.join(folder, "kicad_common.json"), "w", encoding="utf-8") as f:
        json.dump(common, f, indent=1)
    for name, head in (("fp-lib-table", "fp_lib_table"), ("sym-lib-table", "sym_lib_table"),
                       ("design-block-lib-table", "design_block_lib_table")):
        with open(os.path.join(folder, name), "w", encoding="utf-8") as f:
            f.write("(%s)\n" % head)
    return folder


def config_version(text):
    """The name of KiCad's configuration folder for a version string: "10.0.8" -> "10.0"."""
    parts = text.strip().split(".")
    if len(parts) < 2 or not (parts[0].isdigit() and parts[1].isdigit()):
        raise ValueError("not a KiCad version: %r" % text)
    return parts[0] + "." + parts[1]


def free_display(taken=None, first=90, last=120):
    """An X display number nothing uses, by the lock files X servers leave."""
    for n in range(first, last):
        used = os.path.exists("/tmp/.X%d-lock" % n) if taken is None else n in taken
        if not used:
            return n
    raise RuntimeError("no free X display between :%d and :%d" % (first, last))


OUT_MARK = ".ipc-headless-out"


def kr_inside(path, folder):
    """True if path is folder or under it (links and relative parts resolved)."""
    path, folder = os.path.realpath(path), os.path.realpath(folder)
    try:
        return os.path.commonpath([path, folder]) == folder
    except ValueError:  # different drives on Windows
        return False


def socket_candidates(pid, folder=SOCKET_DIR):
    """Where the API socket of the KiCad with this pid may be: KiCad names it api.sock, or
    api-<pid>.sock when another KiCad already holds the first."""
    # posixpath: an ipc:// URL takes forward slashes on every platform (the check itself runs on
    # Linux, but its unit test runs on Windows too).
    return ["ipc://" + posixpath.join(folder, "api-%d.sock" % pid), "ipc://" + posixpath.join(folder, "api.sock")]


def copper(board):
    """Tracks and vias of the open board per net, as incremental_check.board_copper gives them
    for a board file: (kind, layer name, x0, y0, x1, y1, width or via diameter)."""
    out, names = {}, {}
    for t in board.get_tracks():
        if type(t).__name__ != "Track":
            continue
        if t.layer not in names:
            names[t.layer] = board.get_layer_name(t.layer)
        ends = sorted([(t.start.x, t.start.y), (t.end.x, t.end.y)])
        out.setdefault(t.net.name, []).append(("track", names[t.layer], ends[0][0], ends[0][1], ends[1][0], ends[1][1], t.width))
    for v in board.get_vias():
        out.setdefault(v.net.name, []).append(("via", "", v.position.x, v.position.y, v.position.x, v.position.y, v.diameter))
    return {net: sorted(items) for net, items in out.items()}


def differs_from(live, reference):
    """Nets whose copper on the open board is not the reference board's, item for item within
    KiCad's DSN rounding (incremental_check.copper_shift)."""
    return sorted(n for n in set(live) | set(reference)
                  if ic.copper_shift(live.get(n, []), reference.get(n, [])) is None)


def reference_board(source, work, out_path):
    """What KiCad's own session import makes of the session the plugin just applied: `source`
    (the board the plugin exported) with the session in `work` imported by pcbnew."""
    sessions = [n for n in sorted(os.listdir(work)) if n.endswith(".ses")]
    if len(sessions) != 1:
        raise RuntimeError("expected one session in %s, found %s" % (work, sessions))
    kr.import_ses(source, os.path.join(work, sessions[0]), out_path)
    kr.copy_project_rules(source, out_path)
    return out_path


def count(cu):
    return sum(len(v) for v in cu.values())


def same_copper(a, b):
    """Whether two copper() results hold the same items in the same places (exactly: an undo
    must restore the very coordinates)."""
    return a == b


class Editor:
    """The PCB editor under Xvfb, and a kicad-python connection to it."""

    def __init__(self, board_path, out, log=print):
        self.board_path, self.out, self.log = board_path, out, log
        self.procs = []
        self.kicad = self.board = self.socket = None

    def start(self, timeout_s=120):
        import kipy
        version = config_version(kr.run_hidden(["kicad-cli", "version"], capture_output=True, text=True,
                                               check=True).stdout)
        home = os.path.join(self.out, "config")
        write_config(home, version)
        display = ":%d" % free_display()
        with open(os.path.join(self.out, "xvfb.log"), "w") as xlog:
            self.procs.append(kr.popen_hidden(["Xvfb", display, "-screen", "0", "1280x1024x24"], stdout=xlog,
                                              stderr=subprocess.STDOUT))
        time.sleep(1.0)
        env = dict(os.environ, DISPLAY=display, KICAD_CONFIG_HOME=home)
        with open(os.path.join(self.out, "pcbnew.log"), "w") as plog:
            editor = kr.popen_hidden(["pcbnew", self.board_path], stdout=plog, stderr=subprocess.STDOUT, env=env)
        self.procs.append(editor)
        deadline = time.monotonic() + timeout_s
        last = "the editor never opened a socket"
        while time.monotonic() < deadline:
            if editor.poll() is not None:
                raise RuntimeError("pcbnew ended with status %s (see pcbnew.log)" % editor.returncode)
            for socket in socket_candidates(editor.pid):
                if not os.path.exists(socket[len("ipc://"):]):
                    continue
                try:
                    kicad = kipy.KiCad(socket_path=socket, timeout_ms=30000)
                    board = kicad.get_board()
                    folder = board.get_project().path
                    if os.path.realpath(os.path.join(folder, board.name)) != os.path.realpath(self.board_path):
                        last = "the KiCad at %s has another board open" % socket
                        continue
                    self.kicad, self.board, self.socket = kicad, board, socket
                    return str(kicad.get_version())
                except Exception as e:  # not ready yet: a busy editor answers with an error
                    last = "%s: %s" % (type(e).__name__, e)
            time.sleep(0.5)
        raise RuntimeError("KiCad's API server did not answer within %d s: %s" % (timeout_s, last))

    def stop(self):
        for p in reversed(self.procs):
            p.terminate()
        for p in self.procs:
            try:
                p.wait(timeout=20)
            except subprocess.TimeoutExpired:
                p.kill()

    def copper(self):
        return copper(self.board)

    def strip(self):
        commit = self.board.begin_commit()
        self.board.remove_items(list(self.board.get_tracks()) + list(self.board.get_vias()))
        self.board.push_commit(commit, "strip for the check")

    def undo(self):
        self.kicad.run_action("common.Interactive.undo")

    def redo(self):
        self.kicad.run_action("common.Interactive.redo")

    def save_copy(self, name):
        path = os.path.join(self.out, name)
        self.board.save_as(path, overwrite=True, include_project=True)
        kr.copy_project_rules(self.board_path, path)
        return path

    def footprint(self, ref):
        from kipy.proto.board import board_types_pb2
        from kipy.proto.common.commands import editor_commands_pb2
        from kipy.proto.common.types import KiCadObjectType
        command = editor_commands_pb2.GetItems()
        command.header.document.CopyFrom(self.board.document)
        command.types.append(KiCadObjectType.KOT_PCB_FOOTPRINT)
        for item in self.board.client.send(command, editor_commands_pb2.GetItemsResponse).items:
            fp = board_types_pb2.FootprintInstance()
            item.Unpack(fp)
            if fp.reference_field.text.text.text == ref:
                return fp
        raise RuntimeError("the board has no part %s" % ref)

    def move_and_select(self, ref, dx_nm, dy_nm):
        """Move a part's anchor and pads (what routing sees; its drawings stay) as one commit,
        and make it the selection. Returns the nets of its pads."""
        from google.protobuf.any_pb2 import Any
        from kipy.proto.board import board_types_pb2
        from kipy.proto.common.commands import editor_commands_pb2
        fp = self.footprint(ref)
        fp.position.x_nm += dx_nm
        fp.position.y_nm += dy_nm
        nets = set()
        for inner in fp.definition.items:
            if inner.type_url.endswith(".Pad"):
                pad = board_types_pb2.Pad()
                inner.Unpack(pad)
                pad.position.x_nm += dx_nm
                pad.position.y_nm += dy_nm
                nets.add(pad.net.name)
                inner.Pack(pad)
        packed = Any()
        packed.Pack(fp)
        update = editor_commands_pb2.UpdateItems()
        update.header.document.CopyFrom(self.board.document)
        update.items.append(packed)
        commit = self.board.begin_commit()
        self.board.client.send(update, editor_commands_pb2.UpdateItemsResponse)
        self.board.push_commit(commit, "move %s for the check" % ref)
        moved = self.footprint(ref)
        if (moved.position.x_nm, moved.position.y_nm) != (fp.position.x_nm, fp.position.y_nm):
            raise RuntimeError("%s did not move" % ref)
        self.board.clear_selection()
        select = editor_commands_pb2.AddToSelection()
        select.header.document.CopyFrom(self.board.document)
        select.items.append(fp.id)
        self.board.client.send(select, editor_commands_pb2.SelectionResponse)
        return sorted(n for n in nets if n)


def run_action(action, socket, router, python, out):
    """Run one of the plugin's action scripts as KiCad would. Returns (exit status, seconds,
    what it printed). Its working files are kept in OUT/work_<action>."""
    work = os.path.join(out, "work_" + action)
    shutil.rmtree(work, ignore_errors=True)
    env = dict(os.environ, KICAD_API_SOCKET=socket, HYPERROUTE=router, HYPERROUTE_UI="none", HYPERROUTE_WORKDIR=work)
    env.pop("KICAD_API_TOKEN", None)
    t0 = time.perf_counter()
    done = kr.run_hidden([python, os.path.join(PLUGIN, action + ".py")], capture_output=True, text=True, env=env,
                         timeout=1800)
    seconds = round(time.perf_counter() - t0, 3)
    with open(os.path.join(out, action + ".log"), "w", encoding="utf-8") as f:
        f.write(done.stdout + done.stderr)
    return done.returncode, seconds, done.stdout + done.stderr


def open_connections(path, drc, fail):
    """The open connections of a saved board, every pad counted. `drc` is kr.drc() of that board. It has
    no count if KiCad can have cut its list short: then count the board itself. If that is not possible,
    add a failure and return None."""
    count, why = drc["unconnected"], "no count"
    if count is None:
        try:
            count = kr.unconnected_count(path, refill=True, off_board=False)
        except (Exception, SystemExit) as e:
            why = "%s: %s" % (type(e).__name__, e)
        if count is None:
            fail("cannot count the open connections of %s: %s" % (os.path.basename(path), why))
    return count


def check(ed, router, python, out, part, dx_mm, dy_mm, max_seconds=None):
    """The checks, on a started Editor. Returns the summary; summary["failures"] lists what failed."""
    result = {"failures": []}
    fail = result["failures"].append

    # 1. strip, and judge the stripped board
    ed.strip()
    stripped = ed.copper()
    if count(stripped):
        fail("stripping left %d tracks and vias" % count(stripped))
    stripped_file = ed.save_copy("stripped.kicad_pcb")
    base = kr.drc(stripped_file, refill=True)
    result["unconnected_stripped"] = open_connections(stripped_file, base, fail)

    # 2. Route unrouted
    code, seconds, text = run_action("route_unrouted", ed.socket, router, python, out)
    routed = ed.copper()
    result["route_unrouted"] = {"exit": code, "seconds": seconds, "tracks_and_vias": count(routed)}
    if code not in (0, 2):
        fail("Route unrouted exited with %d: %s" % (code, text[-400:]))
        return result
    if not count(routed):
        fail("Route unrouted added no copper")
    routed_file = ed.save_copy("routed.kicad_pcb")
    after = kr.drc(routed_file, refill=True)
    new, drc_audit = kr.drc_comparison({"drc": after, "unrouted_baseline": base})
    routed_unconnected = open_connections(routed_file, after, fail)
    result["route_unrouted"].update(
        new_violations=None if new is None else len(new),
        drc_comparison=drc_audit,
        unconnected=routed_unconnected,
    )
    if new is None:
        fail("Route unrouted: incomplete KiCad DRC evidence: " + " ".join(drc_audit["reasons"]))
    elif new:
        fail("Route unrouted: %d new DRC violations" % len(new))
    # The same session through KiCad's own importer must give the same board: the plugin reads
    # the session itself (tools/session_copper.py) instead.
    ref = reference_board(os.path.join(out, "stripped.kicad_pcb"), os.path.join(out, "work_route_unrouted"),
                          os.path.join(out, "reference.kicad_pcb"))
    differ = differs_from(routed, ic.board_copper(ref))
    ref_unconnected = open_connections(ref, kr.drc(ref, refill=True), fail)
    result["route_unrouted"].update(nets_unlike_kicads_import=differ, unconnected_by_kicads_import=ref_unconnected)
    if differ:
        fail("Route unrouted: %d nets differ from KiCad's own import of the session: %s" % (len(differ), ", ".join(differ[:5])))
    if None not in (routed_unconnected, ref_unconnected) and routed_unconnected != ref_unconnected:
        fail("Route unrouted left %d unconnected; KiCad's own import of the same session leaves %d"
             % (routed_unconnected, ref_unconnected))
    ed.undo()
    result["route_unrouted"]["one_undo_restores"] = same_copper(ed.copper(), stripped)
    if not result["route_unrouted"]["one_undo_restores"]:
        fail("one undo after Route unrouted left %d tracks and vias, not the stripped board" % count(ed.copper()))
    ed.redo()
    if not same_copper(ed.copper(), routed):
        fail("redo did not bring the routed copper back")
        return result

    # 3. move a part, Re-route selected parts
    nets = ed.move_and_select(part, round(dx_mm * 1e6), round(dy_mm * 1e6))
    moved = ed.copper()
    if not same_copper(moved, routed):
        fail("moving %s changed the copper" % part)
    moved_file = ed.save_copy("moved.kicad_pcb")
    moved_drc = kr.drc(moved_file, os.path.join(out, "moved.drc.json"), refill=True, all_track_errors=True)
    moved_unconnected = open_connections(moved_file, moved_drc, fail)
    code, seconds, text = run_action("reroute_selected_parts", ed.socket, router, python, out)
    rerouted = ed.copper()
    step = {"part": part, "nets": nets, "exit": code, "seconds": seconds, "unconnected_moved": moved_unconnected,
            "tracks_and_vias": count(rerouted)}
    result["reroute_selected_parts"] = step
    if code not in (0, 2):
        fail("Re-route selected parts exited with %d: %s" % (code, text[-400:]))
        return result
    if max_seconds is not None and seconds > max_seconds:
        fail("Re-route selected parts took %.1f s, over %s s" % (seconds, max_seconds))
    rerouted_file = ed.save_copy("rerouted.kicad_pcb")
    after = kr.drc(rerouted_file, refill=True, all_track_errors=True)
    new, reroute_audit = kr.drc_comparison({"drc": after, "unrouted_baseline": moved_drc})
    rerouted_unconnected = open_connections(rerouted_file, after, fail)
    if new is None:
        step.update(new_violations=None, drc_comparison=reroute_audit, unconnected=rerouted_unconnected)
        fail("Re-route selected parts: incomplete KiCad DRC evidence: " + " ".join(reroute_audit["reasons"]))
    else:
        step.update(new_violations=len(new), drc_comparison=reroute_audit, unconnected=rerouted_unconnected)
        if new:
            fail("Re-route selected parts: %d new DRC violations" % len(new))
    if None not in (rerouted_unconnected, routed_unconnected) and rerouted_unconnected > routed_unconnected:
        fail("Re-route selected parts left %d unconnected; before the move there were %d"
             % (rerouted_unconnected, routed_unconnected))
    ref = reference_board(moved_file, os.path.join(out, "work_reroute_selected_parts"),
                          os.path.join(out, "reference_rerouted.kicad_pcb"))
    differ = differs_from(rerouted, ic.board_copper(ref))
    step["nets_unlike_kicads_import"] = differ
    if differ:
        fail("Re-route selected parts: %d nets differ from KiCad's own import of the session: %s"
             % (len(differ), ", ".join(differ[:5])))
    changed = sorted(n for n in set(moved) | set(rerouted) if n not in nets and moved.get(n) != rerouted.get(n))
    step["untouched_nets_changed"] = changed
    if changed:
        fail("nets without a pad on %s changed: %s" % (part, ", ".join(changed[:5])))
    if (same_copper(rerouted, moved) and None not in (moved_unconnected, routed_unconnected)
            and moved_unconnected > routed_unconnected):
        fail("Re-route selected parts changed nothing though the move broke connections")
    ed.undo()
    step["one_undo_restores"] = same_copper(ed.copper(), moved)
    if not step["one_undo_restores"]:
        fail("one undo after Re-route selected parts did not restore the moved board's copper")
    ed.redo()

    # 4. Explain unrouted changes nothing
    before = ed.copper()
    code, seconds, text = run_action("explain_unrouted", ed.socket, router, python, out)
    result["explain_unrouted"] = {"exit": code, "seconds": seconds, "changed_the_board": not same_copper(ed.copper(), before)}
    if code not in (0, 2):
        fail("Explain unrouted exited with %d: %s" % (code, text[-400:]))
    if result["explain_unrouted"]["changed_the_board"]:
        fail("Explain unrouted changed the board")
    return result


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("board")
    ap.add_argument("--router", required=True)
    ap.add_argument("--part", default="Q1")
    ap.add_argument("--dx", type=float, default=0.0)
    ap.add_argument("--dy", type=float, default=3.0)
    ap.add_argument("--out", default="ipc-headless-out")
    ap.add_argument("--json")
    ap.add_argument("--plugin-python", default=sys.executable)
    ap.add_argument("--max-seconds", type=float)
    try:
        args = ap.parse_args(argv)
    except SystemExit as e:
        return 64 if e.code else 0
    out = os.path.abspath(args.out)
    # --out is emptied first, so it must be a folder this check made (it leaves OUT_MARK in it),
    # or empty, and must not hold the board it checks.
    if kr_inside(args.board, out):
        print("--out %s holds the board %s: give a folder of its own" % (args.out, args.board), file=sys.stderr)
        return 64
    if os.path.isdir(out) and os.listdir(out) and not os.path.exists(os.path.join(out, OUT_MARK)):
        print("--out %s is not empty and was not made by this check: give an empty or new folder" % args.out,
              file=sys.stderr)
        return 64
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(os.path.join(out, "board"))
    open(os.path.join(out, OUT_MARK), "w").close()
    board = os.path.join(out, "board", os.path.basename(args.board))
    shutil.copyfile(args.board, board)
    kr.copy_project_rules(args.board, board)
    ed = Editor(board, out)
    try:
        try:
            version = ed.start()
        except Exception as e:
            print("KiCad's API server could not be reached: %s: %s" % (type(e).__name__, e), file=sys.stderr)
            return NO_SERVER
        result = check(ed, os.path.abspath(args.router), args.plugin_python, out, args.part, args.dx, args.dy,
                       args.max_seconds)
        result["kicad"] = version
    finally:
        ed.stop()
    text = json.dumps(result, indent=1)
    print(text)
    if args.json:
        with open(args.json, "w", encoding="utf-8") as f:
            f.write(text + "\n")
    for f in result["failures"]:
        print("FAIL: " + f, file=sys.stderr)
    return 1 if result["failures"] else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
