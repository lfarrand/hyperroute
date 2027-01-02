#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Route a set of KiCad boards with one or more routers and score them all with KiCad's own DRC.

Usage:
  python3 tools/bench.py --router build/hyperroute [--out bench-out] [--json results.json] BOARD.kicad_pcb...
  python3 tools/bench.py --router build/hyperroute --demos     # KiCad's bundled demo boards
  python3 tools/bench.py --router build/hyperroute --demos -- --time-limit-s 600   # extra hyperroute options
  # compare routers (same boards, same time cap, same scoring):
  KR_JAVA=/usr/lib/jvm/java-25-openjdk-amd64/bin/java python3 tools/bench.py --demos --route-timeout 1200 \
      --router build/hyperroute --router freerouting-2.6.0.jar \
      --router "fastroute=/opt/fastroute/fastroute -de {dsn} -do {ses} --max-time=1150"

Thread sweep: route one board at several thread counts (hyperroute only); each count is its own
column, and a sweep table follows:
  python3 tools/bench.py --router build/hyperroute --threads 1,2,4,8,16 path/to/video.kicad_pcb

Every row records the round-trip stages separately (`stages`: export, route, import, drc, plus
the bench-only baseline_drc and score), and the stage table shows them.

A corpus: `--boards DIR` routes every .kicad_pcb under DIR, each with the rules of its own
project (.kicad_pro, .kicad_dru), scored as the demos are. DIR/corpus.json, written by
`tools/corpus.py manifest DIR`, says which boards keep their pours and whether the corpus is
synthetic; without it the folder is read as it stands and no pours are kept. The manifest is
printed above the results, and each row carries its board's entry, so that
`tools/bench_history.py record --series NAME` can file the run in a series of its own:
  python3 tools/bench.py --router build/hyperroute --boards ~/boards --route-timeout 600 --json run.json

Other routers at their latest versions: `python3 tools/other_routers.py update DIR`, then pass
`--others DIR/routers.json` (see docs/OTHER_ROUTERS.md).

A router is the hyperroute binary, a Freerouting .jar, or a command template with {dsn} and
{ses} placeholders for any other DSN -> SES router; prefix it with LABEL= to name its column.

Each board is copied, stripped of tracks/vias/copper pours, exported to DSN, routed,
imported back and checked with `kicad-cli pcb drc`. Originals are never modified.
Every router is scored the same way: routed connections are the stripped board's unconnected
items minus those left after import, and violations are reported relative to the unrouted
copy, so pre-existing issues are not counted against any router.

