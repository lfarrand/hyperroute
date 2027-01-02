"""Run cold, whole-board CPU/RT pairs and compare the session bytes."""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import re
import sys
import subprocess
import time

SCRIPT_DIR = str(Path(__file__).resolve().parent)
if SCRIPT_DIR not in sys.path:
    sys.path.insert(0, SCRIPT_DIR)
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from ab_bench import project_rules, run_once
from kicad_roundtrip import windows_job_process

RT_FIELDS = ("builds", "batches", "probes", "free_edges")
ASYNC_FIELDS = ("queued", "dropped", "late", "conflicts", "failed")
RT_SUMMARY_RE = re.compile(
    r"\bpersistent_rt builds=(\d+) batches=(\d+) probes=(\d+) free_edges=(\d+)\b"
)
ASYNC_SUMMARY_RE = re.compile(
    r"\brt_async queued=(\d+) dropped=(\d+) late=(\d+) conflicts=(\d+) failed=(\d+)\b"
)
RT_TOKEN_RE = re.compile(r"\bpersistent_rt\b")
ASYNC_TOKEN_RE = re.compile(r"\brt_async\b")
WORKER_FAILURE_TEXT = "async RT worker failed:"
MAX_AUDIT_GAP_S = 1.0
AUDIT_FIELDS = (
    "pid", "samples", "max_gap_s", "seen_child", "foreign_pids", "accepted", "wait_s", "wall_s",
)
PROCESS_CHECKS = {
    "max_gap_s": MAX_AUDIT_GAP_S,
    "require_child": True,
    "forbid_competing_routers": True,
}


def await_quiet(seconds=10):
    from router_guard import await_quiet as _await_quiet
    return _await_quiet(seconds)


def observe(child, stop, timeout, start):
    from router_guard import observe as _observe
    return _observe(child, stop, timeout, start)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def _is_int(value):
    return isinstance(value, int) and not isinstance(value, bool)


def _is_nonneg_int(value):
    return _is_int(value) and value >= 0


def _is_nonneg_number(value):
    return (
        isinstance(value, (int, float))
        and not isinstance(value, bool)
        and math.isfinite(value)
        and value >= 0
    )


def _canonical_json(obj):
    return json.dumps(obj, sort_keys=True, separators=(",", ":"))


def backend_counters(tail, folder=None):
    where = f" in {folder}" if folder is not None else ""
    rt_matches = list(RT_SUMMARY_RE.finditer(tail))
    if len(rt_matches) != len(RT_TOKEN_RE.findall(tail)):
        raise RuntimeError(f"malformed RT summary{where}")
    async_matches = list(ASYNC_SUMMARY_RE.finditer(tail))
    if len(async_matches) != len(ASYNC_TOKEN_RE.findall(tail)):
        raise RuntimeError(f"malformed async worker summary{where}")
    if WORKER_FAILURE_TEXT in tail:
        raise RuntimeError(f"async worker error{where}")
    counters = {}
    if rt_matches:
        totals = {field: 0 for field in RT_FIELDS}
        for match in rt_matches:
            for field, val in zip(RT_FIELDS, map(int, match.groups())):
                totals[field] += val
        counters.update(totals)
        counters["rt_reports"] = len(rt_matches)
    if async_matches:
        totals = {field: 0 for field in ASYNC_FIELDS}
        for match in async_matches:
            for field, val in zip(ASYNC_FIELDS, map(int, match.groups())):
                totals[field] += val
        counters.update(totals)
        counters["async_reports"] = len(async_matches)
    return counters


