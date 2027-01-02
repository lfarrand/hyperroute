#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2027 Lee Farrand
"""End-to-end prompt-to-production MCP agent benchmark harness (Wave 95, Item 1112).

Compares HyperRoute's MCP server (`hyperroute_mcp`) head-to-head against a baseline
KiCad MCP server (`kicad_mcp_baseline`) on a versioned suite of multi-block hardware
briefs (`bench/agent_mcp/briefs.json`).

Supports:
  - `--mode replay`: deterministic offline replay from recorded MCP JSONL transcripts
    and verification artifacts (timing explicitly tagged `replay`, never claiming
    exclusive wall-clock speed).
  - `--mode live`: live head-to-head orchestration of both arms under identical
    brief SHA-256, identical model/pricing config, and independent KiCad 10.0.9
    DRC/ERC judging (timing explicitly tagged `live_in_use` or `live_exclusive`).

Fail-closed guarantees:
  - Refuses head-to-head comparison if brief SHA-256, brief set, model ID, timing
    mode, or judge configuration differs between arms.
  - Any board with `drc.errors > 0`, `drc.unconnected > 0`, `erc.errors > 0`,
    incomplete/missing/capped DRC or ERC report, missing/invalid silkscreen report,
    or any missing/empty/hash-mismatched production deliverable fails closed
    (`passed = False`).
  - Redacts secrets, API keys, auth headers, and local user home paths before
    writing any JSON, Markdown, or copied transcript artifact, and verifies zero
    residual leaks.
"""
from __future__ import annotations

import argparse
from collections import Counter
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shlex
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
from typing import Any

SCHEMA_VERSION = 1
BRIEF_SUITE_SCHEMA_VERSION = 1
REQUIRED_KICAD_VERSION = "10.0.9"
REQUIRED_DELIVERABLES = (
    "gerbers.zip",
    "drill.drl",
    "bom.csv",
    "pick_and_place.csv",
    "board_3d.step",
    "schematic.pdf",
)

# KiCad 10.0.9 truncation caps (matching tools/drc_physical_compare.py).
DRC_TYPE_CAP = 199
DRC_OPEN_CAP = 499
ERC_TYPE_CAP = 199

ARM_HYPERROUTE = "hyperroute_mcp"
ARM_BASELINE = "kicad_mcp_baseline"
ALLOWED_TIMING_MODES = ("replay", "live_in_use", "live_exclusive")

DEFAULT_DRC_FLAGS = (
    "--format", "json", "--units", "mm", "--severity-all", "--all-track-errors",
)
DEFAULT_ERC_FLAGS = (
    "--format", "json", "--units", "mm", "--severity-all",
)

DEFAULT_PRICING_VERSION = "2027-01-02-v1"
DEFAULT_PRICING_RATES: dict[str, dict[str, float]] = {
    "claude-opus-4": {
        "prompt_per_1m_usd": 15.0,
        "completion_per_1m_usd": 75.0,
        "cached_per_1m_usd": 1.5,
    },
    "claude-sonnet-4": {
        "prompt_per_1m_usd": 3.0,
        "completion_per_1m_usd": 15.0,
        "cached_per_1m_usd": 0.3,
    },
    "gemini-2.5-pro": {
        "prompt_per_1m_usd": 1.25,
        "completion_per_1m_usd": 10.0,
        "cached_per_1m_usd": 0.31,
    },
    "gpt-5": {
        "prompt_per_1m_usd": 1.25,
        "completion_per_1m_usd": 10.0,
        "cached_per_1m_usd": 0.125,
    },
    "local-open-weight": {
        "prompt_per_1m_usd": 0.0,
        "completion_per_1m_usd": 0.0,
        "cached_per_1m_usd": 0.0,
    },
}

DEFAULT_BRIEFS_PATH = Path(__file__).resolve().parents[1] / "bench" / "agent_mcp" / "briefs.json"

_HEX64_RE = re.compile(r"^[0-9a-f]{64}$")

# Secret & local-path patterns constructed without literal user home paths so
# tools/check_local_paths.py stays clean.
_SECRET_PLACEHOLDER = "[REDACTED_SECRET]"
_HOME_PLACEHOLDER = "<USER_HOME>"

_RE_SK_KEY = re.compile(r"\bsk-(?:proj-|ant-|live-|test-)?[A-Za-z0-9_-]{12,}\b")
_RE_AIZA_KEY = re.compile(r"\bAIza[0-9A-Za-z_-]{16,}\b")
_RE_GH_TOKEN = re.compile(r"\b(?:(?:ghp|gho|ghu|ghs|ghr)_[A-Za-z0-9]{20,}|github_pat_[A-Za-z0-9_]{20,})\b")
_RE_BEARER = re.compile(r"(?i)\b(Bearer)\s+(?!\[REDACTED_SECRET\])[A-Za-z0-9._~+/=-]{8,}")
_RE_HEADER_SECRET = re.compile(
    r"(?i)([\"']?\b(?:x-api-key|authorization|api[-_]?key)\b[\"']?)(\s*[:=]\s*)"
    r"(?!\"?\[REDACTED_SECRET\]\"?)(?!\"?Bearer\s+\[REDACTED_SECRET\]\"?)"
    r"(?:Bearer\s+[A-Za-z0-9._~+/=-]+|\"[^\"]+\"|'[^']+'|[^\s,;}\"]+)"
)

_POSIX_HOME_PREFIX = r"(?:file://|-[IL]|(?<![\w./\\]))/(?:" + "home" + "|" + "users" + "|" + "mnt/[a-z]/users" + r")/"
_WIN_HOME_PREFIX = r"[a-z]:[\\/]+" + "users" + r"[\\/]+"
_WSL_HOME_PREFIX = r"[\\/]{2,}wsl(?:\.localhost|\$)[\\/]+[^\\/\"'<>|]+[\\/]+" + "home" + r"[\\/]+"
_RE_HOME_PATH = re.compile(
    r"(?:" + _WIN_HOME_PREFIX + "|" + _WSL_HOME_PREFIX + "|" + _POSIX_HOME_PREFIX + r")"
    r"(?!\.\.\.)[^\s/\\\"'<>|]+",
    re.IGNORECASE,
)

_SENSITIVE_KEY_NAMES = frozenset({
    "api_key",
    "apikey",
    "x-api-key",
    "x_api_key",
    "authorization",
    "auth_token",
    "access_token",
    "secret",
    "client_secret",
    "openai_api_key",
    "anthropic_api_key",
    "gemini_api_key",
    "google_api_key",
    "github_token",
})

_BAD_CHECK_FLAGS = (
    "truncated",
    "drc_truncated",
    "erc_truncated",
    "unconnected_truncated",
    "incomplete",
    "malformed",
    "missing",
    "timed_out",
    "error",
    "saturated",
)


class BenchmarkError(Exception):
    """Base error for fail-closed agent MCP benchmark refusals."""


class ParityError(BenchmarkError):
    """Raised when head-to-head arms do not share identical briefs, model, or judge."""


class SecretLeakError(BenchmarkError):
    """Raised if secret or local home path leakage is detected before writing output."""


def canonical_json(obj: Any) -> str:
    """Return deterministic compact canonical JSON."""
    return json.dumps(obj, sort_keys=True, separators=(",", ":"), ensure_ascii=False)


def pretty_json(obj: Any) -> str:
    """Return deterministic pretty-printed JSON terminated with a single LF."""
    return json.dumps(obj, indent=2, sort_keys=True, ensure_ascii=False) + "\n"


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            chunk = f.read(65536)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def _is_int(value: Any) -> bool:
    return isinstance(value, int) and not isinstance(value, bool)


def _is_number(value: Any) -> bool:
    return isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(float(value))


def compute_brief_sha256(brief: dict[str, Any]) -> str:
    """Compute canonical SHA-256 of a hardware brief (excluding `brief_sha256`)."""
    body = {k: v for k, v in brief.items() if k != "brief_sha256"}
    return sha256_bytes(canonical_json(body).encode("utf-8"))


def compute_suite_sha256(briefs: list[dict[str, Any]]) -> str:
    """Compute canonical SHA-256 over the ordered `(brief_id, brief_sha256)` list."""
    digest_input = [
        {"brief_id": b["brief_id"], "brief_sha256": b["brief_sha256"]}
        for b in briefs
    ]
    return sha256_bytes(canonical_json(digest_input).encode("utf-8"))


# ---------------------------------------------------------------------------
# Secret & local-path redaction
# ---------------------------------------------------------------------------

def redact_text(text: str) -> str:
    """Redact API keys, auth headers, bearer tokens, and absolute user home paths."""
    if not text:
        return text
    out = _RE_SK_KEY.sub(_SECRET_PLACEHOLDER, text)
    out = _RE_AIZA_KEY.sub(_SECRET_PLACEHOLDER, out)
    out = _RE_GH_TOKEN.sub(_SECRET_PLACEHOLDER, out)
    out = _RE_BEARER.sub(r"\1 " + _SECRET_PLACEHOLDER, out)
    out = _RE_HEADER_SECRET.sub(r"\1\2" + _SECRET_PLACEHOLDER, out)
    out = _RE_HOME_PATH.sub(_HOME_PLACEHOLDER, out)
    return out


def redact_data(obj: Any) -> Any:
    """Recursively redact secrets and user home paths from JSON-compatible structures."""
    if isinstance(obj, str):
        return redact_text(obj)
    if isinstance(obj, list):
        return [redact_data(item) for item in obj]
    if isinstance(obj, tuple):
        return [redact_data(item) for item in obj]
    if isinstance(obj, dict):
        cleaned: dict[Any, Any] = {}
        for k, v in obj.items():
            key_str = str(k)
            norm_key = key_str.strip().lower()
            if norm_key in _SENSITIVE_KEY_NAMES:
                if isinstance(v, str) and v.strip():
                    cleaned[k] = _SECRET_PLACEHOLDER
                else:
                    cleaned[k] = redact_data(v)
            else:
                cleaned[k] = redact_data(v)
        return cleaned
    return obj


def find_secret_leaks(text: str) -> list[str]:
    """Return sorted list of secret/path leak categories found in `text`."""
    leaks: list[str] = []
    if _RE_SK_KEY.search(text):
        leaks.append("sk_api_key")
    if _RE_AIZA_KEY.search(text):
        leaks.append("google_aiza_key")
    if _RE_GH_TOKEN.search(text):
        leaks.append("github_token")
    if _RE_BEARER.search(text):
        leaks.append("bearer_token")
    if _RE_HEADER_SECRET.search(text):
        leaks.append("auth_header_secret")
    if _RE_HOME_PATH.search(text):
        leaks.append("local_user_home_path")
    return sorted(leaks)


def assert_no_secret_leaks(text: str, *, context: str = "artifact") -> None:
    """Raise `SecretLeakError` if any secret or user home path remains in `text`."""
    leaks = find_secret_leaks(text)
    if leaks:
        raise SecretLeakError(f"Secret/path leakage detected in {context}: {', '.join(leaks)}")


def export_redacted_transcript(src_path: Path, dst_path: Path) -> dict[str, Any]:
    """Write a redacted canonical JSONL copy of `src_path` to `dst_path`."""
    if not src_path.is_file():
        raise BenchmarkError(f"Transcript file not found: {src_path}")
    raw_lines = src_path.read_text(encoding="utf-8").splitlines()
    out_lines: list[str] = []
    for idx, line in enumerate(raw_lines, start=1):
        stripped = line.strip()
        if not stripped:
            continue
        try:
            record = json.loads(stripped)
        except ValueError as exc:
            raise BenchmarkError(f"Invalid JSON in transcript line {idx}: {exc}") from exc
        redacted = redact_data(record)
        out_lines.append(canonical_json(redacted))
    payload = ("\n".join(out_lines) + "\n") if out_lines else ""
    assert_no_secret_leaks(payload, context=f"redacted transcript ({dst_path.name})")
    dst_path.parent.mkdir(parents=True, exist_ok=True)
    dst_path.write_text(payload, encoding="utf-8", newline="\n")
    return {
        "line_count": len(out_lines),
        "sha256": sha256_bytes(payload.encode("utf-8")),
    }