A pad that is not wholly inside the board outline is off the board (plan item 36): connections
to it are not counted, for any router, and every count that left some out says how many
("160/160 (40 off-board not counted)"). Copper a router runs to such a pad earns nothing; the
violations it causes still count.
"""
import argparse
import csv
import ctypes
import ctypes.util
import json
import os
import platform
import re
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from kicad_roundtrip import (  # noqa: E402
    KICAD_DEMO_ROOTS, _pcbnew, explain_rows, fab_exit, fab_request, file_sha256, portable_input_path, round_trip_share,
    router_kind, run_hidden, run_tree, sanitize_provenance_command, sanitize_provenance_path,
    split_command, split_label,
)
import compare_routes  # noqa: E402
import corpus  # noqa: E402
import gap_report  # noqa: E402
import other_routers  # noqa: E402
from kicad_roundtrip import (  # noqa: E402
    _extract_requested_backend, _is_gpuroute_command, normalize_gpuroute_provenance,
)
DEMOS = ["ecc83/ecc83-pp", "interf_u/interf_u", "pic_programmer/pic_programmer", "stickhub/StickHub",
         "multichannel/multichannel_mixer-unrouted", "complex_hierarchy/complex_hierarchy",
         "kit-dev-coldfire-xilinx_5213/kit-dev-coldfire-xilinx_5213", "video/video"]


def demo_boards():
    for root in KICAD_DEMO_ROOTS:
        if os.path.isdir(root):
            return [os.path.join(root, d + ".kicad_pcb") for d in DEMOS if os.path.exists(os.path.join(root, d + ".kicad_pcb"))]
    return []


_MACOS_POWER_MODES = {0: "automatic", 1: "low_power", 2: "high_power"}
_MACOS_THERMAL_STATES = {0: "nominal", 1: "fair", 2: "serious", 3: "critical"}
_COMPETING_PROCS = frozenset({
    "hyperroute", "hyperroute.exe", "clang", "clang++", "clang.exe", "clang++.exe",
    "clang-cl.exe", "cl.exe", "gcc", "g++", "gcc.exe", "g++.exe", "cc1plus", "cc1plus.exe",
    "ninja", "ninja.exe", "cmake", "cmake.exe", "msbuild.exe", "link.exe",
    "freerouting", "freerouting.exe", "kicad-cli", "kicad-cli.exe",
})


def _probe_cmd(cmd, timeout=15):
    """Run a quick read-only environment command and return stdout, or None on failure."""
    try:
        res = run_hidden(list(cmd), capture_output=True, text=True, errors="replace", timeout=timeout)
    except (OSError, subprocess.SubprocessError):
        return None
    if res.returncode != 0:
        return None
    return res.stdout.strip()


def _probe_sysctl(name):
    return _probe_cmd(["sysctl", "-n", name])


def _probe_int(text):
    if text is None:
        return None
    text = text.strip()
    return int(text) if text.isdigit() else None


def _macos_thermal_state():
    """Read NSProcessInfo.processInfo.thermalState on macOS via libobjc, or (None, 'unknown')."""
    try:
        objc_path = ctypes.util.find_library("objc")
        if not objc_path:
            return None, "unknown"
        objc = ctypes.cdll.LoadLibrary(objc_path)
        ctypes.cdll.LoadLibrary("/System/Library/Frameworks/Foundation.framework/Foundation")
        objc.objc_getClass.restype = ctypes.c_void_p
        objc.objc_getClass.argtypes = [ctypes.c_char_p]
        objc.sel_registerName.restype = ctypes.c_void_p
        objc.sel_registerName.argtypes = [ctypes.c_char_p]
        msg_obj = ctypes.CFUNCTYPE(ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p)(("objc_msgSend", objc))
        msg_long = ctypes.CFUNCTYPE(ctypes.c_long, ctypes.c_void_p, ctypes.c_void_p)(("objc_msgSend", objc))
        cls = objc.objc_getClass(b"NSProcessInfo")
        if not cls:
            return None, "unknown"
        info = msg_obj(cls, objc.sel_registerName(b"processInfo"))
        if not info:
            return None, "unknown"
        code = int(msg_long(info, objc.sel_registerName(b"thermalState")))
        return code, _MACOS_THERMAL_STATES.get(code, f"unknown({code})")
    except (OSError, AttributeError, ValueError):
        return None, "unknown"


def _parse_pmset_batt(text):
    """Parse `pmset -g batt` into power source and battery percent."""
    source = "unknown"
    battery_pct = None
    if text:
        if "'AC Power'" in text or "AC Power" in text:
            source = "ac"
        elif "'Battery Power'" in text or "Battery Power" in text:
            source = "battery"
        m = re.search(r"(\d+)%", text)
        if m:
            battery_pct = int(m.group(1))
    return source, battery_pct


def _parse_pmset_settings(text):
    """Parse `pmset -g` for powermode, lowpowermode, and sleep prevention."""
    power_mode = "unknown"
    power_mode_raw = None
    low_power = None
    sleep_prevented_by = []
    if text:
        m = re.search(r"(?m)^\s*powermode\s+(\d+)\b", text)
        if m:
            power_mode_raw = int(m.group(1))
            power_mode = _MACOS_POWER_MODES.get(power_mode_raw, f"mode_{power_mode_raw}")
            low_power = (power_mode_raw == 1)
        m_lp = re.search(r"(?m)^\s*lowpowermode\s+(\d+)\b", text)
        if m_lp:
            low_power = (int(m_lp.group(1)) != 0)
            if low_power and power_mode == "unknown":
                power_mode = "low_power"
        m_sp = re.search(r"sleep prevented by ([^)\n]+)", text)
        if m_sp:
            sleep_prevented_by = list(dict.fromkeys(p.strip() for p in m_sp.group(1).split(",") if p.strip()))
    return power_mode, power_mode_raw, low_power, sleep_prevented_by


def _parse_pmset_therm(text):
    """Parse `pmset -g therm` for CPU speed/scheduler/core limits and notes."""
    limits = {"cpu_speed_limit": None, "cpu_available_cpus": None, "cpu_scheduler_limit": None}
    notes = []
    if text:
        for key, field in (("CPU_Speed_Limit", "cpu_speed_limit"),
                           ("CPU_Available_CPUs", "cpu_available_cpus"),
                           ("CPU_Scheduler_Limit", "cpu_scheduler_limit")):
            m = re.search(rf"\b{key}\s*=\s*(\d+)", text)
            if m:
                limits[field] = int(m.group(1))
        for line in text.splitlines():
            s = line.strip()
            if s and (s.startswith("Note:") or "warning" in s.lower() or "limit" in s.lower()):
                notes.append(s)
    return limits, notes


def _collect_macos_env(env):
    sysctl = _probe_sysctl
    env["model"] = sysctl("hw.model")
    prod = sysctl("kern.osproductversion")
    build = sysctl("kern.osversion")
    if prod:
        env["os_version"] = f"macOS {prod} ({build})" if build else f"macOS {prod}"
    cpu = env["cpu"]
    cpu["brand"] = sysctl("machdep.cpu.brand_string") or cpu["brand"]
    cpu["physical_cpus"] = _probe_int(sysctl("hw.physicalcpu"))
    cpu["logical_cpus"] = _probe_int(sysctl("hw.logicalcpu")) or cpu["logical_cpus"]
    cpu["active_cpus"] = _probe_int(sysctl("hw.activecpu")) or cpu["logical_cpus"]
    env["memory_bytes"] = _probe_int(sysctl("hw.memsize"))
    nlevels = _probe_int(sysctl("hw.nperflevels")) or 0
    levels = []
    perf_cpus = 0
    eff_cpus = 0
    for idx in range(nlevels):
        name = sysctl(f"hw.perflevel{idx}.name") or f"level{idx}"
        phys = _probe_int(sysctl(f"hw.perflevel{idx}.physicalcpu"))
        logi = _probe_int(sysctl(f"hw.perflevel{idx}.logicalcpu"))
        levels.append({"level": idx, "name": name, "physical_cpus": phys, "logical_cpus": logi})
        count = phys if phys is not None else (logi or 0)
        if name.lower() == "efficiency":
            eff_cpus += count
        else:
            perf_cpus += count
    if levels:
        cpu["perflevels"] = levels
        cpu["performance_cpus"] = perf_cpus
        cpu["efficiency_cpus"] = eff_cpus
    batt_txt = _probe_cmd(["pmset", "-g", "batt"])
    source, batt_pct = _parse_pmset_batt(batt_txt)
    set_txt = _probe_cmd(["pmset", "-g"])
    pmode, pmode_raw, low_power, prevented = _parse_pmset_settings(set_txt)
    env["power"].update({
        "source": source,
        "battery_percent": batt_pct,
        "power_mode": pmode,
        "power_mode_raw": pmode_raw,
        "low_power_mode": low_power,
        "sleep_prevented_by": prevented,
    })
    therm_txt = _probe_cmd(["pmset", "-g", "therm"])
    limits, notes = _parse_pmset_therm(therm_txt)
    code, state_name = _macos_thermal_state()
    phys = cpu["physical_cpus"]
    throttled = bool(
        (code is not None and code >= 2)
        or (limits["cpu_speed_limit"] is not None and limits["cpu_speed_limit"] < 100)
        or (limits["cpu_scheduler_limit"] is not None and limits["cpu_scheduler_limit"] < 100)
        or (limits["cpu_available_cpus"] is not None and phys is not None and limits["cpu_available_cpus"] < phys)
    )
    env["thermal"].update({
        "state": state_name,
        "state_code": code,
        "cpu_speed_limit": limits["cpu_speed_limit"],
        "cpu_available_cpus": limits["cpu_available_cpus"],
        "cpu_scheduler_limit": limits["cpu_scheduler_limit"],
        "throttled": throttled,
        "notes": notes,
    })
    if source == "battery":
        env["warnings"].append("Host is on battery power. Connect AC power before timed runs.")
    if low_power:
        env["warnings"].append("Low Power Mode is active. Disable it before timed runs.")
    if throttled:
        env["warnings"].append("Thermal limit is active. Wait until thermal state returns to nominal.")
    if not env["kicad"]["python_has_pcbnew"]:
        env["warnings"].append(
            "Current Python has no pcbnew module. Export boards with KiCad's bundled Python on macOS."
        )


def _collect_linux_env(env):
    cpu = env["cpu"]
    try:
        with open("/proc/cpuinfo", encoding="utf-8", errors="replace") as f:
            text = f.read()
        m = re.search(r"model name\s*:\s*(.+)", text)
        if m:
            cpu["brand"] = m.group(1).strip()
    except OSError:
        pass
    try:
        if hasattr(os, "sched_getaffinity"):
            cpu["active_cpus"] = len(os.sched_getaffinity(0))
    except OSError:
        pass
    try:
        with open("/proc/meminfo", encoding="utf-8", errors="replace") as f:
            m = re.search(r"MemTotal:\s*(\d+)\s*kB", f.read())
        if m:
            env["memory_bytes"] = int(m.group(1)) * 1024
    except OSError:
        pass
    ps_dir = "/sys/class/power_supply"
    if os.path.isdir(ps_dir):
        mains_online = None
        batt_pct = None
        for name in sorted(os.listdir(ps_dir)):
            base = os.path.join(ps_dir, name)
            try:
                with open(os.path.join(base, "type"), encoding="utf-8") as f:
                    kind = f.read().strip().lower()
            except OSError:
                continue
            if kind == "mains":
                try:
                    with open(os.path.join(base, "online"), encoding="utf-8") as f:
                        mains_online = (f.read().strip() == "1")
                except OSError:
                    pass
            elif kind == "battery" and batt_pct is None:
                try:
                    with open(os.path.join(base, "capacity"), encoding="utf-8") as f:
                        val = f.read().strip()
                        if val.isdigit():
                            batt_pct = int(val)
                except OSError:
                    pass
        if mains_online is True:
            env["power"]["source"] = "ac"
        elif mains_online is False:
            env["power"]["source"] = "battery"
            env["warnings"].append("Host is on battery power. Connect AC power before timed runs.")
        env["power"]["battery_percent"] = batt_pct
    gov_path = "/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor"
    try:
        with open(gov_path, encoding="utf-8") as f:
            gov = f.read().strip()
        if gov:
            env["power"]["power_mode"] = gov
    except OSError:
        pass
    tz_dir = "/sys/class/thermal"
    if os.path.isdir(tz_dir):
        temps = []
        for name in sorted(os.listdir(tz_dir)):
            if not name.startswith("thermal_zone"):
                continue
            try:
                with open(os.path.join(tz_dir, name, "temp"), encoding="utf-8") as f:
                    val = int(f.read().strip())
                if val > 0:
                    temps.append(val / 1000.0)
            except (OSError, ValueError):
                pass
        if temps:
            env["thermal"]["state"] = "reported"
            env["thermal"]["notes"] = [f"max_zone_c={max(temps):.1f}"]


def _collect_windows_env(env):
    cpu = env["cpu"]
    try:
        import winreg
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE,
                            r"HARDWARE\DESCRIPTION\System\CentralProcessor\0") as key:
            name, _ = winreg.QueryValueEx(key, "ProcessorNameString")
            if name and name.strip():
                cpu["brand"] = name.strip()
    except (ImportError, OSError):
        pass
    scheme = _probe_cmd(["powercfg", "/getactivescheme"])
    if scheme:
        env["power"]["power_mode"] = scheme
    try:
        kernel = ctypes.WinDLL("kernel32", use_last_error=True)
        status = (ctypes.c_ubyte * 12)()
        if kernel.GetSystemPowerStatus(ctypes.byref(status)):
            if status[0] == 1:
                env["power"]["source"] = "ac"
            elif status[0] == 0:
                env["power"]["source"] = "battery"
                env["warnings"].append("Host is on battery power. Connect AC power before timed runs.")
            if status[2] <= 100:
                env["power"]["battery_percent"] = int(status[2])
    except (OSError, AttributeError):
        pass


def _probe_competing_processes():
    """Return sorted names of active competing build/router/KiCad processes, or []."""
    if os.name == "nt":
        text = _probe_cmd(["tasklist", "/FO", "CSV", "/NH"])
        if not text:
            return []
        found = set()
        for row in csv.reader(text.splitlines()):
            if len(row) >= 2 and row[1].isdigit() and row[0].lower() in _COMPETING_PROCS:
                found.add(row[0].lower())
        return sorted(found)
    text = _probe_cmd(["ps", "-eo", "comm="])
    if not text:
        return []
    found = set()
    for line in text.splitlines():
        name = os.path.basename(line.strip()).lower()
        if name in _COMPETING_PROCS:
            found.add(name)
    return sorted(found)


def collect_env():
    """Inspect host CPU cores, power state, thermal state, slot load and KiCad tools."""
    logical = os.cpu_count()
    cli_ver = _probe_cmd(["kicad-cli", "version"])
    has_pcbnew = False
    pcbnew_ver = None
    try:
        mod = _pcbnew()
        has_pcbnew = mod is not None
        get_ver = getattr(mod, "GetBuildVersion", None) if has_pcbnew else None
        if callable(get_ver):
            pcbnew_ver = str(get_ver()).strip() or None
    except Exception:
        has_pcbnew = False
    load_avg = None
    if hasattr(os, "getloadavg"):
        try:
            load_avg = [round(x, 2) for x in os.getloadavg()]
        except OSError:
            load_avg = None
    competing = _probe_competing_processes()
    env = {
        "platform": platform.system(),
        "machine": platform.machine(),
        "os_version": platform.release(),
        "model": None,
        "cpu": {
            "brand": platform.processor() or platform.machine(),
            "logical_cpus": logical,
            "physical_cpus": None,
            "active_cpus": logical,
            "perflevels": [],
            "performance_cpus": None,
            "efficiency_cpus": None,
        },
        "memory_bytes": None,
        "slot": {
            "load_avg": load_avg,
            "competing_processes": competing,
            "exclusive": not competing,
        },
        "power": {
            "source": "unknown",
            "battery_percent": None,
            "power_mode": "unknown",
            "power_mode_raw": None,
            "low_power_mode": None,
            "sleep_prevented_by": [],
        },
        "thermal": {
            "state": "unknown",
            "state_code": None,
            "cpu_speed_limit": None,
            "cpu_available_cpus": None,
            "cpu_scheduler_limit": None,
            "throttled": False,
            "notes": [],
        },
        "kicad": {
            "cli_version": cli_ver,
            "python_has_pcbnew": has_pcbnew,
            "pcbnew_version": pcbnew_ver,
        },
        "warnings": [],
    }
    if competing:
        env["warnings"].append(
            "Competing processes are active: " + ", ".join(competing) + ". Wait for an exclusive slot."
        )
    sys_name = env["platform"]
    if sys_name == "Darwin":
        _collect_macos_env(env)
    elif sys_name == "Linux":
        _collect_linux_env(env)
    elif sys_name == "Windows" or os.name == "nt":
        _collect_windows_env(env)
    return env


def format_env(env):
    """Render collect_env() output as a concise plain-text report."""
    cpu = env["cpu"]
    slot = env.get("slot") or {}
    pwr = env["power"]
    thm = env["thermal"]
    kc = env["kicad"]
    host = f"{env['platform']} {env['machine']} ({env['os_version']})"
    if env.get("model"):
        host += f", model {env['model']}"
    lines = [f"Host: {host}", f"CPU: {cpu['brand']}"]
    core_parts = [f"active={cpu['active_cpus']}", f"logical={cpu['logical_cpus']}"]
    if cpu["physical_cpus"] is not None:
        core_parts.append(f"physical={cpu['physical_cpus']}")
    if cpu["perflevels"]:
        level_text = ", ".join(
            f"{lv['name']}={lv['physical_cpus'] if lv['physical_cpus'] is not None else lv['logical_cpus']}"
            for lv in cpu["perflevels"]
        )
        core_parts.append(f"levels=[{level_text}]")
    if cpu["performance_cpus"] is not None or cpu["efficiency_cpus"] is not None:
        core_parts.append(f"performance={cpu['performance_cpus']}")
        core_parts.append(f"efficiency={cpu['efficiency_cpus']}")
    lines.append("Cores: " + ", ".join(core_parts))
    if env.get("memory_bytes"):
        lines.append(f"Memory: {env['memory_bytes'] / (1024 ** 3):.1f} GiB")
    slot_parts = [f"exclusive={'yes' if slot.get('exclusive', True) else 'no'}"]
    if slot.get("load_avg") is not None:
        slot_parts.append("load_avg=" + "/".join(f"{x:.2f}" for x in slot["load_avg"]))
    if slot.get("competing_processes"):
        slot_parts.append("competing=" + ",".join(slot["competing_processes"]))
    lines.append("Slot: " + ", ".join(slot_parts))
    pwr_parts = [f"source={pwr['source']}"]
    if pwr["battery_percent"] is not None:
        pwr_parts.append(f"battery={pwr['battery_percent']}%")
    pwr_parts.append(f"mode={pwr['power_mode']}")
    if pwr["low_power_mode"] is not None:
        pwr_parts.append(f"low_power={'on' if pwr['low_power_mode'] else 'off'}")
    if pwr["sleep_prevented_by"]:
        pwr_parts.append("sleep_prevented_by=" + ",".join(pwr["sleep_prevented_by"]))
    lines.append("Power: " + ", ".join(pwr_parts))
    thm_parts = [f"state={thm['state']}", f"throttled={'yes' if thm['throttled'] else 'no'}"]
    for key, label in (("cpu_speed_limit", "cpu_speed_limit"),
                       ("cpu_available_cpus", "cpu_available_cpus"),
                       ("cpu_scheduler_limit", "cpu_scheduler_limit")):
        if thm.get(key) is not None:
            thm_parts.append(f"{label}={thm[key]}")
    lines.append("Thermal: " + ", ".join(thm_parts))
    if thm["notes"]:
        lines.append("Thermal notes: " + "; ".join(thm["notes"]))
    kc_parts = [f"kicad-cli={kc['cli_version'] or 'missing'}",
                f"pcbnew={'yes' if kc['python_has_pcbnew'] else 'no'}"]
    if kc["pcbnew_version"]:
        kc_parts.append(f"pcbnew_version={kc['pcbnew_version']}")
    lines.append("KiCad: " + ", ".join(kc_parts))
    for w in env["warnings"]:
        lines.append("Warning: " + w)
    return "\n".join(lines)


def check_env_main(json_path=None):
    env = collect_env()
    print(format_env(env))
    if json_path:
        write_json(json_path, env)
    return 0


def violation_types(signatures):
    types = {}
    for sig in signatures:  # count by type, from violations matched by identity
        t = sig.split("|", 1)[0]
        types[t] = types.get(t, 0) + 1
    return types


def off_board_count(row):
    """Connections left out of a row's count because they end on a pad off the board (plan
    item 36); 0 for a row without any, or scored before the rule."""
    return (row.get("score") or {}).get("off_board") or 0


def routed_cell(row):
    """A row's routed/connections as every table shows it: a count that left connections out
    always says how many, so a board is never shown complete with something unnamed."""
    sc = row.get("score") or {}
    off = off_board_count(row)
    cell = f"{sc.get('routed', '')}/{sc.get('connections', '')}"
    if off:
        cell += f" ({off} off-board not counted)"
    if (row.get("off_board") or {}).get("router_agrees") is False:
        cell += " (the router's off-board pads differ from KiCad's)"
    return cell


def table(rows):
    """Markdown results table plus one total line per router. A board a router failed on
    counts as nothing routed, against the connections the other routers saw there, so every
    router's total is over the same work."""
    out = ["| board | router | routed (KiCad) | % | time (s) | vias | track (mm) | new DRC violations |",
           "|---|---|---|---|---|---|---|---|"]
    board_conns, board_off = {}, {}
    for r in rows:
        if "score" in r and "error" not in r:
            board_conns[r.get("board")] = max(board_conns.get(r.get("board"), 0), r["score"]["connections"])
            board_off[r.get("board")] = max(board_off.get(r.get("board"), 0), off_board_count(r))
    totals = {}
    for r in rows:
        label = r.get("label", "")
        check = r.get("fab_check")
        if check:
            label += f" ({check['requested_tier']})"
        t = totals.setdefault(label, {"routed": 0, "boards": set(), "seconds": 0.0, "violations": 0, "failed": 0})
        t["boards"].add(r.get("board"))
        if check:
            label += f" original KiCad DRC {check['original_kicad_drc']}, {check['verdict']}"
            if check["exit_code"] != 0:
                t["unaccepted"] = t.get("unaccepted", 0) + 1
        if "error" in r or "score" not in r:
            t["failed"] += 1
            out.append(f"| {board_name(r)} | {label} | {r.get('error', 'no result')[:60]} | | "
                       f"{r.get('route_seconds', 0):.1f} | | | |")
            continue
        sc, cu = r["score"], r.get("copper", {})
        new = r.get("new_violations", [])
        types = violation_types(new)
        t["routed"] += sc["routed"]
        t["seconds"] += r.get("route_seconds", 0)
        t["violations"] += len(new)
        cap = " (cap)" if r.get("timed_out") else " (limit)" if (r.get("router") or {}).get("stopped_early") else ""
        out.append(f"| {board_name(r)} | {label} | {routed_cell(r)} | {sc['percent']:.1f} | "
                   f"{r.get('route_seconds', 0):.2f}{cap} | {cu.get('vias', '')} | {cu.get('track_mm', '')} | "
                   f"{len(new)}{' ' + json.dumps(types) if types else ''} |")
    out.append("")
    out.append("| router | boards scored | routed (KiCad) | total time (s) | new DRC violations |")
    out.append("|---|---|---|---|---|")
    for label, t in totals.items():
        conns = sum(board_conns.get(b, 0) for b in t["boards"])
        pct = 100.0 * t["routed"] / conns if conns else 0.0
        n = len(t["boards"])
        off = sum(board_off.get(b, 0) for b in t["boards"])
        if "unaccepted" in t:
            label += f" ({t['unaccepted']} failed or incomplete)"
        out.append(f"| {label} | {n - t['failed']}/{n} | {t['routed']}/{conns} "
                   f"({pct:.1f}%){f', {off} off-board not counted' if off else ''} | {t['seconds']:.1f} | "
                   f"{t['violations']} |")
    out.append("")
    out.append("A board without a result counts as nothing routed; times count the boards with a result.")
    if any(board_off.values()):
        out.append("Off-board: a connection to a pad that is not wholly inside the board outline is not counted, "
                   "for any router (plan item 36); the count beside it is of the pads on the board.")
    if any((r.get("off_board") or {}).get("router_agrees") is False for r in rows):
        out.append("The router's off-board pads differ from KiCad's on a row above: its `off_board` field lists "
                   "them (`only_kicad`, `only_router`), and the regression gate fails on it.")
    if any((r.get("router") or {}).get("stopped_early") for r in rows):
        out.append("(limit): the router reached its `--time-limit-s` and wrote what it had; the board is not "
                   "one the router failed on.")
    return "\n".join(out)