def check_backend(mode, counters, folder):
    # The RT path emits its summary even for an empty scene (builds=0).
    # A worker can also receive no work. Test for the summaries, not nonzero work.
    has_rt = any(k in counters for k in RT_FIELDS) or ("rt_reports" in counters)
    if (mode != "cpu") != has_rt:
        raise RuntimeError(f"unexpected RT activity in {folder}")
    if mode != "cpu":
        if any(not _is_nonneg_int(counters.get(k)) for k in RT_FIELDS):
            raise RuntimeError(f"unexpected RT activity in {folder}")
        if "rt_reports" in counters and (not _is_nonneg_int(counters["rt_reports"]) or counters["rt_reports"] < 1):
            raise RuntimeError(f"unexpected RT activity in {folder}")
    has_async = any(k in counters for k in ASYNC_FIELDS) or ("async_reports" in counters)
    if (mode == "async") != has_async:
        raise RuntimeError(f"invalid async worker counters in {folder}")
    if mode == "async":
        if any(not _is_nonneg_int(counters.get(k)) for k in ASYNC_FIELDS):
            raise RuntimeError(f"invalid async worker counters in {folder}")
        if "rt_reports" in counters or "async_reports" in counters:
            rt_n = counters.get("rt_reports")
            async_n = counters.get("async_reports")
            if not (_is_nonneg_int(rt_n) and _is_nonneg_int(async_n) and rt_n >= 1 and rt_n == async_n):
                raise RuntimeError(f"invalid async worker counters in {folder}")
        if counters["failed"] or counters["conflicts"]:
            raise RuntimeError(f"async worker error in {folder}")


def check_stderr_log(mode, row, folder):
    stderr_path = folder / "stderr.log"
    if not stderr_path.is_file():
        raise RuntimeError(f"missing stderr log in {folder}")
    tail = stderr_path.read_text(encoding="utf-8", errors="replace")
    log_counters = backend_counters(tail, folder)
    check_backend(mode, log_counters, folder)
    for key in RT_FIELDS + ASYNC_FIELDS + ("rt_reports", "async_reports"):
        expected = log_counters.get(key)
        actual = row.get(key)
        if expected is None:
            if key in row:
                raise RuntimeError(f"inconsistent backend summary in {folder}")
        elif not _is_nonneg_int(actual) or actual != expected:
            raise RuntimeError(f"inconsistent backend summary in {folder}")


def _validate_audit_attempt(attempt, folder, final):
    if not isinstance(attempt, dict):
        raise ValueError(f"invalid process audit entry in {folder}")
    if any(k not in attempt for k in AUDIT_FIELDS):
        raise ValueError(f"incomplete process audit entry in {folder}")
    pid = attempt["pid"]
    samples = attempt["samples"]
    max_gap_s = attempt["max_gap_s"]
    seen_child = attempt["seen_child"]
    foreign_pids = attempt["foreign_pids"]
    accepted = attempt["accepted"]
    wait_s = attempt["wait_s"]
    wall_s = attempt["wall_s"]
    if not (_is_int(pid) and pid > 0):
        raise ValueError(f"invalid child PID in process audit for {folder}")
    if not (_is_int(samples) and samples >= 1):
        raise ValueError(f"invalid sample count in process audit for {folder}")
    if not _is_nonneg_number(max_gap_s):
        raise ValueError(f"invalid sampling gap in process audit for {folder}")
    if type(seen_child) is not bool:
        raise ValueError(f"invalid child observation flag in process audit for {folder}")
    if not isinstance(foreign_pids, list) or any(not (_is_int(p) and p > 0) for p in foreign_pids):
        raise ValueError(f"invalid foreign_pids in process audit for {folder}")
    if type(accepted) is not bool:
        raise ValueError(f"invalid accepted flag in process audit for {folder}")
    if not _is_nonneg_number(wait_s) or not _is_nonneg_number(wall_s):
        raise ValueError(f"invalid timing in process audit for {folder}")
    if final:
        if not seen_child:
            raise ValueError(f"process audit never observed child in {folder}")
        if foreign_pids:
            raise ValueError(f"competing router observed in process audit for {folder}")
        if max_gap_s > MAX_AUDIT_GAP_S:
            raise ValueError(f"process audit sampling gap exceeded 1 s in {folder}")
        if not accepted:
            raise ValueError(f"final process audit attempt was not accepted in {folder}")
    elif accepted:
        raise ValueError(f"unexpected accepted attempt before final attempt in {folder}")


