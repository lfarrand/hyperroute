# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Selected-pad open-connection explanation and shareable findings (Plan item 62 / Step P3).

After a route preview (or against any saved unrouted report), lets a designer select an open
pad in KiCad and ask "Why is this open?":

- Resolves the selected pad by fixed physical pad identity (`pad_id`, `pad_uuid`, `ref`,
  `pad_number`, copper layers, and exact KiCad `(x_mm, y_mm)` coordinates) so two open pads on
  the same net with different causes NEVER conflate their report entries or witnesses.
- Reports the attempted connection (endpoints / disconnected target group), the observed
  blocker(s) and exact KiCad `(x_mm, y_mm)` location(s), and an explicit status:
    * `proved_blocker` — concrete blocker/obstruction proved for this specific pad,
    * `no_blocker`     — search found a clear path with no blocker (0 conflict/reverse cells),
    * `not_covered`    — report does not cover this selected pad (or was not checked),
    * `ambiguous`      — conflicting or tied witnesses / unresolvable duplicate pad label.
- Records a portable, path-free finding (`schema_version: 1`) carrying the board revision,
  net, physical pad identity, copper layer(s), coordinates, and viewport target so another
  designer can reopen the exact same finding on a second copy of the same board.
- Detects a stale board or rules revision BEFORE highlighting or selecting any item on the
  target board, refusing to highlight with explicit stale-revision diagnostics.