# ---------------------------------------------------------------------------
# Brief suite loader & validator
# ---------------------------------------------------------------------------

def load_brief_suite(path: Path = DEFAULT_BRIEFS_PATH) -> dict[str, Any]:
    """Load and cryptographically verify the versioned hardware brief suite."""
    path = Path(path)
    if not path.is_file():
        raise BenchmarkError(f"Brief suite file not found: {path}")
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except ValueError as exc:
        raise BenchmarkError(f"Invalid JSON in brief suite {path}: {exc}") from exc
    if not isinstance(data, dict):
        raise BenchmarkError("Brief suite root must be a JSON object")
    if data.get("schema_version") != BRIEF_SUITE_SCHEMA_VERSION:
        raise BenchmarkError(
            f"Unsupported brief suite schema_version: {data.get('schema_version')!r}"
        )
    req_deliv = data.get("required_deliverables")
    if tuple(req_deliv or ()) != REQUIRED_DELIVERABLES:
        raise BenchmarkError("Brief suite required_deliverables must match the 6 canonical deliverables")

    briefs = data.get("briefs")
    if not isinstance(briefs, list) or not briefs:
        raise BenchmarkError("Brief suite must contain a non-empty 'briefs' list")

    seen: set[str] = set()
    by_id: dict[str, dict[str, Any]] = {}
    for idx, brief in enumerate(briefs):
        if not isinstance(brief, dict):
            raise BenchmarkError(f"Brief entry #{idx} must be an object")
        bid = brief.get("brief_id")
        if not isinstance(bid, str) or not bid.strip():
            raise BenchmarkError(f"Brief entry #{idx} missing valid brief_id")
        if bid in seen:
            raise BenchmarkError(f"Duplicate brief_id in suite: {bid}")
        seen.add(bid)

        for req_field in ("title", "brief_version", "prompt", "functional_blocks",
                          "electrical_constraints", "required_deliverables", "brief_sha256"):
            if req_field not in brief:
                raise BenchmarkError(f"Brief '{bid}' missing required field '{req_field}'")
        if not isinstance(brief["prompt"], str) or not brief["prompt"].strip():
            raise BenchmarkError(f"Brief '{bid}' has empty prompt")
        blocks = brief["functional_blocks"]
        if not isinstance(blocks, list) or len(blocks) < 2:
            raise BenchmarkError(f"Brief '{bid}' must define at least 2 functional_blocks")
        if tuple(brief["required_deliverables"]) != REQUIRED_DELIVERABLES:
            raise BenchmarkError(
                f"Brief '{bid}' required_deliverables must match the 6 canonical deliverables"
            )
        stored_sha = brief["brief_sha256"]
        if not isinstance(stored_sha, str) or not _HEX64_RE.match(stored_sha):
            raise BenchmarkError(f"Brief '{bid}' has invalid brief_sha256 format")
        computed_sha = compute_brief_sha256(brief)
        if stored_sha != computed_sha:
            raise BenchmarkError(
                f"Brief '{bid}' SHA-256 mismatch: stored={stored_sha}, computed={computed_sha}"
            )
        by_id[bid] = brief

    expected_suite_sha = compute_suite_sha256(briefs)
    stored_suite_sha = data.get("suite_sha256")
    if stored_suite_sha != expected_suite_sha:
        raise BenchmarkError(
            f"Brief suite SHA-256 mismatch: stored={stored_suite_sha!r}, computed={expected_suite_sha}"
        )

    return {
        "schema_version": data["schema_version"],
        "suite_id": str(data.get("suite_id", "unknown")),
        "suite_version": str(data.get("suite_version", "unknown")),
        "kicad_version": str(data.get("kicad_version", REQUIRED_KICAD_VERSION)),
        "required_deliverables": list(REQUIRED_DELIVERABLES),
        "suite_sha256": expected_suite_sha,
        "briefs": briefs,
        "by_id": by_id,
    }


# ---------------------------------------------------------------------------
# Pricing & normalized cost
# ---------------------------------------------------------------------------

def load_pricing_config(path: Path | None = None) -> dict[str, Any]:
    """Load versioned model token pricing table."""
    if path is None:
        version = DEFAULT_PRICING_VERSION
        rates = {k: dict(v) for k, v in DEFAULT_PRICING_RATES.items()}
    else:
        path = Path(path)
        if not path.is_file():
            raise BenchmarkError(f"Pricing config not found: {path}")
        try:
            raw = json.loads(path.read_text(encoding="utf-8"))
        except ValueError as exc:
            raise BenchmarkError(f"Invalid pricing config JSON: {exc}") from exc
        if not isinstance(raw, dict):
            raise BenchmarkError("Pricing config root must be a JSON object")
        version = raw.get("pricing_version")
        rates_raw = raw.get("rates")
        if not isinstance(version, str) or not version.strip():
            raise BenchmarkError("Pricing config missing non-empty pricing_version")
        if not isinstance(rates_raw, dict) or not rates_raw:
            raise BenchmarkError("Pricing config missing non-empty rates map")
        rates = {}
        for model_id, entry in sorted(rates_raw.items()):
            if not isinstance(entry, dict):
                raise BenchmarkError(f"Pricing entry for '{model_id}' must be an object")
            parsed_entry: dict[str, float] = {}
            for key in ("prompt_per_1m_usd", "completion_per_1m_usd", "cached_per_1m_usd"):
                val = entry.get(key)
                if not _is_number(val) or float(val) < 0.0:
                    raise BenchmarkError(
                        f"Pricing entry for '{model_id}' has invalid '{key}': {val!r}"
                    )
                parsed_entry[key] = float(val)
            rates[str(model_id)] = parsed_entry

    rates_sha = sha256_bytes(canonical_json({"pricing_version": version, "rates": rates}).encode("utf-8"))
    return {
        "pricing_version": version,
        "rates": dict(sorted(rates.items())),
        "rates_sha256": rates_sha,
    }


def compute_normalized_cost(
    model_id: str,
    prompt_tokens: int,
    completion_tokens: int,
    cached_tokens: int,
    pricing: dict[str, Any],
) -> float:
    """Compute deterministic USD cost from token counts and versioned pricing table."""
    if not (_is_int(prompt_tokens) and _is_int(completion_tokens) and _is_int(cached_tokens)):
        raise BenchmarkError("Token counts must be integers")
    if prompt_tokens < 0 or completion_tokens < 0 or cached_tokens < 0:
        raise BenchmarkError("Token counts must be non-negative")
    if cached_tokens > prompt_tokens:
        raise BenchmarkError(
            f"cached_tokens ({cached_tokens}) cannot exceed prompt_tokens ({prompt_tokens})"
        )
    rates = pricing.get("rates") or {}
    if model_id not in rates:
        raise BenchmarkError(f"Model '{model_id}' not found in pricing table ({pricing.get('pricing_version')})")
    rate = rates[model_id]
    uncached_prompt = prompt_tokens - cached_tokens
    cost = (
        uncached_prompt * float(rate["prompt_per_1m_usd"])
        + cached_tokens * float(rate["cached_per_1m_usd"])
        + completion_tokens * float(rate["completion_per_1m_usd"])
    ) / 1_000_000.0
    return round(cost, 6)


# ---------------------------------------------------------------------------
# MCP JSONL transcript parsing
# ---------------------------------------------------------------------------

def _extract_usage(usage_obj: Any, line_no: int) -> tuple[int, int, int]:
    if not isinstance(usage_obj, dict):
        raise BenchmarkError(f"Transcript line {line_no}: 'usage' must be an object")
    p = usage_obj.get("prompt_tokens", usage_obj.get("input_tokens", 0))
    c = usage_obj.get("completion_tokens", usage_obj.get("output_tokens", 0))
    cached = usage_obj.get("cached_tokens", usage_obj.get("cache_read_input_tokens", 0))
    for name, val in (("prompt_tokens", p), ("completion_tokens", c), ("cached_tokens", cached)):
        if not _is_int(val) or val < 0:
            raise BenchmarkError(f"Transcript line {line_no}: invalid {name}={val!r}")
    if cached > p:
        raise BenchmarkError(
            f"Transcript line {line_no}: cached_tokens ({cached}) exceeds prompt_tokens ({p})"
        )
    return p, c, cached


def parse_transcript_jsonl(path: Path) -> dict[str, Any]:
    """Parse an MCP JSONL transcript into deterministic step, token, and timing stats."""
    path = Path(path)
    if not path.is_file():
        raise BenchmarkError(f"Transcript not found: {path}")

    meta: dict[str, Any] = {}
    tool_calls_total = 0
    failed_tool_calls = 0
    tool_breakdown: dict[str, dict[str, int]] = {}
    pending_rpc_tools: dict[str, str] = {}

    prompt_tokens = 0
    completion_tokens = 0
    cached_tokens = 0

    explicit_wall_time_s: float | None = None
    step_duration_sum = 0.0
    saw_step_duration = False

    redacted_lines: list[str] = []
    event_count = 0

    for line_no, raw_line in enumerate(path.read_text(encoding="utf-8").splitlines(), start=1):
        stripped = raw_line.strip()
        if not stripped:
            continue
        try:
            event = json.loads(stripped)
        except ValueError as exc:
            raise BenchmarkError(f"Invalid JSON in transcript {path.name}:{line_no}: {exc}") from exc
        if not isinstance(event, dict):
            raise BenchmarkError(f"Transcript {path.name}:{line_no} must be a JSON object")

        event_count += 1
        redacted_event = redact_data(event)
        redacted_lines.append(canonical_json(redacted_event))

        ev_type = event.get("type")

        # 1. Session metadata / end markers
        if ev_type == "session_meta":
            for key in ("arm", "brief_id", "brief_sha256", "model_id", "kicad_version",
                        "timing_mode", "mcp_server", "judge_config"):
                if key in redacted_event:
                    meta[key] = redacted_event[key]
            if "wall_time_s" in event and event["wall_time_s"] is not None:
                wt = event["wall_time_s"]
                if not _is_number(wt) or float(wt) < 0.0:
                    raise BenchmarkError(f"Transcript line {line_no}: invalid wall_time_s={wt!r}")
                explicit_wall_time_s = float(wt)
        elif ev_type == "session_end":
            if "wall_time_s" in event and event["wall_time_s"] is not None:
                wt = event["wall_time_s"]
                if not _is_number(wt) or float(wt) < 0.0:
                    raise BenchmarkError(f"Transcript line {line_no}: invalid wall_time_s={wt!r}")
                explicit_wall_time_s = float(wt)

        # 2. Structured tool_call event
        if ev_type == "tool_call":
            tool_name = event.get("tool") or event.get("name")
            if not isinstance(tool_name, str) or not tool_name.strip():
                raise BenchmarkError(f"Transcript line {line_no}: tool_call missing tool name")
            tool_name = tool_name.strip()
            failed = False
            if "ok" in event:
                failed = not bool(event["ok"])
            elif "isError" in event:
                failed = bool(event["isError"])
            elif "status" in event:
                failed = str(event["status"]).lower() not in ("ok", "success", "passed")
            tool_calls_total += 1
            entry = tool_breakdown.setdefault(tool_name, {"calls": 0, "failed": 0})
            entry["calls"] += 1
            if failed:
                failed_tool_calls += 1
                entry["failed"] += 1

        # 3. Raw JSON-RPC MCP tools/call request & response frames
        elif event.get("jsonrpc") == "2.0" and event.get("method") == "tools/call":
            params = event.get("params") if isinstance(event.get("params"), dict) else {}
            tool_name = params.get("name")
            if not isinstance(tool_name, str) or not tool_name.strip():
                raise BenchmarkError(f"Transcript line {line_no}: JSON-RPC tools/call missing params.name")
            tool_name = tool_name.strip()
            tool_calls_total += 1
            entry = tool_breakdown.setdefault(tool_name, {"calls": 0, "failed": 0})
            entry["calls"] += 1
            if "id" in event and event["id"] is not None:
                pending_rpc_tools[str(event["id"])] = tool_name
        elif event.get("jsonrpc") == "2.0" and "id" in event and ("result" in event or "error" in event):
            req_id = str(event["id"])
            if req_id in pending_rpc_tools:
                tname = pending_rpc_tools.pop(req_id)
                is_err = "error" in event or (
                    isinstance(event.get("result"), dict) and bool(event["result"].get("isError"))
                )
                if is_err:
                    failed_tool_calls += 1
                    tool_breakdown[tname]["failed"] += 1

        # 4. Token usage (either top-level `usage` dict or direct fields on `llm_turn`/`usage` events)
        if "usage" in event and event["usage"] is not None:
            p, c, cached = _extract_usage(event["usage"], line_no)
            prompt_tokens += p
            completion_tokens += c
            cached_tokens += cached
        elif ev_type in ("llm_turn", "usage"):
            p, c, cached = _extract_usage(event, line_no)
            prompt_tokens += p
            completion_tokens += c
            cached_tokens += cached

        # 5. Per-step duration accumulation
        if "duration_s" in event and event["duration_s"] is not None:
            dur = event["duration_s"]
            if not _is_number(dur) or float(dur) < 0.0:
                raise BenchmarkError(f"Transcript line {line_no}: invalid duration_s={dur!r}")
            step_duration_sum += float(dur)
            saw_step_duration = True

    if event_count == 0:
        raise BenchmarkError(f"Transcript is empty: {path.name}")

    wall_time_s = (
        round(explicit_wall_time_s, 6)
        if explicit_wall_time_s is not None
        else (round(step_duration_sum, 6) if saw_step_duration else None)
    )
    redacted_payload = ("\n".join(redacted_lines) + "\n").encode("utf-8")

    return {
        "meta": meta,
        "event_count": event_count,
        "tool_call_count": tool_calls_total,
        "failed_tool_call_count": failed_tool_calls,
        "tool_breakdown": dict(sorted(tool_breakdown.items())),
        "prompt_tokens": prompt_tokens,
        "completion_tokens": completion_tokens,
        "cached_tokens": cached_tokens,
        "total_tokens": prompt_tokens + completion_tokens,
        "wall_time_s": wall_time_s,
        "transcript_sha256": sha256_bytes(redacted_payload),
    }


