#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""External end-to-end layout benchmark adapter for `ai-pcb-layout-boards` (Plan item 184).

This tool runs HyperRoute against a user-supplied local checkout of
`mgwalkerjr95/ai-pcb-layout-boards` without copying or modifying any file inside
that checkout. All placement, stripping, routing, zone refill, DRC, and external
judge runs execute inside an isolated scratch directory.

Tracks:
  - `place-route-pour`: run HyperRoute (`--place`, `--auto-planes`) and KiCad zone
    refill end to end on the unplaced starting kits (`buck`, `iox32`, `nvme`).
  - `route-only`: copy placed boards into scratch, strip tracks and vias while
    holding component placement fixed, route with HyperRoute, and refill zones in
    KiCad.
  - `all`: run both tracks in deterministic sorted order.
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import kicad_noswig as ns  # noqa: E402
import kicad_roundtrip as rt  # noqa: E402

SCHEMA_VERSION = 1

SUITES = (
    {"name": "buck", "stem": "buck", "aliases": ("buck",)},
    {"name": "iox32", "stem": "iox32", "aliases": ("iox32",)},
    {"name": "nvme", "stem": "nvme_bridge", "aliases": ("nvme", "nvme_bridge")},
)

_HEX40_RE = re.compile(r"^[0-9a-f]{40}$")
_COMPANION_EXTS = (".kicad_pro", ".kicad_dru", ".kicad_sch")


class AdapterError(Exception):
    """Refusal or execution error raised by the external benchmark adapter."""


def sha256_file(path):
    """Return lowercase hexadecimal SHA-256 digest of `path`."""
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            chunk = f.read(65536)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def _rel_posix(path, root):
    return os.path.relpath(os.path.abspath(path), os.path.abspath(root)).replace("\\", "/")


def _is_within(path, parent):
    try:
        common = os.path.commonpath([os.path.realpath(path), os.path.realpath(parent)])
    except ValueError:
        return False
    return common == os.path.realpath(parent)


def snapshot_tree(root):
    """Return sorted `{rel_posix: sha256}` map for all files under `root`, excluding `.git`."""
    hashes = {}
    root_abs = os.path.abspath(root)
    for dirpath, dirnames, filenames in os.walk(root_abs):
        dirnames[:] = sorted(d for d in dirnames if d != ".git")
        for filename in sorted(filenames):
            full = os.path.join(dirpath, filename)
            if os.path.isfile(full):
                hashes[_rel_posix(full, root_abs)] = sha256_file(full)
    return dict(sorted(hashes.items()))


def diff_snapshots(before, after):
    """Return sorted list of mutation records between two `snapshot_tree` dicts."""
    mutations = []
    before_keys = set(before)
    after_keys = set(after)
    for rel in sorted(after_keys - before_keys):
        mutations.append({"path": rel, "change": "added"})
    for rel in sorted(before_keys - after_keys):
        mutations.append({"path": rel, "change": "deleted"})
    for rel in sorted(before_keys & after_keys):
        if before[rel] != after[rel]:
            mutations.append({"path": rel, "change": "modified"})
    return mutations


def inspect_git_checkout(checkout_dir):
    """Inspect Git state of `checkout_dir` without modifying it."""
    probe = rt.run_hidden(
        ["git", "-C", checkout_dir, "rev-parse", "--is-inside-work-tree"],
        capture_output=True,
        text=True,
        check=False,
    )
    if probe.returncode != 0 or probe.stdout.strip().lower() != "true":
        return {
            "is_git": False,
            "commit_sha": None,
            "dirty": True,
            "dirty_files": [],
        }
    head = rt.run_hidden(
        ["git", "-C", checkout_dir, "rev-parse", "HEAD"],
        capture_output=True,
        text=True,
        check=False,
    )
    sha = head.stdout.strip().lower() if head.returncode == 0 else ""
    if not _HEX40_RE.match(sha):
        sha = None
    status = rt.run_hidden(
        ["git", "-C", checkout_dir, "status", "--porcelain", "--untracked-files=all"],
        capture_output=True,
        text=True,
        check=False,
    )
    dirty_files = sorted(line.strip() for line in (status.stdout or "").splitlines() if line.strip())
    dirty = status.returncode != 0 or bool(dirty_files) or sha is None
    return {
        "is_git": True,
        "commit_sha": sha,
        "dirty": dirty,
        "dirty_files": dirty_files,
    }


def _cmd_prefix(exe):
    """Return executable argv prefix, invoking `.py` scripts through the current interpreter."""
    if str(exe).lower().endswith(".py"):
        return [sys.executable, exe]
    return [exe]


def _find_judge_script(checkout_dir, suite_name, filename):
    """Locate a judge script in suite-local or shared documented paths."""
    candidates = [
        os.path.join(checkout_dir, suite_name, "start", "judge", filename),
        os.path.join(checkout_dir, suite_name, "judge", filename),
    ]
    if filename == "score.py":
        candidates.append(os.path.join(checkout_dir, "iox32", "start", "judge", filename))
    candidates.append(os.path.join(checkout_dir, "judge", filename))
    for path in candidates:
        if os.path.isfile(path):
            return os.path.abspath(path)
    return None


def _pick_pcb(directory, preferred_stem):
    preferred = os.path.join(directory, preferred_stem + ".kicad_pcb")
    if os.path.isfile(preferred):
        return os.path.abspath(preferred)
    if not os.path.isdir(directory):
        return None
    pcbs = sorted(f for f in os.listdir(directory) if f.endswith(".kicad_pcb"))
    if len(pcbs) == 1:
        return os.path.abspath(os.path.join(directory, pcbs[0]))
    return None