def _ratio(ours, theirs):
    return "" if ours is None or not theirs else f"{ours / theirs:.2f}x"


def original_table(rows):
    """Markdown table reading each result against the routing the board came with (vias, track
    length), for the boards that came routed; "" if none did. A ratio is given only where both
    routings leave the same number of connections open: copper is only comparable between
    routings that connect the same things, and a result that routed less has less copper for
    that reason."""
    shown = [r for r in rows if r.get("original") and "score" in r and "error" not in r]
    if not shown:
        return ""
    out = ["| board | router | unconnected: ours | original | vias: ours | original | ratio | "
           "track (mm): ours | original | ratio |", "|---|---|---|---|---|---|---|---|---|---|"]
    for r in shown:
        cu, og = r.get("copper", {}), r["original"]
        same = og.get("unconnected") == r["score"]["unconnected"]
        vias = _ratio(cu.get("vias"), og["vias"]) if same else ""
        length = _ratio(cu.get("track_mm"), og["track_mm"]) if same else ""
        out.append(f"| {board_name(r)} | {r.get('label', '')} | {r['score']['unconnected']} | {og.get('unconnected', '')} | "
                   f"{cu.get('vias', '')} | {og['vias']} | {vias} | {cu.get('track_mm', '')} | {og['track_mm']} | {length} |")
    out.append("")
    out.append("Original: the tracks and vias the board file came with, before it was stripped for routing; "
               "its pours are not counted as track. A ratio is given only where both leave the same number "
               "of connections open; elsewhere the copper is not comparable.")
    return "\n".join(out)


