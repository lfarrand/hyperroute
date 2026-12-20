#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Run --profile-corridors across all 8 KiCad 10.0.8 demos and verify baseline identity."""

import argparse
import hashlib
import json
import pathlib
import shutil
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import ci_regression  # noqa: E402
import analyse_corridors as ac  # noqa: E402


def run_suite(exe, manifest_path, work_dir, out_json, extra_args=(), check_full_baselines=True):
    work_dir = pathlib.Path(work_dir)
    work_dir.mkdir(parents=True, exist_ok=True)
    manifest = json.loads(pathlib.Path(manifest_path).read_text(encoding="utf-8"))

    raw_reports_dir = HERE / "reports"
    raw_reports_dir.mkdir(parents=True, exist_ok=True)

    report_paths = []
    summaries = []
    for m in manifest:
        name = m["board"]
        dsn = m["dsn"]
        ses = work_dir / f"{name}.ses"
        rep = work_dir / f"{name}.json"
        for p in (ses, rep):
            if p.exists():
                p.unlink()
        cmd = [
            str(exe),
            "--input", dsn,
            "--output", str(ses),
            "--report", str(rep),
            "--threads", "8",
            "--max-scratch-mb", "8192",
            "--profile-corridors",
        ] + list(m["rule_args"]) + list(extra_args)
        print(f"=== {name} ===", flush=True)
        proc = subprocess.run(cmd, capture_output=True, text=True)
        if proc.returncode not in (0, 2):
            sys.stderr.write(proc.stdout + proc.stderr)
            raise SystemExit(f"{name} exited with {proc.returncode}")
        print(" ", proc.stdout.strip(), flush=True)

        data = json.loads(rep.read_text(encoding="utf-8"))
        ses_sha = hashlib.sha256(ses.read_bytes()).hexdigest()
        if check_full_baselines:
            base = ci_regression.FULL_BASELINES[name]
            if data["expansions"] != base["expansions"]:
                raise SystemExit(f"{name}: expansions {data['expansions']} != baseline {base['expansions']}")
            if data["connections_routed"] < base["routed"]:
                raise SystemExit(
                    f"{name}: routed {data['connections_routed']} < baseline {base['routed']}"
                )
            # Verify byte-identical .ses against --profile-corridors off at --threads 2 on fast demos.
            if data["expansions"] < 10_000_000:
                off_dir = work_dir / "off"
                off_dir.mkdir(parents=True, exist_ok=True)
                ses_off = off_dir / f"{name}.ses"
                rep_off = off_dir / f"{name}.json"
                for p in (ses_off, rep_off):
                    if p.exists():
                        p.unlink()
                cmd_off = [
                    str(exe),
                    "--input", dsn,
                    "--output", str(ses_off),
                    "--report", str(rep_off),
                    "--threads", "2",
                    "--max-scratch-mb", "8192",
                ] + list(m["rule_args"]) + list(extra_args)
                subprocess.run(cmd_off, check=False, capture_output=True, text=True)
                off_sha = hashlib.sha256(ses_off.read_bytes()).hexdigest()
                if ses_sha != off_sha:
                    raise SystemExit(f"{name}: .ses sha256 mismatch with --profile-corridors off!")
                print(f"  verified byte-identical .ses (sha256={ses_sha[:16]}...) vs --profile-corridors off", flush=True)

        # Save stripped deterministic report (drop wall-time fields so committed evidence has no machine timings).
        clean = dict(data)
        clean.pop("seconds", None)
        clean["input"] = f"{name}.dsn"
        clean["output"] = f"{name}.ses"
        clean["ses_sha256"] = ses_sha
        if "work" in clean and isinstance(clean["work"], dict):
            clean["work"] = dict(clean["work"])
            for k in ("stamp_seconds", "conflict_seconds", "spec_replica_seconds", "global_seconds"):
                clean["work"].pop(k, None)
        if "phases" in clean:
            clean_phases = []
            for ph in clean["phases"]:
                cph = dict(ph)
                cph.pop("seconds", None)
                cph.pop("worker_busy_seconds", None)
                clean_phases.append(cph)
            clean["phases"] = clean_phases

        tag = "" if not extra_args else "_" + "_".join(a.lstrip("-").replace("=", "-") for a in extra_args)
        saved_rep = raw_reports_dir / f"{name}{tag}.json"
        saved_rep.write_text(json.dumps(clean, indent=2) + "\n", encoding="utf-8")

        s = ac.analyse_report(clean, board_name=name)
        s["ses_sha256"] = ses_sha
        summaries.append(s)
        report_paths.append(str(saved_rep))

    print("\n" + ac.markdown_summary_table(summaries), flush=True)
    pathlib.Path(out_json).write_text(json.dumps({"extra_args": list(extra_args), "boards": summaries}, indent=2) + "\n", encoding="utf-8")
    return summaries


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--exe", default=r"D:\hr-build-item12c\Release\hyperroute.exe")
    ap.add_argument("--manifest", default=r"D:\hr-build-item12c-demos\manifest.json")
    ap.add_argument("--workdir", default=r"D:\hr-build-item12c-demos\runs_default")
    ap.add_argument("--out", default=str(HERE / "summary_default.json"))
    ap.add_argument("--no-baseline-check", action="store_true")
    ap.add_argument("extra", nargs=argparse.REMAINDER, help="Extra router options after --")
    args = ap.parse_args()
    extra = args.extra[1:] if args.extra and args.extra[0] == "--" else args.extra
    run_suite(args.exe, args.manifest, args.workdir, args.out, extra_args=extra,
              check_full_baselines=not args.no_baseline_check and not extra)


if __name__ == "__main__":
    main()