# ---------------------------------------------------------------------------
# Independent KiCad 10.0.9 DRC & ERC runners and evaluators
# ---------------------------------------------------------------------------

def detect_kicad_cli(explicit: str | None = None) -> str | None:
    """Locate `kicad-cli` binary."""
    if explicit:
        return explicit if os.path.isfile(explicit) or shutil.which(explicit) else None
    found = shutil.which("kicad-cli")
    if found:
        return found
    macos_default = "/Applications/KiCad/KiCad.app/Contents/MacOS/kicad-cli"
    if os.path.isfile(macos_default):
        return macos_default
    return None


def detect_kicad_version(kicad_cli: str) -> str | None:
    """Return KiCad CLI version string, or None if unavailable."""
    try:
        proc = subprocess.run(
            [kicad_cli, "version"],
            capture_output=True,
            text=True,
            check=False,
            timeout=15,
        )
    except (OSError, subprocess.SubprocessError):
        return None
    if proc.returncode != 0:
        return None
    lines = [ln.strip() for ln in (proc.stdout or "").splitlines() if ln.strip()]
    return lines[0] if lines else None


def _ensure_kicad_version(kicad_cli: str, expected_version: str | None) -> str:
    ver = detect_kicad_version(kicad_cli)
    if not ver:
        raise BenchmarkError("Unable to determine kicad-cli version")
    if expected_version and ver != expected_version:
        raise BenchmarkError(
            f"KiCad version mismatch: found '{ver}', required '{expected_version}'"
        )
    return ver


def run_kicad_drc(
    kicad_cli: str,
    pcb_path: Path,
    out_json: Path,
    *,
    refill_zones: bool = False,
    schematic_parity: bool = False,
    expected_version: str | None = REQUIRED_KICAD_VERSION,
    timeout_s: int = 120,
) -> dict[str, Any]:
    """Run independent KiCad CLI DRC on a private copy of `pcb_path` and evaluate it."""
    pcb_path = Path(pcb_path)
    out_json = Path(out_json)
    if not pcb_path.is_file():
        return evaluate_drc_report(None, expected_kicad_version=expected_version)
    _ensure_kicad_version(kicad_cli, expected_version)

    with tempfile.TemporaryDirectory(prefix="hr_mcp_drc_") as tmp_dir:
        tmp_root = Path(tmp_dir)
        dst_pcb = tmp_root / pcb_path.name
        shutil.copyfile(pcb_path, dst_pcb)
        # Copy project/rules/schematic companions if present (read-only isolation).
        for ext in (".kicad_pro", ".kicad_dru", ".kicad_sch"):
            comp = pcb_path.with_suffix(ext)
            if comp.is_file():
                shutil.copyfile(comp, dst_pcb.with_suffix(ext))

        tmp_out = tmp_root / "drc.json"
        cmd = [kicad_cli, "pcb", "drc", *DEFAULT_DRC_FLAGS]
        if refill_zones:
            cmd.append("--refill-zones")
        if schematic_parity:
            cmd.append("--schematic-parity")
        cmd.extend(["--output", str(tmp_out), str(dst_pcb)])
        proc = subprocess.run(cmd, capture_output=True, text=True, check=False, timeout=timeout_s)
        if proc.returncode != 0 or not tmp_out.is_file():
            return {
                "complete": False,
                "capped": False,
                "errors": None,
                "warnings": None,
                "unconnected": None,
                "schematic_parity_errors": None,
                "excluded_count": None,
                "kicad_version": None,
                "violation_types": {},
                "reasons": [f"drc_cli_failed(rc={proc.returncode})"],
            }
        out_json.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(tmp_out, out_json)

    return evaluate_drc_report(out_json, expected_kicad_version=expected_version)


def run_kicad_erc(
    kicad_cli: str,
    sch_path: Path,
    out_json: Path,
    *,
    expected_version: str | None = REQUIRED_KICAD_VERSION,
    timeout_s: int = 120,
) -> dict[str, Any]:
    """Run independent KiCad CLI ERC on a private copy of `sch_path` and evaluate it."""
    sch_path = Path(sch_path)
    out_json = Path(out_json)
    if not sch_path.is_file():
        return evaluate_erc_report(None, expected_kicad_version=expected_version)
    _ensure_kicad_version(kicad_cli, expected_version)

    with tempfile.TemporaryDirectory(prefix="hr_mcp_erc_") as tmp_dir:
        tmp_root = Path(tmp_dir)
        # Copy sibling schematic sheets & project files so hierarchical ERC works cleanly.
        for item in sorted(sch_path.parent.iterdir()):
            if item.is_file() and item.suffix in (".kicad_sch", ".kicad_pro", ".kicad_sym"):
                shutil.copyfile(item, tmp_root / item.name)
            elif item.is_file() and item.name == "sym-lib-table":
                shutil.copyfile(item, tmp_root / item.name)
        dst_sch = tmp_root / sch_path.name
        tmp_out = tmp_root / "erc.json"
        cmd = [kicad_cli, "sch", "erc", *DEFAULT_ERC_FLAGS, "--output", str(tmp_out), str(dst_sch)]
        proc = subprocess.run(cmd, capture_output=True, text=True, check=False, timeout=timeout_s)
        if proc.returncode != 0 or not tmp_out.is_file():
            return {
                "complete": False,
                "capped": False,
                "errors": None,
                "warnings": None,
                "excluded_count": None,
                "sheet_count": None,
                "kicad_version": None,
                "violation_types": {},
                "reasons": [f"erc_cli_failed(rc={proc.returncode})"],
            }
        out_json.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(tmp_out, out_json)

    return evaluate_erc_report(out_json, expected_kicad_version=expected_version)


def _load_json_report(report_or_path: Any, label: str) -> tuple[dict[str, Any] | None, str | None]:
    if report_or_path is None:
        return None, f"{label}_missing"
    if isinstance(report_or_path, dict):
        return report_or_path, None
    path = Path(report_or_path)
    if not path.is_file():
        return None, f"{label}_missing"
    try:
        parsed = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return None, f"{label}_malformed"
    if not isinstance(parsed, dict):
        return None, f"{label}_malformed"
    return parsed, None


def evaluate_drc_report(
    report_or_path: Any,
    *,
    expected_kicad_version: str | None = REQUIRED_KICAD_VERSION,
) -> dict[str, Any]:
    """Fail-closed KiCad 10.0.9 DRC JSON evaluator honoring cap and completeness rules."""
    data, load_err = _load_json_report(report_or_path, "drc")
    if load_err or data is None:
        return {
            "complete": False,
            "capped": False,
            "errors": None,
            "warnings": None,
            "unconnected": None,
            "schematic_parity_errors": None,
            "excluded_count": None,
            "kicad_version": None,
            "violation_types": {},
            "reasons": [load_err or "drc_missing"],
        }

    reasons: list[str] = []
    capped = False

    for flag in _BAD_CHECK_FLAGS:
        if data.get(flag):
            reasons.append(f"drc_{flag}")
            if "truncated" in flag or flag == "saturated":
                capped = True
    if data.get("complete", True) is not True:
        reasons.append("drc_incomplete_flag")
    status = data.get("status", "ok")
    if status not in ("ok", "complete"):
        reasons.append(f"drc_status_{status}")

    kicad_ver = data.get("kicad_version")
    if expected_kicad_version:
        if not isinstance(kicad_ver, str) or not kicad_ver.strip():
            reasons.append("drc_kicad_version_missing")
        elif kicad_ver.strip() != expected_kicad_version:
            reasons.append(f"drc_kicad_version_mismatch({kicad_ver.strip()}!={expected_kicad_version})")

    sevs = data.get("included_severities")
    if not isinstance(sevs, list) or not {"error", "warning"}.issubset({str(s).lower() for s in sevs}):
        reasons.append("drc_incomplete_severities")

    violations = data.get("violations")
    unconnected_items = data.get("unconnected_items")
    parity_items = data.get("schematic_parity", [])

    if not isinstance(violations, list) or not isinstance(unconnected_items, list) or not isinstance(parity_items, list):
        reasons.append("drc_malformed_lists")
        return {
            "complete": False,
            "capped": capped,
            "errors": None,
            "warnings": None,
            "unconnected": None,
            "schematic_parity_errors": None,
            "excluded_count": None,
            "kicad_version": str(kicad_ver) if isinstance(kicad_ver, str) else None,
            "violation_types": {},
            "reasons": reasons,
        }

    errors = 0
    warnings = 0
    excluded_count = 0
    type_counts: Counter[str] = Counter()

    for row in violations:
        if not isinstance(row, dict):
            reasons.append("drc_malformed_violation")
            continue
        if row.get("excluded"):
            excluded_count += 1
            continue
        sev = str(row.get("severity", "")).lower()
        vtype = str(row.get("type", "unknown"))
        type_counts[vtype] += 1
        if sev == "error":
            errors += 1
        elif sev == "warning":
            warnings += 1
        else:
            reasons.append(f"drc_unknown_severity({sev})")

    for vtype, count in sorted(type_counts.items()):
        if count >= DRC_TYPE_CAP:
            capped = True
            reasons.append(f"drc_type_cap_reached:{vtype}({count})")

    parity_errors = 0
    for row in parity_items:
        if not isinstance(row, dict):
            reasons.append("drc_malformed_parity_item")
            continue
        if row.get("excluded"):
            continue
        if str(row.get("severity", "error")).lower() == "error":
            parity_errors += 1

    if any(not isinstance(row, dict) for row in unconnected_items):
        reasons.append("drc_malformed_unconnected_item")
    unconnected = len(unconnected_items)
    if unconnected >= DRC_OPEN_CAP:
        capped = True
        reasons.append(f"drc_unconnected_cap_reached({unconnected})")

    complete = len(reasons) == 0 and not capped
    return {
        "complete": complete,
        "capped": capped,
        "errors": errors,
        "warnings": warnings,
        "unconnected": unconnected,
        "schematic_parity_errors": parity_errors,
        "excluded_count": excluded_count,
        "kicad_version": str(kicad_ver) if isinstance(kicad_ver, str) else None,
        "violation_types": dict(sorted(type_counts.items())),
        "reasons": reasons,
    }