def discover_targets(checkout_dir, track, board_filter=None):
    """Discover deterministic target boards and judge scripts in `checkout_dir`."""
    tracks = ("place-route-pour", "route-only") if track == "all" else (track,)
    tokens = None
    if board_filter:
        tokens = {tok.strip().lower() for tok in board_filter.split(",") if tok.strip()}

    targets = []
    found_suites = []
    for suite in SUITES:
        sname = suite["name"]
        stem = suite["stem"]
        suite_dir = os.path.join(checkout_dir, sname)
        if not os.path.isdir(suite_dir):
            continue
        found_suites.append(sname)
        judges = {
            "referee": _find_judge_script(checkout_dir, sname, "referee.py"),
            "same_rules_drc": _find_judge_script(checkout_dir, sname, "same_rules_drc.py"),
            "score": _find_judge_script(checkout_dir, sname, "score.py"),
        }
        if "place-route-pour" in tracks:
            start_dir = os.path.join(suite_dir, "start")
            pcb = _pick_pcb(start_dir, stem)
            if pcb:
                targets.append({
                    "id": f"{sname}/start",
                    "suite": sname,
                    "stem": os.path.splitext(os.path.basename(pcb))[0],
                    "aliases": suite["aliases"],
                    "run_name": "start",
                    "track": "place-route-pour",
                    "board_path": pcb,
                    "judges": judges,
                })
        if "route-only" in tracks:
            boards_dir = os.path.join(suite_dir, "boards")
            if os.path.isdir(boards_dir):
                for entry in sorted(os.listdir(boards_dir)):
                    run_dir = os.path.join(boards_dir, entry)
                    if not os.path.isdir(run_dir):
                        continue
                    pcb = _pick_pcb(run_dir, stem)
                    if pcb:
                        targets.append({
                            "id": f"{sname}/{entry}",
                            "suite": sname,
                            "stem": os.path.splitext(os.path.basename(pcb))[0],
                            "aliases": suite["aliases"],
                            "run_name": entry,
                            "track": "route-only",
                            "board_path": pcb,
                            "judges": judges,
                        })

    if not found_suites:
        raise AdapterError("checkout has none of the expected suite folders (buck, iox32, nvme)")

    if tokens is not None:
        filtered = []
        for t in targets:
            keys = {t["id"].lower(), t["suite"].lower(), t["stem"].lower(), t["run_name"].lower()}
            keys.update(a.lower() for a in t["aliases"])
            if keys & tokens:
                filtered.append(t)
        targets = filtered

    if not targets:
        raise AdapterError("no matching boards found in checkout for the selected track and filter")

    for t in targets:
        missing = [name for name in ("referee", "same_rules_drc", "score") if not t["judges"].get(name)]
        if missing:
            raise AdapterError(
                f"suite '{t['suite']}' is missing required judge script(s): {', '.join(missing)}"
            )

    return targets


def verify_checkout(checkout_dir, track, board_filter=None, allow_unpinned=False):
    """Validate `--checkout` before running any stage and return `(git_info, targets, pre_snapshot)`."""
    if not checkout_dir or not os.path.isdir(checkout_dir):
        raise AdapterError("checkout directory does not exist")
    git_info = inspect_git_checkout(checkout_dir)
    pinned = bool(git_info["is_git"] and git_info["commit_sha"] and not git_info["dirty"])
    if not pinned and not allow_unpinned:
        if not git_info["is_git"]:
            raise AdapterError("checkout is not a Git repository (pass --allow-unpinned to override)")
        if not git_info["commit_sha"]:
            raise AdapterError("checkout has no valid 40-character HEAD commit SHA (pass --allow-unpinned to override)")
        raise AdapterError(
            f"checkout is dirty ({len(git_info['dirty_files'])} item(s); pass --allow-unpinned to override)"
        )
    targets = discover_targets(checkout_dir, track, board_filter=board_filter)
    pre_snapshot = snapshot_tree(checkout_dir)
    git_info["pinned"] = pinned
    git_info["allow_unpinned"] = bool(allow_unpinned)
    return git_info, targets, pre_snapshot


def sanitize_argv(argv, *, checkout_dir, work_dir, router_path, kicad_cli):
    """Return deterministic, user-home-free display command arguments."""
    replacements = [
        (os.path.abspath(checkout_dir), "<checkout>"),
        (os.path.realpath(checkout_dir), "<checkout>"),
        (os.path.abspath(work_dir), "<work>"),
        (os.path.realpath(work_dir), "<work>"),
        (os.path.abspath(router_path), "<router>"),
        (os.path.realpath(router_path), "<router>"),
        (sys.executable, "<python>"),
    ]
    if os.path.isabs(kicad_cli):
        replacements.append((os.path.abspath(kicad_cli), "<kicad-cli>"))
    out = []
    for tok in argv:
        text = str(tok)
        matched = False
        for prefix, tag in replacements:
            if not prefix:
                continue
            if os.path.normcase(text) == os.path.normcase(prefix):
                out.append(tag)
                matched = True
                break
            prefix_sep = prefix.rstrip("\\/") + os.sep
            if os.path.normcase(text).startswith(os.path.normcase(prefix_sep)):
                rel = text[len(prefix_sep):].replace("\\", "/")
                out.append(f"{tag}/{rel}")
                matched = True
                break
        if not matched:
            out.append(text.replace("\\", "/") if os.path.isabs(text) else text)
    return out


def detect_kicad_version(kicad_cli):
    """Return KiCad CLI version string, or None when unavailable."""
    try:
        proc = rt.run_hidden(_cmd_prefix(kicad_cli) + ["--version"], capture_output=True, text=True, check=False)
    except FileNotFoundError:
        return None
    if proc.returncode != 0:
        return None
    line = (proc.stdout or "").strip().splitlines()
    return line[0].strip() if line else None


def _run_drc_json(kicad_cli, board_path, report_path, *, severity_all=False, refill=False,
                  save_board=False, schematic_parity=False):
    cmd = _cmd_prefix(kicad_cli) + ["pcb", "drc", "--format", "json"]
    cmd.append("--severity-all" if severity_all else "--severity-error")
    if refill:
        cmd.append("--refill-zones")
    if save_board:
        cmd.append("--save-board")
    if schematic_parity:
        cmd.append("--schematic-parity")
    cmd.extend(["--output", report_path, board_path])
    if os.path.exists(report_path):
        os.remove(report_path)
    proc = rt.run_hidden(cmd, capture_output=True, text=True, check=False)
    if proc.returncode != 0 or not os.path.isfile(report_path):
        raise AdapterError(f"kicad-cli pcb drc failed ({proc.returncode}): {(proc.stderr or '').strip()[-400:]}")
    with open(report_path, encoding="utf-8") as f:
        data = json.load(f)
    violations = data.get("violations", [])
    by_type = {}
    for v in violations:
        vtype = v.get("type", "unknown")
        by_type[vtype] = by_type.get(vtype, 0) + 1
    parity_items = data.get("schematic_parity", [])
    parity_types = {}
    for item in parity_items:
        ptype = item.get("type", "unknown")
        parity_types[ptype] = parity_types.get(ptype, 0) + 1
    return {
        "cmd": cmd,
        "exit_code": proc.returncode,
        "violations": len(violations),
        "violation_types": dict(sorted(by_type.items())),
        "signatures": [rt.violation_signature(v) for v in violations],
        "unconnected": ns.open_count(data.get("unconnected_items", [])),
        "schematic_parity_count": len(parity_items),
        "schematic_parity_types": dict(sorted(parity_types.items())),
    }


