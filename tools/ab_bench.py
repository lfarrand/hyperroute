#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Cross-platform interleaved A/B benchmark harness (Windows, Linux, macOS).

Runs one router process at a time across two or more variants (different builds, option sets or
thread counts) and a set of boards, for at least three rounds by default, rotating the variant
order each round so every variant occupies every position. Records wall time, the child process's
own CPU time, the router's JSON report, and a SHA-256 of each session ignoring header lines that
hold file names (`(session ...)` and `(base_design ...)`).

Use --idle only on an idle PC. This option checks the timing conditions and discards at
least one warm-up pass. Without it, the comparison gives no speed verdict.

Usage:
  # Compare two binaries on pre-exported DSNs (e.g. D:/hr-sweep/boards or bench-out):
  python3 tools/ab_bench.py --variant base=build-a/hyperroute --variant opt=build-b/hyperroute \\
      --dsn-dir path/to/dsns --idle --warmup 1 --rounds 3 --out ab-out --json ab.json

  # Compare thread counts on one binary across KiCad's bundled demos:
  python3 tools/ab_bench.py --router build/hyperroute --threads 1,32 --demos --rounds 3 --json spread.json

  # Variant with extra router arguments (separated from the executable path by ::):
  python3 tools/ab_bench.py --variant def=build/hyperroute --variant esc="build/hyperroute::--escape-planner" \\
      board.dsn --rounds 3

Exit code 2 from the router ("routed, some connections left") is kept as a valid result; any other
non-zero exit code or timeout is recorded as a failure and makes this tool exit 1.

A verdict of faster or slower needs at least three good runs of both variants (MIN_RUNS_FOR_VERDICT):
with fewer, a difference is "not resolved" whatever the ranges say. Sessions and expansion counts
that differ are shown as DIFF and listed in the summary's "differences"; with --require-identical
they also make this tool exit 1, which is what an A/B of two builds that must route the same wants.
A variant that differs between its own runs is named ("DIFF (within NAME)").
"""
import argparse
import contextlib
import csv
import ctypes
import datetime
import hashlib
import json
import os
import re
import shutil
import signal
import statistics
import struct
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bench  # noqa: E402
import bench_history as bh  # noqa: E402
import kicad_roundtrip  # noqa: E402
from kicad_roundtrip import _signal_group, project_rules, run_hidden, split_command, windows_job_process  # noqa: E402

# Fewer good runs of a variant than this and no difference is called faster or slower: one or two
# runs have no range to speak of (AGENTS.md, "Speed is measured on Lee's PC": three interleaved runs).
MIN_RUNS_FOR_VERDICT = 3
# The return code run_process reports for a process that could not be started at all (the shell's
# "command not found"); never 0 or 2, so the run is recorded as a failure.
NOT_STARTED = 127
# A variant's name is part of a folder name under --out, so it holds nothing a path could use.
VARIANT_NAME = re.compile(r"[A-Za-z0-9][A-Za-z0-9._+-]*\Z")


def session_hash(path):
    """SHA-256 hex digest of a Specctra .ses file, ignoring header lines that hold file names
    (`(session ...)` and `(base_design ...)`) and nothing else."""
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for line in f:
            stripped = line.lstrip()
            if stripped.startswith((b"(session ", b"(base_design ")):
                continue
            h.update(line)
    return h.hexdigest()


def parse_variant(spec, windows=None):
    """Parse `NAME=PATH` or `NAME=PATH::ARG1 ARG2` into (name, exe, extra_args)."""
    name, sep, rest = spec.partition("=")
    name = name.strip()
    if not sep or not name or not rest.strip():
        raise ValueError("variant must be NAME=PATH[::ARGS], not %r" % spec)
    if not VARIANT_NAME.match(name):
        raise ValueError("variant name %r: use letters, digits and . _ + - only, starting with a "
                         "letter or digit (it names a folder under --out)" % name)
    exe, sep2, arg_str = rest.partition("::")
    exe = exe.strip()
    if not exe:
        raise ValueError("variant %r has an empty executable path" % name)
    extra = split_command(arg_str, windows=windows) if sep2 and arg_str.strip() else []
    return name, exe, extra


def rotate_variants(variants, round_idx):
    """Rotate `variants` by `round_idx`, so across len(variants) rounds every variant takes
    every position 0..len(variants)-1."""
    if not variants:
        return []
    shift = round_idx % len(variants)
    return list(variants[shift:]) + list(variants[:shift])


def _win_process_cpu_seconds(proc):
    """Child process user + kernel CPU seconds on Windows via GetProcessTimes, or None."""
    class FILETIME(ctypes.Structure):
        _fields_ = [("dwLowDateTime", ctypes.c_uint32), ("dwHighDateTime", ctypes.c_uint32)]

    handle = getattr(proc, "_handle", None)
    if handle is None:
        return None
    ct, et, kt, ut = FILETIME(), FILETIME(), FILETIME(), FILETIME()
    ok = ctypes.windll.kernel32.GetProcessTimes(
        ctypes.c_void_p(int(handle)),
        ctypes.byref(ct), ctypes.byref(et), ctypes.byref(kt), ctypes.byref(ut),
    )
    if not ok:
        return None
    kernel = (kt.dwHighDateTime << 32) | kt.dwLowDateTime
    user = (ut.dwHighDateTime << 32) | ut.dwLowDateTime
    return (kernel + user) * 1e-7


def _win_kernel32():
    """Return kernel32 WinDLL with last-error tracking (mockable in cross-platform tests)."""
    return ctypes.WinDLL("kernel32", use_last_error=True)


def _win_error(msg="Windows API error"):
    """Raise WinError on Windows or OSError in cross-platform mocked tests."""
    win_err = getattr(ctypes, "WinError", None)
    if win_err is not None:
        return win_err(ctypes.get_last_error())
    return OSError(msg)


def _mask_to_cpus(mask):
    """Return sorted logical CPU indices set in bitmask `mask`."""
    return [i for i in range(int(mask).bit_length()) if (mask >> i) & 1]


def _parse_win_topology_buffers(core_raw, cache_raw):
    """Parse raw GetLogicalProcessorInformationEx buffers (RelationProcessorCore, RelationCache)."""
    cores = []
    off = 0
    while off + 42 <= len(core_raw):
        _, sz = struct.unpack_from("<II", core_raw, off)
        if sz < 42 or off + sz > len(core_raw):
            break
        flags, = struct.unpack_from("<B", core_raw, off + 8)
        mask, grp = struct.unpack_from("<QH", core_raw, off + 32)
        if grp == 0:
            cores.append({"core": len(cores), "smt": bool(flags & 1), "mask": mask, "cpus": _mask_to_cpus(mask)})
        off += sz

    l3_caches = []
    off = 0
    while off + 50 <= len(cache_raw):
        _, sz = struct.unpack_from("<II", cache_raw, off)
        if sz < 50 or off + sz > len(cache_raw):
            break
        level, _, _, cachesz, _ = struct.unpack_from("<BBHII", cache_raw, off + 8)
        mask, grp = struct.unpack_from("<QH", cache_raw, off + 40)
        if level == 3 and grp == 0:
            l3_caches.append({"ccd": len(l3_caches), "size_bytes": cachesz, "mask": mask, "cpus": _mask_to_cpus(mask)})
        off += sz
    return {"cores": cores, "l3_caches": l3_caches}


def query_windows_cpu_topology():
    """Query live Windows physical-core, L3-cache (CCD), and process affinity topology."""
    if os.name != "nt":
        raise RuntimeError("Windows CPU topology query is only available on Windows")
    k32 = _win_kernel32()
    get_ex = k32.GetLogicalProcessorInformationEx
    get_ex.argtypes = [ctypes.c_uint32, ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint32)]
    get_ex.restype = ctypes.c_int

    def _read_rel(rel):
        size = ctypes.c_uint32(0)
        get_ex(rel, None, ctypes.byref(size))
        buf = ctypes.create_string_buffer(size.value)
        if not get_ex(rel, buf, ctypes.byref(size)):
            raise _win_error("GetLogicalProcessorInformationEx failed")
        return buf.raw[:size.value]

    topo = _parse_win_topology_buffers(_read_rel(0), _read_rel(2))
    proc_mask = ctypes.c_size_t(0)
    sys_mask = ctypes.c_size_t(0)
    k32.GetCurrentProcess.restype = ctypes.c_void_p
    if not k32.GetProcessAffinityMask(ctypes.c_void_p(k32.GetCurrentProcess()),
                                      ctypes.byref(proc_mask), ctypes.byref(sys_mask)):
        raise _win_error("GetProcessAffinityMask failed")
    topo["process_mask"] = int(proc_mask.value)
    return topo


def validate_pin_main_cpu(cpu, topology=None):
    """Validate an opt-in `--pin-main-cpu` index against live Windows topology and affinity mask."""
    if isinstance(cpu, bool) or not isinstance(cpu, int) or cpu < 0 or cpu >= 64:
        raise ValueError("--pin-main-cpu must be an integer in 0..63, not %r" % (cpu,))
    if topology is None:
        if os.name != "nt":
            raise ValueError("--pin-main-cpu is supported only on Windows; omit it to use normal OS scheduling")
        topology = query_windows_cpu_topology()
    bit = 1 << cpu
    proc_mask = topology.get("process_mask")
    if proc_mask is not None and not (proc_mask & bit):
        raise ValueError(
            "--pin-main-cpu %d is outside the current process affinity mask (%s)" % (cpu, hex(proc_mask))
        )
    core_rec = next((c for c in topology.get("cores", ()) if cpu in c.get("cpus", ())), None)
    if core_rec is None:
        raise ValueError("--pin-main-cpu %d does not match any logical CPU in group 0" % cpu)
    l3_rec = next((c for c in topology.get("l3_caches", ()) if cpu in c.get("cpus", ())), None)
    return {
        "cpu": cpu,
        "mask": hex(bit),
        "core": core_rec["core"],
        "smt_siblings": list(core_rec["cpus"]),
        "ccd": l3_rec["ccd"] if l3_rec is not None else None,
        "l3_size_bytes": l3_rec["size_bytes"] if l3_rec is not None else None,
        "process_mask": hex(proc_mask) if proc_mask is not None else None,
    }


def _win_list_thread_ids(kernel, pid):
    """Enumerate thread IDs currently belonging to `pid` on Windows."""
    class ThreadEntry(ctypes.Structure):
        _fields_ = [("dwSize", ctypes.c_uint32), ("cntUsage", ctypes.c_uint32),
                    ("th32ThreadID", ctypes.c_uint32), ("th32OwnerProcessID", ctypes.c_uint32),
                    ("tpBasePri", ctypes.c_int32), ("tpDeltaPri", ctypes.c_int32),
                    ("dwFlags", ctypes.c_uint32)]

    kernel.CreateToolhelp32Snapshot.restype = ctypes.c_void_p
    snap = kernel.CreateToolhelp32Snapshot(0x4, 0)  # TH32CS_SNAPTHREAD
    if snap == ctypes.c_void_p(-1).value or not snap:
        raise _win_error("CreateToolhelp32Snapshot failed")
    try:
        entry = ThreadEntry()
        entry.dwSize = ctypes.sizeof(entry)
        ok = kernel.Thread32First(ctypes.c_void_p(snap), ctypes.byref(entry))
        tids = []
        while ok:
            if entry.th32OwnerProcessID == pid:
                tids.append(int(entry.th32ThreadID))
            entry.dwSize = ctypes.sizeof(entry)
            ok = kernel.Thread32Next(ctypes.c_void_p(snap), ctypes.byref(entry))
        return tids
    finally:
        kernel.CloseHandle(ctypes.c_void_p(snap))


def _win_thread_mask(kernel, handle):
    """Read a thread's group-0 affinity mask via GetThreadGroupAffinity."""
    class GroupAffinity(ctypes.Structure):
        _fields_ = [("Mask", ctypes.c_size_t), ("Group", ctypes.c_uint16), ("Reserved", ctypes.c_uint16 * 3)]

    ga = GroupAffinity()
    if not kernel.GetThreadGroupAffinity(ctypes.c_void_p(handle), ctypes.byref(ga)):
        raise _win_error("GetThreadGroupAffinity failed")
    if ga.Group != 0:
        raise OSError("unexpected processor group %d" % ga.Group)
    return int(ga.Mask)