def unrouted_table(rows):
    """Markdown table of what each board left unrouted and why, from the router's
    --explain-unrouted report (hyperroute only); "" if no row has one."""
    out = []
    for r in rows:
        report = r.get("router") or {}
        if not any(d.get("explain") for d in report.get("unrouted_details", [])):
            continue
        for net, pad, kind, blockers, where, stage in explain_rows(report)[0]:
            cells = [board_name(r), r.get("label", ""), net, pad, kind, blockers, where, stage]
            out.append("| " + " | ".join(str(c).replace("|", "\\|") for c in cells) + " |")
    if not out:
        return ""
    return "\n".join(["| board | router | net | pad | kind | nets in the way (cells) | at (mm) | lost at |",
                      "|---|---|---|---|---|---|---|---|"] + out)


def unreported_table(rows):
    """Markdown table of the nets KiCad counts a connection open on that hyperroute's own
    report does not account for (`open_not_reported` of a row, tools/kicad_roundtrip.py), and
    of the connections its report says it could not attempt because a pin of the DSN was not
    found; "" when no row has either. A row here is a connection missing from the router's own
    count of what is open: its figures alone would show the board more complete than it is."""
    out = []
    for r in rows:
        report = r.get("router") or {}
        nets, pins = r.get("open_not_reported") or [], report.get("pins_not_found") or []
        if not nets and not pins:
            continue
        cells = [board_name(r), r.get("label", ""), ", ".join(nets), report.get("connections_not_attempted", 0),
                 ", ".join("%s (%s)" % (p.get("pin", ""), p.get("net", "")) for p in pins)]
        out.append("| " + " | ".join(str(c).replace("|", "\\|") for c in cells) + " |")
    if not out:
        return ""
    return "\n".join(["| board | router | open by KiCad's count, not in the router's report | connections not attempted "
                      "| pins not found (net) |", "|---|---|---|---|---|"] + out)


