#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Cross-platform interleaved A/B benchmark harness (Windows, Linux, macOS).

Runs one router process at a time across two or more variants (different builds, option sets or
thread counts) and a set of boards, for at least three rounds by default, rotating the variant
order each round so every variant occupies every position. Records wall time, the child process's
own CPU time, the router's JSON report, and a SHA-256 of each session ignoring header lines that
hold file names (`(session ...)` and `(base_design ...)`).

Usage:
  # Compare two binaries on pre-exported DSNs (e.g. D:/hr-sweep/boards or bench-out):
  python3 tools/ab_bench.py --variant base=build-a/hyperroute --variant opt=build-b/hyperroute \\
      --dsn-dir path/to/dsns --rounds 3 --out ab-out --json ab.json

  # Compare thread counts on one binary across KiCad's bundled demos:
  python3 tools/ab_bench.py --router build/hyperroute --threads 1,32 --demos --rounds 3 --json spread.json

  # Variant with extra router arguments (separated from the executable path by ::):
  python3 tools/ab_bench.py --variant def=build/hyperroute --variant esc="build/hyperroute::--escape-planner" \\
      board.dsn --rounds 3

Exit code 2 from the router ("routed, some connections left") is kept as a valid result; any other
non-zero exit code or timeout is recorded as a failure and makes this tool exit 1.