def _win_thread_cpu_seconds(kernel, handle):
    """Thread user + kernel CPU seconds on Windows via GetThreadTimes, or None."""
    vs = [ctypes.c_ulonglong() for _ in range(4)]
    ok = kernel.GetThreadTimes(ctypes.c_void_p(handle), *(ctypes.byref(x) for x in vs))
    if not ok:
        return None
    return (vs[2].value + vs[3].value) * 1e-7


def _ccd_masks(full, topology):
    """Accept only complete L3 domains that partition the process mask."""
    masks = sorted({c["mask"] for c in topology["l3_caches"]}, key=lambda m: m & -m)
    covered = 0
    for mask in masks:
        if not mask or mask & covered:
            return []
        covered |= mask
    return masks if len(masks) > 1 and covered == full else []


def _run_windows_pinned(cmd, timeout, pin_main_cpu, audit_out=None, audit_interval=0.25):
    """Run one Windows child with only its primary thread pinned to `pin_main_cpu` before resume.
    MC8 can temporarily select the first L3 domain for the main thread and any domain for workers."""
    t0 = time.perf_counter()
    kernel = _win_kernel32()
    kernel.OpenThread.restype = ctypes.c_void_p
    kernel.GetProcessIdOfThread.restype = ctypes.c_uint32
    kernel.SetThreadAffinityMask.restype = ctypes.c_size_t
    target_mask = 1 << pin_main_cpu
    state = {
        "primary": None,
        "tid": None,
        "full_mask": None,
        "main_masks": set(),
        "main_checks": 0,
        "worker_masks": set(),
        "worker_checks": 0,
    }
    orig_resume = kicad_roundtrip._resume_windows_child

    def _pin_and_resume(k, pid):
        tids = _win_list_thread_ids(kernel, pid)
        if len(tids) != 1:
            raise OSError("expected 1 thread in suspended child, got %d" % len(tids))
        tid = tids[0]
        h = kernel.OpenThread(0x0860, False, tid)  # QUERY_LIMITED | QUERY | SET_INFORMATION
        if not h:
            raise _win_error("OpenThread failed")
        try:
            if kernel.GetProcessIdOfThread(ctypes.c_void_p(h)) != pid:
                raise OSError("primary thread no longer belongs to suspended child")
            full_mask = _win_thread_mask(kernel, h)
            if not (full_mask & target_mask):
                raise OSError("CPU %d is not in child affinity mask %s" % (pin_main_cpu, hex(full_mask)))
            if not kernel.SetThreadAffinityMask(ctypes.c_void_p(h), ctypes.c_size_t(target_mask)):
                raise _win_error("SetThreadAffinityMask failed")
            if _win_thread_mask(kernel, h) != target_mask:
                raise OSError("failed to verify main-thread affinity mask %s" % hex(target_mask))
        except BaseException:
            kernel.CloseHandle(ctypes.c_void_p(h))
            raise
        state["primary"] = h
        state["tid"] = tid
        state["full_mask"] = full_mask
        orig_resume(k, pid)

    proc = None
    kicad_roundtrip._resume_windows_child = _pin_and_resume
    try:
        with tempfile.TemporaryFile() as errf:
            with windows_job_process(cmd, stdout=subprocess.DEVNULL, stderr=errf) as (proc, terminate):
                deadline = None if timeout is None else (t0 + timeout)
                while proc.poll() is None:
                    now = time.perf_counter()
                    if deadline is not None and now >= deadline:
                        terminate()
                        proc.wait()
                        return None, time.perf_counter() - t0, None, "timeout"
                    state["main_masks"].add(_win_thread_mask(kernel, state["primary"]))
                    state["main_checks"] += 1
                    for other_tid in _win_list_thread_ids(kernel, proc.pid):
                        if other_tid == state["tid"]:
                            continue
                        wh = kernel.OpenThread(0x0800, False, other_tid)  # QUERY_LIMITED_INFORMATION
                        if wh:
                            try:
                                if kernel.GetProcessIdOfThread(ctypes.c_void_p(wh)) == proc.pid:
                                    state["worker_masks"].add(_win_thread_mask(kernel, wh))
                                    state["worker_checks"] += 1
                            finally:
                                kernel.CloseHandle(ctypes.c_void_p(wh))
                    wait_s = audit_interval if deadline is None else max(0.001, min(audit_interval, deadline - now))
                    try:
                        proc.wait(timeout=wait_s)
                    except subprocess.TimeoutExpired:
                        pass
                wall_s = time.perf_counter() - t0
                cpu_s = _win_process_cpu_seconds(proc)
                main_cpu_s = _win_thread_cpu_seconds(kernel, state["primary"])
            errf.seek(0)
            err_tail = errf.read().decode("utf-8", errors="replace")[-400:]
    except OSError as e:
        if proc is not None:
            raise
        return NOT_STARTED, time.perf_counter() - t0, None, "could not start: %s" % e
    finally:
        kicad_roundtrip._resume_windows_child = orig_resume
        if state["primary"] is not None:
            kernel.CloseHandle(ctypes.c_void_p(state["primary"]))

    worker_all_full = (not state["worker_masks"]) or (state["worker_masks"] == {state["full_mask"]})
    domains = []
    if state["main_masks"] - {target_mask} or not worker_all_full:
        domains = _ccd_masks(state["full_mask"], query_windows_cpu_topology())
    main_ok = state["main_masks"] <= {target_mask, *domains[:1]}
    workers_ok = state["worker_masks"] <= {state["full_mask"], *domains}
    audit = {
        "pinned_cpu": pin_main_cpu,
        "main_mask": hex(target_mask),
        "full_mask": hex(state["full_mask"]) if state["full_mask"] is not None else None,
        "main_mask_ok": main_ok,
        "main_masks": sorted(hex(m) for m in state["main_masks"]),
        "ccd_masks": [hex(m) for m in domains],
        "main_checks": state["main_checks"],
        "worker_masks": sorted(hex(m) for m in state["worker_masks"]),
        "worker_checks": state["worker_checks"],
        "worker_all_full": worker_all_full,
        "worker_masks_ok": workers_ok,
        "main_cpu_s": round(main_cpu_s, 4) if main_cpu_s is not None else None,
    }
    if audit_out is not None:
        audit_out.update(audit)
    if not main_ok or not workers_ok:
        return 1, wall_s, cpu_s, "affinity audit failed: main_masks=%s worker_masks=%s" % (
            audit["main_masks"], audit["worker_masks"]
        )
    return proc.returncode, wall_s, cpu_s, err_tail


