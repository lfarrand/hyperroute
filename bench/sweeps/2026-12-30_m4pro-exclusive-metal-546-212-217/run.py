# SPDX-License-Identifier: AGPL-3.0-or-later
"""Run one offline Apple timing block from the root using KiCad Python."""
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import statistics
import subprocess
import sys
import time

import pcbnew

sys.path.insert(0, "tools")
import ab_bench as ab

b = Path(sys.argv[1]).resolve()
item = sys.argv[2]
name = {"546": "fdtd", "212": "exact_raster", "217": "gpu_placer"}[item]
orders = ["ABC", "BCA", "CAB", "ACB", "BAC"] if item == "546" else ["AB", "BA", "AB", "BA", "AB"]
version = ".".join(map(str, (10, 0, 9)))


offline = ["sandbox-exec", "-p", "(version 1)(allow default)(deny network*)"]


def cmd(*args, cwd=None):
    return subprocess.check_output(args, cwd=cwd, text=True).strip()


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def write(file, data):
    (b / file).write_text(json.dumps(data, indent=2, allow_nan=False) + "\n")


interruptions = []


class Busy(Exception):
    pass


def slot():
    ab._check_slot([b / "probe", b / "hr-place", "kr_tests"])
    busy = []
    for line in cmd("ps", "-eo", "pid=,pcpu=,comm=").splitlines():
        pid, percent, proc = line.split(None, 2)
        if int(pid) != os.getpid() and float(percent) >= 25:
            busy.append([Path(proc).name, float(percent)])
    if busy:
        interruptions.append(busy)
        raise Busy(busy)


def quiet():
    for _ in range(300):
        try:
            slot()
            return
        except Busy:
            time.sleep(2)
    raise RuntimeError("No quiet slot")


def audit(when):
    state = ab._macos_timing_state()
    check = cmd(sys.executable, "tools/bench.py", "--check-env")
    gpu = json.loads(cmd(*offline, b / "probe"))
    power = cmd("pmset", "-g", "batt")
    mode = re.search(r"\bpowermode\s+(\d+)", cmd("pmset", "-g"))[1]
    info = dict(utc=time.strftime("%FT%TZ", time.gmtime()), check_env=check.splitlines(),
                state=state, gpu=gpu, ac=power, powermode=mode, therm=cmd("pmset", "-g", "therm"),
                hardware=cmd("sysctl", "hw.model", "machdep.cpu.brand_string", "hw.activecpu",
                             "hw.physicalcpu", "hw.nperflevels", "hw.perflevel0.name",
                             "hw.perflevel0.physicalcpu", "hw.perflevel1.name",
                             "hw.perflevel1.physicalcpu").splitlines(),
                compiler=cmd("c++", "--version").splitlines()[0],
                competing=[], ps_commands=len(cmd("ps", "-eo", "comm=").splitlines()))
    quiet()
    assert "exclusive=yes" in check and "AC Power" in power and mode != "1"
    assert gpu["thermal"] in (0, 1) and gpu["unified"] and "performance=8" in check
    assert "caffeinate" in check and "low_power=off" in check
    write(f"env_{item}_{when}.json", info)
    return mode


def probe(*args):
    return json.loads(cmd(*offline, b / "probe", *args, cwd=b))


def field(case, arm, warm):
    if case == "port":
        data = probe("field", "0", arm)
        return dict(data, sha256=digest(b / "s11"))
    data = probe("field", case, arm)
    out = b / "field"
    if warm and arm == "A":
        shutil.copyfile(out, b / "ref")
    assert out.read_bytes() == (b / "ref").read_bytes()
    if arm == "B":
        assert data["vector_pairs"]
    if arm == "C":
        assert data["metal_bytes"] and data["downloaded"]
    return dict(data, sha256=digest(out), max_field_diff=0)


