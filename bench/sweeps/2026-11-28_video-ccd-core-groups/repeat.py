"""Repeat the four-worker video test on both halves of each CCD."""
import csv
import ctypes as ct
from ctypes import wintypes as w
import json
import math
import os
from pathlib import Path
import statistics
import subprocess
import sys
import threading
import time
import traceback
from unittest.mock import patch

OUT = Path(__file__).resolve().parent
PREVIOUS = OUT.parent / "2026-11-27_video-ccd-affinity"
sys.path.insert(0, str(PREVIOUS))
import run as bench

GROUPS = {"A": [0,2,4,6], "B": [16,18,20,22], "A_other": [8,10,12,14],
          "B_other": [24,26,28,30], "free": list(range(32))}
MASKS = {k: sum(1 << n for n in v) if k != "free" else 0 for k,v in GROUPS.items()}
ORDERS = [("B_other","A_other","free","B","A"), ("A","B","A_other","B_other","free"),
          ("free","B_other","A","A_other","B")]
pd = ct.WinDLL("pdh")
pvoid = ct.POINTER(ct.c_void_p)


def pdh_func(name, *types):
    f = getattr(pd, name)
    f.restype = w.LONG
    f.argtypes = types
    return f


class PDHValue(ct.Structure):
    _fields_ = [("status", w.DWORD), ("number", ct.c_double)]


open_query = pdh_func("PdhOpenQueryW", w.LPCWSTR, ct.c_size_t, pvoid)
add_counter = pdh_func("PdhAddEnglishCounterW", ct.c_void_p, w.LPCWSTR, ct.c_size_t, pvoid)
collect = pdh_func("PdhCollectQueryData", ct.c_void_p)
get_value = pdh_func("PdhGetFormattedCounterValue", ct.c_void_p, w.DWORD, ct.c_void_p, ct.POINTER(PDHValue))
close_query = pdh_func("PdhCloseQuery", ct.c_void_p)
filetime_p = ct.POINTER(w.FILETIME)
system_times = bench.win("GetSystemTimes", w.BOOL, filetime_p, filetime_p, filetime_p)
process_times = bench.win("GetProcessTimes", w.BOOL, w.HANDLE, filetime_p, filetime_p, filetime_p, filetime_p)


def system_ticks():
    times = [w.FILETIME() for _ in range(3)]
    bench.check(system_times(*(ct.byref(t) for t in times)))
    idle, kernel, user = [(t.dwHighDateTime << 32) + t.dwLowDateTime for t in times]
    return kernel + user, idle


def process_ticks(h):
    times = [w.FILETIME() for _ in range(4)]
    bench.check(process_times(h, *(ct.byref(t) for t in times)))
    return sum((t.dwHighDateTime << 32) + t.dwLowDateTime for t in times[2:])


def require_ok(result):
    if result != 0:
        raise OSError(f"PDH error {result & 0xffffffff:#x}")


class Counters:
    def __init__(self):
        self.query = ct.c_void_p()
        require_ok(open_query(None, 0, ct.byref(self.query)))
        self.handles = []
        for lp in range(32):
            for name in ["Actual Frequency", "% Processor Time"]:
                handle = ct.c_void_p()
                require_ok(add_counter(self.query, rf"\Processor Information(0,{lp})\{name}", 0, ct.byref(handle)))
                self.handles.append(handle)
        require_ok(collect(self.query))

    def sample(self):
        require_ok(collect(self.query))
        sample = []
        for handle in self.handles:
            val = PDHValue()
            error = get_value(handle, 0x200 | 0x8000, None, ct.byref(val))
            sample.append(val.number if error == 0 and val.status in (0,1) and math.isfinite(val.number) else None)
        return sample