def _copy_companions(src_pcb, dst_pcb, *, checkout_dir, input_hashes):
    """Copy `.kicad_pro`, `.kicad_dru`, and `.kicad_sch` companions next to `dst_pcb`."""
    src_stem = os.path.splitext(src_pcb)[0]
    dst_stem = os.path.splitext(dst_pcb)[0]
    present = {}
    for ext in _COMPANION_EXTS:
        src = src_stem + ext
        dst = dst_stem + ext
        if os.path.isfile(src):
            shutil.copyfile(src, dst)
            present[ext] = dst
            if _is_within(src, checkout_dir):
                input_hashes[_rel_posix(src, checkout_dir)] = sha256_file(src)
        else:
            present[ext] = None
    return present


def _extract_router_metrics(report_data):
    """Extract expansion count, budget, and routed connection stats from a router report."""
    if not isinstance(report_data, dict):
        return {
            "expansions": None,
            "expansion_budget": None,
            "connections": None,
            "connections_routed": None,
            "verdict": None,
        }
    rounds = report_data.get("rounds")
    if isinstance(rounds, list) and rounds:
        last = rounds[-1] if isinstance(rounds[-1], dict) else {}
        total_exp = sum(r.get("expansions", 0) for r in rounds if isinstance(r, dict) and isinstance(r.get("expansions"), int))
        return {
            "expansions": total_exp,
            "expansion_budget": report_data.get("expansion_budget"),
            "connections": last.get("connections"),
            "connections_routed": last.get("connections_routed"),
            "verdict": report_data.get("verdict"),
        }
    exp = report_data.get("expansions")
    if exp is None and isinstance(report_data.get("work"), dict):
        exp = report_data["work"].get("expansions")
    return {
        "expansions": exp,
        "expansion_budget": report_data.get("expansion_budget"),
        "connections": report_data.get("connections"),
        "connections_routed": report_data.get("connections_routed"),
        "verdict": report_data.get("verdict"),
    }


def _try_parse_json(text):
    raw = (text or "").strip()
    if not raw:
        return None
    try:
        parsed = json.loads(raw)
        if isinstance(parsed, dict):
            return parsed
    except ValueError:
        pass
    for line in reversed(raw.splitlines()):
        s = line.strip()
        if s.startswith("{") and s.endswith("}"):
            try:
                parsed = json.loads(s)
                if isinstance(parsed, dict):
                    return parsed
            except ValueError:
                continue
    return None


def _extract_int_match(text, patterns):
    for pat in patterns:
        m = re.search(pat, text, flags=re.IGNORECASE)
        if m:
            return int(m.group(1))
    return None


def _extract_float_match(text, patterns):
    for pat in patterns:
        m = re.search(pat, text, flags=re.IGNORECASE)
        if m:
            return float(m.group(1))
    return None


_SAME_RULES_FILTERED_KEYS = ("filtered_violations", "violations")
_SAME_RULES_UNCONNECTED_KEYS = ("unconnected", "open_connections", "unconnected_count", "unconnected_items")

_TEXT_COUNT_RE = re.compile(
    r"(?<![A-Za-z0-9_-])"
    r"(?P<key>"
    r"(?:raw|unfiltered|total)(?:[_\s-]+drc)?[_\s-]+violations?"
    r"|(?:excluded|ignored|waived)(?:[_\s-]+drc)?[_\s-]+violations?"
    r"|excluded[_\s-]+(?:count|categories)"
    r"|filtered(?:[_\s-]+drc)?[_\s-]+violations?"
    r"|open[_\s-]+connections?"
    r"|unconnected(?:[_\s-]+(?:items?|count|connections?))?"
    r"|violations?"
    r")"
    r"[ \t]*[:=][ \t]*"
    r"(?P<val>[^\s,;|]+)?",
    flags=re.IGNORECASE,
)

_TEXT_EXCLUDED_CATS_RE = re.compile(
    r"(?<![A-Za-z0-9_-])excluded[_\s-]+categories[ \t]*[:=][ \t]*(?P<cats>[^\r\n;]+)",
    flags=re.IGNORECASE,
)

_TEXT_NEG_INT_RE = re.compile(r"^-\d+$")
_TEXT_NONNEG_INT_RE = re.compile(r"^\d+$")
_TEXT_FLOAT_RE = re.compile(r"^[+-]?(?:\d+\.\d*|\.\d+|\d+(?:\.\d*)?[eE][+-]?\d+)$")


def _is_strict_int(value):
    return isinstance(value, int) and not isinstance(value, bool)


def _is_strict_zero(value):
    return _is_strict_int(value) and value == 0


def _validate_json_count(value, label):
    """Validate a JSON count field as a strict non-negative integer."""
    if isinstance(value, bool):
        return None, f"{label} is a boolean ({value!r}), expected a non-negative integer"
    if isinstance(value, float):
        return None, f"{label} is fractional/float ({value!r}), expected a non-negative integer"
    if not isinstance(value, int):
        return None, f"{label} is malformed ({type(value).__name__}), expected a non-negative integer"
    if value < 0:
        return None, f"{label} is negative ({value}), expected a non-negative integer"
    return value, None


def _parse_text_count(token, label):
    """Parse a text count token as a strict non-negative integer."""
    if token is None or not token.strip():
        return None, f"{label} is malformed (missing value), expected a non-negative integer"
    tok = token.strip()
    if tok.lower() in ("true", "false"):
        return None, f"{label} is a boolean ({tok!r}), expected a non-negative integer"
    if _TEXT_NEG_INT_RE.fullmatch(tok):
        return None, f"{label} is negative ({tok}), expected a non-negative integer"
    if _TEXT_FLOAT_RE.fullmatch(tok):
        return None, f"{label} is fractional/float ({tok!r}), expected a non-negative integer"
    if _TEXT_NONNEG_INT_RE.fullmatch(tok):
        return int(tok), None
    return None, f"{label} is malformed ({tok!r}), expected a non-negative integer"


def _reject_json_constant(token):
    raise ValueError(f"non-standard JSON constant: {token}")


def _loads_strict_json(text):
    """Parse JSON while rejecting NaN/Infinity constants and recording duplicate keys."""
    duplicates = []

    def _pairs_hook(pairs):
        obj = {}
        for k, v in pairs:
            if k in obj:
                duplicates.append((k, obj[k], v))
            obj[k] = v
        return obj

    parsed = json.loads(
        text,
        object_pairs_hook=_pairs_hook,
        parse_constant=_reject_json_constant,
    )
    return parsed, duplicates


def _format_duplicate_json_keys(duplicates):
    parts = []
    for k, old, new in duplicates:
        if old != new or type(old) is not type(new):
            parts.append(f"conflicting duplicate JSON key '{k}' ({old!r} vs {new!r})")
        else:
            parts.append(f"duplicate JSON key '{k}' ({old!r})")
    return "; ".join(parts)


_BRACKET_LOG_PREFIX_RE = re.compile(r"^\[[A-Za-z0-9_.-]+\](?:\s|$)")


