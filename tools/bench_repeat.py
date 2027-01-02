#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Repeat a benchmark record from a clean checkout and verify every input and session byte by byte.

Usage:
  python3 tools/bench_history.py repeat RECORD.json --router build/hyperroute
  python3 tools/bench_history.py repeat --series pc --router build/hyperroute
  python3 tools/bench_history.py repeat --series krt-boards --router build/hyperroute --boards cap_chain
"""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import bench  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402

ROOT = os.path.dirname(HERE)
HISTORY = os.path.join(ROOT, "bench", "history")
SHA256_RE = re.compile(r"^[0-9a-f]{64}$")
REQUIRED_REPEAT_FIELDS = ("command", "inputs", "session_sha256", "nets")
LEGACY_COMPARE_FIELDS = ("routed", "connections", "router_routed", "expansions", "vias", "tracks", "track_mm")


def detect_kicad_version():
    try:
        out = kr.run_hidden(["kicad-cli", "version"], capture_output=True, text=True, timeout=60).stdout.strip()
        return out or None
    except (OSError, subprocess.SubprocessError):
        return None


def newest_record_path(history=HISTORY, series=None):
    """Return the path of the newest JSON record in `history` or `history/<series>`."""
    folder = os.path.join(history, series) if series else history
    if not os.path.isdir(folder):
        raise ValueError(f"history directory does not exist: {folder}")
    files = sorted(n for n in os.listdir(folder) if n.endswith(".json"))
    numbered = [n for n in files if re.match(r"^\d{4}_.*\.json$", n)]
    chosen = numbered[-1] if numbered else (files[-1] if files else None)
    if not chosen:
        raise ValueError(f"no benchmark records found in {folder}")
    return os.path.join(folder, chosen)


def _join_posix(root, rel):
    parts = [p for p in rel.split("/") if p]
    return os.path.join(root, *parts) if parts else root


def resolve_input_path(token, *, repo_root=ROOT, demos_dir=None, outdir=None):
    """Resolve a portable input token from a record's `inputs` mapping to a local path."""
    if token == "{outdir}":
        if not outdir:
            raise ValueError("cannot resolve {outdir} without an output directory")
        return outdir
    if token.startswith("{outdir}/"):
        if not outdir:
            raise ValueError(f"cannot resolve {token} without an output directory")
        return _join_posix(outdir, token[len("{outdir}/"):])
    if token == "{kicad_demos}" or token.startswith("{kicad_demos}/"):
        if not demos_dir:
            raise ValueError(f"KiCad demos directory not found for {token}; pass --demos-dir")
        rest = token[len("{kicad_demos}"):].lstrip("/")
        return _join_posix(demos_dir, rest)
    if token == "{repo}" or token.startswith("{repo}/"):
        rest = token[len("{repo}"):].lstrip("/")
        return _join_posix(repo_root, rest)
    if token == "~" or token.startswith("~/"):
        return os.path.expanduser(token)
    if not os.path.isabs(token):
        return _join_posix(repo_root, token)
    return token


def resolve_command_token(token, *, repo_root=ROOT, demos_dir=None, outdir=None, router=None):
    """Resolve one portable token from a recorded `command` argv list."""
    if token == "{router}":
        if not router:
            raise ValueError("cannot resolve {router} without --router")
        return router
    if token == "{outdir}" or token.startswith("{outdir}/"):
        return resolve_input_path(token, repo_root=repo_root, demos_dir=demos_dir, outdir=outdir)
    if token == "{kicad_demos}" or token.startswith("{kicad_demos}/"):
        return resolve_input_path(token, repo_root=repo_root, demos_dir=demos_dir, outdir=outdir)
    if token == "{repo}" or token.startswith("{repo}/"):
        return resolve_input_path(token, repo_root=repo_root, demos_dir=demos_dir, outdir=outdir)
    if token.startswith("--") and "=" in token:
        flag, rhs = token.split("=", 1)
        if rhs.startswith(("{", "~/")):
            return flag + "=" + resolve_command_token(
                rhs, repo_root=repo_root, demos_dir=demos_dir, outdir=outdir, router=router
            )
        if rhs and not os.path.isabs(rhs):
            candidate = _join_posix(repo_root, rhs)
            if os.path.exists(candidate):
                return flag + "=" + candidate
        return token
    if token == "~" or token.startswith("~/"):
        return os.path.expanduser(token)
    if token and not token.startswith("-") and not os.path.isabs(token):
        candidate = _join_posix(repo_root, token)
        if os.path.exists(candidate):
            return candidate
    return token