A verdict of faster or slower needs at least three good runs of both variants (MIN_RUNS_FOR_VERDICT):
with fewer, a difference is "not resolved" whatever the ranges say. Sessions and expansion counts
that differ are shown as DIFF and listed in the summary's "differences"; with --require-identical
they also make this tool exit 1, which is what an A/B of two builds that must route the same wants.
A variant that differs between its own runs is named ("DIFF (within NAME)").
"""
import argparse
import ctypes
import datetime
import hashlib
import json
import os
import re
import shutil
import signal
import statistics
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bench  # noqa: E402
import bench_history as bh  # noqa: E402
from kicad_roundtrip import _signal_group, project_rules, split_command  # noqa: E402

# Fewer good runs of a variant than this and no difference is called faster or slower: one or two
# runs have no range to speak of (AGENTS.md, "Speed is measured on Lee's PC": three interleaved runs).
MIN_RUNS_FOR_VERDICT = 3
# The return code run_process reports for a process that could not be started at all (the shell's
# "command not found"); never 0 or 2, so the run is recorded as a failure.
NOT_STARTED = 127
# A variant's name is part of a folder name under --out, so it holds nothing a path could use.
VARIANT_NAME = re.compile(r"[A-Za-z0-9][A-Za-z0-9._+-]*\Z")


def session_hash(path):
    """SHA-256 hex digest of a Specctra .ses file, ignoring header lines that hold file names
    (`(session ...)` and `(base_design ...)`) and nothing else."""
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for line in f:
            stripped = line.lstrip()
            if stripped.startswith((b"(session ", b"(base_design ")):
                continue
            h.update(line)
    return h.hexdigest()


def parse_variant(spec, windows=None):
    """Parse `NAME=PATH` or `NAME=PATH::ARG1 ARG2` into (name, exe, extra_args)."""
    name, sep, rest = spec.partition("=")
    name = name.strip()
    if not sep or not name or not rest.strip():
        raise ValueError("variant must be NAME=PATH[::ARGS], not %r" % spec)
    if not VARIANT_NAME.match(name):
        raise ValueError("variant name %r: use letters, digits and . _ + - only, starting with a "
                         "letter or digit (it names a folder under --out)" % name)
    exe, sep2, arg_str = rest.partition("::")
    exe = exe.strip()
    if not exe:
        raise ValueError("variant %r has an empty executable path" % name)
    extra = split_command(arg_str, windows=windows) if sep2 and arg_str.strip() else []
    return name, exe, extra


def rotate_variants(variants, round_idx):
    """Rotate `variants` by `round_idx`, so across len(variants) rounds every variant takes
    every position 0..len(variants)-1."""
    if not variants:
        return []
    shift = round_idx % len(variants)
    return list(variants[shift:]) + list(variants[:shift])


def _win_process_cpu_seconds(proc):
    """Child process user + kernel CPU seconds on Windows via GetProcessTimes, or None."""
    class FILETIME(ctypes.Structure):
        _fields_ = [("dwLowDateTime", ctypes.c_uint32), ("dwHighDateTime", ctypes.c_uint32)]

    handle = getattr(proc, "_handle", None)
    if handle is None:
        return None
    ct, et, kt, ut = FILETIME(), FILETIME(), FILETIME(), FILETIME()
    ok = ctypes.windll.kernel32.GetProcessTimes(
        ctypes.c_void_p(int(handle)),
        ctypes.byref(ct), ctypes.byref(et), ctypes.byref(kt), ctypes.byref(ut),
    )
    if not ok:
        return None
    kernel = (kt.dwHighDateTime << 32) | kt.dwLowDateTime
    user = (ut.dwHighDateTime << 32) | ut.dwLowDateTime
    return (kernel + user) * 1e-7


def _terminate_child(proc):
    """Kill `proc` and its isolated process group/tree, then reap it."""
    if os.name == "nt":
        subprocess.run(["taskkill", "/T", "/F", "/PID", str(proc.pid)], capture_output=True)
    elif not _signal_group(proc.pid, signal.SIGKILL):
        # The group could not be signalled (gone, or on macOS exited and not yet reaped: the one
        # place that is decided is kicad_roundtrip._signal_group). Kill the process itself.
        try:
            proc.kill()
        except OSError:
            pass
    try:
        proc.communicate()
    except BaseException:
        proc.wait()


def run_process(cmd, timeout=None):
    """Run one child process, returning (returncode, wall_s, cpu_s, stderr_tail).
    returncode is None on timeout. Runs one process at a time, so child CPU accounting is exact."""
    t0 = time.perf_counter()
    if os.name == "nt":
        try:
            proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
                                    creationflags=subprocess.CREATE_NEW_PROCESS_GROUP)
        except OSError as e:  # the executable went away or cannot be started: a failed run
            return NOT_STARTED, time.perf_counter() - t0, None, "could not start: %s" % e
        try:
            _, err = proc.communicate(timeout=timeout)
            wall_s = time.perf_counter() - t0
            cpu_s = _win_process_cpu_seconds(proc)
            return proc.returncode, wall_s, cpu_s, (err or b"").decode("utf-8", errors="replace")[-400:]
        except subprocess.TimeoutExpired:
            _terminate_child(proc)
            return None, time.perf_counter() - t0, None, "timeout"
        except BaseException:
            _terminate_child(proc)
            raise
    import resource
    r0 = resource.getrusage(resource.RUSAGE_CHILDREN)
    try:
        proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, start_new_session=True)
    except OSError as e:
        return NOT_STARTED, time.perf_counter() - t0, None, "could not start: %s" % e
    try:
        _, err = proc.communicate(timeout=timeout)
        wall_s = time.perf_counter() - t0
        r1 = resource.getrusage(resource.RUSAGE_CHILDREN)
        cpu_s = max(0.0, (r1.ru_utime + r1.ru_stime) - (r0.ru_utime + r0.ru_stime))
        return proc.returncode, wall_s, cpu_s, (err or b"").decode("utf-8", errors="replace")[-400:]
    except subprocess.TimeoutExpired:
        _terminate_child(proc)
        return None, time.perf_counter() - t0, None, "timeout"
    except BaseException:
        _terminate_child(proc)
        raise


def run_once(variant_name, exe, extra_args, board_name, dsn_path, board_rules, out_dir, round_idx,
             timeout=None, runner=run_process):
    """Run one (board, variant, round) measurement; returns a dict with timing, work and hash."""
    run_dir = os.path.join(out_dir, f"r{round_idx + 1}_{variant_name}")
    os.makedirs(run_dir, exist_ok=True)
    ses_path = os.path.join(run_dir, f"{board_name}.ses")
    rep_path = os.path.join(run_dir, f"{board_name}.json")
    # A reused --out folder may hold these two from an earlier benchmark. A run that exits 0 and
    # writes nothing (a variant given --version, say) must not be credited with them.
    for stale in (ses_path, rep_path):
        try:
            os.remove(stale)
        except FileNotFoundError:
            pass
    cmd = [exe, "--input", dsn_path, "--output", ses_path, "--report", rep_path] + list(board_rules) + list(extra_args)
    rc, wall_s, cpu_s, err = runner(cmd, timeout)
    row = {
        "round": round_idx + 1,
        "board": board_name,
        "variant": variant_name,
        "returncode": rc,
        "wall_s": round(wall_s, 4) if wall_s is not None else None,
        "cpu_s": round(cpu_s, 4) if cpu_s is not None else None,
    }
    if rc not in (0, 2):  # 2 = routed with some connections left (a result, not a failure)
        row["error"] = "timeout" if rc is None else f"exit {rc}: {err.strip()}"
        return row
    try:
        with open(rep_path, encoding="utf-8") as f:
            rep = json.load(f)
        digest = session_hash(ses_path)
    except (OSError, ValueError) as e:
        row["error"] = f"missing or invalid output: {e}"
        return row
    row["router_seconds"] = rep.get("seconds")
    row["expansions"] = rep.get("expansions")
    row["searches"] = rep.get("searches")
    row["connections_routed"] = rep.get("connections_routed")
    row["connections"] = rep.get("connections")
    row["stopped_early"] = rep.get("stopped_early")
    row["session_sha256"] = digest
    row["work"] = rep.get("work")
    row["phases"] = rep.get("phases")
    return row


def compare_ranges(base_stats, var_stats):
    """Judge `var_stats` against `base_stats` from their [min, max] wall-time ranges.
    Touching or overlapping ranges are always 'not resolved', and so is any difference while
    either side has fewer than MIN_RUNS_FOR_VERDICT good runs: one run's range is a point, and
    two points apart say nothing about the next run."""
    if not base_stats or not var_stats:
        return "error"
    if base_stats.get("failures") or var_stats.get("failures"):
        return "error"
    if base_stats.get("wall_min") is None or var_stats.get("wall_min") is None:
        return "error"
    if min(base_stats.get("runs", 0), var_stats.get("runs", 0)) < MIN_RUNS_FOR_VERDICT:
        return "not resolved"
    if var_stats["wall_min"] <= base_stats["wall_max"] and base_stats["wall_min"] <= var_stats["wall_max"]:
        return "not resolved"
    if var_stats["wall_max"] < base_stats["wall_min"]:
        return "faster"
    return "slower"


def summarize(runs, variant_names, board_names):
    """Aggregate raw run rows into per-board, per-variant medians, ranges, verdicts and checks."""
    boards_out = {}
    failures = []
    differences = []
    for b in board_names:
        b_runs = [r for r in runs if r["board"] == b]
        variants_out = {}
        unstable = []
        hashes = set()
        exps = set()
        routed = set()
        for v in variant_names:
            vr = [r for r in b_runs if r["variant"] == v]
            errs = [r for r in vr if "error" in r]
            ok = [r for r in vr if "error" not in r and r.get("wall_s") is not None]
            for e in errs:
                failures.append(f"{b} ({v}, r{e['round']}): {e['error']}")
            if not ok:
                variants_out[v] = {"runs": len(vr), "failures": len(errs)}
                continue
            walls = [r["wall_s"] for r in ok]
            cpus = [r["cpu_s"] for r in ok if r.get("cpu_s") is not None]
            own_hashes, own_exps, own_routed = set(), set(), set()
            for r in ok:
                if r.get("session_sha256"):
                    own_hashes.add(r["session_sha256"])
                if r.get("expansions") is not None:
                    own_exps.add(r["expansions"])
                if r.get("connections_routed") is not None:
                    own_routed.add(r["connections_routed"])
            hashes |= own_hashes
            exps |= own_exps
            routed |= own_routed
            # The same build, options and board routed differently from one run to the next.
            self_consistent = len(own_hashes) <= 1 and len(own_exps) <= 1 and len(own_routed) <= 1
            if not self_consistent:
                unstable.append(v)
            st = {
                "runs": len(vr),
                "failures": len(errs),
                "wall_median": round(statistics.median(walls), 4),
                "wall_min": round(min(walls), 4),
                "wall_max": round(max(walls), 4),
                "expansions": ok[0].get("expansions"),
                "connections_routed": ok[0].get("connections_routed"),
                "session_sha256": ok[0].get("session_sha256"),
                "self_consistent": self_consistent,
            }
            if cpus:
                st["cpu_median"] = round(statistics.median(cpus), 4)
                st["cpu_min"] = round(min(cpus), 4)
                st["cpu_max"] = round(max(cpus), 4)
            variants_out[v] = st
        base_name = variant_names[0]
        base_st = variants_out.get(base_name)
        comparisons = {}
        for v in variant_names[1:]:
            vst = variants_out.get(v)
            verdict = compare_ranges(base_st, vst)
            ratio = None
            if (base_st and vst
                    and base_st.get("wall_median") is not None
                    and vst.get("wall_median") is not None
                    and vst["wall_median"] > 0):
                ratio = round(base_st["wall_median"] / vst["wall_median"], 3)
            comparisons[v] = {"ratio": ratio, "verdict": verdict}
        failed = any(v.get("failures") for v in variants_out.values())
        sessions_match = len(hashes) <= 1 and not failed
        expansions_match = len(exps) <= 1 and len(routed) <= 1 and not failed
        for v in unstable:
            differences.append(f"{b} ({v}): its own runs differ from one another")
        if not unstable and not failed:
            if not sessions_match:
                differences.append(f"{b}: the variants' sessions differ")
            if not expansions_match:
                differences.append(f"{b}: the variants' expansions or routed counts differ")
        boards_out[b] = {
            "variants": variants_out,
            "comparisons": comparisons,
            "sessions_match": sessions_match,
            "expansions_match": expansions_match,
            "unstable_variants": unstable,
        }
    return {
        "variants": list(variant_names),
        "boards": boards_out,
        "failures": failures,
        "differences": differences,
    }


def format_table(summary):
    """Render a compact Markdown summary table."""
    vnames = summary["variants"]
    base = vnames[0]
    others = vnames[1:]
    headers = ["board", f"{base} (s)"]
    for v in others:
        headers += [f"{v} (s)", f"{v} vs {base}"]
    headers += ["session", "exp"]
    lines = ["| " + " | ".join(headers) + " |", "|" + "---|" * len(headers)]
    for b, rec in summary["boards"].items():
        def fmt_v(st):
            if not st or st.get("wall_median") is None:
                return "error"
            return f"{st['wall_median']:.2f} [{st['wall_min']:.2f}..{st['wall_max']:.2f}]"
        cells = [b, fmt_v(rec["variants"].get(base))]
        for v in others:
            comp = rec["comparisons"].get(v, {})
            ratio = f"{comp['ratio']:.2f}x" if comp.get("ratio") is not None else "-"
            cells += [fmt_v(rec["variants"].get(v)), f"{ratio} ({comp.get('verdict', '?')})"]
        within = " (within %s)" % ", ".join(rec["unstable_variants"]) if rec.get("unstable_variants") else ""
        cells += ["same" if rec["sessions_match"] else "DIFF" + within,
                  "same" if rec["expansions_match"] else "DIFF" + within]
        lines.append("| " + " | ".join(cells) + " |")
    return "\n".join(lines)


def collect_boards(dsn_dir=None, board_paths=(), demos=False, rules_json=None, export_dir=None, exporter=None):
    """Resolve input boards into [(board_name, dsn_path, rules_list)].
    .dsn files are used directly (with project_rules from beside the file or rules_json);
    .kicad_pcb files are exported once via `kicad_roundtrip.py prepare`."""
    rules_map = {}
    if rules_json:
        with open(rules_json, encoding="utf-8") as f:
            rules_map = json.load(f)
    paths = []
    if dsn_dir:
        for name in sorted(os.listdir(dsn_dir)):
            if name.lower().endswith(".dsn"):
                paths.append(os.path.join(dsn_dir, name))
    if demos:
        paths += bench.demo_boards()
    paths += list(board_paths)
    if not paths:
        raise ValueError("no boards given: pass --dsn-dir, --demos, or BOARD paths")
    # Validate extensions and reject duplicate board stems before exporting any board,
    # since exports and per-run outputs are keyed by board stem.
    seen_stems = {}
    for p in paths:
        if not p.lower().endswith((".dsn", ".kicad_pcb")):
            raise ValueError(f"unsupported board file (expected .dsn or .kicad_pcb): {p}")
        stem = os.path.splitext(os.path.basename(p))[0]
        key = stem.lower()
        if key in seen_stems:
            raise ValueError(f"duplicate board name {stem!r}: {seen_stems[key]} and {p}")
        seen_stems[key] = p
    out = []
    for p in paths:
        stem = os.path.splitext(os.path.basename(p))[0]
        if p.lower().endswith(".dsn"):
            rules = list(rules_map[stem]) if stem in rules_map else project_rules(p)
            out.append((stem, p, rules))
        else:
            if export_dir is None:
                raise ValueError("export_dir is required to export .kicad_pcb boards")
            os.makedirs(export_dir, exist_ok=True)
            if exporter is not None:
                dsn = exporter(p, export_dir)
            else:
                rt = os.path.join(HERE, "kicad_roundtrip.py")
                r = subprocess.run([sys.executable, rt, "prepare", p, export_dir], capture_output=True, text=True)
                if r.returncode != 0:
                    raise RuntimeError(f"prepare failed on {p}: {(r.stderr or r.stdout)[-300:]}")
                dsn = os.path.join(export_dir, stem + ".dsn")
            rules = list(rules_map[stem]) if stem in rules_map else project_rules(p)
            out.append((stem, dsn, rules))
    return out


def run_benchmark(variants, boards, rounds, out_dir, common_args=(), timeout=None, runner=run_process, log=None):
    """Execute `rounds` interleaved rounds across `boards` and `variants`."""
    runs = []
    jsonl_path = os.path.join(out_dir, "runs.jsonl")
    os.makedirs(out_dir, exist_ok=True)
    with open(jsonl_path, "w", encoding="utf-8", newline="\n") as jf:
        for r in range(rounds):
            order = rotate_variants(variants, r)
            b_order = list(boards) if r % 2 == 0 else list(reversed(boards))
            if log:
                log(f"=== Round {r + 1}/{rounds}: variants={[v[0] for v in order]} ===")
            for b_name, dsn_path, b_rules in b_order:
                for v_name, exe, v_args in order:
                    row = run_once(v_name, exe, list(common_args) + list(v_args), b_name, dsn_path, b_rules,
                                   out_dir, r, timeout=timeout, runner=runner)
                    runs.append(row)
                    jf.write(json.dumps(row) + "\n")
                    jf.flush()
                    if log:
                        if "error" in row:
                            log(f"  R{r + 1} {b_name:<28s} {v_name:<8s}: ERROR {row['error']}")
                        else:
                            cpu = f" cpu={row['cpu_s']:.2f}s" if row.get("cpu_s") is not None else ""
                            log(f"  R{r + 1} {b_name:<28s} {v_name:<8s}: wall={row['wall_s']:6.2f}s{cpu} exp={row['expansions']}")
    return runs


def main(argv=None, runner=run_process, exporter=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    common_args = []
    if "--" in argv:
        cut = argv.index("--")
        argv, common_args = argv[:cut], argv[cut + 1:]
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--variant", action="append", default=[], metavar="NAME=PATH[::ARGS]",
                    help="variant to benchmark (repeatable; at least two unless --router + --threads is used)")
    ap.add_argument("--router", help="single router binary to compare across --threads")
    ap.add_argument("--threads", help="comma-separated thread counts for --router (e.g. 1,32)")
    ap.add_argument("--dsn-dir", help="folder of pre-exported .dsn files")
    ap.add_argument("--rules-json", help="optional JSON mapping board stem -> list of extra router options")
    ap.add_argument("--demos", action="store_true", help="benchmark KiCad's bundled demo boards")
    ap.add_argument("--rounds", type=int, default=3, help="interleaved rounds (default 3)")
    ap.add_argument("--out", help="directory for per-run outputs and runs.jsonl (default: temp dir)")
    ap.add_argument("--json", help="write full summary JSON here")
    ap.add_argument("--timeout", type=float, default=None, help="per-run timeout in seconds")
    ap.add_argument("--machine", help="machine description to store in JSON")
    ap.add_argument("--idle", action="store_true", help="record that the machine was idle (default: in use)")
    ap.add_argument("--require-identical", action="store_true",
                    help="exit 1 when any board's sessions, expansions or routed counts differ between "
                         "variants or between one variant's own runs (for builds that must route the same)")
    ap.add_argument("boards", nargs="*", help=".dsn or .kicad_pcb board paths")
    args = ap.parse_args(argv)
    if args.rounds < 1:
        ap.error("--rounds must be at least 1")
    variants = []
    for spec in args.variant:
        try:
            variants.append(parse_variant(spec))
        except ValueError as e:
            ap.error(str(e))
    if bool(args.router) != bool(args.threads):
        ap.error("--router and --threads must be given together")
    if args.router and args.threads:
        for tok in args.threads.split(","):
            tok = tok.strip()
            if not tok.isdigit() or int(tok) < 1:
                ap.error("--threads wants positive integers, not %r" % tok)
            variants.append((f"t{tok}", args.router, ["--threads", tok]))
    if len(variants) < 2:
        ap.error("need at least two variants (--variant ... or --router + --threads)")
    if len({v[0].lower() for v in variants}) != len(variants):  # folder names: Windows folds case
        ap.error("variant names must be distinct")
    if runner is run_process:  # an injected runner starts nothing, so there is nothing to find
        for v_name, exe, _ in variants:
            if shutil.which(exe) is None:
                ap.error("variant %s: no executable at %r" % (v_name, exe))

    own_dir = args.out is None
    work_dir = args.out or tempfile.mkdtemp(prefix="hr-ab-")
    try:
        try:
            boards = collect_boards(dsn_dir=args.dsn_dir, board_paths=args.boards, demos=args.demos,
                                    rules_json=args.rules_json, export_dir=os.path.join(work_dir, "dsns"),
                                    exporter=exporter)
        except (ValueError, RuntimeError, OSError) as e:
            ap.error(str(e))
        runs = run_benchmark(variants, boards, args.rounds, work_dir, common_args=common_args,
                             timeout=args.timeout, runner=runner, log=lambda m: print(m, file=sys.stderr, flush=True))
        summary = summarize(runs, [v[0] for v in variants], [b[0] for b in boards])
        summary["date"] = datetime.date.today().isoformat()
        summary["machine"] = args.machine or bh.machine_description()
        summary["machine_state"] = "idle" if args.idle else "in use"
        summary["rounds"] = args.rounds
        summary["runs"] = [{k: v for k, v in r.items() if k not in ("phases", "work")} for r in runs]
        summary["require_identical"] = bool(args.require_identical)
        # The files first: a run can take an hour, and nothing printed after it may lose it.
        if args.json:
            os.makedirs(os.path.dirname(os.path.abspath(args.json)), exist_ok=True)
            with open(args.json, "w", encoding="utf-8", newline="\n") as f:
                json.dump(summary, f, indent=2)
                f.write("\n")
        if args.out:
            with open(os.path.join(work_dir, "summary.json"), "w", encoding="utf-8", newline="\n") as f:
                json.dump(summary, f, indent=2)
                f.write("\n")
        print(format_table(summary))
        for line in summary["differences"]:
            print("differs: " + line, file=sys.stderr)
        if summary["failures"] or (args.require_identical and summary["differences"]):
            return 1
        return 0
    finally:
        if own_dir:
            shutil.rmtree(work_dir, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