def check_process_audit(row, folder):
    row_attempts = row.get("process_audit")
    if not isinstance(row_attempts, list) or not row_attempts:
        raise ValueError(f"missing process audit in {folder}")
    audit_path = folder / "process-audit.jsonl"
    if not audit_path.is_file():
        raise ValueError(f"missing process audit log: {audit_path}")
    try:
        raw_lines = audit_path.read_text(encoding="utf-8").splitlines()
    except UnicodeDecodeError as err:
        raise ValueError(f"malformed process audit log: {audit_path}") from err
    if not raw_lines:
        raise ValueError(f"empty process audit log: {audit_path}")
    log_attempts = []
    for line in raw_lines:
        if not line.strip():
            raise ValueError(f"malformed process audit log: {audit_path}")
        try:
            entry = json.loads(line)
        except json.JSONDecodeError as err:
            raise ValueError(f"malformed process audit log: {audit_path}") from err
        log_attempts.append(entry)
    if len(log_attempts) != len(row_attempts) or _canonical_json(log_attempts) != _canonical_json(row_attempts):
        raise ValueError(f"process audit mismatch between results and log in {folder}")
    for i, attempt in enumerate(log_attempts):
        _validate_audit_attempt(attempt, folder, final=(i == len(log_attempts) - 1))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("exe", "shader", "dsn", "out"):
        parser.add_argument("--" + key, required=True, type=Path)
    parser.add_argument("--include-async", action="store_true", help="run all three modes in a balanced order")
    parser.add_argument("--exclusive", action="store_true", help="retry if any other HyperRoute process is observed")
    parser.add_argument("--reverse-order", action="store_true", help="reverse backend order within each round")
    parser.add_argument("--input-manifest", type=Path, help="use the saved DSN hash and project rules for this board")
    parser.add_argument("--resume", action="store_true", help="continue from a verified prefix of completed measurements")
    args = parser.parse_args()
    args.out.mkdir(exist_ok=True, parents=True)
    if args.input_manifest:
        board = json.loads(args.input_manifest.read_text())["boards"][args.dsn.stem]
        if digest(args.dsn) != board["dsn_sha256"]:
            raise ValueError(f"DSN hash differs from the manifest for {args.dsn.stem}")
        rules = board["project_rules"]
    else:
        rules = project_rules(str(args.dsn))
    flags = ["--threads", "32", "--large-pages"]
    data = {"dsn_sha256": digest(args.dsn), "exe_sha256": digest(args.exe),
            "shader_sha256": digest(args.shader), "flags": rules + flags,
            "exclusive": bool(args.exclusive), "runs": []}
    if args.exclusive:
        data["process_checks"] = dict(PROCESS_CHECKS)
    if args.input_manifest:
        data["manifest_sha256"] = digest(args.input_manifest)
    reference = None
    rounds = [("rt", "cpu"), ("cpu", "rt"), ("rt", "cpu")]
    if args.include_async:
        rounds = [("cpu", "async", "rt"), ("async", "rt", "cpu"), ("rt", "cpu", "async")]
    if args.reverse_order:
        rounds = [tuple(reversed(modes)) for modes in rounds]
    completed = set()
    saved = args.out / "results.json"
    if args.resume and saved.exists():
        previous = json.loads(saved.read_text())
        if not isinstance(previous, dict):
            raise ValueError("invalid resume state")
        if args.exclusive and (
                previous.get("exclusive") is not True
                or _canonical_json(previous.get("process_checks")) != _canonical_json(data["process_checks"])):
            raise ValueError("resume state lacks exclusive process checks")
        if not args.exclusive and (
                previous.get("exclusive") is not False or "process_checks" in previous):
            raise ValueError("resume exclusive mode differs")
        if previous.get("manifest_sha256") != data.get("manifest_sha256") or any(
                previous.get(k) != v for k, v in data.items() if k != "runs"):
            raise ValueError("resume inputs or flags differ")
        expected = [(i + 1, mode) for i, modes in enumerate(rounds) for mode in modes]
        rows = previous.get("runs")
        if (not isinstance(rows, list)
                or len(rows) > len(expected)
                or not all(isinstance(row, dict) for row in rows)
                or [(row.get("round"), row.get("variant")) for row in rows] != expected[:len(rows)]):
            raise ValueError("resume round order differs")
        for row in rows:
            key = row["round"], row["variant"]
            folder = args.out / f"r{key[0]}_{key[1]}"
            old_session = folder / args.dsn.with_suffix(".ses").name
            session = old_session.read_bytes()
            if hashlib.sha256(session).hexdigest() != row.get("raw_sha256"):
                raise ValueError(f"resume session changed: {old_session}")
            completed.add(key)
            if reference is None:
                reference = session
            elif reference != session:
                raise RuntimeError(f"session bytes differ in {folder}")
            check_backend(key[1], row, folder)
            check_stderr_log(key[1], row, folder)
            if args.exclusive:
                check_process_audit(row, folder)
        data["runs"] = rows
    for idx, modes in enumerate(rounds):
        for mode in modes:
            if (idx+1, mode) in completed:
                continue
            counters = {}
            def timed(cmd, timeout):
                folder = args.out / f"r{idx+1}_{mode}"
                audit_log = folder / "process-audit.jsonl"
                if args.exclusive and audit_log.exists():
                    audit_log.unlink()
                attempts = []
                while True:
                    quiet_s = 0
                    if args.exclusive:
                        quiet_s = await_quiet(1 if args.input_manifest and not attempts else 10)
                    with (folder / "stderr.log").open("wb") as log:
                        start = time.perf_counter()
                        with windows_job_process(cmd, stdout=subprocess.DEVNULL, stderr=log) as (child, stop):
                            if args.exclusive:
                                audit = observe(child, stop, timeout, start)
                            try:
                                rc = child.wait(timeout)
                            except subprocess.TimeoutExpired:
                                stop()
                                raise
                        wall = time.perf_counter() - start
                    if not args.exclusive:
                        break
                    audit.update(wait_s=quiet_s, wall_s=round(wall, 4))
                    attempts.append(audit)
                    with audit_log.open("a", encoding="utf-8") as journal:
                        journal.write(json.dumps(audit) + "\n")
                    if audit.get("accepted") is True:
                        counters["process_audit"] = attempts
                        break
                    print("Retrying", folder.name, audit, flush=True)
                cpu = None
                tail = (folder / "stderr.log").read_text(encoding="utf-8", errors="replace")
                counters.update(backend_counters(tail, folder))
                return rc, wall, cpu, tail
            os.environ.pop("HYPERROUTE_RT_SHADER", None)
            os.environ.pop("HYPERROUTE_RT_ASYNC", None)
            if mode == "async":
                os.environ["HYPERROUTE_RT_ASYNC"] = "1"
            if mode in ("async", "rt"):
                os.environ["HYPERROUTE_RT_SHADER"] = str(args.shader.resolve())
            row = run_once(mode, str(args.exe), flags, args.dsn.stem, str(args.dsn),
                           rules, str(args.out), idx, timeout=3600, runner=timed)
            if "error" in row:
                raise RuntimeError(row["error"])
            folder = args.out / f"r{idx+1}_{mode}"
            check_backend(mode, counters, folder)
            if args.exclusive:
                check_process_audit(counters, folder)
            session = (folder / args.dsn.with_suffix(".ses").name).read_bytes()
            if reference is None:
                reference = session
            row["identical_to_first"] = reference == session
            if not row["identical_to_first"]:
                raise RuntimeError(f"session bytes differ in {folder}")
            report = json.loads((folder / args.dsn.with_suffix(".json").name).read_text())
            for key in ("work", "phases"):
                row.pop(key, None)
            row.update(counters)
            row["raw_sha256"] = hashlib.sha256(session).hexdigest()
            row["ses_bytes"] = len(session)
            row["edge_misses"] = report["work"].get("edge_cache_misses")
            row["large_pages"] = report["large_pages"]
            data["runs"].append(row)
            (args.out / "results.json").write_text(json.dumps(data, indent=2) + "\n")
            print(idx + 1, mode, row["wall_s"], row["raw_sha256"], counters, flush=True)


if __name__ == "__main__":
    main()
