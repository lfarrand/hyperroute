"""Four-worker CPU placement screen on Lee's Windows PC. One router at a time."""
import argparse
import ctypes as ct
from ctypes import wintypes as w
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import platform
import statistics
import struct
import subprocess as sp
import sys
import time
import traceback
from unittest.mock import patch

OUT = Path(__file__).resolve().parent
ROOT = OUT.parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import kicad_roundtrip as kr

REV = "cbd8f73cd521eb2426dfa723b94cfde4419c141d"
FIXTURE = Path("D:/hr-item16-demos/video")
BOARD = FIXTURE / "video.kicad_pcb"
DSN = FIXTURE / "video.dsn"
BUILD = Path("D:/hr-ccd-screen-04f5d584")
KICAD = Path("C:/Program Files/KiCad/10.0/bin")
MASKS = {"A": 0x55, "B": 0x550000, "split": 0x50005, "free": 0}
ORDERS = [("split", "A", "free", "B"), ("B", "free", "A", "split"), ("A", "B", "split", "free")]
FLAGS = kr.project_rules(str(BOARD)) + ["--threads", "4", "--max-scratch-mb", "2048", "--large-pages"]
K = ct.WinDLL("kernel32", use_last_error=True)


def win(name, restype, *argtypes):
    f = getattr(K, name)
    f.argtypes = argtypes
    f.restype = restype
    return f


snapshot = win("CreateToolhelp32Snapshot", w.HANDLE, w.DWORD, w.DWORD)
close = win("CloseHandle", w.BOOL, w.HANDLE)
open_process = win("OpenProcess", w.HANDLE, w.DWORD, w.BOOL, w.DWORD)
get_mask = win("GetProcessAffinityMask", w.BOOL, w.HANDLE, ct.POINTER(ct.c_size_t), ct.POINTER(ct.c_size_t))
set_mask = win("SetProcessAffinityMask", w.BOOL, w.HANDLE, ct.c_size_t)


def check(ok):
    if not ok:
        raise ct.WinError(ct.get_last_error())
    return ok


class ProcessEntry(ct.Structure):
    _fields_ = [("size", w.DWORD), ("usage", w.DWORD), ("pid", w.DWORD), ("heap", ct.c_size_t),
                ("module", w.DWORD), ("threads", w.DWORD), ("parent", w.DWORD), ("pri", w.LONG),
                ("flags", w.DWORD), ("exe", w.WCHAR * 260)]


def routers():
    h = snapshot(2, 0)
    if h == w.HANDLE(-1).value:
        check(False)
    try:
        entry = ProcessEntry()
        entry.size = ct.sizeof(entry)
        first = win("Process32FirstW", w.BOOL, w.HANDLE, ct.POINTER(ProcessEntry))
        nxt = win("Process32NextW", w.BOOL, w.HANDLE, ct.POINTER(ProcessEntry))
        ok = check(first(h, ct.byref(entry)))
        pids = set()
        while ok:
            if entry.exe.lower() == "hyperroute.exe":
                pids.add(entry.pid)
            ok = nxt(h, ct.byref(entry))
        if ct.get_last_error() != 18:
            check(False)
        return pids
    finally:
        close(h)


def mask_of(h):
    process, system = ct.c_size_t(), ct.c_size_t()
    check(get_mask(h, ct.byref(process), ct.byref(system)))
    return process.value, system.value


def topology():
    f = win("GetSystemCpuSetInformation", w.BOOL, ct.c_void_p, w.DWORD, ct.POINTER(w.DWORD), w.HANDLE, w.DWORD)
    size = w.DWORD()
    f(None, 0, ct.byref(size), None, 0)
    data = ct.create_string_buffer(size.value)
    check(f(data, size.value, ct.byref(size), None, 0))
    rows = []
    pos = 0
    while pos < size.value:
        length, kind = struct.unpack_from("<II", data, pos)
        assert length >= 8
        if kind == 0:
            group, lp, core, llc, numa = struct.unpack_from("<HBBBB", data, pos + 12)
            rows.append(dict(group=group, lp=lp, core=core, llc=llc, numa=numa))
        pos += length
    assert len(rows) == 32 and len({r["core"] for r in rows}) == 16
    for arm, mask in MASKS.items():
        if mask:
            eligible = [r for r in rows if mask & (1 << r["lp"])]
            assert all(r["group"] == 0 for r in eligible)
            assert len({r["core"] for r in eligible}) == len(eligible) == 4
            counts = sorted(sum(r["llc"] == llc for r in eligible) for llc in {r["llc"] for r in eligible})
            assert counts == ([2, 2] if arm == "split" else [4])
    assert {r["llc"] for r in rows if MASKS["A"] & (1 << r["lp"])}.isdisjoint(
        {r["llc"] for r in rows if MASKS["B"] & (1 << r["lp"])})
    return rows


