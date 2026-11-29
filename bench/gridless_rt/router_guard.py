"""Observe concurrent HyperRoute jobs on Windows without opening their handles."""
import ctypes as ct
from ctypes import wintypes as wt
import subprocess
import time

kernel = ct.WinDLL("kernel32", use_last_error=True)


class ProcessEntry(ct.Structure):
    _fields_ = [
        ("size", wt.DWORD), ("usage", wt.DWORD), ("pid", wt.DWORD),
        ("heap", ct.c_size_t), ("module", wt.DWORD), ("threads", wt.DWORD),
        ("parent", wt.DWORD), ("priority", wt.LONG), ("flags", wt.DWORD),
        ("exe", wt.WCHAR * 260),
    ]


kernel.CreateToolhelp32Snapshot.argtypes = (wt.DWORD, wt.DWORD)
kernel.CreateToolhelp32Snapshot.restype = wt.HANDLE
kernel.CloseHandle.argtypes = (wt.HANDLE,)
for read in (kernel.Process32FirstW, kernel.Process32NextW):
    read.argtypes = (wt.HANDLE, ct.POINTER(ProcessEntry))
    read.restype = wt.BOOL


def router_pids():
    snapshot = kernel.CreateToolhelp32Snapshot(2, 0)  # TH32CS_SNAPPROCESS
    if snapshot == wt.HANDLE(-1).value:
        raise ct.WinError(ct.get_last_error())
    try:
        entry = ProcessEntry()
        entry.size = ct.sizeof(entry)
        pids = set()
        if not kernel.Process32FirstW(snapshot, ct.byref(entry)):
            raise ct.WinError(ct.get_last_error())
        while True:
            if entry.exe.casefold().startswith("hyperroute") and entry.exe.casefold().endswith(".exe"):
                pids.add(entry.pid)
            if not kernel.Process32NextW(snapshot, ct.byref(entry)):
                error = ct.get_last_error()
                if error != 18:  # ERROR_NO_MORE_FILES
                    raise ct.WinError(error)
                return pids
    finally:
        kernel.CloseHandle(snapshot)


def await_quiet(seconds=10):
    last_busy = start = time.monotonic()
    while time.monotonic() - last_busy < seconds:
        if router_pids():
            last_busy = time.monotonic()
        time.sleep(0.25)
    return round(time.monotonic() - start, 2)


def observe(child, stop, timeout, start):
    samples = 0
    largest_gap = 0
    seen_child = False
    previous = start
    while True:
        pids = router_pids()
        now = time.perf_counter()
        samples += 1
        largest_gap = max(largest_gap, now - previous)
        previous = now
        seen_child |= child.pid in pids
        foreign = pids - {child.pid}
        if foreign or largest_gap > 1:
            stop()
            child.wait()
            break
        if child.poll() is not None:
            break
        if now - start >= timeout:
            stop()
            raise subprocess.TimeoutExpired(child.args, timeout)
        try:
            child.wait(0.1)
        except subprocess.TimeoutExpired:
            pass
    return {"pid": child.pid, "samples": samples, "max_gap_s": round(largest_gap, 4),
            "seen_child": seen_child, "foreign_pids": sorted(foreign),
            "accepted": bool(seen_child and not foreign and largest_gap <= 1)}