def measure(exe, arm, dest):
    counters = Counters()
    data, errors, child = [], [], []
    stop = threading.Event()
    original = bench.kr._resume_windows_child

    def resume(kernel, pid):
        h = bench.check(bench.open_process(0x1000, False, pid))
        child.extend([h, system_ticks(), process_ticks(h)])
        original(kernel,pid)

    def sample():
        try:
            while not stop.wait(2):
                data.append([time.time(), *counters.sample()])
        except BaseException as e:
            errors.append(str(e))

    thread = threading.Thread(target=sample)
    thread.start()
    try:
        with patch.object(bench.kr, "_resume_windows_child", resume):
            row = bench.route(exe, arm, dest)
        system_end = system_ticks()
        router_cpu = process_ticks(child[0]) - child[2]
    finally:
        stop.set()
        thread.join()
        close_query(counters.query)
        if child:
            bench.close(child[0])
    if not row:
        return None
    total = system_end[0] - child[1][0]
    idle = system_end[1] - child[1][1]
    busy = total - idle
    with (dest / "clocks.csv").open("w",newline="") as file:
        writer = csv.writer(file)
        writer.writerow(["unix_time", *(x for lp in range(32) for x in [f"mhz_{lp}",f"busy_pct_{lp}"])])
        writer.writerows(data)
    weight = mhz_weight = 0
    for event in data:
        for lp in GROUPS[arm]:
            clock, activity = event[1+2*lp:3+2*lp]
            if clock is not None and clock>0 and activity is not None and activity>0:
                weight += activity
                mhz_weight += clock*activity
    telemetry = dict(samples=len(data), errors=errors, busy_weighted_mhz=mhz_weight/weight if weight else None,
                     system_capacity_ticks=total, system_busy_ticks=busy, router_cpu_ticks=router_cpu,
                     background_capacity_pct=100*(busy-router_cpu)/total, router_cpu_seconds=router_cpu/1e7)
    row["telemetry"] = telemetry
    bench.save(dest / "trial.json", row)
    return row


def main():
    old = json.loads((PREVIOUS / "environment.json").read_text())
    ref = json.loads((PREVIOUS / "measurements.json").read_text())[0]
    exe = Path(old["exe"])
    bench.OUT, bench.MASKS = OUT, MASKS
    layout = bench.topology()
    for die in ["A","B"]:
        group = GROUPS[die]+GROUPS[die+"_other"]
        selected = [r for r in layout if r["lp"] in group]
        assert len(selected) == len({r["core"] for r in selected}) == 8
        assert len({r["llc"] for r in selected}) == 1
    assert bench.sha(exe) == old["exe_sha256"] and bench.sha(bench.DSN) == old["dsn_sha256"]
    assert bench.sha(bench.BOARD) == old["board_sha256"]
    assert bench.sha(bench.BOARD.with_suffix(".kicad_pro")) == old["project_sha256"]
    assert bench.FLAGS == old["flags"]
    metadata = dict(old, orders=ORDERS, masks={k:hex(v) for k,v in MASKS.items()}, cpu_sets=layout,
                    groups=GROUPS, power_plan=bench.output("powercfg","/getactivescheme"),
                    processor=bench.output("powershell","-NoProfile","-Command","(Get-CimInstance Win32_Processor).Name"))
    metadata.pop("order",None)
    bench.save(OUT / "environment.json", metadata)
    rows = []
    for round_id,order in enumerate(ORDERS,1):
        for arm in order:
            n=len(rows)+1
            for attempt in range(1,10):
                dest = OUT / f"run_{n:02d}_{arm}_{attempt}"
                if (dest / "trial.json").exists():
                    row = json.loads((dest / "trial.json").read_text())
                elif dest.exists():
                    continue
                else:
                    bench.quiet()
                    dest.mkdir()
                    bench.status("measuring", trial=n, round=round_id, group=arm, attempt=attempt)
                    row = measure(exe,arm,dest)
                if not row:
                    continue
                assert all(row[k]==ref[k] for k in ["expansions","searches","ses_sha256","connections","connections_routed","workers"])
                # Keep the first valid uncontended run in each slot. Windows
                # can vary large-page coverage, which we report for every run.
                break
            else:
                raise RuntimeError(f"No accepted {arm} run after {attempt} attempts")
            row.update(round=round_id)
            rows.append(row)
            bench.save(OUT / "measurements.json",rows)
    bench.status("checking KiCad", trials=len(rows))
    env = os.environ.copy()
    env["PATH"] = str(bench.KICAD) + os.pathsep + env["PATH"]
    cmd = [str(bench.KICAD/"python.exe"),str(OUT/"verify_drc.py"),str(OUT/rows[0]["directory"]/"video.ses")]
    subprocess.run(cmd,cwd=OUT,env=env,check=True,creationflags=subprocess.CREATE_NO_WINDOW)
    bench.status("complete", trials=len(rows))


if __name__=="__main__":
    try:
        main()
    except BaseException:
        bench.OUT = OUT
        bench.status("error", detail=traceback.format_exc())
        raise