def board_name(row):
    """The board as a table shows it: a row of a synthetic corpus says so."""
    return corpus.board_label(row.get("board", ""), row.get("synthetic"))


def inside(path, folder):
    """True if path is folder or under it (links and relative parts resolved)."""
    path, folder = os.path.realpath(path), os.path.realpath(folder)
    try:
        return os.path.commonpath([path, folder]) == folder
    except ValueError:  # different drives on Windows
        return False


def corpus_boards(folder, keep_pours=False):
    """(manifest, [(board path, manifest entry)]) for --boards: the folder's manifest, or the
    folder as read when it has none. keep_pours is the command's --keep-pours: it keeps every
    board's pours, so every entry says so, and the table and the record describe the run as it
    was routed rather than as the manifest on disk has it."""
    manifest = corpus.for_bench(folder)
    if keep_pours:
        manifest = dict(manifest, boards=[dict(b, keep_pours=True) for b in manifest["boards"]])
    return manifest, [(os.path.join(folder, b["file"]), b) for b in manifest["boards"]]


STAGES = ("export", "route", "import", "drc")


def stage_table(rows):
    """Markdown table of the round-trip stages per board and router: what a user's run costs
    beyond routing, and that cost as a share of the end-to-end run."""
    out = ["| board | router | export (s) | route (s) | import (s) | DRC (s) | outside the router |",
           "|---|---|---|---|---|---|---|"]
    for r in rows:
        st = r.get("stages") or {}
        share = round_trip_share(st)
        cells = [f"{st[k]:.2f}" if k in st else "" for k in STAGES]
        out.append(f"| {board_name(r)} | {r.get('label', '')} | " + " | ".join(cells) +
                   f" | {'' if share is None else f'{100 * share:.0f}%'} |")
    return "\n".join(out)