def _extract_same_rules_json(text):
    """Extract a single JSON object from `text` if JSON syntax is present.

    Returns `(parsed_dict, residual_text, error_reason)`.
    """
    raw = (text or "").strip()
    if not raw:
        return None, "", None

    try:
        parsed, duplicates = _loads_strict_json(raw)
    except ValueError as exc:
        whole_err = str(exc)
    else:
        if duplicates:
            return None, "", _format_duplicate_json_keys(duplicates)
        if not isinstance(parsed, dict):
            return None, "", f"malformed JSON report: expected object, got {type(parsed).__name__}"
        return parsed, "", None

    objects = []
    residual_lines = []
    json_line_errors = []
    for line in raw.splitlines():
        stripped = line.strip()
        if stripped.startswith("{"):
            try:
                parsed, duplicates = _loads_strict_json(stripped)
            except ValueError as exc:
                json_line_errors.append(str(exc))
                continue
            if duplicates:
                return None, "", _format_duplicate_json_keys(duplicates)
            objects.append(parsed)
        else:
            residual_lines.append(line)

    if len(objects) > 1:
        return None, "", f"conflicting JSON report: found {len(objects)} JSON objects in output"
    if json_line_errors:
        return None, "", f"malformed JSON report: {json_line_errors[0]}"
    if len(objects) == 1:
        return objects[0], "\n".join(residual_lines), None
    if raw.startswith("[") and not _BRACKET_LOG_PREFIX_RE.match(raw):
        return None, "", f"malformed JSON report: {whole_err}"
    return None, text or "", None


def _has_bare_violation_qualifier(text, start_pos):
    """Return True if a bare `violations` key is preceded by an unseparated qualifier word on the same line."""
    line_start = text.rfind("\n", 0, start_pos) + 1
    prefix = text[line_start:start_pos].rstrip()
    if not prefix:
        return False
    return prefix[-1] not in ",;|:([{"


def _classify_text_key(raw_key):
    norm = re.sub(r"[\s-]+", "_", raw_key.strip().lower())
    if norm == "excluded_categories":
        return "excluded_categories"
    if norm.startswith(("raw_", "unfiltered_", "total_")):
        return "raw_violations"
    if norm.startswith(("excluded_", "ignored_", "waived_")):
        return "excluded_violations"
    if norm.startswith("filtered_"):
        return "filtered_violations"
    if norm.startswith(("unconnected", "open_connection")):
        return "unconnected"
    return "bare_violations"


def _scan_text_same_rules(text):
    """Scan plain-text `same_rules_drc` output into separate raw, excluded, filtered, and open counts."""
    buckets = {
        "filtered_violations": [],
        "unconnected": [],
        "raw_violations": [],
        "excluded_violations": [],
    }
    errors = []
    for m in _TEXT_COUNT_RE.finditer(text or ""):
        kind = _classify_text_key(m.group("key"))
        if kind == "excluded_categories":
            continue
        if kind == "bare_violations":
            if _has_bare_violation_qualifier(text, m.start()):
                continue
            kind = "filtered_violations"
        val, err = _parse_text_count(m.group("val"), kind)
        if err is not None:
            errors.append(err)
        else:
            buckets[kind].append(val)

    resolved = {}
    for field, values in buckets.items():
        if not values:
            resolved[field] = None
        else:
            unique = sorted(set(values))
            if len(unique) > 1:
                errors.append(f"conflicting {field} counts: {' vs '.join(str(v) for v in unique)}")
                resolved[field] = None
            else:
                resolved[field] = unique[0]

    excluded_cats = []
    for cm in _TEXT_EXCLUDED_CATS_RE.finditer(text or ""):
        for item in cm.group("cats").split(","):
            tok = item.strip()
            if tok and tok.lower() != "none":
                excluded_cats.append(tok)
    resolved["excluded_categories"] = sorted(set(excluded_cats))
    resolved["errors"] = errors
    return resolved


def _resolve_json_count_group(data, keys, label, *, list_ignored_if_other_present=()):
    """Validate all present JSON keys in a synonym group and reject conflicts or invalid types."""
    present_keys = [k for k in keys if k in data]
    other_present = any(k not in list_ignored_if_other_present for k in present_keys)
    found = []
    errors = []
    for key in present_keys:
        raw_val = data[key]
        if key in list_ignored_if_other_present and other_present and isinstance(raw_val, list):
            continue
        val, err = _validate_json_count(raw_val, key)
        if err is not None:
            errors.append(err)
        else:
            found.append((key, val))
    if errors:
        return None, errors
    if not found:
        return None, []
    distinct_vals = sorted({v for _, v in found})
    if len(distinct_vals) > 1:
        detail = ", ".join(f"{k}={v}" for k, v in found)
        return None, [f"conflicting {label} counts ({detail})"]
    return distinct_vals[0], []


def _format_excluded_categories(value):
    if isinstance(value, list) and all(isinstance(x, str) for x in value):
        return sorted(value)
    return value


