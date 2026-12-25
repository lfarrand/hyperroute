#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Clean-room part datasheet fetcher, deterministic local cache & reference auditor.

Plan Item 43 (Step T2 — PR 1 of 2):
  * Only --datasheet-dir needs the optional pypdf package (item 157).
  * Speaks the exact canonical schema_version == 1 JSON cache format shared with
    C++ `kr::PartDataCache` (`include/kr/part_data.hpp`, `src/part_data.cpp`).
  * Implements rate-limit-respecting adapters for:
      1. `pcbparts.dev` MCP JSON-RPC (`https://pcbparts.dev/mcp`)
      2. `zenode.ai` datasheet/citation HTTP API (`ZENODE_API_KEY` from env)
  * Supports `--offline` (zero network calls), `--audit <reference.json>`
    (Plan Item 43 `<= 2 / 50` mismatch & zero typical-as-max gate), and
    `--terms-summary`.
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass, field
from datetime import datetime, timezone
import hashlib
import json
import math
import os
from pathlib import Path
import re
import sys
import tempfile
import time
from typing import Any, Callable, Dict, Iterable, List, Optional, Sequence, Tuple
import urllib.error
import urllib.request

import layout_template

SCHEMA_VERSION = 1
DEFAULT_NEGATIVE_TTL_DAYS = 30
DEFAULT_PCBPARTS_URL = "https://pcbparts.dev/mcp"
DEFAULT_ZENODE_URL = "https://zenode.ai/api/v1"
DEFAULT_PCBPARTS_MAX_CALLS = 20
DEFAULT_DIGIKEY_MAX_CALLS = 5

VALID_QUALIFICATIONS = frozenset({
    "exact_max",
    "typical_only",
    "min_guaranteed",
    "nominal",
    "inferred_fallback",
    "unknown",
})

VALID_ROLES = frozenset({
    "unknown",
    "resistor",
    "capacitor",
    "inductor",
    "ferrite_bead",
    "fuse",
    "diode",
    "mosfet",
    "bjt",
    "ldo_regulator",
    "switching_regulator",
    "microcontroller",
    "fpga",
    "connector",
    "led",
    "crystal",
    "ic_other",
})

# (default_unit, require_non_negative, require_unit_interval, forbid_typical_only)
RATING_FIELD_SPECS: Dict[str, Tuple[str, bool, bool, bool]] = {
    "dc_resistance_ohm": ("ohm", True, False, False),
    "dropout_v": ("V", True, False, False),
    "efficiency_typical": ("ratio", True, True, False),
    "max_current_a": ("A", True, False, True),
    "max_power_w": ("W", True, False, True),
    "nominal_capacitance_f": ("F", True, False, False),
    "nominal_inductance_h": ("H", True, False, False),
    "nominal_resistance_ohm": ("ohm", True, False, False),
    "quiescent_current_a": ("A", True, False, False),
    "rated_voltage_v": ("V", True, False, True),
    "rds_on_max_ohm": ("ohm", True, False, True),
    "rms_current_a": ("A", True, False, False),
    "saturation_current_a": ("A", True, False, False),
    "t_ambient_max_c": ("C", False, False, True),
    "t_case_max_c": ("C", False, False, True),
    "t_j_max_c": ("C", False, False, True),
    "theta_ja_c_per_w": ("C/W", True, False, False),
    "theta_jb_c_per_w": ("C/W", True, False, False),
    "theta_jc_c_per_w": ("C/W", True, False, False),
    "v_in_max_v": ("V", False, False, False),
    "v_in_min_v": ("V", False, False, False),
    "v_out_nominal_v": ("V", False, False, False),
    "v_ref_v": ("V", False, False, False),
}

TERMS_SUMMARY_TEXT = """\
Part data providers. Checked 19 December 2026.

pcbparts.dev
  https://pcbparts.dev/terms.html
  https://pcbparts.dev/llms.txt
  Personal and commercial design use is free. No account is necessary.
  Do not crawl the service or bypass limits. Third-party rights still apply.
  Mouser and DigiKey share daily capacity across users. The usual limit per
  address is 300 combined lookups per UTC day. The service limits Mouser to
  25 requests per minute and DigiKey to 100. Stop on quota errors.
  The local defaults are 20 lookups, including at most 5 DigiKey lookups.
  These limits do not guarantee that a request is permitted.

zenode.ai
  https://zenode.ai/legal/terms
  https://platform.zenode.ai/docs/rate-limits
  https://platform.zenode.ai/docs/api/concepts/billing
  The API needs a key (ZENODE_API_KEY). The default REST limit is 60 requests
  per 60 seconds per key. A monthly cap also applies. Matching is free.
  Full records and AI tokens use paid allowances.
  Use is internal or limited to integrated applications. No bulk extraction
  or standalone redistribution. Storage beyond 24 hours needs written
  permission. This cache does not enforce expiry of positive records.
  Do not use Zenode for a persistent cache without that permission.
"""


# ---------------------------------------------------------------------------
# Canonical key normalization, hashing & strict JSON helpers
# ---------------------------------------------------------------------------


def _normalize_identity_token(value: Optional[str]) -> str:
    if not value:
        return ""
    parts = str(value).strip().split()
    joined = " ".join(parts).replace("|", "/")
    return "".join(ch.upper() if "a" <= ch <= "z" else ch for ch in joined)


def normalize_part_query_key(key: Dict[str, Any]) -> Dict[str, str]:
    return {
        "footprint_name": _normalize_identity_token(key.get("footprint_name", "")),
        "manufacturer": _normalize_identity_token(key.get("manufacturer", "")),
        "mpn": _normalize_identity_token(key.get("mpn", "")),
        "package_hint": _normalize_identity_token(key.get("package_hint", "")),
        "value": _normalize_identity_token(key.get("value", "")),
    }


def canonical_part_key(key: Dict[str, Any]) -> str:
    n = normalize_part_query_key(key)
    return (
        f"mpn={n['mpn']}|mfr={n['manufacturer']}|val={n['value']}"
        f"|fp={n['footprint_name']}|pkg={n['package_hint']}"
    )


def canonical_part_hash(key: Dict[str, Any]) -> str:
    return hashlib.sha256(canonical_part_key(key).encode("utf-8")).hexdigest()


def _parse_iso8601_utc(ts: str) -> Optional[datetime]:
    if not ts or not isinstance(ts, str):
        return None
    text = ts.strip()
    try:
        if len(text) == 10:
            return datetime.strptime(text, "%Y-%m-%d").replace(tzinfo=timezone.utc)
        if text.endswith("Z"):
            return datetime.strptime(text, "%Y-%m-%dT%H:%M:%SZ").replace(tzinfo=timezone.utc)
        dt = datetime.fromisoformat(text)
        if dt.tzinfo is None:
            dt = dt.replace(tzinfo=timezone.utc)
        return dt.astimezone(timezone.utc)
    except ValueError:
        return None


def strict_json_loads(text: str) -> Any:
    def reject_duplicate_keys(pairs: List[Tuple[str, Any]]) -> Dict[str, Any]:
        obj: Dict[str, Any] = {}
        for k, v in pairs:
            if k in obj:
                raise ValueError(f"duplicate JSON key '{k}'")
            obj[k] = v
        return obj

    def reject_non_finite(token: str) -> Any:
        raise ValueError(f"non-finite JSON constant '{token}'")

    return json.loads(
        text,
        object_pairs_hook=reject_duplicate_keys,
        parse_constant=reject_non_finite,
    )


def _is_finite_number(val: Any) -> bool:
    return isinstance(val, (int, float)) and not isinstance(val, bool) and math.isfinite(val)


def _canonical_number(val: float) -> float:
    return 0.0 if val == 0.0 else float(val)


def validate_provenance(prov: Any) -> List[str]:
    errors: List[str] = []
    if not isinstance(prov, dict):
        return ["provenance must be a JSON object"]
    sv = prov.get("schema_version", SCHEMA_VERSION)
    if isinstance(sv, bool) or sv != SCHEMA_VERSION:
        errors.append(f"unsupported schema_version: {sv}")
    for field_name in ("provider", "source_url", "datasheet_ref", "excerpt", "fetched_utc", "read_method"):
        val = prov.get(field_name, "")
        if val is not None and not isinstance(val, str):
            errors.append(f"provenance.{field_name} must be a string")
    for bool_name in ("reviewed_by_manufacturer", "typical_vs_max_warning", "user_corrected"):
        val = prov.get(bool_name, False)
        if val is not None and not isinstance(val, bool):
            errors.append(f"provenance.{bool_name} must be a boolean")
    if prov.get("read_method") == "datasheet_answer":
        ds_ref = str(prov.get("datasheet_ref") or "").strip()
        src_url = str(prov.get("source_url") or "").strip()
        if not ds_ref and not src_url:
            errors.append("datasheet_answer record requires a non-empty datasheet_ref or source_url citation")
    return errors