def evaluate_erc_report(
    report_or_path: Any,
    *,
    expected_kicad_version: str | None = REQUIRED_KICAD_VERSION,
) -> dict[str, Any]:
    """Fail-closed KiCad 10.0.9 ERC JSON evaluator honoring cap and completeness rules."""
    data, load_err = _load_json_report(report_or_path, "erc")
    if load_err or data is None:
        return {
            "complete": False,
            "capped": False,
            "errors": None,
            "warnings": None,
            "excluded_count": None,
            "sheet_count": None,
            "kicad_version": None,
            "violation_types": {},
            "reasons": [load_err or "erc_missing"],
        }

    reasons: list[str] = []
    capped = False

    for flag in _BAD_CHECK_FLAGS:
        if data.get(flag):
            reasons.append(f"erc_{flag}")
            if "truncated" in flag or flag == "saturated":
                capped = True
    if data.get("complete", True) is not True:
        reasons.append("erc_incomplete_flag")
    status = data.get("status", "ok")
    if status not in ("ok", "complete"):
        reasons.append(f"erc_status_{status}")

    kicad_ver = data.get("kicad_version")
    if expected_kicad_version:
        if not isinstance(kicad_ver, str) or not kicad_ver.strip():
            reasons.append("erc_kicad_version_missing")
        elif kicad_ver.strip() != expected_kicad_version:
            reasons.append(f"erc_kicad_version_mismatch({kicad_ver.strip()}!={expected_kicad_version})")

    sevs = data.get("included_severities")
    if not isinstance(sevs, list) or not {"error", "warning"}.issubset({str(s).lower() for s in sevs}):
        reasons.append("erc_incomplete_severities")

    sheets = data.get("sheets")
    if not isinstance(sheets, list) or len(sheets) == 0:
        reasons.append("erc_missing_sheets")
        return {
            "complete": False,
            "capped": capped,
            "errors": None,
            "warnings": None,
            "excluded_count": None,
            "sheet_count": 0 if isinstance(sheets, list) else None,
            "kicad_version": str(kicad_ver) if isinstance(kicad_ver, str) else None,
            "violation_types": {},
            "reasons": reasons,
        }

    errors = 0
    warnings = 0
    excluded_count = 0
    type_counts: Counter[str] = Counter()

    for sh in sheets:
        if not isinstance(sh, dict) or not isinstance(sh.get("violations"), list):
            reasons.append("erc_malformed_sheet")
            continue
        for row in sh["violations"]:
            if not isinstance(row, dict):
                reasons.append("erc_malformed_violation")
                continue
            if row.get("excluded"):
                excluded_count += 1
                continue
            sev = str(row.get("severity", "")).lower()
            vtype = str(row.get("type", "unknown"))
            type_counts[vtype] += 1
            if sev == "error":
                errors += 1
            elif sev == "warning":
                warnings += 1
            else:
                reasons.append(f"erc_unknown_severity({sev})")

    for vtype, count in sorted(type_counts.items()):
        if count >= ERC_TYPE_CAP:
            capped = True
            reasons.append(f"erc_type_cap_reached:{vtype}({count})")

    complete = len(reasons) == 0 and not capped
    return {
        "complete": complete,
        "capped": capped,
        "errors": errors,
        "warnings": warnings,
        "excluded_count": excluded_count,
        "sheet_count": len(sheets),
        "kicad_version": str(kicad_ver) if isinstance(kicad_ver, str) else None,
        "violation_types": dict(sorted(type_counts.items())),
        "reasons": reasons,
    }


# ---------------------------------------------------------------------------
# Silkscreen legibility / Readable Part Names (Item 1111 + direct PCB parser)
# ---------------------------------------------------------------------------

def _tokenize_sexpr(text: str) -> list[str]:
    tokens: list[str] = []
    i = 0
    n = len(text)
    while i < n:
        ch = text[i]
        if ch.isspace():
            i += 1
        elif ch in ("(", ")"):
            tokens.append(ch)
            i += 1
        elif ch == '"':
            j = i + 1
            buf: list[str] = []
            while j < n:
                if text[j] == "\\" and j + 1 < n:
                    buf.append(text[j + 1])
                    j += 2
                elif text[j] == '"':
                    j += 1
                    break
                else:
                    buf.append(text[j])
                    j += 1
            tokens.append('"' + "".join(buf) + '"')
            i = j
        else:
            j = i
            while j < n and not text[j].isspace() and text[j] not in ("(", ")"):
                j += 1
            tokens.append(text[i:j])
            i = j
    return tokens


def _parse_sexpr(text: str) -> list[Any]:
    tokens = _tokenize_sexpr(text)
    stack: list[list[Any]] = [[]]
    for tok in tokens:
        if tok == "(":
            node: list[Any] = []
            stack[-1].append(node)
            stack.append(node)
        elif tok == ")":
            if len(stack) > 1:
                stack.pop()
        elif tok.startswith('"') and tok.endswith('"'):
            stack[-1].append(tok[1:-1])
        else:
            stack[-1].append(tok)
    return stack[0]


def _find_child(node: list[Any], tag: str) -> list[Any] | None:
    for item in node[1:]:
        if isinstance(item, list) and item and item[0] == tag:
            return item
    return None


def _aabb_overlap(a: tuple[float, float, float, float], b: tuple[float, float, float, float]) -> bool:
    return a[0] < b[2] and a[2] > b[0] and a[1] < b[3] and a[3] > b[1]


def parse_pcb_silkscreen_direct(pcb_path: Path) -> dict[str, Any]:
    """Direct deterministic silkscreen RefDes readability parser for `.kicad_pcb`."""
    pcb_path = Path(pcb_path)
    if not pcb_path.is_file():
        return {
            "complete": False,
            "readable_count": None,
            "total_count": None,
            "readable_pct": None,
            "gate_passed": False,
            "source_format": "direct_pcb",
            "reasons": ["silkscreen_pcb_missing"],
        }
    roots = _parse_sexpr(pcb_path.read_text(encoding="utf-8"))
    pcb_node = next((n for n in roots if isinstance(n, list) and n and n[0] == "kicad_pcb"), None)
    if pcb_node is None:
        return {
            "complete": False,
            "readable_count": None,
            "total_count": None,
            "readable_pct": None,
            "gate_passed": False,
            "source_format": "direct_pcb",
            "reasons": ["silkscreen_pcb_malformed"],
        }

    # Collect pad obstacles & visible silkscreen Reference boxes per side ("F" / "B").
    pads_by_side: dict[str, list[tuple[float, float, float, float]]] = {"F": [], "B": []}
    refs: list[tuple[str, str, tuple[float, float, float, float]]] = []

    for child in pcb_node[1:]:
        if not (isinstance(child, list) and child and child[0] == "footprint"):
            continue
        at_node = _find_child(child, "at")
        fx = float(at_node[1]) if at_node and len(at_node) >= 3 else 0.0
        fy = float(at_node[2]) if at_node and len(at_node) >= 3 else 0.0

        for sub in child[1:]:
            if not (isinstance(sub, list) and sub):
                continue
            if sub[0] == "pad":
                p_at = _find_child(sub, "at")
                p_size = _find_child(sub, "size")
                p_layers = _find_child(sub, "layers")
                if p_at and p_size and len(p_at) >= 3 and len(p_size) >= 3:
                    px = fx + float(p_at[1])
                    py = fy + float(p_at[2])
                    hw = float(p_size[1]) / 2.0
                    hh = float(p_size[2]) / 2.0
                    box = (px - hw, py - hh, px + hw, py + hh)
                    layer_strs = [str(x) for x in (p_layers[1:] if p_layers else [])]
                    if any(l.startswith("F.") or l.startswith("*.") for l in layer_strs):
                        pads_by_side["F"].append(box)
                    if any(l.startswith("B.") or l.startswith("*.") for l in layer_strs):
                        pads_by_side["B"].append(box)
            elif (sub[0] == "property" and len(sub) >= 3 and sub[1] == "Reference") or (
                sub[0] == "fp_text" and len(sub) >= 3 and sub[1] == "reference"
            ):
                ref_text = str(sub[2])
                layer_node = _find_child(sub, "layer")
                layer_name = str(layer_node[1]) if layer_node and len(layer_node) >= 2 else ""
                if layer_name not in ("F.SilkS", "B.SilkS"):
                    continue
                hide_node = _find_child(sub, "hide")
                if hide_node is not None and (len(hide_node) == 1 or str(hide_node[1]).lower() == "yes"):
                    continue
                t_at = _find_child(sub, "at")
                tx = fx + (float(t_at[1]) if t_at and len(t_at) >= 3 else 0.0)
                ty = fy + (float(t_at[2]) if t_at and len(t_at) >= 3 else 0.0)
                eff = _find_child(sub, "effects")
                font = _find_child(eff, "font") if eff else None
                fsize = _find_child(font, "size") if font else None
                fh = float(fsize[1]) if fsize and len(fsize) >= 3 else 1.0
                fw = float(fsize[2]) if fsize and len(fsize) >= 3 else 1.0
                half_w = max(len(ref_text), 1) * fw * 0.5
                half_h = fh * 0.6
                side = "F" if layer_name == "F.SilkS" else "B"
                refs.append((ref_text, side, (tx - half_w, ty - half_h, tx + half_w, ty + half_h)))

    readable = 0
    for idx, (_ref_text, side, box) in enumerate(refs):
        hit_pad = any(_aabb_overlap(box, pbox) for pbox in pads_by_side[side])
        hit_ref = any(
            j != idx and o_side == side and _aabb_overlap(box, o_box)
            for j, (_o_text, o_side, o_box) in enumerate(refs)
        )
        if not hit_pad and not hit_ref:
            readable += 1

    total = len(refs)
    pct = round(100.0 * readable / total, 2) if total > 0 else 100.0
    return {
        "complete": True,
        "readable_count": readable,
        "total_count": total,
        "readable_pct": pct,
        "gate_passed": pct >= 95.0,
        "source_format": "direct_pcb",
        "reasons": [],
    }