def _replace_or_append_opt(cmd, flag, value, insert_at=None):
    out = []
    replaced = False
    i = 0
    while i < len(cmd):
        tok = cmd[i]
        if tok == flag and i + 1 < len(cmd):
            if not replaced:
                out.extend([flag, str(value)])
                replaced = True
            i += 2
            continue
        if tok.startswith(flag + "="):
            if not replaced:
                out.extend([flag, str(value)])
                replaced = True
            i += 1
            continue
        out.append(tok)
        i += 1
    if not replaced:
        pos = len(out) if insert_at is None else insert_at
        out[pos:pos] = [flag, str(value)]
    return out


def build_command(raw_command, *, repo_root=ROOT, demos_dir=None, outdir=None, router=None,
                  route_timeout=None, threads=None, no_swig=False):
    """Expand a recorded portable command argv list for execution on this machine."""
    if not isinstance(raw_command, list) or not raw_command or not all(isinstance(t, str) for t in raw_command):
        raise ValueError("recorded command must be a non-empty list of strings")
    resolved = []
    for idx, tok in enumerate(raw_command):
        if idx == 0 and tok in ("python3", "python"):
            resolved.append(sys.executable)
        else:
            resolved.append(
                resolve_command_token(tok, repo_root=repo_root, demos_dir=demos_dir, outdir=outdir, router=router)
            )
    if no_swig and "--no-swig" not in resolved:
        run_idx = resolved.index("run") if "run" in resolved else 2
        resolved.insert(run_idx, "--no-swig")
    if route_timeout is not None:
        resolved = _replace_or_append_opt(resolved, "--route-timeout", route_timeout)
    if threads is not None:
        resolved = _replace_or_append_opt(resolved, "--threads", threads)
    return resolved


def validate_row_schema(row, record_kicad=None):
    """Return a list of missing or malformed repeatable fields for one record row."""
    problems = []
    cmd = row.get("command")
    if not isinstance(cmd, list) or not cmd or not all(isinstance(t, str) and t for t in cmd):
        problems.append("command")
    inputs = row.get("inputs")
    if (not isinstance(inputs, dict) or not inputs
            or any(not isinstance(k, str) or not k or not isinstance(v, str) or not SHA256_RE.match(v)
                   for k, v in inputs.items())):
        problems.append("inputs")
    kicad = row.get("kicad_version") or record_kicad
    if not isinstance(kicad, str) or not kicad.strip():
        problems.append("kicad_version")
    if "error" not in row:
        ses = row.get("session_sha256")
        if not isinstance(ses, str) or not SHA256_RE.match(ses):
            problems.append("session_sha256")
        nets = row.get("nets")
        if not isinstance(nets, dict):
            problems.append("nets")
    return problems


def check_input_hashes(board, inputs, *, repo_root=ROOT, demos_dir=None, outdir=None, phase="pre"):
    """Verify recorded SHA-256 input hashes.

    `phase="pre"` verifies source and option files before routing; `phase="post"` verifies
    generated inputs inside `{outdir}` (such as `{outdir}/<board>.dsn`).
    Returns `(checked, failures)`. Every failure message names `board`.
    """
    checked = []
    failures = []
    for token, expected in sorted(inputs.items()):
        is_generated = token == "{outdir}" or token.startswith("{outdir}/")
        if (phase == "pre" and is_generated) or (phase == "post" and not is_generated):
            continue
        try:
            resolved = resolve_input_path(token, repo_root=repo_root, demos_dir=demos_dir, outdir=outdir)
        except ValueError as exc:
            failures.append(f"{board}: {exc}")
            checked.append({"input": token, "expected": expected, "actual": None, "ok": False})
            continue
        if not os.path.isfile(resolved):
            failures.append(f"{board}: missing input {token}")
            checked.append({"input": token, "expected": expected, "actual": None, "ok": False})
            continue
        if is_generated and token.endswith(".dsn"):
            actual = kr.canonical_dsn_sha256(resolved)
        else:
            actual = kr.file_sha256(resolved)
        ok = actual == expected
        checked.append({"input": token, "expected": expected, "actual": actual, "ok": ok})
        if not ok:
            kind = "exported DSN" if is_generated and token.endswith(".dsn") else "input"
            failures.append(
                f"{board}: {kind} hash mismatch for {token} (expected {expected}, got {actual})"
            )
    return checked, failures


