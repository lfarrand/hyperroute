# SPDX-License-Identifier: AGPL-3.0-or-later
"""Audit exact video output, then evaluate paired native builds on StudyPC."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys

base = Path("D:/hr-gpu-item19-a6b3dc2")
inputs = base / "native-deferred-all29/src/inputs"
references = base / "native-deferred-61f99a9/timings"
boards = ("ecc83-pp", "StickHub", "video")
sys.path.insert(0, str(Path.cwd() / "src/tools"))
from ab_bench import session_hash


def digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def reference(board, stem):
    scalar = references / f"{board}-1-cpu"
    report = json.loads(stem.with_suffix(".json").read_text())
    expected = json.loads(scalar.with_suffix(".json").read_text())
    metrics = {k: report[k] for k in ("connections", "connections_routed", "expansions", "searches")}
    if any(expected[k] != v for k, v in metrics.items()):
        raise ValueError(f"work differs from scalar for {stem}")
    if report["stopped_early"] or report["large_pages"]["status"] != "ok":
        raise ValueError(f"route stopped early or did not use large pages: {stem}")
    metrics["session"] = session_hash(stem.with_suffix(".ses"))
    if session_hash(scalar.with_suffix(".ses")) != metrics["session"]:
        raise ValueError(f"session differs from scalar for {stem}")
    return metrics


def audit(meta, via_reference, via_owners):
    stem = Path("video-audit")
    dsn = inputs / "ab/dsns/video.dsn"
    if digest(dsn) != meta["dsn_sha256"]:
        raise ValueError("video DSN changed")
    pinned = {
        "dsn_sha256": meta["dsn_sha256"],
        "rules": meta["project_rules"],
        "executable": digest("audit/hyperroute.exe"),
        "module": digest("audit/hr_gpu_hip.dll"),
    }
    checked = stem.with_suffix(".checked")
    # After an interruption, a complete route can precede the checked record.
    # Reopen it below and require the full audit and routing evidence before timing.
    if not checked.exists() and not stem.with_suffix(".log").exists():
        env = {k: v for k, v in os.environ.items() if not k.startswith("HR_GPU_")}
        env.update(HR_GPU_ENGINE="hip", HR_GPU_VERIFY="1")
        with stem.with_suffix(".log").open("x") as log:
            run = subprocess.run(
                [Path("audit/hyperroute.exe").resolve(), "--input", dsn,
                 "--output", stem.with_suffix(".ses"), "--report", stem.with_suffix(".json"),
                 "--threads", "1", "--large-pages", *meta["project_rules"]],
                env=env, stdout=log, stderr=subprocess.STDOUT, timeout=3600,
            )
        if run.returncode not in (0, 2):
            raise RuntimeError(f"routing audit exited with {run.returncode}")
    result = reference("video", stem)
    log_path = stem.with_suffix(".log")
    log = log_path.read_text()
    gpu = re.search(r"native GPU prices (\d+) batches, (\d+) consumed", log)
    if not gpu or not int(gpu[2]) or "AMD Radeon RX 9070 XT" not in log:
        raise ValueError("missing Radeon activity")
    if via_owners:
        report = json.loads(stem.with_suffix(".json").read_text())
        sizes = [int(n) for n in re.findall(r"^via owner field checked (\d+) sites$", log, re.M)]
        checks = report["work"]["via_checks"]
        if not sizes or any(n != report["grid_nx"] * report["grid_ny"] for n in sizes) or not checks:
            raise ValueError("missing checked via field or live decisions")
        audit_counts = dict(field_sizes=sizes, via_checks=checks)
    elif via_reference:
        scalar = json.loads(via_reference.read_text())
        rows = re.findall(r"^via prefilter audit (\d+) (\d+) (\d+) (\d+)$", log, re.M)
        if len(rows) != 1:
            raise ValueError("expected one routing worker with audit data")
        *trace, masks = map(int, rows[0])
        if (trace != scalar["trace"] or not masks or scalar["dsn_sha256"] != pinned["dsn_sha256"]
                or any(scalar[k] != v for k, v in result.items())):
            raise ValueError("via audit differs from the independent fine-search trace")
        audit_counts = dict(trace=trace, masks=masks, trace_reference_sha256=digest(via_reference))
    else:
        counts = re.findall(r"^octile cache hits=(\d+) fallback=(\d+)$", log, re.M)
        hits = sum(int(n) for n, _ in counts)
        misses = sum(int(n) for _, n in counts)
        if not hits:
            raise ValueError("missing octile table activity")
        audit_counts = dict(hits=hits, fallback=misses)
    row = dict(pinned, **result, **audit_counts, batches=int(gpu[1]), consumed=int(gpu[2]),
               log_sha256=digest(log_path))
    if checked.exists():
        if json.loads(checked.read_text()) != row:
            raise ValueError("completed audit evidence changed")
    else:
        part = checked.with_suffix(".part")
        part.write_text(json.dumps(row) + "\n")
        part.replace(checked)
    print("audit", json.dumps(row), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--via-reference", type=Path, help="independent ordered video expansion trace")
    parser.add_argument("--via-owners", action="store_true", help="verify the immutable via owner fields")
    args = parser.parse_args()
    manifest = json.loads((inputs / "input-manifest.json").read_text(encoding="utf-8-sig"))["boards"]
    audit(manifest["video"], args.via_reference, args.via_owners)
    command = [sys.executable, "-u", "src/experiments/native_gpu/bench.py", "control/hyperroute.exe",
               inputs, "timings", "hip", *boards, "--compare-router", "candidate/hyperroute.exe", "--resume"]
    subprocess.run(command, check=True)
    runs = Path("timings/runs.jsonl")
    expected = {(b, r, m) for b in boards for r in range(1, 4)
                for m in ("cpu", "hip", "candidate-cpu", "candidate-hip")}
    for line in runs.read_text().splitlines():
        row = json.loads(line)
        b, r, m = (row[k] for k in ("board", "round", "mode"))
        expected.remove((b, r, m))
        stem = Path(f"timings/{b}-{r}-{m}")
        if row["dsn_sha256"] != manifest[b]["dsn_sha256"] or any(
                row[k] != v for k, v in reference(b, stem).items()):
            raise ValueError(f"journal differs from scalar for {stem}")
    if expected:
        raise ValueError(f"missing timing trials: {expected}")
    print("36 timing rows reopened against independent scalar routes", flush=True)


if __name__ == "__main__":
    main()