def evaluate_silkscreen_report(
    report_or_path: Any = None,
    *,
    pcb_path: Path | None = None,
    min_readable_pct: float = 95.0,
) -> dict[str, Any]:
    """Evaluate Item 1111 silkscreen legibility report (or direct `.kicad_pcb` fallback)."""
    if report_or_path is None and pcb_path is not None:
        direct = parse_pcb_silkscreen_direct(pcb_path)
        if direct["complete"] and direct["readable_pct"] is not None:
            direct["gate_passed"] = direct["readable_pct"] >= float(min_readable_pct)
        return direct

    data, load_err = _load_json_report(report_or_path, "silkscreen_report")
    if load_err or data is None:
        return {
            "complete": False,
            "readable_count": None,
            "total_count": None,
            "readable_pct": None,
            "gate_passed": False,
            "source_format": "item_1111_report",
            "reasons": [load_err or "silkscreen_report_missing"],
        }

    reasons: list[str] = []
    if data.get("zero_copper_mutations") is False:
        reasons.append("silkscreen_copper_mutated")

    # Prefer top-level counts from Item 1111 SilkscreenPlaceReport::to_json(),
    # falling back to `after` metrics object if top-level fields were omitted.
    source_block = data
    if "readable_count" not in data and isinstance(data.get("after"), dict):
        source_block = data["after"]

    readable = source_block.get("readable_count")
    total = source_block.get("total_count")
    if not (_is_int(readable) and _is_int(total)):
        reasons.append("silkscreen_counts_missing_or_invalid")
        return {
            "complete": False,
            "readable_count": None,
            "total_count": None,
            "readable_pct": None,
            "gate_passed": False,
            "source_format": "item_1111_report",
            "reasons": reasons,
        }

    if readable < 0 or total < 0 or readable > total:
        reasons.append(f"silkscreen_counts_out_of_range({readable}/{total})")
        return {
            "complete": False,
            "readable_count": None,
            "total_count": None,
            "readable_pct": None,
            "gate_passed": False,
            "source_format": "item_1111_report",
            "reasons": reasons,
        }

    computed_pct = round(100.0 * readable / total, 2) if total > 0 else 100.0
    reported_pct = source_block.get("readable_pct")
    if reported_pct is not None:
        if not _is_number(reported_pct) or abs(float(reported_pct) - computed_pct) > 0.05:
            reasons.append(
                f"silkscreen_pct_mismatch(reported={reported_pct},computed={computed_pct})"
            )

    complete = len(reasons) == 0
    gate_passed = (
        bool(data["gate_passed"])
        if isinstance(data.get("gate_passed"), bool)
        else (computed_pct >= float(min_readable_pct))
    )
    return {
        "complete": complete,
        "readable_count": readable,
        "total_count": total,
        "readable_pct": computed_pct,
        "gate_passed": complete and gate_passed,
        "source_format": "item_1111_report",
        "reasons": reasons,
    }


# ---------------------------------------------------------------------------
# Production bundle verifier (all 6 required deliverables)
# ---------------------------------------------------------------------------

def _is_within(path: Path, parent: Path) -> bool:
    real_parent = os.path.realpath(parent)
    try:
        common = os.path.commonpath([os.path.realpath(path), real_parent])
    except ValueError:
        return False
    return common == real_parent


def verify_production_bundle(
    bundle_dir: Path | None,
    *,
    expected_sha256: dict[str, str] | None = None,
    required_deliverables: tuple[str, ...] = REQUIRED_DELIVERABLES,
) -> dict[str, Any]:
    """Verify all 6 required production deliverables exist, are non-empty, and match SHA-256s."""
    if bundle_dir is None:
        return {
            "complete": False,
            "present_count": 0,
            "required_count": len(required_deliverables),
            "missing_files": list(required_deliverables),
            "empty_files": [],
            "hash_mismatches": [],
            "files": {
                name: {"present": False, "size_bytes": 0, "sha256": None, "sha256_match": None}
                for name in required_deliverables
            },
            "reasons": ["production_bundle_dir_missing"],
        }

    bundle_dir = Path(bundle_dir)
    if not bundle_dir.is_dir():
        return {
            "complete": False,
            "present_count": 0,
            "required_count": len(required_deliverables),
            "missing_files": list(required_deliverables),
            "empty_files": [],
            "hash_mismatches": [],
            "files": {
                name: {"present": False, "size_bytes": 0, "sha256": None, "sha256_match": None}
                for name in required_deliverables
            },
            "reasons": ["production_bundle_dir_missing"],
        }

    expected: dict[str, str] = {}
    manifest_path = bundle_dir / "manifest.json"
    reasons: list[str] = []
    if expected_sha256 is not None:
        expected = {str(k): str(v).lower() for k, v in expected_sha256.items()}
    elif manifest_path.is_file():
        try:
            manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            reasons.append("production_bundle_manifest_malformed")
            manifest = None
        if isinstance(manifest, dict):
            raw_hashes = manifest.get("sha256") or manifest.get("files") or {}
            if isinstance(raw_hashes, dict):
                for fname, val in raw_hashes.items():
                    if isinstance(val, str):
                        expected[str(fname)] = val.lower()
                    elif isinstance(val, dict) and isinstance(val.get("sha256"), str):
                        expected[str(fname)] = val["sha256"].lower()

    files_info: dict[str, dict[str, Any]] = {}
    missing_files: list[str] = []
    empty_files: list[str] = []
    hash_mismatches: list[str] = []
    present_count = 0

    for name in required_deliverables:
        fpath = bundle_dir / name
        if not fpath.is_file() or not _is_within(fpath, bundle_dir):
            missing_files.append(name)
            reasons.append(f"missing_deliverable:{name}")
            files_info[name] = {
                "present": False,
                "size_bytes": 0,
                "sha256": None,
                "sha256_match": None,
            }
            continue
        size = fpath.stat().st_size
        if size <= 0:
            empty_files.append(name)
            reasons.append(f"empty_deliverable:{name}")
            files_info[name] = {
                "present": True,
                "size_bytes": 0,
                "sha256": sha256_file(fpath),
                "sha256_match": False if name in expected else None,
            }
            continue
        present_count += 1
        digest = sha256_file(fpath)
        sha_match: bool | None = None
        if name in expected:
            sha_match = digest == expected[name]
            if not sha_match:
                hash_mismatches.append(name)
                reasons.append(f"deliverable_sha256_mismatch:{name}")
        files_info[name] = {
            "present": True,
            "size_bytes": size,
            "sha256": digest,
            "sha256_match": sha_match,
        }

    complete = (
        len(missing_files) == 0
        and len(empty_files) == 0
        and len(hash_mismatches) == 0
        and len(reasons) == 0
    )
    return {
        "complete": complete,
        "present_count": present_count,
        "required_count": len(required_deliverables),
        "missing_files": missing_files,
        "empty_files": empty_files,
        "hash_mismatches": hash_mismatches,
        "files": files_info,
        "reasons": reasons,
    }


# ---------------------------------------------------------------------------
# Judge config, board evaluation, and head-to-head parity comparison
# ---------------------------------------------------------------------------

def build_judge_config(
    *,
    kicad_version: str = REQUIRED_KICAD_VERSION,
    pricing: dict[str, Any] | None = None,
    drc_flags: tuple[str, ...] | list[str] = DEFAULT_DRC_FLAGS,
    erc_flags: tuple[str, ...] | list[str] = DEFAULT_ERC_FLAGS,
    required_deliverables: tuple[str, ...] | list[str] = REQUIRED_DELIVERABLES,
) -> dict[str, Any]:
    """Build canonical, hash-pinned judge configuration."""
    pricing_cfg = pricing if pricing is not None else load_pricing_config(None)
    core = {
        "drc_flags": list(drc_flags),
        "drc_open_cap": DRC_OPEN_CAP,
        "drc_type_cap": DRC_TYPE_CAP,
        "erc_flags": list(erc_flags),
        "erc_type_cap": ERC_TYPE_CAP,
        "kicad_version": str(kicad_version),
        "pricing_rates_sha256": pricing_cfg["rates_sha256"],
        "pricing_version": pricing_cfg["pricing_version"],
        "required_deliverables": list(required_deliverables),
    }
    return {
        **core,
        "judge_config_sha256": sha256_bytes(canonical_json(core).encode("utf-8")),
    }


def evaluate_board_run(
    *,
    arm: str,
    brief: dict[str, Any],
    model_id: str,
    timing_mode: str,
    transcript_stats: dict[str, Any],
    pricing: dict[str, Any],
    drc: dict[str, Any],
    erc: dict[str, Any],
    readable_part_names: dict[str, Any],
    production_bundle: dict[str, Any],
    wall_time_s: float | None = None,
    brief_sha256_override: str | None = None,
) -> dict[str, Any]:
    """Score one board run for one arm with fail-closed kill criteria."""
    if timing_mode not in ALLOWED_TIMING_MODES:
        raise BenchmarkError(f"Invalid timing_mode: {timing_mode!r}")

    effective_brief_sha = brief_sha256_override or brief["brief_sha256"]
    effective_wall_s = wall_time_s if wall_time_s is not None else transcript_stats.get("wall_time_s")
    if effective_wall_s is None or not _is_number(effective_wall_s) or float(effective_wall_s) < 0.0:
        effective_wall_s = None

    normalized_cost_usd = compute_normalized_cost(
        model_id=model_id,
        prompt_tokens=transcript_stats["prompt_tokens"],
        completion_tokens=transcript_stats["completion_tokens"],
        cached_tokens=transcript_stats["cached_tokens"],
        pricing=pricing,
    )

    failure_reasons: list[str] = []

    if effective_wall_s is None:
        failure_reasons.append("wall_time_missing")

    # Fail-closed DRC gate
    if not drc.get("complete"):
        failure_reasons.extend(drc.get("reasons") or ["drc_incomplete"])
    else:
        if (drc.get("errors") or 0) > 0:
            failure_reasons.append(f"drc_errors:{drc['errors']}")
        if (drc.get("unconnected") or 0) > 0:
            failure_reasons.append(f"drc_unconnected:{drc['unconnected']}")
        if (drc.get("schematic_parity_errors") or 0) > 0:
            failure_reasons.append(f"drc_schematic_parity_errors:{drc['schematic_parity_errors']}")

    # Fail-closed ERC gate
    if not erc.get("complete"):
        failure_reasons.extend(erc.get("reasons") or ["erc_incomplete"])
    elif (erc.get("errors") or 0) > 0:
        failure_reasons.append(f"erc_errors:{erc['errors']}")

    # Fail-closed silkscreen report presence/validity gate
    if not readable_part_names.get("complete"):
        failure_reasons.extend(readable_part_names.get("reasons") or ["silkscreen_report_missing"])

    # Fail-closed 6-file production bundle gate
    if not production_bundle.get("complete"):
        failure_reasons.extend(production_bundle.get("reasons") or ["production_bundle_incomplete"])

    passed = len(failure_reasons) == 0

    return {
        "arm": arm,
        "brief_id": brief["brief_id"],
        "brief_sha256": effective_brief_sha,
        "model_id": model_id,
        "timing_mode": timing_mode,
        "speed_claim_valid": timing_mode == "live_exclusive",
        "wall_time_s": round(float(effective_wall_s), 6) if effective_wall_s is not None else None,
        "tool_call_count": transcript_stats["tool_call_count"],
        "failed_tool_call_count": transcript_stats["failed_tool_call_count"],
        "tool_breakdown": transcript_stats["tool_breakdown"],
        "prompt_tokens": transcript_stats["prompt_tokens"],
        "completion_tokens": transcript_stats["completion_tokens"],
        "cached_tokens": transcript_stats["cached_tokens"],
        "total_tokens": transcript_stats["total_tokens"],
        "normalized_cost_usd": normalized_cost_usd,
        "transcript_sha256": transcript_stats["transcript_sha256"],
        "drc": drc,
        "erc": erc,
        "readable_part_names": readable_part_names,
        "production_bundle": production_bundle,
        "passed": passed,
        "failure_reasons": failure_reasons,
    }