def compare_nets(board, expected_nets, actual_nets):
    """Compare recorded per-net results with actual per-net results.

    Returns `(diffs, failures)`. Every failure names `board`.
    """
    if not isinstance(actual_nets, dict):
        return {"_missing": {"expected": len(expected_nets), "actual": None}}, [
            f"{board}: repeated run produced no per-net results"
        ]
    diffs = {}
    for net in sorted(set(expected_nets) | set(actual_nets)):
        exp = expected_nets.get(net)
        act = actual_nets.get(net)
        if exp != act:
            diffs[net] = {"expected": exp, "actual": act}
    if not diffs:
        return {}, []
    sample = ", ".join(sorted(diffs)[:5])
    more = f" (+{len(diffs) - 5} more)" if len(diffs) > 5 else ""
    return diffs, [f"{board}: per-net result mismatch on {len(diffs)} net(s): {sample}{more}"]


def legacy_command_for_row(record, row, *, no_swig=False):
    """Reconstruct a default round-trip command for a pre-Item-283 record (used only with --allow-legacy)."""
    board = row["board"]
    board_tok = None
    corpus_info = record.get("corpus")
    if isinstance(corpus_info, dict):
        corpus_name = corpus_info.get("name", "")
        for entry in corpus_info.get("boards", []):
            if entry.get("board") == board and entry.get("file"):
                board_tok = f"bench/corpus/{corpus_name}/{entry['file']}"
                break
    if board_tok is None:
        for rel in bench.DEMOS:
            if os.path.basename(rel) == board:
                board_tok = f"{{kicad_demos}}/{rel}.kicad_pcb"
                break
    if board_tok is None:
        raise ValueError(f"{board}: cannot determine board path for legacy record")
    cmd = ["python3", "tools/kicad_roundtrip.py"]
    if no_swig:
        cmd.append("--no-swig")
    cmd += ["run", board_tok, "{outdir}", "{router}"]
    if isinstance(corpus_info, dict):
        for entry in corpus_info.get("boards", []):
            if entry.get("board") == board and entry.get("keep_pours"):
                cmd.append("--keep-pours")
                break
    return cmd


def _parse_roundtrip_output(stdout_text):
    lines = [line for line in (stdout_text or "").splitlines() if line.startswith("{")]
    if not lines:
        return None
    try:
        data = json.loads(lines[-1])
    except ValueError:
        return None
    return data if isinstance(data, dict) else None


def _select_board_rows(rows, board_filter):
    if not board_filter:
        return list(rows), []
    wanted = []
    for item in board_filter:
        for part in item.split(","):
            name = part.strip()
            if name and name not in wanted:
                wanted.append(name)
    by_name = {r.get("board"): r for r in rows}
    missing = [name for name in wanted if name not in by_name]
    selected = [by_name[name] for name in wanted if name in by_name]
    return selected, missing


def _effective_route_timeout(cmd):
    """Return the numeric `--route-timeout` in `cmd`, or None if absent or unparseable."""
    for i, tok in enumerate(cmd):
        if tok == "--route-timeout" and i + 1 < len(cmd):
            try:
                return float(cmd[i + 1])
            except ValueError:
                return None
        if tok.startswith("--route-timeout="):
            try:
                return float(tok.split("=", 1)[1])
            except ValueError:
                return None
    return None


