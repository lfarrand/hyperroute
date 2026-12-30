# SPDX-License-Identifier: AGPL-3.0-or-later
"""Run from the pinned base using KiCad Python under caffeinate -dims."""
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess as sp
import sys
import time
from datetime import datetime, timezone

sys.path.insert(0, "tools")
import bench
import pcbnew

B = Path(os.environ["B"])
R = Path(__file__).resolve().parent
offline = ["sandbox-exec", "-p", "(version 1)(allow default)(deny network*)"]
interactive = offline + ["env", "DYLD_INSERT_LIBRARIES=" + str(B / "qos.dylib")]
cases = {
    "546": ("fdtd", ["coupon", "dense", "large", "port"], ["scalar", "neon", "metal"]),
    "212": ("exact_raster", ["small", "medium", "large"], ["cpu", "metal"]),
    "217": ("gpu_placer", ["reuse-target", "ecc83-pp"], ["cpu", "metal"]),
    "202": ("metal_mis_escape", ["2560", "4096", "carrier"], ["1", "4", "16", "metal"]),
    "919": ("fdtd_materials", ["copper", "magnetic", "dielectric", "combined"], ["scalar", "neon", "metal"]),
}
orders = {2: ["01", "10", "01", "10", "01"],
          3: ["012", "120", "201", "021", "102"],
          4: ["0123", "1230", "2301", "3012", "3210"]}


def save(path, data):
    path.write_text(json.dumps(data, indent=2, allow_nan=False) + "\n")


def cmd(*args):
    return sp.check_output(args, text=True).strip()


def sha(raw):
    return hashlib.sha256(raw).hexdigest()


def slot():
    ps = cmd("ps", "-eo", "comm=").splitlines()
    assert len(ps) > 10
    competing = sorted({Path(x.strip()).name.lower() for x in ps} &
                       (bench._COMPETING_PROCS | {"kr_tests", "test202", "test919", "xcodebuild"}))
    hot = [s.strip() for s in cmd("ps", "-Aco", "%cpu,comm", "-r").splitlines()[1:]
           if float(s.split()[0]) >= 80]
    assert not competing and not hot, (competing, hot)
    assert "'AC Power'" in cmd("pmset", "-g", "batt")
    assert re.search(r"(?m)^\s*powermode\s+0\s*$", cmd("pmset", "-g"))
    return len(ps)


def environment():
    f = B / "audit.json"
    stdout = cmd(sys.executable, "tools/bench.py", "--check-env", "--json", f)
    e = json.loads(f.read_text())
    e.update(utc=datetime.now(timezone.utc).isoformat(), stdout=stdout,
             metal=json.loads(cmd(*offline, B / "probe")), ps_count=slot(),
             nperflevels=int(cmd("sysctl", "-n", "hw.nperflevels")),
             pmset_therm=cmd("pmset", "-g", "therm"))
    print(stdout, flush=True)
    assert e["slot"]["exclusive"] and e["power"]["source"] == "ac"
    assert e["power"]["power_mode_raw"] == 0 and e["power"]["low_power_mode"] is False
    assert e["metal"]["thermal"] < 2 and e["thermal"]["state_code"] < 2
    assert not e["thermal"]["throttled"] and e["cpu"]["active_cpus"] == 18
    assert e["kicad"]["cli_version"] == e["kicad"]["pcbnew_version"] == "10.0.9"
    return e


def execute(args):
    with (B / "stdout").open("wb") as stdout, (B / "stderr").open("wb") as stderr:
        t = time.perf_counter()
        proc = sp.Popen(interactive + args, stdout=stdout, stderr=stderr)
        _, status, usage = os.wait4(proc.pid, 0)
        elapsed = (time.perf_counter() - t) * 1000
        proc.returncode = os.waitstatus_to_exitcode(status)
    err = (B / "stderr").read_text()
    assert not proc.returncode and "interactive\n" in err, (args, err)
    return (B / "stdout").read_text(), usage.ru_maxrss, elapsed


def place(board, arm):
    source = Path("tests/fixtures") if board == "reuse-target" else B / "prepared"
    src = source / (board + ".kicad_pcb")
    out = B / "placed" / src.name
    out.parent.mkdir(exist_ok=True)
    project = src.with_suffix(".kicad_pro")
    if project.exists():
        shutil.copyfile(project, out.with_suffix(".kicad_pro"))
    report = B / "report.json"
    drc = B / "drc.json"
    flags = ["--placer-gpu"] if arm == "metal" else []
    _, rss, ms = execute([B / "main/hyperroute", "--pcb-in", src, "--place", "all", "--place-rounds",
                          "1", "--threads", "18", "--place-report", report, "--pcb-out", out] + flags)
    obj = json.loads(report.read_text())
    row = obj["rounds"][0]
    assert row["placement_legal"] and row["placement_violations"] == row["verifier_violations"] == 0
    if flags:
        gpu = obj["gpu_placement"]
        assert gpu["variant"] == "metal-grid-lse" and gpu["starts"] == gpu["scored"] == 8
        assert not gpu["fallback_reason"]
    else:
        assert "gpu_placement" not in obj
    cmd(*offline, "kicad-cli", "pcb", "drc", "--refill-zones", "--severity-error",
        "--format", "json", "-o", drc, out)
    checks = json.loads(drc.read_text())
    assert not checks["violations"] and not checks["unconnected_items"], checks
    return dict(ms=ms, rss=rss, sha256=sha(out.read_bytes()), report_sha256=sha(report.read_bytes()),
                input_sha256=sha(src.read_bytes()), gpu=obj.get("gpu_placement"), kicad_errors=0,
                unconnected=0, **{k: row[k] for k in ("connections_routed", "connections", "vias",
                   "total_length_mm", "expansions", "placement_violations", "verifier_violations")})


def run(item, name, arm):
    if item == "217":
        return place(name, arm)
    path = B / "output.bin"
    raw, rss, _ = execute([B / item, name, arm, path])
    row = json.loads(raw)
    data = path.read_bytes()
    assert data
    row.update(rss=rss, sha256=sha(data))
    if name == "port":
        v = struct.unpack("6d", data)
        row["s11"] = list(zip(v[::2], v[1::2]))
    return row


def block(item):
    label, names, arms = cases[item]
    before = environment()
    t0, m0 = time.time(), time.monotonic()
    samples = []
    for name in names:
        for round_id, order in enumerate([orders[len(arms)][0]] + orders[len(arms)]):
            print(item, name, order, flush=True)
            for i in order:
                a = arms[int(i)]
                n = slot()
                row = run(item, name, a)
                drift = (time.time()-t0) - (time.monotonic()-m0)
                assert abs(drift) < 1
                row.update(ps_before=n, ps_after=slot(), clock_drift_s=drift)
                if round_id:
                    samples.append(dict(case=name, arm=a, round=round_id, **row))
        for a in arms:
            group = [r for r in samples if r["case"] == name and r["arm"] == a]
            assert len(group) == 5 and len({(r["sha256"], r.get("report_sha256")) for r in group}) == 1
        if item != "217" and name != "port":
            assert len({r["sha256"] for r in samples if r["case"] == name}) == 1
    after = environment()
    drift = (time.time()-t0) - (time.monotonic()-m0)
    assert abs(drift) < 1
    save(R / ("item" + item + "_" + label + ".json"),
         dict(before=before, after=after, drift_s=drift, samples=samples))


if __name__ == "__main__":
    assert __debug__ and pcbnew.GetBuildVersion() == "10.0.9"
    assert '(host_version "10.0.9")' in (B / "prepared/ecc83-pp.dsn").read_text()
    for item in sys.argv[1:] or cases:
        block(item)