def assess_same_rules_drc(exit_code, stdout, stderr=""):
    """Parse and assess `same_rules_drc.py` output without conflating raw, excluded, and filtered counts.

    A run passes only when `exit_code == 0` and the report yields explicit integer `0`
    counts for both `filtered_violations` and `unconnected` (open connections), with no
    malformed, partial, raw-only, conflicting, negative, fractional, or Boolean values.
    """
    raw_stdout = stdout if isinstance(stdout, str) else ("" if stdout is None else str(stdout))
    raw_stderr = stderr if isinstance(stderr, str) else ("" if stderr is None else str(stderr))
    exit_ok = _is_strict_zero(exit_code)

    out_obj, out_residual, out_json_err = _extract_same_rules_json(raw_stdout)
    err_obj, err_residual, err_json_err = _extract_same_rules_json(raw_stderr)

    filtered_count = None
    raw_count = None
    excluded_count = None
    excluded_cats = []
    unconn = None
    drc_parsed = None
    errors = []

    if not raw_stdout.strip() and not raw_stderr.strip():
        report_format = "empty"
        errors.append("empty same_rules_drc output")
    elif out_obj is not None and err_obj is not None:
        report_format = "malformed"
        errors.append("conflicting JSON report: found JSON objects in both stdout and stderr")
    elif out_json_err is not None or err_json_err is not None:
        report_format = "malformed"
        if out_json_err is not None:
            errors.append(out_json_err)
        if err_json_err is not None:
            errors.append(err_json_err)
    elif out_obj is not None or err_obj is not None:
        report_format = "json"
        drc_parsed = out_obj if out_obj is not None else err_obj
        filtered_count, f_errs = _resolve_json_count_group(
            drc_parsed, _SAME_RULES_FILTERED_KEYS, "filtered_violations",
            list_ignored_if_other_present=("violations",),
        )
        unconn, u_errs = _resolve_json_count_group(
            drc_parsed, _SAME_RULES_UNCONNECTED_KEYS, "unconnected",
            list_ignored_if_other_present=("unconnected_items",),
        )
        errors.extend(f_errs)
        errors.extend(u_errs)
        if "raw_violations" in drc_parsed:
            raw_count, r_err = _validate_json_count(drc_parsed["raw_violations"], "raw_violations")
            if r_err is not None:
                errors.append(r_err)
        if "excluded_violations" in drc_parsed:
            excluded_count, e_err = _validate_json_count(
                drc_parsed["excluded_violations"], "excluded_violations"
            )
            if e_err is not None:
                errors.append(e_err)
        excluded_cats = _format_excluded_categories(
            drc_parsed.get("excluded_categories", drc_parsed.get("excluded", []))
        )

        residual_text = "\n".join(s for s in (out_residual, err_residual) if s and s.strip())
        if residual_text:
            extra = _scan_text_same_rules(residual_text)
            errors.extend(extra["errors"])
            for field, json_val in (
                ("filtered_violations", filtered_count),
                ("unconnected", unconn),
                ("raw_violations", raw_count),
                ("excluded_violations", excluded_count),
            ):
                text_val = extra[field]
                if text_val is not None and json_val is not None and text_val != json_val:
                    errors.append(
                        f"conflicting {field} between JSON ({json_val}) and text ({text_val})"
                    )
    else:
        report_format = "text"
        combined = raw_stdout + "\n" + raw_stderr
        scanned = _scan_text_same_rules(combined)
        filtered_count = scanned["filtered_violations"]
        unconn = scanned["unconnected"]
        raw_count = scanned["raw_violations"]
        excluded_count = scanned["excluded_violations"]
        excluded_cats = scanned["excluded_categories"]
        errors.extend(scanned["errors"])

    if (
        raw_count is not None
        and filtered_count is not None
        and filtered_count > raw_count
    ):
        errors.append(
            f"conflicting counts: filtered_violations ({filtered_count}) exceeds raw_violations ({raw_count})"
        )

    if not errors and (filtered_count is None or unconn is None):
        missing = []
        if filtered_count is None:
            missing.append("filtered_violations")
        if unconn is None:
            missing.append("unconnected")
        missing_text = " and ".join(missing)
        if filtered_count is None and raw_count is not None:
            errors.append(
                f"raw-only report: raw_violations={raw_count} present, but {missing_text} count missing"
            )
        elif filtered_count is None and unconn is None and excluded_count is None and report_format == "text":
            errors.append(f"malformed report: missing {missing_text} counts")
        else:
            errors.append(f"partial report: missing {missing_text} count")

    assessed = (
        not errors
        and _is_strict_int(filtered_count)
        and _is_strict_int(unconn)
        and filtered_count >= 0
        and unconn >= 0
    )

    reason_parts = []
    if not exit_ok:
        reason_parts.append(f"same_rules_drc exited with non-zero code {exit_code!r}")
    if not assessed:
        reason_parts.extend(errors)
    else:
        count_failures = []
        if filtered_count != 0:
            count_failures.append(f"filtered_violations={filtered_count}")
        if unconn != 0:
            count_failures.append(f"unconnected={unconn}")
        if count_failures:
            reason_parts.append(f"{', '.join(count_failures)} (expected 0)")

    passed = exit_ok and assessed and _is_strict_zero(filtered_count) and _is_strict_zero(unconn)
    if passed:
        status = "passed"
        reason = None
    elif not assessed:
        status = "unassessed"
        reason = "; ".join(reason_parts)
    else:
        status = "failed"
        reason = "; ".join(reason_parts)

    return {
        "exit_code": exit_code,
        "passed": passed,
        "assessed": assessed,
        "status": status,
        "reason": reason,
        "report_format": report_format,
        "filtered_violations": filtered_count,
        "raw_violations": raw_count,
        "excluded_violations": excluded_count,
        "excluded_categories": excluded_cats,
        "unconnected": unconn,
        "parsed": drc_parsed,
        "raw_stdout": raw_stdout,
        "raw_stderr": raw_stderr,
        "stdout_tail": raw_stdout.strip()[-1000:],
        "stderr_tail": raw_stderr.strip()[-1000:],
    }


def summarize_runs(runs):
    """Build the batch summary, keeping referee, same_rules_drc, and new KiCad DRC strictly independent."""
    referee_passed = sum(1 for r in runs if r["judges"]["referee"].get("passed") is True)
    zero_new_drc = sum(
        1 for r in runs
        if _is_strict_zero(r["drc"]["new_violations_by_identity"].get("count"))
    )
    same_rules_passed = 0
    same_rules_failed = 0
    same_rules_unassessed = 0
    for r in runs:
        sr = r["judges"]["same_rules_drc"]
        assessed = sr.get("assessed") is True
        passed = (
            sr.get("passed") is True
            and assessed
            and _is_strict_zero(sr.get("exit_code"))
            and _is_strict_zero(sr.get("filtered_violations"))
            and _is_strict_zero(sr.get("unconnected"))
        )
        if passed:
            same_rules_passed += 1
        elif not assessed:
            same_rules_unassessed += 1
        else:
            same_rules_failed += 1
    return {
        "total_runs": len(runs),
        "referee_passed": referee_passed,
        "same_rules_passed": same_rules_passed,
        "same_rules_failed": same_rules_failed,
        "same_rules_unassessed": same_rules_unassessed,
        "zero_new_drc": zero_new_drc,
        "all_passed": (
            len(runs) > 0
            and referee_passed == len(runs)
            and same_rules_passed == len(runs)
            and same_rules_unassessed == 0
            and zero_new_drc == len(runs)
        ),
    }


