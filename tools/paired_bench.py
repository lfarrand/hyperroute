#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Resumable paired benchmark runner with atomic per-board, per-arm checkpoints (Plan item 51).

Runs paired router configurations (arms, e.g. baseline vs candidate) across one or more KiCad
boards (.kicad_pcb or .dsn) and writes a canonical JSON ledger alongside committed session
artifacts.

Resumability and safety guarantees:
  - Atomic checkpointing: every arm record, pair checkpoint, committed artifact and ledger is
    written via temp-file + fsync + os.replace so crashes or runner shutdowns never leave
    corrupt or half-written JSON.
  - Full-pair rerun on interruption: each arm is checkpointed into a staging directory as it
    finishes, and the pair checkpoint is committed only after ALL arms complete. If a run is
    interrupted between arms, the next run preserves the incomplete staging attempt under
    `incomplete/<board>/<attempt_id>/` for forensics and reruns the FULL interrupted pair cleanly.
  - Strict 8-input cache key: reuse requires an exact match on all eight inputs:
      1. board content hash (.kicad_pcb sha256)
      2. rules hash (.kicad_pro + .kicad_dru + derived project rules + explicit CLI rule floors)
      3. DSN hash (exported .dsn sha256, normalizing only the leading `(pcb <path>` design token)
      4. executable hash (router binary sha256 per arm)
      5. router CLI options (normalized per arm)
      6. worker count (--threads per arm)
      7. KiCad build/version string
      8. verification mode (verify kind, keep_pours, refill, explain_unrouted, route_timeout)
    Changing any input invalidates the cached pair, archives the reason, and triggers a fresh pair.
  - Timing and determinism modes ALWAYS execute fresh (`cache_policy: "always_fresh"`): they
    unconditionally bypass checkpoint reuse even when valid checkpoints exist on disk.

Usage:
  python3 tools/paired_bench.py \\
      --arm base=build-a/hyperroute \\
      --arm cand="build-b/hyperroute::--escape-planner" \\
      --out paired-out \\
      board1.kicad_pcb board2.kicad_pcb

  python3 tools/paired_bench.py --mode timing --rounds 3 \\
      --arm base=build-a/hyperroute --arm cand=build-b/hyperroute \\
      --out paired-out --dsn-dir path/to/dsns

  python3 tools/paired_bench.py --mode determinism --threads 8 \\
      --arm cand=build-b/hyperroute --out paired-out board.dsn
"""
import argparse
import datetime
import hashlib
import json
import os
import re
import shutil
import signal
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import ab_bench  # noqa: E402
import bench  # noqa: E402
import connectivity_score as connectivity  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402

SCHEMA_VERSION = 3  # Earlier checkpoints did not verify exports separately from exit codes.

RESUMABLE_MODES = ("paired", "correctness")
ALWAYS_FRESH_MODES = ("timing", "determinism")
VALID_MODES = RESUMABLE_MODES + ALWAYS_FRESH_MODES
VERIFY_MODES = ("drc", "session_only")

# Options controlled directly by the harness; callers may not pass them in arm/common args.
CONTROLLED_FLAGS = ("--input", "--output", "--report")

# Router CLI options that express board or net design-rule floors (hashed under rules_sha256).
RULE_FLOOR_FLAGS = frozenset({
    "--min-clearance-um",
    "--hole-clearance-um",
    "--edge-clearance-um",
    "--hole-to-hole-um",
    "--clearance-margin-um",
    "--routed-margin-um",
    "--class-clearance-um",
    "--class-width-um",
    "--net-clearance-um",
    "--net-width-um",
    "--min-width-um",
    "--skip-net",
})

# Child exit codes indicating external signal interruption / runner shutdown rather than a
# deterministic router error (POSIX SIGINT/SIGKILL/SIGTERM shell codes + Windows CTRL_C_EVENT).
SIGNAL_EXIT_CODES = frozenset({130, 137, 143, 3221225786})

WINDOWS_RESERVED_NAMES = frozenset(
    {"con", "prn", "aux", "nul"}
    | {f"com{i}" for i in range(1, 10)}
    | {f"lpt{i}" for i in range(1, 10)}
)

_SAFE_SLUG = re.compile(r"[^A-Za-z0-9._+-]+")
_DSN_PCB_HEADER = re.compile(rb'^([ \t\r\n]*\(pcb[ \t]+)(?:"[^"\r\n]*"|[^\s()]+)')
_ATTEMPT_SEQ = 0


class PairedRunInterrupted(BaseException):
    """Raised when a paired benchmark run is interrupted (e.g. SIGTERM or signal-killed child)."""


def _utc_now():
    return datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def _new_attempt_id():
    global _ATTEMPT_SEQ
    _ATTEMPT_SEQ += 1
    stamp = datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%dT%H%M%S_%fZ")
    return f"att_{stamp}_{os.getpid()}_{_ATTEMPT_SEQ:04d}"


def _is_signal_exit(returncode):
    """True when a subprocess return code indicates termination by an external signal."""
    if returncode is None:
        return False
    return returncode in (-2, -9, -15) or returncode in SIGNAL_EXIT_CODES


def _is_crash(returncode):
    # A fault belongs in the ledger. External cancellation still interrupts the run.
    return returncode is not None and (returncode < 0 or returncode >= 0xC0000000 or returncode in (134, 139))


def safe_slug(name):
    """Filesystem-safe slug for a board or arm name across POSIX and Windows."""
    cleaned = _SAFE_SLUG.sub("_", str(name or "").strip()).strip(".")
    if not cleaned or cleaned in (".", ".."):
        raise ValueError(f"invalid name for checkpoint path: {name!r}")
    if cleaned.lower() in WINDOWS_RESERVED_NAMES:
        cleaned = f"_{cleaned}"
    return cleaned


def _fsync_dir(directory):
    """Best-effort fsync of a directory entry on POSIX (no-op on Windows or unsupported FS)."""
    if os.name == "nt" or not hasattr(os, "O_DIRECTORY"):
        return
    fd = None
    try:
        fd = os.open(directory, os.O_RDONLY | os.O_DIRECTORY)
        os.fsync(fd)
    except OSError:
        pass
    finally:
        if fd is not None:
            try:
                os.close(fd)
            except OSError:
                pass


def _atomic_replace(src, dst):
    bench.retry_locked(os.replace, src, dst)


def atomic_write_bytes(path, data):
    """Write bytes to `path` via same-directory temp file + flush + fsync + atomic os.replace."""
    path = os.path.abspath(path)
    parent = os.path.dirname(path)
    os.makedirs(parent, exist_ok=True)
    base = os.path.basename(path)
    tmp_path = None
    try:
        with tempfile.NamedTemporaryFile(
            mode="wb", dir=parent, prefix=f".{base}.", suffix=".tmp", delete=False
        ) as f:
            tmp_path = f.name
            f.write(data)
            f.flush()
            os.fsync(f.fileno())
        _atomic_replace(tmp_path, path)
        tmp_path = None
        _fsync_dir(parent)
    finally:
        if tmp_path is not None:
            try:
                os.unlink(tmp_path)
            except OSError:
                pass


def atomic_write_json(path, obj):
    """Write canonical UTF-8 JSON (sorted keys, trailing newline) atomically."""
    text = json.dumps(obj, sort_keys=True, indent=2, ensure_ascii=False) + "\n"
    atomic_write_bytes(path, text.encode("utf-8"))


def atomic_copy_file(src, dst):
    """Copy a file to `dst` atomically via same-directory temp file + fsync + os.replace."""
    dst = os.path.abspath(dst)
    parent = os.path.dirname(dst)
    os.makedirs(parent, exist_ok=True)
    base = os.path.basename(dst)
    tmp_path = None
    try:
        with open(src, "rb") as rf, tempfile.NamedTemporaryFile(
            mode="wb", dir=parent, prefix=f".{base}.", suffix=".tmp", delete=False
        ) as wf:
            tmp_path = wf.name
            while True:
                chunk = rf.read(65536)
                if not chunk:
                    break
                wf.write(chunk)
            wf.flush()
            os.fsync(wf.fileno())
        _atomic_replace(tmp_path, dst)
        tmp_path = None
        _fsync_dir(parent)
    finally:
        if tmp_path is not None:
            try:
                os.unlink(tmp_path)
            except OSError:
                pass


def load_json_safe(path, expect_dict=True):
    """Load JSON safely, returning (data, None) on success or (None, reason) on error."""
    try:
        with open(path, encoding="utf-8") as f:
            data = json.load(f)
    except (OSError, ValueError) as e:
        return None, f"{type(e).__name__}: {e}"
    if expect_dict and not isinstance(data, dict):
        return None, f"expected JSON object, got {type(data).__name__}"
    return data, None


def cleanup_stale_temps(directory):
    """Remove abandoned atomic-write `.*.tmp` temp files in `directory`. Returns count removed."""
    if not os.path.isdir(directory):
        return 0
    removed = 0
    for entry in os.listdir(directory):
        if entry.startswith(".") and entry.endswith(".tmp"):
            full = os.path.join(directory, entry)
            if os.path.isfile(full):
                try:
                    os.unlink(full)
                    removed += 1
                except OSError:
                    pass
    return removed


def canonical_json_bytes(obj):
    return json.dumps(obj, sort_keys=True, separators=(",", ":"), ensure_ascii=False).encode("utf-8")


def sha256_canonical(obj):
    return hashlib.sha256(canonical_json_bytes(obj)).hexdigest()


def sha256_file(path):
    """SHA-256 hex digest of a file's raw bytes."""
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            chunk = f.read(65536)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def sha256_file_or_none(path):
    if path and os.path.isfile(path):
        return sha256_file(path)
    return None


def normalize_dsn_header(data):
    """Normalize only the leading Specctra `(pcb <design_name>` token so exporting the same
    board into different scratch directories produces the same DSN digest."""
    m = _DSN_PCB_HEADER.match(data)
    if not m:
        return data
    return m.group(1) + b"<DESIGN>" + data[m.end():]


def dsn_hash(path):
    """SHA-256 hex digest of a Specctra .dsn file, ignoring only the path in `(pcb <name>`."""
    with open(path, "rb") as f:
        data = f.read()
    return hashlib.sha256(normalize_dsn_header(data)).hexdigest()