def validate_part_record(record: Dict[str, Any]) -> List[str]:
    errors: List[str] = []
    if not isinstance(record, dict):
        return ["record must be a JSON object"]

    if not isinstance(record.get("key"), dict):
        errors.append("record missing object 'key'")

    role = record.get("role", "unknown")
    if role not in VALID_ROLES:
        errors.append(f"unknown part role '{role}'")

    if not isinstance(record.get("not_found", False), bool):
        errors.append("not_found must be a boolean")

    prov = record.get("provenance")
    if prov is None:
        errors.append("record missing 'provenance'")
    else:
        errors.extend(validate_provenance(prov))

    sec_list = record.get("secondary_provenances", [])
    if not isinstance(sec_list, list):
        errors.append("secondary_provenances must be a list")
    else:
        for sp in sec_list:
            errors.extend(validate_provenance(sp))

    ratings = record.get("ratings", {})
    if not isinstance(ratings, dict):
        errors.append("ratings must be a JSON object")
    else:
        for fname, fval in ratings.items():
            if fname not in RATING_FIELD_SPECS:
                errors.append(f"unknown rating field '{fname}'")
                continue
            if fval is None:
                continue
            if not isinstance(fval, dict):
                errors.append(f"rating '{fname}' must be a JSON object")
                continue
            val = fval.get("value")
            if val is None:
                continue
            if not _is_finite_number(val):
                errors.append(f"non-finite value in rating '{fname}'")
                continue
            qual = fval.get("qualification", "unknown")
            if qual not in VALID_QUALIFICATIONS:
                errors.append(f"unknown qualification '{qual}' on rating '{fname}'")
            _, req_non_neg, req_unit, forbid_typ = RATING_FIELD_SPECS[fname]
            if req_non_neg and val < 0.0:
                errors.append(f"negative value in rating '{fname}'")
            if req_unit and (val < 0.0 or val > 1.0):
                errors.append(f"out-of-range [0,1] value in rating '{fname}'")
            if forbid_typ and qual == "typical_only":
                errors.append(f"typical_only value cannot populate maximum field '{fname}'")

        vin_min = ratings.get("v_in_min_v", {}).get("value") if isinstance(ratings.get("v_in_min_v"), dict) else None
        vin_max = ratings.get("v_in_max_v", {}).get("value") if isinstance(ratings.get("v_in_max_v"), dict) else None
        if _is_finite_number(vin_min) and _is_finite_number(vin_max) and vin_min > vin_max:
            errors.append("v_in_min_v exceeds v_in_max_v")

    dcb = record.get("dc_bias_capacitance")
    if dcb is not None:
        if not isinstance(dcb, dict):
            errors.append("dc_bias_capacitance must be a JSON object")
        else:
            qual = dcb.get("qualification")
            pts = dcb.get("points", [])
            if not isinstance(pts, list):
                errors.append("dc_bias_capacitance.points must be a list")
            elif pts:
                if not qual or qual == "unknown":
                    errors.append("dc_bias_capacitance requires a known qualification (cannot be omitted or unknown)")
                elif qual not in VALID_QUALIFICATIONS:
                    errors.append(f"unknown qualification '{qual}' on dc_bias_capacitance")
                src = str(dcb.get("source") or "").strip()
                prov_ref = str((prov or {}).get("datasheet_ref") or "").strip() if isinstance(prov, dict) else ""
                prov_url = str((prov or {}).get("source_url") or "").strip() if isinstance(prov, dict) else ""
                if not src and not prov_ref and not prov_url:
                    errors.append("dc_bias_capacitance requires a source citation")
                prev_v: Optional[float] = None
                for idx, pt in enumerate(pts):
                    if not isinstance(pt, dict):
                        errors.append(f"dc_bias_capacitance.points[{idx}] must be a JSON object")
                        continue
                    v = pt.get("dc_voltage_v")
                    c = pt.get("capacitance_f")
                    if not _is_finite_number(v) or not _is_finite_number(c):
                        errors.append(f"non-finite dc_bias_capacitance point at index {idx}")
                        continue
                    if v < 0.0:
                        errors.append(f"negative dc_voltage_v in dc_bias_capacitance at index {idx}")
                    if c < 0.0:
                        errors.append(f"negative capacitance_f in dc_bias_capacitance at index {idx}")
                    if prev_v is not None and v <= prev_v:
                        errors.append(f"dc_bias_capacitance dc_voltage_v must be strictly increasing at index {idx}")
                    prev_v = float(v)
            elif qual is not None and qual not in VALID_QUALIFICATIONS:
                errors.append(f"unknown qualification '{qual}' on dc_bias_capacitance")

    curve = record.get("derating_curve", [])
    if not isinstance(curve, list):
        errors.append("derating_curve must be a list")
    else:
        prev_t: Optional[float] = None
        prev_f: Optional[float] = None
        for idx, pt in enumerate(curve):
            if not isinstance(pt, dict):
                errors.append(f"derating_curve[{idx}] must be a JSON object")
                continue
            t = pt.get("temp_c")
            f = pt.get("derating_factor")
            if not _is_finite_number(t) or not _is_finite_number(f):
                errors.append(f"non-finite derating_curve point at index {idx}")
                continue
            if f < 0.0 or f > 1.0:
                errors.append(f"derating_factor out of [0, 1] at index {idx}")
            if prev_t is not None and t <= prev_t:
                errors.append(f"derating_curve temp_c must be strictly increasing at index {idx}")
            if prev_f is not None and f > prev_f + 1e-12:
                errors.append(f"derating_curve derating_factor must be non-increasing at index {idx}")
            prev_t = float(t)
            prev_f = float(f)

    pin_roles = record.get("pin_roles", {})
    if not isinstance(pin_roles, dict):
        errors.append("pin_roles must be a JSON object")
    else:
        for pin, prole in pin_roles.items():
            if not isinstance(pin, str) or not isinstance(prole, str):
                errors.append("pin_roles entries must map string to string")
                break

    return errors


def canonicalize_record(record: Dict[str, Any]) -> Dict[str, Any]:
    def norm_prov(p: Dict[str, Any]) -> Dict[str, Any]:
        return {
            "datasheet_ref": str(p.get("datasheet_ref") or ""),
            "excerpt": str(p.get("excerpt") or ""),
            "fetched_utc": str(p.get("fetched_utc") or ""),
            "provider": str(p.get("provider") or ""),
            "read_method": str(p.get("read_method") or ""),
            "reviewed_by_manufacturer": bool(p.get("reviewed_by_manufacturer", False)),
            "schema_version": SCHEMA_VERSION,
            "source_url": str(p.get("source_url") or ""),
            "typical_vs_max_warning": bool(p.get("typical_vs_max_warning", False)),
            "user_corrected": bool(p.get("user_corrected", False)),
        }

    ratings_out: Dict[str, Any] = {}
    for fname in sorted(RATING_FIELD_SPECS):
        raw = (record.get("ratings") or {}).get(fname)
        if not isinstance(raw, dict) or raw.get("value") is None:
            continue
        default_unit = RATING_FIELD_SPECS[fname][0]
        ratings_out[fname] = {
            "conditions": str(raw.get("conditions") or ""),
            "qualification": str(raw.get("qualification") or "unknown"),
            "unit": str(raw.get("unit") or default_unit),
            "value": _canonical_number(float(raw["value"])),
        }

    curve_out = [
        {
            "derating_factor": _canonical_number(float(pt["derating_factor"])),
            "temp_c": _canonical_number(float(pt["temp_c"])),
        }
        for pt in (record.get("derating_curve") or [])
    ]

    pin_roles_in = record.get("pin_roles") or {}
    pin_roles_out = {str(k): str(pin_roles_in[k]) for k in sorted(pin_roles_in)}

    out: Dict[str, Any] = {}
    dcb = record.get("dc_bias_capacitance")
    if isinstance(dcb, dict) and dcb.get("points"):
        out["dc_bias_capacitance"] = {
            "conditions": str(dcb.get("conditions") or ""),
            "points": [
                {
                    "capacitance_f": _canonical_number(float(pt["capacitance_f"])),
                    "dc_voltage_v": _canonical_number(float(pt["dc_voltage_v"])),
                }
                for pt in dcb["points"]
            ],
            "qualification": str(dcb.get("qualification") or "unknown"),
            "source": str(dcb.get("source") or ""),
            "unit": str(dcb.get("unit") or "F"),
        }
    out.update({
        "derating_curve": curve_out,
        "key": normalize_part_query_key(record.get("key") or {}),
        "not_found": bool(record.get("not_found", False)),
        "pin_roles": pin_roles_out,
        "provenance": norm_prov(record.get("provenance") or {}),
        "ratings": ratings_out,
        "role": str(record.get("role") or "unknown"),
        "secondary_provenances": [norm_prov(sp) for sp in (record.get("secondary_provenances") or [])],
    })
    return out


# ---------------------------------------------------------------------------
# Deterministic Local Cache (exact parity with C++ PartDataCache)
# ---------------------------------------------------------------------------


@dataclass
class CacheStats:
    lookups: int = 0
    hits: int = 0
    misses: int = 0
    stale_misses: int = 0
    provider_calls: int = 0
    rejected_entries: int = 0


class PartDataCache:
    def __init__(self) -> None:
        self.entries: Dict[str, Dict[str, Any]] = {}
        self.stats = CacheStats()

    def load_from_string(self, json_text: str) -> None:
        try:
            doc = strict_json_loads(json_text)
        except Exception as exc:
            self.stats.rejected_entries += 1
            raise ValueError(f"invalid cache JSON: {exc}") from exc

        if not isinstance(doc, dict):
            self.stats.rejected_entries += 1
            raise ValueError("cache root must be a JSON object")
        if doc.get("schema_version") != SCHEMA_VERSION or isinstance(doc.get("schema_version"), bool):
            self.stats.rejected_entries += 1
            raise ValueError(f"unsupported cache schema_version: {doc.get('schema_version')}")
        raw_entries = doc.get("entries")
        if not isinstance(raw_entries, dict):
            self.stats.rejected_entries += 1
            raise ValueError("cache root missing object 'entries'")

        loaded: Dict[str, Dict[str, Any]] = {}
        for ckey, rec in raw_entries.items():
            errs = validate_part_record(rec)
            if errs:
                self.stats.rejected_entries += 1
                raise ValueError(f"entry '{ckey}' failed validation: {errs[0]}")
            computed = canonical_part_key(rec["key"])
            if ckey != computed:
                self.stats.rejected_entries += 1
                raise ValueError(f"entry key '{ckey}' does not match canonical key '{computed}'")
            loaded[computed] = canonicalize_record(rec)

        self.entries = loaded

    def load_from_file(self, path: str | Path) -> None:
        text = Path(path).read_text(encoding="utf-8")
        self.load_from_string(text)

    def serialize_canonical_json(self) -> str:
        payload = {
            "entries": {k: self.entries[k] for k in sorted(self.entries)},
            "schema_version": SCHEMA_VERSION,
        }
        return json.dumps(payload, indent=2, sort_keys=True, ensure_ascii=False, allow_nan=False) + "\n"

    def save_to_file(self, path: str | Path) -> None:
        dst = Path(path)
        dst.parent.mkdir(parents=True, exist_ok=True)
        payload = self.serialize_canonical_json()
        fd, tmp_name = tempfile.mkstemp(prefix=f".{dst.name}.tmp.", dir=str(dst.parent))
        tmp_path = Path(tmp_name)
        try:
            with os.fdopen(fd, "w", encoding="utf-8", newline="\n") as fh:
                fh.write(payload)
                fh.flush()
                os.fsync(fh.fileno())
            os.replace(str(tmp_path), str(dst))
        except Exception:
            try:
                tmp_path.unlink(missing_ok=True)
            except OSError:
                pass
            raise

    def get(
        self,
        key: Dict[str, Any],
        now_utc: Optional[str] = None,
        negative_ttl_days: int = DEFAULT_NEGATIVE_TTL_DAYS,
    ) -> Optional[Dict[str, Any]]:
        self.stats.lookups += 1
        ckey = canonical_part_key(key)
        rec = self.entries.get(ckey)
        if rec is None:
            self.stats.misses += 1
            return None
        if rec.get("not_found") and negative_ttl_days >= 0 and now_utc:
            now_dt = _parse_iso8601_utc(now_utc)
            fetched_dt = _parse_iso8601_utc(rec.get("provenance", {}).get("fetched_utc", ""))
            if now_dt is not None and fetched_dt is not None:
                age_seconds = (now_dt - fetched_dt).total_seconds()
                if age_seconds >= negative_ttl_days * 86400:
                    self.stats.misses += 1
                    self.stats.stale_misses += 1
                    return None
        self.stats.hits += 1
        return rec

    def peek(self, key: Dict[str, Any]) -> Optional[Dict[str, Any]]:
        return self.entries.get(canonical_part_key(key))

    def put(self, record: Dict[str, Any], force_overwrite_user: bool = False) -> bool:
        prov = record.get("provenance") or {}
        if prov.get("read_method") == "default":
            self.stats.rejected_entries += 1
            return False
        errs = validate_part_record(record)
        if errs:
            self.stats.rejected_entries += 1
            return False
        ckey = canonical_part_key(record["key"])
        existing = self.entries.get(ckey)
        if existing and existing.get("provenance", {}).get("user_corrected") and not force_overwrite_user:
            return False
        self.entries[ckey] = canonicalize_record(record)
        return True


# ---------------------------------------------------------------------------
# HTTP transport helper with bounded retries & secret redaction
# ---------------------------------------------------------------------------


class ProviderError(RuntimeError):
    """Raised when an external provider is unreachable, rate-limited, or misconfigured."""