def make_grid(case, pitch):
    pads = []
    if case == "dense12":
        nx, ny, layers = 512, 320, 12
        for l in range(layers):
            for x in range(12, nx-8, 24):
                for y in range(10, ny-8, 20):
                    pads.append((l, (x+l%4)*pitch, y*pitch, 325, 450))
        sha = None
    else:
        board = Path("bench/corpus/krt") / (case + ".kicad_pcb")
        sha = digest(board)
        pcb = pcbnew.LoadBoard(str(board.resolve()))
        rect = pcb.GetBoardEdgesBoundingBox()
        nx, ny = [v//(pitch*1000)+1 for v in (rect.GetWidth(), rect.GetHeight())]
        stack = list(pcb.GetEnabledLayers().CuStack())
        layers = len(stack)
        for pad in pcb.GetPads():
            box = pad.GetBoundingBox()
            for l, layer in enumerate(stack):
                if pad.IsOnLayer(layer):
                    pads.append((l, round((box.GetCenter().x-rect.GetX())/1000),
                                 round((box.GetCenter().y-rect.GetY())/1000),
                                 round(box.GetWidth()/2000), round(box.GetHeight()/2000)))
    path = b / case
    with path.open("w") as f:
        print(nx, ny, layers, pitch, file=f)
        for pad in sorted(pads):
            print(*pad, file=f)
    return dict(grid=[nx, ny, layers], pitch_um=pitch, stamps=len(pads), cells=nx*ny*layers,
                board_sha256=sha, fixture_sha256=digest(path))


def raster(case, arm, warm):
    data = probe("raster", case, arm)
    data["sha256"] = {}
    for key, size in [("occupancy", 1), ("zone", 1), ("labels", 4), ("edt", 8)]:
        path = b / key
        assert path.stat().st_size == fixtures[case]["cells"] * size
        ref = b / (key + ".ref")
        if warm and arm == "A":
            shutil.copyfile(path, ref)
        assert path.read_bytes() == ref.read_bytes()
        data["sha256"][key] = digest(path)
    return dict(data, mismatches=0)


def summary(values):
    lo, mid, hi = min(values), statistics.median(values), max(values)
    return dict(min=lo, median=mid, max=hi, spread=(hi-lo)/mid)


def block(case, run):
    result = {"fixture": fixtures[case], "runs": []}
    for i, order in enumerate([orders[0]] + orders):
        for attempt in range(30):
            quiet()
            pair = []
            try:
                for arm in order:
                    slot()
                    start = ab._clocks()
                    row = run(case, arm, i == 0)
                    drift = ab._drift(start)
                    slot()
                    assert abs(drift) < 1
                    if i:
                        pair.append(dict(arm=arm, round=i, drift_s=drift, **row))
            except Busy as e:
                print("Discard", case, i, e, flush=True)
                time.sleep(2)
                continue
            result["runs"].extend(pair)
            break
        else:
            raise RuntimeError("Busy throughout")
        print(case, i, flush=True)
    for arm in orders[0]:
        rows = [r for r in result["runs"] if r["arm"] == arm]
        assert len(rows) == 5 and all(r["sha256"] == rows[0]["sha256"] for r in rows)
        result[arm] = {}
        for key in ("seconds", "wall_s"):
            if key in rows[0]:
                stat = summary([r[key] for r in rows])
                if arm != "A":
                    base = result["A"][key]
                    stat["vs_A"] = ("faster" if stat["max"] < base["min"] else
                                    "slower" if stat["min"] > base["max"] else "not resolved")
                result[arm][key] = stat
    return result


def prepare():
    demo = Path(sys.argv[3]).resolve()
    cmd(*offline, sys.executable, "tools/kicad_roundtrip.py", "prepare", demo, b / "prepared")
    dsn = (b / "prepared" / demo.with_suffix(".dsn").name).read_text()
    assert f'(host_version "{version}")' in dsn
    fixtures = {}
    for board in [Path("tests/fixtures/reuse-target.kicad_pcb"), b / "prepared" / demo.name]:
        project = board.with_suffix(".kicad_pro")
        entry = {"input_sha256": digest(board)}
        if project.exists():
            shutil.copyfile(project, b / project.name)
            entry.update(project_sha256=digest(project), dsn_host_version=version)
        fixtures[board.stem] = entry
    return fixtures


def place(case, arm, warm):
    board = (b / "prepared" if case == "ecc83-pp" else Path("tests/fixtures")) / (case + ".kicad_pcb")
    output, report, drc = b / board.name, b / "report.json", b / "drc.json"
    args = ["--pcb-in", board, "--place", "all", "--place-rounds", "1", "--threads", "8",
            "--place-report", report, "--pcb-out", output]
    if arm == "B":
        args.append("--placer-gpu")
    start = time.monotonic()
    proc = subprocess.run([*offline, b / "hr-place", *args], text=True, capture_output=True)
    wall = time.monotonic() - start
    if proc.returncode:
        raise RuntimeError(proc.stderr)
    seconds, = re.findall(r"^placement_s=(.+)$", proc.stderr, re.M)
    data = json.loads(report.read_text())
    row, = data["rounds"]
    assert row["placement_legal"] and row["placement_violations"] == row["verifier_violations"] == 0
    result = dict(seconds=float(seconds), wall_s=wall, rss=int(re.search(r"rss=(\d+)", proc.stderr)[1]),
                  sha256={"pcb": digest(output), "report": digest(report)})
    if arm == "B":
        device = data["gpu_placement"]
        assert device["variant"] == "metal-grid-lse" and not device["fallback_reason"]
        assert device["starts"] == device["scored"] == 8
        result["gpu"] = device
    else:
        assert "gpu_placement" not in data
    for key in ("placement_violations", "verifier_violations", "connections_routed",
                "connections", "vias", "total_length_mm", "expansions"):
        result[key] = row[key]
    cmd(*offline, "kicad-cli", "pcb", "drc", "--refill-zones", "--severity-error",
        "--format", "json", "-o", drc, output)
    checks = json.loads(drc.read_text())
    for key in ("violations", "unconnected_items"):
        result["kicad_" + key] = len(checks[key])
        assert not checks[key], checks[key]
    if warm:
        cmd(*offline, b / "hyperroute", *args)
        assert result["sha256"] == {"pcb": digest(output), "report": digest(report)}
    return result


def execute():
    global fixtures
    assert __debug__ and pcbnew.GetBuildVersion() == cmd("kicad-cli", "version") == version
    record = dict(base="ea3fdcd7a5bbe9025348bd0de59318fc67143e77", orders=orders, cases={})
    if item == "546":
        fixtures = {"9": [9, 5, 9], "64": [64, 64, 32], "128": [128, 128, 64], "port": [25, 2, 2]}
        run = field
    elif item == "212":
        boards = sorted(Path("bench/corpus/krt").glob("*.kicad_pcb"))
        record["hydrated"] = [x.stem for x in boards if b"(kicad_pcb" in x.read_bytes()[:256]]
        fixtures = {k: make_grid(k, v) for k, v in
                    [("cap_chain", 250), ("esp_prog", 125), ("glasgow_revC", 125), ("dense12", 100)]}
        run = raster
    else:
        fixtures = prepare()
        run = place
    quiet()
    mode = audit("before")
    clock = ab._clocks()
    for case in fixtures:
        record["cases"][case] = block(case, run)
    record["drift_s"] = ab._drift(clock)
    assert abs(record["drift_s"]) < 1 and mode == audit("after")
    if item == "546":
        for case, result in record["cases"].items():
            if case == "port":
                continue
            result["reset"] = {}
            for arm in orders[0]:
                probe("field", case, arm, "check")
                hashes = {x: digest(b / x) for x in ["zero", "dirty", "again", "field"]}
                assert hashes["zero"] == hashes["again"] and hashes["dirty"] != hashes["field"]
                assert hashes["field"] == result["runs"][0]["sha256"]
                assert not any((b / "zero").read_bytes())
                result["reset"][arm] = hashes
    if interruptions:
        record["excluded_process_samples"] = len(interruptions)
        record["excluded_process_peak_cpu"] = {
            name: max(cpu for sample in interruptions for proc, cpu in sample if proc == name)
            for name in sorted({proc for sample in interruptions for proc, _ in sample})}
    write(f"item{item}_{name}.json", record)


execute()