def resolve_executable(exe):
    """Resolve an arm executable (binary path, .jar, or command template's first token)."""
    if not exe or not str(exe).strip():
        raise ValueError("arm executable may not be empty")
    text = str(exe).strip()
    if os.path.isfile(text):
        return os.path.abspath(text)
    found = shutil.which(text)
    if found and os.path.isfile(found):
        return os.path.abspath(found)
    if "{dsn}" in text or "{ses}" in text or "{pcb}" in text:
        tokens = kr.split_command(text)
        if tokens:
            head = tokens[0]
            if os.path.isfile(head):
                return os.path.abspath(head)
            found = shutil.which(head)
            if found and os.path.isfile(found):
                return os.path.abspath(found)
    raise FileNotFoundError(f"arm executable not found: {exe!r}")


def executable_hash(exe):
    """Content SHA-256 of the arm's executable file (binary, .jar, or template command)."""
    resolved = resolve_executable(exe)
    digest = sha256_file(resolved)
    if "{dsn}" in str(exe) or "{ses}" in str(exe) or "{pcb}" in str(exe):
        return sha256_canonical({"binary_sha256": digest, "template": str(exe).strip()})
    return digest


def normalize_arm_args(raw_args, default_threads=None):
    """Normalize router CLI arguments into (worker_count, worker_source, options, explicit_rules).

    - Rejects harness-controlled path flags (--input, --output, --report).
    - Extracts --threads N / --threads=N into worker_count (last occurrence wins).
    - Separates RULE_FLOOR_FLAGS into explicit_rules (normalized to [--flag, value]).
    - Preserves all other flags verbatim in options.
    """
    tokens = list(raw_args)
    threads = None
    options = []
    explicit_rules = []
    i = 0
    while i < len(tokens):
        tok = str(tokens[i])
        flag, eq, val = tok.partition("=")
        if flag in CONTROLLED_FLAGS:
            raise ValueError(f"{flag} is controlled by paired_bench; remove it from router arguments")
        if flag == "--threads":
            if eq:
                raw_val = val
            else:
                if i + 1 >= len(tokens):
                    raise ValueError("--threads requires a positive integer value")
                i += 1
                raw_val = str(tokens[i])
            if not raw_val.isdigit() or int(raw_val) < 1:
                raise ValueError(f"--threads requires a positive integer, got {raw_val!r}")
            threads = int(raw_val)
            i += 1
            continue
        if flag in RULE_FLOOR_FLAGS:
            if eq:
                explicit_rules.extend([flag, val])
            else:
                if i + 1 >= len(tokens):
                    raise ValueError(f"{flag} requires a value")
                i += 1
                explicit_rules.extend([flag, str(tokens[i])])
            i += 1
            continue
        options.append(tok)
        i += 1

    if threads is not None:
        worker_count = threads
        worker_source = "arm_args"
    elif default_threads is not None:
        if isinstance(default_threads, bool) or not isinstance(default_threads, int) or default_threads < 1:
            raise ValueError(f"default_threads must be a positive integer, got {default_threads!r}")
        worker_count = default_threads
        worker_source = "cli_threads"
    else:
        worker_count = os.cpu_count() or 1
        worker_source = "host_cpu_count"
    return worker_count, worker_source, options, explicit_rules


def compute_rules_inputs(source_board_path, derived_project_rules=(), explicit_rule_args=()):
    """Collect and hash all rule inputs for a board (.kicad_pro, .kicad_dru, derived + explicit floors)."""
    pro_path = None
    dru_path = None
    if source_board_path:
        stem = os.path.splitext(source_board_path)[0]
        pro_path = stem + ".kicad_pro"
        dru_path = stem + ".kicad_dru"
    detail = {
        "kicad_pro_sha256": sha256_file_or_none(pro_path),
        "kicad_dru_sha256": sha256_file_or_none(dru_path),
        "derived_project_rules": list(derived_project_rules),
        "explicit_rule_args": list(explicit_rule_args),
    }
    return detail, sha256_canonical(detail)


def detect_kicad_build(run_cmd=kr.run_hidden):
    """Record the CLI and, only for the legacy backend, the loaded KiCad version."""
    cli_ver = None
    try:
        proc = run_cmd(["kicad-cli", "--version"], capture_output=True, text=True, timeout=15)
        if proc.returncode == 0 and proc.stdout and proc.stdout.strip():
            cli_ver = proc.stdout.strip().splitlines()[0].strip()
    except (OSError, ValueError):
        pass
    pcbnew_ver = None
    try:
        ver = None if kr.use_no_swig() else kr._pcbnew().Version()
        if ver:
            pcbnew_ver = str(ver).strip()
    except (ImportError, OSError, AttributeError, RuntimeError):
        pass
    if cli_ver and pcbnew_ver:
        return cli_ver if cli_ver == pcbnew_ver else f"kicad-cli {cli_ver}; pcbnew {pcbnew_ver}"
    return cli_ver or pcbnew_ver or "unavailable"


def make_verification_mode(
    verify="session_only",
    keep_pours=False,
    refill=None,
    explain_unrouted=False,
    route_timeout=None,
):
    """Build a canonical verification_mode dict covering every verification control."""
    if verify not in VERIFY_MODES:
        raise ValueError(f"unsupported verify mode {verify!r}; expected one of {VERIFY_MODES}")
    if route_timeout is not None and (isinstance(route_timeout, bool) or route_timeout <= 0):
        raise ValueError(f"route_timeout must be positive or None, got {route_timeout!r}")
    return {
        "verify": verify,
        "keep_pours": bool(keep_pours),
        "refill": None if refill is None else bool(refill),
        "explain_unrouted": bool(explain_unrouted),
        "route_timeout": None if route_timeout is None else float(route_timeout),
    }


def build_pair_key_spec(
    board_name,
    board_sha256,
    rules_detail,
    rules_sha256,
    dsn_sha256,
    arm_configs,
    kicad_build,
    verification_mode,
):
    """Build canonical pair_key_spec and pair_key incorporating all 8 Plan-item-51 inputs."""
    arms_key_list = []
    for cfg in arm_configs:
        arm_rules_detail = dict(rules_detail)
        arm_rules_detail["arm_explicit_rule_args"] = list(cfg["explicit_rule_args"])
        arm_rules_sha256 = sha256_canonical(arm_rules_detail)
        arm_key_spec = {
            "schema_version": SCHEMA_VERSION,
            "board": board_name,
            "arm": cfg["name"],
            "board_sha256": board_sha256,
            "rules_sha256": arm_rules_sha256,
            "dsn_sha256": dsn_sha256,
            "executable_sha256": cfg["executable_sha256"],
            "options": list(cfg["options"]),
            "worker_count": cfg["worker_count"],
            "worker_count_source": cfg["worker_count_source"],
            "kicad_build": kicad_build,
            "verification_mode": verification_mode,
        }
        arms_key_list.append({
            "name": cfg["name"],
            "executable_sha256": cfg["executable_sha256"],
            "options": list(cfg["options"]),
            "explicit_rule_args": list(cfg["explicit_rule_args"]),
            "arm_rules_sha256": arm_rules_sha256,
            "worker_count": cfg["worker_count"],
            "worker_count_source": cfg["worker_count_source"],
            "arm_key": sha256_canonical(arm_key_spec),
        })

    pair_key_spec = {
        "schema_version": SCHEMA_VERSION,
        "board": board_name,
        "board_sha256": board_sha256,
        "rules_sha256": rules_sha256,
        "rules_detail": rules_detail,
        "dsn_sha256": dsn_sha256,
        "kicad_build": kicad_build,
        "verification_mode": verification_mode,
        "arms": arms_key_list,
    }
    return pair_key_spec, sha256_canonical(pair_key_spec)


def diff_key_specs(old_spec, new_spec):
    """Describe every difference between an old and new pair_key_spec for invalidation forensics."""
    if not isinstance(old_spec, dict):
        return ["previous checkpoint missing pair_key_spec"]
    reasons = []
    if old_spec.get("schema_version") != new_spec.get("schema_version"):
        reasons.append(
            f"schema_version changed: {old_spec.get('schema_version')!r} -> {new_spec.get('schema_version')!r}"
        )
    if old_spec.get("board_sha256") != new_spec.get("board_sha256"):
        reasons.append("board_sha256 changed")
    if old_spec.get("rules_sha256") != new_spec.get("rules_sha256"):
        old_rd = old_spec.get("rules_detail") or {}
        new_rd = new_spec.get("rules_detail") or {}
        sub = []
        for k in ("kicad_pro_sha256", "kicad_dru_sha256", "derived_project_rules", "explicit_rule_args"):
            if old_rd.get(k) != new_rd.get(k):
                sub.append(k)
        suffix = f" ({', '.join(sub)})" if sub else ""
        reasons.append(f"rules_sha256 changed{suffix}")
    if old_spec.get("dsn_sha256") != new_spec.get("dsn_sha256"):
        reasons.append("dsn_sha256 changed")
    if old_spec.get("kicad_build") != new_spec.get("kicad_build"):
        reasons.append(f"kicad_build changed: {old_spec.get('kicad_build')!r} -> {new_spec.get('kicad_build')!r}")
    old_vm = old_spec.get("verification_mode") or {}
    new_vm = new_spec.get("verification_mode") or {}
    if old_vm != new_vm:
        for k in sorted(set(old_vm) | set(new_vm)):
            if old_vm.get(k) != new_vm.get(k):
                reasons.append(f"verification_mode.{k} changed: {old_vm.get(k)!r} -> {new_vm.get(k)!r}")
    old_arms = old_spec.get("arms") or []
    new_arms = new_spec.get("arms") or []
    old_names = [a.get("name") for a in old_arms]
    new_names = [a.get("name") for a in new_arms]
    if old_names != new_names:
        reasons.append(f"arms changed: {old_names!r} -> {new_names!r}")
    else:
        for oa, na in zip(old_arms, new_arms):
            aname = na["name"]
            if oa.get("executable_sha256") != na.get("executable_sha256"):
                reasons.append(f"arm '{aname}' executable_sha256 changed")
            if oa.get("options") != na.get("options"):
                reasons.append(f"arm '{aname}' options changed: {oa.get('options')!r} -> {na.get('options')!r}")
            if oa.get("explicit_rule_args") != na.get("explicit_rule_args"):
                reasons.append(
                    f"arm '{aname}' explicit_rule_args changed: "
                    f"{oa.get('explicit_rule_args')!r} -> {na.get('explicit_rule_args')!r}"
                )
            if oa.get("worker_count") != na.get("worker_count"):
                reasons.append(
                    f"arm '{aname}' worker_count changed: {oa.get('worker_count')!r} -> {na.get('worker_count')!r}"
                )
            elif oa.get("worker_count_source") != na.get("worker_count_source"):
                reasons.append(
                    f"arm '{aname}' worker_count_source changed: "
                    f"{oa.get('worker_count_source')!r} -> {na.get('worker_count_source')!r}"
                )
    if not reasons and old_spec != new_spec:
        reasons.append("pair_key_spec changed")
    return reasons