def _redact_secret(text: str, secret: Optional[str]) -> str:
    if not secret:
        return text
    return text.replace(secret, "[REDACTED]")


def _post_json(
    url: str,
    payload: Dict[str, Any],
    headers: Dict[str, str],
    timeout_s: float = 15.0,
    max_retries: int = 2,
    retry_delay_s: float = 0.5,
    secret_to_redact: Optional[str] = None,
    sleep_fn: Callable[[float], None] = time.sleep,
    read_reply: Optional[Callable[[Any, Dict[str, Any]], Dict[str, Any]]] = None,
) -> Tuple[Dict[str, Any], Dict[str, str]]:
    body = json.dumps(payload, sort_keys=True, allow_nan=False).encode("utf-8")
    req_headers = {
        "Content-Type": "application/json",
        "Accept": "application/json",
        "User-Agent": "HyperRoute-PartData/0.1",
    }
    req_headers.update(headers)

    attempt = 0
    while True:
        req = urllib.request.Request(url, data=body, headers=req_headers, method="POST")
        try:
            with urllib.request.urlopen(req, timeout=timeout_s) as resp:
                resp_headers = {k.lower(): v for k, v in resp.headers.items()}
                try:
                    parsed = (read_reply(resp, payload) if read_reply else
                              strict_json_loads(resp.read().decode("utf-8")))
                except Exception as exc:
                    raise ProviderError(
                        _redact_secret(f"malformed JSON from {url}: {exc}", secret_to_redact)
                    ) from exc
                if not isinstance(parsed, dict):
                    raise ProviderError(f"expected JSON object response from {url}")
                return parsed, resp_headers
        except urllib.error.HTTPError as exc:
            code = exc.code
            err_body = ""
            try:
                err_body = exc.read().decode("utf-8", errors="replace")[:300]
            except Exception:
                pass
            finally:
                try:
                    exc.close()
                except Exception:
                    pass
            if code in (429, 503) and attempt < max_retries:
                attempt += 1
                if retry_delay_s > 0:
                    sleep_fn(retry_delay_s * attempt)
                continue
            msg = _redact_secret(f"HTTP {code} from {url}: {err_body}", secret_to_redact)
            raise ProviderError(msg) from exc
        except urllib.error.URLError as exc:
            if attempt < max_retries:
                attempt += 1
                if retry_delay_s > 0:
                    sleep_fn(retry_delay_s * attempt)
                continue
            msg = _redact_secret(f"network error calling {url}: {exc.reason}", secret_to_redact)
            raise ProviderError(msg) from exc


# ---------------------------------------------------------------------------
# Provider 1: pcbparts.dev MCP JSON-RPC 2.0 adapter
# ---------------------------------------------------------------------------


def _read_mcp_reply(response: Any, payload: Dict[str, Any]) -> Dict[str, Any]:
    """Read one Streamable HTTP response, including a stream with progress events."""
    if "id" not in payload:
        if response.status != 202:
            raise ValueError("MCP notification was not accepted")
        return {}
    if response.headers.get_content_type() == "text/event-stream":
        data: List[str] = []
        message: Any = None
        got_message = False
        for line in response:
            text = line.decode("utf-8").rstrip("\r\n")
            if text.startswith("data:"):
                data.append(text[5:].lstrip(" "))
            elif not text and data:
                candidate = strict_json_loads("\n".join(data))
                data.clear()
                if isinstance(candidate, dict) and "method" in candidate and "id" not in candidate:
                    continue
                message = candidate
                got_message = True
                break
        if not got_message and data:
            candidate = strict_json_loads("\n".join(data))
            if not (isinstance(candidate, dict) and "method" in candidate and "id" not in candidate):
                message = candidate
                got_message = True
        if not got_message:
            raise ValueError("MCP stream ended without a response")
    else:
        message = strict_json_loads(response.read().decode("utf-8"))
    if (not isinstance(message, dict) or message.get("jsonrpc") != "2.0"
            or type(message.get("id")) is not int or message["id"] != payload["id"]):
        raise ValueError("MCP response does not match the request")
    return message


def _extract_mcp_tool_payload(rpc_response: Dict[str, Any]) -> Dict[str, Any]:
    if "error" in rpc_response and rpc_response["error"] is not None:
        raise ProviderError("PCB Parts MCP JSON-RPC error")
    result = rpc_response.get("result")
    if not isinstance(result, dict):
        raise ProviderError("MCP response missing 'result' object")
    if result.get("isError", False) is not False:
        raise ProviderError("PCB Parts MCP tool call failed")
    if "structuredContent" in result:
        if not isinstance(result["structuredContent"], dict):
            raise ProviderError("Invalid PCB Parts structured content")
        return result["structuredContent"]
    content = result.get("content")
    if isinstance(content, list):
        for item in content:
            if isinstance(item, dict) and item.get("type") == "text" and isinstance(item.get("text"), str):
                try:
                    parsed = strict_json_loads(item["text"])
                except ValueError as exc:
                    raise ProviderError("Invalid PCB Parts tool response") from exc
                if isinstance(parsed, dict):
                    return parsed
    raise ProviderError("Missing PCB Parts tool response")


def _same_part_text(actual: Any, expected: str) -> bool:
    return (isinstance(actual, str) and isinstance(expected, str)
            and actual.strip().lower() == expected.strip().lower())


def _select_part(body: Dict[str, Any], key: Dict[str, Any], *, digikey: bool) -> Dict[str, Any]:
    """Require one exact result after local checks. Never choose by stock order."""
    rows = body.get("results")
    total = body.get("total")
    if (body.get("error") is not None or not isinstance(rows, list) or not rows
            or type(total) is not int or total != len(rows)
            or not all(isinstance(row, dict) for row in rows)):
        raise ProviderError("PCB Parts lookup failed or returned incomplete results")
    if not digikey and (
        not _same_part_text(body.get("mpn"), key["mpn"]) or body.get("exact") is not True
        or body.get("ambiguous") is not (total > 1)
    ):
        raise ProviderError("PCB Parts did not confirm an exact MPN match")

    matches = []
    for row in rows:
        number = row.get("mfr_part_number" if digikey else "model")
        if not isinstance(number, str) or not number.strip():
            raise ProviderError("PCB Parts result lacks a manufacturer part number")
        if not _same_part_text(number, key["mpn"]):
            continue
        if digikey and not _same_part_text(row.get("requested"), key["mpn"]):
            continue
        if key.get("manufacturer") and not _same_part_text(row.get("manufacturer"), key["manufacturer"]):
            continue
        package = row.get("package")
        if digikey and isinstance(row.get("parameters"), dict):
            package = row["parameters"].get("Package / Case")
        if key.get("package_hint") and not _same_part_text(package, key["package_hint"]):
            continue
        matches.append(row)
    if len(matches) != 1 or matches[0].get("gone"):
        raise ProviderError("PCB Parts did not identify one available part")
    return matches[0]


# The catalogue does not establish limits. Accept only explicit nominal passive values.
_PASSIVE_FIELDS = {
    "Resistors": ("resistor", "Resistance", "nominal_resistance_ohm", r"[ΩΩ]|[Oo]hms?"),
    "Capacitors": ("capacitor", "Capacitance", "nominal_capacitance_f", "F"),
    "Inductors": ("inductor", "Inductance", "nominal_inductance_h", "H"),
    "Inductors, Coils, Chokes": ("inductor", "Inductance", "nominal_inductance_h", "H"),
}
_PREFIX_EXP = {"": 0, "p": -12, "n": -9, "u": -6, "µ": -6, "μ": -6,
               "m": -3, "k": 3, "K": 3, "M": 6}
_BOARD_PREFIX_EXP = {
    "": 0, "p": -12, "P": -12, "n": -9, "N": -9,
    "u": -6, "U": -6, "µ": -6, "μ": -6,
    "m": -3, "k": 3, "K": 3, "M": 6, "g": 9, "G": 9,
}
_BOARD_META_RE = re.compile(
    r"^(?:"
    r"[0-9]+(?:\.[0-9]+)?[kKmM]?[vV](?:DC|AC)?|"
    r"(?:±|\+/-)?[0-9]+(?:\.[0-9]+)?%|"
    r"(?:C0G|NP0|X5R|X6S|X7R|X7S|X8R|Y5V)|"
    r"(?:[0-9]+/[0-9]+|[0-9]+(?:\.[0-9]+)?)[mM]?[wW]|"
    r"(?:±|\+/-)?[0-9]+(?:\.[0-9]+)?PPM(?:/[C℃K])?"
    r")$",
    re.IGNORECASE,
)


def _scale_decimal(digits: str, exp: int) -> Optional[float]:
    val = float(f"{digits}e{exp}")
    if not math.isfinite(val) or (val == 0.0 and any(d in digits for d in "123456789")):
        return None
    return val


def _parse_board_passive_token(text: str, role: str) -> Optional[float]:
    token = text.strip()
    if not token:
        return None
    if role == "resistor":
        rkm = re.fullmatch(r"([0-9]+)([rRkKMm])([0-9]+)", token)
        if rkm:
            exp = 0 if rkm[2] in ("r", "R") else _BOARD_PREFIX_EXP[rkm[2]]
            return _scale_decimal(f"{rkm[1]}.{rkm[3]}", exp)
        m = re.fullmatch(r"([0-9]+(?:\.[0-9]+)?)\s*([pPnNuUµμmMkKGg]?)(?:([ΩΩ]|[Oo][Hh][Mm][Ss]?|[rR]))?", token)
        if not m:
            return None
        prefix, unit = m[2], m[3]
        if prefix in ("p", "P", "n", "N", "u", "U", "µ", "μ") and unit is None:
            return None
        return _scale_decimal(m[1], _BOARD_PREFIX_EXP[prefix])
    if role == "capacitor":
        rkm = re.fullmatch(r"([0-9]+)([pPnNuUµμ])([0-9]+)[fF]?", token)
        if rkm:
            return _scale_decimal(f"{rkm[1]}.{rkm[3]}", _BOARD_PREFIX_EXP[rkm[2]])
        m = re.fullmatch(r"([0-9]+(?:\.[0-9]+)?)\s*([pPnNuUµμm]?)([fF])?", token)
        if not m:
            return None
        prefix, unit = m[2], m[3]
        if unit is None and prefix not in ("p", "P", "n", "N", "u", "U", "µ", "μ"):
            return None
        return _scale_decimal(m[1], _BOARD_PREFIX_EXP[prefix])
    if role == "inductor":
        m = re.fullmatch(r"([0-9]+(?:\.[0-9]+)?)\s*([pPnNuUµμm]?)[hH]", token)
        if not m:
            return None
        return _scale_decimal(m[1], _BOARD_PREFIX_EXP[m[2]])
    return None


def _board_value_matches_passive(board_value: str, role: str, expected_value: float) -> bool:
    raw = board_value.strip()
    if not raw:
        return True
    parsed = _parse_board_passive_token(raw, role)
    if parsed is None:
        parts = raw.split()
        if len(parts) >= 2:
            p2 = _parse_board_passive_token(f"{parts[0]} {parts[1]}", role)
            if p2 is not None and all(_BOARD_META_RE.fullmatch(t) for t in parts[2:]):
                parsed = p2
            else:
                p1 = _parse_board_passive_token(parts[0], role)
                if p1 is not None and all(_BOARD_META_RE.fullmatch(t) for t in parts[1:]):
                    parsed = p1
    if parsed is None:
        return False
    if expected_value == 0.0:
        return parsed == 0.0
    return math.isclose(parsed, expected_value, rel_tol=1e-9, abs_tol=0.0)