def _terminate_child(proc):
    """Kill `proc` and its isolated process group/tree, then reap it."""
    if not _signal_group(proc.pid, signal.SIGKILL):
        # The group could not be signalled (gone, or on macOS exited and not yet reaped: the one
        # place that is decided is kicad_roundtrip._signal_group). Kill the process itself.
        try:
            proc.kill()
        except OSError:
            pass
    try:
        proc.communicate()
    except BaseException:
        proc.wait()


def run_process(cmd, timeout=None, pin_main_cpu=None, audit_out=None):
    """Run one child process, returning (returncode, wall_s, cpu_s, stderr_tail).
    returncode is None on timeout. Runs one process at a time, so child CPU accounting is exact."""
    if pin_main_cpu is not None:
        if os.name != "nt":
            raise ValueError("--pin-main-cpu is supported only on Windows")
        return _run_windows_pinned(cmd, timeout, pin_main_cpu, audit_out=audit_out)
    t0 = time.perf_counter()
    if os.name == "nt":
        proc = None
        try:
            with windows_job_process(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE) as (proc, terminate):
                try:
                    _, err = proc.communicate(timeout=timeout)
                except subprocess.TimeoutExpired:
                    terminate()
                    proc.communicate()
                    return None, time.perf_counter() - t0, None, "timeout"
                wall_s = time.perf_counter() - t0
                cpu_s = _win_process_cpu_seconds(proc)
                return proc.returncode, wall_s, cpu_s, (err or b"").decode("utf-8", errors="replace")[-400:]
        except OSError as e:
            if proc is not None:  # cleanup or I/O error after launch
                raise
            return NOT_STARTED, time.perf_counter() - t0, None, "could not start: %s" % e
    import resource
    r0 = resource.getrusage(resource.RUSAGE_CHILDREN)
    try:
        proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, start_new_session=True)
    except OSError as e:
        return NOT_STARTED, time.perf_counter() - t0, None, "could not start: %s" % e
    try:
        _, err = proc.communicate(timeout=timeout)
        wall_s = time.perf_counter() - t0
        r1 = resource.getrusage(resource.RUSAGE_CHILDREN)
        cpu_s = max(0.0, (r1.ru_utime + r1.ru_stime) - (r0.ru_utime + r0.ru_stime))
        return proc.returncode, wall_s, cpu_s, (err or b"").decode("utf-8", errors="replace")[-400:]
    except subprocess.TimeoutExpired:
        _terminate_child(proc)
        return None, time.perf_counter() - t0, None, "timeout"
    except BaseException:
        _terminate_child(proc)
        raise