def sha(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()


def save(p, x):
    tmp = p.with_suffix(p.suffix + ".tmp")
    tmp.write_text(json.dumps(x, indent=2), encoding="utf-8")
    tmp.replace(p)


def now():
    return datetime.now(timezone.utc).isoformat()


def status(stage, **extra):
    save(OUT / "status.json", dict(stage=stage, utc=now(), pid=os.getpid(), **extra))
    print(now(), stage, extra, flush=True)


def quiet():
    for _ in range(3):
        while routers():
            time.sleep(8)
        time.sleep(2)
    if routers():
        return quiet()


def output(*args):
    return sp.check_output(args, encoding="utf-8", errors="replace", cwd=ROOT, creationflags=sp.CREATE_NO_WINDOW).strip()


def build():
    assert output("git", "rev-parse", "HEAD") == REV
    assert not output("git", "diff", "HEAD", "--name-only", "--", "CMakeLists.txt", "src", "include", "cmake")
    BUILD.mkdir(exist_ok=True)
    with (BUILD / "build.log").open("a") as log:
        for cmd in (["cmake", "-S", str(ROOT), "-B", str(BUILD), "-G", "Visual Studio 18 2026", "-A", "x64", "-DKR_BUILD_TESTS=OFF"],
                    ["cmake", "--build", str(BUILD), "--config", "Release", "--target", "hyperroute", "--parallel", "8"]):
            sp.run(cmd, stdout=log, stderr=sp.STDOUT, cwd=ROOT, check=True, creationflags=sp.CREATE_NO_WINDOW)
    return BUILD / "Release" / "hyperroute.exe"


def route(exe, arm, dest, extra_env=None):
    ses, report = dest / "video.ses", dest / "video.json"
    command = [str(exe), "--input", str(DSN), "--output", str(ses), "--report", str(report), *FLAGS]
    original = kr._resume_windows_child
    launch = {}

    def prepared(kernel, pid):
        h = check(open_process(0x0600, False, pid))
        try:
            default, system = mask_of(h)
            assert system == 0xffffffff
            if MASKS[arm]:
                check(set_mask(h, MASKS[arm]))
            wanted = MASKS[arm] or system
            actual, _ = mask_of(h)
            assert actual == wanted
            launch.update(pid=pid, inherited_mask=hex(default), observed_mask=hex(actual), utc=now())
            save(dest / "launch.json", dict(**launch, command=command))
        finally:
            close(h)
        launch["t0"] = time.perf_counter()
        original(kernel, pid)

    with (dest / "router.log").open("w") as log, patch.object(kr, "_resume_windows_child", prepared):
        env = os.environ.copy()
        if extra_env:
            env.update(extra_env)
        with kr.windows_job_process(command, stdout=log, stderr=sp.STDOUT, cwd=dest, env=env) as (proc, terminate):
            while True:
                foreign = routers() - {proc.pid}
                if foreign:
                    terminate()
                    proc.wait()
                    save(dest / "overlap.json", dict(foreign=sorted(foreign), utc=now()))
                    return None
                if proc.poll() is not None:
                    break
                actual, _ = mask_of(int(proc._handle))
                assert hex(actual) == launch["observed_mask"]
                if time.perf_counter()-launch["t0"] > 1200:
                    raise TimeoutError("router exceeded 1200 s")
                try:
                    proc.wait(timeout=2)
                except sp.TimeoutExpired:
                    pass
            wall = time.perf_counter() - launch["t0"]
            # Exit 2 is a valid partial route. The same rule is used by tools/ab_bench.py.
            if proc.returncode not in (0, 2):
                raise RuntimeError(f"{dest.name}: router exit {proc.returncode}")
    j = json.loads(report.read_text())
    assert j["workers"] == 4 and j["large_pages"]["requested"] and not j["stopped_early"]
    row = {k:j[k] for k in ["workers", "connections", "connections_routed", "expansions", "searches", "seconds"]}
    row.update(arm=arm, directory=dest.name, exit_code=proc.returncode, wall_seconds=wall, ses_sha256=sha(ses),
               mask=launch["observed_mask"], pages={k:j["large_pages"][k] for k in ["status","bytes","large_bytes"]},
               phases=[{k:p[k] for k in ["phase","seconds","expansions","pool_tasks","pool_stolen"]} for p in j["phases"]])
    save(dest / "measurement.json", row)
    return row


def wait_owner(pid):
    # Keep the process handle. A later process that reuses the same PID cannot prolong this wait.
    h = open_process(0x100000, False, pid)
    if h:
        try:
            wait = win("WaitForSingleObject", w.DWORD, w.HANDLE, w.DWORD)
            while True:
                result = wait(h, 10000)
                if result == 0:
                    break
                if result != 258:
                    check(False)
        finally:
            close(h)
    elif ct.get_last_error() != 87:
        check(False)


def signature(row):
    return [row[k] for k in ["connections","connections_routed","expansions","searches","ses_sha256","pages"]]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--after-pid", type=int, required=True)
    args = parser.parse_args()
    layout = topology()
    assert len(FLAGS) > 5 and DSN.is_file() and BOARD.is_file()
    status("waiting for preceding batch", preceding_pid=args.after_pid)
    wait_owner(args.after_pid)
    quiet()
    status("building release", revision=REV)
    exe = build()
    order = [a for block in ORDERS for a in block]
    metadata = dict(revision=REV, exe=str(exe), exe_sha256=sha(exe), dsn=str(DSN), dsn_sha256=sha(DSN),
                    board_sha256=sha(BOARD), project_sha256=sha(BOARD.with_suffix(".kicad_pro")), flags=FLAGS,
                    cpu_sets=layout, host=platform.platform(), processor=output("powershell","-NoProfile","-Command",
                       "(Get-CimInstance Win32_Processor).Name"), power_plan=output("powercfg","/getactivescheme"),
                    cmake=output("cmake","--version").splitlines()[0], masks={k:hex(v) for k,v in MASKS.items()}, order=order)
    meta = OUT / "environment.json"
    if meta.exists():
        assert json.loads(meta.read_text())["exe_sha256"] == metadata["exe_sha256"]
    save(meta, metadata)
    rows = []
    for i, arm in enumerate(order, 1):
        for attempt in range(1, 100):
            dest = OUT / f"{i:02d}_{arm}_{attempt}"
            if (dest / "measurement.json").exists():
                row = json.loads((dest / "measurement.json").read_text())
                break
            if dest.exists():
                continue
            quiet()
            dest.mkdir()
            status("measuring", run=i, total=len(order), arm=arm, attempt=attempt)
            row = route(exe, arm, dest)
            if row:
                break
        else:
            raise RuntimeError("no uncontended attempt")
        assert not rows or signature(row) == signature(rows[0]), f"output, work or page allocation differs at {i}"
        rows.append(row)
        save(OUT / "measurements.json", rows)
    stats = {}
    for arm in MASKS:
        values = [r["seconds"] for r in rows if r["arm"] == arm]
        stats[arm] = dict(n=len(values),median=statistics.median(values),min=min(values),max=max(values))
    save(OUT / "timings.json", stats)
    quiet()
    status("checking KiCad DRC", runs=len(rows))
    check_script = OUT / "check_drc.py"
    sp.run([str(KICAD / "python.exe"), str(check_script), str(OUT / rows[0]["directory"] / "video.ses")],
           cwd=ROOT, check=True, creationflags=sp.CREATE_NO_WINDOW)
    status("timings and DRC complete", runs=len(rows))


if __name__ == "__main__":
    try:
        main()
    except BaseException:
        status("error", detail=traceback.format_exc())
        raise