def _summarize_arm(arm_name: str, boards: list[dict[str, Any]], timing_mode: str) -> dict[str, Any]:
    total_boards = len(boards)
    passed_boards = sum(1 for b in boards if b["passed"])
    wall_times = [b["wall_time_s"] for b in boards if b["wall_time_s"] is not None]
    total_wall = round(sum(wall_times), 6) if len(wall_times) == total_boards and total_boards > 0 else None
    median_wall = round(statistics.median(wall_times), 6) if wall_times else None

    total_tool_calls = sum(b["tool_call_count"] for b in boards)
    total_failed_tool_calls = sum(b["failed_tool_call_count"] for b in boards)
    total_prompt = sum(b["prompt_tokens"] for b in boards)
    total_completion = sum(b["completion_tokens"] for b in boards)
    total_cached = sum(b["cached_tokens"] for b in boards)
    total_cost = round(sum(b["normalized_cost_usd"] for b in boards), 6)

    drc_complete = sum(1 for b in boards if b["drc"]["complete"])
    drc_errors = sum(b["drc"]["errors"] for b in boards if b["drc"]["errors"] is not None)
    drc_warnings = sum(b["drc"]["warnings"] for b in boards if b["drc"]["warnings"] is not None)
    drc_unconnected = sum(b["drc"]["unconnected"] for b in boards if b["drc"]["unconnected"] is not None)

    erc_complete = sum(1 for b in boards if b["erc"]["complete"])
    erc_errors = sum(b["erc"]["errors"] for b in boards if b["erc"]["errors"] is not None)
    erc_warnings = sum(b["erc"]["warnings"] for b in boards if b["erc"]["warnings"] is not None)

    silk_complete = sum(1 for b in boards if b["readable_part_names"]["complete"])
    silk_readable = sum(
        b["readable_part_names"]["readable_count"]
        for b in boards
        if b["readable_part_names"]["readable_count"] is not None
    )
    silk_total = sum(
        b["readable_part_names"]["total_count"]
        for b in boards
        if b["readable_part_names"]["total_count"] is not None
    )
    silk_pct = round(100.0 * silk_readable / silk_total, 2) if silk_total > 0 else None

    bundles_complete = sum(1 for b in boards if b["production_bundle"]["complete"])

    return {
        "arm": arm_name,
        "timing_mode": timing_mode,
        "speed_claim_valid": timing_mode == "live_exclusive",
        "boards_total": total_boards,
        "boards_passed": passed_boards,
        "pass_rate_pct": round(100.0 * passed_boards / total_boards, 2) if total_boards > 0 else 0.0,
        "total_wall_time_s": total_wall,
        "median_wall_time_s": median_wall,
        "total_tool_calls": total_tool_calls,
        "total_failed_tool_calls": total_failed_tool_calls,
        "mean_tool_calls": round(total_tool_calls / total_boards, 2) if total_boards > 0 else 0.0,
        "prompt_tokens": total_prompt,
        "completion_tokens": total_completion,
        "cached_tokens": total_cached,
        "total_tokens": total_prompt + total_completion,
        "normalized_cost_usd": total_cost,
        "drc_complete_boards": drc_complete,
        "drc_errors_total": drc_errors,
        "drc_warnings_total": drc_warnings,
        "drc_unconnected_total": drc_unconnected,
        "erc_complete_boards": erc_complete,
        "erc_errors_total": erc_errors,
        "erc_warnings_total": erc_warnings,
        "silkscreen_complete_boards": silk_complete,
        "readable_part_names_count": silk_readable,
        "readable_part_names_total": silk_total,
        "readable_part_names_pct": silk_pct,
        "production_bundles_complete": bundles_complete,
    }


def _pct_reduction(hr_val: float, base_val: float) -> float | None:
    if base_val <= 0:
        return None
    return round(100.0 * (base_val - hr_val) / base_val, 2)


def compare_arms(
    brief_suite: dict[str, Any],
    hyperroute_arm: dict[str, Any],
    baseline_arm: dict[str, Any],
) -> dict[str, Any]:
    """Enforce strict head-to-head parity and produce the canonical comparison report."""
    for label, arm in ((ARM_HYPERROUTE, hyperroute_arm), (ARM_BASELINE, baseline_arm)):
        if not isinstance(arm, dict):
            raise ParityError(f"Arm '{label}' payload must be a dict")
        if arm.get("arm") != label:
            raise ParityError(f"Expected arm '{label}', got {arm.get('arm')!r}")

    # 1. Identical model ID
    hr_model = hyperroute_arm.get("model_id")
    base_model = baseline_arm.get("model_id")
    if not hr_model or hr_model != base_model:
        raise ParityError(f"Model ID mismatch between arms: {hr_model!r} vs {base_model!r}")

    # 2. Identical judge configuration
    hr_judge = hyperroute_arm.get("judge_config") or {}
    base_judge = baseline_arm.get("judge_config") or {}
    if (
        not hr_judge.get("judge_config_sha256")
        or hr_judge.get("judge_config_sha256") != base_judge.get("judge_config_sha256")
        or canonical_json(hr_judge) != canonical_json(base_judge)
    ):
        raise ParityError("Judge configuration mismatch between hyperroute_mcp and kicad_mcp_baseline")

    # 3. Identical timing mode
    hr_timing = hyperroute_arm.get("timing_mode")
    base_timing = baseline_arm.get("timing_mode")
    if hr_timing not in ALLOWED_TIMING_MODES or hr_timing != base_timing:
        raise ParityError(f"Timing mode mismatch between arms: {hr_timing!r} vs {base_timing!r}")

    # 4. Identical brief set & identical brief SHA-256 (matching verified brief suite)
    hr_list = hyperroute_arm.get("boards", [])
    base_list = baseline_arm.get("boards", [])
    hr_boards = {b["brief_id"]: b for b in hr_list}
    base_boards = {b["brief_id"]: b for b in base_list}
    if len(hr_boards) != len(hr_list) or len(base_boards) != len(base_list):
        raise ParityError("Duplicate brief_id detected in arm results")
    if not hr_boards or set(hr_boards.keys()) != set(base_boards.keys()):
        raise ParityError(
            f"Brief set mismatch: {sorted(hr_boards.keys())} vs {sorted(base_boards.keys())}"
        )

    suite_by_id = brief_suite["by_id"]
    ordered_ids = [b["brief_id"] for b in brief_suite["briefs"] if b["brief_id"] in hr_boards]
    extra_ids = sorted(set(hr_boards.keys()) - set(ordered_ids))
    if extra_ids:
        raise ParityError(f"Unknown brief_id(s) not in verified brief suite: {', '.join(extra_ids)}")

    per_board: list[dict[str, Any]] = []
    ordered_hr: list[dict[str, Any]] = []
    ordered_base: list[dict[str, Any]] = []

    for bid in ordered_ids:
        hb = hr_boards[bid]
        bb = base_boards[bid]
        expected_sha = suite_by_id[bid]["brief_sha256"]
        if hb["brief_sha256"] != expected_sha or bb["brief_sha256"] != expected_sha:
            raise ParityError(
                f"Brief SHA-256 mismatch for '{bid}': "
                f"suite={expected_sha}, hyperroute={hb['brief_sha256']}, baseline={bb['brief_sha256']}"
            )
        if hb["model_id"] != hr_model or bb["model_id"] != base_model:
            raise ParityError(f"Per-board model_id mismatch on '{bid}'")
        if hb["timing_mode"] != hr_timing or bb["timing_mode"] != base_timing:
            raise ParityError(f"Per-board timing_mode mismatch on '{bid}'")

        ordered_hr.append(hb)
        ordered_base.append(bb)

        wall_delta = (
            round(hb["wall_time_s"] - bb["wall_time_s"], 6)
            if hb["wall_time_s"] is not None and bb["wall_time_s"] is not None
            else None
        )
        hr_pct = hb["readable_part_names"]["readable_pct"]
        base_pct = bb["readable_part_names"]["readable_pct"]
        readable_delta = round(hr_pct - base_pct, 2) if hr_pct is not None and base_pct is not None else None

        per_board.append({
            "brief_id": bid,
            "brief_sha256": expected_sha,
            ARM_HYPERROUTE: hb,
            ARM_BASELINE: bb,
            "delta": {
                "wall_time_s": wall_delta,
                "tool_call_count": hb["tool_call_count"] - bb["tool_call_count"],
                "tool_calls_reduction_pct": _pct_reduction(hb["tool_call_count"], bb["tool_call_count"]),
                "total_tokens": hb["total_tokens"] - bb["total_tokens"],
                "normalized_cost_usd": round(hb["normalized_cost_usd"] - bb["normalized_cost_usd"], 6),
                "cost_reduction_pct": _pct_reduction(hb["normalized_cost_usd"], bb["normalized_cost_usd"]),
                "readable_pct_delta": readable_delta,
                "both_passed": hb["passed"] and bb["passed"],
                "hyperroute_only_passed": hb["passed"] and not bb["passed"],
                "baseline_only_passed": bb["passed"] and not hb["passed"],
            },
        })

    hr_summary = _summarize_arm(ARM_HYPERROUTE, ordered_hr, hr_timing)
    base_summary = _summarize_arm(ARM_BASELINE, ordered_base, base_timing)

    summary_delta = {
        "pass_rate_pct_delta": round(hr_summary["pass_rate_pct"] - base_summary["pass_rate_pct"], 2),
        "tool_calls_delta": hr_summary["total_tool_calls"] - base_summary["total_tool_calls"],
        "tool_calls_reduction_pct": _pct_reduction(
            hr_summary["total_tool_calls"], base_summary["total_tool_calls"]
        ),
        "total_tokens_delta": hr_summary["total_tokens"] - base_summary["total_tokens"],
        "cost_delta_usd": round(
            hr_summary["normalized_cost_usd"] - base_summary["normalized_cost_usd"], 6
        ),
        "cost_reduction_pct": _pct_reduction(
            hr_summary["normalized_cost_usd"], base_summary["normalized_cost_usd"]
        ),
        "readable_part_names_pct_delta": (
            round(
                hr_summary["readable_part_names_pct"] - base_summary["readable_part_names_pct"], 2
            )
            if hr_summary["readable_part_names_pct"] is not None
            and base_summary["readable_part_names_pct"] is not None
            else None
        ),
    }

    return {
        "schema_version": SCHEMA_VERSION,
        "suite": {
            "suite_id": brief_suite["suite_id"],
            "suite_version": brief_suite["suite_version"],
            "suite_sha256": brief_suite["suite_sha256"],
            "board_count": len(ordered_ids),
        },
        "model_id": hr_model,
        "timing_mode": hr_timing,
        "speed_claim_valid": hr_timing == "live_exclusive",
        "judge_config": hr_judge,
        "summary": {
            ARM_HYPERROUTE: hr_summary,
            ARM_BASELINE: base_summary,
            "delta": summary_delta,
        },
        "boards": per_board,
    }


# ---------------------------------------------------------------------------
# Deterministic Markdown & JSON rendering + leak-checked writing
# ---------------------------------------------------------------------------

def _fmt_opt(val: Any, fmt: str = "{}") -> str:
    if val is None:
        return "n/a"
    return fmt.format(val)


