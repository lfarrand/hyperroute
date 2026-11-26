# SPDX-License-Identifier: AGPL-3.0-or-later
"""Compare replica readiness at two widths using the pinned StudyPC diagnostic."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
from time import perf_counter

base = Path("D:/hr-gpu-item19-a6b3dc2")
prior = base / "native-spec-demand-v1"
inputs = base / "native-deferred-all29/src/inputs"
router = prior / "build/hyperroute.exe"
sys.path.insert(0, str(inputs.parent / "tools"))
from ab_bench import session_hash


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def verify(stem, reference):
    report = json.loads(stem.with_suffix(".json").read_text())
    metrics = {k: report[k] for k in ("connections", "connections_routed", "expansions", "searches")}
    metrics["session"] = session_hash(stem.with_suffix(".ses"))
    if any(reference[k] != v for k, v in metrics.items()):
        raise ValueError(f"route or work changed: {stem}")
    if report["stopped_early"] or report["large_pages"]["status"] != "ok":
        raise ValueError(f"route stopped or large pages unavailable: {stem}")
    log = stem.with_suffix(".log")
    observations = [list(map(int, line.split()[1:])) for line in log.read_text().splitlines()
                    if line.startswith("predicted-unit ")]
    phases = {p["phase"]: p["speculation"] for p in report["phases"]}
    if not observations or any(len(r) != 8 or r[5] not in (-1, 0, 1, 2)
                               or (r[4] >= 0) != (r[5] >= 0) for r in observations):
        raise ValueError(f"missing or malformed observations: {stem}")
    if (len(observations) != sum(p["units"] for p in phases.values())
            or sum(r[7] for r in observations) != sum(p["used_expansions"] for p in phases.values())):
        raise ValueError(f"observation totals differ from report: {stem}")
    crew = report["work"]["crew_profile"]
    if not crew["pages_tracked"] or not crew["replicas"]:
        raise ValueError(f"missing active-state or replica profiling: {stem}")
    return dict(**metrics, phases=phases, observations=observations, crew=crew,
                report_sha256=digest(stem.with_suffix(".json")), log_sha256=digest(log))


def main():
    reference = json.loads((prior / "video-1.checked").read_text())
    meta = json.loads((inputs / "input-manifest.json").read_text(encoding="utf-8-sig"))["boards"]["video"]
    dsn = inputs / "ab/dsns/video.dsn"
    if (meta["dsn_sha256"] != digest(dsn) or reference["dsn"] != meta["dsn_sha256"]
            or reference["rules"] != meta["project_rules"] or digest(router) != reference["router"]):
        raise ValueError("video input or demand diagnostic differs from the prior screen")
    env = {k: v for k, v in os.environ.items() if not k.startswith("HR_GPU_")}
    env["HR_GPU_ENGINE"] = "cpu"
    for trial, widths in enumerate(((2, 8), (8, 2), (2, 8)), 1):
        for width in widths:
            stem = Path(f"video-{trial}-width-{width}")
            checked = stem.with_suffix(".checked")
            pin = dict(round=trial, threads=2, speculate=width, router=reference["router"],
                       dsn=meta["dsn_sha256"], rules=meta["project_rules"], profile_residual=True)
            if checked.exists():
                saved = json.loads(checked.read_text())
                verify_saved = verify(stem, reference)
                if any(saved[k] != v for k, v in (pin | verify_saved).items()):
                    raise ValueError(f"completed diagnostic changed: {stem}")
                continue
            with stem.with_suffix(".log").open("x") as log:
                start = perf_counter()
                run = subprocess.run([router, "--input", dsn, "--output", stem.with_suffix(".ses"),
                                      "--report", stem.with_suffix(".json"), "--threads", "2",
                                      "--speculate", str(width), "--large-pages", "--profile-residual",
                                      *meta["project_rules"]], env=env, stdout=log, stderr=subprocess.STDOUT,
                                     timeout=3600)
                elapsed = perf_counter() - start
            if run.returncode not in (0, 2):
                raise RuntimeError(f"{stem} exited with {run.returncode}")
            row = dict(pin, elapsed_profiled_s=elapsed, **verify(stem, reference))
            pending = checked.with_suffix(".part")
            pending.write_text(json.dumps(row) + "\n")
            pending.replace(checked)
            print(stem, "completed", sum(r[5] == 2 for r in row["observations"]),
                  "of", sum(r[5] >= 0 for r in row["observations"]), "requested units ready", flush=True)
    print("Six profiled video routes reopened against the verified scalar reference", flush=True)


if __name__ == "__main__":
    main()