def canonicalize_arm_result(arm_record):
    """Strip volatile execution fields (timing, paths) to yield the canonical arm result."""
    return {
        "arm_key": arm_record.get("arm_key"),
        "status": arm_record.get("status"),
        "returncode": arm_record.get("returncode"),
        "session_sha256": arm_record.get("session_sha256"),
        "expansions": arm_record.get("expansions"),
        "searches": arm_record.get("searches"),
        "connections": arm_record.get("connections"),
        "connections_routed": arm_record.get("connections_routed"),
        "stopped_early": arm_record.get("stopped_early"),
        "score": arm_record.get("score"),
        **{k: arm_record[k] for k in ("refill_baseline", "refill_routed", "board_export") if k in arm_record},
        "new_violations": (
            sorted(
                arm_record["new_violations"],
                key=lambda x: x if isinstance(x, str) else canonical_json_bytes(x).decode("utf-8"),
            )
            if isinstance(arm_record.get("new_violations"), list)
            else arm_record.get("new_violations")
        ),
        **({"drc_comparison": arm_record["drc_comparison"]} if "drc_comparison" in arm_record else {}),
        "copper": arm_record.get("copper"),
        "error": arm_record.get("error"),
    }


def _valid_count(value):
    return type(value) is int and value >= 0


def compare_pair_arms(board_name, arm_names, canonical_arms):
    """Deterministic comparison across all arms of a completed board pair."""
    counts = dict(attempts=0, successes=0, valid_results=0, clean_refusals=0,
                  crashes=0, skipped_checks=0, missing_exports=0, errors=0, unverified=0)
    failed, skipped = [], []
    for name in arm_names:
        arm = canonical_arms[name]
        status, rc = arm.get("status"), arm.get("returncode")
        counts["attempts"] += status != "skipped"
        counts["successes"] += status != "skipped" and type(rc) is int and rc == 0
        if status == "skipped":
            outcome = "skipped_checks"
            skipped.append(name)
        elif status == "crash" or _is_crash(rc):
            outcome = "crashes"
        elif (status == "refused" and not arm.get("session_sha256") and not arm.get("board_export")
              and not arm.get("new_violations")):
            outcome = "clean_refusals"
        elif status == "missing_export":
            outcome = "missing_exports"
        elif status == "ok" and type(rc) is int and rc in (0, 2) and not arm.get("error"):
            drc_comp = arm.get("drc_comparison")
            drc_unknown = (isinstance(drc_comp, dict) and kr.evaluate_saved_drc(arm).unknown)
            if not arm.get("session_sha256") and not arm.get("board_export"):
                outcome = "missing_exports"
            elif (drc_unknown or not arm.get("session_sha256") or not _valid_count(arm.get("expansions"))
                  or not _valid_count(arm.get("connections_routed"))):
                outcome = "unverified"
            else:
                outcome = "valid_results"
        else:
            outcome = "errors"
        counts[outcome] += 1
        if outcome not in ("valid_results", "unverified", "skipped_checks"):
            failed.append(name)
    all_ok = bool(arm_names) and not failed and not skipped

    def counts_match(field):
        values = [canonical_arms[a].get(field) for a in arm_names]
        return all_ok and all(_valid_count(v) for v in values) and len(set(values)) == 1

    hashes = [canonical_arms[a].get("session_sha256") for a in arm_names]
    sessions_match = all_ok and all(hashes) and len(set(hashes)) == 1
    expansions_match = counts_match("expansions")
    routed_match = counts_match("connections_routed")
    differences = []
    if failed:
        differences.append(f"{board_name}: failed arms: {', '.join(failed)}")
    if skipped:
        differences.append(f"{board_name}: skipped arms: {', '.join(skipped)}")
    if all_ok:
        if len(arm_names) >= 2 and not sessions_match:
            differences.append(f"{board_name}: arm sessions differ")
        if len(arm_names) >= 2 and not expansions_match:
            differences.append(f"{board_name}: arm expansion counts differ")
        if len(arm_names) >= 2 and not routed_match:
            differences.append(f"{board_name}: arm routed counts differ")
    return {
        "all_ok": all_ok,
        "counts": counts,
        "verified_match": len(arm_names) >= 2 and sessions_match and expansions_match and routed_match,
        "failed_arms": failed,
        "sessions_match": sessions_match,
        "expansions_match": expansions_match,
        "routed_match": routed_match,
        "differences": differences,
    }


def _replay_pairs(saved):
    """Rebuild comparisons from the stored arms without starting any process."""
    canon = saved["canonical"]
    names = canon["arms"]
    if (saved["provenance"]["run_status"] not in ("complete", "failed")
            or canon["schema_version"] != SCHEMA_VERSION or canon["mode"] not in RESUMABLE_MODES
            or len(names) < 2 or len(set(names)) != len(names) or not canon["boards"]
            or sha256_canonical(canon) != saved["canonical_sha256"]):
        raise ValueError("expected an intact paired or correctness ledger")
    boards = []
    for row in canon["boards"]:
        comp = compare_pair_arms(row["board"], names, row["arms"])
        boards.append(dict(row, comparison=comp, status="complete" if comp["all_ok"] else "failed"))
    status = "complete" if all(row["status"] == "complete" for row in boards) else "failed"
    return dict(saved, canonical=dict(canon, boards=boards),
                provenance=dict(saved["provenance"], run_status=status))


def canonical_ledger(ledger):
    """Extract the deterministic canonical portion of a paired benchmark ledger."""
    return ledger["canonical"]