def _record_from_pcbparts_item(
    key: Dict[str, Any], item: Dict[str, Any], now_utc: str, *, digikey: bool,
) -> Dict[str, Any]:
    code = item.get("part_number" if digikey else "lcsc")
    maker = item.get("manufacturer")
    if (not isinstance(code, str) or not code.strip() or not isinstance(maker, str) or not maker.strip()
            or (not digikey and not re.fullmatch(r"C[0-9]+", code))):
        raise ProviderError("PCB Parts result lacks a catalogue citation")

    fields = _PASSIVE_FIELDS.get(str(item.get("category")))
    specs = item.get("parameters" if digikey else "specs")
    if not fields or not isinstance(specs, dict):
        raise ProviderError("PCB Parts has no supported nominal specification")
    role, label, name, unit = fields
    raw = specs.get(label)
    if not isinstance(raw, str):
        raise ProviderError("PCB Parts nominal specification is missing")
    match = re.fullmatch(rf"([0-9]+(?:\.[0-9]+)?)\s*([pnuµμmkKM]?)(?:{unit})", raw.strip())
    if not match:
        raise ProviderError("PCB Parts nominal specification is unclear or conflicts with the board")
    value = _scale_decimal(match[1], _PREFIX_EXP[match[2]])
    if value is None:
        raise ProviderError("PCB Parts nominal value is out of range")
    if key.get("value") and not _board_value_matches_passive(str(key["value"]), role, value):
        raise ProviderError("PCB Parts nominal specification is unclear or conflicts with the board")

    tool = "digikey_get_part" if digikey else "jlc_get_part"
    package = specs.get("Package / Case") if digikey else item.get("package")
    pkg_part = f" {package}" if package else ""
    citation = f"{tool} {code} {maker} {key['mpn']}{pkg_part} {label}={raw}"
    return canonicalize_record({
        "key": key,
        "provenance": {
            "excerpt": citation,
            "fetched_utc": now_utc,
            "provider": "pcbparts.dev",
            "read_method": "structured_field",
            "schema_version": SCHEMA_VERSION,
            "source_url": DEFAULT_PCBPARTS_URL,
        },
        "ratings": {name: {"value": value, "qualification": "nominal", "conditions": label}},
        "role": role,
    })


class PcbPartsClient:
    """Rate-limit-respecting MCP JSON-RPC client for pcbparts.dev."""

    def __init__(
        self,
        endpoint: str = DEFAULT_PCBPARTS_URL,
        max_calls: int = DEFAULT_PCBPARTS_MAX_CALLS,
        max_digikey_calls: int = DEFAULT_DIGIKEY_MAX_CALLS,
        timeout_s: float = 15.0,
        retry_delay_s: float = 0.5,
    ) -> None:
        self.endpoint = endpoint
        self.max_calls = max_calls
        self.max_digikey_calls = max_digikey_calls
        self.timeout_s = timeout_s
        self.retry_delay_s = retry_delay_s
        self.calls_made = 0
        self.digikey_calls_made = 0
        self._rpc_id = 0
        self._initialized = False
        self._session_id: Optional[str] = None

    def _next_id(self) -> int:
        self._rpc_id += 1
        return self._rpc_id

    def _rpc(self, method: str, params: Dict[str, Any]) -> Dict[str, Any]:
        headers: Dict[str, str] = {"Accept": "application/json, text/event-stream"}
        if self._session_id:
            headers["Mcp-Session-Id"] = self._session_id
        payload = {
            "jsonrpc": "2.0",
            "method": method,
            "params": params,
        }
        if method != "notifications/initialized":
            payload["id"] = self._next_id()
        data, resp_headers = _post_json(
            self.endpoint,
            payload,
            read_reply=_read_mcp_reply,
            headers=headers,
            timeout_s=self.timeout_s,
            retry_delay_s=self.retry_delay_s,
        )
        if "mcp-session-id" in resp_headers:
            self._session_id = resp_headers["mcp-session-id"]
        return data

    def initialize(self) -> None:
        if self._initialized:
            return
        resp = self._rpc(
            "initialize",
            {
                "protocolVersion": "2025-03-26",
                "clientInfo": {"name": "hyperroute-part-data", "version": "0.1.0"},
                "capabilities": {},
            },
        )
        if "error" in resp and resp["error"] is not None:
            raise ProviderError("pcbparts.dev initialize failed")
        result = resp.get("result")
        if not isinstance(result, dict) or result.get("protocolVersion") != "2025-03-26":
            raise ProviderError("Invalid PCB Parts initialization response")
        self._rpc("notifications/initialized", {})
        self._initialized = True

    def lookup(
        self,
        key: Dict[str, Any],
        now_utc: str,
        allow_digikey: bool = False,
    ) -> Optional[Dict[str, Any]]:
        mpn = key.get("mpn")
        if not isinstance(mpn, str) or not mpn.strip() or len(mpn) > 100 or mpn.strip().upper() == "GENERIC":
            raise ProviderError("PCB Parts requires a manufacturer part number (1 to 100 characters)")
        if self.calls_made >= self.max_calls:
            raise ProviderError(f"pcbparts.dev per-run call cap reached ({self.max_calls})")
        self.initialize()

        self.calls_made += 1
        body = _extract_mcp_tool_payload(self._rpc(
            "tools/call", {"name": "jlc_get_part", "arguments": {"mpn": mpn.strip()}},
        ))
        # A snapshot miss does not prove absence. Only an explicit opt-in permits DigiKey.
        digikey = body.get("availability") == "unknown_outside_snapshot" and bool(body.get("error"))
        if digikey:
            if (not allow_digikey or self.digikey_calls_made >= self.max_digikey_calls
                    or self.calls_made >= self.max_calls):
                raise ProviderError("PCB Parts cannot confirm availability outside the snapshot")
            self.calls_made += 1
            self.digikey_calls_made += 1
            body = _extract_mcp_tool_payload(self._rpc(
                "tools/call", {"name": "digikey_get_part", "arguments": {"part_number": mpn.strip()}},
            ))
        part = _select_part(body, key, digikey=digikey)
        return _record_from_pcbparts_item(key, part, now_utc, digikey=digikey)


    def datasheet_url(self, mpn: str) -> str:
        """Ask DigiKey for the datasheet address of one part number. The request has no other data."""
        mpn = mpn.strip()
        if not mpn or len(mpn) > 100 or mpn.upper() == "GENERIC":
            raise ProviderError("a datasheet lookup requires a manufacturer part number (1 to 100 characters)")
        if self.calls_made >= self.max_calls or self.digikey_calls_made >= self.max_digikey_calls:
            raise ProviderError("the lookup limit of this run is reached")
        self.initialize()
        self.calls_made += 1
        self.digikey_calls_made += 1
        body = _extract_mcp_tool_payload(self._rpc(
            "tools/call", {"name": "digikey_get_part", "arguments": {"part_number": mpn}}))
        rows = body.get("results")
        urls = {row["datasheet_url"].strip() for row in (rows if isinstance(rows, list) else [])
                if isinstance(row, dict) and _same_part_text(row.get("mfr_part_number"), mpn)
                and isinstance(row.get("datasheet_url"), str) and row["datasheet_url"].strip()}
        if len(urls) != 1:
            raise ProviderError(f"the service has {'no' if not urls else 'more than one'} datasheet address for {mpn}")
        return urls.pop()


# ---------------------------------------------------------------------------
# Provider 2: zenode.ai metered datasheet/citation HTTP adapter
# ---------------------------------------------------------------------------


@dataclass
class ZenodeUsage:
    calls: int = 0
    records_returned: int = 0
    ai_spend_cents: float = 0.0


class ZenodeClient:
    """Metered HTTP client for zenode.ai with strict env-only key handling."""

    def __init__(
        self,
        endpoint: Optional[str] = None,
        api_key: Optional[str] = None,
        max_calls: Optional[int] = None,
        max_spend_cents: Optional[float] = None,
        timeout_s: float = 20.0,
        retry_delay_s: float = 0.5,
    ) -> None:
        self.endpoint = (endpoint or os.environ.get("ZENODE_API_URL") or DEFAULT_ZENODE_URL).rstrip("/")
        self._api_key = api_key if api_key is not None else os.environ.get("ZENODE_API_KEY", "")
        self.max_calls = max_calls
        self.max_spend_cents = max_spend_cents
        self.timeout_s = timeout_s
        self.retry_delay_s = retry_delay_s
        self.usage = ZenodeUsage()

    @property
    def configured(self) -> bool:
        return bool(self._api_key.strip())

    def lookup(
        self,
        key: Dict[str, Any],
        missing_fields: Sequence[str],
        now_utc: str,
    ) -> Optional[Dict[str, Any]]:
        if not self.configured:
            raise ProviderError(
                "ZENODE_API_KEY is not set in the environment; set ZENODE_API_KEY "
                "or run with --offline / pcbparts-only mode."
            )
        if self.max_calls is not None and self.usage.calls >= self.max_calls:
            raise ProviderError(f"zenode.ai call cap reached ({self.max_calls})")
        if self.max_spend_cents is not None and self.usage.ai_spend_cents >= self.max_spend_cents:
            raise ProviderError(f"zenode.ai spend cap reached ({self.max_spend_cents:.2f} cents)")

        self.usage.calls += 1
        data, resp_headers = _post_json(
            f"{self.endpoint}/parts/datasheet-query",
            payload={
                "mpn": key.get("mpn", ""),
                "manufacturer": key.get("manufacturer", ""),
                "value": key.get("value", ""),
                "package_hint": key.get("package_hint", ""),
                "requested_fields": list(missing_fields),
            },
            headers={"Authorization": f"Bearer {self._api_key}"},
            timeout_s=self.timeout_s,
            retry_delay_s=self.retry_delay_s,
            secret_to_redact=self._api_key,
        )

        # Track metered usage from headers and/or response body.
        usage_body = data.get("usage") if isinstance(data.get("usage"), dict) else {}
        if "records" in usage_body and _is_finite_number(usage_body["records"]):
            self.usage.records_returned += int(usage_body["records"])
        elif "x-zenode-records" in resp_headers:
            try:
                self.usage.records_returned += int(resp_headers["x-zenode-records"])
            except ValueError:
                pass
        if "ai_spend_cents" in usage_body and _is_finite_number(usage_body["ai_spend_cents"]):
            self.usage.ai_spend_cents += float(usage_body["ai_spend_cents"])
        elif "x-zenode-spend-cents" in resp_headers:
            try:
                self.usage.ai_spend_cents += float(resp_headers["x-zenode-spend-cents"])
            except ValueError:
                pass

        part = data.get("part")
        if not isinstance(part, dict):
            return None

        citation = part.get("citation") if isinstance(part.get("citation"), dict) else {}
        datasheet_ref = str(part.get("datasheet_ref") or citation.get("document_page") or "").strip()
        source_url = str(part.get("source_url") or citation.get("source_url") or "").strip()
        excerpt = str(part.get("excerpt") or citation.get("excerpt") or "").strip()

        # Plan Item 43: an answer with no citation is NOT stored.
        if not datasheet_ref and not source_url:
            raise ProviderError("zenode.ai returned uncited datasheet answer (rejected)")

        ratings: Dict[str, Any] = {}
        typical_warning = False
        for fname, raw_val in (part.get("ratings") or {}).items():
            if fname not in RATING_FIELD_SPECS or not isinstance(raw_val, dict):
                continue
            val = raw_val.get("value")
            if not _is_finite_number(val):
                continue
            qual = str(raw_val.get("qualification") or "unknown")
            forbid_typ = RATING_FIELD_SPECS[fname][3]
            if forbid_typ and qual == "typical_only":
                typical_warning = True
                continue
            ratings[fname] = {
                "conditions": str(raw_val.get("conditions") or ""),
                "qualification": qual if qual in VALID_QUALIFICATIONS else "unknown",
                "unit": str(raw_val.get("unit") or RATING_FIELD_SPECS[fname][0]),
                "value": float(val),
            }

        role = str(part.get("role") or "unknown")
        if role not in VALID_ROLES:
            role = "unknown"

        return canonicalize_record({
            "derating_curve": part.get("derating_curve") or [],
            "key": key,
            "not_found": False,
            "pin_roles": part.get("pin_roles") or {},
            "provenance": {
                "datasheet_ref": datasheet_ref,
                "excerpt": excerpt,
                "fetched_utc": now_utc,
                "provider": "zenode.ai",
                "read_method": "datasheet_answer",
                "reviewed_by_manufacturer": bool(part.get("reviewed_by_manufacturer", True)),
                "schema_version": SCHEMA_VERSION,
                "source_url": source_url,
                "typical_vs_max_warning": typical_warning,
                "user_corrected": False,
            },
            "ratings": ratings,
            "role": role,
            "secondary_provenances": [],
        })