def _run_external_judges(target, routed_pcb, scratch_dir, *, checkout_dir, work_dir, router_path, kicad_cli,
                         input_hashes, stage_commands):
    """Invoke `referee.py --finished`, `same_rules_drc.py`, and `score.py` on `routed_pcb`."""
    results = {}

    # 1. referee.py --finished
    ref_script = target["judges"]["referee"]
    input_hashes[_rel_posix(ref_script, checkout_dir)] = sha256_file(ref_script)
    ref_cmd = [sys.executable, ref_script, "--finished", routed_pcb]
    ref_proc = rt.run_hidden(ref_cmd, cwd=scratch_dir, capture_output=True, text=True, check=False)
    stage_commands.append({
        "stage": "judge_referee",
        "argv": sanitize_argv(ref_cmd, checkout_dir=checkout_dir, work_dir=work_dir,
                              router_path=router_path, kicad_cli=kicad_cli),
        "exit_code": ref_proc.returncode,
    })
    results["referee"] = {
        "script": _rel_posix(ref_script, checkout_dir),
        "exit_code": ref_proc.returncode,
        "passed": ref_proc.returncode == 0,
        "parsed": _try_parse_json(ref_proc.stdout),
        "stdout_tail": (ref_proc.stdout or "").strip()[-1000:],
        "stderr_tail": (ref_proc.stderr or "").strip()[-1000:],
    }

    # 2. same_rules_drc.py
    drc_script = target["judges"]["same_rules_drc"]
    input_hashes[_rel_posix(drc_script, checkout_dir)] = sha256_file(drc_script)
    rules_json = os.path.join(os.path.dirname(drc_script), "test_rules.json")
    if os.path.isfile(rules_json):
        input_hashes[_rel_posix(rules_json, checkout_dir)] = sha256_file(rules_json)
    drc_cmd = [sys.executable, drc_script, routed_pcb]
    drc_proc = rt.run_hidden(drc_cmd, cwd=scratch_dir, capture_output=True, text=True, check=False)
    stage_commands.append({
        "stage": "judge_same_rules_drc",
        "argv": sanitize_argv(drc_cmd, checkout_dir=checkout_dir, work_dir=work_dir,
                              router_path=router_path, kicad_cli=kicad_cli),
        "exit_code": drc_proc.returncode,
    })
    drc_assessment = assess_same_rules_drc(drc_proc.returncode, drc_proc.stdout, drc_proc.stderr)
    results["same_rules_drc"] = {
        "script": _rel_posix(drc_script, checkout_dir),
        **drc_assessment,
    }

    # 3. score.py
    score_script = target["judges"]["score"]
    input_hashes[_rel_posix(score_script, checkout_dir)] = sha256_file(score_script)
    score_cmd = [sys.executable, score_script, routed_pcb]
    score_proc = rt.run_hidden(score_cmd, cwd=scratch_dir, capture_output=True, text=True, check=False)
    stage_commands.append({
        "stage": "judge_score",
        "argv": sanitize_argv(score_cmd, checkout_dir=checkout_dir, work_dir=work_dir,
                              router_path=router_path, kicad_cli=kicad_cli),
        "exit_code": score_proc.returncode,
    })
    score_parsed = _try_parse_json(score_proc.stdout)
    score_text = (score_proc.stdout or "") + "\n" + (score_proc.stderr or "")
    if score_parsed is not None:
        score_track_mm = score_parsed.get("track_mm", score_parsed.get("total_length_mm"))
        score_vias = score_parsed.get("vias")
    else:
        score_track_mm = _extract_float_match(score_text, [
            r"(?:total[_\s]+)?(?:track[_\s]+)?length\s*[:=]\s*([0-9]+(?:\.[0-9]+)?)\s*mm",
            r"([0-9]+(?:\.[0-9]+)?)\s*mm",
        ])
        score_vias = _extract_int_match(score_text, [r"vias?\s*[:=]\s*(\d+)"])
    results["score"] = {
        "script": _rel_posix(score_script, checkout_dir),
        "exit_code": score_proc.returncode,
        "passed": score_proc.returncode == 0,
        "track_mm": score_track_mm,
        "vias": score_vias,
        "parsed": score_parsed,
        "stdout_tail": (score_proc.stdout or "").strip()[-1000:],
        "stderr_tail": (score_proc.stderr or "").strip()[-1000:],
    }
    return results