class CheckpointStore:
    """Atomic per-board, per-arm checkpoint manager with incomplete-attempt preservation."""

    def __init__(self, out_dir, checkpoint_dir=None):
        self.out_dir = os.path.abspath(out_dir)
        self.checkpoint_dir = os.path.abspath(checkpoint_dir or os.path.join(self.out_dir, "checkpoints"))
        self.pairs_dir = os.path.join(self.checkpoint_dir, "pairs")
        self.staging_dir = os.path.join(self.checkpoint_dir, "staging")
        self.incomplete_dir = os.path.join(self.out_dir, "incomplete")
        self.invalidated_dir = os.path.join(self.out_dir, "invalidated")
        self.artifacts_dir = os.path.join(self.out_dir, "artifacts")
        for d in (self.out_dir, self.pairs_dir, self.staging_dir, self.artifacts_dir):
            os.makedirs(d, exist_ok=True)

    def pair_path(self, board_slug):
        return os.path.join(self.pairs_dir, f"{board_slug}.json")

    def board_staging(self, board_slug):
        return os.path.join(self.staging_dir, board_slug)

    def board_artifacts(self, board_slug):
        return os.path.join(self.artifacts_dir, board_slug)

    def _verify_committed_artifacts(self, ckpt, expected_arms):
        """Verify committed artifact files referenced by a pair checkpoint still exist and match."""
        arms = ckpt.get("arms")
        if not isinstance(arms, dict):
            return False, "pair checkpoint missing 'arms' mapping"
        for arm_name in expected_arms:
            if arm_name not in arms or not isinstance(arms[arm_name], dict):
                return False, f"pair checkpoint missing arm {arm_name!r}"
            arm_rec = arms[arm_name]
            expected_ses_hash = arm_rec.get("session_sha256")
            rel_ses = (ckpt.get("artifact_relpaths") or {}).get(arm_name, {}).get("ses")
            if expected_ses_hash is not None:
                if not rel_ses:
                    return False, f"arm {arm_name!r} missing committed session path"
                full_ses = os.path.join(self.out_dir, *rel_ses.split("/"))
                if not os.path.isfile(full_ses):
                    return False, f"arm {arm_name!r} committed session missing on disk: {rel_ses}"
                try:
                    actual_hash = ab_bench.session_hash(full_ses)
                except OSError as e:
                    return False, f"arm {arm_name!r} committed session unreadable: {e}"
                if actual_hash != expected_ses_hash:
                    return False, (
                        f"arm {arm_name!r} committed session hash mismatch: "
                        f"expected {expected_ses_hash[:12]}, got {actual_hash[:12]}"
                    )
        return True, None

    def inspect_board(self, board_slug, expected_pair_key, expected_key_spec, expected_arms):
        """Inspect on-disk checkpoint and staging state for one board.

        Returns a dict with `state` in:
          - "valid": complete, key matches, committed artifacts verified -> safe to reuse
          - "missing": no checkpoint and no staging attempt
          - "incomplete": interrupted staging attempt present -> preserve and rerun full pair
          - "invalidated": complete pair checkpoint exists but key changed -> archive and rerun
          - "corrupt": unreadable/malformed pair checkpoint or broken committed artifact
        """
        cleanup_stale_temps(self.pairs_dir)
        staging = self.board_staging(board_slug)
        pair_file = self.pair_path(board_slug)

        if os.path.isdir(staging):
            cleanup_stale_temps(staging)
            att_data, _ = load_json_safe(os.path.join(staging, "attempt.json"))
            staged_attempt_id = att_data.get("attempt_id") if att_data else None
            # Handle crash right after atomic pair commit and before staging cleanup:
            committed_already = False
            if staged_attempt_id and os.path.isfile(pair_file):
                ckpt, err = load_json_safe(pair_file)
                if (
                    err is None
                    and ckpt.get("status") == "complete"
                    and ckpt.get("attempt_id") == staged_attempt_id
                ):
                    ok, _ = self._verify_committed_artifacts(ckpt, expected_arms)
                    if ok:
                        shutil.rmtree(staging, ignore_errors=True)
                        committed_already = True
            if not committed_already:
                return {"state": "incomplete", "staging_dir": staging}

        if not os.path.isfile(pair_file):
            return {"state": "missing"}

        ckpt, err = load_json_safe(pair_file)
        if err is not None:
            return {"state": "corrupt", "reason": f"corrupt pair checkpoint JSON: {err}", "pair_file": pair_file}
        if ckpt.get("status") != "complete" or not ckpt.get("pair_key"):
            return {
                "state": "corrupt",
                "reason": f"pair checkpoint status is {ckpt.get('status')!r}, not 'complete'",
                "pair_file": pair_file,
                "checkpoint": ckpt,
            }
        if ckpt.get("pair_key") != expected_pair_key:
            reasons = diff_key_specs(ckpt.get("pair_key_spec"), expected_key_spec)
            return {
                "state": "invalidated",
                "reasons": reasons,
                "checkpoint": ckpt,
                "pair_file": pair_file,
            }
        ok, art_err = self._verify_committed_artifacts(ckpt, expected_arms)
        if not ok:
            return {
                "state": "corrupt",
                "reason": art_err,
                "pair_file": pair_file,
                "checkpoint": ckpt,
            }
        return {"state": "valid", "checkpoint": ckpt}

    def _unique_child_dir(self, parent, name):
        os.makedirs(parent, exist_ok=True)
        cand = os.path.join(parent, name)
        if not os.path.exists(cand):
            return cand
        idx = 1
        while True:
            cand = os.path.join(parent, f"{name}_{idx}")
            if not os.path.exists(cand):
                return cand
            idx += 1

    def preserve_incomplete_staging(self, board_name, board_slug, expected_arms, reason="interrupted_between_arms"):
        """Move an incomplete staging attempt into `incomplete/<board_slug>/<attempt_id>/`."""
        staging = self.board_staging(board_slug)
        att_data, att_err = load_json_safe(os.path.join(staging, "attempt.json"))
        attempt_id = (
            safe_slug(att_data["attempt_id"])
            if att_data and att_data.get("attempt_id")
            else f"unknown_{_new_attempt_id()}"
        )
        completed_arms = []
        corrupt_files = []
        if att_err and os.path.exists(os.path.join(staging, "attempt.json")):
            corrupt_files.append(f"attempt.json: {att_err}")
        for arm_name in expected_arms:
            arm_file = os.path.join(staging, f"arm_{safe_slug(arm_name)}.json")
            if os.path.isfile(arm_file):
                adata, aerr = load_json_safe(arm_file)
                if aerr is None and adata.get("arm") == arm_name:
                    completed_arms.append(arm_name)
                else:
                    corrupt_files.append(f"arm_{safe_slug(arm_name)}.json: {aerr or 'arm mismatch'}")
        missing_arms = [a for a in expected_arms if a not in completed_arms]

        dest_parent = os.path.join(self.incomplete_dir, board_slug)
        dest_dir = self._unique_child_dir(dest_parent, attempt_id)
        bench.retry_locked(shutil.move, staging, dest_dir)
        rel_dest = os.path.relpath(dest_dir, self.out_dir).replace("\\", "/")
        meta = {
            "board": board_name,
            "attempt_id": attempt_id,
            "pair_key": att_data.get("pair_key") if att_data else None,
            "reason": reason,
            "completed_arms": completed_arms,
            "missing_arms": missing_arms,
            "corrupt_files": corrupt_files,
            "preserved_at": _utc_now(),
            "preserved_path": rel_dest,
        }
        atomic_write_json(os.path.join(dest_dir, "preservation_reason.json"), meta)
        return meta

    def preserve_corrupt_checkpoint(self, board_name, board_slug, pair_file, reason):
        """Archive a corrupt pair checkpoint under `incomplete/<board_slug>/` and remove the broken file."""
        attempt_id = f"corrupt_{_new_attempt_id()}"
        dest_dir = self._unique_child_dir(os.path.join(self.incomplete_dir, board_slug), attempt_id)
        os.makedirs(dest_dir, exist_ok=True)
        if os.path.isfile(pair_file):
            atomic_copy_file(pair_file, os.path.join(dest_dir, "corrupt_pair_checkpoint.json"))
            try:
                os.unlink(pair_file)
            except OSError:
                pass
        rel_dest = os.path.relpath(dest_dir, self.out_dir).replace("\\", "/")
        meta = {
            "board": board_name,
            "attempt_id": attempt_id,
            "pair_key": None,
            "reason": f"corrupt_checkpoint: {reason}",
            "completed_arms": [],
            "missing_arms": [],
            "corrupt_files": [os.path.basename(pair_file)],
            "preserved_at": _utc_now(),
            "preserved_path": rel_dest,
        }
        atomic_write_json(os.path.join(dest_dir, "preservation_reason.json"), meta)
        return meta

    def archive_invalidated(self, board_name, board_slug, old_ckpt, pair_file, reasons, new_pair_key):
        """Record an invalidated pair checkpoint under `invalidated/<board_slug>/` and remove stale pair file."""
        inv_id = f"inv_{_new_attempt_id()}"
        dest_parent = os.path.join(self.invalidated_dir, board_slug)
        os.makedirs(dest_parent, exist_ok=True)
        dest_file = os.path.join(dest_parent, f"{inv_id}.json")
        rel_dest = os.path.relpath(dest_file, self.out_dir).replace("\\", "/")
        record = {
            "board": board_name,
            "invalidation_id": inv_id,
            "old_pair_key": old_ckpt.get("pair_key"),
            "new_pair_key": new_pair_key,
            "reasons": list(reasons),
            "invalidated_at": _utc_now(),
            "archived_path": rel_dest,
            "old_pair_key_spec": old_ckpt.get("pair_key_spec"),
        }
        atomic_write_json(dest_file, record)
        if os.path.isfile(pair_file):
            try:
                os.unlink(pair_file)
            except OSError:
                pass
        return {k: v for k, v in record.items() if k != "old_pair_key_spec"}

    def start_attempt(self, board_name, board_slug, attempt_id, pair_key, pair_key_spec, arm_names):
        """Create staging directory and write attempt.json atomically."""
        staging = self.board_staging(board_slug)
        if os.path.exists(staging):
            shutil.rmtree(staging)
        os.makedirs(os.path.join(staging, "artifacts"), exist_ok=True)
        meta = {
            "schema_version": SCHEMA_VERSION,
            "board": board_name,
            "attempt_id": attempt_id,
            "pair_key": pair_key,
            "expected_arms": list(arm_names),
            "started_at": _utc_now(),
            "status": "in_progress",
            "pair_key_spec": pair_key_spec,
        }
        atomic_write_json(os.path.join(staging, "attempt.json"), meta)
        return staging

    def save_arm_checkpoint(self, board_slug, attempt_id, arm_name, arm_record):
        """Persist one completed arm inside staging atomically."""
        staging = self.board_staging(board_slug)
        payload = dict(arm_record)
        payload["attempt_id"] = attempt_id
        payload["arm"] = arm_name
        payload["saved_at"] = _utc_now()
        arm_file = os.path.join(staging, f"arm_{safe_slug(arm_name)}.json")
        atomic_write_json(arm_file, payload)
        return arm_file

    def commit_pair(self, board_name, board_slug, attempt_id, pair_key, pair_key_spec, arm_records, arm_artifacts):
        """Atomically promote staged artifacts and commit the complete pair checkpoint."""
        board_art_root = self.board_artifacts(board_slug)
        os.makedirs(board_art_root, exist_ok=True)
        artifact_relpaths = {}
        for arm_name, files_map in arm_artifacts.items():
            arm_dst = os.path.join(board_art_root, safe_slug(arm_name))
            os.makedirs(arm_dst, exist_ok=True)
            written_names = set()
            rel_entry = {}
            for role, src_path in sorted(files_map.items()):
                if src_path and os.path.isfile(src_path):
                    fname = os.path.basename(src_path)
                    dst_path = os.path.join(arm_dst, fname)
                    atomic_copy_file(src_path, dst_path)
                    written_names.add(fname)
                    rel_entry[role] = os.path.relpath(dst_path, self.out_dir).replace("\\", "/")
            # Clean any leftover files from an earlier superseded run of this arm.
            for existing in os.listdir(arm_dst):
                if existing not in written_names and not existing.startswith("."):
                    full = os.path.join(arm_dst, existing)
                    if os.path.isfile(full):
                        try:
                            os.unlink(full)
                        except OSError:
                            pass
            artifact_relpaths[arm_name] = rel_entry

        pair_payload = {
            "schema_version": SCHEMA_VERSION,
            "status": "complete",
            "board": board_name,
            "attempt_id": attempt_id,
            "pair_key": pair_key,
            "pair_key_spec": pair_key_spec,
            "committed_at": _utc_now(),
            "arms": arm_records,
            "artifact_relpaths": artifact_relpaths,
        }
        atomic_write_json(self.pair_path(board_slug), pair_payload)
        shutil.rmtree(self.board_staging(board_slug), ignore_errors=True)
        return pair_payload


def _default_exporter(pcb_path, export_dir, keep_pours=False):
    """Export a .kicad_pcb to a .dsn via tools/kicad_roundtrip.py prepare (hidden on Windows)."""
    os.makedirs(export_dir, exist_ok=True)
    stem = os.path.splitext(os.path.basename(pcb_path))[0]
    if keep_pours:
        # kicad_roundtrip.prepare supports keep_pours in Python; CLI prepare strips pours.
        _, dsn, _ = kr.prepare(pcb_path, export_dir, keep_pours=True)
        return dsn
    rt = os.path.join(HERE, "kicad_roundtrip.py")
    proc = kr.run_hidden([sys.executable, rt, "prepare", pcb_path, export_dir], capture_output=True, text=True)
    if proc.returncode != 0:
        raise RuntimeError(f"prepare failed on {pcb_path}: {(proc.stderr or proc.stdout)[-400:]}")
    return os.path.join(export_dir, stem + ".dsn")


