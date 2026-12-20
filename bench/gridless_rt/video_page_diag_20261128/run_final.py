"""Run from a hidden Windows console with Python -B. Use a new output directory each time."""
import ctypes as ct
from ctypes import wintypes as wt
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess as sp
import sys
import time
import traceback

here = Path(__file__).resolve().parent
repo = here.parents[2]
out = Path(sys.argv[1]).resolve()
out.mkdir()
sys.path.insert(0, str(here.parent))
from router_guard import await_quiet, observe, router_pids

protocol = json.loads((here.parent / "video_async_affinity_protocol_v2.json").read_bytes())
inputs = {k: Path(v) for k, v in protocol["input_paths"].items()}
env = {k:v for k,v in os.environ.items() if not k.startswith("HYPERROUTE_")}
env.update(protocol["environment"])
env.update(VULKAN_SDK=r"C:\VulkanSDK\1.4.363.1", MSBUILDDISABLENODEREUSE="1", PYTHONDONTWRITEBYTECODE="1")

def save(name, data):
    with (out / name).open("x") as f:
        json.dump(data, f, indent=2)

def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def demand(condition, why):
    if not condition:
        raise ValueError(why)

def run(label, args, is_router=False):
    quiet = await_quiet(20 if label == "overlay" else 2)
    with (out / (label + ".log")).open("xb") as log:
        start = time.perf_counter()
        p = sp.Popen(args, stdout=log, stderr=sp.STDOUT, env=env, cwd=out, creationflags=sp.CREATE_NO_WINDOW)
        try:
            if is_router:
                guard = observe(p, p.kill, 1500, start)
                save(label + "-guard.json", guard)
                demand(guard["accepted"], "router guard " + repr(guard))
            else:
                while p.poll() is None:
                    foreign = router_pids()
                    if foreign:
                        save(label+"-overlap.json", {"pids": sorted(foreign)})
                        raise ValueError("foreign routers " + repr(foreign) + " during " + label)
                    time.sleep(.1)
            code = p.wait()
            save(label + "-exit.json", {"code":code})
            demand(code in ((0,2) if is_router else (0,)), label + " failed. See log.")
        finally:
            if p.poll() is None:
                p.kill()
                p.wait()

def trace_rows(log):
    keys = "request completion array bytes rounded error thread start end sampled memory_ok available commit limit".split()
    rows = []
    for line in log.splitlines():
        if line.startswith("PAGE_TRACE "):
            _, kind, *values = line.split()
            demand(len(values) == len(keys), "incomplete allocator trace")
            rows.append({"kind":kind, **{k:(v if k == "array" else int(v)) for k,v in zip(keys,values)}})
    return rows

def route(label, exe, board):
    if label.startswith("small-"):
        session_dir = out / label
        session_dir.mkdir()
        ses = session_dir / "ecc83-pp.ses"
    else:
        ses = out / (label + ".ses")
    report = out / (label + ".json")
    run(label, [exe,"--input",board,"--output",ses,"--report",report,*protocol["flags"]], True)
    return ses.read_bytes(), json.loads(report.read_bytes())