def _check_pages(pages, requested):
    """Check grants for all attempts and actual coverage for live arrays."""
    if pages is not None and not isinstance(pages, dict):
        raise ValueError("Invalid large page report.")
    if not requested:
        if pages and (pages.get("requested") or pages.get("status") != "off"):
            raise ValueError("The router did not use ordinary pages.")
        return
    if not pages or pages.get("requested") is not True or pages.get("status") != "ok":
        raise ValueError("The large page report is missing or the setup failed.")
    if "first_refusal" not in pages or pages["first_refusal"] is not None or pages.get("setup_error"):
        raise ValueError("The large page report needs first_refusal == null and no setup error.")
    page = pages.get("page_bytes")
    if type(page) is not int or page <= 0:
        raise ValueError("Invalid large page size.")
    try:
        events, arrays = pages["events"], pages["arrays"]
        if not isinstance(events, list) or not isinstance(arrays, list):
            raise ValueError("Invalid large page diagnostics.")
        if any(e["large_granted"] is not True or e["bytes"] < page or e.get("os_error") for e in events):
            raise ValueError("A large page allocation failed.")
        if (sum(a["bytes"] for a in arrays) != pages["bytes"]
                or sum(a["large_bytes"] for a in arrays) != pages["large_bytes"]
                or sum(a["large_blocks"] for a in arrays) > len(events)
                or sum(e["bytes"] for e in events) < pages["large_bytes"]):
            raise ValueError("The large page totals disagree.")
        for a in arrays:
            # The report gives totals for each array. Reject partial coverage if the totals are ambiguous.
            ordinary = a["blocks"] - a["large_blocks"]
            if (a["refused"] or not 0 <= a["large_bytes"] <= a["bytes"]
                    or not 0 <= ordinary <= a["blocks"]
                    or a["large_bytes"] < page * a["large_blocks"]
                    or a["bytes"] - a["large_bytes"] >= page
                    or (ordinary == 0 and a["bytes"] != a["large_bytes"])):
                raise ValueError("Incomplete large page coverage for " + a["name"])
    except (KeyError, TypeError) as exc:
        raise ValueError(f"Incomplete large page diagnostics ({exc})") from exc


def run_once(variant_name, exe, extra_args, board_name, dsn_path, board_rules, out_dir, round_idx,
             timeout=None, runner=run_process, pin_main_cpu=None):
    """Run one (board, variant, round) measurement; returns a dict with timing, work and hash."""
    run_dir = os.path.join(out_dir, f"r{round_idx + 1}_{variant_name}")
    os.makedirs(run_dir, exist_ok=True)
    ses_path = os.path.join(run_dir, f"{board_name}.ses")
    rep_path = os.path.join(run_dir, f"{board_name}.json")
    # A reused --out folder may hold these two from an earlier benchmark. A run that exits 0 and
    # writes nothing (a variant given --version, say) must not be credited with them.
    for stale in (ses_path, rep_path):
        try:
            os.remove(stale)
        except FileNotFoundError:
            pass
    cmd = [exe, "--input", dsn_path, "--output", ses_path, "--report", rep_path] + list(board_rules) + list(extra_args)
    audit = {}
    if pin_main_cpu is not None and runner is run_process:
        rc, wall_s, cpu_s, err = run_process(cmd, timeout, pin_main_cpu=pin_main_cpu, audit_out=audit)
    else:
        rc, wall_s, cpu_s, err = runner(cmd, timeout)
    row = {
        "round": round_idx + 1,
        "board": board_name,
        "variant": variant_name,
        "returncode": rc,
        "wall_s": round(wall_s, 4) if wall_s is not None else None,
        "cpu_s": round(cpu_s, 4) if cpu_s is not None else None,
    }
    if audit:
        row["affinity_audit"] = audit
    if rc not in (0, 2):  # 2 = routed with some connections left (a result, not a failure)
        row["error"] = "timeout" if rc is None else f"exit {rc}: {err.strip()}"
        return row
    try:
        with open(rep_path, encoding="utf-8") as f:
            rep = json.load(f)
        if not isinstance(rep, dict):
            raise ValueError("The router report must contain a JSON object.")
        pages = rep.get("large_pages")
        _check_pages(pages, "--large-pages" in extra_args or "--large-pages" in board_rules)
        if pages:
            row["large_pages"] = {k: v for k, v in pages.items() if k not in ("arrays", "events")}
            if pages.get("requested"):
                row["large_pages"]["eligible_bytes"] = pages["large_bytes"]
                row["large_pages"]["backing_ratio_eligible"] = 1.0 if pages["large_bytes"] else None
        digest = session_hash(ses_path)
    except (OSError, ValueError) as e:
        row["error"] = f"missing or invalid output: {e}"
        return row
    row["router_seconds"] = rep.get("seconds")
    row["expansions"] = rep.get("expansions")
    row["searches"] = rep.get("searches")
    row["connections_routed"] = rep.get("connections_routed")
    row["connections"] = rep.get("connections")
    row["stopped_early"] = rep.get("stopped_early")
    row["session_sha256"] = digest
    row["work"] = rep.get("work")
    row["phases"] = rep.get("phases")
    return row


def compare_ranges(base_stats, var_stats):
    """Judge `var_stats` against `base_stats` from their [min, max] wall-time ranges.
    Touching or overlapping ranges are always 'not resolved', and so is any difference while
    either side has fewer than MIN_RUNS_FOR_VERDICT good runs: one run's range is a point, and
    two points apart say nothing about the next run."""
    if not base_stats or not var_stats:
        return "error"
    if base_stats.get("failures") or var_stats.get("failures"):
        return "error"
    if base_stats.get("wall_min") is None or var_stats.get("wall_min") is None:
        return "error"
    if min(base_stats.get("runs", 0), var_stats.get("runs", 0)) < MIN_RUNS_FOR_VERDICT:
        return "not resolved"
    if var_stats["wall_min"] <= base_stats["wall_max"] and base_stats["wall_min"] <= var_stats["wall_max"]:
        return "not resolved"
    if var_stats["wall_max"] < base_stats["wall_min"]:
        return "faster"
    return "slower"