def _default_arm_runner(
    board_info,
    arm_cfg,
    work_dir,
    verification_mode,
    process_runner=ab_bench.run_process,
    roundtrip_runner=kr.run,
):
    """Execute one arm for one board into `work_dir` and return (arm_record, artifact_files)."""
    os.makedirs(work_dir, exist_ok=True)
    board_name = board_info["board"]
    dsn_path = board_info["dsn_path"]
    source_pcb = board_info.get("pcb_path")
    all_rule_args = list(board_info["derived_project_rules"]) + list(board_info["explicit_rule_args"]) + list(
        arm_cfg["explicit_rule_args"]
    )
    router_args = list(arm_cfg["options"])
    if arm_cfg["worker_count_source"] in ("arm_args", "cli_threads"):
        router_args = ["--threads", str(arm_cfg["worker_count"])] + router_args
    if verification_mode["explain_unrouted"] and "--explain-unrouted" not in router_args:
        router_args.append("--explain-unrouted")

    if verification_mode["verify"] == "drc":
        if not source_pcb:
            raise ValueError(f"board {board_name!r}: verify='drc' requires a .kicad_pcb input")
        drc_router_args = list(board_info["explicit_rule_args"]) + list(arm_cfg["explicit_rule_args"]) + router_args
        res = roundtrip_runner(
            source_pcb,
            work_dir,
            arm_cfg["exe"],
            drc_router_args,
            keep_pours=verification_mode["keep_pours"],
            route_timeout=verification_mode["route_timeout"],
            refill=verification_mode["refill"],
        )
        rc = res.get("router_exit")
        if _is_signal_exit(rc):
            raise PairedRunInterrupted(f"arm {arm_cfg['name']!r} on {board_name!r} terminated by signal ({rc})")
        ses_path = os.path.join(work_dir, f"{board_name}.ses")
        rep_path = os.path.join(work_dir, f"{board_name}.route.json")
        routed_pcb = os.path.join(work_dir, f"{board_name}.routed.kicad_pcb")
        drc_path = os.path.join(work_dir, f"{board_name}.routed.drc.json")
        board_export = res.get("router_kind") == "template-pcb"
        ses_digest = None if board_export or not kr.session_usable(ses_path) else ab_bench.session_hash(ses_path)
        router_rep = res.get("router") or {}
        err = res.get("error")
        status = "timeout" if res.get("timed_out") else ("error" if err else "ok")
        drc_ev = kr.evaluate_saved_drc(res) if ("drc" in res or "unrouted_baseline" in res or "drc_comparison" in res) else None
        if _is_crash(rc):
            status = "crash"
        elif status != "timeout" and rc in (0, 2):
            if not kr.session_usable(routed_pcb if board_export else ses_path):
                status = "missing_export"
                err = err or "missing router output"
            elif drc_ev is not None and drc_ev.unknown:
                status = "error"
                err = err or ("incomplete KiCad DRC evidence: " + "; ".join(drc_ev.reasons))
            elif not err and (not kr.session_usable(routed_pcb)
                              or res.get("score") is None or res.get("new_violations") is None):
                status, err = "missing_export", "missing verification output"
        record = {
            "arm": arm_cfg["name"],
            "arm_key": arm_cfg["arm_key"],
            "status": status,
            "returncode": rc,
            "wall_s": res.get("route_seconds"),
            "cpu_s": None,
            "router_seconds": router_rep.get("seconds"),
            "session_sha256": ses_digest,
            "expansions": router_rep.get("expansions"),
            "searches": router_rep.get("searches"),
            "connections": router_rep.get("connections"),
            "connections_routed": router_rep.get("connections_routed"),
            "stopped_early": router_rep.get("stopped_early"),
            "score": res.get("score"),
            "refill_baseline": res.get("refill_baseline"),
            "refill_routed": res.get("refill_routed"),
            "new_violations": (None if (drc_ev is not None and drc_ev.unknown) else res.get("new_violations")),
            "copper": res.get("copper"),
            "error": err,
        }
        if drc_ev is not None and drc_ev.audit is not None:
            record["drc_comparison"] = drc_ev.audit
        if board_export:
            record["board_export"] = True
        artifacts = {}
        if os.path.isfile(ses_path):
            artifacts["ses"] = ses_path
        if os.path.isfile(rep_path):
            artifacts["report"] = rep_path
        if os.path.isfile(routed_pcb):
            artifacts["routed_pcb"] = routed_pcb
        if os.path.isfile(drc_path):
            artifacts["drc"] = drc_path
        return record, artifacts

    ses_path = os.path.join(work_dir, f"{board_name}.ses")
    rep_path = os.path.join(work_dir, f"{board_name}.route.json")
    for stale in (ses_path, rep_path):
        try:
            os.unlink(stale)
        except FileNotFoundError:
            pass
    merged_rules = kr.merge_board_options(all_rule_args)
    cmd = [arm_cfg["exe"], "--input", dsn_path, "--output", ses_path, "--report", rep_path] + merged_rules + router_args
    rc, wall_s, cpu_s, err_tail = process_runner(cmd, verification_mode["route_timeout"])
    if _is_signal_exit(rc):
        raise PairedRunInterrupted(f"arm {arm_cfg['name']!r} on {board_name!r} terminated by signal ({rc})")

    record = {
        "arm": arm_cfg["name"],
        "arm_key": arm_cfg["arm_key"],
        "status": "ok",
        "returncode": rc,
        "wall_s": round(wall_s, 4) if wall_s is not None else None,
        "cpu_s": round(cpu_s, 4) if cpu_s is not None else None,
        "router_seconds": None,
        "session_sha256": None,
        "expansions": None,
        "searches": None,
        "connections": None,
        "connections_routed": None,
        "stopped_early": None,
        "score": None,
        "new_violations": None,
        "copper": None,
        "error": None,
    }
    artifacts = {}
    if rc not in (0, 2):
        record["status"] = "timeout" if rc is None else ("crash" if _is_crash(rc) else "error")
        record["error"] = "timeout" if rc is None else f"exit {rc}: {(err_tail or '').strip()}"
        return record, artifacts
    try:
        with open(rep_path, encoding="utf-8") as f:
            rep = json.load(f)
        if not kr.session_usable(ses_path) or not isinstance(rep, dict):
            raise ValueError("empty session or invalid report")
        ses_digest = ab_bench.session_hash(ses_path)
    except (OSError, ValueError) as e:
        record["status"] = "error" if kr.session_usable(ses_path) and os.path.isfile(rep_path) else "missing_export"
        record["error"] = f"missing or invalid output: {e}"
        return record, artifacts
    record["router_seconds"] = rep.get("seconds")
    record["expansions"] = rep.get("expansions")
    record["searches"] = rep.get("searches")
    record["connections"] = rep.get("connections")
    record["connections_routed"] = rep.get("connections_routed")
    record["stopped_early"] = rep.get("stopped_early")
    record["session_sha256"] = ses_digest
    artifacts["ses"] = ses_path
    artifacts["report"] = rep_path
    return record, artifacts


def collect_board_specs(
    board_paths=(),
    dsn_dir=None,
    boards_dir=None,
    demos=False,
    rules_json=None,
    common_rule_args=(),
    export_dir=None,
    keep_pours=False,
    exporter=None,
):
    """Resolve input boards into canonical board spec dicts with board/rules/DSN hashes."""
    rules_map = {}
    if rules_json:
        with open(rules_json, encoding="utf-8") as f:
            rules_map = json.load(f)

    paths = []
    if dsn_dir:
        for name in sorted(os.listdir(dsn_dir)):
            if name.lower().endswith(".dsn"):
                paths.append(os.path.join(dsn_dir, name))
    if boards_dir:
        _, entries = bench.corpus_boards(boards_dir, keep_pours=keep_pours)
        paths.extend(p for p, _ in entries)
    if demos:
        paths.extend(bench.demo_boards())
    paths.extend(board_paths)
    if not paths:
        raise ValueError("no boards given: pass BOARD paths, --dsn-dir, --boards, or --demos")

    seen = {}
    for p in paths:
        if not p.lower().endswith((".dsn", ".kicad_pcb")):
            raise ValueError(f"unsupported board file (expected .dsn or .kicad_pcb): {p}")
        if not os.path.isfile(p):
            raise FileNotFoundError(f"board file not found: {p}")
        stem = os.path.splitext(os.path.basename(p))[0]
        key = stem.lower()
        if key in seen:
            raise ValueError(f"duplicate board name {stem!r}: {seen[key]} and {p}")
        seen[key] = p

    export_fn = _default_exporter if exporter is None else exporter
    specs = []
    for p in paths:
        stem = os.path.splitext(os.path.basename(p))[0]
        slug = safe_slug(stem)
        if p.lower().endswith(".dsn"):
            companion_pcb = os.path.splitext(p)[0] + ".kicad_pcb"
            pcb_path = os.path.abspath(companion_pcb) if os.path.isfile(companion_pcb) else None
            dsn_path = os.path.abspath(p)
            source_for_rules = pcb_path or dsn_path
        else:
            pcb_path = os.path.abspath(p)
            if export_dir is None:
                raise ValueError("export_dir is required to export .kicad_pcb boards")
            os.makedirs(export_dir, exist_ok=True)
            dsn_path = os.path.abspath(export_fn(pcb_path, export_dir, keep_pours))
            source_for_rules = pcb_path

        derived = kr.project_rules(source_for_rules)
        board_explicit = list(rules_map.get(stem, ())) + list(common_rule_args)
        rules_detail, rules_sha = compute_rules_inputs(source_for_rules, derived, board_explicit)
        specs.append({
            "board": stem,
            "slug": slug,
            "pcb_path": pcb_path,
            "dsn_path": dsn_path,
            "board_sha256": sha256_file_or_none(pcb_path),
            "dsn_sha256": dsn_hash(dsn_path),
            "derived_project_rules": derived,
            "explicit_rule_args": board_explicit,
            "rules_detail": rules_detail,
            "rules_sha256": rules_sha,
        })
    return specs