def incomplete_fab_check(tier):
    return {"requested_tier": tier, "original_kicad_drc": "unchecked",
            "verdict": "incomplete", "exit_code": 2}


def _is_gpuroute_row(row, cmd, prov, meta):
    if isinstance(prov, dict) and prov.get("router") == "gpuroute":
        return True
    if _is_gpuroute_command(cmd):
        return True
    if (row or {}).get("label") in ("gpuroute", "gpuroute-hip"):
        return True
    if (meta or {}).get("label") in ("gpuroute", "gpuroute-hip"):
        return True
    return False


def attach_external_provenance(row, router, meta=None):
    """Attach and normalize backend provenance on an external router bench row."""
    kind = router_kind(router)
    if kind == "hyperroute":
        return row
    meta = meta or {}
    cmd = split_command(router)
    existing = row.get("provenance")
    had_existing = isinstance(existing, dict)
    prov = dict(existing) if had_existing else {}
    is_gpuroute = _is_gpuroute_row(row, cmd, prov, meta)
    req_backend = (
        _extract_requested_backend(cmd)
        or meta.get("requested_backend")
        or meta.get("backend")
    )
    if is_gpuroute:
        stage_status = prov.get("stage_report_status")
        if not had_existing:
            stage_status = "missing"
        prov = normalize_gpuroute_provenance(
            prov, requested_backend=req_backend, stage_report_status=stage_status,
        )
        # Never allow a HIP manifest entry to restore or stay attached on a non-HIP run.
        meta_backend = str(meta.get("requested_backend") or meta.get("backend") or "").strip().lower()
        if meta_backend == "hip" and prov.get("backend") != "hip":
            meta_bpath = sanitize_provenance_path(meta.get("binary_path")) if meta.get("binary_path") else None
            meta_bsha = meta.get("binary_sha256")
            same_path = bool(meta_bpath and prov.get("binary_path") == meta_bpath)
            if same_path or (not prov.get("binary_path") and meta_bsha and prov.get("binary_sha256") == meta_bsha):
                prov["binary_path"] = None
                prov["binary_sha256"] = None
                prov["library_verified"] = False
    else:
        inferred_backend = "jvm" if kind == "freerouting" else "cpu"
        meta_backend = str(meta.get("backend") or "").strip().lower() or None
        if not prov.get("backend"):
            if meta_backend == "hip" or _extract_requested_backend(cmd) == "hip":
                prov["requested_backend"] = prov.get("requested_backend") or "hip"
                prov["backend"] = "unknown"
                prov["backend_verified"] = False
            else:
                prov["backend"] = meta.get("backend") or inferred_backend
        can_backfill_binary = (
            prov.get("backend") != "unknown"
            and prov.get("backend_verified", True)
            and (meta_backend is None or prov.get("backend") == meta_backend)
        )
        if can_backfill_binary:
            if not prov.get("binary_path") and meta.get("binary_path"):
                prov["binary_path"] = sanitize_provenance_path(meta["binary_path"])
            if not prov.get("binary_sha256"):
                prov["binary_sha256"] = meta.get("binary_sha256") or file_sha256(meta.get("binary_path"))
    if not isinstance(prov.get("stages"), list) or not prov["stages"]:
        timed_out = bool(row.get("timed_out") or row.get("error") == "timeout")
        prov["stages"] = [{
            "stage": "route",
            "command": sanitize_provenance_command(cmd),
            "exit_code": row.get("router_exit"),
            "timed_out": timed_out,
            "seconds": round(float(row.get("route_seconds") or 0.0), 3),
            "shims": list(prov.get("shims") or []),
        }]
    prov.setdefault("shims", [])
    prov.setdefault("format_downgrade", None)
    prov.setdefault("zone_refill", "bench_kicad_pipeline" if row.get("refill_routed") else "none")
    if "failed_stage" not in prov:
        prov["failed_stage"] = "route" if "error" in row else None
    elif "error" in row and not prov["failed_stage"]:
        prov["failed_stage"] = "route"
    for key in ("source", "licence", "commit"):
        if meta.get(key) and key not in prov:
            prov[key] = meta[key]
    if row.get("router_version") and "router_version" not in prov:
        prov["router_version"] = row["router_version"]
    row["provenance"] = prov
    return row


def merge_rows(runs):
    """One list of rows from several runs' lists, in the order the tables want: board by board
    (first seen first), and within a board the routers in the order the runs were given. It is
    how runs made one router at a time (the benchmark workflow's parallel jobs) become one table.
    Keep the first result for each router and tier unless a repeat has a higher failure code."""
    by_board, versions = {}, {}
    for rows in runs:
        for r in rows:
            have = by_board.setdefault(r.get("board"), {})
            check = r.get("fab_check", {})
            key = (r.get("label", ""), check.get("requested_tier"))
            if key not in have or check.get("exit_code", 0) > have[key].get("fab_check", {}).get("exit_code", 0):
                have[key] = r
            if not versions.get(key):
                versions[key] = r.get("router_version")
    # A run that was cut short has no row for the boards it never reached. Each is given one
    # that says so, so every router's total is over the same boards (a board without a result
    # counts as nothing routed), not over the boards it happened to finish.
    out = []
    for b, have in by_board.items():
        for key, version in versions.items():
            if key in have:
                out.append(have[key])
                continue
            label, tier = key
            row = {"board": b, "label": label, "error": "no result: its run did not reach this board", "route_seconds": 0}
            if version:
                row["router_version"] = version
            if tier:
                row["fab_check"] = incomplete_fab_check(tier)
            out.append(row)
    return out