def repeat_record(record_path, router, *, label="hyperroute", boards=None, demos_dir=None,
                  repo_root=None, out_dir=None, route_timeout=None, threads=None, no_swig=False,
                  allow_legacy=False, runner=None, kicad_version_fn=None):
    """Repeat a benchmark record JSON and verify inputs, sessions, and per-net results.

    Returns a structured report dict with `ok`, `boards`, and `failures`.
    """
    repo_root = os.path.abspath(repo_root or ROOT)
    runner = runner or kr.run_tree
    kicad_version_fn = kicad_version_fn or detect_kicad_version
    resolved_demos = kr.find_demo_root(demos_dir)

    with open(record_path, encoding="utf-8") as f:
        record = json.load(f)
    routers = record.get("routers") or {}
    if label not in routers:
        raise ValueError(f"router label {label!r} not found in {record_path} (have: {', '.join(sorted(routers))})")

    selected, missing_boards = _select_board_rows(routers[label], boards)
    all_failures = [f"{name}: board not found in record {os.path.basename(record_path)}" for name in missing_boards]
    actual_kicad = kicad_version_fn()
    record_kicad = record.get("kicad")

    own_tmp = out_dir is None
    work_root = tempfile.mkdtemp(prefix="hr-repeat-") if own_tmp else os.path.abspath(out_dir)
    os.makedirs(work_root, exist_ok=True)
    board_reports = []
    try:
        for row in selected:
            board = row.get("board", "?")
            entry = {
                "board": board,
                "mode": "strict",
                "ok": False,
                "expected_session_sha256": row.get("session_sha256"),
                "actual_session_sha256": None,
                "inputs_checked": [],
                "net_diffs": {},
                "failures": [],
            }
            missing_fields = validate_row_schema(row, record_kicad)
            is_legacy = bool(missing_fields) and allow_legacy
            if missing_fields and not allow_legacy:
                msg = (f"{board}: record lacks repeatable fields ({', '.join(missing_fields)}); "
                       "re-record with Item 283 fields or pass --allow-legacy for count-only verification")
                entry["failures"].append(msg)
                all_failures.append(msg)
                board_reports.append(entry)
                continue
            if is_legacy:
                entry["mode"] = "legacy_counts_only"

            expected_kicad = row.get("kicad_version") or record_kicad
            if expected_kicad and actual_kicad != expected_kicad:
                msg = f"{board}: KiCad version mismatch (recorded {expected_kicad!r}, current {actual_kicad!r})"
                entry["failures"].append(msg)

            if not is_legacy:
                pre_checked, pre_fails = check_input_hashes(
                    board, row["inputs"], repo_root=repo_root, demos_dir=resolved_demos, phase="pre"
                )
                entry["inputs_checked"].extend(pre_checked)
                entry["failures"].extend(pre_fails)

            if entry["failures"]:
                all_failures.extend(entry["failures"])
                board_reports.append(entry)
                continue

            board_outdir = os.path.join(work_root, board)
            os.makedirs(board_outdir, exist_ok=True)
            try:
                raw_cmd = (legacy_command_for_row(record, row, no_swig=no_swig)
                           if is_legacy else row["command"])
                cmd = build_command(
                    raw_cmd, repo_root=repo_root, demos_dir=resolved_demos, outdir=board_outdir,
                    router=os.path.abspath(router), route_timeout=route_timeout, threads=threads,
                    no_swig=no_swig,
                )
            except ValueError as exc:
                msg = f"{board}: {exc}"
                entry["failures"].append(msg)
                all_failures.append(msg)
                board_reports.append(entry)
                continue

            eff_timeout = route_timeout if route_timeout is not None else _effective_route_timeout(cmd)
            outer_timeout = max(2400, int(eff_timeout) + 900) if eff_timeout else 2400
            code, stdout, stderr = runner(cmd, outer_timeout)
            if code is None:
                msg = f"{board}: repeat command timed out after {outer_timeout} s"
                entry["failures"].append(msg)
                all_failures.append(msg)
                board_reports.append(entry)
                continue

            actual_row = _parse_roundtrip_output(stdout)
            if actual_row is None:
                tail = (stderr or stdout or "").strip()[-300:]
                msg = f"{board}: repeat command failed (exit {code}) with no JSON result: {tail}"
                entry["failures"].append(msg)
                all_failures.append(msg)
                board_reports.append(entry)
                continue

            if "error" in row:
                if "error" not in actual_row:
                    entry["failures"].append(f"{board}: recorded error {row['error']!r}, but repeat succeeded")
            else:
                if "error" in actual_row:
                    entry["failures"].append(f"{board}: repeat failed with error: {actual_row['error']}")

            if not is_legacy:
                post_checked, post_fails = check_input_hashes(
                    board, row["inputs"], repo_root=repo_root, demos_dir=resolved_demos,
                    outdir=board_outdir, phase="post"
                )
                entry["inputs_checked"].extend(post_checked)
                entry["failures"].extend(post_fails)

            if not entry["failures"] and "error" not in row:
                ses_path = os.path.join(board_outdir, board + ".ses")
                actual_ses = kr.file_sha256(ses_path) or actual_row.get("session_sha256")
                entry["actual_session_sha256"] = actual_ses
                if not is_legacy:
                    if not actual_ses:
                        entry["failures"].append(f"{board}: repeated run produced no session file")
                    elif actual_ses != row["session_sha256"]:
                        entry["failures"].append(
                            f"{board}: session mismatch (expected {row['session_sha256']}, got {actual_ses})"
                        )
                    net_diffs, net_fails = compare_nets(board, row["nets"], actual_row.get("nets"))
                    entry["net_diffs"] = net_diffs
                    entry["failures"].extend(net_fails)

                # Verify physical DRC evidence on the repeated run and match the recorded evidence.
                actual_ev = kr.evaluate_saved_drc(actual_row)
                expected_ev = kr.evaluate_saved_drc(row, allow_legacy=True)
                if actual_ev.unknown:
                    entry["failures"].append(
                        f"{board}: repeated run has incomplete or unknown DRC evidence ({'; '.join(actual_ev.reasons)})"
                    )
                elif expected_ev.unknown:
                    entry["failures"].append(
                        f"{board}: recorded row has incomplete or unknown DRC evidence ({'; '.join(expected_ev.reasons)})"
                    )
                elif actual_ev.count != expected_ev.count:
                    entry["failures"].append(
                        f"{board}: new DRC violations mismatch (recorded {expected_ev.count}, got {actual_ev.count})"
                    )
                elif (not expected_ev.legacy_signature_only
                      and actual_ev.verdict != expected_ev.verdict):
                    entry["failures"].append(
                        f"{board}: physical DRC verdict mismatch (recorded {expected_ev.verdict.value}, got {actual_ev.verdict.value})"
                    )
                actual_exp = (actual_row.get("router") or {}).get("expansions")
                if row.get("expansions") is not None and actual_exp != row["expansions"]:
                    entry["failures"].append(
                        f"{board}: expansions mismatch (recorded {row['expansions']}, got {actual_exp})"
                    )
                if is_legacy:
                    sc = actual_row.get("score") or {}
                    cu = actual_row.get("copper") or {}
                    rr = actual_row.get("router") or {}
                    actual_legacy = {
                        "routed": sc.get("routed"),
                        "connections": sc.get("connections"),
                        "router_routed": rr.get("connections_routed"),
                        "expansions": rr.get("expansions"),
                        "vias": cu.get("vias"),
                        "tracks": cu.get("tracks"),
                        "track_mm": cu.get("track_mm"),
                    }
                    for field in LEGACY_COMPARE_FIELDS:
                        if field in row and actual_legacy.get(field) != row[field]:
                            entry["failures"].append(
                                f"{board}: {field} mismatch (recorded {row[field]}, got {actual_legacy.get(field)})"
                            )

            entry["ok"] = not entry["failures"]
            all_failures.extend(entry["failures"])
            board_reports.append(entry)
    finally:
        if own_tmp:
            shutil.rmtree(work_root, ignore_errors=True)

    return {
        "record": kr.portable_input_path(record_path, repo_root=repo_root),
        "label": label,
        "kicad_version": actual_kicad,
        "ok": not all_failures and bool(board_reports),
        "boards": board_reports,
        "failures": all_failures,
    }