def summarize(runs, variant_names, board_names):
    """Aggregate raw run rows into per-board, per-variant medians, ranges, verdicts and checks."""
    boards_out = {}
    failures = []
    differences = []
    for b in board_names:
        b_runs = [r for r in runs if r["board"] == b]
        variants_out = {}
        unstable = []
        hashes = set()
        exps = set()
        routed = set()
        for v in variant_names:
            vr = [r for r in b_runs if r["variant"] == v]
            errs = [r for r in vr if "error" in r]
            ok = [r for r in vr if "error" not in r and r.get("wall_s") is not None]
            for e in errs:
                failures.append(f"{b} ({v}, r{e['round']}): {e['error']}")
            if not ok:
                variants_out[v] = {"runs": len(vr), "failures": len(errs)}
                continue
            walls = [r["wall_s"] for r in ok]
            cpus = [r["cpu_s"] for r in ok if r.get("cpu_s") is not None]
            own_hashes, own_exps, own_routed = set(), set(), set()
            for r in ok:
                if r.get("session_sha256"):
                    own_hashes.add(r["session_sha256"])
                if r.get("expansions") is not None:
                    own_exps.add(r["expansions"])
                if r.get("connections_routed") is not None:
                    own_routed.add(r["connections_routed"])
            hashes |= own_hashes
            exps |= own_exps
            routed |= own_routed
            # The same build, options and board routed differently from one run to the next.
            self_consistent = len(own_hashes) <= 1 and len(own_exps) <= 1 and len(own_routed) <= 1
            if not self_consistent:
                unstable.append(v)
            st = {
                "runs": len(vr),
                "failures": len(errs),
                "wall_median": round(statistics.median(walls), 4),
                "wall_min": round(min(walls), 4),
                "wall_max": round(max(walls), 4),
                "wall_spread": (max(walls) - min(walls)) / statistics.median(walls) if statistics.median(walls) else None,
                "expansions": ok[0].get("expansions"),
                "connections_routed": ok[0].get("connections_routed"),
                "session_sha256": ok[0].get("session_sha256"),
                "self_consistent": self_consistent,
            }
            if cpus:
                st["cpu_median"] = round(statistics.median(cpus), 4)
                st["cpu_min"] = round(min(cpus), 4)
                st["cpu_max"] = round(max(cpus), 4)
            variants_out[v] = st
        base_name = variant_names[0]
        base_st = variants_out.get(base_name)
        comparisons = {}
        for v in variant_names[1:]:
            vst = variants_out.get(v)
            verdict = compare_ranges(base_st, vst)
            ratio = None
            if (base_st and vst
                    and base_st.get("wall_median") is not None
                    and vst.get("wall_median") is not None
                    and vst["wall_median"] > 0):
                ratio = round(base_st["wall_median"] / vst["wall_median"], 3)
            comparisons[v] = {"ratio": ratio, "verdict": verdict}
        failed = any(v.get("failures") for v in variants_out.values())
        sessions_match = len(hashes) <= 1 and not failed
        expansions_match = len(exps) <= 1 and len(routed) <= 1 and not failed
        for v in unstable:
            differences.append(f"{b} ({v}): its own runs differ from one another")
        if not unstable and not failed:
            if not sessions_match:
                differences.append(f"{b}: the variants' sessions differ")
            if not expansions_match:
                differences.append(f"{b}: the variants' expansions or routed counts differ")
        boards_out[b] = {
            "variants": variants_out,
            "comparisons": comparisons,
            "sessions_match": sessions_match,
            "expansions_match": expansions_match,
            "unstable_variants": unstable,
        }
    return {
        "variants": list(variant_names),
        "boards": boards_out,
        "failures": failures,
        "differences": differences,
    }


def format_table(summary):
    """Render a compact Markdown summary table."""
    vnames = summary["variants"]
    base = vnames[0]
    others = vnames[1:]
    headers = ["board", f"{base} (s)"]
    for v in others:
        headers += [f"{v} (s)", f"{v} vs {base}"]
    headers += ["session", "exp"]
    lines = ["| " + " | ".join(headers) + " |", "|" + "---|" * len(headers)]
    for b, rec in summary["boards"].items():
        def fmt_v(st):
            if not st or st.get("wall_median") is None:
                return "error"
            return f"{st['wall_median']:.2f} [{st['wall_min']:.2f}..{st['wall_max']:.2f}]"
        cells = [b, fmt_v(rec["variants"].get(base))]
        for v in others:
            comp = rec["comparisons"].get(v, {})
            ratio = f"{comp['ratio']:.2f}x" if comp.get("ratio") is not None else "-"
            cells += [fmt_v(rec["variants"].get(v)), f"{ratio} ({comp.get('verdict', '?')})"]
        within = " (within %s)" % ", ".join(rec["unstable_variants"]) if rec.get("unstable_variants") else ""
        cells += ["same" if rec["sessions_match"] else "DIFF" + within,
                  "same" if rec["expansions_match"] else "DIFF" + within]
        lines.append("| " + " | ".join(cells) + " |")
    return "\n".join(lines)


def collect_boards(dsn_dir=None, board_paths=(), demos=False, rules_json=None, export_dir=None, exporter=None):
    """Resolve input boards into [(board_name, dsn_path, rules_list)].
    .dsn files are used directly (with project_rules from beside the file or rules_json);
    .kicad_pcb files are exported once via `kicad_roundtrip.py prepare`."""
    rules_map = {}
    if rules_json:
        with open(rules_json, encoding="utf-8") as f:
            rules_map = json.load(f)
    paths = []
    if dsn_dir:
        for name in sorted(os.listdir(dsn_dir)):
            if name.lower().endswith(".dsn"):
                paths.append(os.path.join(dsn_dir, name))
    if demos:
        paths += bench.demo_boards()
    paths += list(board_paths)
    if not paths:
        raise ValueError("no boards given: pass --dsn-dir, --demos, or BOARD paths")
    # Validate extensions and reject duplicate board stems before exporting any board,
    # since exports and per-run outputs are keyed by board stem.
    seen_stems = {}
    for p in paths:
        if not p.lower().endswith((".dsn", ".kicad_pcb")):
            raise ValueError(f"unsupported board file (expected .dsn or .kicad_pcb): {p}")
        stem = os.path.splitext(os.path.basename(p))[0]
        key = stem.lower()
        if key in seen_stems:
            raise ValueError(f"duplicate board name {stem!r}: {seen_stems[key]} and {p}")
        seen_stems[key] = p
    out = []
    for p in paths:
        stem = os.path.splitext(os.path.basename(p))[0]
        if p.lower().endswith(".dsn"):
            rules = list(rules_map[stem]) if stem in rules_map else project_rules(p)
            out.append((stem, p, rules))
        else:
            if export_dir is None:
                raise ValueError("export_dir is required to export .kicad_pcb boards")
            os.makedirs(export_dir, exist_ok=True)
            if exporter is not None:
                dsn = exporter(p, export_dir)
            else:
                rt = os.path.join(HERE, "kicad_roundtrip.py")
                r = run_hidden([sys.executable, rt, "prepare", p, export_dir], capture_output=True, text=True)
                if r.returncode != 0:
                    raise RuntimeError(f"prepare failed on {p}: {(r.stderr or r.stdout)[-300:]}")
                dsn = os.path.join(export_dir, stem + ".dsn")
            rules = list(rules_map[stem]) if stem in rules_map else project_rules(p)
            out.append((stem, dsn, rules))
    return out


def _command_text(*cmd):
    return run_hidden(list(cmd), capture_output=True, text=True, errors="replace",
                      timeout=30, check=True).stdout


def _power_state():
    """Read the AC settings. The GUIDs and the AC/DC order are language independent."""
    active = _command_text("powercfg", "/getactivescheme")
    guid = r"[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}"
    scheme = re.search(guid, active.lower())
    if not scheme or scheme[0] not in ("8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c",
                                      "381b4222-f694-41f0-9685-ff5bb260df2e"):
        raise ValueError("Select High performance or Balanced. Active plan: " + active.strip())
    sleep = _command_text("powercfg", "/query", "SCHEME_CURRENT", "SUB_SLEEP")
    sections = re.split(f"({guid})", sleep.lower())
    settings = dict(zip(sections[1::2], sections[2::2]))
    if scheme[0] not in settings:
        raise ValueError("The power plan changed during the check.")
    for name, key in (("STANDBYIDLE", "29f6c1db-86da-48c5-9fdb-f2b67b1f44da"),
                      ("HIBERNATEIDLE", "9d7815a6-7ee4-497e-8888-515a05f02364")):
        values = re.findall(r"0x[0-9a-f]+", settings.get(key, ""))
        if len(values) != 5 or int(values[-2], 16):
            raise ValueError(f"Cannot verify {name} == 0 on AC power.")
    kernel = _win_kernel32()
    status = (ctypes.c_ubyte * 12)()  # SYSTEM_POWER_STATUS starts with ACLineStatus.
    if not kernel.GetSystemPowerStatus(ctypes.byref(status)):
        raise _win_error("GetSystemPowerStatus")
    if status[0] != 1:
        raise ValueError("The PC needs AC power.")
    return {"plan": active.strip(), "sleep": sleep.strip(), "ac": True}