# ---------------------------------------------------------------------------
# Layered resolver & reference auditor
# ---------------------------------------------------------------------------


# Local datasheet rating tables. Require an explicit header and a unit on each row.
# Never infer a missing column from the position of a number in prose.
_LOCAL_UNIT_SPECS: Dict[str, Tuple[str, int]] = {
    "C": ("C", 0), "°C": ("C", 0),
    "C/W": ("C/W", 0), "°C/W": ("C/W", 0),
    "A": ("A", 0), "mA": ("A", -3), "uA": ("A", -6), "µA": ("A", -6), "μA": ("A", -6),
    "V": ("V", 0), "mV": ("V", -3),
    "W": ("W", 0), "mW": ("W", -3),
    "ohm": ("ohm", 0), "Ohm": ("ohm", 0), "OHM": ("ohm", 0), "Ω": ("ohm", 0),
    "mohm": ("ohm", -3), "mOhm": ("ohm", -3), "mΩ": ("ohm", -3),
    "kohm": ("ohm", 3), "kOhm": ("ohm", 3), "kΩ": ("ohm", 3),
    "Mohm": ("ohm", 6), "MOhm": ("ohm", 6), "MΩ": ("ohm", 6),
    "H": ("H", 0), "mH": ("H", -3), "uH": ("H", -6), "µH": ("H", -6), "μH": ("H", -6), "nH": ("H", -9),
    "F": ("F", 0), "mF": ("F", -3), "uF": ("F", -6), "µF": ("F", -6), "μF": ("F", -6),
    "nF": ("F", -9), "pF": ("F", -12),
}

# Symbol -> (field_name, si_unit, require_max_qual, explicit_max_symbol).
# Bare symbols with require_max_qual require an explicit MAX column.
# Typical-only columns are always rejected for require_max_qual fields.
_LOCAL_RATING_SYMBOLS: Dict[str, Tuple[str, str, bool, bool]] = {
    "TJ": ("t_j_max_c", "C", True, False),
    "TJMAX": ("t_j_max_c", "C", True, True),
    "TJ(MAX)": ("t_j_max_c", "C", True, True),
    "TA": ("t_ambient_max_c", "C", True, False),
    "TAMAX": ("t_ambient_max_c", "C", True, True),
    "TA(MAX)": ("t_ambient_max_c", "C", True, True),
    "TC": ("t_case_max_c", "C", True, False),
    "TCMAX": ("t_case_max_c", "C", True, True),
    "TC(MAX)": ("t_case_max_c", "C", True, True),
    "IOUT": ("max_current_a", "A", True, False),
    "ID": ("max_current_a", "A", True, False),
    "IF": ("max_current_a", "A", True, False),
    "IF(AV)": ("max_current_a", "A", True, False),
    "IMAX": ("max_current_a", "A", True, True),
    "IOUTMAX": ("max_current_a", "A", True, True),
    "PD": ("max_power_w", "W", True, False),
    "PTOT": ("max_power_w", "W", True, False),
    "PMAX": ("max_power_w", "W", True, True),
    "PDMAX": ("max_power_w", "W", True, True),
    "RDSON": ("rds_on_max_ohm", "ohm", True, False),
    "RDS(ON)": ("rds_on_max_ohm", "ohm", True, False),
    "RDS(ON)MAX": ("rds_on_max_ohm", "ohm", True, True),
    "VINMAX": ("v_in_max_v", "V", True, True),
    "VIN(MAX)": ("v_in_max_v", "V", True, True),
    "VMAX": ("v_in_max_v", "V", True, True),
    "VDS": ("v_in_max_v", "V", True, False),
    "VRRM": ("v_in_max_v", "V", True, False),
    "VR": ("v_in_max_v", "V", True, False),
    "VF": ("dropout_v", "V", True, False),
    "VF(MAX)": ("dropout_v", "V", True, True),
    "VDO": ("dropout_v", "V", True, False),
    "VDROPOUT": ("dropout_v", "V", True, False),
    "DCR": ("dc_resistance_ohm", "ohm", False, False),
    "DCRMAX": ("dc_resistance_ohm", "ohm", True, True),
    "ISAT": ("saturation_current_a", "A", False, False),
    "IRMS": ("rms_current_a", "A", False, False),
    "IQ": ("quiescent_current_a", "A", False, False),
    "VOUT": ("v_out_nominal_v", "V", False, False),
    "VOUT(NOM)": ("v_out_nominal_v", "V", False, False),
    "VREF": ("v_ref_v", "V", False, False),
    "RNOM": ("nominal_resistance_ohm", "ohm", False, False),
    "CNOM": ("nominal_capacitance_f", "F", False, False),
    "LNOM": ("nominal_inductance_h", "H", False, False),
}


def _thermal_column(columns: List[str], package: str) -> Optional[Tuple[int, str, Optional[int]]]:
    if columns == ["VALUE"]:
        return 0, "nominal", None
    if columns == ["TYP"]:
        return 0, "typical_only", None
    if columns in (["MAX"], ["TYP", "MAX"]):
        return len(columns) - 1, "exact_max", None
    if columns in (["MIN", "MAX"], ["MIN", "TYP", "MAX"]):
        return len(columns) - 1, "exact_max", 0
    # A package column must include the pin count, e.g. SOIC-8 or QFN-16.
    if (package in columns and len(set(columns)) == len(columns)
            and all(re.fullmatch(r"[A-Z][A-Z0-9]*(?:-\d+)+", col) for col in columns)):
        return columns.index(package), "nominal", None
    return None


def _thermal_rows(text: str, package: str) -> Iterable[Tuple[str, float, str, str]]:
    column: Optional[Tuple[int, str, Optional[int]]] = None
    header = ""
    context = ""
    unit_idx = 0
    has_conditions = False
    for line in text.splitlines():
        raw = line.split()
        if not raw:
            continue
        stripped = line.strip()
        if stripped.startswith(("Document:", "Table ", "Section ")):
            column = None
            context = stripped
            continue
        fields = [tok.upper() for tok in raw]
        if fields[0] in ("PARAMETER", "SYMBOL", "METRIC"):
            if fields[-1] in ("UNIT", "UNITS"):
                has_conditions = False
                unit_idx = len(fields) - 1
                column = _thermal_column(fields[1:-1], package)
            elif len(fields) >= 4 and fields[-2] in ("UNIT", "UNITS") and fields[-1] == "CONDITIONS":
                has_conditions = True
                unit_idx = len(fields) - 2
                column = _thermal_column(fields[1:-2], package)
            else:
                column = None
            header = f"{context}\n{stripped}" if context else stripped
            continue
        if column is None:
            context = ""
            continue
        if (has_conditions and len(raw) < unit_idx + 1) or (not has_conditions and len(raw) != unit_idx + 1):
            continue
        cells = raw[1:unit_idx]
        # A label or footnote in another column can shift the selected cell.
        if any(c != "-" and not re.fullmatch(r"[+-]?\d+(?:\.\d+)?", c) for c in cells):
            continue
        unit_spec = _LOCAL_UNIT_SPECS.get(raw[unit_idx])
        if unit_spec is None:
            column = None
            continue
        si_unit, exp = unit_spec
        index, qualification, min_idx = column
        symbol = fields[0].replace("Θ", "THETA").replace("_", "")
        excerpt = header + "\n" + line.strip()

        resistance = re.fullmatch(r"(?:R?THETA|RTH)J([ACB])", symbol)
        if resistance and si_unit == "C/W":
            cell = cells[index]
            if cell != "-":
                value = _scale_decimal(cell, exp)
                if value is not None and value >= 0.0:
                    yield f"theta_j{resistance[1].lower()}_c_per_w", value, qualification, excerpt
            continue

        if symbol == "VIN" and si_unit == "V":
            if min_idx is not None and cells[min_idx] != "-":
                vmin = _scale_decimal(cells[min_idx], exp)
                if vmin is not None:
                    yield "v_in_min_v", vmin, "min_guaranteed", excerpt
            if qualification == "exact_max" and cells[index] != "-":
                vmax = _scale_decimal(cells[index], exp)
                if vmax is not None:
                    yield "v_in_max_v", vmax, "exact_max", excerpt
            continue

        spec = _LOCAL_RATING_SYMBOLS.get(symbol)
        if spec is None or si_unit != spec[1]:
            column = None
            continue
        name, _, require_max, explicit_max = spec
        if require_max:
            if qualification == "typical_only" or (not explicit_max and qualification != "exact_max"):
                continue
            out_qual = "exact_max"
        else:
            out_qual = qualification
        cell = cells[index]
        if cell == "-":
            continue
        value = _scale_decimal(cell, exp)
        if value is not None and (not RATING_FIELD_SPECS[name][1] or value >= 0.0):
            yield name, value, out_qual, excerpt


