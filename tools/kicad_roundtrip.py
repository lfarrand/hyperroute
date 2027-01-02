#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""KiCad round-trip harness for HyperRoute (`hyperroute`) and the benchmark.

KiCad CLI checks the result. KiCad 10 can also supply its editor API through the plugin.

Sub-commands
  prepare BOARD OUTDIR        strip tracks/vias/zones, save <name>.kicad_pcb + export <name>.dsn
  import  BOARD SES OUT       import a Specctra session into BOARD and save as OUT
  drc     BOARD [REPORT] [--schematic-parity]
                              run kicad-cli DRC, print a JSON summary
  rescore RESULTS.json        recompute the scores of saved `run`/bench results from their boards
  off-board BOARD             list the pads that are on a net and not wholly inside the board outline,
                              and the connections KiCad counts with and without them (plan item 36)
  pads    BOARD               dump pad centres (nm, DSN axis convention) as JSON - ground truth for tests
  run     BOARD OUTDIR ROUTER [--keep-pours] [--schematic-parity] [--route-timeout S] [--erc-sheet-root DIR] [router args...]
                              prepare -> route -> import -> DRC, prints one JSON summary line.
                              HyperRoute refuses unsupported custom width, clearance, hole
                              clearance, layer restriction and differential gap limits before routing.
                              --keep-pours keeps copper pours, leaves their nets to them
                              (--skip-net) and refills zones before DRC. --route-timeout stops
                              the router after S seconds; a session it has already written
                              (some routers keep the best result so far) is still scored.

ROUTER is the hyperroute binary, a Freerouting .jar (run with $KR_JAVA, default `java`,
headless), a command template containing {dsn} and {ses} (and optionally {report}) for any
other DSN -> SES router, e.g. "/opt/fastroute -de {dsn} -do {ses}", or a template containing
{pcb} and {pcb_out} for a router that reads and writes .kicad_pcb files directly.