def versions_table(rows):
    """The version each other router ran at (rows carry it from the manifest), or None."""
    versions = {}
    for r in rows:
        if r.get("router_version"):
            versions.setdefault(r.get("label", ""), r["router_version"])
    if not versions:
        return None
    return "\n".join(["| router | version |", "|---|---|"] + [f"| {k} | {v} |" for k, v in versions.items()])


def merge_main(paths, md_path, json_path):
    runs = []
    for path in paths:
        try:
            with open(path, encoding="utf-8") as f:
                rows = json.load(f)
        except (OSError, ValueError) as e:  # one run's file cut short must not cost the others their table
            print(f"--merge: {path} left out: {e}", file=sys.stderr)
            continue
        if not isinstance(rows, list):
            raise SystemExit(f"{path}: not a list of result rows")
        runs.append(rows)
    rows = merge_rows(runs)
    if not rows:
        raise SystemExit("--merge: no result rows in " + ", ".join(paths))
    md = table(rows)
    versions = versions_table(rows)
    if versions:
        md += "\n\n" + versions
    md += "\n\n" + stage_table(rows)
    if gaps := gap_report.table(rows):
        md += "\n\n" + gaps
    print(md)
    if md_path:
        with open(md_path, "w", encoding="utf-8") as f:
            f.write(md + "\n")
    if json_path:
        write_json(json_path, rows)
    if len(runs) != len(paths) and any("fab_check" in row for row in rows):
        return max(2, fab_exit(rows))
    return fab_exit(rows)


def retry_locked(operation, src, dst):
    """Retry a temporary Windows lock. Stop if a directory move leaves a partial copy."""
    attempts = 5 if os.name == "nt" else 1
    for i in range(attempts):
        try:
            operation(src, dst)
            return
        except PermissionError:
            if i + 1 >= attempts or (operation is shutil.move and os.path.exists(dst)):
                raise
            time.sleep(0.01 * (i + 1))


def write_json(path, data):
    """Write `data` whole or not at all: a run stopped mid-write keeps the last complete file."""
    tmp = path + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(data, f, indent=2)
    retry_locked(os.replace, tmp, path)


def parse_threads(text):
    """'1,2,4' -> [1, 2, 4]: distinct positive counts, in the order given."""
    out = []
    for part in text.split(","):
        part = part.strip()
        if not part.isdigit() or int(part) < 1:
            raise argparse.ArgumentTypeError(f"--threads takes positive integers separated by commas, not '{text}'")
        if int(part) not in out:
            out.append(int(part))
    return out