"""
import copy
import hashlib
import json
import math
import os
import re
import sys

HERE = os.path.dirname(os.path.realpath(__file__))
for _cand in (HERE, os.path.join(HERE, "..", "..", "tools")):
    if os.path.exists(os.path.join(_cand, "kicad_roundtrip.py")):
        _abs = os.path.abspath(_cand)
        if _abs not in sys.path:
            sys.path.insert(0, _abs)
        break

import connectivity_diff as cd  # noqa: E402
import connectivity_score as cs  # noqa: E402
import kicad_roundtrip as rt  # noqa: E402
import route_preview as rp  # noqa: E402

SCHEMA_VERSION = 1
FINDING_KIND = "hyperroute_pad_finding"
BUNDLE_KIND = "hyperroute_pad_findings_bundle"
COORD_FRAME = "kicad_mm_y_down"
FINDING_STATUSES = ("proved_blocker", "no_blocker", "not_covered", "ambiguous")
PAD_POS_TOL_MM = 0.05
DEFAULT_VIEWPORT_HALF_MM = 2.5

_WIN_ABS_PATH_RE = re.compile(r"^(?:[A-Za-z]:[\\/]|\\\\)")
_POSIX_LOCAL_PATH_RE = re.compile(
    r"^/(?:home|Users|tmp|var|opt|usr|etc|mnt|root|private|Volumes|workspace|github)/|"
    r"^/.+\.(?:kicad_pcb|kicad_pro|kicad_dru|dsn|ses|json)$"
)
_NON_PATH_KEYS = frozenset({"net", "label", "dsn_pin", "ref", "pad_number", "pad_id", "pad_uuid"})


def _portable_basename(path_str):
    """Return the final path component across both Windows (`\\`) and POSIX (`/`) separators."""
    cleaned = str(path_str or "").rstrip("\\/")
    if not cleaned:
        return ""
    return re.split(r"[\\/]", cleaned)[-1]


def _norm_net(name):
    return rt.plain_net_name(str(name)) if name else ""


def _clean_zero(val):
    return 0.0 if val == 0 else val


def _nm_to_mm(nm):
    if nm is None:
        return None
    return _clean_zero(round(int(nm) / 1e6, 3))


def _mm_to_nm(mm):
    if mm is None:
        return None
    return round(float(mm) * 1e6)


def _dsn_mm_to_kicad_mm(x_mm, y_mm):
    if x_mm is None or y_mm is None:
        return None
    return {
        "x_mm": _clean_zero(round(float(x_mm), 3)),
        "y_mm": _clean_zero(round(-float(y_mm), 3)),
    }


def _xy_dist_mm(a, b):
    return math.hypot(float(a["x_mm"]) - float(b["x_mm"]), float(a["y_mm"]) - float(b["y_mm"]))


def _point_to_segment_closest_mm(px, py, ax, ay, bx, by):
    dx = bx - ax
    dy = by - ay
    seg_sq = dx * dx + dy * dy
    if seg_sq <= 0.0:
        return ax, ay, math.hypot(px - ax, py - ay)
    t = ((px - ax) * dx + (py - ay) * dy) / seg_sq
    if t < 0.0:
        t = 0.0
    elif t > 1.0:
        t = 1.0
    cx = ax + t * dx
    cy = ay + t * dy
    return cx, cy, math.hypot(px - cx, py - cy)


def _norm_layers(layers):
    return sorted({str(layer) for layer in (layers or ()) if layer})


# ---------------------------------------------------------------------------
# Portable board & rules fingerprinting (path-free, cross-copy comparable)
# ---------------------------------------------------------------------------

def _strip_sexpr_blocks(text, head_names=("filled_polygon",)):
    """Remove top-level or nested S-expression blocks starting with `(head_name ...)` while
    respecting double-quoted strings and backslash escapes. Used so zone refills do not cause
    false stale-revision detections on `.kicad_pcb` files."""
    heads = set(head_names)
    out = []
    n = len(text)
    i = 0
    while i < n:
        ch = text[i]
        if ch == '"':
            start = i
            i += 1
            while i < n:
                if text[i] == "\\" and i + 1 < n:
                    i += 2
                    continue
                if text[i] == '"':
                    i += 1
                    break
                i += 1
            out.append(text[start:i])
            continue
        if ch == "(":
            j = i + 1
            while j < n and text[j].isspace():
                j += 1
            k = j
            while k < n and not text[k].isspace() and text[k] not in '()"':
                k += 1
            head = text[j:k]
            if head in heads:
                depth = 1
                i = k
                while i < n and depth > 0:
                    c = text[i]
                    if c == '"':
                        i += 1
                        while i < n:
                            if text[i] == "\\" and i + 1 < n:
                                i += 2
                                continue
                            if text[i] == '"':
                                i += 1
                                break
                            i += 1
                        continue
                    if c == "(":
                        depth += 1
                    elif c == ")":
                        depth -= 1
                    i += 1
                continue
        out.append(ch)
        i += 1
    return "".join(out)


def _canonicalize_kicad_pcb_text(text):
    """Canonicalize KiCad `.kicad_pcb` S-expression text for path-free design fingerprinting:
    strips transient zone `(filled_polygon ...)` blocks, normalizes `(fill yes ...)` to
    `(fill ...)`, and collapses formatting whitespace outside double-quoted strings."""
    stripped = _strip_sexpr_blocks(text.replace("\r\n", "\n").replace("\r", "\n"), ("filled_polygon",))
    tokens = []
    n = len(stripped)
    i = 0
    while i < n:
        ch = stripped[i]
        if ch.isspace():
            i += 1
            continue
        if ch == "(" or ch == ")":
            tokens.append(ch)
            i += 1
            continue
        if ch == '"':
            start = i
            i += 1
            while i < n:
                if stripped[i] == "\\" and i + 1 < n:
                    i += 2
                    continue
                if stripped[i] == '"':
                    i += 1
                    break
                i += 1
            tokens.append(stripped[start:i])
            continue
        start = i
        while i < n and not stripped[i].isspace() and stripped[i] not in '()"':
            i += 1
        tok = stripped[start:i]
        # KiCad flips `(fill (thermal_gap ...))` -> `(fill yes (thermal_gap ...))` on zone refill.
        if tok == "yes" and len(tokens) >= 2 and tokens[-2] == "(" and tokens[-1] == "fill":
            continue
        tokens.append(tok)
    return " ".join(tokens)


def fingerprint_kicad_pcb_file(board_path):
    """Compute a path-free SHA-256 of a `.kicad_pcb` file's design content (ignoring CRLF/LF,
    whitespace formatting, and transient zone refill geometry)."""
    with open(board_path, encoding="utf-8", errors="replace") as f:
        raw = f.read()
    canonical = _canonicalize_kicad_pcb_text(raw)
    return hashlib.sha256(canonical.encode("utf-8")).hexdigest()


def fingerprint_board_snapshot(snapshot):
    """Compute a path-free SHA-256 from a pure-Python `connectivity_score` board snapshot."""
    pads = sorted(
        (
            {
                "uuid": str(p.get("uuid") or ""),
                "ref": str(p.get("ref") or ""),
                "pad_number": str(p.get("pad_number") or ""),
                "x_nm": int(p.get("x_nm", 0)),
                "y_nm": int(p.get("y_nm", 0)),
                "layers": _norm_layers(p.get("layers")),
                "net": _norm_net(p.get("net") or ""),
                "off_board": bool(p.get("off_board", False)),
            }
            for p in (snapshot.get("pads") or ())
        ),
        key=lambda r: (r["uuid"], r["ref"], r["pad_number"], r["x_nm"], r["y_nm"], tuple(r["layers"])),
    )
    copper = []
    for item in (snapshot.get("copper_items") or ()):
        norm = rp._norm_copper_item(item)
        if norm is not None:
            copper.append(norm)
    copper.sort(key=rp._item_sort_key)
    groups = {
        _norm_net(net): sorted(sorted(g) for g in glist)
        for net, glist in sorted((snapshot.get("pad_groups_by_net") or {}).items())
    }
    payload = {"pads": pads, "copper": copper, "groups": groups}
    raw = json.dumps(payload, sort_keys=True, separators=(",", ":")).encode("utf-8")
    return hashlib.sha256(raw).hexdigest()


def capture_portable_board_state(
    *,
    live=None,
    board_path=None,
    original_path=None,
    copy_path=None,
    board_fingerprint=None,
    board_snapshot=None,
    existing_state=None,
):
    """Capture a portable, path-free board + rules revision snapshot.

    Two copies of the same board in different directories produce the EXACT same
    `board_revision` and `board_state_digest`, while any edit to pads, tracks, vias,
    footprints, `.kicad_dru`, or `.kicad_pro` / editor rules produces a different digest.
    """
    if existing_state is not None and isinstance(existing_state, dict):
        if "board_state_digest" in existing_state and "board_revision" in existing_state:
            return copy.deepcopy(existing_state)
        if "board_fingerprint" in existing_state and "rules" in existing_state:
            raw_rules = existing_state.get("rules") or {}
            eff_pro = raw_rules.get("editor_pro_rules_sha256") or raw_rules.get("saved_pro_rules_sha256")
            digest_fields = {
                "fingerprint_kind": "live",
                "board_fingerprint": str(existing_state["board_fingerprint"]),
                "dru_sha256": raw_rules.get("dru_sha256"),
                "pro_rules_sha256": eff_pro,
                "live_rules_fingerprint": raw_rules.get("live_rules_fingerprint"),
            }
            combined = hashlib.sha256(
                json.dumps(digest_fields, sort_keys=True, separators=(",", ":")).encode("utf-8")
            ).hexdigest()
            return {
                "board_revision": combined[:16],
                "combined_digest": combined,
                "preview_board_revision": existing_state.get("board_revision"),
                "board_state_digest": dict(digest_fields, combined_digest=combined, pcb_file_sha256=None),
            }

    if live is not None:
        orig = live.path() if original_path is None else original_path
        state = rp.capture_board_state(live, original_path=orig, copy_path=copy_path, board_fingerprint=board_fingerprint)
        raw_rules = state["rules"]
        eff_pro = raw_rules.get("editor_pro_rules_sha256") or raw_rules.get("saved_pro_rules_sha256")
        pcb_sha = (
            fingerprint_kicad_pcb_file(copy_path)
            if (copy_path and os.path.isfile(copy_path))
            else None
        )
        digest_fields = {
            "fingerprint_kind": "live",
            "board_fingerprint": state["board_fingerprint"],
            "dru_sha256": raw_rules.get("dru_sha256"),
            "pro_rules_sha256": eff_pro,
            "live_rules_fingerprint": raw_rules.get("live_rules_fingerprint"),
        }
        combined = hashlib.sha256(
            json.dumps(digest_fields, sort_keys=True, separators=(",", ":")).encode("utf-8")
        ).hexdigest()
        return {
            "board_revision": combined[:16],
            "combined_digest": combined,
            "preview_board_revision": state["board_revision"],
            "board_state_digest": dict(digest_fields, combined_digest=combined, pcb_file_sha256=pcb_sha),
        }

    if board_path is not None:
        pcb_sha = fingerprint_kicad_pcb_file(board_path)
        raw_rules = rp.capture_rules_fingerprint(board_path)
        eff_pro = raw_rules.get("saved_pro_rules_sha256")
        digest_fields = {
            "fingerprint_kind": "kicad_pcb_file",
            "board_fingerprint": pcb_sha,
            "dru_sha256": raw_rules.get("dru_sha256"),
            "pro_rules_sha256": eff_pro,
            "live_rules_fingerprint": None,
        }
        combined = hashlib.sha256(
            json.dumps(digest_fields, sort_keys=True, separators=(",", ":")).encode("utf-8")
        ).hexdigest()
        return {
            "board_revision": combined[:16],
            "combined_digest": combined,
            "preview_board_revision": None,
            "board_state_digest": dict(digest_fields, combined_digest=combined, pcb_file_sha256=pcb_sha),
        }

    if board_snapshot is not None:
        snap_fp = fingerprint_board_snapshot(board_snapshot)
        digest_fields = {
            "fingerprint_kind": "snapshot",
            "board_fingerprint": snap_fp,
            "dru_sha256": None,
            "pro_rules_sha256": None,
            "live_rules_fingerprint": None,
        }
        combined = hashlib.sha256(
            json.dumps(digest_fields, sort_keys=True, separators=(",", ":")).encode("utf-8")
        ).hexdigest()
        return {
            "board_revision": combined[:16],
            "combined_digest": combined,
            "preview_board_revision": None,
            "board_state_digest": dict(digest_fields, combined_digest=combined, pcb_file_sha256=None),
        }

    raise ValueError("one of live, board_path, board_snapshot, or existing_state is required")


def compare_portable_board_states(expected_finding, current_state):
    """Compare a finding's recorded board revision/digest against `current_state`.

    Returns `(is_fresh, stale_reasons, expected_rev, current_rev)`.
    """
    exp_rev = str(expected_finding.get("board_revision") or "")
    cur_rev = str(current_state.get("board_revision") or "")
    exp_d = expected_finding.get("board_state_digest") or {}
    cur_d = current_state.get("board_state_digest") or {}
    reasons = []

    if not exp_rev:
        return False, ["shared finding has no recorded board_revision"], exp_rev, cur_rev
    if not cur_rev:
        return False, ["current board has no board_revision"], exp_rev, cur_rev

    exp_kind = exp_d.get("fingerprint_kind")
    cur_kind = cur_d.get("fingerprint_kind")

    if exp_d and cur_d:
        if exp_kind == cur_kind:
            if exp_d.get("board_fingerprint") != cur_d.get("board_fingerprint"):
                reasons.append("board geometry or copper changed since the finding was recorded")
        elif exp_d.get("pcb_file_sha256") and cur_d.get("pcb_file_sha256"):
            if exp_d["pcb_file_sha256"] != cur_d["pcb_file_sha256"]:
                reasons.append("board file content changed since the finding was recorded")
        else:
            if exp_rev != cur_rev and exp_rev != str(current_state.get("preview_board_revision") or ""):
                reasons.append(
                    "board revision mismatch (%s != %s across incompatible fingerprint modes %s vs %s)"
                    % (exp_rev, cur_rev, exp_kind, cur_kind)
                )

        if exp_d.get("dru_sha256") != cur_d.get("dru_sha256"):
            reasons.append("custom design rules (.kicad_dru) changed since the finding was recorded")
        if exp_d.get("pro_rules_sha256") != cur_d.get("pro_rules_sha256"):
            reasons.append("project design rules (.kicad_pro / board setup) changed since the finding was recorded")
        if (
            exp_kind == cur_kind
            and exp_d.get("live_rules_fingerprint") != cur_d.get("live_rules_fingerprint")
        ):
            reasons.append("live board design rules changed since the finding was recorded")
        return (len(reasons) == 0), reasons, exp_rev, cur_rev

    if exp_rev != cur_rev and exp_rev != str(current_state.get("preview_board_revision") or ""):
        reasons.append("board revision mismatch (finding=%s, current=%s)" % (exp_rev, cur_rev))
    return (len(reasons) == 0), reasons, exp_rev, cur_rev


# ---------------------------------------------------------------------------
# Physical pad indexing and live-board selection helpers
# ---------------------------------------------------------------------------

def _canonical_board_pads(board_snapshot=None, preview=None):
    """Return canonical list of physical pad dicts (with `pad_id`, `x_mm`, `y_mm`, `dsn_pin`)."""
    raw_pads = []
    if isinstance(board_snapshot, dict) and board_snapshot.get("pads"):
        raw_pads = list(board_snapshot["pads"])
    elif isinstance(preview, dict) and preview.get("pads_by_net"):
        for plist in preview["pads_by_net"].values():
            raw_pads.extend(plist)

    if not raw_pads:
        return []

    if all("pad_id" in p for p in raw_pads):
        ordered = sorted(raw_pads, key=lambda p: p["pad_id"])
    else:
        ordered, _, _ = cs.assign_physical_pad_ids(raw_pads)

    # Compute DSN-style disambiguated pin names per footprint in deterministic physical order.
    by_ref = {}
    for p in ordered:
        by_ref.setdefault(p.get("ref", ""), []).append(p)
    dsn_pin_by_id = {}
    for ref, plist in by_ref.items():
        seen = {}
        plist_sorted = sorted(plist, key=lambda p: (p.get("pad_number", ""), p.get("x_nm", 0), p.get("y_nm", 0), p["pad_id"]))
        for p in plist_sorted:
            num = str(p.get("pad_number") or "")
            if num and num not in seen:
                seen[num] = 0
                pin_name = num
            else:
                seen[num] = seen.get(num, 0) + 1
                pin_name = "%s@%d" % (num, seen[num])
            dsn_pin_by_id[p["pad_id"]] = "%s-%s" % (ref, pin_name) if ref else pin_name

    out = []
    for p in ordered:
        x_nm = p.get("x_nm")
        y_nm = p.get("y_nm")
        x_mm = p["x_mm"] if p.get("x_mm") is not None else _nm_to_mm(x_nm)
        y_mm = p["y_mm"] if p.get("y_mm") is not None else _nm_to_mm(y_nm)
        if x_nm is None and x_mm is not None:
            x_nm = _mm_to_nm(x_mm)
        if y_nm is None and y_mm is not None:
            y_nm = _mm_to_nm(y_mm)
        ref = str(p.get("ref") or "")
        num = str(p.get("pad_number") or "")
        label = str(p.get("label") or ("%s-%s" % (ref, num) if (ref or num) else p["pad_id"]))
        dsn_pin = str(p.get("dsn_pin") or dsn_pin_by_id.get(p["pad_id"], label))
        out.append({
            "pad_id": str(p["pad_id"]),
            "pad_uuid": str(p.get("pad_uuid") or p.get("uuid") or ""),
            "ref": ref,
            "pad_number": num,
            "label": label,
            "dsn_pin": dsn_pin,
            "net": _norm_net(p.get("net") or ""),
            "copper_layers": _norm_layers(p.get("copper_layers") or p.get("layers")),
            "x_nm": x_nm,
            "y_nm": y_nm,
            "pad_coords_mm": (
                {"x_mm": _clean_zero(round(float(x_mm), 3)), "y_mm": _clean_zero(round(float(y_mm), 3))}
                if (x_mm is not None and y_mm is not None) else None
            ),
            "off_board": bool(p.get("off_board", False)),
            "off_board_why": str(p.get("off_board_why") or ""),
        })
    return out


def _pad_from_query_dict(query):
    """Build a normalized pad dict from a caller-supplied pad selector dict or string."""
    if isinstance(query, str):
        text = query.strip()
        ref, num = "", ""
        if "-" in text:
            ref, num = text.split("-", 1)
        return {
            "pad_id": "",
            "pad_uuid": "",
            "ref": ref,
            "pad_number": num,
            "label": text,
            "dsn_pin": text if "@" in text else "",
            "net": "",
            "copper_layers": [],
            "x_nm": None,
            "y_nm": None,
            "pad_coords_mm": None,
            "off_board": False,
            "off_board_why": "",
        }
    coords = query.get("pad_coords_mm")
    x_nm = query.get("x_nm")
    y_nm = query.get("y_nm")
    if coords is None:
        if query.get("x_mm") is not None and query.get("y_mm") is not None:
            coords = {
                "x_mm": _clean_zero(round(float(query["x_mm"]), 3)),
                "y_mm": _clean_zero(round(float(query["y_mm"]), 3)),
            }
        elif x_nm is not None and y_nm is not None:
            coords = {"x_mm": _nm_to_mm(x_nm), "y_mm": _nm_to_mm(y_nm)}
    else:
        coords = {
            "x_mm": _clean_zero(round(float(coords["x_mm"]), 3)),
            "y_mm": _clean_zero(round(float(coords["y_mm"]), 3)),
        }
    if x_nm is None and coords is not None:
        x_nm = _mm_to_nm(coords["x_mm"])
    if y_nm is None and coords is not None:
        y_nm = _mm_to_nm(coords["y_mm"])
    ref = str(query.get("ref") or "")
    num = str(query.get("pad_number") or "")
    label = str(query.get("label") or ("%s-%s" % (ref, num) if (ref or num) else ""))
    dsn_pin = str(query.get("dsn_pin") or "")
    pad_uuid = str(query.get("pad_uuid") or query.get("uuid") or "")
    pad_id = str(query.get("pad_id") or "")
    return {
        "pad_id": pad_id,
        "pad_uuid": pad_uuid,
        "ref": ref,
        "pad_number": num,
        "label": label,
        "dsn_pin": dsn_pin,
        "net": _norm_net(query.get("net") or ""),
        "copper_layers": _norm_layers(query.get("copper_layers") or query.get("layers")),
        "x_nm": x_nm,
        "y_nm": y_nm,
        "pad_coords_mm": coords,
        "off_board": bool(query.get("off_board", False)),
        "off_board_why": str(query.get("off_board_why") or ""),
    }


def resolve_physical_pad(query, board_pads, *, tol_mm=PAD_POS_TOL_MM):
    """Resolve `query` to a unique physical pad in `board_pads`.

    Returns `(pad_or_none, status, detail)` where `status` is `"matched"`, `"not_found"`,
    or `"ambiguous"`. Never guesses when duplicate pad labels or shared UUIDs collide.
    """
    q = _pad_from_query_dict(query)
    if not board_pads:
        if q["pad_id"] or q["pad_uuid"] or q["label"]:
            if not q["pad_id"]:
                q["pad_id"] = q["pad_uuid"] or q["dsn_pin"] or q["label"]
            return q, "matched", "direct_query"
        return None, "not_found", "no pad selector or board pads available"

    def _narrow_by_coords_and_meta(cands):
        if len(cands) <= 1:
            return cands
        # Narrow by net if provided.
        if q["net"]:
            by_net = [p for p in cands if p["net"] == q["net"]]
            if by_net:
                cands = by_net
        # Narrow by (ref, pad_number) if provided.
        if len(cands) > 1 and q["ref"] and q["pad_number"]:
            by_rp = [p for p in cands if p["ref"] == q["ref"] and p["pad_number"] == q["pad_number"]]
            if by_rp:
                cands = by_rp
        # Narrow by exact coordinate proximity.
        if len(cands) > 1 and q["pad_coords_mm"] is not None:
            near = [
                p for p in cands
                if p["pad_coords_mm"] is not None and _xy_dist_mm(p["pad_coords_mm"], q["pad_coords_mm"]) <= tol_mm
            ]
            if near:
                cands = near
        # Narrow by copper layers if provided.
        if len(cands) > 1 and q["copper_layers"]:
            by_l = [p for p in cands if p["copper_layers"] == q["copper_layers"]]
            if by_l:
                cands = by_l
        return cands

    # 1. Exact pad_id match.
    if q["pad_id"]:
        hits = [p for p in board_pads if p["pad_id"] == q["pad_id"]]
        if len(hits) == 1:
            return hits[0], "matched", "pad_id"

    # 2. Exact pad_uuid match (disambiguated by ref/pad_number/coords for shared UUIDs).
    if q["pad_uuid"]:
        hits = _narrow_by_coords_and_meta([p for p in board_pads if p["pad_uuid"] == q["pad_uuid"]])
        if len(hits) == 1:
            return hits[0], "matched", "pad_uuid"
        if len(hits) > 1:
            return None, "ambiguous", "multiple physical pads share UUID %s" % q["pad_uuid"]

    # 3. Exact dsn_pin match (e.g. "U1-MP@1").
    if q["dsn_pin"]:
        hits = _narrow_by_coords_and_meta([p for p in board_pads if p["dsn_pin"] == q["dsn_pin"]])
        if len(hits) == 1:
            return hits[0], "matched", "dsn_pin"
        if len(hits) > 1:
            return None, "ambiguous", "multiple physical pads match DSN pin %s" % q["dsn_pin"]

    # 4. Exact (ref, pad_number) or label split against known references.
    known_refs = {p["ref"] for p in board_pads if p["ref"]}
    ref, num = q["ref"], q["pad_number"]
    if (not ref or not num) and q["label"]:
        split = cs._split_pin_token(q["label"], known_refs)
        if split is not None:
            ref, num = split
    if ref and num:
        hits = _narrow_by_coords_and_meta(
            [p for p in board_pads if p["ref"] == ref and p["pad_number"] == num]
        )
        if len(hits) == 1:
            return hits[0], "matched", "ref_pad_number"
        if len(hits) > 1:
            return None, "ambiguous", "multiple physical pads share %s-%s without disambiguating coordinates" % (ref, num)

    # 5. Pure coordinate + net match (fallback when only coordinates & net are supplied).
    if q["pad_coords_mm"] is not None:
        hits = [
            p for p in board_pads
            if p["pad_coords_mm"] is not None
            and _xy_dist_mm(p["pad_coords_mm"], q["pad_coords_mm"]) <= tol_mm
            and (not q["net"] or p["net"] == q["net"])
        ]
        hits = _narrow_by_coords_and_meta(hits)
        if len(hits) == 1:
            return hits[0], "matched", "coords"
        if len(hits) > 1:
            return None, "ambiguous", "multiple physical pads exist at (%.3f, %.3f) mm" % (
                q["pad_coords_mm"]["x_mm"], q["pad_coords_mm"]["y_mm"]
            )

    return None, "not_found", "selected pad does not exist on the board"


def selected_pads_from_live(live, *, board_snapshot=None, preview=None):
    """Read selected pad(s) from a live board adapter or KiCad IPC `LiveBoard`.

    Supports:
    - Custom `live.selected_pads()` hook (used by adapters and tests),
    - Real `hr_kicad.LiveBoard` via `GetSelection` protobuf unpacking,
    - Fallback to empty list when the live stand-in has no pad-level selection API.
    """
    board_pads = _canonical_board_pads(board_snapshot=board_snapshot, preview=preview)
    if callable(getattr(live, "selected_pads", None)):
        raw = list(live.selected_pads() or ())
        resolved = []
        for item in raw:
            pad, status, _ = resolve_physical_pad(item, board_pads)
            resolved.append(pad if (status == "matched" and pad is not None) else _pad_from_query_dict(item))
        return resolved

    # Real hr_kicad.LiveBoard (kipy protobufs).
    if callable(getattr(live, "_raw", None)) and callable(getattr(live, "footprints", None)):
        try:
            from kipy.proto.board import board_types_pb2
            from kipy.proto.common.commands import editor_commands_pb2
            from kipy.util import board_layer
        except ImportError:
            return []
        pad_owner = {
            p["id"]: (f["ref"], p.get("name") or p.get("number", ""))
            for f in live.footprints()
            for p in f["pads"]
        }
        layer_names = {}
        if callable(getattr(live, "layers_by_name", None)):
            layer_names = {lid: lname for lname, lid in live.layers_by_name().items()}
        out = []
        for item in live._raw(editor_commands_pb2.GetSelection(), editor_commands_pb2.SelectionResponse):
            if item.type_url.rsplit(".", 1)[-1] != "Pad":
                continue
            pad_pb = board_types_pb2.Pad()
            item.Unpack(pad_pb)
            uid = pad_pb.id.value
            ref, dsn_name = pad_owner.get(uid, ("", pad_pb.number))
            cu_layers = sorted({
                layer_names[l]
                for l in pad_pb.pad_stack.layers
                if board_layer.is_copper_layer(l) and l in layer_names
            })
            x_nm = getattr(pad_pb.position, "x_nm", None)
            y_nm = getattr(pad_pb.position, "y_nm", None)
            query = {
                "pad_uuid": uid,
                "ref": ref,
                "pad_number": pad_pb.number,
                "dsn_pin": "%s-%s" % (ref, dsn_name) if ref else dsn_name,
                "label": "%s-%s" % (ref, pad_pb.number) if ref else pad_pb.number,
                "net": _norm_net(pad_pb.net.name),
                "copper_layers": cu_layers,
                "x_nm": x_nm,
                "y_nm": y_nm,
            }
            pad, status, _ = resolve_physical_pad(query, board_pads)
            out.append(pad if (status == "matched" and pad is not None) else _pad_from_query_dict(query))
        return out
    return []


# ---------------------------------------------------------------------------
# Matching a selected pad against unrouted report, connectivity_diff, and DRC
# ---------------------------------------------------------------------------

def _nearest_blocker_copper(blocker_net, ref_xy_mm, copper_items):
    """Find the closest copper item (track or via) belonging to `blocker_net` to `ref_xy_mm`."""
    if not blocker_net or ref_xy_mm is None or not copper_items:
        return None
    px, py = float(ref_xy_mm["x_mm"]), float(ref_xy_mm["y_mm"])
    best = None  # (dist_mm, layer, cx, cy, kind)
    for raw in copper_items:
        it = rp._norm_copper_item(raw)
        if it is None or it["net"] != blocker_net:
            continue
        if it["kind"] == "track":
            cx, cy, dist = _point_to_segment_closest_mm(
                px, py,
                it["start_mm"][0], it["start_mm"][1],
                it["end_mm"][0], it["end_mm"][1],
            )
            cand = (dist, it["layer"], _clean_zero(round(cx, 3)), _clean_zero(round(cy, 3)), "track")
        else:
            vx, vy = it["pos_mm"][0], it["pos_mm"][1]
            dist = math.hypot(px - vx, py - vy)
            vlayer = it["layers"][0] if it["layers"] else None
            cand = (dist, vlayer, vx, vy, "via")
        if best is None or cand[0] < best[0]:
            best = cand
    if best is None:
        return None
    return {
        "location_mm": {"x_mm": best[2], "y_mm": best[3]},
        "layer": best[1],
        "item_kind": best[4],
        "distance_mm": _clean_zero(round(best[0], 3)),
    }


def _match_pad_explain_entries(entries, pad, net_pads):
    """Match `.route.json` `explain` entries to THIS exact physical pad only.

    Returns `(matched_entries, ambiguous_entries)`. Never attributes another pad's entry on
    the same net to `pad`.
    """
    same_label_pads = [p for p in net_pads if p["label"] == pad["label"]]
    matched = []
    ambiguous = []

    for entry in entries:
        if not isinstance(entry, dict):
            continue
        # 1. Explicit pad_id / pad_uuid match.
        e_pid = entry.get("pad_id")
        e_uid = entry.get("pad_uuid") or entry.get("uuid")
        if e_pid:
            if str(e_pid) == pad["pad_id"]:
                matched.append(entry)
            continue
        if e_uid:
            if str(e_uid) == pad["pad_uuid"] and pad["pad_uuid"]:
                matched.append(entry)
            continue

        e_pad = str(entry.get("pad") or "")
        if not e_pad:
            continue

        # 2. Exact DSN disambiguated pin (e.g. "U1-MP@1") when duplicates exist.
        if pad["dsn_pin"] and e_pad == pad["dsn_pin"] and "@" in e_pad:
            matched.append(entry)
            continue

        if e_pad != pad["label"] and e_pad != pad["dsn_pin"]:
            continue

        # 3. Label matched; if only one physical pad on this net has this label, check optional
        # coordinate sanity only when multiple entries exist, else it is uniquely this pad.
        if len(same_label_pads) <= 1:
            matched.append(entry)
            continue

        # 4. Duplicate physical `(ref, pad_number)` on this net: require coordinates within tolerance.
        e_xy = _dsn_mm_to_kicad_mm(entry.get("x_mm"), entry.get("y_mm"))
        if e_xy is not None:
            near = [
                p for p in same_label_pads
                if p["pad_coords_mm"] is not None and _xy_dist_mm(p["pad_coords_mm"], e_xy) <= PAD_POS_TOL_MM
            ]
            if len(near) == 1:
                if near[0]["pad_id"] == pad["pad_id"]:
                    matched.append(entry)
                continue
        ambiguous.append(entry)

    return matched, ambiguous


def _build_attempted_connection(pad, net_pads, board_snapshot, drc_report, matched_entry):
    """Build the attempted connection summary (source group, nearest disconnected target, ratsnest)."""
    net = pad["net"]
    pad_by_id = {p["pad_id"]: p for p in net_pads}
    groups_map = (board_snapshot or {}).get("pad_groups_by_net") or {}
    raw_groups = groups_map.get(net)

    source_group = [pad["pad_id"]]
    target_groups = []
    pad_is_open = None

    if raw_groups is not None and net_pads:
        norm_groups = cs._normalize_groups([p["pad_id"] for p in net_pads], raw_groups)
        pad_is_open = len(norm_groups) >= 2
        for g in norm_groups:
            if pad["pad_id"] in g:
                source_group = list(g)
            else:
                target_groups.append(list(g))
    elif len(net_pads) >= 2:
        target_groups = [[p["pad_id"]] for p in net_pads if p["pad_id"] != pad["pad_id"]]

    # Pick nearest disconnected target pad (deterministic tie-break by pad_id).
    target_pad = None
    target_group_ids = []
    if target_groups:
        candidates = []
        for g in target_groups:
            for pid in g:
                tp = pad_by_id.get(pid)
                if tp is None:
                    continue
                if pad["pad_coords_mm"] is not None and tp["pad_coords_mm"] is not None:
                    d = _xy_dist_mm(pad["pad_coords_mm"], tp["pad_coords_mm"])
                else:
                    d = float("inf")
                candidates.append((d, pid, tp, g))
        if candidates:
            candidates.sort(key=lambda c: (c[0], c[1]))
            _, _, tp, tg = candidates[0]
            target_pad = {
                "pad_id": tp["pad_id"],
                "label": tp["label"],
                "pad_uuid": tp["pad_uuid"],
                "copper_layers": list(tp["copper_layers"]),
                "pad_coords_mm": dict(tp["pad_coords_mm"]) if tp["pad_coords_mm"] else None,
            }
            target_group_ids = list(tg)

    # Match KiCad DRC unconnected_items pair touching this pad if available.
    drc_pair = None
    for item in ((drc_report or {}).get("unconnected_items") or ()):
        subs = item.get("items") or ()
        touches_pad = False
        for sub in subs:
            sub_net = _norm_net(sub.get("net") or "") or cs._net_from_description(sub.get("description") or "")
            if pad["pad_uuid"] and sub.get("uuid") == pad["pad_uuid"] and (not sub_net or sub_net == net):
                touches_pad = True
                break
        if touches_pad:
            drc_pair = [
                {
                    "description": str(sub.get("description") or ""),
                    "uuid": str(sub.get("uuid") or ""),
                    "pos_mm": (
                        {
                            "x_mm": _clean_zero(round(float(sub["pos"]["x"]), 3)),
                            "y_mm": _clean_zero(round(float(sub["pos"]["y"]), 3)),
                        }
                        if isinstance(sub.get("pos"), dict) and "x" in sub["pos"] and "y" in sub["pos"]
                        else None
                    ),
                }
                for sub in subs
            ]
            pad_is_open = True
            break

    attempted = {
        "net": net,
        "from_pad": {
            "pad_id": pad["pad_id"],
            "label": pad["label"],
            "pad_uuid": pad["pad_uuid"],
            "copper_layers": list(pad["copper_layers"]),
            "pad_coords_mm": dict(pad["pad_coords_mm"]) if pad["pad_coords_mm"] else None,
        },
        "source_group_pad_ids": source_group,
        "target_pad": target_pad,
        "target_group_pad_ids": target_group_ids,
        "disconnected_group_count": len(target_groups) + (1 if target_groups else 0),
        "drc_unconnected_pair": drc_pair,
        "stage": matched_entry.get("stage") if isinstance(matched_entry, dict) else None,
        "path_mm": matched_entry.get("path_mm") if isinstance(matched_entry, dict) else None,
        "path_vias": matched_entry.get("path_vias") if isinstance(matched_entry, dict) else None,
    }
    return attempted, pad_is_open


def _normalize_observed_blocker(raw_b, *, entry_xy_mm, pad, copper_items, source):
    """Normalize one blocker record and attach exact KiCad `(x_mm, y_mm)` location."""
    b_net = _norm_net(raw_b.get("net") or "") or None
    cells = raw_b.get("cells")
    rev_cells = raw_b.get("reverse_cells")
    explicit_loc = None
    loc_source = None
    layer = str(raw_b["layer"]) if raw_b.get("layer") else None

    if isinstance(raw_b.get("location_mm"), dict) and "x_mm" in raw_b["location_mm"] and "y_mm" in raw_b["location_mm"]:
        explicit_loc = {
            "x_mm": _clean_zero(round(float(raw_b["location_mm"]["x_mm"]), 3)),
            "y_mm": _clean_zero(round(float(raw_b["location_mm"]["y_mm"]), 3)),
        }
        loc_source = "blocker_coords"
    elif isinstance(raw_b.get("location_kicad_mm"), (list, tuple)) and len(raw_b["location_kicad_mm"]) == 2:
        explicit_loc = {
            "x_mm": _clean_zero(round(float(raw_b["location_kicad_mm"][0]), 3)),
            "y_mm": _clean_zero(round(float(raw_b["location_kicad_mm"][1]), 3)),
        }
        loc_source = "blocker_coords"
    elif raw_b.get("x_mm") is not None and raw_b.get("y_mm") is not None:
        if raw_b.get("coord_frame") == COORD_FRAME:
            explicit_loc = {
                "x_mm": _clean_zero(round(float(raw_b["x_mm"]), 3)),
                "y_mm": _clean_zero(round(float(raw_b["y_mm"]), 3)),
            }
        else:
            explicit_loc = _dsn_mm_to_kicad_mm(raw_b["x_mm"], raw_b["y_mm"])
        loc_source = "blocker_coords"

    if explicit_loc is None and b_net and copper_items:
        anchor_xy = entry_xy_mm or pad["pad_coords_mm"]
        near = _nearest_blocker_copper(b_net, anchor_xy, copper_items)
        if near is not None:
            explicit_loc = near["location_mm"]
            loc_source = "nearest_blocker_copper"
            if layer is None and near["layer"]:
                layer = near["layer"]

    if explicit_loc is None and entry_xy_mm is not None:
        explicit_loc = dict(entry_xy_mm)
        loc_source = "explain_entry"
    elif explicit_loc is None and pad["pad_coords_mm"] is not None:
        explicit_loc = dict(pad["pad_coords_mm"])
        loc_source = "pad_location"

    if layer is None and pad["copper_layers"]:
        layer = pad["copper_layers"][0]

    kind = str(raw_b.get("kind") or "")
    if not kind:
        if b_net:
            c_int = int(cells or 0)
            r_int = int(rev_cells or 0)
            kind = "reverse_clearance" if (c_int == 0 and r_int > 0) else "copper_net"
        else:
            kind = "obstruction"

    item = str(raw_b.get("item") or "")
    if not item:
        if b_net:
            if kind == "reverse_clearance":
                item = "net %s clearance halo" % b_net
            else:
                item = "net %s copper" % b_net
        else:
            item = kind.replace("_", " ")

    return {
        "net": b_net,
        "kind": kind,
        "item": item,
        "cells": cells,
        "reverse_cells": rev_cells,
        "layer": layer,
        "location_mm": explicit_loc,
        "location_source": loc_source,
        "source": source,
    }


def _compute_viewport_target(pad, observed_blockers, attempted_connection):
    """Build the viewport target (`layer`, `center_mm`, `zoom_bbox_mm`) needed to jump to the spot."""
    center = dict(pad["pad_coords_mm"]) if pad["pad_coords_mm"] is not None else None
    pts = []
    if center is not None:
        pts.append((center["x_mm"], center["y_mm"]))
    for b in observed_blockers:
        loc = b.get("location_mm")
        if loc is not None:
            pts.append((loc["x_mm"], loc["y_mm"]))
            if center is None:
                center = dict(loc)
    tp = (attempted_connection or {}).get("target_pad")
    if tp and tp.get("pad_coords_mm") is not None:
        tloc = tp["pad_coords_mm"]
        # Include the target pad in the zoom box when within 25 mm so local context stays tight.
        if center is None or _xy_dist_mm(center, tloc) <= 25.0:
            pts.append((tloc["x_mm"], tloc["y_mm"]))

    if not pts:
        zoom_bbox = None
    else:
        xs = [p[0] for p in pts]
        ys = [p[1] for p in pts]
        span_x = max(xs) - min(xs)
        span_y = max(ys) - min(ys)
        margin = max(DEFAULT_VIEWPORT_HALF_MM, 0.25 * max(span_x, span_y))
        zoom_bbox = {
            "x_min_mm": _clean_zero(round(min(xs) - margin, 3)),
            "y_min_mm": _clean_zero(round(min(ys) - margin, 3)),
            "x_max_mm": _clean_zero(round(max(xs) + margin, 3)),
            "y_max_mm": _clean_zero(round(max(ys) + margin, 3)),
        }

    layer = pad["copper_layers"][0] if pad["copper_layers"] else None
    if layer is None and observed_blockers:
        layer = observed_blockers[0].get("layer")
    return {
        "coord_frame": COORD_FRAME,
        "layer": layer,
        "layers": list(pad["copper_layers"]),
        "center_mm": center,
        "zoom_bbox_mm": zoom_bbox,
    }


def _extract_copper_items(board_snapshot=None, preview=None):
    if isinstance(board_snapshot, dict) and board_snapshot.get("copper_items"):
        return list(board_snapshot["copper_items"])
    if isinstance(preview, dict):
        per_net = (preview.get("copper") or {}).get("per_net") or {}
        items = []
        for entry in per_net.values():
            items.extend(entry.get("proposed_items") or entry.get("original_items") or ())
        return items
    return []


def explain_selected_pad(
    selected_pad,
    *,
    board_name=None,
    route_report=None,
    preview=None,
    diff_report=None,
    gap_report=None,
    board_snapshot=None,
    drc_report=None,
    board_state=None,
    board_revision=None,
):
    """Answer "Why is this open?" for ONE selected physical pad without conflating sibling pads.

    Returns a versioned, portable finding dict (`schema_version: 1`) containing board revision,
    physical pad identity, attempted connection, status (`proved_blocker` | `no_blocker` |
    `not_covered` | `ambiguous`), observed blockers with exact `(x_mm, y_mm)` locations, and
    the viewport target needed to return to that exact spot.
    """
    if route_report is None and isinstance(preview, dict):
        route_report = preview.get("route_report")

    board_pads = _canonical_board_pads(board_snapshot=board_snapshot, preview=preview)
    pad, resolve_status, resolve_detail = resolve_physical_pad(selected_pad, board_pads)

    resolved_board_name = (
        str(board_name) if board_name
        else str((board_snapshot or {}).get("board") or (preview or {}).get("board") or "board")
    )
    # Keep board name strictly path-free (basename stem only across OSes).
    resolved_board_name = os.path.splitext(_portable_basename(resolved_board_name))[0]

    # Resolve board revision & portable state digest.
    state_obj = None
    if board_state is not None:
        state_obj = capture_portable_board_state(existing_state=board_state)
    elif board_snapshot is not None and not board_revision:
        state_obj = capture_portable_board_state(board_snapshot=board_snapshot)
    rev_str = (
        str(board_revision)
        if board_revision is not None and str(board_revision)
        else (
            state_obj["board_revision"] if state_obj is not None
            else str((preview or {}).get("board_revision") or "")
        )
    )
    state_digest = copy.deepcopy(state_obj["board_state_digest"]) if state_obj is not None else None

    if resolve_status != "matched" or pad is None:
        raw_q = _pad_from_query_dict(selected_pad)
        status = "ambiguous" if resolve_status == "ambiguous" else "not_covered"
        reason = "ambiguous_pad_selection" if status == "ambiguous" else "pad_not_found_on_board"
        return {
            "schema_version": SCHEMA_VERSION,
            "kind": FINDING_KIND,
            "coord_frame": COORD_FRAME,
            "board": resolved_board_name,
            "board_revision": rev_str,
            "board_state_digest": state_digest,
            "net": raw_q["net"],
            "pad_id": raw_q["pad_id"],
            "ref": raw_q["ref"],
            "pad_number": raw_q["pad_number"],
            "dsn_pin": raw_q["dsn_pin"],
            "label": raw_q["label"],
            "pad_uuid": raw_q["pad_uuid"],
            "copper_layers": list(raw_q["copper_layers"]),
            "pad_coords_mm": raw_q["pad_coords_mm"],
            "pad_is_open": None,
            "status": status,
            "reason": reason,
            "summary": "Could not identify selected pad uniquely: %s." % resolve_detail,
            "attempted_connection": None,
            "observed_blockers": [],
            "candidate_blockers": [],
            "viewport_target": _compute_viewport_target(raw_q, [], None),
            "witness": {"source": None, "stage": None, "explain_kind": None,
                        "conflict_cells": None, "reverse_cells": None,
                        "earliest_differing_pass": None, "changed_group_id": None},
        }

    net = pad["net"]
    net_pads = [p for p in board_pads if p["net"] == net] if (board_pads and net) else [pad]
    copper_items = _extract_copper_items(board_snapshot=board_snapshot, preview=preview)

    # Check connectivity_diff witness (if diff_report supplied) without letting another pad's
    # explain entry leak into this pad.
    diff_group = None
    diff_pass = None
    if isinstance(diff_report, dict):
        d_lookup = cd.explain_pad(
            diff_report,
            resolved_board_name,
            pad_id=pad["pad_id"],
            uuid=pad["pad_uuid"] or None,
            label=pad["label"] or None,
            net=net or None,
        )
        if d_lookup.get("covered") and d_lookup.get("matches"):
            # Prefer a split group if present (open on candidate arm).
            splits = [g for g in d_lookup["matches"] if g.get("change_kind") == "split"]
            diff_group = splits[0] if splits else d_lookup["matches"][0]
            diff_pass = (diff_group.get("evidence") or {}).get("earliest_differing_pass")

    # Collect per-pad report entries strictly for THIS physical pad.
    matched_explains = []
    ambiguous_explains = []
    net_in_report = False
    net_has_explain = False
    net_reasons = []
    pin_missing = False
    off_board_entry = None

    if isinstance(route_report, dict) and net:
        for detail in (route_report.get("unrouted_details") or ()):
            if _norm_net(detail.get("net") or "") != net:
                continue
            net_in_report = True
            net_reasons.extend(str(r) for r in (detail.get("reasons") or ()))
            raw_exp = detail.get("explain")
            if raw_exp is not None:
                net_has_explain = True
                m_e, a_e = _match_pad_explain_entries(raw_exp, pad, net_pads)
                matched_explains.extend(m_e)
                ambiguous_explains.extend(a_e)

        for mp in (route_report.get("pins_not_found") or ()):
            if _norm_net(mp.get("net") or "") == net and str(mp.get("pin") or "") in (pad["dsn_pin"], pad["label"]):
                pin_missing = True
                break

        for ob in (route_report.get("off_board_pads") or ()):
            if _norm_net(ob.get("net") or "") == net and str(ob.get("pad") or "") in (pad["dsn_pin"], pad["label"]):
                off_board_entry = ob
                break

    # If gap_report was supplied and no direct route_report entry was matched, check uniquely
    # matched gap_report explanation for THIS exact pad UUID / label.
    if not matched_explains and not ambiguous_explains and isinstance(gap_report, dict):
        gap_expls = gap_report.get("explanations") or []
        for conn_row in (gap_report.get("connections") or ()):
            if _norm_net(conn_row.get("net") or "") != net:
                continue
            ep_uuids = {str(ep.get("uuid") or "") for ep in (conn_row.get("endpoints") or ())}
            if pad["pad_uuid"] and pad["pad_uuid"] in ep_uuids:
                exp_idx = conn_row.get("explanation")
                if exp_idx is not None and 0 <= exp_idx < len(gap_expls):
                    ge = gap_expls[exp_idx]
                    if str(ge.get("pad") or "") in (pad["dsn_pin"], pad["label"]):
                        matched_explains.append(ge)

    # If diff_group has pad-matched explain witnesses and route_report wasn't passed separately.
    if not matched_explains and not ambiguous_explains and diff_group is not None:
        ev = diff_group.get("evidence") or {}
        for ew in (ev.get("explain_witnesses") or ()):
            mpids = list(ew.get("matched_pad_ids") or ())
            if len(mpids) == 1 and mpids[0] == pad["pad_id"]:
                loc_dsn = ew.get("location_dsn_mm")
                matched_explains.append({
                    "pad": ew.get("pad"),
                    "kind": ew.get("kind"),
                    "stage": ew.get("stage"),
                    "x_mm": loc_dsn[0] if loc_dsn else None,
                    "y_mm": loc_dsn[1] if loc_dsn else None,
                    "conflict_cells": ew.get("conflict_cells"),
                    "reverse_cells": ew.get("reverse_cells"),
                    "path_mm": ew.get("path_mm"),
                    "path_vias": ew.get("path_vias"),
                    "blockers": ew.get("blockers"),
                })

    primary_entry = matched_explains[0] if matched_explains else None
    attempted, pad_is_open = _build_attempted_connection(pad, net_pads, board_snapshot, drc_report, primary_entry)

    def _finish(status, reason, summary, observed_blockers=(), candidate_blockers=(), witness_extra=None):
        obs = list(observed_blockers)
        cands = list(candidate_blockers)
        w = {
            "source": None,
            "stage": primary_entry.get("stage") if isinstance(primary_entry, dict) else None,
            "explain_kind": primary_entry.get("kind") if isinstance(primary_entry, dict) else None,
            "conflict_cells": primary_entry.get("conflict_cells") if isinstance(primary_entry, dict) else None,
            "reverse_cells": primary_entry.get("reverse_cells") if isinstance(primary_entry, dict) else None,
            "earliest_differing_pass": diff_pass,
            "changed_group_id": diff_group.get("change_id") if diff_group else None,
        }
        if witness_extra:
            w.update(witness_extra)
        return {
            "schema_version": SCHEMA_VERSION,
            "kind": FINDING_KIND,
            "coord_frame": COORD_FRAME,
            "board": resolved_board_name,
            "board_revision": rev_str,
            "board_state_digest": state_digest,
            "net": net,
            "pad_id": pad["pad_id"],
            "ref": pad["ref"],
            "pad_number": pad["pad_number"],
            "dsn_pin": pad["dsn_pin"],
            "label": pad["label"],
            "pad_uuid": pad["pad_uuid"],
            "copper_layers": list(pad["copper_layers"]),
            "pad_coords_mm": dict(pad["pad_coords_mm"]) if pad["pad_coords_mm"] else None,
            "pad_is_open": pad_is_open,
            "status": status,
            "reason": reason,
            "summary": summary,
            "attempted_connection": attempted,
            "observed_blockers": obs,
            "candidate_blockers": cands,
            "viewport_target": _compute_viewport_target(pad, obs or cands, attempted),
            "witness": w,
        }

    # Case 0: Unassigned pad (no net).
    if not net:
        return _finish(
            "not_covered",
            "pad_has_no_net",
            "Pad %s has no net assigned, so no connection was attempted." % pad["label"],
        )

    # Case 1: Ambiguous duplicate pad label in explain entries.
    if ambiguous_explains and not matched_explains:
        cands = []
        for ae in ambiguous_explains:
            exy = _dsn_mm_to_kicad_mm(ae.get("x_mm"), ae.get("y_mm"))
            for b in (ae.get("blockers") or ()):
                if isinstance(b, dict):
                    cands.append(_normalize_observed_blocker(
                        b, entry_xy_mm=exy, pad=pad, copper_items=copper_items, source="ambiguous_pad_explain"
                    ))
        return _finish(
            "ambiguous",
            "ambiguous_pad_label",
            "Report entry for %s matches multiple physical pads on net '%s' and cannot be attributed uniquely."
            % (pad["label"], net),
            candidate_blockers=cands,
            witness_extra={"source": "explain_unrouted"},
        )

    # Case 2: Direct per-pad explain entries matched for THIS exact pad.
    if matched_explains:
        cause_records = []  # (cause_kind, obs_blockers, entry)
        no_blocker_entries = []
        not_checked_entries = []

        for e in matched_explains:
            kind = str(e.get("kind") or "")
            exy = _dsn_mm_to_kicad_mm(e.get("x_mm"), e.get("y_mm"))
            if kind in ("not checked (time limit)", "not checked (iteration limit)"):
                not_checked_entries.append((kind, e))
            elif kind in ("no blocker", "clear", "no_blocker"):
                no_blocker_entries.append(e)
            elif kind == "static":
                b = _normalize_observed_blocker(
                    {"net": None, "kind": "static", "item": "static obstacle (boxed in)"},
                    entry_xy_mm=exy, pad=pad, copper_items=copper_items, source="explain_unrouted",
                )
                cause_records.append(("static", [b], e))
            elif kind == "no terminal":
                b = _normalize_observed_blocker(
                    {"net": None, "kind": "no_terminal", "item": "no legal grid terminal on pad"},
                    entry_xy_mm=exy, pad=pad, copper_items=copper_items, source="explain_unrouted",
                )
                cause_records.append(("no_terminal", [b], e))
            elif kind == "blocked by other nets":
                raw_b = e.get("blockers")
                f_cells = e.get("conflict_cells")
                r_cells = e.get("reverse_cells")
                if raw_b is None or f_cells is None or r_cells is None:
                    not_checked_entries.append(("incomplete_explain_fields", e))
                elif f_cells == 0 and r_cells == 0 and len(raw_b) == 0:
                    no_blocker_entries.append(e)
                else:
                    pos_b = [
                        _normalize_observed_blocker(
                            b, entry_xy_mm=exy, pad=pad, copper_items=copper_items, source="explain_unrouted"
                        )
                        for b in raw_b
                        if isinstance(b, dict) and b.get("net")
                        and (int(b.get("cells") or 0) + int(b.get("reverse_cells") or 0) > 0)
                    ]
                    if not pos_b:
                        no_blocker_entries.append(e)
                    else:
                        cause_records.append(("copper_blocker", pos_b, e))
            else:
                not_checked_entries.append(("unrecognized_explain_kind:%s" % kind, e))

        # Conflicting witnesses for the same physical pad -> ambiguous!
        cause_kinds = {ck for ck, _, _ in cause_records}
        if (
            len(cause_kinds) > 1
            or (cause_records and no_blocker_entries)
            or (cause_records and not_checked_entries)
        ):
            all_cands = [b for _, bl, _ in cause_records for b in bl]
            return _finish(
                "ambiguous",
                "conflicting_pad_witnesses",
                "Multiple report entries for pad %s on net '%s' disagree on the cause." % (pad["label"], net),
                candidate_blockers=all_cands,
                witness_extra={"source": "explain_unrouted"},
            )

        if not cause_records and no_blocker_entries:
            e0 = no_blocker_entries[0]
            return _finish(
                "no_blocker",
                "clear_path_no_blocker",
                (
                    "Search found no blocker for pad %s on net '%s' (0 conflict cells, 0 reverse cells; "
                    "a legal path was missed during routing)."
                ) % (pad["label"], net),
                witness_extra={
                    "source": "explain_unrouted",
                    "stage": e0.get("stage"),
                    "explain_kind": e0.get("kind"),
                    "conflict_cells": e0.get("conflict_cells", 0),
                    "reverse_cells": e0.get("reverse_cells", 0),
                },
            )

        if not cause_records and not_checked_entries:
            tag, e0 = not_checked_entries[0]
            reason = "not_checked_limit" if tag.startswith("not checked") else "incomplete_explain_entry"
            return _finish(
                "not_covered",
                reason,
                "Unrouted report did not complete an obstruction check for pad %s on net '%s' (%s)."
                % (pad["label"], net, tag),
                witness_extra={"source": "explain_unrouted", "stage": e0.get("stage"), "explain_kind": e0.get("kind")},
            )

        # Single agreed cause kind across matched entries.
        sole_kind = next(iter(cause_kinds))
        if sole_kind in ("static", "no_terminal"):
            obs = cause_records[0][1]
            loc = obs[0].get("location_mm")
            where = " at (%.3f, %.3f) mm" % (loc["x_mm"], loc["y_mm"]) if loc else ""
            return _finish(
                "proved_blocker",
                "explain_%s" % sole_kind,
                "Pad %s on net '%s' is blocked by %s%s." % (pad["label"], net, obs[0]["item"], where),
                observed_blockers=obs,
                witness_extra={"source": "explain_unrouted"},
            )

        # Copper blocker(s): detect disjoint blocker sets across multiple matched entries,
        # then rank and check for tied top blockers.
        if len(cause_records) > 1:
            per_entry_nets = [{b["net"] for b in bl if b.get("net")} for _, bl, _ in cause_records]
            if per_entry_nets and not set.intersection(*per_entry_nets):
                all_cands = [b for _, bl, _ in cause_records for b in bl]
                return _finish(
                    "ambiguous",
                    "conflicting_pad_witnesses",
                    "Multiple report entries for pad %s on net '%s' report disjoint blocking nets."
                    % (pad["label"], net),
                    candidate_blockers=all_cands,
                    witness_extra={"source": "explain_unrouted"},
                )

        all_b = [b for _, bl, _ in cause_records for b in bl]
        b_status, ranked, tied_cands = cd._select_primary_blocker_status(all_b)
        if b_status == "tied":
            names = ", ".join(b["net"] for b in tied_cands if b.get("net"))
            return _finish(
                "ambiguous",
                "tied_top_blockers",
                "Pad %s on net '%s' has tied top blocking nets (%s); primary cause is ambiguous."
                % (pad["label"], net, names),
                candidate_blockers=tied_cands,
                witness_extra={"source": "explain_unrouted"},
            )

        # Preserve full enriched fields (location_mm, layer, item) in ranked order.
        by_net_best = {}
        for b in all_b:
            bn = b["net"]
            if bn not in by_net_best or cd._blocker_rank_key(b) > cd._blocker_rank_key(by_net_best[bn]):
                by_net_best[bn] = b
        ranked_enriched = [by_net_best[r["net"]] for r in ranked if r["net"] in by_net_best]
        primary = ranked_enriched[0]
        loc = primary.get("location_mm")
        where = " at (%.3f, %.3f) mm" % (loc["x_mm"], loc["y_mm"]) if loc else ""
        layer_txt = (" on %s" % primary["layer"]) if primary.get("layer") else ""
        return _finish(
            "proved_blocker",
            "explain_copper_blocker",
            "Pad %s on net '%s' is blocked by %s%s%s (%s conflict, %s reverse cells)."
            % (
                pad["label"],
                net,
                primary["item"],
                layer_txt,
                where,
                primary.get("cells"),
                primary.get("reverse_cells"),
            ),
            observed_blockers=ranked_enriched,
            witness_extra={"source": "explain_unrouted"},
        )

    # Case 3: Pad missing in DSN or off-board.
    if pin_missing:
        b = _normalize_observed_blocker(
            {"net": None, "kind": "missing_pin", "item": "pin %s missing from DSN placement" % pad["label"]},
            entry_xy_mm=pad["pad_coords_mm"], pad=pad, copper_items=copper_items, source="pins_not_found",
        )
        return _finish(
            "proved_blocker",
            "dsn_pin_not_found",
            "Pad %s on net '%s' was not found in the exported DSN placement." % (pad["label"], net),
            observed_blockers=[b],
            witness_extra={"source": "pins_not_found"},
        )

    if off_board_entry is not None or pad["off_board"]:
        why = (off_board_entry or {}).get("why") or pad["off_board_why"] or "outside board outline"
        b = _normalize_observed_blocker(
            {"net": None, "kind": "off_board", "item": "pad off board (%s)" % why},
            entry_xy_mm=pad["pad_coords_mm"], pad=pad, copper_items=copper_items, source="off_board",
        )
        return _finish(
            "proved_blocker",
            "pad_off_board",
            "Pad %s on net '%s' is off the board (%s) and was excluded from routing." % (pad["label"], net, why),
            observed_blockers=[b],
            witness_extra={"source": "off_board"},
        )

    # Case 4: Report does not cover this selected pad — report honestly without guessing!
    if pad_is_open is False:
        return _finish(
            "not_covered",
            "pad_already_connected",
            "Pad %s on net '%s' is already connected on the board and has no unrouted report entry."
            % (pad["label"], net),
        )
    if route_report is None and diff_report is None and gap_report is None:
        return _finish(
            "not_covered",
            "report_missing",
            "No unrouted report is available to explain pad %s on net '%s'." % (pad["label"], net),
        )
    if net_in_report and not net_has_explain:
        extra = (" (%s)" % "; ".join(net_reasons)) if net_reasons else ""
        return _finish(
            "not_covered",
            "explain_unrouted_missing",
            "Report lists net '%s' as unrouted%s, but has no per-pad --explain-unrouted entries covering pad %s."
            % (net, extra, pad["label"]),
        )
    if net_in_report and net_has_explain:
        return _finish(
            "not_covered",
            "pad_not_in_report",
            "Unrouted report covers other pad(s) on net '%s', but has no entry for selected pad %s."
            % (net, pad["label"]),
        )
    return _finish(
        "not_covered",
        "net_not_in_report",
        "Unrouted report does not cover pad %s (net '%s' has no unrouted entry)." % (pad["label"], net),
    )


def explain_pad_from_preview(controller, *, selected_pad=None, drc_report=None, board_snapshot=None):
    """Explain an open pad selected in KiCad right after a P2 `RoutePreviewController` run."""
    preview = controller.preview
    pad_query = selected_pad
    if pad_query is None:
        pads = selected_pads_from_live(controller.live, board_snapshot=board_snapshot, preview=preview)
        if not pads:
            raise ValueError("Select one open pad in KiCad first to ask 'Why is this open?'.")
        if len(pads) > 1:
            raise ValueError("Select a single pad to explain (currently %d pads are selected)." % len(pads))
        pad_query = pads[0]
    state = capture_portable_board_state(existing_state=controller.initial_state)
    return explain_selected_pad(
        pad_query,
        board_name=preview.get("board"),
        route_report=controller.report or preview.get("route_report"),
        preview=preview,
        board_snapshot=board_snapshot,
        drc_report=drc_report,
        board_state=state,
    )


# ---------------------------------------------------------------------------
# Portable shareable finding save, validation, and reopen on a second copy
# ---------------------------------------------------------------------------

def _is_local_path_str(text):
    return bool(_WIN_ABS_PATH_RE.match(text) or _POSIX_LOCAL_PATH_RE.match(text))


def _contains_local_path(value, key=None):
    if isinstance(value, str):
        if key in _NON_PATH_KEYS:
            return False
        return _is_local_path_str(value)
    if isinstance(value, dict):
        return any(_contains_local_path(v, k) for k, v in value.items())
    if isinstance(value, (list, tuple)):
        return any(_contains_local_path(v, key) for v in value)
    return False


def is_portable_finding(payload):
    """True iff `payload` contains no machine-local absolute file paths."""
    return not _contains_local_path(payload)


def _strip_local_paths(obj, key=None):
    """Recursively sanitize any stray local path strings (keeping basenames) so exports stay portable.

    Never mutates KiCad hierarchical net names (such as `"/sheet1/SPI_MOSI"`).
    """
    if isinstance(obj, dict):
        out = {}
        for k, v in obj.items():
            if k.endswith("_path") and isinstance(v, str):
                out[k] = _portable_basename(v)
            else:
                out[k] = _strip_local_paths(v, k)
        return out
    if isinstance(obj, list):
        return [_strip_local_paths(v, key) for v in obj]
    if isinstance(obj, str) and key not in _NON_PATH_KEYS and _is_local_path_str(obj):
        return _portable_basename(obj)
    return obj


def serialize_shared_finding(finding):
    """Validate and return a clean, path-free portable finding dict ready for JSON export."""
    if not isinstance(finding, dict) or finding.get("kind") != FINDING_KIND:
        raise ValueError("expected a %s dict" % FINDING_KIND)
    if finding.get("schema_version") != SCHEMA_VERSION:
        raise ValueError("unsupported finding schema_version: %r" % (finding.get("schema_version"),))
    if not finding.get("board_revision"):
        raise ValueError("cannot share a finding without a recorded board_revision")
    cleaned = _strip_local_paths(copy.deepcopy(finding))
    cleaned["board"] = os.path.splitext(_portable_basename(str(cleaned.get("board") or "board")))[0]
    return cleaned


def save_shared_finding(finding, out_path):
    """Write a portable shared finding JSON file (no machine-local paths)."""
    payload = serialize_shared_finding(finding)
    parent = os.path.dirname(os.path.abspath(out_path))
    if parent:
        os.makedirs(parent, exist_ok=True)
    with open(out_path, "w", encoding="utf-8") as f:
        json.dump(payload, f, indent=2, sort_keys=True)
        f.write("\n")
    return payload


def save_shared_bundle(findings, out_path, *, board_name=None, board_revision=None):
    """Save multiple portable findings as one shareable report bundle JSON."""
    cleaned = [serialize_shared_finding(item) for item in findings]
    if not cleaned:
        raise ValueError("cannot save an empty findings bundle")
    rev = board_revision or cleaned[0]["board_revision"]
    bname = os.path.splitext(_portable_basename(str(board_name or cleaned[0]["board"])))[0]
    bundle = {
        "schema_version": SCHEMA_VERSION,
        "kind": BUNDLE_KIND,
        "coord_frame": COORD_FRAME,
        "board": bname,
        "board_revision": rev,
        "findings": cleaned,
    }
    parent = os.path.dirname(os.path.abspath(out_path))
    if parent:
        os.makedirs(parent, exist_ok=True)
    with open(out_path, "w", encoding="utf-8") as f:
        json.dump(bundle, f, indent=2, sort_keys=True)
        f.write("\n")
    return bundle


def load_shared_finding(finding_or_path, *, index=0, pad_id=None, label=None):
    """Load a shared finding from a file path or dict (supporting single findings and bundles)."""
    if isinstance(finding_or_path, (str, os.PathLike)):
        with open(finding_or_path, encoding="utf-8") as f:
            data = json.load(f)
    elif isinstance(finding_or_path, dict):
        data = copy.deepcopy(finding_or_path)
    else:
        raise ValueError("finding_or_path must be a file path or dict")

    if not isinstance(data, dict):
        raise ValueError("shared finding JSON must be an object")
    if data.get("schema_version") != SCHEMA_VERSION:
        raise ValueError("unsupported shared finding schema_version: %r" % (data.get("schema_version"),))

    if data.get("kind") == BUNDLE_KIND:
        items = data.get("findings") or []
        if not items:
            raise ValueError("shared findings bundle contains no findings")
        if pad_id:
            for item in items:
                if item.get("pad_id") == pad_id:
                    return item
            raise ValueError("pad_id %r not found in shared findings bundle" % (pad_id,))
        if label:
            for item in items:
                if item.get("label") == label or item.get("dsn_pin") == label:
                    return item
            raise ValueError("pad %r not found in shared findings bundle" % (label,))
        if index < 0 or index >= len(items):
            raise IndexError("bundle finding index %d out of range (0..%d)" % (index, len(items) - 1))
        return items[index]

    if data.get("kind") != FINDING_KIND:
        raise ValueError("unexpected shared finding kind: %r" % (data.get("kind"),))
    return data


def _highlight_pad_on_live(live, resolved_pad, viewport_target, finding):
    """Select/highlight the verified pad on `live` (called ONLY after revision verification)."""
    if live is None:
        return False
    if callable(getattr(live, "focus_finding", None)):
        return bool(live.focus_finding(resolved_pad, viewport_target, finding))
    if callable(getattr(live, "select_pad_by_uuid", None)) and resolved_pad.get("pad_uuid"):
        return bool(live.select_pad_by_uuid(resolved_pad["pad_uuid"]))
    if callable(getattr(live, "select_pad", None)):
        pin_name = resolved_pad.get("dsn_pin") or resolved_pad.get("label")
        if pin_name:
            return bool(live.select_pad(pin_name))
    return False


def reopen_shared_finding(
    finding_or_path,
    *,
    live=None,
    board_path=None,
    board_snapshot=None,
    current_state=None,
    original_path=None,
    copy_path=None,
    highlight=True,
    index=0,
    pad_id=None,
    label=None,
    tol_mm=PAD_POS_TOL_MM,
):
    """Reopen a saved finding on a (possibly second) copy of the board.

    Strictly verifies `board_revision` BEFORE highlighting or selecting any pad:
    - On revision/rules mismatch, refuses highlighting (`stale=True`, `highlighted=False`)
      and returns explicit stale-revision diagnostics.
    - When revision matches, resolves the exact physical pad, verifies net, copper layer(s),
      and `(x_mm, y_mm)` location on the target copy, and highlights the pad/viewport target.
    """
    finding = load_shared_finding(finding_or_path, index=index, pad_id=pad_id, label=label)

    # 1. Compute target board state and verify revision BEFORE touching selection or UI!
    if current_state is not None:
        cur_state = capture_portable_board_state(existing_state=current_state)
    else:
        cur_state = capture_portable_board_state(
            live=live,
            board_path=board_path,
            original_path=original_path,
            copy_path=copy_path,
            board_snapshot=board_snapshot,
        )

    is_fresh, stale_reasons, exp_rev, cur_rev = compare_portable_board_states(finding, cur_state)
    if not is_fresh:
        return {
            "ok": False,
            "highlighted": False,
            "stale": True,
            "status": "stale_board_revision",
            "expected_revision": exp_rev,
            "current_revision": cur_rev,
            "stale_reasons": stale_reasons,
            "message": (
                "Stale board revision (finding=%s, current=%s): %s. "
                "Refused to highlight finding on the modified board."
            ) % (exp_rev, cur_rev, "; ".join(stale_reasons)),
            "finding": finding,
            "resolved_pad": None,
            "verified": {
                "revision_matched": False,
                "pad_matched": False,
                "net_matched": False,
                "layer_matched": False,
                "location_matched": False,
                "location_error_mm": None,
            },
            "viewport_target": None,
        }

    # 2. Revision matched! Extract target board pads if not already supplied.
    snap = board_snapshot
    disk_path = board_path
    if disk_path is None:
        for cand in (copy_path, original_path, live.path() if (live is not None and callable(getattr(live, "path", None))) else None):
            if cand and os.path.isfile(cand):
                disk_path = cand
                break
    if snap is None and disk_path is not None and os.path.isfile(disk_path):
        try:
            snap = cs.extract_kicad_board_snapshot(disk_path, refill=False)
        except ImportError:
            import board_fact_verify as bfv
            snap = bfv.extract_native_board_facts(disk_path, use_kicad_live=False)
    target_pads = _canonical_board_pads(board_snapshot=snap)
    if not target_pads and live is not None and callable(getattr(live, "board_pads", None)):
        target_pads = _canonical_board_pads(board_snapshot={"pads": live.board_pads()})

    pad_query = {
        "pad_id": finding.get("pad_id"),
        "pad_uuid": finding.get("pad_uuid"),
        "ref": finding.get("ref"),
        "pad_number": finding.get("pad_number"),
        "dsn_pin": finding.get("dsn_pin"),
        "label": finding.get("label"),
        "net": finding.get("net"),
        "copper_layers": finding.get("copper_layers"),
        "pad_coords_mm": finding.get("pad_coords_mm"),
    }
    resolved_pad, res_status, res_detail = resolve_physical_pad(pad_query, target_pads, tol_mm=tol_mm)
    if res_status != "matched" or resolved_pad is None:
        return {
            "ok": False,
            "highlighted": False,
            "stale": False,
            "status": "pad_not_found",
            "expected_revision": exp_rev,
            "current_revision": cur_rev,
            "stale_reasons": [],
            "message": "Could not resolve pad %s on the target board: %s." % (finding.get("label") or finding.get("pad_id"), res_detail),
            "finding": finding,
            "resolved_pad": None,
            "verified": {
                "revision_matched": True,
                "pad_matched": False,
                "net_matched": False,
                "layer_matched": False,
                "location_matched": False,
                "location_error_mm": None,
            },
            "viewport_target": None,
        }

    # Verify net, copper layer(s), and exact coordinates match on the second copy.
    exp_net = _norm_net(finding.get("net") or "")
    net_ok = (not exp_net) or (resolved_pad["net"] == exp_net)

    exp_layers = _norm_layers(finding.get("copper_layers"))
    vp = copy.deepcopy(finding.get("viewport_target") or {})
    vp_layer = vp.get("layer")
    res_layers = resolved_pad["copper_layers"]
    layer_ok = True
    if exp_layers:
        layer_ok = (exp_layers == res_layers)
    if vp_layer:
        layer_ok = layer_ok and (vp_layer in res_layers)

    exp_xy = finding.get("pad_coords_mm")
    res_xy = resolved_pad.get("pad_coords_mm")
    loc_err = None
    loc_ok = True
    if exp_xy is not None:
        if res_xy is None:
            loc_ok = False
        else:
            loc_err = _clean_zero(round(_xy_dist_mm(exp_xy, res_xy), 4))
            loc_ok = loc_err <= tol_mm

    if not (net_ok and layer_ok and loc_ok):
        mismatches = []
        if not net_ok:
            mismatches.append("net %r != %r" % (resolved_pad["net"], exp_net))
        if not layer_ok:
            mismatches.append("layers %r do not match expected %r (target layer %r)" % (res_layers, exp_layers, vp_layer))
        if not loc_ok:
            if loc_err is None:
                mismatches.append("target pad has no coordinates to verify against expected %r" % (exp_xy,))
            else:
                mismatches.append("location drifted by %.3f mm (> %.3f mm)" % (loc_err, tol_mm))
        return {
            "ok": False,
            "highlighted": False,
            "stale": False,
            "status": "pad_mismatch",
            "expected_revision": exp_rev,
            "current_revision": cur_rev,
            "stale_reasons": [],
            "message": "Pad %s on the target board does not match the saved finding: %s."
            % (resolved_pad["label"], "; ".join(mismatches)),
            "finding": finding,
            "resolved_pad": resolved_pad,
            "verified": {
                "revision_matched": True,
                "pad_matched": True,
                "net_matched": net_ok,
                "layer_matched": layer_ok,
                "location_matched": loc_ok,
                "location_error_mm": loc_err,
            },
            "viewport_target": None,
        }

    # Build verified viewport target anchored to the resolved pad on the second copy.
    if not vp:
        vp = _compute_viewport_target(resolved_pad, finding.get("observed_blockers") or (), finding.get("attempted_connection"))
    elif vp.get("center_mm") is None and res_xy is not None:
        vp["center_mm"] = dict(res_xy)
    if vp.get("layer") is None and res_layers:
        vp["layer"] = res_layers[0]

    highlighted = _highlight_pad_on_live(live, resolved_pad, vp, finding) if highlight else False
    return {
        "ok": True,
        "highlighted": highlighted,
        "stale": False,
        "status": "ok",
        "expected_revision": exp_rev,
        "current_revision": cur_rev,
        "stale_reasons": [],
        "message": (
            "Verified board revision %s and located pad %s on net '%s' (layer %s, (%.3f, %.3f) mm)."
            % (
                cur_rev,
                resolved_pad["label"],
                resolved_pad["net"],
                vp.get("layer") or "unknown",
                res_xy["x_mm"] if res_xy else 0.0,
                res_xy["y_mm"] if res_xy else 0.0,
            )
        ),
        "finding": finding,
        "resolved_pad": resolved_pad,
        "verified": {
            "revision_matched": True,
            "pad_matched": True,
            "net_matched": True,
            "layer_matched": True,
            "location_matched": True,
            "location_error_mm": loc_err,
        },
        "viewport_target": vp,
    }


# ---------------------------------------------------------------------------
# Human-readable formatting for LogUi & WxUi
# ---------------------------------------------------------------------------

def format_finding_text(finding):
    """Format a pad finding as a concise, unambiguous multi-line explanation."""
    xy = finding.get("pad_coords_mm")
    where = "(%.3f, %.3f) mm" % (xy["x_mm"], xy["y_mm"]) if xy else "unknown"
    layers = ", ".join(finding.get("copper_layers") or ()) or "unknown"
    lines = [
        "Why is %s open? [%s]" % (finding.get("label") or finding.get("pad_id") or "pad", finding.get("status")),
        "Board: %s | Revision: %s" % (finding.get("board") or "unknown", finding.get("board_revision") or "unrecorded"),
        "Net: %s | Pad: %s (layers: %s) at %s" % (finding.get("net") or "<no net>", finding.get("label") or "", layers, where),
    ]
    att = finding.get("attempted_connection") or {}
    tp = att.get("target_pad")
    if tp is not None:
        txy = tp.get("pad_coords_mm")
        twhere = " at (%.3f, %.3f) mm" % (txy["x_mm"], txy["y_mm"]) if txy else ""
        lines.append("Attempted connection: %s -> %s%s" % (finding.get("label") or "", tp.get("label") or tp.get("pad_id"), twhere))
    lines.append("Finding: " + str(finding.get("summary") or ""))

    obs = finding.get("observed_blockers") or []
    if obs:
        lines.append("Observed blocker(s):")
        for b in obs:
            bloc = b.get("location_mm")
            bwhere = " at (%.3f, %.3f) mm" % (bloc["x_mm"], bloc["y_mm"]) if bloc else ""
            blayer = (" on %s" % b["layer"]) if b.get("layer") else ""
            lines.append("  - %s%s%s" % (b.get("item") or b.get("net") or b.get("kind"), blayer, bwhere))
    cands = finding.get("candidate_blockers") or []
    if cands:
        lines.append("Candidate blocker(s) (ambiguous):")
        for b in cands:
            bloc = b.get("location_mm")
            bwhere = " at (%.3f, %.3f) mm" % (bloc["x_mm"], bloc["y_mm"]) if bloc else ""
            lines.append("  - %s%s" % (b.get("item") or b.get("net") or b.get("kind"), bwhere))

    vp = finding.get("viewport_target") or {}
    if vp.get("center_mm") is not None:
        c = vp["center_mm"]
        lines.append("Viewport target: layer %s, center (%.3f, %.3f) mm" % (vp.get("layer") or "unknown", c["x_mm"], c["y_mm"]))
    return "\n".join(lines)


def format_reopen_result_text(result):
    """Format the outcome of reopening a shared finding (stale warning or verified finding)."""
    if not result.get("ok"):
        return result.get("message") or ("Could not reopen finding (%s)." % result.get("status"))
    return result["message"] + "\n\n" + format_finding_text(result["finding"])