def work():
    for k,p in inputs.items():
        demand(digest(p) == protocol["input_sha256"][k], "input hash mismatch " + k)
    src, build = out / "src", out / "build"
    if len(sys.argv) > 2:
        previous = Path(sys.argv[2]).resolve()
        build = previous / "build"
        src.mkdir()
        manifest = json.loads((previous/"src/source-sha256.json").read_bytes())
        demand(all(digest(repo/file) == sha for file,sha in manifest.items()), "source drift since isolated build")
        save("src/source-sha256.json",manifest)
        save("reused-build.json",{"path":str(build),"exe_sha256":digest(build/"Release/hyperroute.exe")})
    else:
        run("overlay", [sys.executable,"-B",here / "overlay.py",repo,src])
        run("configure", ["cmake","-S",src,"-B",build,"-G","Visual Studio 18 2026","-A","x64","-DKR_PERSISTENT_RT=ON","-DKR_BUILD_TESTS=OFF"])
        run("build", ["cmake","--build",build,"--config","Release","--target","hyperroute","page_boundary","-j","12","--","/p:CL_MPCount=12","/p:UseMultiToolTask=true","/nodeReuse:false"])
    exe = build / "Release/hyperroute.exe"
    run("boundary", [build / "Release/page_boundary.exe"])
    boundary_log = (out / "boundary.log").read_text()
    rows = trace_rows(boundary_log)
    cases = re.findall(r"^CASE (\d+) ([01]) (\d+) (\d+) (\d+) (.+)$", boundary_log, re.M)
    demand(len(cases) == 6, "six boundary cases")
    for size, injected, backed, blocks, refusals, status in cases:
        kind = "injected" if injected == "1" else "failed" if refusals == "1" else "mapped"
        matches = [r for r in rows if r["kind"] == kind and r["bytes"] == int(size)]
        eligible = int(size) >= 2097152 and (injected == "1" or status.strip() == "ok")
        demand(len(matches) == int(eligible), "boundary trace count")
        if eligible:
            row = matches[0]
            demand(row["rounded"] == (int(size)+2097151)//2097152*2097152, "rounded request")
            demand(row["array"] == "boundary" and row["memory_ok"] and row["start"] <= row["end"] <= row["sampled"], "boundary telemetry")
            demand(row["error"] == 1455 if injected == "1" else (row["error"] != 0) == (kind == "failed"), "capture error")
    save("boundary-validation.json", {"cases":cases,"trace":rows})
    small = Path("D:/hr-item16-demos/ecc83-pp/ecc83-pp.dsn")
    base, b = route("small-original", inputs["exe"], small)
    diag, d = route("small-diagnostic", exe, small)
    demand(base == diag and all(b[k] == d[k] for k in ("expansions","searches")), "small-board equivalence")
    save("small-equivalence.json", {"byte_equal":True,"bytes":len(diag),"expansions":d["expansions"],"searches":d["searches"]})
    session, report = route("video", exe, inputs["dsn"])
    log = (out / "video.log").read_text()
    match = re.search(r"^rt_async (.+)$", log, re.M)
    demand(match, "missing async counters")
    rt = {k:int(v) for k,v in re.findall(r"(\w+)=(\d+)", match[1])}
    demand(rt["queued"] > 0 and rt["conflicts"] == rt["failed"] == 0, "async correctness")
    demand(session == inputs["reference"].read_bytes(), "full-board SES byte mismatch")
    demand(all(report[k] == protocol[k] for k in ("expansions","searches")), "full-board work mismatch")
    trace = trace_rows(log)
    save("video-trace.json", trace)
    save("passed.json", {"direct_byte_equal":True,"bytes":len(session),"sha256":digest(out/"video.ses"),"exe_sha256":digest(exe),"input_sha256":protocol["input_sha256"],"searches":report["searches"],"expansions":report["expansions"],"rt_async":rt})

def locked():
    k = ct.WinDLL("kernel32", use_last_error=True)
    k.CreateMutexW.argtypes = [wt.LPVOID, wt.BOOL, wt.LPCWSTR]
    k.CreateMutexW.restype = wt.HANDLE
    k.WaitForSingleObject.argtypes = [wt.HANDLE, wt.DWORD]
    k.WaitForSingleObject.restype = wt.DWORD
    k.ReleaseMutex.argtypes = k.CloseHandle.argtypes = [wt.HANDLE]
    h = k.CreateMutexW(None,False,r"Local\HyperRouteVideoAffinityPlan47")
    if not h:
        raise ct.WinError(ct.get_last_error())
    try:
        rc = k.WaitForSingleObject(h,0xffffffff)
        if rc not in (0,0x80):
            raise ct.WinError(ct.get_last_error())
        try:
            save("slot.json", {"mutex":r"Local\HyperRouteVideoAffinityPlan47","thread":k.GetCurrentThreadId(),"abandoned":rc==0x80})
            work()
        finally:
            if not k.ReleaseMutex(h):
                raise ct.WinError(ct.get_last_error())
    finally:
        k.CloseHandle(h)

try:
    locked()
except BaseException:
    save("failure.json", {"error":traceback.format_exc()})
    raise