def render_markdown(report: dict[str, Any]) -> str:
    """Render deterministic Markdown comparison tables from a redacted report."""
    suite = report["suite"]
    judge = report["judge_config"]
    hr_s = report["summary"][ARM_HYPERROUTE]
    bs_s = report["summary"][ARM_BASELINE]
    delta = report["summary"]["delta"]
    timing_note = (
        "exclusive live timing slot"
        if report["speed_claim_valid"]
        else f"`{report['timing_mode']}` (no exclusive speed claim)"
    )

    lines = [
        "# Prompt-to-Production MCP Agent Benchmark Report",
        "",
        f"- **Brief suite:** `{suite['suite_id']}` v{suite['suite_version']} (`{suite['suite_sha256'][:12]}`)",
        f"- **Model ID:** `{report['model_id']}` (pricing `{judge['pricing_version']}`)",
        f"- **KiCad judge:** `{judge['kicad_version']}` (`{judge['judge_config_sha256'][:12]}`)",
        f"- **Timing mode:** {timing_note}",
        "",
        "## Summary (`hyperroute_mcp` vs `kicad_mcp_baseline`)",
        "",
        "| Metric | `hyperroute_mcp` | `kicad_mcp_baseline` | Delta |",
        "| --- | ---: | ---: | ---: |",
        f"| Pass rate | {hr_s['boards_passed']}/{hr_s['boards_total']} ({hr_s['pass_rate_pct']:.2f}%) "
        f"| {bs_s['boards_passed']}/{bs_s['boards_total']} ({bs_s['pass_rate_pct']:.2f}%) "
        f"| {delta['pass_rate_pct_delta']:+.2f}% |",
        f"| Total wall time (s) [{report['timing_mode']}] | {_fmt_opt(hr_s['total_wall_time_s'], '{:.2f}')} "
        f"| {_fmt_opt(bs_s['total_wall_time_s'], '{:.2f}')} | - |",
        f"| Total tool calls (failed) | {hr_s['total_tool_calls']} ({hr_s['total_failed_tool_calls']}) "
        f"| {bs_s['total_tool_calls']} ({bs_s['total_failed_tool_calls']}) "
        f"| {delta['tool_calls_delta']:+d} ({_fmt_opt(delta['tool_calls_reduction_pct'], '{:.1f}%')} saved) |",
        f"| Total tokens | {hr_s['total_tokens']} | {bs_s['total_tokens']} | {delta['total_tokens_delta']:+d} |",
        f"| Normalized cost (USD) | ${hr_s['normalized_cost_usd']:.4f} "
        f"| ${bs_s['normalized_cost_usd']:.4f} "
        f"| ${delta['cost_delta_usd']:+.4f} ({_fmt_opt(delta['cost_reduction_pct'], '{:.1f}%')} saved) |",
        f"| KiCad DRC errors / open | {hr_s['drc_errors_total']} / {hr_s['drc_unconnected_total']} "
        f"| {bs_s['drc_errors_total']} / {bs_s['drc_unconnected_total']} | - |",
        f"| KiCad ERC errors | {hr_s['erc_errors_total']} | {bs_s['erc_errors_total']} | - |",
        f"| Readable part names | {hr_s['readable_part_names_count']}/{hr_s['readable_part_names_total']} "
        f"({_fmt_opt(hr_s['readable_part_names_pct'], '{:.2f}%')}) "
        f"| {bs_s['readable_part_names_count']}/{bs_s['readable_part_names_total']} "
        f"({_fmt_opt(bs_s['readable_part_names_pct'], '{:.2f}%')}) "
        f"| {_fmt_opt(delta['readable_part_names_pct_delta'], '{:+.2f}%')} |",
        f"| Complete 6-file bundles | {hr_s['production_bundles_complete']}/{hr_s['boards_total']} "
        f"| {bs_s['production_bundles_complete']}/{bs_s['boards_total']} | - |",
        "",
        "## Per-Board Results",
        "",
        "| Brief | Arm | Pass | Time (s) | Tools (Fail) | Tokens | Cost (USD) | DRC (E/W/O) | ERC (E/W) | Readable | Bundle |",
        "| --- | --- | :---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
    ]

    failures: list[str] = []
    for row in report["boards"]:
        bid = row["brief_id"]
        for arm_key in (ARM_HYPERROUTE, ARM_BASELINE):
            b = row[arm_key]
            drc = b["drc"]
            erc = b["erc"]
            silk = b["readable_part_names"]
            bnd = b["production_bundle"]
            drc_str = (
                f"{drc['errors']}/{drc['warnings']}/{drc['unconnected']}"
                if drc["complete"]
                else "INCOMPLETE"
            )
            erc_str = (
                f"{erc['errors']}/{erc['warnings']}"
                if erc["complete"]
                else "INCOMPLETE"
            )
            silk_str = (
                f"{silk['readable_count']}/{silk['total_count']} ({silk['readable_pct']:.1f}%)"
                if silk["complete"]
                else "MISSING"
            )
            bnd_str = f"{bnd['present_count']}/{bnd['required_count']}" + ("" if bnd["complete"] else "!")
            lines.append(
                f"| `{bid}` | `{arm_key}` | {'PASS' if b['passed'] else 'FAIL'} "
                f"| {_fmt_opt(b['wall_time_s'], '{:.2f}')} "
                f"| {b['tool_call_count']} ({b['failed_tool_call_count']}) "
                f"| {b['total_tokens']} | ${b['normalized_cost_usd']:.4f} "
                f"| {drc_str} | {erc_str} | {silk_str} | {bnd_str} |"
            )
            if not b["passed"]:
                failures.append(f"- `{bid}` (`{arm_key}`): {', '.join(b['failure_reasons'])}")

    if failures:
        lines.extend(["", "## Fail-Closed Failure Reasons", ""] + failures)

    return "\n".join(lines) + "\n"


def write_report(
    report: dict[str, Any],
    json_out: Path | None = None,
    md_out: Path | None = None,
) -> tuple[str, str]:
    """Redact, leak-check, serialize, and optionally write JSON and Markdown reports."""
    redacted = redact_data(report)
    json_text = pretty_json(redacted)
    md_text = render_markdown(redacted)
    assert_no_secret_leaks(json_text, context="JSON report")
    assert_no_secret_leaks(md_text, context="Markdown report")

    if json_out is not None:
        json_out = Path(json_out)
        json_out.parent.mkdir(parents=True, exist_ok=True)
        json_out.write_text(json_text, encoding="utf-8", newline="\n")
    if md_out is not None:
        md_out = Path(md_out)
        md_out.parent.mkdir(parents=True, exist_ok=True)
        md_out.write_text(md_text, encoding="utf-8", newline="\n")
    return json_text, md_text


# ---------------------------------------------------------------------------
# Replay mode & Live orchestration mode
# ---------------------------------------------------------------------------

def _resolve_path(base_dir: Path, raw_path: Any) -> Path | None:
    if raw_path is None:
        return None
    p = Path(str(raw_path))
    return p if p.is_absolute() else (base_dir / p)


def _load_replay_arm(
    arm_name: str,
    arm_spec: dict[str, Any],
    base_dir: Path,
    brief_suite: dict[str, Any],
    pricing: dict[str, Any],
    default_model_id: str | None,
    default_judge: dict[str, Any],
    redacted_transcripts_dir: Path | None,
) -> dict[str, Any]:
    model_id = arm_spec.get("model_id") or default_model_id
    if not isinstance(model_id, str) or not model_id.strip():
        raise ParityError(f"Replay arm '{arm_name}' missing model_id")

    # Respect per-arm judge overrides so parity checks catch judge drift!
    if "judge_config" in arm_spec and isinstance(arm_spec["judge_config"], dict):
        jc_raw = arm_spec["judge_config"]
        judge_cfg = build_judge_config(
            kicad_version=jc_raw.get("kicad_version", default_judge["kicad_version"]),
            pricing=pricing,
            drc_flags=jc_raw.get("drc_flags", default_judge["drc_flags"]),
            erc_flags=jc_raw.get("erc_flags", default_judge["erc_flags"]),
            required_deliverables=jc_raw.get("required_deliverables", default_judge["required_deliverables"]),
        )
    else:
        judge_cfg = default_judge

    timing_mode = arm_spec.get("timing_mode", "replay")
    if timing_mode != "replay":
        raise BenchmarkError(
            f"Replay mode requires timing_mode='replay', got {timing_mode!r} for '{arm_name}'"
        )

    runs = arm_spec.get("runs")
    if not isinstance(runs, list) or not runs:
        raise BenchmarkError(f"Replay arm '{arm_name}' must contain a non-empty 'runs' list")

    boards: list[dict[str, Any]] = []
    suite_by_id = brief_suite["by_id"]

    for entry in runs:
        if not isinstance(entry, dict):
            raise BenchmarkError(f"Replay run entry in '{arm_name}' must be an object")
        bid = entry.get("brief_id")
        if bid not in suite_by_id:
            raise ParityError(f"Unknown brief_id '{bid}' in arm '{arm_name}'")
        brief = suite_by_id[bid]

        transcript_path = _resolve_path(base_dir, entry.get("transcript"))
        if transcript_path is None:
            raise BenchmarkError(f"Replay run '{arm_name}/{bid}' missing transcript path")
        tstats = parse_transcript_jsonl(transcript_path)

        if redacted_transcripts_dir is not None:
            dst = redacted_transcripts_dir / arm_name / f"{bid}.jsonl"
            export_redacted_transcript(transcript_path, dst)

        brief_sha_override = entry.get("brief_sha256") or tstats["meta"].get("brief_sha256")
        drc_path = _resolve_path(base_dir, entry.get("drc_json"))
        erc_path = _resolve_path(base_dir, entry.get("erc_json"))
        silk_path = _resolve_path(base_dir, entry.get("silkscreen_json"))
        pcb_path = _resolve_path(base_dir, entry.get("pcb_path"))
        bundle_dir = _resolve_path(base_dir, entry.get("bundle_dir"))

        drc_eval = evaluate_drc_report(drc_path, expected_kicad_version=judge_cfg["kicad_version"])
        erc_eval = evaluate_erc_report(erc_path, expected_kicad_version=judge_cfg["kicad_version"])
        min_silk_pct = float(brief["electrical_constraints"].get("min_readable_silkscreen_pct", 95.0))
        silk_eval = evaluate_silkscreen_report(
            silk_path, pcb_path=pcb_path, min_readable_pct=min_silk_pct
        )
        bundle_eval = verify_production_bundle(
            bundle_dir,
            expected_sha256=entry.get("expected_deliverable_sha256"),
        )

        boards.append(
            evaluate_board_run(
                arm=arm_name,
                brief=brief,
                model_id=entry.get("model_id") or model_id,
                timing_mode="replay",
                transcript_stats=tstats,
                pricing=pricing,
                drc=drc_eval,
                erc=erc_eval,
                readable_part_names=silk_eval,
                production_bundle=bundle_eval,
                wall_time_s=entry.get("wall_time_s"),
                brief_sha256_override=brief_sha_override,
            )
        )

    return {
        "arm": arm_name,
        "model_id": model_id,
        "timing_mode": "replay",
        "judge_config": judge_cfg,
        "boards": boards,
    }


def run_replay(
    manifest_path: Path,
    *,
    briefs_path: Path = DEFAULT_BRIEFS_PATH,
    pricing_path: Path | None = None,
    json_out: Path | None = None,
    md_out: Path | None = None,
    redacted_transcripts_dir: Path | None = None,
) -> dict[str, Any]:
    """Run deterministic offline replay from a manifest JSON file."""
    manifest_path = Path(manifest_path)
    if not manifest_path.is_file():
        raise BenchmarkError(f"Replay manifest not found: {manifest_path}")
    try:
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    except ValueError as exc:
        raise BenchmarkError(f"Invalid replay manifest JSON: {exc}") from exc
    if not isinstance(manifest, dict):
        raise BenchmarkError("Replay manifest root must be a JSON object")

    brief_suite = load_brief_suite(briefs_path)
    pricing = load_pricing_config(pricing_path)
    default_judge = build_judge_config(
        kicad_version=str(manifest.get("kicad_version", REQUIRED_KICAD_VERSION)),
        pricing=pricing,
    )
    default_model_id = manifest.get("model_id")
    arms_spec = manifest.get("arms")
    if not isinstance(arms_spec, dict) or ARM_HYPERROUTE not in arms_spec or ARM_BASELINE not in arms_spec:
        raise BenchmarkError(
            f"Replay manifest must define 'arms' with both '{ARM_HYPERROUTE}' and '{ARM_BASELINE}'"
        )

    base_dir = manifest_path.parent
    hr_arm = _load_replay_arm(
        ARM_HYPERROUTE,
        arms_spec[ARM_HYPERROUTE],
        base_dir,
        brief_suite,
        pricing,
        default_model_id,
        default_judge,
        redacted_transcripts_dir,
    )
    base_arm = _load_replay_arm(
        ARM_BASELINE,
        arms_spec[ARM_BASELINE],
        base_dir,
        brief_suite,
        pricing,
        default_model_id,
        default_judge,
        redacted_transcripts_dir,
    )

    report = compare_arms(brief_suite, hr_arm, base_arm)
    write_report(report, json_out=json_out, md_out=md_out)
    return redact_data(report)


