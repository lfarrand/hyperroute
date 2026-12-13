"""Hosted-only supplement for item 39. Run from the pinned router checkout."""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path.cwd()
sys.path.insert(0, str(ROOT / "tools"))
from kicad_roundtrip import project_rules, run_tree

FIELDS = ("connections_routed", "expansions", "searches")
TAGS = {"1t": 1, "8t-a": 8, "8t-b": 8}
TARGETS = ("kit-dev-coldfire-xilinx_5213", "video")


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def load(path):
    return json.loads(path.read_text())


def save(path, data):
    path.write_text(json.dumps(data, indent=2) + "\n")


def require(ok, message):
    if not ok:
        raise ValueError(message)


def work(ses, report, code):
    return dict(sha256=digest(ses), router_exit=code, stopped_early=report["stopped_early"],
                workers=report["workers"], **{key: report[key] for key in FIELDS})


def target(board):
    executable = ROOT / "build/hyperroute"
    capture = Path("capture")
    folder = Path("workers") / board
    folder.mkdir(parents=True)
    dsn = capture / (board + ".dsn")
    scored, = load(Path("scored.json"))
    options = project_rules(str(dsn))
    expected_args = project_rules(str(Path("/usr/share/kicad/demos") / board / (board + ".kicad_pcb")))
    require(options == expected_args and scored["pour_nets"] == [], "wrong scored project options")
    require(scored["board"] == board and scored["timed_out"] is False and "error" not in scored, "scored arm incomplete")
    base = work(capture / (board + ".ses"), scored["router"], scored["router_exit"])
    runs = dict(scored=base)
    failures = []
    for tag, count in TAGS.items():
        dest = folder / tag
        dest.mkdir()
        ses = dest / (board + ".ses")
        report = dest / (board + ".route.json")
        cmd = [str(executable), "--input", str(dsn), "--output", str(ses), "--report", str(report),
               *options, "--threads", str(count), "--max-scratch-mb", "8192"]
        save(dest / "args.json", cmd)
        code, stdout, stderr = run_tree(cmd, 2100)
        (dest / "stderr.txt").write_text(stderr or "")
        if code not in (0, 2) or not report.is_file() or not ses.is_file():
            failures.append(f"{board}/{tag}: incomplete replay (exit {code})")
            runs[tag] = {"router_exit": code}
            continue
        got = runs[tag] = work(ses, load(report), code)
        if (got["workers"] != count or got["stopped_early"] is not False or
                any(got[k] != base[k] for k in (*FIELDS, "sha256", "router_exit"))):
            failures.append(f"{board}/{tag}: different worker count, result or work")
    if base["workers"] != 8 or base["stopped_early"] is not False or base["router_exit"] not in (0, 2):
        failures.append(f"{board}: the scored reference did not complete with eight actual workers")
    if scored["new_violations"] or scored["class_width_issues"] or scored["off_board"]["router_agrees"] is not True:
        failures.append(f"{board}: supplementary scoring or rule disagreement")
    row = dict(board=board, ok=not failures, dsn_sha256=digest(dsn), project_args=options, max_scratch_mb=8192,
               supplementary_score=scored["score"], supplementary_new_violations=scored["new_violations"], runs=runs,
               **{k: base[k] for k in (*FIELDS, "sha256")})
    save(Path("target.json"), dict(row=row, failures=failures, executable_sha256=digest(executable),
                                 router_head=subprocess.check_output(["git", "rev-parse", "HEAD"], text=True).strip()))
    return bool(failures)


def assemble():
    failures, rows = [], []
    arms = Path("arms")
    reserve = arms / "reserve"
    for arm in ("control", "reserve"):
        folder = arms / arm
        supplement = Path("recovery") / arm
        old = {r["board"]: r for r in load(folder / "rules.json")}
        recovered = {r["board"]: r for r in load(supplement / "recovered-rules.json")}
        require(old.keys() == recovered.keys() and len(old) == 3, f"{arm}: incomplete rule recovery")
        for name, r in recovered.items():
            ref = old[name]
            require(r["timed_out"] is False and "error" not in r and r["router_exit"] in (0, 2)
                    and r["router"]["stopped_early"] is False
                    and all(r[k] == ref[k] for k in ("score", "new_violations", "class_width_issues", "off_board", "router_exit"))
                    and all(r["router"][k] == ref["router"][k] for k in (*FIELDS, "connections", "unrouted_details")),
                    f"{arm}/{name}: recovered scoring differs")
        shutil.copytree(supplement / "gate-rules", folder / "gate-rules")
        shutil.copy2(supplement / "recovered-rules.json", folder / "recovered-rules.json")
    exe = reserve / "large-workers/hyperroute"
    exe.parent.mkdir()
    shutil.copy2("binary/hyperroute", exe)
    binary_hash = digest(exe)
    (reserve / "router-sha256.txt").write_text(binary_hash + "\n")
    baseline = {r["board"]: r for r in load(reserve / "bench.json")}
    for name in TARGETS:
        raw = Path("target-data") / name
        block = load(raw / "target.json")
        row = block["row"]
        require(row["board"] == name and block["router_head"] == (reserve / "router-head.txt").read_text().strip()
                and binary_hash == block["executable_sha256"], f"{name}: executable or source mismatch")
        for ext in (".dsn", ".ses"):
            if digest(raw / "capture" / (name + ext)) != digest(reserve / "capture" / (name + ext)):
                failures.append(f"{name}: original and supplementary {ext} differ")
        for ext in (".kicad_pro", ".kicad_dru"):
            sidecar = raw / "capture" / (name + ext)
            if sidecar.is_file():
                shutil.copy2(sidecar, reserve / "capture" / sidecar.name)
        fresh, = load(raw / "scored.json")
        original = baseline[name]
        row["original_workers"] = original["router"]["workers"]
        if (any(original[k] != fresh[k] for k in ("score", "new_violations", "class_width_issues", "off_board", "router_exit"))
                or any(original["router"][k] != fresh["router"][k] for k in (*FIELDS, "connections", "unrouted_details"))):
            failures.append(f"{name}: original and supplementary scoring differ")
        failures.extend(block["failures"])
        shutil.copytree(raw, reserve / "large-workers" / name)
        rows.append(row)
    save(reserve / "determinism-targets.json", dict(rows=rows, failures=failures, executable_sha256=binary_hash,
                                                    router_head=(reserve / "router-head.txt").read_text().strip()))


if __name__ == "__main__":
    if sys.argv[1] == "assemble":
        assemble()
    else:
        raise SystemExit(target(sys.argv[1]))