Never modifies BOARD: every output goes to OUTDIR / OUT.
"""
import codecs
from collections import Counter, defaultdict
from decimal import Decimal
from itertools import zip_longest
from pathlib import Path
from typing import Optional
from concurrent.futures import ThreadPoolExecutor, wait
import contextlib
import dataclasses
import hashlib
import json
import math
import os
import queue
import re
import shlex
import shutil
import signal
import subprocess
import sys
import threading
import time


TMP_KEEPOUT = "kr_tmp_keepout"


def same_file(a, b):
    """True if two paths name the same file, resolving symlinks and directory aliases."""
    if os.path.exists(a) and os.path.exists(b):
        return os.path.samefile(a, b)
    return os.path.normcase(os.path.realpath(a)) == os.path.normcase(os.path.realpath(b))


def _remove(path):
    try:
        os.remove(path)
    except FileNotFoundError:
        pass


_CHILDREN = set()  # pids of process groups run_tree has started and not yet reaped


def _signal_group(pgid, sig):
    """Send `sig` to the process group `pgid`. True if it was sent; False if nothing is left
    to signal.

    A group that is gone raises ProcessLookupError. macOS (and other BSDs) raise PermissionError
    in place of it for a group whose members have all exited and are not yet reaped: after
    run_tree's SIGTERM the child is reaped by run_tree, and its orphaned grandchild stays a
    zombie until the init process collects it. Both mean the tree is already dead. The cost of
    treating them alike: a group that still holds a live process this user may not signal is
    reported as gone too. run_tree starts every group itself, as this user, so such a process
    would have had to change its owner after it started."""
    try:
        os.killpg(pgid, sig)
        return True
    except (ProcessLookupError, PermissionError):
        return False


def _resume_windows_child(kernel, pid):
    """Popen closes the primary thread handle. Reopen it while the child is still suspended."""
    import ctypes
    from ctypes import wintypes as w

    class ThreadEntry(ctypes.Structure):
        _fields_ = [("size", w.DWORD), ("usage", w.DWORD), ("tid", w.DWORD),
                    ("pid", w.DWORD), ("base_priority", w.LONG), ("delta_priority", w.LONG),
                    ("flags", w.DWORD)]

    kernel.CreateToolhelp32Snapshot.restype = w.HANDLE
    kernel.OpenThread.restype = w.HANDLE
    snapshot = kernel.CreateToolhelp32Snapshot(0x4, 0)  # TH32CS_SNAPTHREAD
    if snapshot == w.HANDLE(-1).value:
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        entry = ThreadEntry()
        entry.size = ctypes.sizeof(entry)
        more = kernel.Thread32First(w.HANDLE(snapshot), ctypes.byref(entry))
        tid = None
        while more:
            if entry.pid == pid:
                if tid is not None:
                    raise OSError("suspended child has more than one thread")
                tid = entry.tid
            entry.size = ctypes.sizeof(entry)
            more = kernel.Thread32Next(w.HANDLE(snapshot), ctypes.byref(entry))
        error = ctypes.get_last_error()
        if error != 18:  # ERROR_NO_MORE_FILES
            raise ctypes.WinError(error)
        if tid is None:
            raise OSError("suspended child's primary thread disappeared")
        thread = kernel.OpenThread(0x0802, False, tid)  # QUERY_LIMITED_INFORMATION | SUSPEND_RESUME
        if not thread:
            raise ctypes.WinError(ctypes.get_last_error())
        try:
            # A thread ID can be reused between the snapshot and OpenThread.
            kernel.GetProcessIdOfThread.restype = w.DWORD
            if kernel.GetProcessIdOfThread(w.HANDLE(thread)) != pid:
                raise OSError("primary thread no longer belongs to the suspended child")
            if kernel.ResumeThread(w.HANDLE(thread)) == -1:
                raise ctypes.WinError(ctypes.get_last_error())
        finally:
            kernel.CloseHandle(w.HANDLE(thread))
    finally:
        kernel.CloseHandle(w.HANDLE(snapshot))


CREATE_NO_WINDOW = 0x08000000  # Windows CreateProcess flag: hidden console, no desktop window


@contextlib.contextmanager
def windows_job_process(cmd, **kwargs):
    """Keep a job handle even if the launcher exits while a descendant holds an output pipe."""
    import ctypes
    from ctypes import wintypes as w

    terminated = False

    def terminate():
        nonlocal terminated
        if terminated:
            return
        if not kernel.TerminateJobObject(job, 1):
            raise ctypes.WinError(ctypes.get_last_error())
        terminated = True

    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.CreateJobObjectW.restype = w.HANDLE
    job = w.HANDLE(kernel.CreateJobObjectW(None, None))
    if not job:
        raise ctypes.WinError(ctypes.get_last_error())

    try:
        # Assign before the first instruction. Assigning after a normal Popen can miss a
        # grandchild permanently, even if its launcher is still alive at timeout.
        flags = kwargs.pop("creationflags", 0) | subprocess.CREATE_NEW_PROCESS_GROUP
        flags |= CREATE_NO_WINDOW | 0x4  # CREATE_SUSPENDED
        assigned = False
        with subprocess.Popen(cmd, creationflags=flags, **kwargs) as proc:
            try:
                assigned = kernel.AssignProcessToJobObject(job, w.HANDLE(int(proc._handle)))
                if not assigned:
                    raise ctypes.WinError(ctypes.get_last_error())
                _resume_windows_child(kernel, proc.pid)
                yield proc, terminate
            except BaseException:
                # ResumeThread may already have let the launcher spawn descendants, even
                # if an interrupt prevented _resume_windows_child from returning.
                if assigned:
                    terminate()
                else:
                    proc.kill()
                # Popen.__exit__ only waits briefly when unwinding KeyboardInterrupt.
                proc.wait()
                raise
    finally:
        kernel.CloseHandle(job)


def popen_hidden(cmd, **kwargs):
    """subprocess.Popen without opening a console window on Windows. POSIX is unchanged."""
    if os.name == "nt":
        kwargs["creationflags"] = (kwargs.get("creationflags") or 0) | CREATE_NO_WINDOW
    return subprocess.Popen(cmd, **kwargs)


def _forward_stream(src, target, encoding, errors):
    """Drain an inherited stream even if the caller has no output handle."""
    raw = getattr(target, "buffer", None)
    decoder = codecs.getincrementaldecoder(encoding)(errors)
    read = getattr(src, "read1", src.read)
    with src:
        if target is not None:
            try:
                target.flush()
            except (ValueError, OSError):
                target = None
        while True:
            data = read(65536)
            if target is not None:
                try:
                    if raw is not None:
                        raw.write(data)
                        raw.flush()
                    else:
                        target.write(decoder.decode(data, final=not data))
                        target.flush()
                except (ValueError, OSError):
                    target = None
            if not data:
                return


def _write_input(pipe, data):
    try:
        with pipe:
            if data is not None:
                pipe.write(data)
    except BrokenPipeError:
        pass
    except OSError as exc:
        if exc.errno != 22:  # Windows also reports EINVAL when the reader exits.
            raise


def run_hidden(cmd, input=None, capture_output=False, timeout=None, check=False, **kwargs):
    """Run a command without a desktop window. Forward inherited output as it arrives."""
    if os.name != "nt":
        return subprocess.run(cmd, input=input, capture_output=capture_output, timeout=timeout, check=check, **kwargs)
    if capture_output:
        if kwargs.get("stdout") is not None or kwargs.get("stderr") is not None:
            raise ValueError("stdout and stderr arguments may not be used with capture_output.")
        kwargs.update(stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if input is not None:
        if kwargs.get("stdin") is not None:
            raise ValueError("stdin and input arguments may not both be used.")
        kwargs["stdin"] = subprocess.PIPE

    forward = {name for name in ("stdout", "stderr") if kwargs.get(name) is None}
    for name in forward:
        kwargs[name] = subprocess.PIPE
    if forward == {"stdout", "stderr"} and sys.stdout is sys.stderr:
        kwargs["stderr"] = subprocess.STDOUT
    with windows_job_process(cmd, **kwargs) as (proc, terminate), ThreadPoolExecutor(max_workers=3) as pool:
        deadline = None if timeout is None else time.monotonic() + timeout
        jobs = []
        captured = {}
        try:
            for name in ("stdout", "stderr"):
                stream = getattr(proc, name)
                if stream is None:
                    continue
                # Keep inherited bytes intact even when another pipe uses text mode.
                pipe = stream.detach() if proc.text_mode else stream
                setattr(proc, name, pipe)
                if name in forward:
                    target = getattr(sys, name)
                    encoding = proc.encoding or getattr(target, "encoding", None) or "utf-8"
                    jobs.append(pool.submit(_forward_stream, pipe, target, encoding, "replace"))
                else:
                    captured[name] = pool.submit(pipe.read)
                    jobs.append(captured[name])
            if proc.stdin is not None:
                jobs.append(pool.submit(_write_input, proc.stdin, input))
            proc.wait(timeout=timeout)
            if timeout is None and forward:
                # Inherited output must not keep a finished command alive indefinitely.
                terminate()
            remaining = None if deadline is None else max(0, deadline - time.monotonic())
            if jobs and wait(jobs, timeout=remaining).not_done:
                raise subprocess.TimeoutExpired(cmd, timeout)
            for job in jobs:
                job.result()
        except BaseException as exc:
            terminate()  # release pipe readers and writers before joining their threads
            if isinstance(exc, subprocess.TimeoutExpired):
                for name, job in captured.items():
                    setattr(exc, name, job.result())
            raise

        def output(name):
            if name not in captured:
                return None
            data = captured[name].result()
            if proc.text_mode:
                return data.decode(proc.encoding, proc.errors or "strict").replace("\r\n", "\n").replace("\r", "\n")
            return data

        done = subprocess.CompletedProcess(cmd, proc.returncode, output("stdout"), output("stderr"))
        if check:
            done.check_returncode()
        return done


def run_tree(cmd, timeout, grace=5.0, env=None, cwd=None):
    """Run cmd in its own process group; on timeout kill the whole tree (router included).

    On POSIX the group first gets SIGTERM and `grace` seconds to clean up (a nested run_tree in
    it kills its own group, see install_cleanup_handler), then SIGKILL.
    Returns (returncode, stdout, stderr), with returncode None on timeout.
    """
    kwargs = {"stdout": subprocess.PIPE, "stderr": subprocess.PIPE, "text": True}
    if env is not None:
        kwargs["env"] = env
    if cwd is not None:
        kwargs["cwd"] = cwd
    if os.name == "nt":
        with windows_job_process(cmd, **kwargs) as (proc, terminate):
            try:
                out, err = proc.communicate(timeout=timeout)
                return proc.returncode, out, err
            except subprocess.TimeoutExpired:
                terminate()
                out, err = proc.communicate()
                return None, out, err
    proc = subprocess.Popen(cmd, start_new_session=True, **kwargs)
    _CHILDREN.add(proc.pid)
    try:
        out, err = proc.communicate(timeout=timeout)
        return proc.returncode, out, err
    except subprocess.TimeoutExpired:
        if grace > 0:
            _signal_group(proc.pid, signal.SIGTERM)
            try:
                proc.wait(timeout=grace)
            except subprocess.TimeoutExpired:
                pass
        _signal_group(proc.pid, signal.SIGKILL)
        out, err = proc.communicate()
        return None, out, err
    finally:
        _CHILDREN.discard(proc.pid)


def install_cleanup_handler():
    """On SIGTERM (e.g. bench.py's whole-board timeout) or SIGINT (Ctrl-C), kill the process
    groups run_tree has started, which live in sessions of their own and would otherwise
    outlive this process."""
    if os.name == "nt":  # terminating the outer job also terminates its nested jobs
        return

    def handler(signum, frame):
        for pid in list(_CHILDREN):
            _signal_group(pid, signal.SIGKILL)
        os._exit(128 + signum)

    signal.signal(signal.SIGTERM, handler)
    signal.signal(signal.SIGINT, handler)


def copy_project_rules(board_path, dest_board_path):
    """Copy <board>.kicad_pro/.kicad_dru next to dest so KiCad applies the same rules to it."""
    src_stem = os.path.splitext(board_path)[0]
    dst_stem = os.path.splitext(dest_board_path)[0]
    for ext in (".kicad_pro", ".kicad_dru"):
        if same_file(src_stem + ext, dst_stem + ext):
            raise SystemExit("refusing to overwrite source rules: " + src_stem + ext)
        _remove(dst_stem + ext)
        if os.path.exists(src_stem + ext):
            shutil.copyfile(src_stem + ext, dst_stem + ext)


@dataclasses.dataclass(frozen=True)
class BoardReader:
    """One caller's choice of board reader. Each caller makes its own, so no choice outlives it.

    `no_swig` is True for the SWIG-free reader and False for `pcbnew`. None selects from the
    KR_NO_SWIG environment variable, and then from whether `pcbnew` can be imported. A function
    that gets no reader uses that automatic selection.
    """

    no_swig: Optional[bool] = None


def _pcbnew():
    """Use the open editor or the optional KiCad 10 plugin adapter."""
    if sys.modules.get("pcbnew") is not None:
        return sys.modules["pcbnew"]
    here = os.path.dirname(os.path.realpath(__file__))
    bridge = os.path.join(os.path.dirname(here), "kicad_plugin", "hyperroute_ipc")
    if os.path.isdir(bridge) and bridge not in sys.path:
        sys.path.append(bridge)
    import hr_legacy
    return hr_legacy.api()


def _noswig():
    here = os.path.dirname(os.path.abspath(__file__))
    if here not in sys.path:
        sys.path.insert(0, here)
    import kicad_noswig  # noqa: imported lazily
    return kicad_noswig


def no_swig_requested(reader=None):
    """Return the explicit backend choice, or None for automatic detection without a probe."""
    if reader is not None and reader.no_swig is not None:
        return reader.no_swig
    env = os.environ.get("KR_NO_SWIG", "").strip().lower()
    if env in ("1", "true", "yes", "on"):
        return True
    if env in ("0", "false", "no", "off"):
        return False
    return None


def use_no_swig(reader=None):
    """True when the SWIG-free (pure-Python + kicad-cli) backend should be used.

    Honours the caller's `BoardReader`, then `KR_NO_SWIG=1` (never importing `pcbnew`) or
    `KR_NO_SWIG=0` (forcing SWIG), and otherwise uses `pcbnew` when importable with automatic
    SWIG-free fallback when `pcbnew` is absent.
    """
    requested = no_swig_requested(reader)
    if requested is not None:
        return requested
    try:
        _pcbnew()
        return False
    except ImportError:
        return True


def strip_for_routing(pcbnew, board, keep_pours=False, keep_tracks=False):
    """Get a loaded board ready for DSN export; returns the nets of kept copper pours.

    Unless keep_tracks is set, remove tracks, vias, teardrops, board shapes on copper nets
    and old pour fills. Keep the outlines of requested pours. Rule areas that restrict neither tracks
    nor vias (e.g. placement areas) are deleted, because KiCad's DSN export writes every rule
    area as a routing keepout regardless of its "do not allow" flags. Copper pours are deleted,
    or with keep_pours kept and their nets returned so they can be left to the pour. Copper and
    mask graphics become temporary keepouts (see add_graphic_keepouts).
    """
    if not keep_tracks:
        for item in list(board.GetTracks()):
            board.Delete(item)
        for item in list(board.GetDrawings()):
            if (isinstance(item, pcbnew.PCB_SHAPE) and pcbnew.IsCopperLayer(item.GetLayer())
                    and item.GetNetname()):
                board.Delete(item)
    pour_nets = []
    for zone in list(board.Zones()):
        if zone.GetIsRuleArea():
            keep_pour_ko = keep_pours and zone.GetDoNotAllowZoneFills()
            if not (zone.GetDoNotAllowTracks() or zone.GetDoNotAllowVias() or keep_pour_ko):
                board.Delete(zone)
        elif zone.IsTeardropArea():
            if not keep_tracks:
                board.Delete(zone)
        elif keep_pours and zone.GetNetname():
            if not keep_tracks:
                zone.UnFill()
            if zone.GetNetname() not in pour_nets:
                pour_nets.append(zone.GetNetname())
        else:
            board.Delete(zone)
    add_graphic_keepouts(pcbnew, board)
    return pour_nets


def _land_covers_hole(pcbnew, pad, layers, margin_nm):
    """True if the land on every copper layer reaches at least margin_nm past the pad's hole."""
    drill = pad.GetDrillSize()
    for layer in layers:
        if not pad.CanFlashLayer(layer) or pad.GetShape(layer) not in (
                pcbnew.PAD_SHAPE_CIRCLE, pcbnew.PAD_SHAPE_RECTANGLE, pcbnew.PAD_SHAPE_OVAL,
                pcbnew.PAD_SHAPE_ROUNDRECT):
            return False
        size, offset = pad.GetSize(layer), pad.GetOffset(layer)
        ring = min(size.x - drill.x, size.y - drill.y) / 2 - math.hypot(offset.x, offset.y)
        if ring < margin_nm:
            return False
    return True


def _pad_local_clearance_nm(pad):
    """Pad clearance override in nm, inheriting from its parent footprint when unset."""
    clr = pad.GetLocalClearance()
    if clr is not None and clr > 0:
        return clr
    parent = pad.GetParentFootprint() if hasattr(pad, "GetParentFootprint") else None
    if parent is None and hasattr(pad, "GetParent"):
        parent = pad.GetParent()
    if parent is not None and hasattr(parent, "GetLocalClearance"):
        fp_clr = parent.GetLocalClearance()
        if fp_clr is not None and fp_clr > 0:
            return fp_clr
    return 0


def _custom_pad_outlines(pcbnew, pad, layers, point):
    """KiCad 10 exports the convex hull. Carry the placed copper, including the anchor, instead."""
    for index, layer in enumerate(layers):
        if pad.GetShape(layer) != pcbnew.PAD_SHAPE_CUSTOM or not pad.CanFlashLayer(layer):
            continue
        poly = pad.GetEffectivePolygon(layer)
        if poly.OutlineCount() != 1 or poly.HoleCount(0):
            raise ValueError(f"Custom pad {pad.m_Uuid.AsString()} needs one solid outline")
        ring = poly.Outline(0)
        pts = [ring.CPoint(i) for i in range(ring.PointCount())]
        turns = [(b.x - a.x) * (c.y - b.y) - (b.y - a.y) * (c.x - b.x)
                 for a, b, c in zip(pts[-2:] + pts, pts[-1:] + pts, pts)]
        if min(turns) < 0 < max(turns):
            ref = pad.GetParentFootprint().GetReference().replace('"', "''").encode().hex()
            pin = pad.GetNumber().replace('"', "''").encode().hex()
            coords = " ".join(map(point, pts))
            yield (f'    (constant HR_OUTLINE_V1_{pad.m_Uuid.AsString()}_{index} '
                   f'"({ref} {pin} {point(pad.GetPosition())} (polygon {index} 0 {coords}))")')


def pad_clearance_constants(pcbnew, board, hole_clearance_um=0.0):
    """Standard Specctra parser constants for physical pad, hole, and concave copper records.

    KiCad's DSN has the land of a pad but not its hole. A pad without a local floor therefore
    gets a record of its hole only, with the hole clearance as the floor, when copper that is
    legal against the land can be too close to the hole (plan item 231). hole_clearance_um is
    the project's hole clearance with its custom rules; the board's own setting also counts.
    A pad without its own local clearance inherits the local clearance of its footprint
    (plan item 235).

    Payload coordinates are in KiCad's DSN units (um, y up). The net is UTF-8 hex so even
    spaces and quotes survive the outer DSN string. Layer ordinals follow the copper stack.
    Keep the actual hole of an NPTH or slotted pad even when it has no flashed copper.
    """
    def um(nm):
        return format(nm / 1000, ".3f").rstrip("0").rstrip(".")

    def point(v):
        return um(v.x) + " " + um(-v.y)

    layers = list(board.GetEnabledLayers().CuStack())
    ds = board.GetDesignSettings()
    hole_floor = max(ds.m_HoleClearance, int(round(hole_clearance_um * 1000)))
    hole_margin = hole_floor - _copper_floor(ds)
    records = []
    for pad in board.GetPads():
        if hasattr(pad, "CanFlashLayer") and pad.GetNumber() and pad.GetNetname():
            records.extend(_custom_pad_outlines(pcbnew, pad, layers, point))
        local = _pad_local_clearance_nm(pad)
        floor = local
        hole_only = local <= 0
        # KiCad treats the milled wall of an NPTH slot as a board edge. A round
        # drill in an oval land is still a round hole.
        drill = pad.GetDrillSize() if pad.HasHole() and pad.GetAttribute() == pcbnew.PAD_ATTRIB_NPTH else None
        if drill is not None and drill.x != drill.y:
            floor = max(floor, hole_floor, ds.m_CopperEdgeClearance)
            if floor <= 0:
                continue
        elif hole_only:
            if hole_floor <= 0 or not pad.HasHole() or _land_covers_hole(pcbnew, pad, layers, hole_margin):
                continue
            floor = hole_floor
        shapes = []
        for index, layer in enumerate([] if hole_only else layers):
            # A same-net route can flash a previously unused PTH land. Reserve the
            # possible land for foreign copper without changing KiCad's padstack.
            if not pad.CanFlashLayer(layer):
                continue
            if pad.GetShape(layer) == pcbnew.PAD_SHAPE_CIRCLE:
                shapes.append("(circle %d %s %s)" % (index, um(pad.GetSize(layer).x), point(pad.ShapePos(layer))))
                continue
            poly = pcbnew.SHAPE_POLY_SET()
            pad.TransformShapeToPolygon(poly, layer, 0, OFF_BOARD_ARC_NM, pcbnew.ERROR_OUTSIDE)
            if any(poly.HoleCount(i) for i in range(poly.OutlineCount())):
                poly.Fracture()
            for i in range(poly.OutlineCount()):
                ring = poly.Outline(i)
                coords = " ".join(point(ring.CPoint(j)) for j in range(ring.PointCount()))
                shapes.append("(polygon %d 0 %s)" % (index, coords))
        if pad.HasHole():
            hole = pad.GetEffectiveHoleShape()
            seg = hole.GetSeg()
            shapes.append("(path hole %s %s %s)" % (um(hole.GetWidth()), point(seg.A), point(seg.B)))
        if shapes:
            # ExportSpecctraDSN writes a double quote inside a net name as two apostrophes.
            net = pad.GetNetname().replace('"', "''").encode("utf-8").hex() or "-"
            # Keep the local rule on the land when the slot wall needs more clearance.
            if not hole_only and floor > local and len(shapes) > 1:
                records.append('    (constant HR_PAD_V1_%s:land "(%s %s %s)")' %
                               (pad.m_Uuid.AsString(), um(local), net, " ".join(shapes[:-1])))
                shapes = shapes[-1:]
            records.append('    (constant HR_PAD_V1_%s "(%s %s %s)")' %
                           (pad.m_Uuid.AsString(), um(floor), net, " ".join(shapes)))
    return sorted(records)


def _project_hole_clearance_um(board_path):
    """The --hole-clearance-um value of the board's project, or 0 when it has none."""
    # Export also serves other routers and board inspection. Check support at routing time.
    args = project_rules(board_path, for_routing=False)
    return float(args[args.index("--hole-clearance-um") + 1]) if "--hole-clearance-um" in args else 0.0


def fit_hole_keepouts(dsn_text, hole_clearance_nm, class_clearance_nm):
    """Give the circles that ExportSpecctraDSN writes around holes without a copper ring the size of
    `kicad_noswig.hole_keepout_nm`. Such a circle is the only image keepout without a name that is
    a circle. Its diameter is the drill and the hole clearance on each side."""
    def fit(m):
        drill_nm = round(float(m[2]) * 1000) - 2 * hole_clearance_nm
        size = _noswig().hole_keepout_nm(drill_nm, hole_clearance_nm, class_clearance_nm)
        return m[1] + "%.12g" % (size / 1000) + m[3] if size > 0 else ""

    return re.sub(r'(?m)^([ \t]*\(keepout "" \(circle (?:"[^"\n]*"|[^\s()"]+) )([0-9.eE+-]+)((?: [0-9.eE+-]+){0,2}\)\)\n)',
                  fit, dsn_text)


def track_arcs_to_chords(pcbnew, board):
    """Replace each track arc of `board` with the chords that the reader without SWIG writes.
    KiCad writes an arc to the DSN as one straight line, and a new track can then cross the arc."""
    arc_points = _noswig()._arc_points_nm
    for arc in [t for t in board.GetTracks() if t.Type() == pcbnew.PCB_ARC_T]:
        points = arc_points(*((p.x, p.y) for p in (arc.GetStart(), arc.GetMid(), arc.GetEnd())))
        for start, end in zip(points, points[1:]):
            track = pcbnew.PCB_TRACK(board)
            track.SetStart(pcbnew.VECTOR2I(*start))
            track.SetEnd(pcbnew.VECTOR2I(*end))
            track.SetWidth(arc.GetWidth())
            track.SetLayer(arc.GetLayer())
            track.SetNet(arc.GetNet())
            track.SetLocked(arc.IsLocked())
            board.Add(track)
        board.Delete(arc)


def export_dsn(pcbnew, board, dsn, hole_clearance_um=0.0):
    """Export a DSN with partial rule areas (tracks only, or vias only) written as
    wire_keepout/via_keepout and graphic keepouts written with real polygon outlines and
    mask-clearance rules instead of KiCad's unnamed blanket keepouts. Removes those rule areas
    and the track arcs from `board`, so save any copy that should keep them first."""
    partial = partial_rule_area_keepouts(pcbnew, board)
    graphics = graphic_keepout_dsn_lines(pcbnew, board)
    track_arcs_to_chords(pcbnew, board)
    # KiCad already disambiguates repeated references. Supply names for empty ones so the
    # user can identify them, and restore them even if the exporter fails.
    footprints = list(board.GetFootprints())
    refs = [fp.GetReference() or ("" if fp.GetPadCount() else None) for fp in footprints]
    renamed = []
    try:
        if "" in refs:
            for fp, ref, name in zip(footprints, refs, _noswig().dsn_references(refs)):
                if ref == "":
                    renamed.append(fp)
                    fp.SetReference(name)
        pad_floors = pad_clearance_constants(pcbnew, board, hole_clearance_um)
        if not pcbnew.ExportSpecctraDSN(board, dsn):
            raise SystemExit("ExportSpecctraDSN failed")
    finally:
        for fp in renamed:
            fp.SetReference("")
    extra = partial + graphics
    ds = board.GetDesignSettings()
    with open(dsn, encoding="utf-8") as f:
        raw = f.read()
    text = fit_hole_keepouts(raw, ds.m_HoleClearance, ds.GetSmallestClearanceValue())
    if extra or pad_floors or text != raw:
        if pad_floors:
            # Match a section line, never a substring of the design's filename.
            text, count = re.subn(r"(?m)^([ \t]*\(parser[ \t]*)$", lambda m: m[1] + "\n" + "\n".join(pad_floors),
                                  text, count=1)
            if count != 1:
                raise ValueError("KiCad DSN has no parser section for pad clearances")
        with open(dsn, "w", encoding="utf-8") as f:
            f.write(inject_structure(text, extra))


@contextlib.contextmanager
def seeded_uuids(pcbnew, *paths):
    """KiCad gives each new item a random UUID. Seed it from the bytes of the input files, so that the
    same inputs give the same board bytes. Keep UUIDs as evidence. Restore random UUIDs at the end."""
    seed = hashlib.sha256("".join(str(file_sha256(p)) for p in paths).encode()).digest()
    pcbnew.KIID.SeedGenerator(int.from_bytes(seed[:4], "big"))
    try:
        yield
    finally:
        pcbnew.KIID.SeedGenerator(int.from_bytes(os.urandom(4), "big"))


def normalize_board_kicad(path, expected_version="10.0.9"):
    """Load and re-save a board through KiCad so legacy boards match the target format."""
    import tempfile
    pcbnew = _pcbnew()
    if pcbnew.GetBuildVersion().split("-")[0] != expected_version:
        raise ValueError(f"Use KiCad {expected_version}")
    with tempfile.TemporaryDirectory() as tmp, seeded_uuids(pcbnew, str(path)):
        dest = os.path.join(tmp, "copy.kicad_pcb")
        if not pcbnew.SaveBoard(dest, pcbnew.LoadBoard(str(path))):
            raise ValueError("KiCad cannot save the board")
        with open(dest, "r", encoding="utf-8") as f:
            return f.read()


def prepare(board_path, outdir, keep_pours=False, reader=None):
    if use_no_swig(reader):
        return _noswig().prepare(board_path, outdir, keep_pours=keep_pours,
                                 same_file_fn=same_file, copy_rules_fn=copy_project_rules,
                                 hole_clearance_um=_project_hole_clearance_um(board_path))
    pcbnew = _pcbnew()
    os.makedirs(outdir, exist_ok=True)
    name = os.path.splitext(os.path.basename(board_path))[0]
    with seeded_uuids(pcbnew, board_path):  # for the temporary keepouts and items without a UUID
        board = pcbnew.LoadBoard(board_path)
        # KiCad saves footprints in the order of their UUIDs. For equal UUIDs, it uses the memory address.
        used = set()
        for footprint in board.GetFootprints():
            while footprint.m_Uuid.AsString() in used:
                footprint.ResetUuid()
            used.add(footprint.m_Uuid.AsString())
        pour_nets = strip_for_routing(pcbnew, board, keep_pours=keep_pours)
    stripped = os.path.join(outdir, name + ".kicad_pcb")
    dsn = os.path.join(outdir, name + ".dsn")
    for out in (stripped, dsn):
        if same_file(out, board_path):
            raise SystemExit("refusing to overwrite the input board")
    # The stripped board keeps every rule area for DRC; the DSN gets the partial ones (tracks
    # only, or vias only) as wire_keepout/via_keepout instead of KiCad's blanket keepout.
    if not pcbnew.SaveBoard(stripped, board):
        raise SystemExit("SaveBoard failed")
    export_dsn(pcbnew, board, dsn, _project_hole_clearance_um(board_path))
    # Bring the project's design rules along so DRC judges with the right settings.
    copy_project_rules(board_path, stripped)
    if keep_pours:
        return stripped, dsn, pour_nets
    return stripped, dsn


def export_for_routing(board_path, dsn, keep_pours=True, reader=None):
    """Export a DSN for routing the saved board at board_path as it stands: existing tracks
    stay (the router keeps them), pours are kept if keep_pours, graphics become keepouts.
    Works on a copy loaded from disk; board_path isn't touched. Returns the pour nets."""
    if use_no_swig(reader):
        return _noswig().export_for_routing(board_path, dsn, keep_pours=keep_pours, same_file_fn=same_file,
                                            hole_clearance_um=_project_hole_clearance_um(board_path))
    pcbnew = _pcbnew()
    if same_file(dsn, board_path):
        raise SystemExit("refusing to overwrite the input board")
    board = pcbnew.LoadBoard(board_path)
    pour_nets = strip_for_routing(pcbnew, board, keep_pours=keep_pours, keep_tracks=True)
    export_dsn(pcbnew, board, dsn, _project_hole_clearance_um(board_path))
    return pour_nets


# The IPC-4761 protection modes of a via, and the board setting that each one can take.
VIA_PROTECTION = (("FrontTenting", "m_TentViasFront"), ("BackTenting", "m_TentViasBack"),
                  ("FrontCovering", "m_CoverViasFront"), ("BackCovering", "m_CoverViasBack"),
                  ("FrontPlugging", "m_PlugViasFront"), ("BackPlugging", "m_PlugViasBack"),
                  ("Capping", "m_CapVias"), ("Filling", "m_FillVias"))


def import_session(pcbnew, board, ses):
    """Import a Specctra session. KiCad replaces every unlocked via and drops its protection type,
    so give the type back to the via at the same net, place and layers. Report each other loss.
    Returns False if KiCad refuses the session."""
    def vias():
        return [t for t in board.GetTracks() if t.Type() == pcbnew.PCB_VIA_T]

    def key(via):
        return via.GetNetname(), via.TopLayer(), via.BottomLayer()

    before = []
    for via in vias():
        modes = [getattr(via, f"Get{name}Mode")() for name, _ in VIA_PROTECTION]
        if any(modes):  # 0 = from board, 1 = yes, 2 = no
            before.append((key(via), via.GetPosition().x, via.GetPosition().y, modes))
    if not pcbnew.ImportSpecctraSES(board, ses):
        return False
    if not before:
        return True
    after = {}
    for via in vias():
        after.setdefault(key(via), []).append(via)
    design = board.GetDesignSettings()
    lost = []
    for place, x, y, modes in before:
        via = next((v for v in after.get(place, ())
                    if abs(v.GetPosition().x - x) <= 1000 and abs(v.GetPosition().y - y) <= 1000), None)
        if via is not None:
            for (name, _), mode in zip(VIA_PROTECTION, modes):
                getattr(via, f"Set{name}Mode")(mode)
        elif any(mode and (mode == 1) != bool(getattr(design, field))
                 for (_, field), mode in zip(VIA_PROTECTION, modes)):
            lost.append((place[0], x, y))
    _noswig().warn_lost_vias(lost)
    return True


def apply_session(pcbnew, board, ses, refill=True):
    """Import a Specctra session into `board` (which may be the board open in the editor),
    drop any temporary keepouts, and refill the copper pours."""
    if not import_session(pcbnew, board, ses):
        raise RuntimeError("ImportSpecctraSES failed")
    for zone in list(board.Zones()):
        if _temporary_graphic_zone(zone):
            board.Delete(zone)
    if refill:
        pcbnew.ZONE_FILLER(board).Fill(board.Zones())


def parse_progress(line):
    """The JSON object of a `--progress` line from hyperroute, or None for other lines."""
    line = line.strip()
    if not line.startswith('{"progress":'):
        return None
    try:
        return json.loads(line)
    except ValueError:
        return None


def run_router(cmd, on_progress=None, tick=None, poll_s=0.1):
    """Run a router command line. Each `--progress` line of its stderr goes to on_progress(dict);
    the other lines are returned. Returns (exit code, stderr text).

    Without `tick` the call just reads until the router ends. With it, stderr is read on a
    thread and tick() is called about every poll_s seconds while the router runs, so a caller
    with a window can keep it alive and see a Cancel between two progress lines."""
    # UTF-8 whatever the locale (net names are UTF-8); a bad byte is replaced, never raised.
    proc = popen_hidden(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, encoding="utf-8",
                        errors="replace")
    lines = []

    def take(line):
        p = parse_progress(line)
        if p is None:
            lines.append(line)
        elif on_progress:
            on_progress(p)

    if tick is None:
        with proc.stderr:
            for line in proc.stderr:
                take(line)
        return proc.wait(), "".join(lines)
    pending = queue.Queue()

    def read():
        try:
            for line in proc.stderr:
                pending.put(line)
        finally:  # the end marker even if reading fails, or the loop below would wait for ever
            pending.put(None)

    reader = threading.Thread(target=read, daemon=True)
    reader.start()
    ended = False
    try:
        while not ended:
            try:
                line = pending.get(timeout=poll_s) if poll_s > 0 else pending.get()
                while True:
                    if line is None:
                        ended = True
                        break
                    take(line)
                    line = pending.get_nowait()
            except queue.Empty:
                pass
            tick()
    except BaseException:  # a listener failed: do not leave the router running behind it
        proc.kill()
        reader.join()
        proc.stderr.close()
        proc.wait()
        raise
    reader.join()
    proc.stderr.close()
    return proc.wait(), "".join(lines)


def route_live(board, board_path, router, workdir, router_args=(), keep_pours=True, on_progress=None,
               cancel_file=None):
    """Route the board open in the editor: export from its saved file, run the router, and
    import the result into `board` itself. on_progress(dict) gets each progress line; creating
    cancel_file stops the router early (keeping what it has routed). Returns (exit code,
    router report dict or None, stderr text). The report gains "rule_notes": the project's
    custom rules that could not be passed to the router (KiCad's DRC still checks them)."""
    if no_swig_requested():
        raise RuntimeError("route_live requires pcbnew to change the open board. Use the file-based harness instead.")
    pcbnew = _pcbnew()
    os.makedirs(workdir, exist_ok=True)
    name = os.path.splitext(os.path.basename(board_path))[0]
    dsn = os.path.join(workdir, name + ".dsn")
    ses = os.path.join(workdir, name + ".ses")
    report = os.path.join(workdir, name + ".route.json")
    for stale in (dsn, ses, report):
        _remove(stale)
    pour_nets = export_for_routing(board_path, dsn, keep_pours=keep_pours)
    skip = [arg for net in pour_nets for arg in ("--skip-net", net)]
    rule_notes = []
    _, cmd = router_command(router, dsn, ses, report, project_rules(board_path, rule_notes) + skip,
                            list(router_args) + ["--progress"])
    if cancel_file:
        cmd += ["--cancel-file", cancel_file]
    code, err = run_router(cmd, on_progress)
    if code not in (0, 2) or not os.path.exists(ses):
        return code, None, err
    apply_session(pcbnew, board, ses, refill=True)
    with open(report) as f:
        rep = json.load(f)
    rep["rule_notes"] = rule_notes  # custom rules the router could not take on
    return code, rep, err


EXE = "hyperroute.exe" if os.name == "nt" else "hyperroute"


def find_router(here, env=None, which=shutil.which):
    """The hyperroute binary for a plugin whose folder is `here`: $HYPERROUTE, then bin/ in
    that folder, then a build/ folder in a source checkout, then the PATH. None if it can't be
    found."""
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
    off = report.get("off_board_pads") or []
    if off or report.get("connections_off_board"):
        # Plan item 36: a count that left something out always says so, and names the pads.
        lines.append("Not counted: %d connections to %d pads off the board (not wholly inside the outline): %s%s."
                     % (report.get("connections_off_board", 0), len(off), ", ".join(p["pad"] for p in off[:12]),
                        ", ... and %d more" % (len(off) - 12) if len(off) > 12 else ""))
    details = report.get("unrouted_details", [])
    if details:
        lines.append("")
        lines.append("Not routed:")
        for d in details[:15]:
            reasons = "; ".join(d.get("reasons", [])) or "see the report"
            lines.append("  %s (%d missing): %s" % (d["net"], d["missing"], reasons))
        if len(details) > 15:
            lines.append("  ... and %d more nets" % (len(details) - 15))
    lost = report.get("pins_not_found", [])
    if lost:
        # The counts above are of the pads the router was given: these connections are not in them.
        lines.append("")
        lines.append("Not attempted, %d more connection%s: the board file names %s no part has:" % (
            report.get("connections_not_attempted", 0), "" if report.get("connections_not_attempted", 0) == 1 else "s",
            "a pin" if len(lost) == 1 else "pins"))
        lines.extend("  %s: pin %s" % (p.get("net", ""), p.get("pin", "")) for p in lost[:15])
        if len(lost) > 15:
            lines.append("  ... and %d more pins" % (len(lost) - 15))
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


def explain_rows(report):
    """(rows, the pad name of each row) from a router report made with --explain-unrouted. A
    row is (net, pad, kind, blockers, where, stage): the nets in the way with their cells,
    the pad's place in mm as KiCad shows it (y down), and the stage that lost it. A net left
    unrouted without a pad-level entry still gets a row."""
    rows, pads = [], []
    for d in report.get("unrouted_details", []):
        entries = d.get("explain") or [{}]
        for e in entries:
            blockers = ", ".join(
                "%s (%d%s)" % (b["net"], b.get("cells", 0),
                               "; %d of its own" % b["reverse_cells"] if b.get("reverse_cells") else "")
                for b in e.get("blockers", []))
            where = "%.3f, %.3f" % (e["x_mm"], -e["y_mm"]) if "x_mm" in e and "y_mm" in e else ""
            rows.append((d["net"], e.get("pad", ""), e.get("kind", ""), blockers, where,
                         e.get("stage", "") or "; ".join(d.get("reasons", []))))
            pads.append(e.get("pad", ""))
    return rows, pads


class QuotedAtom(str):
    """An atom that has quotes in the file: "42" is a name, and 42 is a number."""
    quoted = True


def sexpr_parse(text):
    """Parse KiCad s-expression text into nested lists of strings. A quoted string becomes a
    QuotedAtom without its quotes; comments (# to end of line, outside quotes) are skipped."""
    tokens = re.findall(r'"(?:[^"\\]|\\.)*"|[()]|#[^\n]*|[^\s()"]+', text)
    stack, cur = [], []
    for t in tokens:
        if t.startswith("#"):
            continue
        if t == "(":
            stack.append(cur)
            cur = []
        elif t == ")":
            if not stack:
                raise ValueError("unbalanced ')'")
            done, cur = cur, stack.pop()
            cur.append(done)
        else:
            cur.append(QuotedAtom(t[1:-1].replace('\\"', '"')) if t.startswith('"') else t)
    if stack:
        raise ValueError("unbalanced '('")
    return cur


# Custom-rule constraints that don't shape copper routing (placement, silkscreen, mask, text,
# assertions): leaving them to KiCad's DRC needs no note. Every other untranslated kind does.
DRU_NOT_ROUTING = {"courtyard_clearance", "silk_clearance", "text_height", "text_thickness", "assertion",
                   "solder_mask_expansion", "solder_paste_abs_margin", "solder_paste_rel_margin", "bridged_mask"}

_DRU_UNITS = {"mm": 1000.0, "um": 1.0, "mil": 25.4, "mils": 25.4, "in": 25400.0, "inch": 25400.0, "cm": 10000.0}


def dru_length_um(text):
    """'0.5mm', '20mil', '2' (mm) -> micrometres; None if unreadable."""
    m = re.fullmatch(r"\s*([-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?)\s*([a-zA-Z]*)\s*", text)
    if not m:
        return None
    unit = m.group(2).lower() or "mm"
    return float(m.group(1)) * _DRU_UNITS[unit] if unit in _DRU_UNITS else None


# Selectors a custom-rule condition term can name: A./B. NetClass or NetName equality, and
# hasNetclass('X') (KiCad 8+; a net can belong to several classes).
_SELECTOR = re.compile(r"""^!?\s*[AB]\.(?:(NetClass|NetName)\s*==\s*'([^']*)'|hasNetclass\(\s*'([^']*)'\s*\))$""")


def _split_top(expr, op):
    """Split `expr` on `op` ('||' or '&&') outside parentheses and quotes."""
    parts, depth, quote, start, i = [], 0, False, 0, 0
    while i < len(expr):
        c = expr[i]
        if c == "'":
            quote = not quote
        elif not quote and c == "(":
            depth += 1
        elif not quote and c == ")":
            depth -= 1
        elif not quote and depth == 0 and expr.startswith(op, i):
            parts.append(expr[start:i])
            start = i + len(op)
            i += len(op)
            continue
        i += 1
    parts.append(expr[start:])
    return parts


def _strip_parens(t):
    """Remove parentheses enclosing the whole of `t`."""
    t = t.strip()
    while t.startswith("(") and t.endswith(")"):
        depth, quote = 0, False
        for i, c in enumerate(t):
            if c == "'":
                quote = not quote
            elif not quote and c == "(":
                depth += 1
            elif not quote and c == ")":
                depth -= 1
                if depth == 0 and i != len(t) - 1:
                    return t  # the first group closes early: "(a) && (b)"
        t = t[1:-1].strip()
    return t


def _condition_targets(cond):
    """Find one positive net or class restriction per alternative. A parenthesized
    union in a conjunction works only if every member names a target."""
    targets = []
    for alt in _split_top(_strip_parens(cond), "||"):
        terms = [_strip_parens(t) for t in _split_top(_strip_parens(alt), "&&")]
        # Keep the existing single selector when one is available.
        for term in sorted(terms, key=lambda t: "||" in t):
            group = []
            for part in _split_top(term, "||"):
                selector = _strip_parens(part)
                m = _SELECTOR.match(selector)
                if not m or selector.startswith("!"):
                    break
                if m.group(1) == "NetName":
                    group.append(("net", m.group(2)))
                else:
                    group.append(("class", m.group(2) if m.group(2) is not None else m.group(3)))
            else:
                targets.extend(group)
                break
        else:
            return None
    return targets


def _plated_to_track(cond):
    """A plated object (optionally also an NPTH) opposite a track, in either order."""
    terms = [_strip_parens(t) for t in _split_top(_strip_parens(cond), "&&")]
    if len(terms) != 2:
        return False
    for track, holes in (terms, terms[::-1]):
        match = re.fullmatch(r"([AB])\.Type\s*==\s*'(?i:track)'", track)
        if match:
            other = "B" if match[1] == "A" else "A"
            parts = {_strip_parens(t) for t in _split_top(holes, "||")}
            return (other + ".isPlated()" in parts and
                    all(t == other + ".isPlated()" or
                        re.fullmatch(other + r"\.Pad_Type\s*==\s*'NPTH, mechanical'", t) for t in parts))
    return False


def _is_different_nets_condition(cond):
    """Return True when cond is only a different-net check (A.Net != B.Net or A.NetName != B.NetName)."""
    def _strip_outer(text):
        while text.startswith("(") and text.endswith(")"):
            inner = text[1:-1].strip()
            depth = 0
            balanced = True
            for ch in inner:
                if ch == "(":
                    depth += 1
                elif ch == ")":
                    depth -= 1
                    if depth < 0:
                        balanced = False
                        break
            if balanced and depth == 0:
                text = inner
            else:
                break
        return text
    s = _strip_outer(cond.strip())
    negated = False
    if s.startswith("!"):
        negated = True
        s = _strip_outer(s[1:].strip())
    op = "==" if negated else "!="
    m = re.fullmatch(
        r"([ab]\.(?:netname|net))\s*" + re.escape(op) + r"\s*([ab]\.(?:netname|net))",
        s, re.IGNORECASE,
    )
    if not m:
        return False
    lhs, rhs = m.group(1).lower(), m.group(2).lower()
    return (lhs, rhs) in (
        ("a.net", "b.net"), ("b.net", "a.net"),
        ("a.netname", "b.netname"), ("b.netname", "a.netname"),
    )


class UnsupportedDsnRule(ValueError):
    """HyperRoute cannot enforce a project constraint through its DSN options."""


def _unsupported_dsn_limit(con, conditions, value):
    """Reject limits that would disappear even if we could translate the first minimum."""
    kind = con[1]
    if kind == "disallow":
        for item in con[2:]:
            if item in ("track", "via", "through_via", "blind_via", "buried_via", "micro_via", "hole"):
                return "disallow " + item
    if kind not in ("clearance", "hole_clearance", "track_width", "diff_pair_gap"):
        return None
    bounds = [v for v in con[2:] if isinstance(v, list) and v and v[0] in ("min", "max")]
    if not bounds:  # An opt value alone is a preference.
        return None
    if len(conditions) > 1:
        return kind + " with multiple conditions"
    if any(v[0] == "max" for v in bounds):
        return kind + " maximum"
    if (kind == "diff_pair_gap" or len(bounds) != 1 or len(bounds[0]) != 2
            or value is None or not math.isfinite(value)):
        return kind + " minimum"
    return None


def custom_rule_floors(dru_path, *, surface_board=None, for_routing=False):
    """Router options for the KiCad custom rules (.kicad_dru) the DSN can't carry, and notes on
    the rules left out. Translated, as floors that only ever tighten the routing:
      * clearance and track_width minimums whose condition selects a net class or net (in every
        || alternative) -> --class-/--net-clearance-um and --class-/--net-width-um;
      * selected creepage minimums -> conservative clearance floors, with a note for KiCad;
      * plated-to-track clearance and hole clearance, and unconditional board minimums -> board-wide
        options (largest wins).
    A minimum restricted to some layers applies on all of them. This cannot enforce a maximum.
    Corpus inspection needs the available floors even when routing must refuse the board."""
    required = [] if surface_board is None else ["--route-surface", "--pcb-in", surface_board]
    try:
        with open(dru_path, encoding="utf-8") as f:
            tree = sexpr_parse(f.read())
    except FileNotFoundError:
        return required, []
    except OSError as e:
        if for_routing:
            raise UnsupportedDsnRule(f"Cannot read {os.path.basename(dru_path)}: {e}") from e
        if surface_board is not None:
            raise
        return required, []
    except (ValueError, IndexError) as e:
        if for_routing:
            raise UnsupportedDsnRule(f"Cannot parse {os.path.basename(dru_path)}: {e}") from e
        if surface_board is not None:
            raise
        return [], ["%s: can't read the custom rules (%s); none applied" % (os.path.basename(dru_path), e)]
    floors = {}   # (option, name) -> um
    board = {}    # option -> um
    notes = []
    refused = defaultdict(list)
    for rule in tree:
        if not isinstance(rule, list) or not rule or rule[0] != "rule":
            continue
        name = rule[1] if len(rule) > 1 and isinstance(rule[1], str) else "?"
        if any(isinstance(c, list) and len(c) > 1 and c[0] == "severity" and c[1] == "ignore" for c in rule):
            continue  # KiCad doesn't check it, so neither need the router
        conditions = [c[1] for c in rule if isinstance(c, list) and len(c) > 1 and c[0] == "condition"]
        cond = conditions[0] if conditions else None
        for con in (c for c in rule if isinstance(c, list) and c and c[0] == "constraint" and len(c) > 1):
            kind = con[1]
            mins = [dru_length_um(v[1]) for v in con[2:]
                    if isinstance(v, list) and len(v) > 1 and v[0] == "min" and isinstance(v[1], str)]
            value = mins[0] if mins and mins[0] is not None else None
            if for_routing:
                problem = _unsupported_dsn_limit(con, conditions, value)
                if problem:
                    refused[problem].append(name)
                    continue
            if kind == "creepage" and value is not None and value > 0 and cond and _condition_targets(cond):
                if surface_board is not None:
                    # The executable reads this same rule file and checks every minimum.
                    notes.append("rule '%s': the router checks the surface path" % name)
                    continue
                # A straight-line floor on every layer can exclude valid paths around slots.
                # KiCad must still measure the actual surface path after session import.
                notes.append("rule '%s': creepage uses a clearance floor. KiCad still checks creepage" % name)
                kind = "clearance"
            if kind not in ("clearance", "track_width", "hole_clearance", "edge_clearance", "hole_to_hole"):
                if isinstance(kind, str) and kind not in DRU_NOT_ROUTING:
                    notes.append("rule '%s': %s is not applied by the router; KiCad's DRC still checks it" % (name, kind))
                continue
            if value is None or value <= 0:
                notes.append("rule '%s': %s has no minimum; not applied" % (name, kind))
                continue
            # The DSN interface has no separate track-to-plated-object minimum.
            if not cond or not cond.strip() or (kind in ("clearance", "hole_clearance") and _plated_to_track(cond)):
                opt = {"clearance": "--min-clearance-um", "hole_clearance": "--hole-clearance-um",
                       "edge_clearance": "--edge-clearance-um", "hole_to_hole": "--hole-to-hole-um"}.get(kind)
                if opt is None:
                    if for_routing:
                        refused["unconditional track_width"].append(name)
                    notes.append("rule '%s': an unconditional track_width minimum is not applied "
                                 "(the DSN's widths stand)" % name)
                    continue
                board[opt] = max(board.get(opt, 0.0), value)
                continue
            if kind == "hole_to_hole" and _is_different_nets_condition(cond):
                board["--hole-to-hole-other-net-um"] = max(board.get("--hole-to-hole-other-net-um", 0.0), value)
                continue
            targets = _condition_targets(cond)
            if kind not in ("clearance", "track_width") or targets is None:
                if for_routing and kind in ("clearance", "track_width", "hole_clearance"):
                    refused[kind + " condition"].append(name)
                notes.append("rule '%s': %s for condition %r is not applied; KiCad's DRC still checks it"
                             % (name, kind, cond))
                continue
            for tk, tn in targets:
                opt = "--%s-%s-um" % (tk, "width" if kind == "track_width" else "clearance")
                floors[(opt, tn)] = max(floors.get((opt, tn), 0.0), value)
    if refused:
        details = []
        for reason, names in refused.items():
            examples = ", ".join(repr(n) for n in names[:8])
            if len(names) > 8:
                examples += f" and {len(names) - 8} more"
            details.append(f"Unsupported {reason} in {examples}")
        # bench.py keeps the end of stderr. Put the verdict after the examples.
        raise UnsupportedDsnRule("\n".join(details) +
                                 f"\nDSN routing refused for {os.path.basename(dru_path)}.")
    args = required
    for opt in sorted(board):
        args += [opt, str(board[opt])]
    for (opt, tn) in sorted(floors):
        args += [opt, "%s=%s" % (tn, floors[(opt, tn)])]
    return args, notes


def merge_board_options(args):
    """Collapse repeated board-wide options to the strictest (largest) value, keeping order."""
    seen, out = {}, []
    i = 0
    while i < len(args):
        a = args[i]
        if a in ("--min-clearance-um", "--hole-clearance-um", "--edge-clearance-um", "--hole-to-hole-um",
                 "--hole-to-hole-other-net-um") \
                and i + 1 < len(args):
            v = float(args[i + 1])
            if a in seen:
                out[seen[a] + 1] = str(max(float(out[seen[a] + 1]), v))
            else:
                seen[a] = len(out)
                out += [a, args[i + 1]]
            i += 2
            continue
        out.append(a)
        i += 1
    return out


def project_rules(board_path, notes=None, *, surface_board=None, for_routing=True):
    """Router options implied by the KiCad project's board design rules and custom rules.
    Use for_routing=False only to inspect floors and notes without starting HyperRoute."""
    stem = os.path.splitext(board_path)[0]
    if surface_board is not None:
        if not same_project_rules(board_path, surface_board):
            raise ValueError("The surface check requires the same project and rule files.")
        stem = os.path.splitext(surface_board)[0]
    dru_args, dru_notes = custom_rule_floors(stem + ".kicad_dru", surface_board=surface_board,
                                             for_routing=for_routing)
    if notes is not None:
        notes.extend(dru_notes)
    args = _pro_rules(stem + ".kicad_pro")
    return merge_board_options(args + dru_args)


def _pro_rules(pro):
    """Router options from the .kicad_pro board design rules."""
    args = []
    try:
        with open(pro) as f:
            rules = json.load(f)["board"]["design_settings"]["rules"]
    except (OSError, KeyError, ValueError):
        return args
    if "min_copper_edge_clearance" in rules:
        args += ["--edge-clearance-um", str(rules["min_copper_edge_clearance"] * 1000.0)]
    if "min_clearance" in rules:
        args += ["--min-clearance-um", str(rules["min_clearance"] * 1000.0)]
    if "min_hole_clearance" in rules:
        args += ["--hole-clearance-um", str(rules["min_hole_clearance"] * 1000.0)]
    if "min_hole_to_hole" in rules:
        args += ["--hole-to-hole-um", str(rules["min_hole_to_hole"] * 1000.0)]
    return args


GRAPHIC_ARC_NM = 5000  # conservative outside polygon approximation for curved copper/mask graphics


def _graphic_items(pcbnew, board):
    """Yield (item, footprint-or-None) for drawings and visible footprint graphics/text."""
    for item in board.GetDrawings():
        yield item, None
    for fp in board.GetFootprints():
        for item in fp.GraphicalItems():
            yield item, fp
        for field in fp.GetFields():  # includes Reference, Value and user-defined fields
            if field.IsVisible():
                yield field, fp


def _clean_label_part(text):
    return re.sub(r'[|\r\n"]+', "_", str(text or "")).strip()


def _boxes_overlap(a, b, inflate_nm=0):
    return not (a.GetRight() + inflate_nm < b.GetLeft() or b.GetRight() + inflate_nm < a.GetLeft()
                or a.GetBottom() + inflate_nm < b.GetTop() or b.GetBottom() + inflate_nm < a.GetTop())


def _item_polygons_nm(pcbnew, item, layer, error_nm=GRAPHIC_ARC_NM):
    """Exact polygon outlines (in KiCad nm, y down) of a copper or solder-mask graphic item.

    Uses KiCad's TransformShapeToPolygon with ERROR_OUTSIDE so curved shapes (capsules, circles,
    arcs) are never cut short, and fractures outlines with holes so hollow graphics are never
    filled in by Specctra polygon keepouts. Falls back to the bounding box only for test stubs
    that do not implement TransformShapeToPolygon."""
    if hasattr(item, "TransformShapeToPolygon"):
        ps = pcbnew.SHAPE_POLY_SET()
        if isinstance(item, pcbnew.PCB_TEXT):
            # The generic text converter builds a bounding hull around all glyphs.
            # PCB_FIELD inherits PCB_TEXT. Text boxes retain their own border geometry.
            item.TransformTextToPolySet(ps, 0, error_nm, pcbnew.ERROR_OUTSIDE)
        else:
            item.TransformShapeToPolygon(ps, layer, 0, error_nm, pcbnew.ERROR_OUTSIDE)
        if any(ps.HoleCount(i) for i in range(ps.OutlineCount())):
            ps.Fracture()
        polys = []
        for i in range(ps.OutlineCount()):
            pts = _ring(ps.Outline(i))
            if len(pts) >= 3:
                polys.append(pts)
        return polys
    return _box_polygons_nm(item)


def _box_polygons_nm(item):
    bb = item.GetBoundingBox()
    if bb.GetWidth() <= 0 and bb.GetHeight() <= 0:
        return []
    return [[(bb.GetLeft(), bb.GetTop()), (bb.GetRight(), bb.GetTop()),
             (bb.GetRight(), bb.GetBottom()), (bb.GetLeft(), bb.GetBottom())]]


def _net_name(item):
    if hasattr(item, "GetNetCode") and item.GetNetCode() > 0:
        return item.GetNetname() or None
    return None


def _mask_copper(board, graphics, layer):
    """Collect fixed copper on this face, including copper retained by the IPC export."""
    items = [pad for fp in board.GetFootprints() for pad in fp.Pads()]
    items.extend(item for item, _ in graphics if not hasattr(item, "IsVisible") or item.IsVisible())
    items.extend(board.GetTracks())
    items.extend(zone for zone in board.Zones() if not zone.GetIsRuleArea())
    return [(item, item.GetBoundingBox()) for item in items if layer in item.GetLayerSet().Seq()]


def _mask_aperture_nets(pcbnew, mask, mask_layer, cu_layer, copper, clearance, web):
    """Nets a mask aperture exposes before routing: an empty set, one net, or two (the first two
    found; more are not counted). A bounding box selects candidates. KiCad's copper shapes
    decide exposure."""
    aperture = mask.GetEffectiveShape(mask_layer)
    bounds = mask.GetBoundingBox()
    nets = set()
    for item, bbox in copper:
        # Bare copper only needs copper-to-aperture clearance. An item with an
        # opening on this same face can also bridge across the minimum mask web.
        reach = max(0, clearance)
        if mask_layer in item.GetLayerSet().Seq():
            margin = 0
            if hasattr(item, "CanFlashLayer"):
                margin = item.GetSolderMaskExpansion(cu_layer)
            elif hasattr(item, "GetSolderMaskExpansion"):
                margin = item.GetSolderMaskExpansion()
            reach = max(reach, max(clearance, web) + margin)
        if not _boxes_overlap(bbox, bounds, reach):
            continue
        # KiCad cannot form a mask bridge with net zero. A no-net copper shape
        # remains a separate electrical obstacle on its native copper layer.
        net = _net_name(item)
        if net is None:
            continue
        if hasattr(item, "CanFlashLayer"):
            if not item.CanFlashLayer(cu_layer):
                continue
            shape = item.GetEffectiveShape(cu_layer, pcbnew.FLASHING_ALWAYS_FLASHED)
        else:
            shape = item.GetEffectiveShape(cu_layer)
        if not aperture.Collide(shape, reach):
            continue
        nets.add(net)
        if len(nets) > 1:
            break
    return nets


def _mask_has_nearby_fixed_copper(pcbnew, mask, mask_layer, cu_layer, copper, clearance):
    """Check same-face copper geometry, including copper that has no assigned net."""
    aperture = mask.GetEffectiveShape(mask_layer)
    bounds = mask.GetBoundingBox()
    for item, bbox in copper:
        reach = clearance
        is_pad = hasattr(item, "CanFlashLayer")
        if is_pad:
            if not item.CanFlashLayer(cu_layer):
                continue
            reach = max(reach, _pad_local_clearance_nm(item))
        if not _boxes_overlap(bbox, bounds, reach):
            continue
        shape = (item.GetEffectiveShape(cu_layer, pcbnew.FLASHING_ALWAYS_FLASHED)
                 if is_pad else item.GetEffectiveShape(cu_layer))
        if aperture.Collide(shape, reach):
            return True
    return False


def _copper_floor(ds):
    """The smallest copper clearance (nm) that any two nets of the board can have."""
    return max(ds.m_MinClearance, ds.GetSmallestClearanceValue())


def _via_mask_reach(pcbnew, ds, cu_layer, expansion, reach):
    """Gap (nm) from a mask aperture's copper outline to a via: a via that is not tented also
    has an aperture on this face, and the two apertures must not join."""
    if ds.m_TentViasFront if cu_layer == pcbnew.F_Cu else ds.m_TentViasBack:
        return reach
    return max(reach, max(ds.m_SolderMaskMinWidth, ds.m_SolderMaskToCopperClearance)
               + expansion + ds.m_SolderMaskExpansion)


def _is_bare_hole(pcbnew, pad):
    if pad.GetAttribute() != pcbnew.PAD_ATTRIB_NPTH:
        return False
    size, drill = pad.GetSize(pcbnew.F_Cu), pad.GetDrillSize()
    return size.x <= drill.x and size.y <= drill.y


def _is_fiducial_pcbnew_pad(pcbnew, fp, pad):
    """True for board-level or local fiducial pads (plan item 1107)."""
    if hasattr(pad, "GetProperty"):
        prop = pad.GetProperty()
        glob_prop = getattr(pcbnew, "PAD_PROP_FIDUCIAL_GLOB", None)
        loc_prop = getattr(pcbnew, "PAD_PROP_FIDUCIAL_LOC", None)
        if prop in (glob_prop, loc_prop) and prop is not None:
            return True
    if _net_name(pad):
        return False
    if hasattr(fp, "GetFPIDAsString"):
        lib_low = str(fp.GetFPIDAsString()).lower()
    elif hasattr(fp, "GetFPID"):
        lib_low = str(fp.GetFPID().GetUniStringLibItemName()).lower()
    else:
        lib_low = ""
    ref_low = fp.GetReference().lower()
    if "fiducial" in lib_low:
        return True
    return ref_low.startswith("fid") and (
        len(ref_low) == 3 or ref_low[3].isdigit() or ref_low[3] in ("_", "-")
    )


def _pad_mask_keepouts(pcbnew, board, mask_to_cu, bridges_ignored=False):
    """Mask openings of pads that expose more than the copper clearance keeps free.

    KiCad reports a mask bridge when an opening shows copper of two nets. The pad's own copper
    is in the opening, so only the pad's net can enter it. Most openings are smaller than the
    copper clearance around the pad and need no keepout."""
    ds = board.GetDesignSettings()
    entries = []
    for fp in board.GetFootprints():
        if fp.AllowSolderMaskBridges():
            continue
        for pad in fp.Pads():
            on = pad.GetLayerSet().Seq()
            floor = max(_copper_floor(ds), _pad_local_clearance_nm(pad))
            pad_sm = pad.GetLocalSolderMaskMargin() if hasattr(pad, "GetLocalSolderMaskMargin") else None
            fp_sm = fp.GetLocalSolderMaskMargin() if hasattr(fp, "GetLocalSolderMaskMargin") else None
            eff_sm = pad_sm if pad_sm is not None else fp_sm
            is_fid_custom_sm = (
                not _net_name(pad)
                and _is_fiducial_pcbnew_pad(pcbnew, fp, pad)
                and eff_sm is not None
                and eff_sm > 0
            )
            if bridges_ignored and not is_fid_custom_sm:
                continue
            if _is_bare_hole(pcbnew, pad):
                # A bare hole shows no copper, so a track can be in its opening. But KiCad reports a bridge
                # when the opening of a via that is not tented touches it, also if the pad has no mask layer.
                for mask_layer, cu_layer in mask_to_cu.items():
                    via_reach = pad.GetSolderMaskExpansion(cu_layer) + ds.m_SolderMaskExpansion
                    if (pad.GetShape(cu_layer) == pcbnew.PAD_SHAPE_CIRCLE and via_reach > ds.m_HoleClearance
                            and not (ds.m_TentViasFront if cu_layer == pcbnew.F_Cu else ds.m_TentViasBack)):
                        entries.append({
                            "layer": cu_layer,
                            "layer_name": board.GetLayerName(cu_layer),
                            "source_layer_name": board.GetLayerName(mask_layer),
                            "ref": fp.GetReference(),
                            "kind": "mask",
                            "polygons": _item_polygons_nm(pcbnew, pad, cu_layer),
                            "clearance_um": 0.0,
                            "via_clearance_um": via_reach / 1000.0,
                            "allowed_net": None,
                            "claimable": False,
                        })
                continue
            for mask_layer, cu_layer in mask_to_cu.items():
                if mask_layer not in on or not pad.CanFlashLayer(cu_layer):
                    continue
                expansion = pad.GetSolderMaskExpansion(cu_layer)
                reach = max(0, ds.m_SolderMaskToCopperClearance + expansion)
                via_reach = _via_mask_reach(pcbnew, ds, cu_layer, expansion, reach)
                if via_reach <= floor and reach <= floor:
                    continue
                entries.append({
                    "layer": cu_layer,
                    "layer_name": board.GetLayerName(cu_layer),
                    "source_layer_name": board.GetLayerName(mask_layer),
                    "ref": fp.GetReference(),
                    "kind": "mask",
                    "polygons": _item_polygons_nm(pcbnew, pad, cu_layer),
                    "clearance_um": reach / 1000.0,
                    "via_clearance_um": via_reach / 1000.0,
                    "allowed_net": _net_name(pad),
                    "claimable": False,
                })
    return entries


def graphic_keepouts(pcbnew, board):
    """Collect real-geometry copper and solder-mask graphic obstacles from `board` and its
    footprints.

    - Copper graphics on any copper layer (including <no net> footprint copper polygons touching
      pads) are always preserved with full copper clearance so tracks and vias cannot short or
      violate clearance against them.
    - Solder-mask openings on F.Mask/B.Mask are mapped to F.Cu/B.Cu with KiCad's solder-mask
      clearance and exempt the sole owning net. An isolated aperture also reserves its bounding
      box at copper clearance. Footprints that allow solder-mask bridges skip this handling.
    - The mask opening of a pad is added when it is larger than the pad's copper clearance.
    - No mask opening is added when the project tells KiCad to ignore solder mask bridges.
    - Non-copper, non-mask layers (silkscreen, fab, courtyard, paste, user) are ignored."""
    all_mask_to_cu = {pcbnew.F_Mask: pcbnew.F_Cu, pcbnew.B_Mask: pcbnew.B_Cu}
    bridges_ignored = _noswig().mask_bridges_ignored(_noswig()._read_project_json(board.GetFileName()))
    mask_to_cu = {} if bridges_ignored else all_mask_to_cu
    entries = []
    graphics = list(_graphic_items(pcbnew, board))
    copper = {}
    ds = board.GetDesignSettings()
    copper_floor = _copper_floor(ds)
    for item, fp in graphics:
        if hasattr(item, "IsVisible") and not item.IsVisible():
            continue
        ref = fp.GetReference() if fp is not None else ""
        seen_keys = set()
        for src_layer in item.GetLayerSet().Seq():
            if pcbnew.IsCopperLayer(src_layer):
                kind, cu_layer = "copper", src_layer
            elif src_layer in mask_to_cu:
                if fp is not None and fp.AllowSolderMaskBridges():
                    continue
                kind, cu_layer = "mask", mask_to_cu[src_layer]
            else:
                continue
            key = (kind, cu_layer, src_layer)
            if key in seen_keys:
                continue
            seen_keys.add(key)
            polys = _item_polygons_nm(pcbnew, item, src_layer)
            if not polys:
                continue
            location = {
                "layer": cu_layer,
                "layer_name": board.GetLayerName(cu_layer),
                "source_layer_name": board.GetLayerName(src_layer),
                "ref": ref,
            }
            if kind == "mask":
                # A footprint's own permission ignores its mask aperture entirely. The board-wide
                # setting exempts pairs within one footprint only. Routed tracks still count.
                expansion = item.GetSolderMaskExpansion() if hasattr(item, "GetSolderMaskExpansion") else 0
                reach = max(0, ds.m_SolderMaskToCopperClearance + expansion)
                if cu_layer not in copper:
                    copper[cu_layer] = _mask_copper(board, graphics, cu_layer)
                exposed = _mask_aperture_nets(pcbnew, item, src_layer, cu_layer, copper[cu_layer],
                                              ds.m_SolderMaskToCopperClearance + expansion,
                                              ds.m_SolderMaskMinWidth + expansion)
                allowed_net = next(iter(exposed)) if len(exposed) == 1 else None
                # KiCad 10 lets the first net to reach an aperture that exposes no net claim
                # it; only a second net bridges (drc_test_provider_solder_mask.cpp,
                # checkMaskAperture). One that already exposes two nets stays closed.
                claimable = not exposed
                clearance_um = reach / 1000.0
                via_clearance_um = _via_mask_reach(pcbnew, ds, cu_layer, expansion, reach) / 1000.0
                if claimable and not _mask_has_nearby_fixed_copper(
                        pcbnew, item, src_layer, cu_layer, copper[cu_layer], copper_floor):
                    # The box preserves the spacing of an isolated legacy keepout. Keep the
                    # exact mask obstacle too when its track or via clearance can add a floor.
                    box_polys = _box_polygons_nm(item)
                    if box_polys:
                        entries.append(dict(location, kind="copper", polygons=box_polys, clearance_um=None,
                                            via_clearance_um=None, allowed_net=None, claimable=False))
                        if clearance_um == 0 and via_clearance_um == 0:
                            continue
                        claimable = False
            else:
                clearance_um = via_clearance_um = None
                claimable = False
                # Touching a pad never assigns its net to graphic copper.
                allowed_net = _net_name(item)
            entries.append(dict(location, kind=kind, polygons=polys, clearance_um=clearance_um,
                                via_clearance_um=via_clearance_um, allowed_net=allowed_net, claimable=claimable))
    return entries + _pad_mask_keepouts(pcbnew, board, all_mask_to_cu, bridges_ignored=bridges_ignored)


def _graphic_keepout_id(entry):
    scope = _clean_label_part(entry["ref"]) if entry["ref"] else "board"
    src_layer = _clean_label_part(entry["source_layer_name"])
    label = "kr_graphic|%s|%s|%s" % (entry["kind"], scope, src_layer)
    if entry.get("allowed_net"):
        # Match ExportSpecctraDSN's double-quote escaping so board_.net_index resolves it.
        net_hex = entry["allowed_net"].replace('"', "''").encode("utf-8").hex()
        label += "|net=" + net_hex
    elif entry.get("claimable"):
        label += "|claim"
    return label


def add_graphic_keepouts(pcbnew, board):
    """KiCad's DSN export omits copper text/graphics and solder-mask openings.

    Represent each graphic's real polygon geometry as a temporary keepout rule area on the
    matching copper layer (and inject named/mask-clearance Specctra keepouts in export_dsn);
    import_ses() removes temporary keepouts again. Returns the number of keepout polygons added.
    """
    added = 0
    for entry in graphic_keepouts(pcbnew, board):
        for pts in entry["polygons"]:
            zone = pcbnew.ZONE(board)
            zone.SetIsRuleArea(True)
            zone.SetDoNotAllowTracks(True)
            zone.SetDoNotAllowVias(True)
            zone.SetDoNotAllowPads(False)
            zone.SetDoNotAllowFootprints(False)
            zone.SetLayer(entry["layer"])
            zone.SetZoneName(TMP_KEEPOUT + ":" + zone.m_Uuid.AsString())
            outline = zone.Outline()
            outline.NewOutline()
            for x, y in pts:
                outline.Append(int(x), int(y))
            board.Add(zone)
            added += 1
    return added


def _temporary_graphic_zone(zone):
    name = zone.GetZoneName()
    return name.startswith(TMP_KEEPOUT + ":") and name == TMP_KEEPOUT + ":" + zone.m_Uuid.AsString()


def graphic_keepout_dsn_lines(pcbnew, board):
    """Replace TMP_KEEPOUT rule areas on `board` with exact Specctra keepout lines that preserve
    graphic labels, real polygon outlines, solder-mask clearances and single-net mask ownership."""
    removed = False
    for zone in list(board.Zones()):
        if _temporary_graphic_zone(zone):
            board.Delete(zone)
            removed = True
    if not removed:
        return []
    lines = []
    for entry in graphic_keepouts(pcbnew, board):
        name = _graphic_keepout_id(entry)
        for pts in entry["polygons"]:
            lines.append(dsn_keepout_line("keepout", entry["layer_name"], pts, name=name,
                                          clearance_um=entry["clearance_um"], via_clearance_um=entry["via_clearance_um"]))
    return lines


def dsn_token(name):
    """A Specctra token, quoted when it contains anything but plain characters."""
    if name and all(c.isalnum() or c in "._-+[]:" for c in name):
        return name
    return '"' + name.replace('"', "") + '"'


def _dsn_polygon_coords(pts_nm, precise=False):
    pts = list(pts_nm)
    if pts[0] != pts[-1]:
        pts.append(pts[0])
    fmt = "%.12g %.12g" if precise else "%g %g"
    return "  ".join(fmt % (x / 1000.0, -y / 1000.0) for x, y in pts)


def dsn_keepout_line(kind, layer_name, pts_nm, holes_nm=None, *, name="", clearance_um=None, via_clearance_um=None):
    """One Specctra keepout entry for a polygon given in KiCad nanometres (y down).

    kind is "keepout", "wire_keepout" or "via_keepout". KiCad's DSN uses micrometres with
    y pointing up, so y is negated. Optional `holes_nm` is a sequence of hole polygons, each
    emitted as a `(window (polygon ...))` cutout. A named graphic can carry mask clearance rules.
    """
    if kind not in ("keepout", "wire_keepout", "via_keepout"):
        raise ValueError("unknown keepout kind: " + kind)
    if len(pts_nm) < 3:
        raise ValueError("a keepout polygon needs at least 3 points")
    layer = dsn_token(layer_name)
    parts = ["(polygon %s 0  %s)" % (layer, _dsn_polygon_coords(pts_nm, precise=bool(name)))]
    for hole in holes_nm or ():
        if len(hole) < 3:
            raise ValueError("a keepout window polygon needs at least 3 points")
        parts.append("(window (polygon %s 0  %s))" % (layer, _dsn_polygon_coords(hole)))
    name_tok = dsn_token(name) if name else '""'
    rule = ""
    if clearance_um is not None:
        via = ""
        if via_clearance_um is not None and via_clearance_um > clearance_um:
            via = " (clearance %.12g (type via_via))" % via_clearance_um
        rule = " (rule (clearance %.12g)%s)" % (clearance_um, via)
    return "    (%s %s %s%s)" % (kind, name_tok, " ".join(parts), rule)


def inject_structure(dsn_text, lines):
    """Insert lines into the DSN's (structure ...) section, right after its opening line."""
    if not lines:
        return dsn_text
    # KiCad puts the opening on its own line. A quoted board filename may also
    # contain "(structure" on the first line of the file.
    opening = re.search(r"(?m)^[ \t]*\(structure[ \t]*\r?\n", dsn_text)
    if opening is None:
        raise ValueError("DSN has no structure section")
    i = opening.end()
    return dsn_text[:i] + "\n".join(lines) + "\n" + dsn_text[i:]


def partial_rule_area_keepouts(pcbnew, board):
    """Turn rule areas that forbid only tracks, or only vias, into Specctra lines.

    KiCad exports every rule area as a full keepout. Those that let vias through (tracks
    forbidden only) become wire_keepout, those that let tracks through become via_keepout,
    and they are removed from `board` so the export doesn't also write a full keepout.
    """
    lines = []
    for zone in list(board.Zones()):
        if not zone.GetIsRuleArea() or _temporary_graphic_zone(zone):
            continue
        tracks, vias = zone.GetDoNotAllowTracks(), zone.GetDoNotAllowVias()
        if not tracks and not vias:
            # Pour-only rule areas stay in stripped.kicad_pcb for zone refill and DRC,
            # but must not be exported to DSN where KiCad turns every rule area into a full keepout.
            board.Delete(zone)
            continue
        if tracks == vias:
            continue
        kind = "wire_keepout" if tracks else "via_keepout"
        outline = zone.Outline()
        for layer in zone.GetLayerSet().Seq():
            if not pcbnew.IsCopperLayer(layer):
                continue
            for k in range(outline.OutlineCount()):
                chain = outline.Outline(k)
                pts = [(chain.CPoint(j).x, chain.CPoint(j).y) for j in range(chain.PointCount())]
                if len(pts) >= 3:
                    holes = []
                    if hasattr(outline, "HoleCount"):
                        for h in range(outline.HoleCount(k)):
                            hchain = outline.Hole(k, h)
                            hpts = [(hchain.CPoint(j).x, hchain.CPoint(j).y) for j in range(hchain.PointCount())]
                            if len(hpts) >= 3:
                                holes.append(hpts)
                    lines.append(dsn_keepout_line(kind, board.GetLayerName(layer), pts, holes))
        board.Delete(zone)
    return lines


def import_ses(board_path, ses_path, out_path, reader=None):
    if use_no_swig(reader):
        return _noswig().import_ses(board_path, ses_path, out_path,
                                    same_file_fn=same_file, copy_rules_fn=copy_project_rules)
    pcbnew = _pcbnew()
    if same_file(out_path, board_path) or same_file(out_path, ses_path):
        raise SystemExit("refusing to overwrite an input file")
    with seeded_uuids(pcbnew, board_path, ses_path):  # each imported track and via is a new item
        board = pcbnew.LoadBoard(board_path)
        imported = import_session(pcbnew, board, ses_path)
    if not imported:
        raise SystemExit("ImportSpecctraSES failed")
    for zone in list(board.Zones()):
        if _temporary_graphic_zone(zone):
            board.Delete(zone)
    if not pcbnew.SaveBoard(out_path, board):
        raise SystemExit("SaveBoard failed")
    # KiCad finds project rules by the board's file stem: give the routed board the same ones.
    copy_project_rules(board_path, out_path)
    return out_path


# KiCad 10.0.9 stops at 499 clearance or open items. Other types stop at 199.
DRC_TYPE_CAP = 199


def drc_limit(kind):
    return 499 if kind in ("clearance", "unconnected_items") else DRC_TYPE_CAP


def _physical():
    # Some callers load this file by path.
    here = os.path.dirname(os.path.abspath(__file__))
    if here not in sys.path:
        sys.path.insert(0, here)
    import drc_physical_compare
    return drc_physical_compare


def _signature(key):
    return key[0] + "|" + json.dumps(key[1:], separators=(",", ":"))


def uuid_violation_signature(v):
    """UUID-only violation identity: type plus sorted item UUIDs (or descriptions)."""
    items = sorted(i.get("uuid") or i.get("description", "") for i in v.get("items", []))
    return v.get("type", "") + "|" + "|".join(items)


def violation_signature(v, units="mm"):
    """Use physical identity. Keep the old format for archived UUID lists without geometry."""
    # Diagnostic snapshots can name only the objects. The gate checks raw geometry in _findings.
    if not any("pos" in i for i in v.get("items", [])):
        return uuid_violation_signature(v)
    physical = _physical()
    return _signature(physical._finding(dict(v, severity=v.get("severity", "error")),
                                        physical._SCALE[units], {}, {}).physical_key)


def _findings(summary, side, reasons, caps, previous, observed):
    """Check the full list before cancellation. Count both severities for each type."""
    physical = _physical()
    try:
        if not isinstance(summary, dict):
            raise ValueError("no report")
        raw = summary.get("physical_report", summary)
        if not isinstance(raw, dict):
            raise ValueError("invalid report")
        if "kicad_version" in raw and raw["kicad_version"] != "10.0.9":
            reasons.append(f"{side} has unverified KiCad limits")
        for source in (summary, raw) if raw is not summary else (raw,):
            if (source.get("complete", True) is not True or source.get("status", "ok") not in ("ok", "complete")
                    or any(source.get(k) for k in ("truncated", "drc_truncated", "incomplete", "malformed",
                                                   "missing", "timed_out", "error", "saturated", "refusal_code",
                                                   "unconnected_truncated"))):
                detail = f" ({source['error']})" if source.get("error") else ""
                reasons.append(f"{side} report is incomplete{detail}")
        if not isinstance(raw["included_severities"], list) or set(raw["included_severities"]) != {"error", "warning"}:
            reasons.append(f"{side} report does not cover errors and warnings")
        scale = physical._SCALE[raw["coordinate_units"]]
        rows, opens = raw["violations"], raw["unconnected_items"]
        if not isinstance(rows, list) or not isinstance(opens, list):
            raise ValueError("invalid finding lists")
        findings = [physical._finding(v, scale, previous, observed) for v in rows]
        for item in opens:
            physical._finding(item, scale, {}, {})
        counts = Counter(f.physical_key[0] for f in findings)
        counts["unconnected_items"] += len(opens)
        for kind, n in sorted(counts.items()):
            if n >= drc_limit(kind):
                caps.add(kind)
                reasons.append(f"{side} reached the {kind} limit ({n})")
        return findings
    except (KeyError, TypeError, AttributeError, ValueError, ArithmeticError) as exc:
        reasons.append(f"{side} report is missing or invalid ({exc})")
        return None


def drc_comparison(row, *, records=False):
    """Replay both reports. Return raw findings for net attribution or signatures for the gate."""
    reasons, caps, lengths = [], set(), {}
    before = _findings(row.get("unrouted_baseline"), "input", reasons, caps, {}, lengths)
    after = _findings(row.get("drc"), "output", reasons, caps, lengths, {})
    if before is None or after is None:
        return None, {"old_uuid_verdict": "unknown", "new_physical_verdict": "unknown",
                      "reasons": reasons, "capped_types": sorted(caps)}
    remaining = Counter(f.physical_key for f in before)
    fresh = []
    for index, finding in enumerate(after):
        key = finding.physical_key
        if remaining[key]:
            remaining[key] -= 1
        else:
            if records:
                raw = row["drc"].get("physical_report", row["drc"])
                fresh.append(raw["violations"][index])
            else:
                fresh.append(_signature(key))

    def old_keys(findings):
        return Counter(f.uuid_signature for f in findings if f.physical_key[1] == "error")

    old = old_keys(after) - old_keys(before)
    verdict = "unknown" if reasons else "new" if fresh else "clean"
    if fresh:
        reasons.append(f"The output has {len(fresh)} additional physical findings.")
    elif old and verdict == "clean":
        reasons.append("The UUIDs changed. The physical findings match.")
    audit = {"old_uuid_verdict": "new" if old else "clean", "new_physical_verdict": verdict,
             "reasons": reasons, "capped_types": sorted(caps)}
    return (None if verdict == "unknown" else fresh), audit


def new_violations(routed, baseline):
    """Return new physical findings, or None for an incomplete report pair."""
    legacy = {"signatures", "report", "violations", "violation_types", "kicad_version", "unconnected",
              "unconnected_nets", "unconnected_truncated", "clearances"}
    if all(isinstance(r, dict) and set(r) <= legacy and isinstance(r.get("signatures"), list)
           for r in (routed, baseline)):
        # Subtract archived signatures for diagnostics only. Gates replay both raw reports.
        for report in (routed, baseline):
            sigs = report["signatures"]
            if not all(isinstance(s, str) and s for s in sigs):
                return None
            counts = Counter(s.split("|", 1)[0] for s in sigs)
            if (report.get("violations", len(sigs)) != len(sigs) or report.get("violation_types", counts) != counts
                    or report.get("unconnected_truncated") or any(n >= drc_limit(kind) for kind, n in counts.items())):
                return None
        return list((Counter(routed["signatures"]) - Counter(baseline["signatures"])).elements())
    return drc_comparison({"drc": routed, "unrouted_baseline": baseline})[0]


# Match the net field in "Pad A[1] [BUS[3]] of R[1] on F.Cu". Keep bus indices in the name.
_ITEM_NET = re.compile(r"(?<!\S)\[((?:[^\[\]]|\[[^\[\]]*\])*)\](?= (?:of|on) |$)")
# Only DSN names in router reports use these codes. DRC and pour names are plain text.
_NET_ESCAPES = {"{slash}": "/", "{space}": " ", "{colon}": ":", "{backslash}": "\\", "{dblquote}": '"',
                "{quote}": "'", "{lt}": "<", "{gt}": ">", "{tab}": "\t", "{return}": "\n", "{brace}": "{"}


def plain_net_name(name):
    """A net name with KiCad's {slash}-style codes written out."""
    return re.sub(r"\{[a-z]+\}", lambda m: _NET_ESCAPES.get(m.group(0), m.group(0)), name)


def open_nets(unconnected_items):
    """{net: connections} from a DRC report's "unconnected_items": the nets KiCad counts a
    connection open on, by the net its first item names. An item whose description names no net
    is filed under "". KiCad cuts the list short on a board with hundreds open (video unrouted:
    499 of 1458), so on such a board this is some of the nets, never a count to score with:
    drc() then sets "unconnected_truncated"."""
    nets = {}
    for u in unconnected_items:
        m = None
        for item in u.get("items", []):
            m = _ITEM_NET.search(item.get("description", ""))
            if m:
                break
        name = m.group(1) if m else ""
        nets[name] = nets.get(name, 0) + 1
    return nets


def open_not_reported(open_by_kicad, report, left_alone=()):
    """Nets KiCad counts a connection open on that the router's report does not account for,
    sorted: not in its "unrouted_nets", not the net of a pin it could not find
    ("pins_not_found"), not the net of a pad it reports off the board ("off_board_pads"), and
    not in `left_alone` (the pour nets a run skips on purpose). A
    connection the router never knew of shows here and nowhere else in its figures: coldfire's
    net with the quoted part TA-101 did, before plan item 37."""
    told = {plain_net_name(n) for n in report.get("unrouted_nets", [])}
    told |= {plain_net_name(p.get("net", "")) for p in report.get("pins_not_found", [])}
    # A pad off the board (plan item 36) is named in the report with its net: KiCad still
    # counts its connection open, and the router has said why it is.
    told |= {plain_net_name(p.get("net", "")) for p in report.get("off_board_pads", [])}
    told.update(left_alone)
    return sorted(n for n in open_by_kicad if n not in told)


def _copper_key(items, layer):
    # KiCad reports positions in mm to 1 nm. The gap text has less precision.
    return layer, tuple(sorted((net, round(x, 6), round(y, 6)) for net, x, y in items))


def _kicad_key(error):
    items = []
    layers = set()
    for item in error.get("items", []):
        text = item.get("description", "")
        net = _ITEM_NET.search(text)
        pos = item.get("pos") or {}
        if not net or pos.get("x") is None or pos.get("y") is None:
            return None
        items.append((net[1], pos["x"], pos["y"]))
        layer = re.search(r" on ([^, ]+\.Cu)(?:,|$)", text)
        if layer:
            layers.add(layer[1])
    if len(items) != 2 or len(layers) > 1:
        return None
    return _copper_key(items, next(iter(layers), None))


def compare_clearances(report, routed, baseline):
    """Compare final copper findings only. Do not infer a distance from a rule or a pass."""
    if report.get("verifier_violations") is None or routed.get("clearances") is None:
        return None
    routed_cap = routed.get("violation_types", {}).get("clearance", 0) >= drc_limit("clearance")
    baseline_cap = baseline.get("violation_types", {}).get("clearance", 0) >= drc_limit("clearance")
    result = {"disagreements": [], "uncompared": [], "matched": 0, "truncated": routed_cap or baseline_cap}
    pairs = {}
    for finding in report["verifier_violations"]:
        gap = finding.get("clearance")
        if gap is None:
            continue
        if (finding.get("x_mm") is None or finding.get("y_mm") is None
                or gap.get("other_x_mm") is None or gap.get("other_y_mm") is None):
            result["uncompared"].append({"reason": "unknown_items", "verifier": finding})
            continue
        # The DSN Y axis points up. KiCad reports Y down.
        key = _copper_key([(plain_net_name(finding["net"]), finding["x_mm"], -finding["y_mm"]),
                           (plain_net_name(finding["other"]), gap["other_x_mm"], -gap["other_y_mm"])], gap["layer"])
        pairs.setdefault(key, ([], []))[0].append(finding)

    remaining = Counter(baseline["signatures"])
    for error in routed["clearances"]:
        key = _kicad_key(error)
        if key is None:
            result["uncompared"].append({"reason": "unknown_items", "kicad": error})
            continue
        signature = violation_signature(error)
        if remaining[signature]:
            remaining[signature] -= 1
            continue
        pairs.setdefault(key, ([], []))[1].append(error)

    unknown_verify = any("verifier" in item for item in result["uncompared"])
    unknown_kicad = any("kicad" in item for item in result["uncompared"])
    for verify, kicad in pairs.values():
        if verify and kicad and (len(verify) > 1 or len(kicad) > 1):
            # A junction can have several tracks with the same start. Do not guess which UUID applies.
            result["uncompared"].append({"reason": "ambiguous_items", "verifier": verify, "kicad": kicad})
            continue
        for finding, error in zip_longest(verify, kicad):
            actual = re.search(r"\bactual (\d+(?:\.\d+)?) mm\b", error.get("description", "")) if error else None
            v = finding["clearance"].get("actual_um") if finding else None
            k = float(Decimal(actual[1]) * 1000) if actual else None
            entry = {"verifier": finding, "kicad": error, "verifier_um": v, "kicad_um": k}
            if finding is None or error is None:
                capped = baseline_cap if finding is None else routed_cap
                unknown = unknown_verify if finding is None else unknown_kicad
                if capped or unknown:
                    result["uncompared"].append(dict(entry, reason="truncated" if capped else "unknown_items"))
                else:
                    reason = "kicad_only" if finding is None else "verifier_only"
                    result["disagreements"].append(dict(entry, reason=reason))
            elif v is None or k is None:
                result["uncompared"].append(dict(entry, reason="missing_distance"))
            else:
                # KiCad rounds the actual gap to 0.0001 mm. Allow half of that last digit.
                delta = abs(Decimal(str(v)) - Decimal(str(k)))
                # Discard floating-point noise from coordinate subtraction at the limit.
                if round(delta, 9) > Decimal("0.05"):
                    result["disagreements"].append(dict(entry, reason="distance", delta_um=float(delta)))
                else:
                    result["matched"] += 1
    return result


def drc_summary(data, report):
    """Keep the raw evidence for replay. The existing error counters exclude warnings."""
    reasons = []
    findings = _findings(data, "DRC", reasons, set(), {}, {})
    if findings is None:
        return {"physical_report": data, "report": report, "signatures": [], "violations": None,
                "violation_types": {}, "clearances": None, "unconnected": None, "unconnected_truncated": True,
                "unconnected_nets": {}, "incomplete": True, "reasons": reasons}
    errors = [f for f in findings if f.physical_key[1] == "error"]
    opens = data["unconnected_items"]
    open_count = _noswig().open_count(opens)
    return {
        "physical_report": data,
        "violations": len(errors),
        "violation_types": dict(Counter(f.physical_key[0] for f in errors)),
        "clearances": ([v for f, v in zip(findings, data.get("violations") or [])
                        if f.physical_key[:2] == ("clearance", "error")]
                       if data.get("coordinate_units") == "mm" else None),
        "signatures": [_signature(f.physical_key) for f in errors],
        "unconnected": open_count,
        "unconnected_truncated": open_count is None,
        "unconnected_nets": open_nets(opens),
        "report": report,
    }


def drc(board_path, report=None, refill=False, all_track_errors=False,
        schematic_parity=False, max_schematic_version=None):
    """Run KiCad's DRC and condense its report. If KiCad can have cut its list of open
    connections short, "unconnected_truncated" is True and "unconnected" is None:
    connection_counts() gives the count of such a board."""
    report = report or os.path.splitext(board_path)[0] + ".drc.json"
    _remove(report)  # never read a previous run's report
    sch_schema = None
    run_parity_flag = False
    if schematic_parity:
        noswig = _noswig()
        max_ver = (noswig.KICAD10_MAX_SCHEMATIC_VERSION
                   if max_schematic_version is None else max_schematic_version)
        sch_schema = noswig.inspect_schematic_schema(board_path, max_schema_version=max_ver)
        if sch_schema["refusal_code"] == noswig.SCHEMATIC_SCHEMA_MISMATCH_CODE:
            return {
                "violations": 0,
                "violation_types": {},
                "signatures": [],
                "unconnected": 0,
                "unconnected_truncated": False,
                "unconnected_nets": {},
                "report": report,
                "refusal_code": noswig.SCHEMATIC_SCHEMA_MISMATCH_CODE,
                "schematic_parity": {
                    "checked": False,
                    "status": "refused",
                    "refusal_code": noswig.SCHEMATIC_SCHEMA_MISMATCH_CODE,
                    "passed": False,
                    "parity_violations": 0,
                    "net_conflict_count": 0,
                    "parity_types": {},
                    "violations": [],
                    "detail": sch_schema["detail"],
                    "schema": sch_schema,
                },
            }
        run_parity_flag = bool(sch_schema["present"])

    cmd = ["kicad-cli", "pcb", "drc", "--format", "json", "--severity-error", "--severity-warning",
           "--output", report]
    if run_parity_flag:
        cmd.append("--schematic-parity")
    if all_track_errors:
        # Moved-part incremental checks pass all_track_errors=True so a pre-existing track
        # shorting two pads reports both deterministically before and after SES import.
        cmd.append("--all-track-errors")
    if refill:  # pours must be refilled around the new copper before they can be judged
        cmd.append("--refill-zones")
    proc = run_hidden(cmd + [board_path], check=False, capture_output=True, text=True)
    # Violations alone do not make kicad-cli fail (no --exit-code-violations), so any
    # nonzero exit or a missing report is a real failure.
    if proc.returncode != 0 or not os.path.exists(report):
        raise SystemExit(f"kicad-cli drc failed ({proc.returncode}): {proc.stderr.strip()[-500:]}")
    try:
        with open(report, encoding="utf-8") as f:
            data = json.load(f)
    except (json.JSONDecodeError, UnicodeDecodeError) as exc:
        # Keep the damaged file for inspection. Score connectivity separately.
        return drc_summary({"error": str(exc)}, report)
    out = drc_summary(data, report)
    if not isinstance(data, dict):
        return out
    if data.get("kicad_version"):
        out["kicad_version"] = data["kicad_version"]
    if schematic_parity:
        noswig = _noswig()
        if not sch_schema["present"]:
            out["schematic_parity"] = {
                "checked": False,
                "status": "no_schematic",
                "refusal_code": None,
                "passed": True,
                "parity_violations": 0,
                "net_conflict_count": 0,
                "parity_types": {},
                "violations": [],
                "detail": "",
                "schema": sch_schema,
            }
        elif "Failed to fetch schematic netlist" in (proc.stderr or ""):
            out["refusal_code"] = noswig.SCHEMATIC_SCHEMA_MISMATCH_CODE
            out["schematic_parity"] = {
                "checked": False,
                "status": "refused",
                "refusal_code": noswig.SCHEMATIC_SCHEMA_MISMATCH_CODE,
                "passed": False,
                "parity_violations": 0,
                "net_conflict_count": 0,
                "parity_types": {},
                "violations": [],
                "detail": "kicad-cli failed to fetch schematic netlist for parity tests",
                "schema": sch_schema,
            }
        else:
            sp = noswig.summarize_schematic_parity(data)
            sp_passed = sp["parity_violations"] == 0
            out["schematic_parity"] = {
                "checked": True,
                "status": "passed" if sp_passed else "failed",
                "refusal_code": None,
                "passed": sp_passed,
                "parity_violations": sp["parity_violations"],
                "net_conflict_count": sp["net_conflict_count"],
                "parity_types": sp["parity_types"],
                "violations": sp["violations"],
                "detail": "",
                "schema": sch_schema,
            }
    return out


def pads(board_path, reader=None):
    """Pad centres in DSN orientation (y up), micrometres, keyed REF-PIN."""
    if use_no_swig(reader):
        return _noswig().pads(board_path)
    pcbnew = _pcbnew()
    board = pcbnew.LoadBoard(board_path)
    out = {}
    for fp in board.GetFootprints():
        ref = fp.GetReference()
        for pad in fp.Pads():
            num = pad.GetNumber()
            if not num:
                continue
            p = pad.GetPosition()
            out.setdefault(f"{ref}-{num}", []).append([p.x / 1000.0, -p.y / 1000.0])
    return out


FREEROUTING_HEADLESS = ["--gui.enabled=false", "-da"]  # no window, no analytics


def split_command(text, windows=None):
    """Split a command template into arguments. On Windows backslashes are path separators,
    not escapes, so POSIX rules would mangle C:\\tools\\router.exe: split without them and
    drop the quotes around quoted arguments instead."""
    windows = os.name == "nt" if windows is None else windows
    if not windows:
        return shlex.split(text)
    out = []
    for tok in shlex.split(text, posix=False):
        if len(tok) >= 2 and tok[0] == tok[-1] and tok[0] in "\"'":
            tok = tok[1:-1]
        out.append(tok)
    return out


def quote_arg(arg, windows=None):
    """Quote one argument so split_command gives it back whole (paths with spaces)."""
    windows = os.name == "nt" if windows is None else windows
    if windows:
        return f'"{arg}"' if (" " in arg or "\t" in arg) else arg
    return shlex.quote(arg)


def split_label(spec):
    """'label=ROUTER' -> (label, ROUTER). Without a label one is made from the file name.
    The label may use letters, digits, '.', '_' and '-' only, so paths are never split."""
    m = re.match(r"^([A-Za-z0-9_.-]+)=(.+)$", spec)
    if m:
        return m.group(1), m.group(2)
    exe = split_command(spec)[0] if ("{dsn}" in spec or "{pcb_out}" in spec) else spec
    return os.path.splitext(os.path.basename(exe))[0], spec


def router_kind(router):
    if "{pcb_out}" in router:
        return "template-pcb"
    if "{dsn}" in router:
        return "template"
    if router.lower().endswith(".jar"):
        return "freerouting"
    return "hyperroute"


def router_command(router, dsn, ses, report, rules_args, router_args, pcb=None, pcb_out=None):
    """Command line for a router. Returns (kind, argv).

    * a command template containing {pcb} and {pcb_out}: a router working on KiCad boards;
    * a command template containing {dsn} and {ses}: any DSN -> SES router;
    * a path ending in .jar: Freerouting, run headless with $KR_JAVA (default `java`); it reads
      its rules from the DSN;
    * anything else: hyperroute, given the project's rules and a JSON report.
    rules_args go to hyperroute only; router_args are appended for every kind."""
    kind = router_kind(router)
    if kind == "template-pcb":
        if "{pcb}" not in router or pcb is None or pcb_out is None:
            raise ValueError("a board template needs {pcb} and {pcb_out}, and both paths")
        argv = [a.replace("{pcb_out}", pcb_out).replace("{pcb}", pcb).replace("{report}", report)
                for a in split_command(router)]
        return kind, argv + list(router_args)
    if kind == "template":
        if "{ses}" not in router:
            raise ValueError("a router template needs both {dsn} and {ses}")
        argv = [a.replace("{dsn}", dsn).replace("{ses}", ses).replace("{report}", report)
                for a in split_command(router)]
        return kind, argv + list(router_args)
    if kind == "freerouting":
        java = os.environ.get("KR_JAVA", "java")
        return kind, [java, "-jar", router, "-de", dsn, "-do", ses] + FREEROUTING_HEADLESS + list(router_args)
    return kind, [router, "--input", dsn, "--output", ses, "--report", report] + list(rules_args) + list(router_args)


# ---- Pads off the board (plan item 36; Lee, 2026-11-22) ----
# A pad is on the board only if its copper is wholly inside the board outline (Edge.Cuts): inside
# an outer outline and clear of every cut-out. A pad that touches or crosses the outline could
# not be manufactured and is off the board, like one wholly outside. Connections to such pads
# are not counted, for any router, and the number left out is always given beside the count.
# The router applies the same rule to the DSN (Board::pad_place in src/board.cpp) and names the
# pads in its report; `run` checks that the two sets are the same (off_board_agreement).
OFF_BOARD_WHY = ("outside the board outline", "across the board outline", "in a cut-out of the board")
OFF_BOARD_TOUCH = 1e-3   # nm: nearer than this is touching
OFF_BOARD_ARC_NM = 100   # largest error of the polygon that stands for a pad's curves, nm


def _seg_dist(a, b, c, d):
    """Distance between the segments ab and cd (0 where they cross or touch)."""
    def orient(p, q, r):
        v = (q[0] - p[0]) * (r[1] - p[1]) - (q[1] - p[1]) * (r[0] - p[0])
        return (v > 0) - (v < 0)

    def point_seg(p, q, r):
        dx, dy = r[0] - q[0], r[1] - q[1]
        n = dx * dx + dy * dy
        t = 0.0 if n == 0 else max(0.0, min(1.0, ((p[0] - q[0]) * dx + (p[1] - q[1]) * dy) / n))
        return ((p[0] - q[0] - t * dx) ** 2 + (p[1] - q[1] - t * dy) ** 2) ** 0.5

    if orient(a, b, c) != orient(a, b, d) and orient(c, d, a) != orient(c, d, b):
        return 0.0
    return min(point_seg(a, c, d), point_seg(b, c, d), point_seg(c, a, b), point_seg(d, a, b))


def _in_ring(p, ring):
    """True if p is inside the closed polygon `ring` (even-odd)."""
    inside = False
    j = len(ring) - 1
    for i in range(len(ring)):
        (xi, yi), (xj, yj) = ring[i], ring[j]
        if (yi > p[1]) != (yj > p[1]) and p[0] < (xj - xi) * (p[1] - yi) / (yj - yi) + xi:
            inside = not inside
        j = i
    return inside


def _edges(ring):
    return [(ring[i], ring[(i + 1) % len(ring)]) for i in range(len(ring))] if len(ring) > 1 else []


def _touches(poly, ring, tol):
    """True if the copper of `poly` comes within tol of the outline of `ring`: an edge of one
    within tol of an edge of the other, or the whole ring inside the polygon."""
    if len(poly) >= 3 and _in_ring(ring[0], poly):
        return True
    xs, ys = [p[0] for p in poly], [p[1] for p in poly]
    x0, x1, y0, y1 = min(xs) - tol, max(xs) + tol, min(ys) - tol, max(ys) + tol
    mine = _edges(poly) or [(poly[0], poly[0])]
    for c, d in _edges(ring):
        if max(c[0], d[0]) < x0 or min(c[0], d[0]) > x1 or max(c[1], d[1]) < y0 or min(c[1], d[1]) > y1:
            continue
        if any(_seg_dist(a, b, c, d) <= tol for a, b in mine):
            return True
    return False


def pad_place(outers, holes, polys, tol=OFF_BOARD_TOUCH):
    """Where a pad's copper lies against the board: "" if every polygon of `polys` is wholly
    inside the outline, otherwise one of OFF_BOARD_WHY. `outers` are the outline's outer rings
    (even-odd, as the router reads a DSN boundary) and `holes` its cut-outs, each a list of
    (x, y). With no outer ring every pad is on the board. Touching counts as crossing."""
    outers = [r for r in outers if len(r) >= 3]
    polys = [q for q in polys if q]
    if not outers or not polys:
        return ""
    any_in = any_out = cut = False
    for poly in polys:
        if any(_touches(poly, ring, tol) for ring in outers):
            return OFF_BOARD_WHY[1]
        # Clear of every edge, so the whole polygon is on the side its first point is on.
        if sum(1 for ring in outers if _in_ring(poly[0], ring)) % 2:
            any_in = True
        else:
            any_out = True
        for hole in (h for h in holes if len(h) >= 3):
            if _touches(poly, hole, tol) or _in_ring(poly[0], hole):
                cut = True
    if any_in and any_out:
        return OFF_BOARD_WHY[1]
    if any_out:
        return OFF_BOARD_WHY[0]
    return OFF_BOARD_WHY[2] if cut else ""


def _ring(chain):
    return [(chain.CPoint(i).x, chain.CPoint(i).y) for i in range(chain.PointCount())]


def board_outline(pcbnew, board):
    """(outer rings, cut-outs) of the board's Edge.Cuts outline as KiCad builds it, in nm; two
    empty lists when the board has no closed outline (then no pad is off the board)."""
    polys = pcbnew.SHAPE_POLY_SET()
    if not board.GetBoardPolygonOutlines(polys, False) or polys.OutlineCount() == 0:
        return [], []
    outers = [_ring(polys.Outline(i)) for i in range(polys.OutlineCount())]
    holes = [_ring(polys.Hole(i, h)) for i in range(polys.OutlineCount()) for h in range(polys.HoleCount(i))]
    return outers, holes


def off_board_pads(pcbnew, board):
    """The pads of `board` that are on a net and off the board: [(pad, entry)], entry being
    {"pad": "REF-NUMBER", "net", "why", "x_mm", "y_mm"} (y down, as KiCad shows it). Each
    copper layer's shape is judged, as a polygon no more than OFF_BOARD_ARC_NM outside the
    true shape, so a pad is never called on the board because a curve was cut short."""
    outers, holes = board_outline(pcbnew, board)
    if not outers:
        return []
    enabled = board.GetEnabledLayers()
    out = []
    for pad in board.GetPads():
        if pad.GetNetCode() <= 0:
            continue
        box = pad.GetBoundingBox()
        slack = OFF_BOARD_ARC_NM + 1
        rect = [(box.GetLeft() - slack, box.GetTop() - slack), (box.GetRight() + slack, box.GetTop() - slack),
                (box.GetRight() + slack, box.GetBottom() + slack), (box.GetLeft() - slack, box.GetBottom() + slack)]
        # A pad whose box is clear of every edge is wholly on one side: no polygon is needed.
        why = pad_place(outers, holes, [rect])
        if why and why != OFF_BOARD_WHY[0]:
            polys, seen = [], set()
            for layer in pad.GetLayerSet().CuStack():
                if not enabled.Contains(layer):
                    continue
                shape = pcbnew.SHAPE_POLY_SET()
                pad.TransformShapeToPolygon(shape, layer, 0, OFF_BOARD_ARC_NM, pcbnew.ERROR_OUTSIDE)
                for i in range(shape.OutlineCount()):
                    ring = _ring(shape.Outline(i))
                    if tuple(ring) not in seen:
                        seen.add(tuple(ring))
                        polys.append(ring)
            why = pad_place(outers, holes, polys)
        if why:
            fp, pos = pad.GetParentFootprint(), pad.GetPosition()
            out.append((pad, {"pad": "%s-%s" % (fp.GetReference() if fp else "", pad.GetNumber()),
                              "net": pad.GetNetname(), "why": why,
                              "x_mm": round(pos.x / 1e6, 4), "y_mm": round(pos.y / 1e6, 4)}))
    return out


def zone_fill_snapshot(board_path):
    """Read one saved refill. Do not ask KiCad to refill the board again."""
    if use_no_swig():
        raise RuntimeError("the copper comparison needs the KiCad 10.0.9 Python module")
    api = _pcbnew()
    if api.GetBuildVersion().split("-")[0] != "10.0.9":
        raise RuntimeError("the copper comparison needs KiCad 10.0.9")
    board = api.LoadBoard(board_path)
    if not board:
        raise ValueError("KiCad cannot open the saved board")
    board.BuildConnectivity()
    connectivity = board.GetConnectivity()
    fills = defaultdict(api.SHAPE_POLY_SET)
    drops = defaultdict(api.SHAPE_POLY_SET)
    drop_outlines = defaultdict(api.SHAPE_POLY_SET)
    for zone in board.Zones():
        if zone.GetIsRuleArea():
            continue
        for layer in zone.GetLayerSet().CuStack():
            key = board.GetLayerName(layer), zone.GetNetname()
            fill = zone.GetFilledPolysList(layer)
            fills[key].Append(fill)
            if zone.IsTeardropArea():
                drops[key].Append(fill)
                drop_outlines[key].Append(zone.Outline())
    # Take the union once per net and layer. Keep the holes in the thermal reliefs.
    for shapes in (fills, drops, drop_outlines):
        for poly in shapes.values():
            poly.Simplify()

    # Keep the fill separate. Other copper can cover a change in a fill.
    copper = defaultdict(api.SHAPE_POLY_SET)
    for key, poly in fills.items():
        copper[key].Append(poly)
    max_error = board.GetDesignSettings().m_MaxError
    for track in board.GetTracks():
        for layer in track.GetLayerSet().CuStack():
            if track.Type() != api.PCB_VIA_T or track.FlashLayer(layer):
                poly = copper[board.GetLayerName(layer), track.GetNetname()]
                track.TransformShapeToPolygon(poly, layer, 0, max_error, api.ERROR_INSIDE)

    pads = {}
    contacts = []
    for pad in board.GetPads():
        layers = list(pad.GetLayerSet().CuStack())
        if not layers:
            continue
        pos = pad.GetPosition()
        name = f"{pad.GetParentFootprint().GetReference()} pad {pad.GetNumber()}"
        key = pad.GetNetname(), name, pos.x, pos.y
        pads[int(pad.this)] = (pad, (*key, tuple(board.GetLayerName(i) for i in layers)))
        for layer in layers:
            if not pad.FlashLayer(layer):
                continue
            layer_name = board.GetLayerName(layer)
            poly = copper[layer_name, pad.GetNetname()]
            pad.TransformShapeToPolygon(poly, layer, 0, max_error, api.ERROR_INSIDE)
            fill = fills.get((layer_name, pad.GetNetname()))
            if fill and fill.Collide(pad.GetEffectiveShape(layer)):
                contacts.append((*key, (layer_name,)))
    for poly in copper.values():
        poly.Simplify()

    # A pointer identifies a pad only in this board. Compare physical pad keys across boards.
    groups = []
    remaining = set(pads)
    for address, (pad, _) in pads.items():
        if address in remaining:
            members = {int(i.this) for i in connectivity.GetConnectedItems(pad)
                       if i.Type() == api.PCB_PAD_T and int(i.this) in pads}
            members.add(address)
            remaining.difference_update(members)
            groups.append(tuple(sorted(pads[i][1] for i in members)))
    return {"copper": dict(copper), "zone": dict(fills), "teardrop": dict(drops), "teardrop outline": dict(drop_outlines),
            "pad contact": sorted(contacts), "pad group": sorted(groups)}


def _polygon_difference(before, after, kinds):
    for kind in kinds:
        left, right = before[kind], after[kind]
        for key in sorted(left.keys() | right.keys()):
            delta = _pcbnew().SHAPE_POLY_SET()
            empty = _pcbnew().SHAPE_POLY_SET()
            delta.BooleanXor(left.get(key, empty), right.get(key, empty))
            if delta.OutlineCount():
                point = delta.Outline(0).CPoint(0)
                return dict(kind=kind, layer=key[0], net=key[1], x_nm=point.x, y_nm=point.y, object=kind)
            if key not in left or key not in right:
                raise ValueError(f"an empty {kind} changed on {key[0]} net {key[1]}")
    return None


def first_fill_difference(before, after):
    """Locate the first change in the copper or the pad connections, in nanometers."""
    change = _polygon_difference(before, after, ("teardrop", "teardrop outline", "zone"))
    if change:
        return change
    for kind in ("pad contact", "pad group"):
        left, right = Counter(before[kind]), Counter(after[kind])
        if left != right:
            change = min((left - right) or (right - left))
            net, name, x, y, layers = change[0] if kind == "pad group" else change
            return dict(kind=kind, layer=", ".join(layers), net=net, x_nm=x, y_nm=y, object=name)
    return _polygon_difference(before, after, ("copper",))


def connection_counts(board_path, refill=False, reader=None):
    """A board's unrouted connections (ratsnest edges) as KiCad's connectivity counts them:
    {"unconnected": between pads on the board, "unconnected_all": every pad counted (the count
    before plan item 36), "off_board_pads": the pads left out, "unconnected_source": the method}.
    The pads off the board are taken off their nets in the loaded copy only; nothing is written.

    The method is "pcbnew" for the count of KiCad's Python module. Without that module it is
    "kicad-cli" for a complete list in the DRC report. It is "geometry" where KiCad cut that list
    short (video: 499 listed of 1458) and tools/kicad_noswig.py counted the board's copper."""
    if use_no_swig(reader):
        return _noswig().connection_counts(board_path, refill=refill, run_hidden_fn=run_hidden,
                                           copy_rules_fn=copy_project_rules, pad_place_fn=pad_place)
    pcbnew = _pcbnew()
    board = pcbnew.LoadBoard(board_path)
    if refill and board.Zones():
        pcbnew.ZONE_FILLER(board).Fill(board.Zones())
    return dict(count_without_off_board(board, off_board_pads(pcbnew, board)), unconnected_source="pcbnew")


def count_without_off_board(board, off, per_net=False):
    """Count before and after disconnecting pads in memory. For a gap report, measure
    each affected net's contribution separately, including changes to its ratsnest tree."""
    board.BuildConnectivity()
    every = board.GetConnectivity().GetUnconnectedCount(False)
    groups = {}
    for pad, entry in off:
        net = plain_net_name(entry["net"]) if per_net else ""
        groups.setdefault(net, []).append(pad)
    after = every
    deltas = {}
    for net, pads in groups.items():
        for pad in pads:
            pad.SetNetCode(0)
        board.BuildConnectivity()
        remaining = board.GetConnectivity().GetUnconnectedCount(False)
        deltas[net] = after - remaining
        after = remaining
    counts = {"unconnected": after, "unconnected_all": every, "off_board_pads": [entry for _, entry in off]}
    if per_net:
        counts["excluded_by_net"] = deltas
    return counts


def unconnected_count(board_path, refill=False, off_board=True, reader=None):
    """Unrouted connections of a board as KiCad counts them, between pads on the board; with
    off_board=False, between all pads (the count before plan item 36)."""
    return connection_counts(board_path, refill, reader=reader)["unconnected" if off_board else "unconnected_all"]


def score(baseline_unconnected, routed_unconnected, off_board=None, count_method=None):
    """Routed connections as KiCad counts them: the stripped board's unrouted connections minus
    those left on the routed board. The same measure for every router. `off_board` is the
    number of connections left out of both counts because they end on a pad off the board
    (plan item 36); a score without the field was counted the old way, every pad included.
    `count_method` names the method of each of the two counts (see connection_counts)."""
    out = {"connections": baseline_unconnected, "routed": baseline_unconnected - routed_unconnected,
           "unconnected": routed_unconnected,
           "percent": round(100.0 * (baseline_unconnected - routed_unconnected) / baseline_unconnected, 2)
           if baseline_unconnected else 100.0}
    if off_board is not None:
        out["off_board"] = off_board
    if count_method is not None:
        out["count_method"] = count_method
    return out


def _pad_key(name):
    """A pad name as both sides can spell it: KiCad's DSN export adds @N to a repeated pin."""
    ref, _, pin = name.rpartition("-")
    return "%s-%s" % (ref, pin.split("@", 1)[0])


def off_board_agreement(kicad_pads, report):
    """Do KiCad's geometry and the router's report name the same pads off the board? Returns
    {"router_agrees": bool, "only_kicad": [...], "only_router": [...]}, or None for a report
    without the field (another router, or a hyperroute from before plan item 36). The router
    sees only nets with a pad in the DSN, and KiCad's export rounds coordinates, so a pad
    within a micrometre of the outline can differ: the row says so and the gate fails on it."""
    if report is None or "off_board_pads" not in report:
        return None
    ours = sorted(_pad_key(p["pad"]) for p in kicad_pads)
    theirs = sorted(_pad_key(p["pad"]) for p in report["off_board_pads"])
    only_kicad, only_router = list(ours), []
    for name in theirs:
        if name in only_kicad:
            only_kicad.remove(name)
        else:
            only_router.append(name)
    return {"router_agrees": not only_kicad and not only_router, "only_kicad": only_kicad, "only_router": only_router}


def scored(stripped, routed, refill_stripped, refill_routed, report=None, reader=None):
    """(score, off_board) of a routed board against its stripped copy, by plan item 36's
    count. off_board is {"connections", "pads", and off_board_agreement's fields if the router
    reported its own set}. A router that ran copper to a pad off the board earns nothing for
    it: the pad is on no net in either count. Its violations there still count."""
    base = connection_counts(stripped, refill=refill_stripped, reader=reader)
    after = connection_counts(routed, refill=refill_routed, reader=reader)
    left_out = base["unconnected_all"] - base["unconnected"]
    off = {"connections": left_out, "pads": base["off_board_pads"]}
    off.update(off_board_agreement(base["off_board_pads"], report) or {})
    method = {"connections": base["unconnected_source"], "unconnected": after["unconnected_source"]}
    return score(base["unconnected"], after["unconnected"], off_board=left_out, count_method=method), off


def copper_stats(board_path, reader=None):
    """Track count, total track length (mm) and via count of a board."""
    if use_no_swig(reader):
        return _noswig().copper_stats(board_path)
    pcbnew = _pcbnew()
    board = pcbnew.LoadBoard(board_path)
    tracks = vias = 0
    length = 0.0
    for t in board.GetTracks():
        if t.GetClass() == "PCB_VIA":
            vias += 1
        else:
            tracks += 1
            length += t.GetLength() / 1e6
    return {"tracks": tracks, "track_mm": round(length, 1), "vias": vias}


def original_routing(board_path, reader=None):
    """The routing the board came with: copper_stats() of the board as given, plus
    "unconnected", the connections KiCad still counts open on it (its pours as the file has
    them filled), and "unconnected_source", the method of that count. None if the board has no
    track and no via."""
    copper = copper_stats(board_path, reader=reader)
    if not copper["tracks"] and not copper["vias"]:
        return None
    counts = connection_counts(board_path, reader=reader)
    return dict(copper, unconnected=counts["unconnected"], unconnected_source=counts["unconnected_source"])


# A net whose tracks total less than this may be all neck-down (a short hop between fine-pitch
# pads), so it can't be held to having some track at full class width.
CLASS_WIDTH_MIN_MM = 2.5


def class_track_widths(board_path):
    """{net class name: track width in nm} from the board's .kicad_pro ({} if none)."""
    try:
        with open(os.path.splitext(board_path)[0] + ".kicad_pro", encoding="utf-8") as f:
            classes = json.load(f)["net_settings"]["classes"]
    except (OSError, KeyError, ValueError, TypeError):
        return {}
    return {c["name"]: int(round(c["track_width"] * 1e6)) for c in classes if "name" in c and "track_width" in c}


def class_width_issues(board_path, tracks=None, widths=None, reader=None):
    """Nets whose net class asks for wider tracks than the board's narrowest class but that have
    no track at that width: the class width was ignored. (Neck-down near pads is allowed, so
    narrower tracks alone are not an issue; KiCad's DRC doesn't check class widths at all.)
    `tracks` (net, class, width nm, length mm) and `widths` default to what the board has."""
    if widths is None:
        widths = class_track_widths(board_path)
    if tracks is None:
        if use_no_swig(reader):
            tracks = _noswig().class_width_tracks(board_path)
        else:
            pcbnew = _pcbnew()
            board = pcbnew.LoadBoard(board_path)
            tracks = [(t.GetNetname(), t.GetNet().GetNetClassName(), t.GetWidth(), t.GetLength() / 1e6)
                      for t in board.GetTracks() if t.GetClass() == "PCB_TRACK" and t.GetNetname()]
    per_net = {}
    for net, cls, width, length in tracks:
        if cls not in widths:
            # A net in several classes ("A,B"): hold it to the narrowest of them, so a
            # priority KiCad applies between them can never make this check too strict.
            parts = [widths[c] for c in cls.split(",") if c in widths]
            if "," not in cls or not parts:
                continue  # a class the project doesn't list: nothing to hold it to
            widths = dict(widths, **{cls: min(parts)})
        e = per_net.setdefault(net, {"len": 0.0, "max_w": 0, "class_w": widths[cls]})
        e["len"] += length
        e["max_w"] = max(e["max_w"], width)
    if not per_net:
        return []
    # The narrowest class the project defines, whether or not any of its nets has tracks.
    narrowest = min(min(widths.values()), min(e["class_w"] for e in per_net.values()))
    issues = []
    for name, e in sorted(per_net.items()):
        if e["class_w"] > narrowest and e["len"] >= CLASS_WIDTH_MIN_MM and e["max_w"] < e["class_w"]:
            issues.append("%s: widest track %.3f mm, class width %.3f mm" % (name, e["max_w"] / 1e6, e["class_w"] / 1e6))
    return issues


def session_usable(ses):
    return os.path.exists(ses) and os.path.getsize(ses) > 0


def file_sha256(path):
    """Return the lowercase SHA-256 hex digest of an existing file, or None."""
    if not path or not os.path.isfile(path):
        return None
    digest = hashlib.sha256()
    try:
        with open(path, "rb") as f:
            for chunk in iter(lambda: f.read(65536), b""):
                digest.update(chunk)
    except OSError:
        return None
    return digest.hexdigest()


_DSN_HEADER_RE = re.compile(rb'^(\(pcb[ \t]+)(?:"([^"\r\n]*)"|([^\s()\r\n]+))(\r?\n)')

KICAD_DEMO_ROOTS = (
    "/usr/share/kicad/demos",
    "/usr/local/share/kicad/demos",
    "C:/Program Files/KiCad/10.0/share/kicad/demos",
    "/Library/Application Support/kicad/demos",
    "/Applications/KiCad/KiCad.app/Contents/SharedSupport/demos",
)

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def canonical_dsn_sha256(path):
    """SHA-256 of a Specctra DSN with only the directory prefix in its `(pcb ...)` header
    stripped, so exporting the same board into different output directories gives one hash."""
    if not path or not os.path.isfile(path):
        return None
    try:
        with open(path, "rb") as f:
            data = f.read()
    except OSError:
        return None

    def _strip_dir(m):
        quoted = m.group(2) is not None
        raw = m.group(2) if quoted else m.group(3)
        base = raw.rsplit(b"/", 1)[-1].rsplit(b"\\", 1)[-1]
        tok = b'"' + base + b'"' if quoted else base
        return m.group(1) + tok + m.group(4)

    data = _DSN_HEADER_RE.sub(_strip_dir, data, count=1)
    return hashlib.sha256(data).hexdigest()


def find_demo_root(demos_dir=None):
    """Return the directory holding KiCad's bundled demos, or None if unavailable."""
    candidates = []
    if demos_dir:
        candidates.append(demos_dir)
    env_dir = os.environ.get("KICAD_DEMOS_DIR")
    if env_dir:
        candidates.append(env_dir)
    candidates.extend(KICAD_DEMO_ROOTS)
    for root in candidates:
        if root and os.path.isdir(root):
            return root
    return None


def _rel_if_under(path, root):
    if not path or not root:
        return None
    real_path = os.path.realpath(path) if os.path.exists(path) else os.path.abspath(path)
    real_root = os.path.realpath(root) if os.path.exists(root) else os.path.abspath(root)
    try:
        if os.path.commonpath([real_path, real_root]) != real_root:
            return None
    except ValueError:
        return None
    rel = os.path.relpath(real_path, real_root).replace("\\", "/")
    return "" if rel == "." else rel


def portable_input_path(path, *, repo_root=None, demos_dir=None, outdir=None):
    """Turn a local file path into a checkout-portable token without user home paths.

    Order of tokens: `{outdir}/...`, `{kicad_demos}/...`, repo-relative POSIX path, or a
    home-sanitized POSIX path (`~/...`).
    """
    if outdir:
        rel = _rel_if_under(path, outdir)
        if rel is not None:
            return "{outdir}" if not rel else "{outdir}/" + rel
    demo_roots = []
    if demos_dir:
        demo_roots.append(demos_dir)
    env_dir = os.environ.get("KICAD_DEMOS_DIR")
    if env_dir:
        demo_roots.append(env_dir)
    demo_roots.extend(KICAD_DEMO_ROOTS)
    for root in demo_roots:
        rel = _rel_if_under(path, root)
        if rel is not None:
            return "{kicad_demos}" if not rel else "{kicad_demos}/" + rel
    root = repo_root or REPO_ROOT
    rel = _rel_if_under(path, root)
    if rel is not None:
        return rel
    return sanitize_provenance_path(path)


def _option_file_path(token):
    """Return `(flag_prefix, file_path)` if `token` names an existing file, else None."""
    if token.startswith("--") and "=" in token:
        flag, rhs = token.split("=", 1)
        if rhs and os.path.isfile(rhs):
            return flag + "=", rhs
        return None
    if token.startswith("-"):
        return None
    if ("/" in token or "\\" in token or "." in token) and os.path.isfile(token):
        return "", token
    return None


def portable_run_command(board_path, router_args, *, keep_pours=False, no_swig=False,
                         schematic_parity=False, route_timeout=None, repo_root=None,
                         demos_dir=None):
    """Return `(argv, option_file_inputs)` for repeating a `kicad_roundtrip.py run` invocation."""
    cmd = ["python3", "tools/kicad_roundtrip.py"]
    if no_swig:
        cmd.append("--no-swig")
    if schematic_parity:
        cmd.append("--schematic-parity")
    cmd += [
        "run",
        portable_input_path(board_path, repo_root=repo_root, demos_dir=demos_dir),
        "{outdir}",
        "{router}",
    ]
    if keep_pours:
        cmd.append("--keep-pours")
    if route_timeout is not None:
        cmd += ["--route-timeout", str(route_timeout)]
    option_files = {}
    for token in router_args:
        found = _option_file_path(token)
        if found is not None:
            prefix, fpath = found
            digest = file_sha256(fpath)
            portable = portable_input_path(fpath, repo_root=repo_root, demos_dir=demos_dir)
            if digest:
                option_files[portable] = digest
            cmd.append(prefix + portable)
        else:
            cmd.append(sanitize_provenance_path(token))
    return cmd, option_files


def collect_run_inputs(board_path, dsn_path=None, option_file_inputs=None, *,
                       repo_root=None, demos_dir=None, outdir=None):
    """Return sorted `{portable_path: sha256}` for the board, companion rules, option files, and DSN."""
    inputs = {}
    stem = os.path.splitext(board_path)[0]
    for path in (board_path, stem + ".kicad_pro", stem + ".kicad_dru"):
        digest = file_sha256(path)
        if digest:
            key = portable_input_path(path, repo_root=repo_root, demos_dir=demos_dir)
            inputs[key] = digest
    for key, digest in (option_file_inputs or {}).items():
        if digest:
            inputs[key] = digest
    if dsn_path:
        dsn_digest = canonical_dsn_sha256(dsn_path)
        if dsn_digest:
            key = portable_input_path(dsn_path, repo_root=repo_root, demos_dir=demos_dir, outdir=outdir)
            inputs[key] = dsn_digest
    return {k: inputs[k] for k in sorted(inputs)}


def _per_net_open_counts(board, excluded):
    counts = {}
    for net, (_, items, clusters) in _noswig()._copper_clusters(board, excluded).items():
        pieces = sum(len(cluster) > 1 or items[cluster[0]].kind != "fill" for cluster in clusters)
        opens = max(0, pieces - 1)
        name = plain_net_name(net)
        counts[name] = counts.get(name, 0) + opens
    return counts


def per_net_results(stripped_path, routed_path, *, refill_stripped=False, refill_routed=False):
    """Return sorted `{net: {connections, routed, open, status}}` for every routable net,
    or None if either file is not a KiCad board (e.g. stubbed unit-test fixtures)."""
    if not (stripped_path and routed_path and os.path.isfile(stripped_path) and os.path.isfile(routed_path)):
        return None
    with open(stripped_path, encoding="utf-8") as f:
        stripped_text = f.read()
    with open(routed_path, encoding="utf-8") as f:
        routed_text = f.read()
    if not stripped_text.lstrip().startswith("(kicad_pcb") or not routed_text.lstrip().startswith("(kicad_pcb"):
        return None
    noswig = _noswig()
    sb = noswig.parse_board(stripped_text, board_path=stripped_path)
    if refill_stripped and any(not z["is_rule_area"] and z["net"] for z in sb["zones"]):
        sb = noswig.read_for_scoring(stripped_path, refill=True)["board"]
    off_s = noswig.off_board_pads_from_board(sb, pad_place)
    excl_s = frozenset(i for i, p in enumerate(sb["pads"]) if id(p) in {id(x) for x, _ in off_s})
    before = _per_net_open_counts(sb, excl_s)

    rb = noswig.parse_board(routed_text, board_path=routed_path)
    if refill_routed and any(not z["is_rule_area"] and z["net"] for z in rb["zones"]):
        rb = noswig.read_for_scoring(routed_path, refill=True)["board"]
    off_r = noswig.off_board_pads_from_board(rb, pad_place)
    excl_r = frozenset(i for i, p in enumerate(rb["pads"]) if id(p) in {id(x) for x, _ in off_r})
    after = _per_net_open_counts(rb, excl_r)

    nets = {}
    for net in sorted(set(before) | set(after)):
        conns = before.get(net, 0)
        opens = after.get(net, 0)
        if conns == 0 and opens == 0:
            continue
        routed_n = max(0, conns - opens)
        status = "routed" if opens == 0 else ("partial" if routed_n > 0 else "unrouted")
        nets[net] = {"connections": conns, "routed": routed_n, "open": opens, "status": status}
    return nets


def _provenance_prefix_forms(raw):
    """Return slash-normalized prefix candidates (without trailing slash) for `raw`."""
    s = str(raw)
    if not s:
        return ()
    forms = []
    lit = s.replace("\\", "/").rstrip("/")
    if lit:
        forms.append(lit)
    has_win_drive = len(s) >= 2 and s[0].isalpha() and s[1] == ":"
    if not (os.name != "nt" and has_win_drive):
        resolved = os.path.abspath(s).replace("\\", "/").rstrip("/")
        if resolved and resolved not in forms:
            forms.append(resolved)
    return tuple(forms)


def _match_provenance_prefix(text, prefix):
    """Return the remaining suffix if slash-normalized `text` matches `prefix` on a path boundary."""
    if not prefix:
        return None
    if text.startswith(prefix):
        rest = text[len(prefix):]
    elif (len(text) >= 2 and len(prefix) >= 2
          and text[0].isalpha() and text[1] == ":"
          and prefix[0].isalpha() and prefix[1] == ":"
          and text[0].lower() == prefix[0].lower()
          and text[2:].startswith(prefix[2:])):
        rest = text[len(prefix):]
    else:
        return None
    if not rest or rest.startswith("/"):
        return rest
    return None


def sanitize_provenance_path(value, replacements=()):
    """Normalize local user-home and temporary paths in provenance records."""
    if value is None:
        return None
    text = str(value)
    if text.startswith("-") and "=" in text:
        flag, rhs = text.split("=", 1)
        return flag + "=" + sanitize_provenance_path(rhs, replacements)
    text = text.replace("\\", "/")
    for raw, token in replacements:
        if not raw:
            continue
        for norm in _provenance_prefix_forms(raw):
            rest = _match_provenance_prefix(text, norm)
            if rest is not None:
                text = token + rest
                break
    home = os.path.expanduser("~").replace("\\", "/").rstrip("/")
    if home and home != "~":
        rest = _match_provenance_prefix(text, home)
        if rest is not None:
            text = "~" + rest
    return text


def sanitize_provenance_command(argv, replacements=()):
    """Return a sanitized copy of an argv list for provenance logging."""
    return [sanitize_provenance_path(tok, replacements) for tok in argv]


def _external_binary_path(kind, cmd):
    """Identify the primary binary, jar, or script file for an external router command."""
    if not cmd:
        return None
    if kind == "freerouting" and "-jar" in cmd:
        idx = cmd.index("-jar")
        if idx + 1 < len(cmd):
            return cmd[idx + 1]
    if "--engine" in cmd:
        idx = cmd.index("--engine")
        if idx + 1 < len(cmd):
            return cmd[idx + 1]
    if "-jar" in cmd:
        idx = cmd.index("-jar")
        if idx + 1 < len(cmd):
            return cmd[idx + 1]
    exe = cmd[0]
    base = os.path.basename(exe).lower()
    if base.startswith("python") and len(cmd) > 1 and not cmd[1].startswith("-"):
        return cmd[1]
    if os.path.isfile(exe):
        return exe
    return shutil.which(exe) or exe


def _infer_external_backend(kind, cmd):
    """Infer a compute backend label for an external router invocation."""
    if kind == "freerouting" or "-jar" in cmd:
        return "jvm"
    if any("tscircuit_bridge.py" in str(tok) for tok in cmd):
        return "node"
    if "--backend" in cmd:
        idx = cmd.index("--backend")
        if idx + 1 < len(cmd):
            return str(cmd[idx + 1])
    return "cpu"


def diagnose_java_error(stderr):
    """Give the Java versions for a jar that the user supplied directly."""
    match = re.search(r"class file version (\d+)\.\d+.*?up to (\d+)\.\d+", stderr or "", re.DOTALL)
    if match:
        required, installed = (int(value) - 44 for value in match.groups())
        if required > installed > 0:
            return f"The jar requires Java {required}. The selected runtime is Java {installed}."
    return None


def _infer_external_shims(cmd):
    """Detect known wrapper shims from an external router command."""
    shims = []
    if any("tscircuit_bridge.py" in str(tok) for tok in cmd):
        shims.append("tscircuit_srj_bridge")
    return shims


def _load_runner_provenance(report_path):
    """Read a runner-authored provenance JSON file when present and well-formed."""
    if not report_path or not os.path.isfile(report_path):
        return None
    try:
        with open(report_path, encoding="utf-8") as f:
            data = json.load(f)
    except (OSError, ValueError):
        return None
    if isinstance(data, dict) and isinstance(data.get("stages"), list) and "backend" in data:
        return data
    return None


def build_external_provenance(kind, cmd, code, timed_out, elapsed, refill_routed,
                              output_usable, report_path=None):
    """Build a uniform provenance record for an external router run."""
    zone_refill = "bench_kicad_pipeline" if refill_routed else "none"
    loaded = _load_runner_provenance(report_path)
    if loaded is not None:
        prov = dict(loaded)
        prov.setdefault("backend", _infer_external_backend(kind, cmd))
        prov.setdefault("binary_path", sanitize_provenance_path(_external_binary_path(kind, cmd)))
        prov.setdefault("binary_sha256", None)
        prov.setdefault("shims", [])
        prov.setdefault("format_downgrade", None)
        prov["zone_refill"] = prov.get("zone_refill") or zone_refill
        if not output_usable and not prov.get("failed_stage"):
            prov["failed_stage"] = "route"
        return prov
    binary = _external_binary_path(kind, cmd)
    shims = _infer_external_shims(cmd)
    failed_stage = None if (output_usable and (code == 0 or kind.startswith("template") or timed_out)) else "route"
    return {
        "backend": _infer_external_backend(kind, cmd),
        "binary_path": sanitize_provenance_path(binary),
        "binary_sha256": file_sha256(binary),
        "stages": [{
            "stage": "route",
            "command": sanitize_provenance_command(cmd),
            "exit_code": code,
            "timed_out": bool(timed_out),
            "seconds": round(elapsed, 3),
            "shims": list(shims),
        }],
        "failed_stage": failed_stage,
        "shims": shims,
        "format_downgrade": None,
        "zone_refill": zone_refill,
    }


def finish_routed_board(stripped, routed, reader=None):
    """For a router that wrote a board: drop the temporary keepouts the stripped board carried
    (as import_ses does) and give the board the project's rules."""
    if use_no_swig(reader):
        return _noswig().finish_routed_board(stripped, routed, copy_rules_fn=copy_project_rules)
    pcbnew = _pcbnew()
    board = pcbnew.LoadBoard(routed)
    for zone in list(board.Zones()):
        if _temporary_graphic_zone(zone):
            board.Delete(zone)
    if not pcbnew.SaveBoard(routed, board):
        raise SystemExit("SaveBoard failed")
    copy_project_rules(stripped, routed)


def same_project_rules(source, *copies):
    """Check both the presence and the bytes of each companion file."""
    for ext in (".kicad_pro", ".kicad_dru"):
        paths = [Path(p).with_suffix(ext) for p in (source, *copies)]
        original = paths[0].read_bytes() if paths[0].exists() else None
        if any((p.read_bytes() if p.exists() else None) != original for p in paths[1:]):
            return False
    return True


def selected_fab_changes(report):
    """Ignore refused requests and the nets of a discarded pass."""
    selected = {plain_net_name(n) for n in report["escalated_nets"]}
    changes = {}
    for entry in report.get("escalation_report", {}).get("entries", []):
        name = plain_net_name(entry["net_name"])
        if not entry["accepted"] or name not in selected:
            continue
        dims = {}
        for dim in ("width", "clearance", "via_diameter", "via_drill"):
            before = entry["original_" + dim + "_um"]
            after = entry["effective_" + dim + "_um"]
            if before != after:
                dims[dim] = [before, after]
        if dims:
            changes[name] = dims
    return changes


def attribute_fab_error(violation, changes):
    """A dimension match explains an error. It never removes the error."""
    kind = violation["type"]
    nets = sorted({m[1] for item in violation["items"] if (m := _ITEM_NET.search(item["description"]))})
    related = [name for name in nets if name in changes]
    dim = {"track_width": "width", "clearance": "clearance"}.get(kind)
    actual = re.search(r"\bactual (\d+(?:\.\d+)?) mm\b", violation["description"])
    matches = []
    if dim and actual:
        um = float(actual[1]) * 1000
        # KiCad prints four decimal places in mm. Allow half of the last digit.
        for name in related:
            if dim in changes[name]:
                before, after = changes[name][dim]
                if after - 0.05 <= um < before and after < before:
                    matches.append(name)
    return {"type": kind, "description": violation["description"], "nets": nets,
            "changed_nets": related, "dimension": dim, "matches": matches,
            "cause": "disclosed-size" if matches else "rule-breach"}


def fab_request(args, report=None):
    """Use the last tier option, as the CLI does. A saved plan can supply the tier."""
    for index in range(len(args) - 1, -1, -1):
        if args[index] == "--fab-tier":
            return (args[index + 1].lower() if index + 1 < len(args) else "") or "unknown"
    if "--strict-sizes" in args:
        return "none"
    tier = (report or {}).get("rule_checks", {}).get("requested_tier")
    if "--plan" in args:
        return tier or "unknown"
    return tier if tier != "none" else None


def fab_exit(rows):
    return max((r.get("fab_check", {}).get("exit_code", 0) for r in rows), default=0)


def evaluate_fab_rules(row, tier, rules_match):
    """Keep the CLI result separate from the result of the native check."""
    report = row.get("router") or {}
    checks = report.get("rule_checks", {})
    result = {"requested_tier": tier, "original_kicad_drc": "unchecked",
              "routing_rules": "unknown", "verdict": "incomplete", "exit_code": 2,
              "changes_um": {}, "findings": [], "class_width_issues": row.get("class_width_issues")}
    if (result["class_width_issues"] or row.get("router_exit") == 3 or report.get("verdict") == "drc-failed"
            or checks.get("router_original_findings") or checks.get("router_disclosed_findings")):
        result.update(verdict="drc-failed", exit_code=3)
    disclosed = "escalated_nets" in report and "used_fab_floor_escalation" in report
    if disclosed:
        result["changes_um"] = selected_fab_changes(report)
        result["routing_rules"] = "disclosed" if report["escalated_nets"] else "strict"
    if not rules_match or "drc" not in row or "unrouted_baseline" not in row:
        return result
    for key in ("drc", "unrouted_baseline"):
        path = row[key].get("report")
        if row[key].get("incomplete") or not path or not Path(path).is_file():
            return result
        with open(path, encoding="utf-8") as f:
            raw = json.load(f)
        if raw != row[key].get("physical_report"):
            return result
        if drc_summary(raw, path)["signatures"] != row[key].get("signatures"):
            return result
        if key == "drc":
            routed = raw["violations"]
    fresh, _ = drc_comparison(row)
    if fresh is None or row.get("new_violations") != fresh:
        return result
    result["original_kicad_drc"] = "failed" if fresh else "passed"
    # Match the excess rows from the end. The first copies cancel.
    remaining = Counter(fresh)
    for violation in reversed(routed):
        signature = violation_signature(violation, row["drc"]["physical_report"]["coordinate_units"])
        if not remaining[signature]:
            continue
        remaining[signature] -= 1
        result["findings"].append(dict(attribute_fab_error(violation, result["changes_um"]), signature=signature))
    result["findings"].reverse()
    # KiCad DRC does not check the class width. The project gate does.
    if fresh:
        result.update(verdict="drc-failed", exit_code=3)
    elif (tier in ("none", "standard", "advanced", "hdi") and disclosed
          and result["exit_code"] != 3 and result["class_width_issues"] == []
          and bool(report["used_fab_floor_escalation"]) == bool(report["escalated_nets"])
          and (tier != "none" or not report["escalated_nets"])
          and checks.get("requested_tier", tier) == tier
          and checks.get("routing_rules", result["routing_rules"]) == result["routing_rules"]
          and checks.get("escalated_nets", report["escalated_nets"]) == report["escalated_nets"]
          and report.get("escalation_report", {}).get("fab_tier", tier) == tier
          and len(result["changes_um"]) == len(report["escalated_nets"])
          and not row.get("error") and not row.get("timed_out") and row.get("router_exit") in (0, 2)
          and not report.get("stopped_early") and not report.get("pins_not_found") and not report.get("connections_not_attempted")
          and report.get("connections") is not None and report["connections"] == report.get("connections_routed")
          and row.get("off_board", {}).get("router_agrees") is not False and row.get("score", {}).get("unconnected") == 0):
        result.update(verdict="complete-escalated" if result["changes_um"] else "complete-clean", exit_code=0)
    return result


RUN_FILE_SCHEMA = 1


def router_sha256(router):
    """The SHA-256 of a router program, given as a path or as a command on PATH; None if absent."""
    return file_sha256(router) or file_sha256(shutil.which(router))


def schematic_copy(outdir, name):
    """The board path that has the schematic of the run `name` next to it. No board is there. The folder
    is for one board, because two projects can have different sheets with one file name."""
    return os.path.join(outdir, name + ".schematic", name + ".kicad_pcb")


def keep_schematic(board_path, outdir, name, sheet_root=None):
    """Copy the schematic next to `board_path`, with its sheets and project, for a review record.
    Return the paths of the copied sheets and project."""
    target = schematic_copy(outdir, name)
    folder, stem = os.path.dirname(target), os.path.splitext(target)[0]

    def sheets():
        return [os.path.join(folder, s["file"]) for s in _noswig().inspect_schematic_schema(target)["sheets"]]

    if Path(folder).is_symlink() or Path(stem + ".kicad_sch").is_symlink():
        raise SystemExit("The schematic copy cannot be a symbolic link.")
    if same_file(os.path.splitext(board_path)[0] + ".kicad_sch", stem + ".kicad_sch"):
        raise SystemExit("refusing to overwrite the source schematic")
    for path in sheets():  # an old sheet must not replace one that the project does not have now
        _remove(path)
    try:
        if sheet_root is not None:
            if not _noswig().stage_erc_sheets(board_path, target, sheet_root):
                return []
        elif not _noswig().copy_companion_schematics(board_path, target):
            return []
    except (ValueError, RuntimeError) as exc:
        raise SystemExit(f"Cannot copy the schematic for ERC. {exc}") from exc
    except OSError as exc:  # the route is complete, and the record names each sheet that the copy does not have
        if sheet_root is not None:
            raise SystemExit(f"Cannot copy the schematic for ERC. {exc.strerror}") from exc
        print(f"warning: cannot copy the schematic for the review record: {exc.strerror}", file=sys.stderr)
    copy_project_rules(board_path, target)
    return sheets() + [stem + ".kicad_pro"]


def write_run_file(path, board_path, router, rule_options, router_options, result, files):
    """Save what a review record needs and the router's report does not have (plan item 277): the
    options, KiCad's connection counts, the hash of the router, and the hash of each file of the
    run. No absolute path is kept. An option that names a file keeps the file's name and hash."""
    options, option_files = [], []
    for token in router_options:
        flag, sep, value = token.partition("=") if token.startswith("--") else ("", "", token)
        digest = file_sha256(value)
        if digest:
            name = os.path.basename(value)
            option_files.append({"name": name, "sha256": digest})
            token = flag + sep + name
        options.append(sanitize_provenance_path(token))
    data = {
        "schema_version": RUN_FILE_SCHEMA,
        "board": result["board"],
        "source": {"name": os.path.basename(board_path), "sha256": file_sha256(board_path)},
        "router_sha256": router_sha256(router),
        "router_exit": result["router_exit"],
        "timed_out": result["timed_out"],
        "rule_options": list(rule_options),
        "router_options": options,
        "option_files": option_files,
        "score": {k: result["score"].get(k) for k in ("connections", "routed", "unconnected", "off_board")},
        "refill_baseline": result["refill_baseline"],
        "refill_routed": result["refill_routed"],
        "files": {os.path.relpath(f, os.path.dirname(path)).replace(os.sep, "/"): file_sha256(f)
                  for f in files if os.path.isfile(f)},
    }
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(data, f, indent=2, sort_keys=True)
        f.write("\n")


def run(board_path, outdir, router, router_args, keep_pours=False, route_timeout=None, *,
        refill=None, schematic_parity=False, reader=None, erc_sheet_root=None):
    # Wall time of each round-trip stage, seconds (result["stages"]): what a user's run costs
    # beyond routing. "export" loads the board, strips it and writes the DSN; "import" reads
    # the session into the board and saves it; "drc" checks the routed board. The baseline
    # DRC of the unrouted copy and the scoring are bench-only work, listed apart.
    stages = {}
    used_no_swig = use_no_swig(reader)
    t_stage = time.perf_counter()
    if keep_pours:
        stripped, dsn, pour_nets = prepare(board_path, outdir, keep_pours=True, reader=reader)
    else:
        stripped, dsn = prepare(board_path, outdir, reader=reader)
        pour_nets = []
    stages["export"] = round(time.perf_counter() - t_stage, 3)
    name = os.path.splitext(os.path.basename(board_path))[0]
    ses = os.path.join(outdir, name + ".ses")
    report = os.path.join(outdir, name + ".route.json")
    routed = os.path.join(outdir, name + ".routed.kicad_pcb")
    gaps = os.path.join(outdir, name + ".gaps.json")
    run_file = os.path.join(outdir, name + ".run.json")
    for stale in (ses, report, routed, gaps, run_file, os.path.splitext(routed)[0] + ".drc.json"):
        _remove(stale)
    skip = [arg for net in pour_nets for arg in ("--skip-net", net)]
    if "--route-surface" in router_args:
        if router_kind(router) != "hyperroute" or "--pcb-in" in router_args:
            raise ValueError("Use --route-surface with HyperRoute. The harness supplies --pcb-in.")
        rule_options = project_rules(board_path, surface_board=stripped)
    elif router_kind(router) == "hyperroute":
        rule_options = project_rules(board_path)
    else:
        rule_options = []
    kind, cmd = router_command(router, dsn, ses, report, rule_options + skip, router_args,
                               pcb=stripped, pcb_out=routed)
    kelvin = kind == "template-pcb" and "run-kelvin" in cmd
    if kelvin and "--source-board" not in cmd:
        cmd.extend(["--source-board", board_path])
    output = routed if kind == "template-pcb" else ses
    t0 = time.perf_counter()
    code, out, err = run_tree(cmd, route_timeout)
    elapsed = time.perf_counter() - t0
    timed_out = code is None
    stages["route"] = round(elapsed, 3)
    repeat_cmd, option_files = portable_run_command(
        board_path, router_args, keep_pours=keep_pours, no_swig=used_no_swig,
        schematic_parity=schematic_parity, route_timeout=route_timeout,
    )
    run_inputs = collect_run_inputs(board_path, dsn, option_files, outdir=outdir)
    result = {"board": name, "router_kind": kind, "router_exit": code, "route_seconds": round(elapsed, 3),
              "timed_out": timed_out, "router_stderr": (err or "")[-2000:], "router_stdout": (out or "")[-2000:],
              "stages": stages, "command": repeat_cmd, "inputs": run_inputs}
    t_stage = time.perf_counter()
    refill_baseline = keep_pours if refill is None else refill
    # Refill output zones before the benchmark DRC. Keep explicit settings for paired runs.
    refill_routed = True if refill is None else refill
    result.update(refill_baseline=refill_baseline, refill_routed=refill_routed)
    baseline = drc(stripped, os.path.join(outdir, name + ".unrouted.drc.json"), refill=refill_baseline)
    stages["baseline_drc"] = round(time.perf_counter() - t_stage, 3)
    result["unrouted_baseline"] = baseline
    if baseline.get("kicad_version"):
        result["kicad_version"] = baseline["kicad_version"]
    # For a tier, keep the session after exit 3 so KiCad can identify the errors.
    router_report = None
    tier = None
    if kind == "hyperroute":
        if os.path.exists(report) and (code in (0, 2, 3) or timed_out):
            with open(report) as f:
                router_report = json.load(f)
        tier = fab_request(router_args, router_report)
        ok = code in (0, 2) or (tier is not None and code == 3)
    else:
        ok = code == 0 or kind.startswith("template")
    if timed_out:
        ok = True  # a router that keeps its best result on disk is scored with what it has
    usable = session_usable(output)
    if kind != "hyperroute":
        result["provenance"] = build_external_provenance(
            kind, cmd, code, timed_out, elapsed, refill_routed, ok and usable, report_path=report,
        )
        if kelvin:
            from kelvin_adapter import classify_result, verified_output
            ok = code in (0, 2) and verified_output(result["provenance"])
        if result["provenance"].get("outcome") == "time_limit":
            timed_out = True
            result["timed_out"] = True
    if not ok or not usable:
        prov = result.get("provenance") or {}
        prov_outcome = prov.get("outcome")
        if timed_out or prov_outcome == "time_limit":
            result["error"] = "timeout"
        elif prov_outcome == "build_failure":
            result["error"] = "build_failure"
        elif prov_outcome in ("unavailable", "network_block_unavailable", "rule_changed", "source_mutated"):
            result["error"] = prov.get("refusal_reason") or prov_outcome
        elif prov_outcome == "crash":
            sig = prov.get("signal")
            result["error"] = (
                f"crash (signal {sig})" if sig else f"crash (exit {prov.get('exit_code', code)})"
            )
        else:
            result["error"] = prov.get("refusal_reason") or f"router exited with {code}"
            if code > 0 and "-jar" in cmd:
                java_error = diagnose_java_error(err)
                if java_error:
                    result["error"] += f": {java_error}"
        if tier:
            result["fab_check"] = evaluate_fab_rules(dict(result, router=router_report), tier, False)
        return classify_result(result) if kelvin else result
    t_stage = time.perf_counter()
    if kind == "template-pcb":
        finish_routed_board(stripped, routed, reader=reader)
    else:
        import_ses(stripped, ses, routed, reader=reader)
    stages["import"] = round(time.perf_counter() - t_stage, 3)
    t_stage = time.perf_counter()
    schematic = None
    if schematic_parity:
        source = board_path
        if erc_sheet_root is not None:
            schematic = keep_schematic(board_path, outdir, name, erc_sheet_root)
            source = schematic_copy(outdir, name)
        _noswig().copy_companion_schematics(source, routed)
        result["drc"] = drc(routed, refill=refill_routed, schematic_parity=True)
        if "schematic_parity" in result["drc"]:
            result["schematic_parity"] = result["drc"]["schematic_parity"]
    else:
        result["drc"] = drc(routed, refill=refill_routed)
    stages["drc"] = round(time.perf_counter() - t_stage, 3)
    if result["drc"].get("kicad_version"):
        result["kicad_version"] = result["drc"]["kicad_version"]
    if kind != "template-pcb":
        ses_sha = file_sha256(ses)
        if ses_sha:
            result["session_sha256"] = ses_sha
    t_stage = time.perf_counter()
    result["pour_nets"] = pour_nets
    result["new_violations"], result["drc_comparison"] = drc_comparison(result)
    result["score"], result["off_board"] = scored(stripped, routed, refill_baseline, refill_routed, router_report,
                                                  reader=reader)
    net_summary = per_net_results(stripped, routed, refill_stripped=refill_baseline, refill_routed=refill_routed)
    if net_summary is not None:
        result["nets"] = net_summary
    result["copper"] = copper_stats(routed, reader=reader)
    result["class_width_issues"] = class_width_issues(routed, reader=reader)
    stages["score"] = round(time.perf_counter() - t_stage, 3)
    # The board's own routing, where it has one: what the result is read against (plan item 5).
    # Bench-only work, timed apart like the baseline DRC.
    t_stage = time.perf_counter()
    result["original"] = original_routing(board_path, reader=reader)
    stages["original"] = round(time.perf_counter() - t_stage, 3)
    if router_report is not None:
        result["router"] = router_report
        comparison = compare_clearances(router_report, result["drc"], baseline)
        if comparison is not None:
            result["checker_comparison"] = comparison
        # What KiCad counts open and the router's report does not name (plan item 37).
        result["open_not_reported"] = open_not_reported(result["drc"].get("unconnected_nets", {}), result["router"],
                                                        pour_nets)
        if "--explain-unrouted" in router_args:
            import gap_report
            source = board_path if os.path.isfile(board_path) else None
            detail = gap_report.from_artifacts(outdir, name, refill_routed, source_board=source, bench_row=result,
                                               reader=reader)
            with open(gaps, "w", encoding="utf-8") as f:
                json.dump(detail, f, indent=2)
            result.update(gap_report.summary(detail))
    if tier:
        result["fab_check"] = evaluate_fab_rules(result, tier, same_project_rules(board_path, stripped, routed))
    if kind == "hyperroute":
        if schematic is None:
            schematic = keep_schematic(board_path, outdir, name, erc_sheet_root)
        stems = [os.path.splitext(p)[0] for p in (stripped, routed)]
        write_run_file(run_file, board_path, router, rule_options, skip + list(router_args), result,
                       [stripped, dsn, ses, report, routed, baseline.get("report", ""), result["drc"].get("report", "")]
                       + [stem + ext for stem in stems for ext in (".kicad_pro", ".kicad_dru")] + schematic)
    return classify_result(result) if kelvin else result


def round_trip_share(stages):
    """Share of a user's end-to-end run (export, route, import, DRC) spent outside the
    router, from a `run` result's stages; None when a stage is missing."""
    keys = ("export", "route", "import", "drc")
    if not stages or any(k not in stages for k in keys):
        return None
    total = sum(stages[k] for k in keys)
    return (total - stages["route"]) / total if total > 0 else None


def replay_refill(row):
    """Use the old defaults only for results without refill data."""
    pours = bool(row.get("pour_nets"))
    routed = "drc_comparison" in row or pours or row.get("router_kind") == "template-pcb"
    return row.get("refill_baseline", pours), row.get("refill_routed", routed)


def rescore(rows, reader=None):
    """Recompute score and copper figures of `run` results from the boards they left on disk
    (for results written before a scoring change). Rows without a routed board are kept as is."""
    for r in rows:
        if "drc" not in r or "unrouted_baseline" not in r:
            continue
        routed = r["drc"]["report"][:-len(".drc.json")] + ".kicad_pcb"
        stripped = r["unrouted_baseline"]["report"][:-len(".unrouted.drc.json")] + ".kicad_pcb"
        if not (os.path.exists(routed) and os.path.exists(stripped)):
            continue
        r["score"], r["off_board"] = scored(stripped, routed, *replay_refill(r), report=r.get("router"),
                                             reader=reader)
        r["copper"] = copper_stats(routed, reader=reader)
        # A new score cannot certify the original rules on the current board.
        check = r.get("fab_check")
        if check:
            if check["original_kicad_drc"] == "passed":
                check["original_kicad_drc"] = "unchecked"
            if check["exit_code"] != 3:
                check.update(verdict="incomplete", exit_code=2)
    return rows


def split_run_options(extra):
    """Pull --keep-pours and --route-timeout S out of `run`'s extra arguments."""
    keep, timeout, rest = False, None, []
    i = 0
    while i < len(extra):
        a = extra[i]
        if a == "--keep-pours":
            keep = True
        elif a == "--route-timeout" and i + 1 < len(extra):
            timeout = float(extra[i + 1])
            i += 1
        elif a.startswith("--route-timeout="):
            timeout = float(a.split("=", 1)[1])
        else:
            rest.append(a)
        i += 1
    return keep, timeout, rest


def main(argv):
    args = [argv[0]]
    no_swig = False
    schematic_parity = False
    for tok in argv[1:]:
        if tok == "--no-swig":
            no_swig = True
        elif tok == "--schematic-parity":
            schematic_parity = True
        else:
            args.append(tok)
    reader = BoardReader(True if no_swig else None)
    argv = args
    if len(argv) < 2 or argv[1] in ("-h", "--help"):
        print(__doc__)
        return 0
    cmd = argv[1]
    install_cleanup_handler()
    if cmd == "prepare" and len(argv) == 4:
        print(json.dumps(dict(zip(("board", "dsn"), prepare(argv[2], argv[3], reader=reader)))))
    elif cmd == "import" and len(argv) == 5:
        print(import_ses(argv[2], argv[3], argv[4], reader=reader))
    elif cmd == "drc" and len(argv) in (3, 4):
        report_arg = argv[3] if len(argv) == 4 else None
        res = drc(argv[2], report_arg, schematic_parity=True) if schematic_parity else drc(argv[2], report_arg)
        print(json.dumps(res))
        if schematic_parity and not res.get("schematic_parity", {}).get("passed", True):
            return 1
    elif cmd == "rescore" and len(argv) == 3:
        with open(argv[2], encoding="utf-8") as f:
            data = json.load(f)
        single = isinstance(data, dict)  # one `run` result, or a bench.py list of them
        rows = rescore([data] if single else data, reader=reader)
        with open(argv[2], "w", encoding="utf-8") as f:
            json.dump(rows[0] if single else rows, f, indent=2)
        print(json.dumps([{k: r.get(k) for k in ("board", "label", "score")} for r in rows]))
        return fab_exit(rows)
    elif cmd == "off-board" and len(argv) == 3:
        print(json.dumps(connection_counts(argv[2], reader=reader)))
    elif cmd == "pads" and len(argv) == 3:
        print(json.dumps(pads(argv[2], reader=reader)))
    elif cmd == "run" and len(argv) >= 5:
        keep, timeout, extra = split_run_options(argv[5:])
        options = {}
        if schematic_parity:
            options["schematic_parity"] = True
        if "--erc-sheet-root" in extra:
            index = extra.index("--erc-sheet-root")
            if index + 1 == len(extra) or not extra[index + 1] or extra[index + 1].startswith("--"):
                raise SystemExit("--erc-sheet-root requires a folder.")
            options["erc_sheet_root"] = extra[index + 1]
            del extra[index:index + 2]
        row = run(argv[2], argv[3], argv[4], extra, keep_pours=keep, route_timeout=timeout, reader=reader, **options)
        print(json.dumps(row))
        if schematic_parity and not row.get("schematic_parity", {}).get("passed", True):
            return 1
        return row.get("fab_check", {}).get("exit_code", 0)
    else:
        print(__doc__)
        return 2
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv))
    except UnsupportedDsnRule as exc:
        sys.exit(str(exc))