# A family name narrows the files to inspect. Only an exact order code in
# the ordering table identifies a variant. Keep the row for the citation.
def _order_rows(text: str, mpn: str) -> Iterable[Tuple[Tuple[str, ...], str]]:
    lines = [" ".join(s.split()) for s in text.splitlines() if s.strip()]
    for i, header in enumerate(lines):
        packages = header.startswith("Orderable part number Status Material type Package | Pins ")
        parts = (i and re.fullmatch(r"Ordering Information\s*(?:\((?:Note )?\d+\))?", lines[i - 1])
                 and header.startswith(("Part Number Compliance Marking ",
                                        "Part Number Operating Temperature Range ")))
        if not packages and not parts:
            continue
        for line in lines[i + 1:]:
            if line.startswith(("Note", "NOTE", "Revision History", "Marking Information", "Addendum-Page")):
                break
            if line.split()[0].upper() != mpn:
                continue
            package = ()
            if packages:
                match = re.match(r"\S+ Active Production ([A-Z0-9-]+) \(([A-Z0-9]+)\) \| (\d+) ", line)
                if not match:
                    continue
                package = match[2], match[1], match[3]
            elif not re.search(r"\b(?:Reel|Tray|Tape & Reel)$", line):
                continue
            yield package, header + "\n" + line


def _package_matches(hint: str, footprint: str, package: Tuple[str, ...]) -> bool:
    # IPC footprint names can describe a package group. Use the actual
    # order row for the package code, never a guess from the footprint.
    code, kind, pins = package
    if not hint or hint in (code, kind, f"{kind}-{pins}", f"{code}-{pins}"):
        return True
    # Some footprints give a second name after the package hint.
    parts = footprint.split(":")[-1].split("_")
    if len(parts) > 1 and parts[0] == hint and parts[1].endswith("-" + pins):
        if parts[1].rsplit("-", 1)[0].replace("-", "") == kind.replace("-", ""):
            return True
    sop = re.fullmatch(r"SOP(?:\d+P\d+X\d+)?-(\d+)N?", hint)
    if sop:
        return kind.endswith("SOP") and pins == sop[1]
    dfn = re.fullmatch(r"DFN-(\d+)(?:-\d+)?", hint)
    return bool(dfn and kind in ("DFN", "WSON") and pins == dfn[1])


def _metric_rows(text: str, mpn: str, package: Tuple[str, ...]) -> Iterable[Tuple[str, float, str, str]]:
    lines = [" ".join(s.split()) for s in text.splitlines() if s.strip()]
    labels = {"a": "JA Junction-to-ambient", "c": "JC(top) Junction-to-case (top)",
              "b": "JB Junction-to-board"}
    for i, header in enumerate(lines):
        title = re.fullmatch(r"(PCB )?THERMAL METRIC(?: ?\(\d+\))* (.+) UNIT", header)
        if (not title or not i or i + 2 >= len(lines) or not mpn.startswith(lines[i - 1])
                or not re.fullmatch(r"[A-Z]+[A-Z0-9-]*\d[A-Z0-9-]*", lines[i - 1])):
            continue
        # The package names can be beside the drawing codes or on the next line.
        j = i + 1
        fields = title[2].split()
        if "(" in title[2]:
            codes, kinds = fields[::2], fields[1::2]
        else:
            codes, kinds = fields, lines[j].split()
            j += 1
        if (not all(re.fullmatch(r"[A-Z0-9]+", c) for c in codes)
                or not all(re.fullmatch(r"\([A-Z0-9-]+\)", k) for k in kinds)):
            continue
        names = [k[1:-1] for k in kinds]
        if (len(names) != len(codes) or len(set(codes)) != len(codes)
                or not re.fullmatch(r"\d+ PINS(?: \d+ PINS)*", lines[j])):
            continue
        pins = lines[j].split()[::2]
        if len(pins) == 1:
            pins *= len(codes)
        columns = list(zip(codes, names, pins))
        if len(pins) != len(codes) or package not in columns:
            continue
        index = columns.index(package)
        start = j + 1
        if title[1]:
            # The shared unit and PCB label are on the board row of the
            # JEDEC group. Never borrow them for an evaluation board.
            if (start + 2 < len(lines) and lines[start].startswith(("RθJA ", "RthJA "))
                    and lines[start + 1].startswith("EVM ψJT ") and lines[start + 2].startswith("ψJB ")):
                start += 3
        rows = lines[start:start + 3]
        if len(rows) != 3:
            continue
        readings = []
        for (letter, label), original in zip(labels.items(), rows):
            prefix = "JEDEC " if title[1] and letter == "b" else ""
            label = prefix + "Rθ" + label + " thermal resistance "
            row = original.replace("Rth", "Rθ")
            if not row.startswith(label):
                break
            cells = row[len(label):].split()
            if not title[1] or letter == "b":
                if not cells or cells.pop() not in ("°C/W", "C/W"):
                    break
            if len(cells) != len(codes) or not all(re.fullmatch(r"\d+(?:\.\d+)?|N/A|[–—-]", c) for c in cells):
                break
            if cells[index][0].isdigit() and math.isfinite(value := float(cells[index])):
                citation = lines[i - 1:j + 1] + [original]
                if title[1] and letter != "b":
                    citation.append(rows[2])  # shared board condition and unit
                readings.append((f"theta_j{letter}_c_per_w", value, "nominal", "\n".join(citation)))
        else:
            yield from readings


def _junction_rows(text: str) -> Iterable[Tuple[str, float, str, str]]:
    section = header = ""
    for line in text.splitlines():
        label = " ".join(line.split())
        if not label:
            continue
        if re.match(r"^\d+\.\d+ ", label) or label == "Thermal Characteristics":
            section, header = label, ""
        elif section == "Thermal Characteristics":
            if label.startswith("Characteristic ") or label.endswith("Characteristics"):
                header = label if label == "Characteristic Symbol Value Unit" else ""
                continue
            match = re.fullmatch(r"Operating and Storage Temperature Range TJ, TSTG "
                                 r"([+–−-]?\d+) to ([+-]?\d+) °C", label)
            if (not header or not match or not math.isfinite(float(match[2]))
                    or float(match[1].replace("–", "-").replace("−", "-")) > float(match[2])):
                continue
            yield "t_j_max_c", float(match[2]), "exact_max", "\n".join((section, header, label))
        elif re.fullmatch(r"\d+\.\d+ (?:Absolute Maximum Ratings|Recommended Operating Conditions)", section):
            if label.endswith(" UNIT") or label.startswith("MIN "):
                header = line if label in ("MIN MAX UNIT", "MIN NOM MAX UNIT") else ""
                continue
            match = re.fullmatch(r"\s*(?:TJ\s+(?:Operating\s+)?[Jj]unction temperature|"
                                 r"Maximum junction temperature, TJ)\s+(?:([–−+-]?\d+)\s+)?(\d+)\s+(°C)\s*", line)
            # Blank nominal cells disappear when splitting on whitespace.
            if not header or not match or abs(match.start(2) - header.index("MAX")) > 2:
                continue
            if match[1] and (abs(match.start(1) - header.index("MIN")) > 2
                             or float(match[1].replace("–", "-").replace("−", "-")) > float(match[2])):
                continue
            if abs(match.start(3) - header.index("UNIT")) <= 2 and math.isfinite(float(match[2])):
                yield "t_j_max_c", float(match[2]), "exact_max", "\n".join((section, header, line))


class LocalDatasheets:
    """Read exact file names and verify family files against order rows. Never use an MPN as a path."""

    def __init__(self, folder: Path) -> None:
        try:
            from pypdf import PdfReader, __version__
        except ImportError as exc:
            raise ProviderError("--datasheet-dir needs pypdf. Install it with python -m pip install pypdf.") from exc
        if int(__version__.split(".")[0]) < 5:
            raise ProviderError("--datasheet-dir needs pypdf 5 or later. Upgrade pypdf.")
        self.reader = PdfReader
        self.files: Dict[str, List[Path]] = {}
        for path in sorted(folder.iterdir(), key=lambda p: p.name):
            if path.suffix.lower() == ".pdf" and not path.is_symlink() and path.is_file():
                self.files.setdefault(_normalize_identity_token(path.stem), []).append(path)

    def lookup(self, query: Dict[str, Any], existing: Optional[Dict[str, Any]]) -> Optional[Dict[str, Any]]:
        key = normalize_part_query_key(query)
        mpn = key["mpn"]
        if not mpn:
            return None
        hint = key["package_hint"] or key["footprint_name"].split(":")[-1].split("_")[0]
        local = None
        for stem, paths in self.files.items():
            # Family file names can end with a series suffix after the digits.
            family = re.sub(r"[A-Z]+$", "", stem)
            if stem != mpn and not (family and family[-1].isdigit() and mpn.startswith(family)):
                continue
            for path in paths:
                found = self._read(path, mpn, hint, key["footprint_name"], stem == mpn)
                if found is not None:
                    if local is not None:
                        raise ProviderError("multiple PDF files match this part number")
                    local = found
        if not local:
            return None

        # A negative hit contains no ratings. A corrected record is read-only.
        cached = existing if existing and not existing["not_found"] else None
        record = canonicalize_record(cached or {"key": query})
        conflicts = []
        changed = False
        for name, (rating, source) in local.items():
            old = record["ratings"].get(name)
            if old is not None:
                if any(old[k] != rating[k] for k in ("value", "unit", "qualification")):
                    conflicts.append(
                        f"{name}: cached {old['value']} {old['unit']} ({old['qualification']}) "
                        f"differs from {rating['value']} {rating['unit']} "
                        f"({rating['qualification']}) in {source['datasheet_ref']}")
                continue
            record["ratings"][name] = rating
            if cached or changed:
                record["secondary_provenances"].append(source)
            else:
                record["provenance"] = source
            changed = True
        if conflicts:
            raise ProviderError("; ".join(conflicts))
        if existing and existing["provenance"]["user_corrected"]:
            return None
        return canonicalize_record(record) if changed else None

    def _read(self, path: Path, mpn: str, hint: str, footprint: str,
              exact_name: bool) -> Optional[Dict[str, Tuple[dict, dict]]]:
        # The ordering table often follows the ratings by several pages.
        pages = []
        dotted = {}
        try:
            with path.open("rb") as stream:
                for page in self.reader(stream, strict=True).pages:
                    text = page.extract_text(extraction_mode="layout")
                    if re.search(r"Junction temperature\s*\.{3,}", text):
                        # Layout mode can interleave the next column with a
                        # dotted leader. Require the complete block in reading order.
                        plain = page.extract_text()
                        block = re.search(r"(?m)^Absolute Maximum Ratings\n"
                                          r"(?:[^\n]*\n){0,20}(Junction temperature *\.{3,} *(\d+)°C)\n"
                                          r"Operating Conditions$", plain)
                        if (block and math.isfinite(float(block[2]))
                                and not re.search(r"(?i)\b(?:typ|typical|nominal|recommended)\b", block[0])):
                            dotted[len(pages) + 1] = (float(block[2]), "Absolute Maximum Ratings\n" + block[1])
                    pages.append(text)
        except Exception as exc:
            # Decoders raise several exception types. Discard all pages on error.
            raise ProviderError(f"cannot read {path.name} ({type(exc).__name__})") from exc

        orders = [(pkg, f"{path.name} p. {n}\n{row}") for n, text in enumerate(pages, 1)
                  for pkg, row in _order_rows(text, mpn)]
        if len(orders) > 1:
            raise ProviderError(f"multiple order rows for {mpn} in {path.name}")
        if not orders and not exact_name:
            return None
        package, identity = orders[0] if orders else ((), "")
        if package and not _package_matches(hint, footprint, package):
            raise ProviderError(f"{mpn}: {hint} differs from {package[1]}-{package[2]} in {identity}")

        local: Dict[str, Tuple[dict, dict]] = {}
        for page_no, text in enumerate(pages, 1):
            ref = f"{path.name} p. {page_no}"
            rows = list(_thermal_rows(text, hint)) if exact_name else []
            if orders:
                rows.extend(_junction_rows(text))
                if page_no in dotted:
                    value, excerpt = dotted[page_no]
                    rows.append(("t_j_max_c", value, "exact_max", excerpt))
                if package:
                    rows.extend(_metric_rows(text, mpn, package))
            for name, value, qual, excerpt in rows:
                if identity:
                    excerpt += "\n" + identity
                if name in local:
                    old, source = local[name]
                    if (old["value"], old["qualification"]) != (value, qual):
                        raise ProviderError(
                            f"{name}: {old['value']} ({old['qualification']}) in {source['datasheet_ref']} "
                            f"differs from {value} ({qual}) in {ref}")
                    continue
                # Schema 1 has a conditions string per value and a list of
                # sources per part. Keep the link intact in a mixed record.
                rating = {"value": value, "unit": RATING_FIELD_SPECS[name][0],
                          "qualification": qual, "conditions": f"local_pdf: {ref}\n{excerpt}"}
                source = {"provider": "local_pdf", "read_method": "datasheet_answer",
                          "datasheet_ref": ref, "excerpt": excerpt,
                          "typical_vs_max_warning": qual == "typical_only"}
                local[name] = rating, source
        return local