def _memory_state():
    """Record the host uptime and memory pressure for large pages."""
    class PerformanceInfo(ctypes.Structure):
        _fields_ = [("cb", ctypes.c_uint32)] + [(key, ctypes.c_size_t) for key in (
            "commit", "limit", "peak", "physical", "available", "cache", "kernel",
            "paged", "nonpaged", "page_size")] + [("counts", ctypes.c_uint32 * 3)]
    kernel = _win_kernel32()
    info = PerformanceInfo()
    if not kernel.K32GetPerformanceInfo(ctypes.byref(info), ctypes.sizeof(info)) or not info.physical:
        raise _win_error("K32GetPerformanceInfo")
    kernel.GetTickCount64.restype = ctypes.c_uint64
    return {"uptime_s": kernel.GetTickCount64() / 1000,
            "commit_total_bytes": info.commit * info.page_size,
            "total_phys_bytes": info.physical * info.page_size,
            "commit_fraction": info.commit / info.physical}


def _check_slot(executables):
    if os.name == "nt":
        names = {"hyperroute.exe", "cl.exe", "clang.exe", "clang++.exe", "clang-cl.exe",
                 "gcc.exe", "g++.exe", "cc1plus.exe", "ninja.exe", "msbuild.exe", "link.exe",
                 "freerouting.exe", "kicad-cli.exe"}
        names.update(os.path.basename(exe).lower() for exe in executables)
        processes = {row[0].lower() for row in csv.reader(_command_text("tasklist", "/FO", "CSV", "/NH").splitlines())
                     if len(row) >= 2 and row[1].isdigit()}
        if not processes:
            raise ValueError("Cannot verify the process list.")
        if names & processes:
            raise ValueError("Other processes use the PC: " + ", ".join(sorted(names & processes)))
        return
    if sys.platform == "darwin":
        names = {"hyperroute", "clang", "clang++", "gcc", "g++", "cc1plus",
                 "ninja", "cmake", "freerouting", "kicad-cli"}
        names.update(os.path.basename(exe).lower() for exe in executables)
        lines = _command_text("ps", "-eo", "comm=").splitlines()
        processes = {os.path.basename(line.strip()).lower() for line in lines if line.strip()}
        if not processes:
            raise ValueError("Cannot verify the process list.")
        if names & processes:
            raise ValueError("Other processes use the Mac: " + ", ".join(sorted(names & processes)))


_BENCH_COLLECT_ENV = bench.collect_env
_MACOS_THERM_NO_WARNING_NOTES = frozenset({
    "Note: No thermal warning level has been recorded",
    "Note: No performance warning level has been recorded",
    "Note: No CPU power status has been recorded",
})
_MACOS_THERM_LIMIT_LINE = re.compile(
    r"^(CPU_Speed_Limit|CPU_Scheduler_Limit|CPU_Available_CPUs)\s*=\s*(\d+)$"
)
_MACOS_THERM_NOTIFY_HEADER = re.compile(
    r"^\d{4}-\d{2}-\d{2}\s+\d{2}:\d{2}:\d{2}\s+[+-]\d{4}\s+CPU Power notify$"
)


def _validate_macos_limit_value(key, value, state, phys_cpus):
    """Check one numeric pmset thermal limit and reject throttling or bad bounds."""
    if isinstance(value, bool) or not isinstance(value, int):
        raise ValueError(f"Cannot verify macOS thermal limits from pmset: invalid {key} value {value!r}.")
    if key in ("CPU_Speed_Limit", "CPU_Scheduler_Limit"):
        if value < 1 or value > 100:
            raise ValueError(f"Cannot verify macOS thermal limits from pmset: invalid {key} value {value}.")
        if value < 100:
            raise ValueError(f"Thermal throttling is active on macOS (state={state}, {key}={value}).")
        return
    if value < 1:
        raise ValueError(f"Cannot verify macOS thermal limits from pmset: invalid {key} value {value}.")
    if isinstance(phys_cpus, bool) or not isinstance(phys_cpus, int) or phys_cpus < 1:
        raise ValueError("Cannot verify the macOS CPU core limit without the physical CPU count.")
    if value < phys_cpus:
        raise ValueError(f"Thermal throttling is active on macOS (state={state}, {key}={value}).")


def _validate_macos_pmset_therm_lines(lines, state, phys_cpus):
    """Check pmset -g therm lines and return True when at least one valid entry exists."""
    verified = False
    for raw in lines:
        if not isinstance(raw, str):
            raise ValueError("Cannot verify macOS thermal limits from pmset: invalid line type.")
        line = raw.strip()
        if not line:
            continue
        norm = " ".join(line.split()).rstrip(".")
        if norm in _MACOS_THERM_NO_WARNING_NOTES:
            verified = True
            continue
        match = _MACOS_THERM_LIMIT_LINE.match(line)
        if match:
            _validate_macos_limit_value(match.group(1), int(match.group(2)), state, phys_cpus)
            verified = True
            continue
        if _MACOS_THERM_NOTIFY_HEADER.match(line):
            continue
        raise ValueError(f"Cannot verify macOS thermal limits from pmset: unrecognized line {line!r}.")
    return verified