def prepare_arm_configs(arms, common_args=(), default_threads=None, exe_hasher=executable_hash):
    """Validate and hash arm definitions: [(name, exe, extra_args)] -> list of arm config dicts."""
    if not arms:
        raise ValueError("at least one arm is required")
    seen_names = set()
    configs = []
    for name, exe, extra_args in arms:
        if not ab_bench.VARIANT_NAME.match(name):
            raise ValueError(f"invalid arm name {name!r}")
        low = name.lower()
        if low in seen_names:
            raise ValueError(f"duplicate arm name {name!r}")
        seen_names.add(low)
        combined = list(common_args) + list(extra_args)
        worker_count, worker_source, options, explicit_rules = normalize_arm_args(
            combined, default_threads=default_threads
        )
        configs.append({
            "name": name,
            "slug": safe_slug(name),
            "exe": exe,
            "executable_sha256": exe_hasher(exe),
            "options": options,
            "explicit_rule_args": explicit_rules,
            "worker_count": worker_count,
            "worker_count_source": worker_source,
        })
    return configs


def _build_ledger(
    mode,
    cache_policy,
    arm_names,
    canonical_boards,
    provenance_boards,
    run_status,
    started_at,
    preserved_incomplete,
    invalidated_checkpoints,
    timing_summary=None,
    determinism_summary=None,
):
    canonical = {
        "schema_version": SCHEMA_VERSION,
        "mode": mode,
        "cache_policy": cache_policy,
        "arms": list(arm_names),
        "boards": canonical_boards,
    }
    provenance = {
        "run_status": run_status,
        "started_at": started_at,
        "finished_at": _utc_now(),
        "boards": provenance_boards,
        "preserved_incomplete_attempts": preserved_incomplete,
        "invalidated_checkpoints": invalidated_checkpoints,
    }
    if timing_summary is not None:
        provenance["timing_summary"] = timing_summary
    if determinism_summary is not None:
        provenance["determinism_summary"] = determinism_summary
    return {
        "schema_version": SCHEMA_VERSION,
        "mode": mode,
        "cache_policy": cache_policy,
        "canonical_sha256": sha256_canonical(canonical),
        "canonical": canonical,
        "provenance": provenance,
    }


def _run_paired_resumable(
    store,
    mode,
    boards,
    arm_configs,
    kicad_build,
    verification_mode,
    ledger_path,
    arm_runner,
    on_arm_complete,
    on_pair_complete,
    log,
):
    arm_names = [a["name"] for a in arm_configs]
    started_at = _utc_now()
    canonical_boards = []
    provenance_boards = []
    preserved_incomplete = []
    invalidated_checkpoints = []

    try:
        for binfo in boards:
            bname = binfo["board"]
            bslug = binfo["slug"]
            pair_key_spec, pair_key = build_pair_key_spec(
                bname,
                binfo["board_sha256"],
                binfo["rules_detail"],
                binfo["rules_sha256"],
                binfo["dsn_sha256"],
                arm_configs,
                kicad_build,
                verification_mode,
            )
            arm_key_by_name = {a["name"]: a["arm_key"] for a in pair_key_spec["arms"]}

            inspected = store.inspect_board(bslug, pair_key, pair_key_spec, arm_names)
            state = inspected["state"]
            invalidation_reasons = []
            resume_status = "fresh"
            reused = False

            if state == "valid":
                ckpt = inspected["checkpoint"]
                arm_records = ckpt["arms"]
                artifact_relpaths = ckpt.get("artifact_relpaths", {})
                resume_status = "resumed"
                reused = True
                if log:
                    log(f"[RESUME] {bname}: reused valid pair checkpoint {pair_key[:12]}")
            else:
                if state == "incomplete":
                    meta = store.preserve_incomplete_staging(
                        bname, bslug, arm_names, reason="interrupted_between_arms"
                    )
                    preserved_incomplete.append(meta)
                    resume_status = "rerun_after_interruption"
                    if log:
                        log(
                            f"[RERUN]  {bname}: preserved incomplete attempt {meta['attempt_id']} "
                            f"(completed={meta['completed_arms']}, missing={meta['missing_arms']}); rerunning full pair"
                        )
                elif state == "corrupt":
                    meta = store.preserve_corrupt_checkpoint(bname, bslug, inspected["pair_file"], inspected["reason"])
                    preserved_incomplete.append(meta)
                    resume_status = "rerun_after_corrupt_checkpoint"
                    if log:
                        log(f"[RERUN]  {bname}: archived corrupt checkpoint ({inspected['reason']}); rerunning full pair")
                elif state == "invalidated":
                    invalidation_reasons = inspected["reasons"]
                    inv_rec = store.archive_invalidated(
                        bname, bslug, inspected["checkpoint"], inspected["pair_file"], invalidation_reasons, pair_key
                    )
                    invalidated_checkpoints.append(inv_rec)
                    resume_status = "rerun_after_invalidation"
                    if log:
                        log(f"[RERUN]  {bname}: invalidated ({'; '.join(invalidation_reasons)}); rerunning full pair")

                attempt_id = _new_attempt_id()
                staging_dir = store.start_attempt(bname, bslug, attempt_id, pair_key, pair_key_spec, arm_names)
                arm_records = {}
                arm_artifacts = {}
                for cfg in arm_configs:
                    acfg = dict(cfg, arm_key=arm_key_by_name[cfg["name"]])
                    arm_work = os.path.join(staging_dir, "artifacts", acfg["slug"])
                    rec, arts = arm_runner(binfo, acfg, arm_work, verification_mode)
                    rec["arm"] = acfg["name"]
                    rec["arm_key"] = acfg["arm_key"]
                    store.save_arm_checkpoint(bslug, attempt_id, acfg["name"], rec)
                    arm_records[acfg["name"]] = rec
                    arm_artifacts[acfg["name"]] = arts
                    if log:
                        log(f"  [{bname}] arm {acfg['name']}: status={rec['status']} ses={(rec.get('session_sha256') or '-')[:12]}")
                    if on_arm_complete is not None:
                        on_arm_complete(bname, acfg["name"], rec)

                committed = store.commit_pair(
                    bname, bslug, attempt_id, pair_key, pair_key_spec, arm_records, arm_artifacts
                )
                artifact_relpaths = committed["artifact_relpaths"]

            canon_arms = {a: canonicalize_arm_result(arm_records[a]) for a in arm_names}
            comp = compare_pair_arms(bname, arm_names, canon_arms)
            board_canon = {
                "board": bname,
                "pair_key": pair_key,
                "key_inputs": pair_key_spec,
                "status": "complete" if comp["all_ok"] else "failed",
                "arms": canon_arms,
                "comparison": comp,
            }
            board_prov = {
                "board": bname,
                "pair_key": pair_key,
                "resume_status": resume_status,
                "reused": reused,
                "checkpoint_bypassed": False,
                "bypass_reason": None,
                "invalidation_reasons": invalidation_reasons,
                "artifact_relpaths": artifact_relpaths,
                "arms_timing": {
                    a: {
                        "wall_s": arm_records[a].get("wall_s"),
                        "cpu_s": arm_records[a].get("cpu_s"),
                        "router_seconds": arm_records[a].get("router_seconds"),
                    }
                    for a in arm_names
                },
            }
            canonical_boards.append(board_canon)
            provenance_boards.append(board_prov)
            if on_pair_complete is not None:
                on_pair_complete(bname, board_canon, board_prov)

        any_failed = any(b["status"] != "complete" for b in canonical_boards)
        ledger = _build_ledger(
            mode=mode,
            cache_policy="checkpoint_reuse",
            arm_names=arm_names,
            canonical_boards=canonical_boards,
            provenance_boards=provenance_boards,
            run_status="failed" if any_failed else "complete",
            started_at=started_at,
            preserved_incomplete=preserved_incomplete,
            invalidated_checkpoints=invalidated_checkpoints,
        )
        atomic_write_json(ledger_path, ledger)
        return ledger
    except BaseException:
        partial_ledger = _build_ledger(
            mode=mode,
            cache_policy="checkpoint_reuse",
            arm_names=arm_names,
            canonical_boards=canonical_boards,
            provenance_boards=provenance_boards,
            run_status="interrupted",
            started_at=started_at,
            preserved_incomplete=preserved_incomplete,
            invalidated_checkpoints=invalidated_checkpoints,
        )
        try:
            atomic_write_json(ledger_path, partial_ledger)
        except OSError:
            pass
        raise