def _run_single_target(target, *, checkout_dir, work_dir, router_path, kicad_cli, threads, input_hashes):
    """Execute one target board strictly inside `work_dir`."""
    stage_commands = []
    safe_run = re.sub(r"[^A-Za-z0-9_.-]+", "_", target["run_name"])
    scratch_dir = os.path.join(work_dir, target["track"], target["suite"], safe_run)
    in_dir = os.path.join(scratch_dir, "in")
    out_dir = os.path.join(scratch_dir, "out")
    os.makedirs(in_dir, exist_ok=True)
    os.makedirs(out_dir, exist_ok=True)

    src_pcb = target["board_path"]
    input_board_sha = sha256_file(src_pcb)
    input_hashes[_rel_posix(src_pcb, checkout_dir)] = input_board_sha

    stem = target["stem"]
    staged_pcb = os.path.join(in_dir, f"{stem}.kicad_pcb")
    shutil.copyfile(src_pcb, staged_pcb)
    companions = _copy_companions(src_pcb, staged_pcb, checkout_dir=checkout_dir, input_hashes=input_hashes)

    # Record start-kit design.json hash if present in the source folder.
    design_json = os.path.join(os.path.dirname(src_pcb), "design.json")
    if os.path.isfile(design_json):
        input_hashes[_rel_posix(design_json, checkout_dir)] = sha256_file(design_json)

    routed_pcb = os.path.join(out_dir, f"{stem}.kicad_pcb")
    route_report_path = os.path.join(scratch_dir, f"{stem}.route.json")
    stripped_input_copper = None

    if target["track"] == "place-route-pour":
        baseline_drc = _run_drc_json(
            kicad_cli,
            staged_pcb,
            os.path.join(scratch_dir, f"{stem}.baseline.drc.json"),
            severity_all=False,
            refill=False,
        )
        stage_commands.append({
            "stage": "baseline_drc",
            "argv": sanitize_argv(baseline_drc["cmd"], checkout_dir=checkout_dir, work_dir=work_dir,
                                  router_path=router_path, kicad_cli=kicad_cli),
            "exit_code": baseline_drc["exit_code"],
        })

        router_cmd = _cmd_prefix(router_path) + [
            "--pcb-in", staged_pcb,
            "--place", "missing",
            "--auto-planes",
            "--pcb-out", routed_pcb,
            "--report", route_report_path,
        ]
        if threads is not None:
            router_cmd.extend(["--threads", str(threads)])
        rproc = rt.run_hidden(router_cmd, cwd=scratch_dir, capture_output=True, text=True, check=False)
        stage_commands.append({
            "stage": "place_route_pour",
            "argv": sanitize_argv(router_cmd, checkout_dir=checkout_dir, work_dir=work_dir,
                                  router_path=router_path, kicad_cli=kicad_cli),
            "exit_code": rproc.returncode,
        })
        if not os.path.isfile(routed_pcb):
            raise AdapterError(
                f"router did not write '{os.path.basename(routed_pcb)}' "
                f"(exit {rproc.returncode}): {(rproc.stderr or '').strip()[-300:]}"
            )
        _copy_companions(staged_pcb, routed_pcb, checkout_dir=checkout_dir, input_hashes=input_hashes)
    else:
        # route-only: strip tracks and vias while holding component placement fixed.
        stripped_input_copper = ns.copper_stats(staged_pcb)
        with open(staged_pcb, encoding="utf-8") as f:
            raw_text = f.read()
        stripped_text, pour_nets = ns.strip_pcb_text(raw_text, keep_pours=True, keep_tracks=False,
                                                     board_path=staged_pcb)
        stripped_pcb = os.path.join(scratch_dir, f"{stem}.stripped.kicad_pcb")
        with open(stripped_pcb, "w", encoding="utf-8", newline="\n") as f:
            f.write(stripped_text)
        _copy_companions(staged_pcb, stripped_pcb, checkout_dir=checkout_dir, input_hashes=input_hashes)

        dsn_path = os.path.join(scratch_dir, f"{stem}.dsn")
        dsn_text = ns.export_dsn_text(stripped_text, f"{stem}.dsn", board_path=stripped_pcb,
                                      keep_pours=bool(pour_nets), keep_tracks=False)
        with open(dsn_path, "w", encoding="utf-8", newline="\n") as f:
            f.write(dsn_text)

        baseline_drc = _run_drc_json(
            kicad_cli,
            stripped_pcb,
            os.path.join(scratch_dir, f"{stem}.baseline.drc.json"),
            severity_all=False,
            refill=bool(pour_nets),
        )
        stage_commands.append({
            "stage": "baseline_drc",
            "argv": sanitize_argv(baseline_drc["cmd"], checkout_dir=checkout_dir, work_dir=work_dir,
                                  router_path=router_path, kicad_cli=kicad_cli),
            "exit_code": baseline_drc["exit_code"],
        })

        ses_path = os.path.join(scratch_dir, f"{stem}.ses")
        rules_args = rt.project_rules(stripped_pcb)
        skip_args = [arg for net in pour_nets for arg in ("--skip-net", net)]
        router_cmd = _cmd_prefix(router_path) + [
            "--input", dsn_path,
            "--output", ses_path,
            "--report", route_report_path,
        ] + rules_args + skip_args
        if threads is not None:
            router_cmd.extend(["--threads", str(threads)])
        rproc = rt.run_hidden(router_cmd, cwd=scratch_dir, capture_output=True, text=True, check=False)
        stage_commands.append({
            "stage": "route_only",
            "argv": sanitize_argv(router_cmd, checkout_dir=checkout_dir, work_dir=work_dir,
                                  router_path=router_path, kicad_cli=kicad_cli),
            "exit_code": rproc.returncode,
        })
        if not os.path.isfile(ses_path):
            raise AdapterError(
                f"router did not write '{os.path.basename(ses_path)}' "
                f"(exit {rproc.returncode}): {(rproc.stderr or '').strip()[-300:]}"
            )
        with open(ses_path, encoding="utf-8") as f:
            ses_text = f.read()
        routed_text = ns.import_ses_text(stripped_text, ses_text, board_path=stripped_pcb)
        with open(routed_pcb, "w", encoding="utf-8", newline="\n") as f:
            f.write(routed_text)
        _copy_companions(stripped_pcb, routed_pcb, checkout_dir=checkout_dir, input_hashes=input_hashes)

    # Refill zones in KiCad and collect severity-error DRC for new-DRC-by-identity.
    routed_err_drc = _run_drc_json(
        kicad_cli,
        routed_pcb,
        os.path.join(scratch_dir, f"{stem}.routed.drc.json"),
        severity_all=False,
        refill=True,
        save_board=True,
    )
    stage_commands.append({
        "stage": "refill_and_drc",
        "argv": sanitize_argv(routed_err_drc["cmd"], checkout_dir=checkout_dir, work_dir=work_dir,
                              router_path=router_path, kicad_cli=kicad_cli),
        "exit_code": routed_err_drc["exit_code"],
    })

    # Collect raw all-severity KiCad DRC categories alongside the external judge's filtered count.
    raw_all_drc = _run_drc_json(
        kicad_cli,
        routed_pcb,
        os.path.join(scratch_dir, f"{stem}.raw_all.drc.json"),
        severity_all=True,
        refill=False,
    )
    stage_commands.append({
        "stage": "raw_all_drc",
        "argv": sanitize_argv(raw_all_drc["cmd"], checkout_dir=checkout_dir, work_dir=work_dir,
                              router_path=router_path, kicad_cli=kicad_cli),
        "exit_code": raw_all_drc["exit_code"],
    })

    # Run --schematic-parity when a companion .kicad_sch is present.
    has_sch = companions.get(".kicad_sch") is not None
    if has_sch:
        parity_drc = _run_drc_json(
            kicad_cli,
            routed_pcb,
            os.path.join(scratch_dir, f"{stem}.parity.drc.json"),
            severity_all=True,
            refill=False,
            schematic_parity=True,
        )
        stage_commands.append({
            "stage": "schematic_parity_drc",
            "argv": sanitize_argv(parity_drc["cmd"], checkout_dir=checkout_dir, work_dir=work_dir,
                                  router_path=router_path, kicad_cli=kicad_cli),
            "exit_code": parity_drc["exit_code"],
        })
        schematic_parity = {
            "present": True,
            "ran": True,
            "exit_code": parity_drc["exit_code"],
            "schematic_parity_count": parity_drc["schematic_parity_count"],
            "schematic_parity_types": parity_drc["schematic_parity_types"],
            "violations": parity_drc["violations"],
            "unconnected": parity_drc["unconnected"],
        }
    else:
        schematic_parity = {
            "present": False,
            "ran": False,
            "exit_code": None,
            "schematic_parity_count": None,
            "schematic_parity_types": {},
            "violations": None,
            "unconnected": None,
        }

    # External upstream judges on the refilled scratch board.
    judges = _run_external_judges(
        target,
        routed_pcb,
        scratch_dir,
        checkout_dir=checkout_dir,
        work_dir=work_dir,
        router_path=router_path,
        kicad_cli=kicad_cli,
        input_hashes=input_hashes,
        stage_commands=stage_commands,
    )

    router_report = None
    if os.path.isfile(route_report_path):
        with open(route_report_path, encoding="utf-8") as f:
            router_report = json.load(f)
    router_metrics = _extract_router_metrics(router_report)
    new_v = rt.new_violations(routed_err_drc, baseline_drc)
    copper = ns.copper_stats(routed_pcb)
    output_board_sha = sha256_file(routed_pcb)

    return {
        "id": target["id"],
        "suite": target["suite"],
        "track": target["track"],
        "run_name": target["run_name"],
        "stem": stem,
        "input_board_sha256": input_board_sha,
        "output_board_sha256": output_board_sha,
        "stage_commands": stage_commands,
        "router": {
            "exit_code": rproc.returncode,
            **router_metrics,
            "report": router_report,
        },
        "stripped_input_copper": stripped_input_copper,
        "copper": copper,
        "drc": {
            "baseline": {
                "violations": baseline_drc["violations"],
                "violation_types": baseline_drc["violation_types"],
                "unconnected": baseline_drc["unconnected"],
            },
            "routed_errors": {
                "violations": routed_err_drc["violations"],
                "violation_types": routed_err_drc["violation_types"],
                "unconnected": routed_err_drc["unconnected"],
            },
            "new_violations_by_identity": {
                "count": len(new_v),
                "signatures": new_v,
            },
            "raw_all_severities": {
                "violations": raw_all_drc["violations"],
                "violation_types": raw_all_drc["violation_types"],
                "unconnected": raw_all_drc["unconnected"],
            },
            "schematic_parity": schematic_parity,
        },
        "judges": judges,
        "comparison_summary": {
            "vias": copper["vias"],
            "track_mm": copper["track_mm"],
            "score_vias": judges["score"]["vias"],
            "score_track_mm": judges["score"]["track_mm"],
            "referee_passed": judges["referee"]["passed"],
            "same_rules_passed": judges["same_rules_drc"]["passed"],
            "same_rules_assessed": judges["same_rules_drc"]["assessed"],
            "same_rules_reason": judges["same_rules_drc"]["reason"],
            "new_drc_violations": len(new_v),
            "raw_drc_violations": raw_all_drc["violations"],
            "filtered_drc_violations": judges["same_rules_drc"]["filtered_violations"],
            "unconnected": judges["same_rules_drc"]["unconnected"],
            "schematic_parity_issues": schematic_parity["schematic_parity_count"],
        },
    }