def _macos_timing_state():
    """Verify AC power, power mode, and thermal limits on macOS."""
    env = bench.collect_env()
    if not isinstance(env, dict):
        raise ValueError("Cannot verify the macOS host environment.")
    pwr = env.get("power")
    thm = env.get("thermal")
    if not isinstance(pwr, dict) or not isinstance(thm, dict):
        raise ValueError("Cannot verify macOS power or thermal data.")
    source = pwr.get("source")
    if source != "ac":
        raise ValueError(f"The Mac needs AC power (found: {source}).")
    power_mode = pwr.get("power_mode")
    low_power = pwr.get("low_power_mode")
    if low_power is True or power_mode == "low_power":
        raise ValueError("Disable Low Power Mode before timed runs on macOS.")
    if low_power is not False:
        raise ValueError("Cannot verify macOS Low Power Mode from pmset.")
    if power_mode not in ("automatic", "high_power"):
        raise ValueError(f"Cannot verify macOS power mode from pmset (found: {power_mode}).")
    state = thm.get("state")
    state_code = thm.get("state_code")
    speed_limit = thm.get("cpu_speed_limit")
    cpu = env.get("cpu")
    phys_cpus = cpu.get("physical_cpus") if isinstance(cpu, dict) else None
    if state in ("serious", "critical"):
        raise ValueError(
            f"Thermal throttling is active on macOS (state={state}, speed_limit={speed_limit})."
        )
    if state not in ("nominal", "fair"):
        raise ValueError(f"Cannot verify macOS thermal state (found: {state}).")
    if "state_code" in thm and (isinstance(state_code, bool) or state_code not in (0, 1)):
        raise ValueError(f"Cannot verify macOS thermal state code (found: {state_code}).")
    has_valid_limit = False
    for field, key in (("cpu_speed_limit", "CPU_Speed_Limit"),
                       ("cpu_scheduler_limit", "CPU_Scheduler_Limit"),
                       ("cpu_available_cpus", "CPU_Available_CPUs")):
        value = thm.get(field)
        if value is not None:
            _validate_macos_limit_value(key, value, state, phys_cpus)
            has_valid_limit = True
    if thm.get("throttled"):
        raise ValueError(
            f"Thermal throttling is active on macOS (state={state}, speed_limit={speed_limit})."
        )
    notes = thm.get("notes")
    notes_verified = False
    if notes is not None:
        if not isinstance(notes, (list, tuple)):
            raise ValueError("Cannot verify macOS thermal limits from pmset: invalid notes.")
        notes_verified = _validate_macos_pmset_therm_lines(notes, state, phys_cpus)
    if not (has_valid_limit or notes_verified):
        raise ValueError("Cannot verify macOS thermal limits from pmset.")
    if bench.collect_env is _BENCH_COLLECT_ENV:
        therm_txt = bench._probe_cmd(["pmset", "-g", "therm"])
        if (not isinstance(therm_txt, str)
                or not _validate_macos_pmset_therm_lines(therm_txt.splitlines(), state, phys_cpus)):
            raise ValueError("Cannot verify macOS thermal limits from pmset.")
    return {
        "source": source,
        "power_mode": power_mode,
        "low_power_mode": low_power,
        "thermal_state": state,
        "cpu_speed_limit": speed_limit,
        "throttled": False,
    }


def _clocks():
    # A Windows performance counter can include sleep. The unbiased clock excludes it.
    if os.name == "nt":
        ticks = ctypes.c_uint64()
        if not _win_kernel32().QueryUnbiasedInterruptTime(ctypes.byref(ticks)):
            raise _win_error("QueryUnbiasedInterruptTime")
        awake = ticks.value / 1e7
    else:
        awake = time.monotonic()
    return time.time(), awake


def _drift(start):
    wall, awake = _clocks()
    drift = (wall - start[0]) - (awake - start[1])
    if awake < start[1] or abs(drift) > 1:
        raise ValueError(f"Sleep or clock change detected ({drift:.3f} s).")
    return round(drift, 6)


@contextlib.contextmanager
def _timing_guard(protocol):
    """Restore the previous execution state on every exit path."""
    kernel = None
    caffeinate = None
    guard_rc = None
    if os.name == "nt":
        protocol["before"] = _power_state()
        kernel = _win_kernel32()
        previous = kernel.SetThreadExecutionState(0x80000001)  # CONTINUOUS | SYSTEM_REQUIRED
        if not previous:
            raise _win_error("SetThreadExecutionState")
    elif sys.platform == "darwin":
        protocol["before"] = _macos_timing_state()
        caffeinate_path = shutil.which("caffeinate")
        if not caffeinate_path:
            raise ValueError("Cannot find caffeinate to prevent sleep on macOS.")
        try:
            caffeinate = subprocess.Popen(
                [caffeinate_path, "-dims", "-w", str(os.getpid())],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
            )
        except OSError as exc:
            raise ValueError(f"Cannot start caffeinate on macOS: {exc}") from exc
    try:
        if caffeinate is not None:
            guard_rc = caffeinate.poll()
            if guard_rc is not None:
                raise ValueError(f"caffeinate stopped before the timing block started (exit {guard_rc}).")
        start = _clocks()
        yield
        protocol["drift_s"] = _drift(start)
        if kernel:
            protocol["after"] = _power_state()
            if protocol["before"] != protocol["after"]:
                raise ValueError("The power plan or sleep settings changed.")
        elif sys.platform == "darwin":
            guard_rc = caffeinate.poll()
            if guard_rc is not None:
                raise ValueError(f"caffeinate stopped during the timing block (exit {guard_rc}).")
            protocol["after"] = _macos_timing_state()
            if (protocol["before"]["source"] != protocol["after"]["source"]
                    or protocol["before"]["power_mode"] != protocol["after"]["power_mode"]
                    or protocol["before"].get("low_power_mode") != protocol["after"].get("low_power_mode")):
                raise ValueError("The macOS power state changed during the block.")
    finally:
        if kernel and not kernel.SetThreadExecutionState(previous):
            raise _win_error("SetThreadExecutionState restore")
        if caffeinate is not None:
            try:
                if guard_rc is None:
                    caffeinate.terminate()
                    try:
                        caffeinate.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        caffeinate.kill()
                        caffeinate.wait(timeout=5)
                else:
                    caffeinate.wait(timeout=5)
            except (OSError, subprocess.SubprocessError):
                pass


def run_benchmark(variants, boards, rounds, out_dir, common_args=(), timeout=None, runner=run_process, log=None,
                  pin_main_cpu=None, warmup=0, idle=False):
    """Execute `rounds` interleaved rounds across `boards` and `variants`."""
    runs = []
    executables = [exe for _, exe, _ in variants]
    modes = {"--large-pages" in [*common_args, *args, *rules]
             for _, _, args in variants for _, _, rules in boards}
    if len(modes) != 1:
        raise ValueError("Use the same page mode for all variants and boards.")
    large = modes.pop()

    def run(variant, board, r):
        name, exe, args = variant
        b_name, dsn, rules = board
        if idle and (os.name == "nt" or sys.platform == "darwin"):
            _check_slot(executables)
        memory = _memory_state() if large and os.name == "nt" else None
        if idle:
            start = _clocks()
        row = run_once(name, exe, list(common_args) + list(args), b_name, dsn, rules,
                       out_dir, r, timeout=timeout, runner=runner, pin_main_cpu=pin_main_cpu)
        if idle:
            row["drift_s"] = _drift(start)
            if os.name == "nt" or sys.platform == "darwin":
                _check_slot(executables)
        if memory:
            row["memory"] = memory
        if idle and row.get("stopped_early"):
            row["error"] = "The router stopped early."
        if idle and not row.get("error") and any(row.get(key) is None for key in (
                "expansions", "connections_routed", "session_sha256")):
            row["error"] = "The router report lacks work or session data."
        return row

    jsonl_path = os.path.join(out_dir, "runs.jsonl")
    os.makedirs(out_dir, exist_ok=True)
    with open(jsonl_path, "w", encoding="utf-8", newline="\n") as jf:
        for _ in range(warmup):
            for board in boards:
                for variant in variants:
                    row = run(variant, board, -1)
                    if "error" in row:
                        raise ValueError(f"Warm-up failed for {variant[0]}: {row['error']}")
        for r in range(rounds):
            order = rotate_variants(variants, r)
            b_order = list(boards) if r % 2 == 0 else list(reversed(boards))
            if log:
                log(f"=== Round {r + 1}/{rounds}: variants={[v[0] for v in order]} ===")
            for board in b_order:
                for variant in order:
                    b_name, v_name = board[0], variant[0]
                    row = run(variant, board, r)
                    runs.append(row)
                    jf.write(json.dumps(row) + "\n")
                    jf.flush()
                    if log:
                        if "error" in row:
                            log(f"  R{r + 1} {b_name:<28s} {v_name:<8s}: ERROR {row['error']}")
                        else:
                            cpu = f" cpu={row['cpu_s']:.2f}s" if row.get("cpu_s") is not None else ""
                            log(f"  R{r + 1} {b_name:<28s} {v_name:<8s}: wall={row['wall_s']:6.2f}s{cpu} exp={row['expansions']}")
    return runs


