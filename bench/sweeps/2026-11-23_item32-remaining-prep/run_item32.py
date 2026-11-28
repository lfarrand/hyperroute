#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Reproducible launcher for plan item 32's three remaining PC experiments (step 04).

Not a new benchmark framework: every timed A/B comparison delegates directly to
`tools/ab_bench.py --require-identical`, board preparation delegates to
`tools/kicad_roundtrip.py prepare`, and the synthetic sealed case delegates to
`tools/rule_corpus.py --sealed`.

Subcommands:
  plan             Validate manifest and print exact commands (no timing).
  prepare-inputs   Export the 8 demos, 21 KRT boards, and synthetic StickHub-rules-sealed DSNs once.
  build            Extract exact commits outside the clone and build all 13 binaries.
  run              Run one or more interleaved `tools/ab_bench.py` jobs sequentially (one router at a time).
  all              Run prepare-inputs, build, then run.
"""
import argparse
import datetime
import hashlib
import io
import json
import os
import re
import shutil
import subprocess
import sys
import tarfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
DEFAULT_MANIFEST = os.path.join(HERE, "manifest.json")
TOOLS_DIR = os.path.join(REPO_ROOT, "tools")
if TOOLS_DIR not in sys.path:
    sys.path.insert(0, TOOLS_DIR)

import bench  # noqa: E402
from kicad_roundtrip import project_rules  # noqa: E402


def file_sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 16), b""):
            h.update(chunk)
    return h.hexdigest()


def load_manifest(path=DEFAULT_MANIFEST):
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def resolve_board_set(manifest, name):
    bs = manifest["board_sets"][name]
    if "includes" in bs:
        out = []
        for sub in bs["includes"]:
            out.extend(resolve_board_set(manifest, sub))
        return out
    return list(bs["boards"])


def validate_manifest(manifest, repo_root=REPO_ROOT):
    """Return a list of problems (empty when valid)."""
    problems = []
    if manifest.get("schema") != 1 or manifest.get("plan_item") != 32:
        problems.append("manifest must declare schema=1 and plan_item=32")
    all29 = resolve_board_set(manifest, "all_29")
    if len(all29) != 29 or len({b.lower() for b in all29}) != 29:
        problems.append("all_29 must hold 29 distinct board stems (got %d)" % len(all29))
    sealed = manifest["board_sets"].get("synthetic_sealed") or {}
    if not sealed.get("synthetic") or sealed.get("boards") != ["StickHub-rules-sealed"]:
        problems.append("synthetic_sealed must be marked synthetic=true with StickHub-rules-sealed")
    for src_id, spec in manifest.get("sources", {}).items():
        if not re.fullmatch(r"[0-9a-f]{40}", str(spec.get("commit", ""))):
            problems.append("source %s: commit must be a 40-char SHA" % src_id)
        patch = spec.get("patch")
        if patch and not os.path.isfile(os.path.join(repo_root, *patch.split("/"))):
            problems.append("source %s: patch missing: %s" % (src_id, patch))
    sources = manifest.get("sources", {})
    builds = manifest.get("builds", {})
    for bid, b in builds.items():
        if b.get("source") not in sources:
            problems.append("build %s references unknown source %r" % (bid, b.get("source")))
        flags = b.get("cxx_flags", "")
        if "/fp:fast" in flags or "-ffast-math" in flags or "-ffp-contract=fast" in flags or "/fp:contract" in flags:
            problems.append("build %s allows FP/FMA contraction: %s" % (bid, flags))
        if b.get("toolchain") == "clang-cl" and "/clang:-ffp-contract=off" not in flags:
            problems.append("clang-cl build %s must pass /clang:-ffp-contract=off" % bid)
        if b.get("toolchain") == "msvc" and "/fp:precise" not in flags:
            problems.append("msvc build %s must pass /fp:precise" % bid)
    seen_jobs = set()
    for job in manifest.get("jobs", []):
        jid = job.get("id", "")
        if not jid or jid in seen_jobs:
            problems.append("duplicate or empty job id %r" % jid)
        seen_jobs.add(jid)
        if job.get("rounds", 0) < 3:
            problems.append("job %s must run at least 3 interleaved rounds" % jid)
        if not job.get("require_identical"):
            problems.append("job %s must set require_identical=true" % jid)
        if job.get("board_set") not in manifest.get("board_sets", {}):
            problems.append("job %s references unknown board_set %r" % (jid, job.get("board_set")))
        if len(job.get("variants", [])) < 2:
            problems.append("job %s needs at least 2 variants" % jid)
        for v in job.get("variants", []):
            if v not in builds:
                problems.append("job %s references unknown build %r" % (jid, v))
            else:
                is_hist = builds[v].get("experiment") == "exp3_norm"
                has_lp = "--large-pages" in job.get("router_args", [])
                if is_hist and has_lp:
                    problems.append("job %s passes --large-pages to historical #42 build %s" % (jid, v))
                if not is_hist and not has_lp:
                    problems.append("job %s omits --large-pages for main-9557422 build %s" % (jid, v))
        bs_syn = bool(manifest.get("board_sets", {}).get(job.get("board_set"), {}).get("synthetic"))
        if bool(job.get("synthetic")) != bs_syn:
            problems.append("job %s synthetic flag disagrees with its board_set" % jid)
    return problems


def exe_path(work_root, build_id, windows=None):
    is_win = (os.name == "nt") if windows is None else windows
    name = "hyperroute.exe" if is_win else "hyperroute"
    return os.path.join(work_root, "builds", build_id, name)


def input_paths(work_root, board_set):
    tag = {"demos": "demos", "krt": "krt", "all_29": "29", "synthetic_sealed": "sealed"}[board_set]
    dsn_dir = os.path.join(work_root, "inputs", "dsns-" + tag)
    rules_json = os.path.join(work_root, "inputs", "rules-" + tag + ".json")
    return dsn_dir, rules_json


def ab_bench_command(manifest, job, work_root, repo_root=REPO_ROOT, python_exe=None, windows=None):
    """Build the exact `tools/ab_bench.py` command line for one job."""
    py = python_exe or sys.executable
    dsn_dir, rules_json = input_paths(work_root, job["board_set"])
    out_dir = os.path.join(work_root, "runs", job["id"])
    json_path = os.path.join(work_root, "results", job["id"] + ".json")
    cmd = [py, os.path.join(repo_root, "tools", "ab_bench.py")]
    for v in job["variants"]:
        cmd += ["--variant", f"{v}={exe_path(work_root, v, windows=windows)}"]
    cmd += [
        "--dsn-dir", dsn_dir,
        "--rules-json", rules_json,
        "--rounds", str(job["rounds"]),
        "--timeout", str(job["timeout_s"]),
        "--out", out_dir,
        "--json", json_path,
    ]
    if job.get("require_identical"):
        cmd.append("--require-identical")
    if job.get("router_args"):
        cmd += ["--"] + list(job["router_args"])
    return cmd


def cmake_configure_command(build_id, spec, src_dir, build_dir):
    cmd = [
        "cmake",
        "-S", src_dir,
        "-B", build_dir,
        "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=Release",
        f"-DCMAKE_C_COMPILER={spec['c_compiler']}",
        f"-DCMAKE_CXX_COMPILER={spec['cxx_compiler']}",
        f"-DCMAKE_CXX_FLAGS={spec['cxx_flags']}",
        "-DKR_BUILD_TESTS=OFF",
        f"-DKR_WERROR={'ON' if spec.get('werror', True) else 'OFF'}",
    ]
    return cmd


def _default_run(cmd, cwd=None, capture=False, log_path=None, out_path=None, err_path=None):
    if log_path is not None:
        os.makedirs(os.path.dirname(log_path), exist_ok=True)
        with open(log_path, "wb") as lf:
            p = subprocess.run(cmd, cwd=cwd, stdout=lf, stderr=subprocess.STDOUT)
        return p.returncode, "", ""
    if out_path is not None or err_path is not None:
        if out_path is not None:
            os.makedirs(os.path.dirname(out_path), exist_ok=True)
        if err_path is not None:
            os.makedirs(os.path.dirname(err_path), exist_ok=True)
        with (open(out_path, "wb") if out_path else open(os.devnull, "wb")) as of, \
                (open(err_path, "wb") if err_path else open(os.devnull, "wb")) as ef:
            p = subprocess.run(cmd, cwd=cwd, stdout=of, stderr=ef)
        return p.returncode, "", ""
    p = subprocess.run(cmd, cwd=cwd, capture_output=capture, text=capture)
    return p.returncode, (p.stdout or "") if capture else "", (p.stderr or "") if capture else ""


def check_no_competing_router(runner=_default_run, windows=None):
    """Return a list of competing router or KiCad DRC process descriptions (empty when clear)."""
    is_win = (os.name == "nt") if windows is None else windows
    if is_win:
        hits = []
        for image in ("hyperroute.exe", "kicad-cli.exe"):
            rc, out, err = runner(["tasklist", "/FO", "CSV", "/NH", "/FI", f"IMAGENAME eq {image}"], capture=True)
            if rc != 0:
                raise RuntimeError(f"tasklist failed for {image} ({rc}): {(err or out).strip()}")
            for line in out.splitlines():
                if image in line.lower():
                    hits.append(line.strip())
        return hits
    rc, out, err = runner(["pgrep", "-af", "hyperroute|kicad-cli"], capture=True)
    if rc == 1:  # No matches.
        return []
    if rc != 0:
        raise RuntimeError(f"pgrep failed ({rc}): {(err or out).strip()}")
    return [ln.strip() for ln in out.splitlines() if ln.strip() and "run_item32.py" not in ln]


def check_patch_applicable(commit, patch_path, repo_root=REPO_ROOT):
    """Check whether `patch_path` applies cleanly to `commit` without touching the working tree."""
    blob = subprocess.run(
        ["git", "-C", repo_root, "show", f"{commit}:src/router_search.cpp"],
        capture_output=True,
    )
    if blob.returncode != 0:
        return False, "commit %s not available locally" % commit[:7]
    import tempfile
    with tempfile.TemporaryDirectory(prefix="hr-patch-chk-") as td:
        src_dir = os.path.join(td, "src")
        os.makedirs(src_dir)
        with open(os.path.join(src_dir, "router_search.cpp"), "wb") as f:
            f.write(blob.stdout)
        chk = subprocess.run(
            ["git", "apply", "--check", os.path.abspath(patch_path)],
            cwd=td,
            capture_output=True,
            text=True,
        )
        if chk.returncode != 0:
            return False, (chk.stderr or chk.stdout).strip()
    return True, "ok"


def prepare_inputs(manifest, work_root, repo_root=REPO_ROOT, python_exe=None, runner=_default_run,
                   demo_board_paths=None, krt_board_paths=None):
    """Export the 8 demos, 21 KRT boards, and synthetic StickHub-rules-sealed DSNs once."""
    py = python_exe or sys.executable
    rt = os.path.join(repo_root, "tools", "kicad_roundtrip.py")
    rc_tool = os.path.join(repo_root, "tools", "rule_corpus.py")

    demos = list(demo_board_paths) if demo_board_paths is not None else bench.demo_boards()
    krt_dir = os.path.join(repo_root, "bench", "corpus", "krt")
    if krt_board_paths is not None:
        krts = list(krt_board_paths)
    else:
        krts = [os.path.join(krt_dir, name + ".kicad_pcb") for name in resolve_board_set(manifest, "krt")]

    want_demos = resolve_board_set(manifest, "demos")
    got_demos = [os.path.splitext(os.path.basename(p))[0] for p in demos]
    if sorted(got_demos) != sorted(want_demos):
        raise RuntimeError(f"demo boards mismatch: expected {want_demos}, found {got_demos}")
    for p in krts:
        if not os.path.isfile(p):
            raise RuntimeError(f"missing KRT corpus board: {p}")

    demos_dsn_dir, demos_rules_path = input_paths(work_root, "demos")
    krt_dsn_dir, krt_rules_path = input_paths(work_root, "krt")
    all29_dsn_dir, all29_rules_path = input_paths(work_root, "all_29")
    sealed_dsn_dir, sealed_rules_path = input_paths(work_root, "synthetic_sealed")
    sealed_pcb_dir = os.path.join(work_root, "inputs", "sealed-pcb")
    for d in (demos_dsn_dir, krt_dsn_dir, all29_dsn_dir, sealed_dsn_dir, sealed_pcb_dir):
        os.makedirs(d, exist_ok=True)

    rules_demos, rules_krt, rules_29 = {}, {}, {}
    records = []

    def export_one(board_path, dest_dir, suite, target_rules, copy_to_29=True, synthetic=False):
        stem = os.path.splitext(os.path.basename(board_path))[0]
        rc, out, err = runner([py, rt, "prepare", board_path, dest_dir], capture=True)
        if rc != 0:
            raise RuntimeError(f"prepare failed on {board_path}: {(err or out)[-300:]}")
        dsn = os.path.join(dest_dir, stem + ".dsn")
        if not os.path.isfile(dsn):
            raise RuntimeError(f"prepare did not write {dsn}")
        rules = project_rules(board_path)
        target_rules[stem] = rules
        if copy_to_29:
            rules_29[stem] = rules
            shutil.copyfile(dsn, os.path.join(all29_dsn_dir, stem + ".dsn"))
            for ext in (".kicad_pro", ".kicad_dru"):
                sidecar = os.path.join(dest_dir, stem + ext)
                if os.path.isfile(sidecar):
                    shutil.copyfile(sidecar, os.path.join(all29_dsn_dir, stem + ext))
        records.append({
            "board": stem,
            "suite": suite,
            "synthetic": synthetic,
            "source_pcb": board_path,
            "source_pcb_sha256": file_sha256(board_path),
            "dsn": dsn,
            "dsn_sha256": file_sha256(dsn),
            "rules": rules,
        })

    for p in demos:
        export_one(p, demos_dsn_dir, "demos", rules_demos, copy_to_29=True, synthetic=False)
    for p in krts:
        export_one(p, krt_dsn_dir, "krt", rules_krt, copy_to_29=True, synthetic=False)

    # Synthetic sealed board for Experiment 3 (StickHub-rules-sealed).
    stickhub = next((p for p in demos if os.path.splitext(os.path.basename(p))[0] == "StickHub"), None)
    if not stickhub:
        raise RuntimeError("StickHub demo not found for synthetic sealed generation")
    rc, out, err = runner([py, rc_tool, sealed_pcb_dir, "--sealed", stickhub], capture=True)
    if rc != 0:
        raise RuntimeError(f"rule_corpus --sealed failed: {(err or out)[-300:]}")
    sealed_pcb = os.path.join(sealed_pcb_dir, "StickHub-rules-sealed.kicad_pcb")
    if not os.path.isfile(sealed_pcb):
        raise RuntimeError(f"rule_corpus --sealed did not write {sealed_pcb}")
    rules_sealed = {}
    export_one(sealed_pcb, sealed_dsn_dir, "synthetic_sealed", rules_sealed, copy_to_29=False, synthetic=True)

    for path, data in (
        (demos_rules_path, rules_demos),
        (krt_rules_path, rules_krt),
        (all29_rules_path, rules_29),
        (sealed_rules_path, rules_sealed),
    ):
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            json.dump(data, f, indent=2, sort_keys=True)
            f.write("\n")

    inv_path = os.path.join(work_root, "inputs", "inputs-manifest.json")
    inv = {
        "created_utc": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "base_commit": manifest["base_commit"],
        "real_board_count": len(rules_29),
        "synthetic_board_count": len(rules_sealed),
        "boards": records,
    }
    with open(inv_path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(inv, f, indent=2)
        f.write("\n")
    return inv


def extract_source(commit, dest_dir, patch_path=None, repo_root=REPO_ROOT, runner=_default_run):
    """Extract an exact commit into `dest_dir` via `git archive` and optionally apply a patch."""
    if os.path.exists(dest_dir):
        shutil.rmtree(dest_dir)
    os.makedirs(dest_dir, exist_ok=True)
    p = subprocess.run(["git", "-C", repo_root, "archive", "--format=tar", commit], capture_output=True)
    if p.returncode != 0:
        raise RuntimeError(f"git archive {commit} failed: {p.stderr.decode('utf-8', errors='replace')}")
    with tarfile.open(fileobj=io.BytesIO(p.stdout), mode="r:") as tf:
        if hasattr(tarfile, "data_filter"):
            tf.extractall(dest_dir, filter="data")
        else:
            tf.extractall(dest_dir)
    if patch_path:
        abs_patch = os.path.join(repo_root, *patch_path.split("/"))
        rc, out, err = runner(["git", "apply", abs_patch], cwd=dest_dir, capture=True)
        if rc != 0:
            raise RuntimeError(f"git apply {patch_path} failed: {(err or out).strip()}")


def build_all(manifest, work_root, repo_root=REPO_ROOT, build_ids=None, parallel=12,
              runner=_default_run, extractor=extract_source, windows=None):
    """Extract needed commits and build all requested variants outside the clone."""
    selected = list(manifest["builds"].keys()) if not build_ids else list(build_ids)
    for bid in selected:
        if bid not in manifest["builds"]:
            raise ValueError(f"unknown build id: {bid}")

    needed_sources = sorted({manifest["builds"][bid]["source"] for bid in selected})
    src_dirs = {}
    for sid in needed_sources:
        spec = manifest["sources"][sid]
        sdir = os.path.join(work_root, "src", sid)
        extractor(spec["commit"], sdir, patch_path=spec.get("patch"), repo_root=repo_root, runner=runner)
        src_dirs[sid] = sdir

    provenance = {
        "created_utc": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "base_commit": manifest["base_commit"],
        "builds": {},
    }
    prov_path = os.path.join(work_root, "provenance.json")
    if os.path.isfile(prov_path):
        with open(prov_path, encoding="utf-8") as f:
            prior = json.load(f)
        if prior["base_commit"] == provenance["base_commit"]:
            provenance["builds"].update(prior["builds"])
    for bid in selected:
        spec = manifest["builds"][bid]
        bdir = os.path.join(work_root, "builds", bid)
        log_cfg = os.path.join(work_root, "logs", f"configure-{bid}.log")
        log_bld = os.path.join(work_root, "logs", f"build-{bid}.log")
        cfg_cmd = cmake_configure_command(bid, spec, src_dirs[spec["source"]], bdir)
        rc, _, _ = runner(cfg_cmd, log_path=log_cfg)
        if rc != 0:
            raise RuntimeError(f"cmake configure failed for {bid} (see {log_cfg})")
        bld_cmd = ["cmake", "--build", bdir, "--target", "hyperroute", "--parallel", str(parallel)]
        rc, _, _ = runner(bld_cmd, log_path=log_bld)
        if rc != 0:
            raise RuntimeError(f"cmake build failed for {bid} (see {log_bld})")
        exe = exe_path(work_root, bid, windows=windows)
        provenance["builds"][bid] = {
            "source": spec["source"],
            "commit": manifest["sources"][spec["source"]]["commit"],
            "patch": manifest["sources"][spec["source"]].get("patch"),
            "toolchain": spec["toolchain"],
            "cxx_compiler": spec["cxx_compiler"],
            "cxx_flags": spec["cxx_flags"],
            "exe": exe,
            "sha256": file_sha256(exe),
        }
        with open(prov_path + ".tmp", "w", encoding="utf-8", newline="\n") as f:
            json.dump(provenance, f, indent=2)
            f.write("\n")
        os.replace(prov_path + ".tmp", prov_path)
    return provenance


def run_jobs(manifest, work_root, repo_root=REPO_ROOT, job_ids=None, python_exe=None,
             allow_competing=False, dry_run=False, runner=_default_run,
             process_checker=check_no_competing_router, windows=None):
    """Run selected `tools/ab_bench.py` jobs one at a time."""
    by_id = {j["id"]: j for j in manifest["jobs"]}
    selected = [j["id"] for j in manifest["jobs"]] if not job_ids else list(job_ids)
    for jid in selected:
        if jid not in by_id:
            raise ValueError(f"unknown job id: {jid}")
    if not dry_run and not allow_competing:
        competing = process_checker(runner=runner, windows=windows)
        if competing:
            raise RuntimeError(
                "competing hyperroute process detected (timing slot occupied); aborting: "
                + "; ".join(competing)
            )
    results = []
    for jid in selected:
        job = by_id[jid]
        cmd = ab_bench_command(manifest, job, work_root, repo_root=repo_root,
                               python_exe=python_exe, windows=windows)
        if dry_run:
            results.append({"id": jid, "dry_run": True, "cmd": cmd})
            continue
        dsn_dir, _ = input_paths(work_root, job["board_set"])
        expected = set(resolve_board_set(manifest, job["board_set"]))
        with os.scandir(dsn_dir) as entries:
            actual = {os.path.splitext(entry.name)[0] for entry in entries
                      if entry.is_file() and entry.name.lower().endswith(".dsn")}
        if actual != expected:
            raise RuntimeError(f"{jid}: input boards differ from the manifest: "
                               f"missing {sorted(expected - actual)}, unexpected {sorted(actual - expected)}")
        os.makedirs(os.path.join(work_root, "results"), exist_ok=True)
        out_path = os.path.join(work_root, "results", f"{jid}.out")
        err_path = os.path.join(work_root, "results", f"{jid}.err")
        exit_path = os.path.join(work_root, "results", f"{jid}.exit")
        rc, _, _ = runner(cmd, out_path=out_path, err_path=err_path)
        with open(exit_path, "w", encoding="utf-8", newline="\n") as f:
            f.write(f"{jid} exit {rc}\n")
        results.append({"id": jid, "returncode": rc, "cmd": cmd, "out": out_path, "err": err_path})
    return results


def render_plan(manifest, work_root, repo_root=REPO_ROOT, python_exe=None, windows=None):
    lines = [
        f"Item {manifest['plan_item']} (step {manifest['step']}) on main {manifest['base_commit'][:7]}",
        f"Work root: {work_root}",
        f"Real boards: {len(resolve_board_set(manifest, 'all_29'))} (8 demos + 21 KRT); "
        f"synthetic sealed: {manifest['board_sets']['synthetic_sealed']['boards'][0]} (SYNTHETIC)",
        f"Builds ({len(manifest['builds'])}): {', '.join(manifest['builds'].keys())}",
        "",
        "Jobs (executed sequentially, one router process at a time, via tools/ab_bench.py --require-identical):",
    ]
    for job in manifest["jobs"]:
        cmd = ab_bench_command(manifest, job, work_root, repo_root=repo_root,
                               python_exe=python_exe, windows=windows)
        tag = " [SYNTHETIC]" if job.get("synthetic") else ""
        lines.append(f"- {job['id']}{tag}: {job['experiment']} "
                     f"({len(resolve_board_set(manifest, job['board_set']))} boards x {len(job['variants'])} variants x {job['rounds']} rounds)")
        lines.append("  " + " ".join(cmd))
    return "\n".join(lines)


def main(argv=None, runner=_default_run, process_checker=check_no_competing_router, extractor=extract_source):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", choices=("plan", "prepare-inputs", "build", "run", "all"))
    ap.add_argument("--manifest", default=DEFAULT_MANIFEST)
    ap.add_argument("--work-root", default=None)
    ap.add_argument("--build-id", action="append", default=[])
    ap.add_argument("--job", action="append", default=[])
    ap.add_argument("--parallel", type=int, default=12)
    ap.add_argument("--allow-competing", action="store_true")
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args(argv)
    if args.dry_run and args.cmd != "run":
        ap.error("--dry-run applies to run only; use plan to inspect the full pipeline")

    manifest = load_manifest(args.manifest)
    problems = validate_manifest(manifest)
    if problems:
        for p in problems:
            print("manifest error: " + p, file=sys.stderr)
        return 1
    work_root = os.path.normpath(args.work_root or manifest["default_work_root"])

    if args.cmd == "plan":
        print(render_plan(manifest, work_root))
        competing = process_checker(runner=runner)
        if competing:
            print("\nTiming slot: BUSY (competing router detected: %s)" % "; ".join(competing))
        else:
            print("\nTiming slot: CLEAR (no hyperroute process detected)")
        return 0

    if args.cmd in ("prepare-inputs", "all"):
        prepare_inputs(manifest, work_root, runner=runner)
    if args.cmd in ("build", "all"):
        if not args.allow_competing:
            competing = process_checker(runner=runner)
            if competing:
                print("refusing to build while competing router holds the PC timing slot: "
                      + "; ".join(competing), file=sys.stderr)
                return 2
        build_all(manifest, work_root, build_ids=args.build_id or None, parallel=args.parallel,
                  runner=runner, extractor=extractor)
    if args.cmd in ("run", "all"):
        res = run_jobs(manifest, work_root, job_ids=args.job or None,
                       allow_competing=args.allow_competing, dry_run=args.dry_run,
                       runner=runner, process_checker=process_checker)
        if any(r.get("returncode", 0) != 0 for r in res):
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
