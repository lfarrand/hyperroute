"""Capture two identical-option runs of one source and suite."""
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys

root = Path.cwd()
arm = os.environ["ARM"]
suite = os.environ["SUITE"]
source = {"main": os.environ["MAIN_SOURCE"],
          "pr98": "c1c245705addf4c37da4c38c86cc9604e418e1d8",
          "experiment": os.environ["GITHUB_SHA"]}[arm]
if re.fullmatch(r"[0-9a-f]{40}", source) is None:
    raise ValueError("Expected an exact source revision")
out = root / "settlement-output"
evidence = out / "evidence"
evidence.mkdir(parents=True)
src, build = out / "source", out / "build"


def run(args, timeout, cwd=root):
    subprocess.run(args, check=True, timeout=timeout, cwd=cwd)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


run(["git", "worktree", "add", "--detach", str(src), source], 120)
head = subprocess.check_output(["git", "rev-parse", "HEAD"], text=True, cwd=src, timeout=30).strip()
if head != source:
    raise RuntimeError(f"{arm} resolved to an unexpected HEAD {head}")
run(["cmake", "-S", str(src), "-B", str(build), "-DCMAKE_BUILD_TYPE=Release",
     "-DKR_BUILD_TESTS=OFF", "-DKR_WERROR=ON"], 600)
run(["cmake", "--build", str(build), "--target", "hyperroute", "--parallel", "2"], 1000)
selection = ["--demos"] if suite == "demos" else ["--boards", "bench/corpus/krt"]
argv = [sys.executable, "tools/bench.py", *selection, "--router", "hyperroute=" + str(build / "hyperroute"),
        "--route-timeout", "1200", "--timeout", "1500"]
expected = 8 if suite == "demos" else 21
receipt = dict(arm=arm, suite=suite, source=source, router_sha256=sha(build / "hyperroute"), repeats=[])
for index in (1, 2):
    folder = out / f"repeat-{index}"
    folder.mkdir()
    raw = folder / "raw.json"
    run([*argv, "--out", str(folder), "--json", str(raw), "--md", str(folder / "unused.md"),
         "--", "--threads", "2", "--large-pages"], 2800, cwd=src)
    rows = json.loads(raw.read_text())
    if len(rows) != expected or len({r["board"] for r in rows}) != expected:
        raise RuntimeError(f"{arm}/{suite} repeat {index} is incomplete")
    record = {}
    for row in rows:
        name = row["board"]
        report = row["router"]
        if row.get("error") or row["router_exit"] not in (0, 2) or row["timed_out"] or report["stopped_early"]:
            raise RuntimeError(f"{arm}/{suite}/{name} is incomplete")
        items = []
        if row["new_violations"]:
            native = json.loads(Path(row["drc"]["report"]).read_text())["violations"]
            from collections import Counter
            signatures = Counter(row["new_violations"])
            for finding in native:
                key = finding["type"] + "|" + "|".join(sorted(v.get("uuid") or v["description"]
                                                              for v in finding["items"]))
                if signatures[key]:
                    signatures[key] -= 1
                    items.append({"type": finding["type"], "items": finding["items"]})
            if len(items) != len(row["new_violations"]):
                raise RuntimeError(f"{name}: native DRC identities did not reconcile")
        record[name] = dict(native=[row["score"]["routed"], row["score"]["connections"]],
                            router=[report["connections_routed"], report["connections"]],
                            drc=len(row["new_violations"]), route_induced_drc=items,
                            expansions=report["expansions"], ses_sha256=sha(folder / (name + ".ses")),
                            unconnected_nets=row["drc"].get("unconnected_nets", {}))
    receipt["repeats"].append(record)
    (evidence / "capture.json").write_text(json.dumps(receipt, indent=2) + "\n")