def format_summary(report):
    """Format a human-readable Markdown summary of a repeat run."""
    lines = [
        f"Repeat check: `{report['record']}` (router `{report['label']}`, KiCad {report.get('kicad_version') or '?'})",
        "",
        "| board | status | mode | session | inputs | nets |",
        "|---|---|---|---|---|---|",
    ]
    for b in report["boards"]:
        status = "PASS" if b["ok"] else "FAIL"
        exp_ses = (b.get("expected_session_sha256") or "-")[:12]
        act_ses = (b.get("actual_session_sha256") or "-")[:12]
        ses_cell = exp_ses if exp_ses == act_ses and exp_ses != "-" else f"{exp_ses} vs {act_ses}"
        in_ok = sum(1 for item in b.get("inputs_checked", []) if item["ok"])
        in_total = len(b.get("inputs_checked", []))
        in_cell = f"{in_ok}/{in_total}" if in_total else "-"
        net_cell = "match" if b["ok"] and b["mode"] == "strict" else (
            f"{len(b.get('net_diffs', {}))} diff" if b.get("net_diffs") else "-"
        )
        lines.append(f"| {b['board']} | {status} | {b['mode']} | `{ses_cell}` | {in_cell} | {net_cell} |")
    if report["failures"]:
        lines += ["", "Failures:"] + [f"- {msg}" for msg in report["failures"]]
    return "\n".join(lines)