def _format_cmd_template(template: list[str], mapping: dict[str, str]) -> list[str]:
    return [tok.format(**mapping) for tok in template]


def _parse_cmd_arg(raw: str | list[str]) -> list[str]:
    if isinstance(raw, list):
        return [str(x) for x in raw]
    stripped = raw.strip()
    if stripped.startswith("["):
        parsed = json.loads(stripped)
        if not isinstance(parsed, list) or not all(isinstance(x, str) for x in parsed):
            raise BenchmarkError("Command JSON must be a list of strings")
        return parsed
    tokens = shlex.split(stripped)
    if not tokens:
        raise BenchmarkError("Command template cannot be empty")
    return tokens


def _find_first_file(directory: Path, suffix: str) -> Path | None:
    if not directory.is_dir():
        return None
    matches = sorted(p for p in directory.iterdir() if p.is_file() and p.suffix == suffix)
    return matches[0] if matches else None


def run_live(
    *,
    hyperroute_cmd: str | list[str],
    baseline_cmd: str | list[str],
    model_id: str,
    work_dir: Path,
    briefs_path: Path = DEFAULT_BRIEFS_PATH,
    brief_ids: list[str] | None = None,
    pricing_path: Path | None = None,
    timing_mode: str = "live_in_use",
    kicad_cli: str | None = None,
    timeout_s: int = 600,
    json_out: Path | None = None,
    md_out: Path | None = None,
) -> dict[str, Any]:
    """Run live head-to-head orchestration of both MCP arms and independent KiCad 10.0.9 judging."""
    if timing_mode not in ("live_in_use", "live_exclusive"):
        raise BenchmarkError("Live mode requires timing_mode 'live_in_use' or 'live_exclusive'")
    if not isinstance(model_id, str) or not model_id.strip():
        raise BenchmarkError("Live mode requires a non-empty model_id")

    cli = detect_kicad_cli(kicad_cli)
    if not cli:
        raise BenchmarkError("kicad-cli not found; live mode requires independent KiCad 10.0.9 judging")
    kicad_ver = _ensure_kicad_version(cli, REQUIRED_KICAD_VERSION)

    brief_suite = load_brief_suite(briefs_path)
    pricing = load_pricing_config(pricing_path)
    judge_cfg = build_judge_config(kicad_version=kicad_ver, pricing=pricing)

    hr_template = _parse_cmd_arg(hyperroute_cmd)
    base_template = _parse_cmd_arg(baseline_cmd)

    if brief_ids:
        unknown = [bid for bid in brief_ids if bid not in brief_suite["by_id"]]
        if unknown:
            raise BenchmarkError(f"Unknown brief_id(s): {', '.join(unknown)}")
        selected_briefs = [brief_suite["by_id"][bid] for bid in brief_ids]
    else:
        selected_briefs = list(brief_suite["briefs"])

    work_dir = Path(work_dir)
    work_dir.mkdir(parents=True, exist_ok=True)

    arm_results: dict[str, list[dict[str, Any]]] = {ARM_HYPERROUTE: [], ARM_BASELINE: []}

    for brief in selected_briefs:
        bid = brief["brief_id"]
        for arm_name, template in ((ARM_HYPERROUTE, hr_template), (ARM_BASELINE, base_template)):
            run_dir = work_dir / arm_name / bid
            bundle_dir = run_dir / "bundle"
            run_dir.mkdir(parents=True, exist_ok=True)
            bundle_dir.mkdir(parents=True, exist_ok=True)

            brief_file = run_dir / "brief.json"
            brief_file.write_text(pretty_json(brief), encoding="utf-8", newline="\n")
            transcript_file = run_dir / "transcript.jsonl"

            cmd = _format_cmd_template(
                template,
                {
                    "arm": arm_name,
                    "brief_id": bid,
                    "brief_json": str(brief_file),
                    "brief_sha256": brief["brief_sha256"],
                    "out_dir": str(run_dir),
                    "bundle_dir": str(bundle_dir),
                    "transcript": str(transcript_file),
                    "model_id": model_id,
                },
            )
            t0 = time.monotonic()
            proc = subprocess.run(
                cmd,
                cwd=str(run_dir),
                capture_output=True,
                text=True,
                check=False,
                timeout=timeout_s,
            )
            elapsed_s = round(time.monotonic() - t0, 6)

            if proc.returncode != 0 or not transcript_file.is_file():
                tstats = {
                    "meta": {},
                    "event_count": 0,
                    "tool_call_count": 0,
                    "failed_tool_call_count": 0,
                    "tool_breakdown": {},
                    "prompt_tokens": 0,
                    "completion_tokens": 0,
                    "cached_tokens": 0,
                    "total_tokens": 0,
                    "wall_time_s": elapsed_s,
                    "transcript_sha256": sha256_bytes(b""),
                }
            else:
                tstats = parse_transcript_jsonl(transcript_file)
                export_redacted_transcript(transcript_file, run_dir / "transcript.redacted.jsonl")

            # Independent KiCad 10.0.9 judging (never trusting agent self-reported DRC/ERC)
            pcb_path = _find_first_file(run_dir, ".kicad_pcb")
            sch_path = _find_first_file(run_dir, ".kicad_sch")

            drc_eval = (
                run_kicad_drc(cli, pcb_path, run_dir / "judge_drc.json", expected_version=kicad_ver)
                if pcb_path is not None
                else evaluate_drc_report(None, expected_kicad_version=kicad_ver)
            )
            erc_eval = (
                run_kicad_erc(cli, sch_path, run_dir / "judge_erc.json", expected_version=kicad_ver)
                if sch_path is not None
                else evaluate_erc_report(None, expected_kicad_version=kicad_ver)
            )

            silk_report_path = run_dir / "silkscreen.json"
            min_silk_pct = float(brief["electrical_constraints"].get("min_readable_silkscreen_pct", 95.0))
            silk_eval = evaluate_silkscreen_report(
                silk_report_path if silk_report_path.is_file() else None,
                pcb_path=pcb_path,
                min_readable_pct=min_silk_pct,
            )
            bundle_eval = verify_production_bundle(bundle_dir)

            board_row = evaluate_board_run(
                arm=arm_name,
                brief=brief,
                model_id=model_id,
                timing_mode=timing_mode,
                transcript_stats=tstats,
                pricing=pricing,
                drc=drc_eval,
                erc=erc_eval,
                readable_part_names=silk_eval,
                production_bundle=bundle_eval,
                wall_time_s=elapsed_s,
                brief_sha256_override=tstats["meta"].get("brief_sha256"),
            )
            if proc.returncode != 0:
                board_row["passed"] = False
                board_row["failure_reasons"].append(f"driver_exit_code:{proc.returncode}")
            elif not transcript_file.is_file():
                board_row["passed"] = False
                board_row["failure_reasons"].append("transcript_missing")

            arm_results[arm_name].append(board_row)

    hr_arm = {
        "arm": ARM_HYPERROUTE,
        "model_id": model_id,
        "timing_mode": timing_mode,
        "judge_config": judge_cfg,
        "boards": arm_results[ARM_HYPERROUTE],
    }
    base_arm = {
        "arm": ARM_BASELINE,
        "model_id": model_id,
        "timing_mode": timing_mode,
        "judge_config": judge_cfg,
        "boards": arm_results[ARM_BASELINE],
    }
    report = compare_arms(brief_suite, hr_arm, base_arm)
    write_report(report, json_out=json_out, md_out=md_out)
    return redact_data(report)


# ---------------------------------------------------------------------------
# CLI entry point
# ---------------------------------------------------------------------------

def _build_parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(
        description="End-to-end prompt-to-production MCP agent benchmark harness (Item 1112)."
    )
    ap.add_argument("--mode", choices=("replay", "live"), required=True,
                    help="Execution mode: deterministic offline replay or live head-to-head run.")
    ap.add_argument("--briefs", type=Path, default=DEFAULT_BRIEFS_PATH,
                    help="Path to versioned hardware brief suite JSON.")
    ap.add_argument("--pricing-config", type=Path, default=None,
                    help="Optional JSON file with versioned model token pricing rates.")
    ap.add_argument("--json-out", type=Path, default=None,
                    help="Output path for canonical redacted JSON report.")
    ap.add_argument("--md-out", type=Path, default=None,
                    help="Output path for redacted Markdown comparison report.")

    # Replay options
    ap.add_argument("--manifest", type=Path, default=None,
                    help="Replay manifest JSON path (required for --mode replay).")
    ap.add_argument("--redacted-transcripts-dir", type=Path, default=None,
                    help="Optional directory to write redacted JSONL transcript copies.")

    # Live options
    ap.add_argument("--model-id", default=None,
                    help="Model identifier shared identically by both arms (required for --mode live).")
    ap.add_argument("--hyperroute-cmd", default=None,
                    help="Command template for hyperroute_mcp arm (required for --mode live).")
    ap.add_argument("--baseline-cmd", default=None,
                    help="Command template for kicad_mcp_baseline arm (required for --mode live).")
    ap.add_argument("--work-dir", type=Path, default=None,
                    help="Isolated scratch directory for live arm outputs (required for --mode live).")
    ap.add_argument("--brief-ids", default=None,
                    help="Optional comma-separated subset of brief_ids for --mode live.")
    ap.add_argument("--timing-mode", choices=("live_in_use", "live_exclusive"), default="live_in_use",
                    help="Explicit live timing slot classification (default: live_in_use).")
    ap.add_argument("--kicad-cli", default=None,
                    help="Optional explicit path to kicad-cli 10.0.9.")
    ap.add_argument("--timeout-s", type=int, default=600,
                    help="Per-board timeout in seconds for live driver runs.")
    return ap


def main(argv: list[str] | None = None) -> int:
    ap = _build_parser()
    args = ap.parse_args(argv)
    try:
        if args.mode == "replay":
            if args.manifest is None:
                raise BenchmarkError("--manifest is required for --mode replay")
            report = run_replay(
                args.manifest,
                briefs_path=args.briefs,
                pricing_path=args.pricing_config,
                json_out=args.json_out,
                md_out=args.md_out,
                redacted_transcripts_dir=args.redacted_transcripts_dir,
            )
        else:
            if not (args.model_id and args.hyperroute_cmd and args.baseline_cmd and args.work_dir):
                raise BenchmarkError(
                    "--model-id, --hyperroute-cmd, --baseline-cmd, and --work-dir are required for --mode live"
                )
            selected = (
                [tok.strip() for tok in args.brief_ids.split(",") if tok.strip()]
                if args.brief_ids
                else None
            )
            report = run_live(
                hyperroute_cmd=args.hyperroute_cmd,
                baseline_cmd=args.baseline_cmd,
                model_id=args.model_id,
                work_dir=args.work_dir,
                briefs_path=args.briefs,
                brief_ids=selected,
                pricing_path=args.pricing_config,
                timing_mode=args.timing_mode,
                kicad_cli=args.kicad_cli,
                timeout_s=args.timeout_s,
                json_out=args.json_out,
                md_out=args.md_out,
            )
        if args.json_out is None and args.md_out is None:
            sys.stdout.write(pretty_json(report))
        return 0
    except BenchmarkError as exc:
        sys.stderr.write(f"error: {exc}\n")
        return 1


if __name__ == "__main__":  # pragma: no cover
    sys.exit(main())