def main(argv=None, runner=run_process, exporter=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    common_args = []
    if "--" in argv:
        cut = argv.index("--")
        argv, common_args = argv[:cut], argv[cut + 1:]
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--variant", action="append", default=[], metavar="NAME=PATH[::ARGS]",
                    help="variant to benchmark (repeatable; at least two unless --router + --threads is used)")
    ap.add_argument("--router", help="single router binary to compare across --threads")
    ap.add_argument("--threads", help="comma-separated thread counts for --router (e.g. 1,32)")
    ap.add_argument("--dsn-dir", help="folder of pre-exported .dsn files")
    ap.add_argument("--rules-json", help="optional JSON mapping board stem -> list of extra router options")
    ap.add_argument("--demos", action="store_true", help="benchmark KiCad's bundled demo boards")
    ap.add_argument("--rounds", type=int, default=3, help="interleaved rounds (default 3)")
    ap.add_argument("--out", help="directory for per-run outputs and runs.jsonl (default: temp dir)")
    ap.add_argument("--json", help="write full summary JSON here")
    ap.add_argument("--timeout", type=float, default=None, help="per-run timeout in seconds")
    ap.add_argument("--machine", help="machine description to store in JSON")
    ap.add_argument("--idle", action="store_true", help="Check an exclusive timing slot. The default checks output only.")
    ap.add_argument("--warmup", type=int, nargs="?", const=1, metavar="N",
                    help="Discard N passes on all boards before the rounds (default 1 with --idle, else 0).")
    ap.add_argument("--pin-main-cpu", type=int, default=None, metavar="CPU",
                    help="Windows opt-in: pin only the router's main thread to logical CPU N before resume "
                         "and check worker masks against the process and MC8 domains")
    ap.add_argument("--require-identical", action="store_true",
                    help="exit 1 when any board's sessions, expansions or routed counts differ between "
                         "variants or between one variant's own runs (for builds that must route the same)")
    ap.add_argument("boards", nargs="*", help=".dsn or .kicad_pcb board paths")
    args = ap.parse_args(argv)
    if args.rounds < 1:
        ap.error("--rounds must be at least 1")
    if args.warmup is None:
        args.warmup = int(args.idle)
    if args.warmup < int(args.idle):
        ap.error("--warmup must be nonnegative and at least 1 with --idle")
    if args.idle and args.rounds < MIN_RUNS_FOR_VERDICT:
        ap.error("--idle requires at least three interleaved rounds")
    variants = []
    for spec in args.variant:
        try:
            variants.append(parse_variant(spec))
        except ValueError as e:
            ap.error(str(e))
    if bool(args.router) != bool(args.threads):
        ap.error("--router and --threads must be given together")
    if args.router and args.threads:
        for tok in args.threads.split(","):
            tok = tok.strip()
            if not tok.isdigit() or int(tok) < 1:
                ap.error("--threads wants positive integers, not %r" % tok)
            variants.append((f"t{tok}", args.router, ["--threads", tok]))
    if len(variants) < 2:
        ap.error("need at least two variants (--variant ... or --router + --threads)")
    if len({v[0].lower() for v in variants}) != len(variants):  # folder names: Windows folds case
        ap.error("variant names must be distinct")
    pin_info = None
    if args.pin_main_cpu is not None:
        try:
            pin_info = validate_pin_main_cpu(args.pin_main_cpu)
        except (ValueError, RuntimeError, OSError) as e:
            ap.error(str(e))
    if runner is run_process:  # an injected runner starts nothing, so there is nothing to find
        for v_name, exe, _ in variants:
            if shutil.which(exe) is None:
                ap.error("variant %s: no executable at %r" % (v_name, exe))

    own_dir = args.out is None
    work_dir = args.out or tempfile.mkdtemp(prefix="hr-ab-")
    try:
        try:
            boards = collect_boards(dsn_dir=args.dsn_dir, board_paths=args.boards, demos=args.demos,
                                    rules_json=args.rules_json, export_dir=os.path.join(work_dir, "dsns"),
                                    exporter=exporter)
        except (ValueError, RuntimeError, OSError) as e:
            ap.error(str(e))
        protocol = {"warmup": args.warmup, "valid": False}
        runs = []
        try:
            with _timing_guard(protocol) if args.idle else contextlib.nullcontext():
                runs = run_benchmark(variants, boards, args.rounds, work_dir, common_args=common_args,
                                     timeout=args.timeout, runner=runner, warmup=args.warmup, idle=args.idle,
                                     log=lambda m: print(m, file=sys.stderr, flush=True),
                                     pin_main_cpu=args.pin_main_cpu)
        except (OSError, ValueError, subprocess.SubprocessError) as exc:
            protocol["error"] = str(exc)
            print(f"Invalid benchmark. {exc}", file=sys.stderr)
        summary = summarize(runs, [v[0] for v in variants], [b[0] for b in boards])
        if args.idle and not protocol.get("error"):
            for name, board in summary["boards"].items():
                for variant, stats in board["variants"].items():
                    if stats.get("wall_spread") is None or (name == "video" and stats["wall_spread"] > 0.05):
                        summary["failures"].append(f"{name} ({variant}) has no valid timing range.")
        if "error" in protocol:
            summary["failures"].append(protocol["error"])
        protocol["valid"] = (args.idle and not summary["failures"]
                             and not (args.require_identical and summary["differences"]))
        summary["timing"] = protocol
        if not protocol["valid"]:
            for board in summary["boards"].values():
                for comp in board["comparisons"].values():
                    comp.update(ratio=None, verdict="error" if summary["failures"] else "not resolved")
        summary["date"] = datetime.date.today().isoformat()
        summary["machine"] = args.machine or bh.machine_description()
        summary["machine_state"] = "idle" if args.idle else "in use"
        summary["rounds"] = args.rounds
        if pin_info is not None:
            summary["pin_main_cpu"] = pin_info
        summary["runs"] = [{k: v for k, v in r.items() if k not in ("phases", "work")} for r in runs]
        summary["require_identical"] = bool(args.require_identical)
        # The files first: a run can take an hour, and nothing printed after it may lose it.
        if args.json:
            os.makedirs(os.path.dirname(os.path.abspath(args.json)), exist_ok=True)
            with open(args.json, "w", encoding="utf-8", newline="\n") as f:
                json.dump(summary, f, indent=2)
                f.write("\n")
        if args.out:
            with open(os.path.join(work_dir, "summary.json"), "w", encoding="utf-8", newline="\n") as f:
                json.dump(summary, f, indent=2)
                f.write("\n")
        print(format_table(summary))
        for line in summary["differences"]:
            print("differs: " + line, file=sys.stderr)
        if summary["failures"] or (args.require_identical and summary["differences"]):
            return 1
        return 0
    finally:
        if own_dir:
            shutil.rmtree(work_dir, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