def add_repeat_arguments(parser):
    parser.add_argument("record", nargs="?", help="benchmark record JSON (default: newest in --series or --history)")
    parser.add_argument("--router", required=True, help="path to the hyperroute binary")
    parser.add_argument("--series", metavar="NAME",
                        help="select the newest record in bench/history/NAME/ when RECORD is omitted")
    parser.add_argument("--label", default="hyperroute", help="router column in the record (default: hyperroute)")
    parser.add_argument("--boards", nargs="+", metavar="BOARD",
                        help="repeat only these boards (space- or comma-separated; default: all boards in the record)")
    parser.add_argument("--demos-dir", metavar="DIR", help="directory holding KiCad's bundled demos")
    parser.add_argument("--repo-root", default=ROOT, help="repository checkout root (default: this checkout)")
    parser.add_argument("--out", metavar="DIR", help="keep repeated round-trip artifacts in DIR instead of a temp dir")
    parser.add_argument("--json", metavar="FILE", help="write the structured repeat result JSON to FILE")
    parser.add_argument("--md", metavar="FILE", help="write the Markdown summary table to FILE")
    parser.add_argument("--route-timeout", type=float, default=None, help="override per-board router timeout (seconds)")
    parser.add_argument("--threads", type=int, default=None, help="override router thread count (deterministic)")
    parser.add_argument("--no-swig", action="store_true", help="force --no-swig when repeating")
    parser.add_argument("--allow-legacy", action="store_true",
                        help="allow count-only verification on records filed before Item 283")


def run_repeat_args(args, *, runner=None, kicad_version_fn=None):
    record_path = args.record or newest_record_path(getattr(args, "history", HISTORY), args.series)
    report = repeat_record(
        record_path,
        args.router,
        label=args.label,
        boards=args.boards,
        demos_dir=args.demos_dir,
        repo_root=args.repo_root,
        out_dir=args.out,
        route_timeout=args.route_timeout,
        threads=args.threads,
        no_swig=args.no_swig,
        allow_legacy=args.allow_legacy,
        runner=runner,
        kicad_version_fn=kicad_version_fn,
    )
    summary = format_summary(report)
    print(summary)
    if args.md:
        with open(args.md, "w", encoding="utf-8", newline="\n") as f:
            f.write(summary + "\n")
    if args.json:
        with open(args.json, "w", encoding="utf-8", newline="\n") as f:
            json.dump(report, f, indent=2)
            f.write("\n")
    return 0 if report["ok"] else 1


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--history", default=HISTORY)
    add_repeat_arguments(ap)
    args = ap.parse_args(argv)
    try:
        return run_repeat_args(args)
    except (OSError, ValueError) as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