def sweep_table(rows):
    """Markdown table of a thread sweep: per board and router, each thread count's route time
    (whole process, and the router's own), its speed-up over that router's first count, the
    efficiency (the speed-up over the growth in threads: the first count's time over N times
    the N-thread time when the first count is 1; plan item 27), and the work, which must not
    change with the thread count."""
    out = ["| board | router | threads | route (s) | router (s) | speed-up | efficiency | expansions | routed |",
           "|---|---|---|---|---|---|---|---|---|"]
    first = {}
    for r in rows:
        if "threads" not in r:
            continue
        rep_ = r.get("router") or {}
        secs = rep_.get("seconds")
        key = (r.get("board"), r.get("sweep_router", ""))  # each router is its own baseline
        if first.get(key) is None and secs:  # the first count with a result is the base
            first[key] = (secs, r["threads"])
        base, base_threads = first.get(key) or (None, None)
        speed = f"{base / secs:.2f}x" if secs and base else ""
        eff = f"{100.0 * (base / secs) * base_threads / r['threads']:.0f}%" if secs and base else ""
        sc = r.get("score") or {}
        out.append(f"| {board_name(r)} | {r.get('sweep_router', '')} | {r['threads']} | "
                   f"{r.get('route_seconds', 0):.2f} | "
                   f"{'' if secs is None else f'{secs:.2f}'} | {speed} | {eff} | {rep_.get('expansions', '')} | "
                   f"{routed_cell(r)} |")
    return "\n".join(out)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--others", metavar="ROUTERS.json",
                    help="also run the routers in this manifest (written by tools/other_routers.py update)")
    ap.add_argument("--router", action="append", default=[],
                    help="hyperroute binary, Freerouting .jar, or [LABEL=]template with {dsn} {ses}; repeatable")
    ap.add_argument("--out", default="bench-out")
    ap.add_argument("--json")
    ap.add_argument("--md", help="also write the results table to this file")
    ap.add_argument("--demos", action="store_true")
    ap.add_argument("--boards", dest="corpus", metavar="DIR",
                    help="route every .kicad_pcb under DIR with its own project's rules (a corpus; see "
                         "tools/corpus.py for its manifest)")
    ap.add_argument("--route-timeout", type=float, default=None,
                    help="wall-clock cap per router run, seconds (a session already on disk is still scored)")
    ap.add_argument("--timeout", type=int, default=None,
                    help="cap for the whole prepare/route/DRC step per board (default: route timeout + 900 s, or 1800 s)")
    ap.add_argument("--keep-pours", action="store_true",
                    help="keep copper pours and leave their nets to them (zones refilled before DRC)")
    ap.add_argument("--no-swig", action="store_true",
                    help="run kicad_roundtrip.py with --no-swig (pure-Python + kicad-cli, no import pcbnew)")
    ap.add_argument("--explain-unrouted", action="store_true",
                    help="ask hyperroute why each pad it left unrouted was left (its --explain-unrouted) and "
                         "add a table of the answers; other routers are run as they are")
    ap.add_argument("--threads", type=parse_threads, metavar="N,N,...",
                    help="thread sweep: route with each of these thread counts (hyperroute only), e.g. 1,2,4,8,16")
    ap.add_argument("--merge", nargs="+", metavar="RESULTS.json",
                    help="route nothing: join the --json files of earlier runs (one router each, say) into "
                         "one table, written to --md and --json")
    ap.add_argument("--check-env", action="store_true",
                    help="route nothing: report active CPU cores, power state, thermal state and KiCad tools")
    ap.add_argument("boards", nargs="*")
    argv = sys.argv[1:]
    router_args = []
    if "--" in argv:
        cut = argv.index("--")
        argv, router_args = argv[:cut], argv[cut + 1:]
    args = ap.parse_args(argv)
    args.router_args = router_args
    if args.check_env:
        return check_env_main(args.json)
    if args.merge:
        return merge_main(args.merge, args.md, args.json)
    outer = args.timeout or ((args.route_timeout + 900) if args.route_timeout else 1800)
    boards = list(args.boards) + (demo_boards() if args.demos else [])
    manifest, entries = None, {}
    if args.corpus:
        if inside(args.out, args.corpus):
            ap.error("--out %s is inside the corpus %s: its board copies would be read as corpus boards "
                     "on the next run; give an --out outside it" % (args.out, args.corpus))
        try:
            manifest, found = corpus_boards(args.corpus, args.keep_pours)
        except (OSError, ValueError) as e:
            ap.error(f"--boards: {e}")
        boards += [path for path, _ in found]
        entries = dict(found)
    if not boards:
        ap.error("no boards given (pass paths, --demos or --boards DIR)")
    stems = [os.path.splitext(os.path.basename(b))[0] for b in boards]
    twice = sorted({n for n in stems if stems.count(n) > 1})
    if twice:  # results and output files are named by board
        ap.error("two boards share a name: " + ", ".join(twice))
    routers = [split_label(spec) for spec in args.router]
    versions = {}
    manifest_meta = {}
    if args.others:
        # A router that keeps its best result gets a limit just inside the cap.
        limit = max(1, int(args.route_timeout or 3600) - 10)
        for entry in other_routers.load_manifest_entries(args.others, limit):
            routers.append((entry["label"], entry["spec"]))
            versions[entry["label"]] = entry["version"]
            manifest_meta[entry["label"]] = entry
    if not routers:
        ap.error("no routers: pass --router and/or --others")
    if args.threads:
        if any(router_kind(r) != "hyperroute" for _, r in routers):
            ap.error("--threads sweeps hyperroute only")
        if "--threads" in args.router_args:
            ap.error("--threads is set by the sweep; don't pass it after --")
        routers = [(f"{label}-t{t}", router, (label, t)) for label, router in routers for t in args.threads]
    else:
        routers = [(label, router, None) for label, router in routers]
    labels = [label for label, _, _ in routers]
    if len(set(labels)) != len(labels):
        ap.error("two routers share a label; name them with LABEL=")
    rows = []
    for board in boards:
        designer = None
        for label, router, sweep in routers:
            threads = sweep[1] if sweep else None
            outdir = os.path.join(args.out, label) if len(routers) > 1 else args.out
            extra = args.router_args if router_kind(router) == "hyperroute" else []
            if threads:
                extra = extra + ["--threads", str(threads)]
            if args.explain_unrouted and router_kind(router) == "hyperroute" and "--explain-unrouted" not in extra:
                extra = extra + ["--explain-unrouted"]
            entry = entries.get(board)
            if args.keep_pours or (entry and entry.get("keep_pours")):
                extra = ["--keep-pours"] + extra
            if args.route_timeout:
                extra = ["--route-timeout", str(args.route_timeout)] + extra
            with corpus.bench_input(board, entry) as source:
                cmd = [sys.executable, os.path.join(HERE, "kicad_roundtrip.py"), "run", source, outdir, router]
                if args.no_swig:
                    cmd.insert(2, "--no-swig")
                cmd += extra
                code, out, err = run_tree(cmd, outer)
                source_portable = portable_input_path(source)
            name = os.path.splitext(os.path.basename(board))[0]
            if code is None:  # the whole-board cap: still recorded, with its version, like any row
                row = {"board": name, "error": "timeout", "route_seconds": outer}
            else:
                line = [l for l in out.splitlines() if l.startswith("{")]
                row = json.loads(line[-1]) if line else {"board": name, "error": (err or "")[-500:] or f"exit {code}"}
            if source != board:
                board_portable = portable_input_path(board)
                src_stem = os.path.splitext(source_portable)[0]
                dst_stem = os.path.splitext(board_portable)[0]
                if isinstance(row.get("command"), list):
                    row["command"] = [board_portable if tok == source_portable else tok for tok in row["command"]]
                if isinstance(row.get("inputs"), dict):
                    rekeyed = {}
                    for k, v in row["inputs"].items():
                        if k.startswith(src_stem + "."):
                            rekeyed[dst_stem + k[len(src_stem):]] = v
                        else:
                            rekeyed[k] = v
                    row["inputs"] = {k: rekeyed[k] for k in sorted(rekeyed)}
            row["label"] = label
            if row.get("router_kind") == "hyperroute" and "error" not in row:
                routed = os.path.join(outdir, name + ".routed.kicad_pcb")
                row["designer_parity"] = compare_routes.designer_parity(board, routed)
            tier = fab_request(extra, row.get("router"))
            if tier and "fab_check" not in row:
                row["fab_check"] = incomplete_fab_check(tier)
            if entry:  # the board's manifest entry travels with its result
                row["corpus"] = os.path.basename(os.path.abspath(args.corpus))
                row["manifest"] = entry
                if manifest.get("synthetic"):
                    row["synthetic"] = True
                if manifest.get("source"):
                    row["corpus_source"] = manifest["source"]
            if sweep:
                row["sweep_router"], row["threads"] = sweep
            report = row.get("router") or {}
            if isinstance(report.get("quality"), dict) and "error" not in row:
                if designer is None:
                    designer = compare_routes.designer_quality(board)
                row["designer_quality"] = designer
            for key in ("clearance_min_ratio", "tight_segment_share"):
                if key in report:
                    row[key] = report[key]
            if label in versions:
                row["router_version"] = versions[label]
            attach_external_provenance(row, router, manifest_meta.get(label))
            rows.append(row)
            print(f"{name} / {label}: " + (row.get("error") or f"{routed_cell(row)} "
                                          f"in {row.get('route_seconds', 0):.1f}s"), file=sys.stderr, flush=True)
            if args.json:  # write as we go, so a long run that is interrupted keeps its results
                write_json(args.json, rows)
    md = table(rows) + "\n\n" + stage_table(rows)
    if manifest:
        md = "\n".join([f"Corpus `{os.path.basename(os.path.abspath(args.corpus))}`:", ""] +
                       corpus.table(manifest)) + "\n\n" + md
    if args.threads:
        md += "\n\n" + sweep_table(rows)
    for extra_table in (original_table(rows), gap_report.table(rows), unrouted_table(rows), unreported_table(rows)):
        if extra_table:
            md += "\n\n" + extra_table
    print(md)
    if args.md:
        with open(args.md, "w", encoding="utf-8") as f:
            f.write(md + "\n")
    if args.json:
        write_json(args.json, rows)
    return fab_exit(rows)


if __name__ == "__main__":
    sys.exit(main())