def _merge_records(base: Dict[str, Any], incoming: Dict[str, Any]) -> Dict[str, Any]:
    merged = canonicalize_record(base)
    inc = canonicalize_record(incoming)
    inc_more_auth = (
        inc["provenance"]["reviewed_by_manufacturer"]
        and not merged["provenance"]["reviewed_by_manufacturer"]
    )
    if merged["role"] == "unknown" and inc["role"] != "unknown":
        merged["role"] = inc["role"]
    for fname, qv in inc["ratings"].items():
        if fname not in merged["ratings"]:
            merged["ratings"][fname] = qv
        elif inc_more_auth and not (
            merged["ratings"][fname]["qualification"] == "exact_max"
            and qv["qualification"] == "typical_only"
        ):
            merged["ratings"][fname] = qv
        elif merged["ratings"][fname]["qualification"] == "typical_only" and qv["qualification"] == "exact_max":
            merged["ratings"][fname] = qv
    if not merged["derating_curve"] and inc["derating_curve"]:
        merged["derating_curve"] = inc["derating_curve"]
    for pin, role in inc["pin_roles"].items():
        merged["pin_roles"].setdefault(pin, role)
    combined_warn = bool(
        merged["provenance"]["typical_vs_max_warning"]
        or inc["provenance"]["typical_vs_max_warning"]
    )
    if inc_more_auth:
        merged["secondary_provenances"].append(merged["provenance"])
        merged["provenance"] = inc["provenance"]
    else:
        merged["secondary_provenances"].append(inc["provenance"])
    merged["provenance"]["typical_vs_max_warning"] = combined_warn
    return canonicalize_record(merged)


def _make_default_fallback(key: Dict[str, Any]) -> Dict[str, Any]:
    return canonicalize_record({
        "derating_curve": [],
        "key": key,
        "not_found": False,
        "pin_roles": {},
        "provenance": {
            "datasheet_ref": "",
            "excerpt": "unverified default fallback (not cached)",
            "fetched_utc": "",
            "provider": "nominal_fallback",
            "read_method": "default",
            "reviewed_by_manufacturer": False,
            "schema_version": SCHEMA_VERSION,
            "source_url": "",
            "typical_vs_max_warning": False,
            "user_corrected": False,
        },
        "ratings": {},
        "role": "unknown",
        "secondary_provenances": [],
    })


@dataclass
class ResolveReport:
    resolved: Dict[str, Dict[str, Any]] = field(default_factory=dict)
    unresolved: List[str] = field(default_factory=list)
    errors: List[str] = field(default_factory=list)
    fetched_keys: List[str] = field(default_factory=list)
    cache_hits: int = 0
    provider_calls: int = 0
    zenode_records: int = 0
    zenode_spend_cents: float = 0.0


def resolve_parts(
    queries: Iterable[Dict[str, Any]],
    cache: PartDataCache,
    pcbparts: Optional[PcbPartsClient] = None,
    zenode: Optional[ZenodeClient] = None,
    *,
    datasheets: Optional[LocalDatasheets] = None,
    offline: bool = False,
    refresh: bool = False,
    allow_defaults: bool = False,
    allow_digikey: bool = False,
    now_utc: Optional[str] = None,
    negative_ttl_days: int = DEFAULT_NEGATIVE_TTL_DAYS,
) -> ResolveReport:
    ts = now_utc or datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    report = ResolveReport()
    seen_keys: set[str] = set()
    if datasheets is not None:
        offline, refresh = True, False

    for query in queries:
        ckey = canonical_part_key(query)
        if ckey in seen_keys:
            continue
        seen_keys.add(ckey)

        # 1. Cache lookup (user_corrected always wins even on refresh).
        existing = cache.peek(query)
        if datasheets is not None:
            # Compare even on a cache hit. Do not refresh a corrected entry or
            # send a local query to an online service, including on failure.
            try:
                local = datasheets.lookup(query, existing)
                if local is not None:
                    if not cache.put(local):
                        raise ProviderError("cache rejected the local data")
                    report.fetched_keys.append(ckey)
                    report.resolved[ckey] = local
                    continue
            except ProviderError as exc:
                report.errors.append(f"{ckey}: {exc}")
                report.unresolved.append(ckey)
                continue
        if refresh and existing and existing.get("provenance", {}).get("user_corrected"):
            cache.stats.lookups += 1
            cache.stats.hits += 1
            report.cache_hits += 1
            report.resolved[ckey] = existing
            continue
        if not refresh:
            cached = cache.get(query, now_utc=ts, negative_ttl_days=negative_ttl_days)
            if cached is not None:
                report.cache_hits += 1
                report.resolved[ckey] = cached
                continue
        else:
            cache.stats.lookups += 1
            cache.stats.misses += 1

        if offline:
            if allow_defaults:
                report.resolved[ckey] = _make_default_fallback(query)
            else:
                report.unresolved.append(ckey)
                report.errors.append(f"offline cache miss: {ckey}")
            continue

        merged: Optional[Dict[str, Any]] = None
        provider_failed = False

        # 2. pcbparts.dev (free structured catalogue).
        if pcbparts is not None:
            before = pcbparts.calls_made
            try:
                rec = pcbparts.lookup(query, now_utc=ts, allow_digikey=allow_digikey)
                if rec is not None:
                    merged = rec
            except ProviderError as exc:
                provider_failed = True
                report.errors.append(f"{ckey}: {exc}")
            finally:
                delta = pcbparts.calls_made - before
                report.provider_calls += delta
                cache.stats.provider_calls += delta

        # 3. zenode.ai for remaining missing thermal/datasheet attributes.
        missing_thermal = [
            f for f in ("theta_ja_c_per_w", "t_j_max_c", "rds_on_max_ohm")
            if merged is None or f not in merged.get("ratings", {})
        ]
        if zenode is not None and zenode.configured and missing_thermal:
            before = zenode.usage.calls
            try:
                zrec = zenode.lookup(query, missing_thermal, now_utc=ts)
                if zrec is not None:
                    merged = zrec if merged is None else _merge_records(merged, zrec)
            except ProviderError as exc:
                provider_failed = True
                report.errors.append(f"{ckey}: {exc}")
            finally:
                delta = zenode.usage.calls - before
                report.provider_calls += delta
                cache.stats.provider_calls += delta

        if merged is not None:
            if cache.put(merged):
                report.fetched_keys.append(ckey)
            report.resolved[ckey] = merged
        elif provider_failed:
            if allow_defaults:
                report.resolved[ckey] = _make_default_fallback(query)
            else:
                report.unresolved.append(ckey)
        else:
            # Authoritatively not found -> negative cache entry.
            nf = canonicalize_record({
                "derating_curve": [],
                "key": query,
                "not_found": True,
                "pin_roles": {},
                "provenance": {
                    "datasheet_ref": "",
                    "excerpt": "",
                    "fetched_utc": ts,
                    "provider": "pcbparts.dev" if pcbparts is not None else "zenode.ai",
                    "read_method": "structured_field",
                    "reviewed_by_manufacturer": False,
                    "schema_version": SCHEMA_VERSION,
                    "source_url": "",
                    "typical_vs_max_warning": False,
                    "user_corrected": False,
                },
                "ratings": {},
                "role": "unknown",
                "secondary_provenances": [],
            })
            cache.put(nf)
            report.fetched_keys.append(ckey)
            report.resolved[ckey] = nf

    if zenode is not None:
        report.zenode_records = zenode.usage.records_returned
        report.zenode_spend_cents = zenode.usage.ai_spend_cents
    return report


@dataclass
class LayoutReport:
    made: List[str] = field(default_factory=list)
    kept: List[str] = field(default_factory=list)
    unresolved: List[str] = field(default_factory=list)
    errors: List[str] = field(default_factory=list)
    provider_calls: int = 0


def _layout_files(folder: Path) -> List[Tuple[str, Path]]:
    return [(_normalize_identity_token(p.stem), p) for p in sorted(folder.iterdir(), key=lambda p: p.name)
            if p.suffix.lower() == ".pdf" and not p.is_symlink() and p.is_file()]


def resolve_layouts(
    queries: Iterable[Dict[str, Any]],
    cache: layout_template.LayoutTemplateCache,
    *,
    folder: Optional[Path] = None,
    client: Optional[PcbPartsClient] = None,
    download_dir: Optional[Path] = None,
    refresh: bool = False,
    download: Callable[..., Tuple[Path, str]] = layout_template.download_pdf,
) -> LayoutReport:
    """Make one layout template for each part number (plan item 388). Without `client`, use no network."""
    report = LayoutReport()
    files = _layout_files(folder) if folder is not None else []
    seen: set[str] = set()
    for query in queries:
        mpn = normalize_part_query_key(query)["mpn"]
        if not mpn or mpn in seen:
            continue
        seen.add(mpn)
        cached = cache.find(mpn)
        try:
            matches = [p for stem, p in files if stem == mpn]
            if not matches:
                family = [(s, p) for s, p in files if len(s) >= 5 and any(c.isdigit() for c in s)
                          and mpn.startswith(re.sub(r"(?<=\d)[A-Z]+$", "", s))]
                matches = [p for _, p in family]
            if len(matches) > 1:
                raise ProviderError("more than one PDF matches: " + ", ".join(p.name for p in matches))
            if matches:
                template = layout_template.template_from_pdf(matches[0], mpn, _order_rows)
            elif cached and not refresh:
                report.kept.append(mpn)
                continue
            elif client is not None and download_dir is not None:
                before = client.calls_made
                try:
                    path, url = download(client.datasheet_url(mpn), download_dir, mpn)
                finally:
                    report.provider_calls += client.calls_made - before
                template = layout_template.template_from_pdf(
                    path, mpn, _order_rows, provider="network_pdf", source_url=url)
            else:
                raise ProviderError("no PDF and no cached layout template")
        except (ProviderError, layout_template.TemplateError) as exc:
            report.errors.append(f"{mpn}: {exc}")
            if not cached:
                report.unresolved.append(mpn)
            continue
        (report.made if cache.put(template) else report.kept).append(mpn)
    return report