def _run_timing_fresh(
    store,
    boards,
    arm_configs,
    kicad_build,
    verification_mode,
    rounds,
    ledger_path,
    arm_runner,
    log,
):
    """Timing trials ALWAYS execute fresh (never reuse checkpoints)."""
    arm_names = [a["name"] for a in arm_configs]
    started_at = _utc_now()
    run_id = _new_attempt_id()
    run_root = os.path.join(store.out_dir, "runs", f"timing_{run_id}")
    os.makedirs(run_root, exist_ok=True)

    pair_keys = {}
    pair_specs = {}
    bypassed = {}
    for binfo in boards:
        bname = binfo["board"]
        spec, pkey = build_pair_key_spec(
            bname,
            binfo["board_sha256"],
            binfo["rules_detail"],
            binfo["rules_sha256"],
            binfo["dsn_sha256"],
            arm_configs,
            kicad_build,
            verification_mode,
        )
        pair_specs[bname] = spec
        pair_keys[bname] = pkey
        bypassed[bname] = os.path.isfile(store.pair_path(binfo["slug"]))

    raw_runs = []
    last_records = {b["board"]: {} for b in boards}
    for r in range(rounds):
        arm_order = ab_bench.rotate_variants(arm_configs, r)
        board_order = list(boards) if r % 2 == 0 else list(reversed(boards))
        if log:
            log(f"=== Timing round {r + 1}/{rounds} (always fresh): arms={[a['name'] for a in arm_order]} ===")
        for binfo in board_order:
            bname = binfo["board"]
            arm_key_by_name = {a["name"]: a["arm_key"] for a in pair_specs[bname]["arms"]}
            for cfg in arm_order:
                acfg = dict(cfg, arm_key=arm_key_by_name[cfg["name"]])
                work_dir = os.path.join(run_root, f"r{r + 1}_{acfg['slug']}", binfo["slug"])
                rec, _ = arm_runner(binfo, acfg, work_dir, verification_mode)
                rec["arm"] = acfg["name"]
                rec["arm_key"] = acfg["arm_key"]
                last_records[bname][acfg["name"]] = rec
                row = {
                    "round": r + 1,
                    "board": bname,
                    "variant": acfg["name"],
                    "returncode": rec.get("returncode"),
                    "wall_s": rec.get("wall_s"),
                    "cpu_s": rec.get("cpu_s"),
                    "router_seconds": rec.get("router_seconds"),
                    "expansions": rec.get("expansions"),
                    "searches": rec.get("searches"),
                    "connections": rec.get("connections"),
                    "connections_routed": rec.get("connections_routed"),
                    "stopped_early": rec.get("stopped_early"),
                    "session_sha256": rec.get("session_sha256"),
                }
                if rec.get("status") != "ok":
                    row["error"] = rec.get("error") or rec.get("status")
                raw_runs.append(row)

    summary = ab_bench.summarize(raw_runs, arm_names, [b["board"] for b in boards])
    summary["rounds"] = rounds
    summary["runs"] = raw_runs

    canonical_boards = []
    provenance_boards = []
    for binfo in boards:
        bname = binfo["board"]
        canon_arms = {a: canonicalize_arm_result(last_records[bname][a]) for a in arm_names}
        comp = compare_pair_arms(bname, arm_names, canon_arms)
        canonical_boards.append({
            "board": bname,
            "pair_key": pair_keys[bname],
            "key_inputs": pair_specs[bname],
            "status": "complete" if comp["all_ok"] else "failed",
            "arms": canon_arms,
            "comparison": comp,
        })
        provenance_boards.append({
            "board": bname,
            "pair_key": pair_keys[bname],
            "resume_status": "always_fresh",
            "reused": False,
            "checkpoint_bypassed": bypassed[bname],
            "bypass_reason": "timing trials always execute fresh" if bypassed[bname] else None,
            "invalidation_reasons": [],
            "rounds_executed": rounds,
        })

    any_failed = bool(summary["failures"]) or any(b["status"] != "complete" for b in canonical_boards)
    ledger = _build_ledger(
        mode="timing",
        cache_policy="always_fresh",
        arm_names=arm_names,
        canonical_boards=canonical_boards,
        provenance_boards=provenance_boards,
        run_status="failed" if any_failed else "complete",
        started_at=started_at,
        preserved_incomplete=[],
        invalidated_checkpoints=[],
        timing_summary=summary,
    )
    atomic_write_json(ledger_path, ledger)
    return ledger


def _run_determinism_fresh(
    store,
    boards,
    arm_configs,
    kicad_build,
    verification_mode,
    ledger_path,
    arm_runner,
    log,
):
    """Determinism trials ALWAYS execute fresh: 2 multi-threaded runs + 1 single-threaded run per arm."""
    arm_names = [a["name"] for a in arm_configs]
    started_at = _utc_now()
    run_id = _new_attempt_id()
    run_root = os.path.join(store.out_dir, "runs", f"determinism_{run_id}")
    os.makedirs(run_root, exist_ok=True)

    canonical_boards = []
    provenance_boards = []
    det_rows = []
    det_failures = []

    for binfo in boards:
        bname = binfo["board"]
        spec, pkey = build_pair_key_spec(
            bname,
            binfo["board_sha256"],
            binfo["rules_detail"],
            binfo["rules_sha256"],
            binfo["dsn_sha256"],
            arm_configs,
            kicad_build,
            verification_mode,
        )
        arm_key_by_name = {a["name"]: a["arm_key"] for a in spec["arms"]}
        bypassed = os.path.isfile(store.pair_path(binfo["slug"]))
        canon_arms = {}
        arm_trials_out = {}

        for cfg in arm_configs:
            multi_t = max(2, cfg["worker_count"])
            trial_plan = ((f"{multi_t}t-a", multi_t), (f"{multi_t}t-b", multi_t), ("1t", 1))
            trials = {}
            for tag, tcount in trial_plan:
                trial_cfg = dict(
                    cfg,
                    arm_key=arm_key_by_name[cfg["name"]],
                    worker_count=tcount,
                    worker_count_source="cli_threads",
                )
                work_dir = os.path.join(run_root, binfo["slug"], cfg["slug"], tag)
                rec, _ = arm_runner(binfo, trial_cfg, work_dir, verification_mode)
                rec["arm"] = cfg["name"]
                rec["arm_key"] = arm_key_by_name[cfg["name"]]
                trials[tag] = rec
                if log:
                    log(f"  [DET {bname}] arm={cfg['name']} trial={tag}: status={rec['status']} ses={(rec.get('session_sha256') or '-')[:12]}")

            arm_fails = []
            for tag, rec in trials.items():
                if rec.get("status") != "ok":
                    arm_fails.append(f"{bname} ({cfg['name']}, {tag}): {rec.get('error') or rec.get('status')}")
                elif rec.get("stopped_early") is True:
                    arm_fails.append(f"{bname} ({cfg['name']}, {tag}): stopped_early=True (not reproducible)")
                elif rec.get("session_sha256") is None:
                    arm_fails.append(f"{bname} ({cfg['name']}, {tag}): missing session_sha256")
            if not arm_fails:
                tags = list(trials)
                ref = trials[tags[0]]
                for tag in tags[1:]:
                    cur = trials[tag]
                    if cur.get("session_sha256") != ref.get("session_sha256"):
                        arm_fails.append(f"{bname} ({cfg['name']}): session differs between {tags[0]} and {tag}")
                    for field in ("connections_routed", "expansions", "searches"):
                        if cur.get(field) != ref.get(field):
                            arm_fails.append(
                                f"{bname} ({cfg['name']}): {field} differs between "
                                f"{tags[0]} ({ref.get(field)}) and {tag} ({cur.get(field)})"
                            )
            det_failures.extend(arm_fails)
            first_rec = trials[trial_plan[0][0]]
            canon_arms[cfg["name"]] = canonicalize_arm_result(first_rec)
            arm_trials_out[cfg["name"]] = {
                "ok": not arm_fails,
                "failures": arm_fails,
                "trials": {
                    tag: {
                        "status": r.get("status"),
                        "session_sha256": r.get("session_sha256"),
                        "expansions": r.get("expansions"),
                        "searches": r.get("searches"),
                        "connections_routed": r.get("connections_routed"),
                        "stopped_early": r.get("stopped_early"),
                    }
                    for tag, r in trials.items()
                },
            }
            det_rows.append({
                "board": bname,
                "arm": cfg["name"],
                "ok": not arm_fails,
                "session_sha256": first_rec.get("session_sha256"),
                "expansions": first_rec.get("expansions"),
                "searches": first_rec.get("searches"),
                "connections_routed": first_rec.get("connections_routed"),
            })

        comp = compare_pair_arms(bname, arm_names, canon_arms)
        board_ok = comp["all_ok"] and all(arm_trials_out[a]["ok"] for a in arm_names)
        canonical_boards.append({
            "board": bname,
            "pair_key": pkey,
            "key_inputs": spec,
            "status": "complete" if board_ok else "failed",
            "arms": canon_arms,
            "comparison": comp,
        })
        provenance_boards.append({
            "board": bname,
            "pair_key": pkey,
            "resume_status": "always_fresh",
            "reused": False,
            "checkpoint_bypassed": bypassed,
            "bypass_reason": "determinism trials always execute fresh" if bypassed else None,
            "invalidation_reasons": [],
            "determinism_trials": arm_trials_out,
        })

    det_summary = {"ok": not det_failures, "rows": det_rows, "failures": det_failures}
    ledger = _build_ledger(
        mode="determinism",
        cache_policy="always_fresh",
        arm_names=arm_names,
        canonical_boards=canonical_boards,
        provenance_boards=provenance_boards,
        run_status="complete" if not det_failures else "failed",
        started_at=started_at,
        preserved_incomplete=[],
        invalidated_checkpoints=[],
        determinism_summary=det_summary,
    )
    atomic_write_json(ledger_path, ledger)
    return ledger