def run_benchmark(*, checkout_dir, track="all", router_path=None, work_dir=None, board_filter=None,
                  threads=None, allow_unpinned=False, kicad_cli="kicad-cli", out_path=None):
    """Run the external `ai-pcb-layout-boards` benchmark adapter and return a deterministic dict."""
    checkout_abs = os.path.abspath(checkout_dir)
    if work_dir is not None and _is_within(work_dir, checkout_abs):
        raise AdapterError("--work-dir must be outside --checkout")
    if out_path is not None and _is_within(out_path, checkout_abs):
        raise AdapterError("--out must be outside --checkout")

    git_info, targets, pre_snapshot = verify_checkout(
        checkout_abs, track, board_filter=board_filter, allow_unpinned=allow_unpinned
    )

    router = router_path or rt.find_router(HERE)
    if not router or not os.path.isfile(router):
        raise AdapterError("router binary not found (pass --router PATH)")
    router_abs = os.path.abspath(router)

    kicad_version = detect_kicad_version(kicad_cli)
    if not kicad_version:
        raise AdapterError(f"kicad-cli is not available ({kicad_cli})")

    input_hashes = {}
    runs = []
    if work_dir is not None:
        os.makedirs(work_dir, exist_ok=True)
        work_abs = os.path.abspath(work_dir)
        for target in targets:
            runs.append(_run_single_target(
                target,
                checkout_dir=checkout_abs,
                work_dir=work_abs,
                router_path=router_abs,
                kicad_cli=kicad_cli,
                threads=threads,
                input_hashes=input_hashes,
            ))
    else:
        with tempfile.TemporaryDirectory(prefix="hr-ai-layout-bench-") as tmp_dir:
            work_abs = os.path.abspath(tmp_dir)
            for target in targets:
                runs.append(_run_single_target(
                    target,
                    checkout_dir=checkout_abs,
                    work_dir=work_abs,
                    router_path=router_abs,
                    kicad_cli=kicad_cli,
                    threads=threads,
                    input_hashes=input_hashes,
                ))

    post_snapshot = snapshot_tree(checkout_abs)
    mutations = diff_snapshots(pre_snapshot, post_snapshot)
    if mutations:
        raise AdapterError(f"checkout was mutated during benchmark run: {mutations[0]['path']} ({mutations[0]['change']})")

    summary = summarize_runs(runs)

    return {
        "schema_version": SCHEMA_VERSION,
        "tool": "ai_layout_bench",
        "track": track,
        "threads": threads,
        "kicad_version": kicad_version,
        "checkout": {
            "is_git": git_info["is_git"],
            "commit_sha": git_info["commit_sha"],
            "dirty": git_info["dirty"],
            "dirty_files": git_info["dirty_files"],
            "pinned": git_info["pinned"],
            "allow_unpinned": git_info["allow_unpinned"],
            "immutable_verified": True,
            "checkout_mutations": [],
            "input_sha256": dict(sorted(input_hashes.items())),
        },
        "runs": runs,
        "summary": summary,
    }


def build_parser():
    parser = argparse.ArgumentParser(
        description="External read-only layout benchmark adapter for ai-pcb-layout-boards."
    )
    parser.add_argument("--checkout", required=True, metavar="DIR",
                        help="Local checkout of ai-pcb-layout-boards (read-only).")
    parser.add_argument("--track", choices=("place-route-pour", "route-only", "all"), default="all",
                        help="Evaluation track to run (default: all).")
    parser.add_argument("--router", metavar="PATH",
                        help="Path to the hyperroute binary.")
    parser.add_argument("--out", metavar="FILE",
                        help="Path to write deterministic JSON report.")
    parser.add_argument("--work-dir", metavar="DIR",
                        help="Isolated scratch folder outside --checkout (default: temp dir).")
    parser.add_argument("--boards", metavar="LIST",
                        help="Comma-separated suite names or board IDs to run.")
    parser.add_argument("--threads", type=int, metavar="N",
                        help="Thread count forwarded to hyperroute (--threads N).")
    parser.add_argument("--allow-unpinned", action="store_true",
                        help="Allow running against a non-git or dirty checkout.")
    parser.add_argument("--kicad-cli", default="kicad-cli", metavar="PATH",
                        help="Path to kicad-cli executable (default: kicad-cli).")
    return parser


def main(argv=None):
    parser = build_parser()
    args = parser.parse_args(argv)
    if args.threads is not None and args.threads < 1:
        print("error: --threads must be >= 1", file=sys.stderr)
        return 2
    try:
        result = run_benchmark(
            checkout_dir=args.checkout,
            track=args.track,
            router_path=args.router,
            work_dir=args.work_dir,
            board_filter=args.boards,
            threads=args.threads,
            allow_unpinned=args.allow_unpinned,
            kicad_cli=args.kicad_cli,
            out_path=args.out,
        )
    except AdapterError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2

    payload = json.dumps(result, indent=2, sort_keys=True) + "\n"
    if args.out:
        out_dir = os.path.dirname(os.path.abspath(args.out))
        if out_dir:
            os.makedirs(out_dir, exist_ok=True)
        with open(args.out, "w", encoding="utf-8", newline="\n") as f:
            f.write(payload)
    else:
        sys.stdout.write(payload)
    return 0


if __name__ == "__main__":
    sys.exit(main())