def audit_cache_against_reference(
    cache: PartDataCache,
    reference_items: Sequence[Dict[str, Any]],
    max_allowed_mismatches: int = 2,
) -> Dict[str, Any]:
    total = len(reference_items)
    exact_matches = 0
    mismatches = 0
    typical_as_max = 0
    missing_fields = 0
    details: List[Dict[str, Any]] = []

    for item in reference_items:
        key = item.get("key") or {}
        ckey = canonical_part_key(key)
        fname = str(item["field_name"])
        expected = float(item["expected_value"])
        exp_qual = str(item.get("expected_qualification", "exact_max"))
        rel_tol = float(item.get("rel_tol", 0.02))
        abs_tol = float(item.get("abs_tol", 1e-12))
        is_max = exp_qual == "exact_max" or bool(item.get("is_max_bound_field"))

        rec = cache.peek(key)
        if rec is None or rec.get("not_found"):
            mismatches += 1
            missing_fields += 1
            details.append({"canonical_key": ckey, "field_name": fname, "reason": "missing_entry"})
            continue

        qv = (rec.get("ratings") or {}).get(fname)
        if not isinstance(qv, dict) or qv.get("value") is None:
            mismatches += 1
            missing_fields += 1
            details.append({"canonical_key": ckey, "field_name": fname, "reason": "missing_field"})
            continue

        actual_val = float(qv["value"])
        actual_qual = str(qv.get("qualification", "unknown"))
        if is_max and actual_qual == "typical_only":
            mismatches += 1
            typical_as_max += 1
            details.append({
                "canonical_key": ckey,
                "field_name": fname,
                "reason": "typical_used_as_max",
                "expected_value": expected,
                "actual_value": actual_val,
            })
            continue

        if actual_qual != exp_qual or (is_max and actual_qual != "exact_max"):
            mismatches += 1
            details.append({
                "canonical_key": ckey,
                "field_name": fname,
                "reason": "qualification_mismatch",
                "expected_qualification": exp_qual,
                "actual_qualification": actual_qual,
            })
            continue

        unit = RATING_FIELD_SPECS[fname][0]
        if qv.get("unit") != unit:
            mismatches += 1
            details.append({
                "canonical_key": ckey,
                "field_name": fname,
                "reason": "unit_mismatch",
                "expected_unit": unit,
                "actual_unit": qv.get("unit"),
            })
            continue

        tol = max(abs_tol, abs(expected) * rel_tol)
        if abs(actual_val - expected) <= tol:
            exact_matches += 1
        else:
            mismatches += 1
            details.append({
                "canonical_key": ckey,
                "field_name": fname,
                "reason": "value_mismatch",
                "expected_value": expected,
                "actual_value": actual_val,
            })

    passed = (mismatches <= max_allowed_mismatches) and (typical_as_max == 0)
    return {
        "total_checked": total,
        "exact_matches": exact_matches,
        "mismatches": mismatches,
        "typical_as_max_violations": typical_as_max,
        "missing_fields": missing_fields,
        "max_allowed_mismatches": max_allowed_mismatches,
        "passed": passed,
        "details": details,
    }


# ---------------------------------------------------------------------------
# CLI entry point
# ---------------------------------------------------------------------------


def build_arg_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        description="HyperRoute Part Data Lookup, Deterministic Cache & Audit Helper (Plan Item 43)."
    )
    p.add_argument("--cache", help="Path to canonical schema_version=1 JSON part data cache.")
    p.add_argument("--queries", help="Path to JSON file containing a list of part query dicts.")
    p.add_argument("--datasheet-dir", type=Path, help="Read local part or family PDFs. This disables network calls.")
    p.add_argument("--layout-cache", type=Path,
                   help="Make layout templates from the layout section of each datasheet and keep them in this JSON file.")
    p.add_argument("--fetch-datasheets", type=Path, metavar="DIR",
                   help="With --layout-cache: ask pcbparts.dev for each datasheet by part number and save the PDF in DIR.")
    p.add_argument("--offline", action="store_true", help="Strict offline mode: zero network calls.")
    p.add_argument("--refresh", action="store_true", help="Re-query non-user-corrected cache entries.")
    p.add_argument("--allow-defaults", action="store_true",
                   help="Return labelled default fallbacks (not cached) when a service is unreachable.")
    p.add_argument("--allow-digikey", action="store_true",
                   help="Allow bounded single-part DigiKey lookups via pcbparts.dev.")
    p.add_argument("--pcbparts-url", default=DEFAULT_PCBPARTS_URL, help="pcbparts.dev MCP endpoint URL.")
    p.add_argument("--zenode-url", default=None, help="zenode.ai API base URL (or ZENODE_API_URL env).")
    p.add_argument("--max-calls", type=int, default=DEFAULT_PCBPARTS_MAX_CALLS,
                   help="Maximum pcbparts.dev calls per run (default: 20).")
    p.add_argument("--max-digikey-calls", type=int, default=DEFAULT_DIGIKEY_MAX_CALLS,
                   help="Maximum DigiKey calls per run (default: 5).")
    p.add_argument("--max-zenode-cents", type=float, default=None,
                   help="Optional Zenode AI spend cap in cents (off by default).")
    p.add_argument("--audit", help="Path to independent reference JSON file to audit the cache against.")
    p.add_argument("--max-mismatches", type=int, default=2,
                   help="Maximum allowed mismatches for --audit (default: 2 for 50-field gate).")
    p.add_argument("--terms-summary", action="store_true",
                   help="Print publicly stated terms, rate limits, and auth requirements for both services.")
    p.add_argument("--json", action="store_true", help="Emit structured JSON output.")
    return p


def _run_layouts(args: argparse.Namespace, queries: List[Any]) -> int:
    cache = layout_template.LayoutTemplateCache()
    client = None
    if args.fetch_datasheets is not None:
        client = PcbPartsClient(endpoint=args.pcbparts_url, max_calls=args.max_calls,
                                max_digikey_calls=args.max_digikey_calls)
    try:
        if not all(isinstance(q, dict) for q in queries):
            raise ProviderError("each query must be an object")
        if args.layout_cache.exists():
            cache.load(args.layout_cache)
        report = resolve_layouts(queries, cache, folder=args.datasheet_dir, client=client,
                                 download_dir=args.fetch_datasheets, refresh=args.refresh)
        if report.made:
            cache.save(args.layout_cache)
    except (ProviderError, layout_template.TemplateError, OSError) as exc:
        print(f"error: --layout-cache: {exc}", file=sys.stderr)
        return 2
    if args.json and not args.cache:
        print(json.dumps(vars(report), indent=2, sort_keys=True))
    else:
        print(f"layouts: made={len(report.made)} kept={len(report.kept)} unresolved={len(report.unresolved)}",
              file=sys.stderr if args.json else sys.stdout)
        for error in report.errors:
            print(error, file=sys.stderr)
    return 1 if report.unresolved or report.errors else 0


def main(argv: Optional[Sequence[str]] = None) -> int:
    args = build_arg_parser().parse_args(argv)

    if args.terms_summary:
        print(TERMS_SUMMARY_TEXT)
        return 0

    cache = PartDataCache()
    if args.cache and Path(args.cache).exists():
        try:
            cache.load_from_file(args.cache)
        except Exception as exc:
            print(f"error: failed to load cache '{args.cache}': {exc}", file=sys.stderr)
            return 2

    if args.audit:
        try:
            ref_doc = strict_json_loads(Path(args.audit).read_text(encoding="utf-8"))
            ref_items = ref_doc["fields"] if isinstance(ref_doc, dict) and "fields" in ref_doc else ref_doc
            if not isinstance(ref_items, list):
                raise ValueError("reference JSON must be a list or {\"fields\": [...]}")
        except Exception as exc:
            print(f"error: failed to read reference file '{args.audit}': {exc}", file=sys.stderr)
            return 2
        summary = audit_cache_against_reference(cache, ref_items, max_allowed_mismatches=args.max_mismatches)
        if args.json:
            print(json.dumps(summary, indent=2, sort_keys=True))
        else:
            status = "PASS" if summary["passed"] else "FAIL"
            print(
                f"audit {status}: {summary['exact_matches']}/{summary['total_checked']} matched, "
                f"{summary['mismatches']} mismatches (max {summary['max_allowed_mismatches']}), "
                f"{summary['typical_as_max_violations']} typical-as-max violations"
            )
        return 0 if summary["passed"] else 1

    if args.queries:
        try:
            qdoc = strict_json_loads(Path(args.queries).read_text(encoding="utf-8"))
            queries = qdoc["queries"] if isinstance(qdoc, dict) and "queries" in qdoc else qdoc
            if not isinstance(queries, list):
                raise ValueError("queries JSON must be a list or {\"queries\": [...]}")
        except Exception as exc:
            print(f"error: failed to read queries file '{args.queries}': {exc}", file=sys.stderr)
            return 2

        if args.fetch_datasheets is not None and (args.offline or args.datasheet_dir is not None
                                                  or args.layout_cache is None):
            print("error: --fetch-datasheets needs --layout-cache, without --offline or --datasheet-dir", file=sys.stderr)
            return 2
        layout_code = 0
        if args.layout_cache is not None:
            layout_code = _run_layouts(args, queries)
            if layout_code == 2 or not args.cache:
                return layout_code

        datasheets = None
        if args.datasheet_dir is not None:
            args.offline = True
            try:
                datasheets = LocalDatasheets(args.datasheet_dir)
            except (ProviderError, OSError) as exc:
                print(f"error: {exc}", file=sys.stderr)
                return 2

        pcbparts = None if args.offline else PcbPartsClient(
            endpoint=args.pcbparts_url,
            max_calls=args.max_calls,
            max_digikey_calls=args.max_digikey_calls,
        )
        zenode = None if args.offline else ZenodeClient(
            endpoint=args.zenode_url,
            max_spend_cents=args.max_zenode_cents,
        )
        rep = resolve_parts(
            queries,
            cache,
            pcbparts=pcbparts,
            zenode=zenode,
            datasheets=datasheets,
            offline=args.offline,
            refresh=args.refresh,
            allow_defaults=args.allow_defaults,
            allow_digikey=args.allow_digikey,
        )
        if args.cache and rep.fetched_keys:
            cache.save_to_file(args.cache)

        out = {
            "cache_hits": rep.cache_hits,
            "provider_calls": rep.provider_calls,
            "fetched_keys": rep.fetched_keys,
            "unresolved": rep.unresolved,
            "errors": rep.errors,
            "zenode_records": rep.zenode_records,
            "zenode_spend_cents": rep.zenode_spend_cents,
        }
        if args.json:
            print(json.dumps(out, indent=2, sort_keys=True))
        else:
            print(
                f"resolved={len(rep.resolved)} cache_hits={rep.cache_hits} "
                f"provider_calls={rep.provider_calls} unresolved={len(rep.unresolved)}"
            )
            if datasheets is not None:
                for error in rep.errors:
                    print(error, file=sys.stderr)
        return 0 if not rep.unresolved and not layout_code else 1

    print("nothing to do: specify --terms-summary, --queries, or --audit", file=sys.stderr)
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