def run_paired_benchmark(
    arms,
    board_paths=(),
    out_dir=None,
    checkpoint_dir=None,
    ledger_path=None,
    mode="paired",
    rounds=None,
    threads=None,
    common_args=(),
    verify="session_only",
    keep_pours=False,
    refill=None,
    explain_unrouted=False,
    route_timeout=None,
    kicad_build=None,
    rules_json=None,
    dsn_dir=None,
    boards_dir=None,
    demos=False,
    arm_runner=None,
    exporter=None,
    exe_hasher=executable_hash,
    kicad_version_fn=detect_kicad_build,
    on_arm_complete=None,
    on_pair_complete=None,
    log=None,
):
    """Orchestrate a paired benchmark run (resumable in paired/correctness mode, always fresh in
    timing/determinism modes)."""
    if mode not in VALID_MODES:
        raise ValueError(f"unsupported mode {mode!r}; expected one of {VALID_MODES}")
    if mode in RESUMABLE_MODES and len(arms) < 2:
        raise ValueError(f"mode {mode!r} requires at least two arms")
    if mode == "timing" and len(arms) < 2:
        raise ValueError("mode 'timing' requires at least two arms")

    own_dir = out_dir is None
    work_dir = os.path.abspath(out_dir or tempfile.mkdtemp(prefix="hr-paired-"))
    eff_ledger_path = os.path.abspath(ledger_path or os.path.join(work_dir, "ledger.json"))

    # Extract any common rule floor args cleanly so board rules_sha256 includes them.
    common_non_rule = []
    common_rule_args = []
    i = 0
    common_list = list(common_args)
    while i < len(common_list):
        tok = str(common_list[i])
        flag, eq, val = tok.partition("=")
        if flag in CONTROLLED_FLAGS:
            raise ValueError(f"{flag} is controlled by paired_bench; remove it from common arguments")
        if flag in RULE_FLOOR_FLAGS:
            if eq:
                common_rule_args.extend([flag, val])
            else:
                if i + 1 >= len(common_list):
                    raise ValueError(f"{flag} requires a value")
                i += 1
                common_rule_args.extend([flag, str(common_list[i])])
        else:
            common_non_rule.append(tok)
        i += 1

    eff_explain = bool(explain_unrouted) or ("--explain-unrouted" in common_non_rule)
    ver_mode = make_verification_mode(
        verify=verify,
        keep_pours=keep_pours,
        refill=refill,
        explain_unrouted=eff_explain,
        route_timeout=route_timeout,
    )
    eff_kicad = kicad_build if kicad_build is not None else kicad_version_fn()
    arm_configs = prepare_arm_configs(
        arms, common_args=common_non_rule, default_threads=threads, exe_hasher=exe_hasher
    )
    boards = collect_board_specs(
        board_paths=board_paths,
        dsn_dir=dsn_dir,
        boards_dir=boards_dir,
        demos=demos,
        rules_json=rules_json,
        common_rule_args=common_rule_args,
        export_dir=os.path.join(work_dir, "dsns"),
        keep_pours=keep_pours,
        exporter=exporter,
    )
    store = CheckpointStore(work_dir, checkpoint_dir=checkpoint_dir)
    runner_fn = _default_arm_runner if arm_runner is None else arm_runner

    try:
        if mode in RESUMABLE_MODES:
            return _run_paired_resumable(
                store=store,
                mode=mode,
                boards=boards,
                arm_configs=arm_configs,
                kicad_build=eff_kicad,
                verification_mode=ver_mode,
                ledger_path=eff_ledger_path,
                arm_runner=runner_fn,
                on_arm_complete=on_arm_complete,
                on_pair_complete=on_pair_complete,
                log=log,
            )
        if mode == "timing":
            eff_rounds = 3 if rounds is None else rounds
            if eff_rounds < 1:
                raise ValueError("--rounds must be at least 1")
            return _run_timing_fresh(
                store=store,
                boards=boards,
                arm_configs=arm_configs,
                kicad_build=eff_kicad,
                verification_mode=ver_mode,
                rounds=eff_rounds,
                ledger_path=eff_ledger_path,
                arm_runner=runner_fn,
                log=log,
            )
        return _run_determinism_fresh(
            store=store,
            boards=boards,
            arm_configs=arm_configs,
            kicad_build=eff_kicad,
            verification_mode=ver_mode,
            ledger_path=eff_ledger_path,
            arm_runner=runner_fn,
            log=log,
        )
    finally:
        if own_dir:
            shutil.rmtree(work_dir, ignore_errors=True)


def format_ledger_summary(ledger):
    """Render a compact Markdown summary table of a paired benchmark ledger."""
    canon = ledger["canonical"]
    prov = ledger["provenance"]
    arms = canon["arms"]
    prov_by_board = {b["board"]: b for b in prov["boards"]}
    header = ["board", "source", "pair_key"] + [f"{a} (ses)" for a in arms] + ["match"]
    lines = ["| " + " | ".join(header) + " |", "|" + "---|" * len(header)]
    for b in canon["boards"]:
        p = prov_by_board.get(b["board"], {})
        cells = [b["board"], p.get("resume_status", "?"), b["pair_key"][:12]]
        for a in arms:
            ar = b["arms"][a]
            if ar["status"] != "ok":
                cells.append(f"ERR({ar['status']})")
            else:
                cells.append((ar.get("session_sha256") or "-")[:12])
        comp = b["comparison"]
        if not comp["all_ok"]:
            cells.append("FAIL")
        elif comp["counts"]["unverified"]:
            cells.append("unverified")
        else:
            cells.append("same" if comp["verified_match"] else "DIFF")
        lines.append("| " + " | ".join(cells) + " |")
    return "\n".join(lines)


def _install_sigterm_handler():
    """Translate SIGTERM into PairedRunInterrupted on POSIX so staging stays intact."""
    if os.name == "nt" or not hasattr(signal, "SIGTERM"):
        return None
    prev = signal.getsignal(signal.SIGTERM)

    def _on_sigterm(signum, frame):
        raise PairedRunInterrupted(f"received signal {signum}")

    signal.signal(signal.SIGTERM, _on_sigterm)
    return prev


def main(argv=None, arm_runner=None, exporter=None, exe_hasher=executable_hash, kicad_version_fn=detect_kicad_build):
    argv = list(sys.argv[1:] if argv is None else argv)
    common_args = []
    if "--" in argv:
        cut = argv.index("--")
        argv, common_args = argv[:cut], argv[cut + 1:]

    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument(
        "--arm", "--variant", dest="arms", action="append", default=[], metavar="NAME=PATH[::ARGS]",
        help="paired arm definition (repeatable; at least two for paired/correctness/timing modes)",
    )
    ap.add_argument(
        "--mode", choices=VALID_MODES + connectivity.CONTROL_MODES,
        help="paired/correctness (resumable), timing/determinism (fresh), noop/gold (no router)",
    )
    ap.add_argument("--rescore", metavar="REPORT", help="check saved connectivity verdicts offline")
    ap.add_argument("--out", help="output directory for artifacts, checkpoints and ledger.json")
    ap.add_argument("--checkpoint-dir", help="override checkpoint directory (default: <out>/checkpoints)")
    ap.add_argument("--ledger", "--json", dest="ledger", help="write canonical ledger JSON here")
    ap.add_argument("--rounds", type=int, default=None, help="interleaved rounds in timing mode (default 3)")
    ap.add_argument("--threads", type=int, default=None, help="worker count (--threads) for arms without one")
    ap.add_argument("--verify", choices=VERIFY_MODES, default="session_only",
                    help="verification mode: session_only (default) or drc (KiCad import + DRC)")
    ap.add_argument("--keep-pours", action="store_true", help="keep copper pours during export and DRC")
    refill_grp = ap.add_mutually_exclusive_group()
    refill_grp.add_argument("--refill", dest="refill", action="store_true", default=None,
                            help="refill copper zones before DRC")
    refill_grp.add_argument("--no-refill", dest="refill", action="store_false",
                            help="do not refill copper zones before DRC")
    ap.add_argument("--explain-unrouted", action="store_true", help="enable --explain-unrouted in router args")
    ap.add_argument("--route-timeout", type=float, default=None, help="per-arm route timeout in seconds")
    ap.add_argument("--kicad-build", help="override detected KiCad build/version string")
    ap.add_argument("--rules-json", help="JSON mapping board stem -> list of extra rule arguments")
    ap.add_argument("--dsn-dir", help="directory of pre-exported .dsn files")
    ap.add_argument("--boards", dest="boards_dir", help="directory of .kicad_pcb corpus boards")
    ap.add_argument("--demos", action="store_true", help="include KiCad bundled demo boards")
    ap.add_argument("--require-identical", action="store_true",
                    help="exit 1 if arms differ in session, expansions or routed count on any board")
    ap.add_argument("--quiet", action="store_true", help="suppress progress log lines on stderr")
    ap.add_argument("board_paths", nargs="*", metavar="BOARD", help=".kicad_pcb or .dsn board paths")
    args = ap.parse_args(argv)
    if args.mode in connectivity.CONTROL_MODES or args.rescore:
        if (args.arms or common_args or args.dsn_dir or args.require_identical
                or args.mode not in (None, *connectivity.CONTROL_MODES)):
            ap.error("self-tests do not take router arms, router modes, DSNs or router options")
        output = args.ledger
        if args.out and not output:
            os.makedirs(args.out, exist_ok=True)
            output = os.path.join(args.out, "ledger.json")
        return connectivity.run_control(args.mode, args.rescore, args.board_paths, args.boards_dir,
                                        args.demos, output, replay_pairs=_replay_pairs)
    args.mode = args.mode or "paired"

    if args.threads is not None and args.threads < 1:
        ap.error("--threads must be a positive integer")
    if args.rounds is not None and args.rounds < 1:
        ap.error("--rounds must be at least 1")
    if args.route_timeout is not None and args.route_timeout <= 0:
        ap.error("--route-timeout must be positive")

    parsed_arms = []
    for spec in args.arms:
        try:
            parsed_arms.append(ab_bench.parse_variant(spec))
        except ValueError as e:
            ap.error(str(e))
    if not parsed_arms:
        ap.error("need at least one --arm NAME=PATH[::ARGS]")
    if args.mode in ("paired", "correctness", "timing") and len(parsed_arms) < 2:
        ap.error(f"--mode {args.mode} requires at least two --arm definitions")

    prev_sig = _install_sigterm_handler()
    try:
        ledger = run_paired_benchmark(
            arms=parsed_arms,
            board_paths=args.board_paths,
            out_dir=args.out,
            checkpoint_dir=args.checkpoint_dir,
            ledger_path=args.ledger,
            mode=args.mode,
            rounds=args.rounds,
            threads=args.threads,
            common_args=common_args,
            verify=args.verify,
            keep_pours=args.keep_pours,
            refill=args.refill,
            explain_unrouted=args.explain_unrouted,
            route_timeout=args.route_timeout,
            kicad_build=args.kicad_build,
            rules_json=args.rules_json,
            dsn_dir=args.dsn_dir,
            boards_dir=args.boards_dir,
            demos=args.demos,
            arm_runner=arm_runner,
            exporter=exporter,
            exe_hasher=exe_hasher,
            kicad_version_fn=kicad_version_fn,
            log=None if args.quiet else (lambda m: print(m, file=sys.stderr, flush=True)),
        )
    except (ValueError, FileNotFoundError, RuntimeError) as e:
        print(f"paired_bench: error: {e}", file=sys.stderr)
        return 2
    except (KeyboardInterrupt, PairedRunInterrupted) as e:
        print(f"paired_bench: interrupted: {e}", file=sys.stderr)
        return 130
    finally:
        if prev_sig is not None and os.name != "nt" and hasattr(signal, "SIGTERM"):
            signal.signal(signal.SIGTERM, prev_sig)

    print(format_ledger_summary(ledger))
    prov = ledger["provenance"]
    if prov["run_status"] != "complete":
        return 1
    if args.require_identical:
        if any(b["comparison"]["differences"] for b in ledger["canonical"]["boards"]):
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
