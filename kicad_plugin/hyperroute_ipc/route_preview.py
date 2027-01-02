# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Route preview engine for the KiCad IPC plugin (Plan item 63 / Step P2).

Builds a side-by-side comparison of the current editor board (including unsaved edits) against
a proposed route without saving or mutating the live board:

- Refills copper zones on both comparison copies under the same project rules (.kicad_pro and
  .kicad_dru), runs KiCad DRC on both copies, and scores connectivity with tools/connectivity_score.py
  and tools/connectivity_diff.py (Plan items 50 and 52).
- Reports copper before/after, track and via counts, KiCad open connections before/after, and
  every joined and split pad group by net even when total routed counts are unchanged.
- Separates newly introduced DRC violations from pre-existing violations already on the board,
  carrying board (x_mm, y_mm) coordinates for each finding.
- Classifies per-net tracks and vias into added, moved, removed, and unchanged so the designer
  can select a net and overlay its proposed copper on the original.
- Re-checks the live editor board and project rules right at Apply time: refuses stale previews,
  verification failures, and proposals with any new DRC violation; commits exact reviewed copper
  in one KiCad undo step when clean; Discard closes without editing or saving the board.
"""
from collections import Counter, defaultdict
import copy
import hashlib
import html
import json
import math
import os
import shutil
import subprocess
import sys
import uuid

HERE = os.path.dirname(os.path.realpath(__file__))
for _cand in (HERE, os.path.join(HERE, "..", "..", "tools")):
    if os.path.exists(os.path.join(_cand, "kicad_roundtrip.py")):
        _abs = os.path.abspath(_cand)
        if _abs not in sys.path:
            sys.path.insert(0, _abs)
        break

import connectivity_diff as cd  # noqa: E402
import connectivity_score as cs  # noqa: E402
import drc_physical_compare as dpc  # noqa: E402
import kicad_roundtrip as rt  # noqa: E402

SCHEMA_VERSION = 1
COORD_FRAME = "kicad_mm_y_down"
MATCH_TOL_NM = 1000
DEFAULT_MAX_MOVE_NM = 10_000_000  # 10 mm pairing cap for moved tracks/vias on one net


def _norm_net(name):
    return rt.plain_net_name(str(name)) if name else ""


def _clean_zero(val):
    return 0.0 if val == 0 else val


def _nm_to_mm(nm):
    if nm is None:
        return None
    return _clean_zero(round(int(nm) / 1e6, 3))


def _tol(v):
    """Coordinate matching tolerance (nm) matching KiCad DSN rounding (see hr_kicad._tol)."""
    return max(MATCH_TOL_NM, 5e-6 * abs(v))


def _close(a, b):
    return abs(a - b) <= _tol(max(abs(a), abs(b)))


def _near(a, b):
    return _close(a[0], b[0]) and _close(a[1], b[1])


# ---------------------------------------------------------------------------
# Live board & project rules fingerprinting (stale-preview detection)
# ---------------------------------------------------------------------------

def _sha256_file(path, *, optional=True):
    try:
        with open(path, "rb") as f:
            h = hashlib.sha256()
            for chunk in iter(lambda: f.read(65536), b""):
                h.update(chunk)
            return h.hexdigest()
    except FileNotFoundError:
        if optional and not os.path.lexists(path):
            return None
        raise


def _digest(value):
    return hashlib.sha256(json.dumps(value, sort_keys=True, separators=(",", ":")).encode()).hexdigest()


def preview_inputs(*, settings, variant=None, loads=None, sidecars=()):
    """Read the current inputs. A named sidecar is mandatory, even on the first read."""
    return _digest([settings, variant, loads, [(path, _sha256_file(path, optional=False)) for path in sidecars]])


def routing_inputs(args, settings, settings_path=None):
    """Include files that can change without a change to the command line."""
    files = []
    for flag, value in zip(args, args[1:]):
        if flag in ("--plan", "--initial-session", "--currents-file", "--net-bounds", "--pcb-in",
                    "--resume", "--preroute", "--dc-cases", "--assembly-bom", "--floorplan",
                    "--eco-in", "--bypass-loops", "--layout-templates"):
            files.append(value)
        elif flag in ("--only-nets", "--only-parts", "--reroute-nets", "--protect-nets",
                      "--plane-solid-nets", "--without-parts", "--length-group") and value.startswith("@"):
            files.append(value[1:])
    saved = _sha256_file(settings_path) if settings_path else None
    return preview_inputs(settings=[settings, args, saved], sidecars=files)


def edit_generation(live):
    """Read the optional host counter. An adapter can count edit and Undo events."""
    counter = getattr(live, "edit_generation", None)
    if counter is None:
        counter = getattr(getattr(live, "board", None), "edit_generation", None)
    value = counter() if callable(counter) else counter
    if value is not None and (type(value) is not int or value < 0):
        raise ValueError("Invalid board edit counter")
    return value


def begin_preview(live, *, inputs, **kwargs):
    """Replace the previous request on this adapter before the worker starts.

    Keep the reader on the adapter. Only the owner token, serial number and digests travel with the result.
    """
    owner = getattr(live, "_preview_owner", None)
    if owner is None:
        owner = uuid.uuid4().hex
        live._preview_owner = owner
    generation = getattr(live, "_preview_generation", 0) + 1
    live._preview_generation = generation
    live._preview_inputs = None
    state = capture_board_state(live, **kwargs)
    state["owner"] = owner
    state["generation"] = generation
    state["inputs"] = inputs()
    state["board_revision"] = _digest([state["combined_digest"], owner, generation, state["inputs"]])
    # A callback can start a new request during the board read.
    if live._preview_owner == owner and live._preview_generation == generation:
        live._preview_inputs = inputs
    return state


def cancel_preview(live, state):
    """Cancel a request only if the adapter and request number match."""
    owner = state.get("owner")
    if (
        owner is not None
        and "generation" in state
        and getattr(live, "_preview_owner", None) == owner
        and getattr(live, "_preview_generation", None) == state["generation"]
    ):
        live._preview_generation += 1
        live._preview_inputs = None


def _pro_rules_digest(pro_path):
    """Canonical SHA-256 of the board design rules and net settings in a .kicad_pro file."""
    try:
        with open(pro_path, encoding="utf-8") as f:
            data = json.load(f)
        payload = {
            "design_settings": (data.get("board") or {}).get("design_settings"),
            "net_settings": data.get("net_settings"),
        }
        raw = json.dumps(payload, sort_keys=True, separators=(",", ":")).encode("utf-8")
        return hashlib.sha256(raw).hexdigest()
    except FileNotFoundError:
        if os.path.lexists(pro_path):
            raise
        return None
    except (ValueError, TypeError, AttributeError):
        return _sha256_file(pro_path)


def capture_rules_fingerprint(original_path, copy_path=None, live=None):
    """Capture a digest of custom rules (.kicad_dru), saved .kicad_pro rules, editor .kicad_pro
    rules (from save_copy), and an optional live.rules_fingerprint() hook."""
    orig_stem = os.path.splitext(original_path)[0] if original_path else None
    copy_stem = os.path.splitext(copy_path)[0] if copy_path else None

    dru_sha = _sha256_file(orig_stem + ".kicad_dru") if orig_stem else None
    if dru_sha is None and copy_stem:
        dru_sha = _sha256_file(copy_stem + ".kicad_dru")
    saved_pro_sha = _pro_rules_digest(orig_stem + ".kicad_pro") if orig_stem else None
    editor_pro_sha = _pro_rules_digest(copy_stem + ".kicad_pro") if copy_stem else None

    live_rules_fp = None
    if live is not None and callable(getattr(live, "rules_fingerprint", None)):
        live_rules_fp = str(live.rules_fingerprint())

    fields = {
        "board_sha256": _sha256_file(original_path, optional=False) if original_path else None,
        "project_sha256": _sha256_file(orig_stem + ".kicad_pro") if orig_stem else None,
        "dru_sha256": dru_sha,
        "saved_pro_rules_sha256": saved_pro_sha,
        "editor_pro_rules_sha256": editor_pro_sha,
        "live_rules_fingerprint": live_rules_fp,
    }
    digest = hashlib.sha256(
        json.dumps(fields, sort_keys=True, separators=(",", ":")).encode("utf-8")
    ).hexdigest()
    return dict(fields, rules_digest=digest)


def capture_board_state(live, original_path=None, copy_path=None, *, board_fingerprint=None,
                        initial_generation=None):
    """Include edits that the user reversed if the host supplies an edit counter."""
    generation = edit_generation(live) if initial_generation is None else initial_generation
    board_fp = str(live.fingerprint() if board_fingerprint is None else board_fingerprint)
    rules = capture_rules_fingerprint(original_path, copy_path=copy_path, live=live)
    if generation != edit_generation(live):
        raise ValueError("The board changed during the read")
    combined = _digest([board_fp, rules["rules_digest"], generation])
    return {
        "edit_generation": generation,
        "board_fingerprint": board_fp,
        "rules": rules,
        "combined_digest": combined,
        "board_revision": combined[:16],
    }


def compare_board_states(expected_state, current_state):
    """Compare two board state snapshots. Returns `(is_fresh, stale_reasons)`."""
    reasons = []
    if expected_state.get("edit_generation") != current_state.get("edit_generation"):
        reasons.append("the board edit counter changed")
    if expected_state["board_fingerprint"] != current_state["board_fingerprint"]:
        reasons.append("the live board was edited after the preview was created")
    exp_r = expected_state.get("rules") or {}
    cur_r = current_state.get("rules") or {}
    if exp_r.get("board_sha256") != cur_r.get("board_sha256"):
        reasons.append("the saved board changed")
    if exp_r.get("project_sha256") != cur_r.get("project_sha256"):
        reasons.append("the saved project (.kicad_pro) changed")
    if exp_r.get("dru_sha256") != cur_r.get("dru_sha256"):
        reasons.append("custom design rules (.kicad_dru) changed after the preview was created")
    if exp_r.get("saved_pro_rules_sha256") != cur_r.get("saved_pro_rules_sha256"):
        reasons.append("project design rules (.kicad_pro) changed after the preview was created")
    if exp_r.get("editor_pro_rules_sha256") != cur_r.get("editor_pro_rules_sha256"):
        reasons.append("board setup rules in KiCad changed after the preview was created")
    if exp_r.get("live_rules_fingerprint") != cur_r.get("live_rules_fingerprint"):
        reasons.append("live board design rules changed after the preview was created")
    return (not reasons), reasons


def _recheck_live_state(live, initial_state, original_path, workdir, recheck_editor_rules=True):
    """Read the board and rules again. Include unsaved Board Setup changes."""
    recheck_copy = None
    # The editor can supply a project file for the first time after the preview.
    if recheck_editor_rules and workdir:
        recheck_dir = os.path.join(workdir, "_apply_recheck")
        os.makedirs(recheck_dir, exist_ok=True)
        recheck_copy = os.path.join(recheck_dir, "recheck.kicad_pcb")
        for ext in (".kicad_pcb", ".kicad_pro", ".kicad_dru"):
            old_file = os.path.join(recheck_dir, "recheck" + ext)
            if os.path.exists(old_file):
                os.remove(old_file)
        try:
            live.save_copy(recheck_copy)
        except Exception as e:
            return False, ["could not recheck live board rules: %s: %s" % (type(e).__name__, e)], None
    try:
        current = capture_board_state(live, original_path=original_path, copy_path=recheck_copy)
    except Exception as e:
        return False, ["could not recheck live board state: %s: %s" % (type(e).__name__, e)], None
    is_fresh, stale_reasons = compare_board_states(initial_state, current)
    return is_fresh, stale_reasons, current

# ---------------------------------------------------------------------------
# DRC classification: existing vs newly introduced findings with locations
# ---------------------------------------------------------------------------

def _drc_item_pos_mm(item):
    pos = item.get("pos") if isinstance(item, dict) else None
    if isinstance(pos, dict) and "x" in pos and "y" in pos:
        try:
            return _clean_zero(round(float(pos["x"]), 3)), _clean_zero(round(float(pos["y"]), 3))
        except (TypeError, ValueError):
            return None
    return None


def _normalize_drc_finding(violation, status, index, *, nets_for_violation, units="mm"):
    items_out = []
    coords = []
    for raw_item in (violation.get("items") or ()):
        pos = _drc_item_pos_mm(raw_item)
        if pos is not None:
            coords.append(pos)
        desc = str(raw_item.get("description") or "")
        item_net = _norm_net(raw_item.get("net") or "") or cs._net_from_description(desc)
        items_out.append({
            "description": desc,
            "uuid": str(raw_item.get("uuid") or ""),
            "net": item_net,
            "x_mm": pos[0] if pos is not None else None,
            "y_mm": pos[1] if pos is not None else None,
        })

    top_pos = _drc_item_pos_mm(violation)
    if top_pos is not None:
        loc = {"x_mm": top_pos[0], "y_mm": top_pos[1]}
    elif coords:
        avg_x = sum(c[0] for c in coords) / len(coords)
        avg_y = sum(c[1] for c in coords) / len(coords)
        loc = {"x_mm": _clean_zero(round(avg_x, 3)), "y_mm": _clean_zero(round(avg_y, 3))}
    else:
        loc = None

    vtype = str(violation.get("type") or "unknown")
    severity = str(violation.get("severity") or "error").lower()
    try:
        sig = rt.violation_signature(violation, units=units)
    except (KeyError, TypeError, ValueError, ArithmeticError):
        sig = rt.uuid_violation_signature(violation)
    return {
        "id": "%s-%d" % (status, index),
        "status": status,
        "type": vtype,
        "severity": severity,
        "description": str(violation.get("description") or vtype),
        "signature": sig,
        "nets": sorted(set(nets_for_violation)),
        "location_mm": loc,
        "items": items_out,
    }


def _violation_nets_map(violations, item_nets=None, pad_records=None):
    """Map `id(v)` -> sorted list of attributed net names using connectivity_score's rules."""
    attr = cs.attribute_drc_violations(violations, item_nets=item_nets, pad_records=pad_records)
    by_obj = defaultdict(set)
    for net, vlist in attr["by_net"].items():
        for v in vlist:
            by_obj[id(v)].add(net)
    return by_obj


def classify_drc_findings(before_drc, after_drc, *, item_nets=None, pad_records=None):
    """Separate physical DRC findings (errors AND warnings) into `existing`, `new`, and
    `resolved`, using the shared physical completeness and KiCad 10.0.9 limit rules.

    Never drops warnings and never treats missing/incomplete/truncated reports as zero."""
    comp = dpc.compare_reports(before_drc, after_drc)
    audit = comp.audit_dict()
    verdict = comp.verdict.value
    complete = (comp.verdict != dpc.Verdict.UNKNOWN)

    _, raw_before = dpc._unwrap_raw(before_drc)
    _, raw_after = dpc._unwrap_raw(after_drc)
    before_units = (raw_before.get("coordinate_units") if isinstance(raw_before, dict) else None) or "mm"
    after_units = (raw_after.get("coordinate_units") if isinstance(raw_after, dict) else None) or "mm"
    if before_units not in dpc._SCALE:
        before_units = "mm"
    if after_units not in dpc._SCALE:
        after_units = "mm"

    before_rows = list(raw_before.get("violations") or ()) if isinstance(raw_before, dict) and isinstance(raw_before.get("violations"), list) else []
    after_rows = list(raw_after.get("violations") or ()) if isinstance(raw_after, dict) and isinstance(raw_after.get("violations"), list) else []

    if comp.existing_indices or comp.new_indices or comp.resolved_indices or complete:
        existing_raw = [after_rows[i] for i in comp.existing_indices if i < len(after_rows)]
        new_raw = [after_rows[i] for i in comp.new_indices if i < len(after_rows)]
        resolved_raw = [before_rows[i] for i in comp.resolved_indices if i < len(before_rows)]
    else:
        existing_raw, new_raw, resolved_raw = [], [], []

    net_map = _violation_nets_map(existing_raw + new_raw + resolved_raw, item_nets=item_nets, pad_records=pad_records)

    def _sort_key(rec):
        loc = rec["location_mm"]
        return (
            rec["severity"],
            rec["type"],
            rec["nets"],
            (loc["x_mm"], loc["y_mm"]) if loc is not None else (float("inf"), float("inf")),
            rec["signature"],
            rec["description"],
        )

    existing = sorted(
        (_normalize_drc_finding(v, "existing", i, nets_for_violation=net_map.get(id(v), ()), units=after_units)
         for i, v in enumerate(existing_raw)),
        key=_sort_key,
    )
    new = sorted(
        (_normalize_drc_finding(v, "new", i, nets_for_violation=net_map.get(id(v), ()), units=after_units)
         for i, v in enumerate(new_raw)),
        key=_sort_key,
    )
    resolved = sorted(
        (_normalize_drc_finding(v, "resolved", i, nets_for_violation=net_map.get(id(v), ()), units=before_units)
         for i, v in enumerate(resolved_raw)),
        key=_sort_key,
    )
    for idx, rec in enumerate(existing):
        rec["id"] = "existing-%d" % idx
    for idx, rec in enumerate(new):
        rec["id"] = "new-%d" % idx
    for idx, rec in enumerate(resolved):
        rec["id"] = "resolved-%d" % idx

    new_by_net = defaultdict(list)
    for rec in new:
        for net in (rec["nets"] or [""]):
            new_by_net[net].append(rec)
    existing_by_net = defaultdict(list)
    for rec in existing:
        for net in (rec["nets"] or [""]):
            existing_by_net[net].append(rec)

    new_errors = sum(1 for r in new if r["severity"] == "error")
    new_warnings = sum(1 for r in new if r["severity"] == "warning")
    existing_errors = sum(1 for r in existing if r["severity"] == "error")
    existing_warnings = sum(1 for r in existing if r["severity"] == "warning")

    return {
        "verdict": verdict,
        "complete": complete,
        "reasons": list(comp.reasons),
        "capped_types": list(comp.capped_types),
        "comparison": audit,
        "existing": existing,
        "new": new,
        "resolved": resolved,
        "new_by_net": {k: new_by_net[k] for k in sorted(new_by_net)},
        "existing_by_net": {k: existing_by_net[k] for k in sorted(existing_by_net)},
        "counts": {
            "before": len(before_rows) if complete else None,
            "after": len(after_rows) if complete else None,
            "existing": len(existing) if complete else None,
            "new": len(new) if complete else None,
            "resolved": len(resolved) if complete else None,
            "new_errors": new_errors if complete else None,
            "new_warnings": new_warnings if complete else None,
            "existing_errors": existing_errors if complete else None,
            "existing_warnings": existing_warnings if complete else None,
            "new_by_type": dict(sorted(Counter(r["type"] for r in new).items())) if complete else {},
            "existing_by_type": dict(sorted(Counter(r["type"] for r in existing).items())) if complete else {},
        },
    }


# ---------------------------------------------------------------------------
# Per-net copper diff classifier: unchanged, added, moved, removed
# ---------------------------------------------------------------------------

def _norm_copper_item(item):
    kind = item.get("kind")
    net = _norm_net(item.get("net") or "")
    if kind == "track":
        sx, sy = int(item["start"][0]), int(item["start"][1])
        ex, ey = int(item["end"][0]), int(item["end"][1])
        if (sx, sy) > (ex, ey):
            sx, sy, ex, ey = ex, ey, sx, sy
        width = int(item.get("width", 0))
        length_mm = round(math.hypot(ex - sx, ey - sy) / 1e6, 3)
        return {
            "kind": "track",
            "net": net,
            "layer": str(item.get("layer") or ""),
            "width": width,
            "width_mm": _nm_to_mm(width),
            "start": [sx, sy],
            "end": [ex, ey],
            "start_mm": [_nm_to_mm(sx), _nm_to_mm(sy)],
            "end_mm": [_nm_to_mm(ex), _nm_to_mm(ey)],
            "length_mm": length_mm,
        }
    if kind == "via":
        px, py = int(item["pos"][0]), int(item["pos"][1])
        dia = None if item.get("diameter") is None else int(item["diameter"])
        drill = None if item.get("drill") is None else int(item["drill"])
        layers = sorted({str(l) for l in (item.get("layers") or ()) if l})
        return {
            "kind": "via",
            "net": net,
            "pos": [px, py],
            "pos_mm": [_nm_to_mm(px), _nm_to_mm(py)],
            "diameter": dia,
            "diameter_mm": _nm_to_mm(dia),
            "drill": drill,
            "drill_mm": _nm_to_mm(drill),
            "layers": layers,
        }
    return None


def _item_sort_key(it):
    if it["kind"] == "track":
        return (0, it["net"], it["layer"], it["start"][0], it["start"][1], it["end"][0], it["end"][1], it["width"])
    return (1, it["net"], it["pos"][0], it["pos"][1], it["diameter"] or 0, it["drill"] or 0, tuple(it["layers"]))


def _track_same(a, b):
    if a["layer"] != b["layer"] or not _close(a["width"], b["width"]):
        return False
    return ((_near(a["start"], b["start"]) and _near(a["end"], b["end"]))
            or (_near(a["start"], b["end"]) and _near(a["end"], b["start"])))


def _via_same(a, b):
    if not _near(a["pos"], b["pos"]):
        return False
    if a["diameter"] is not None and b["diameter"] is not None and not _close(a["diameter"], b["diameter"]):
        return False
    if a["drill"] is not None and b["drill"] is not None and not _close(a["drill"], b["drill"]):
        return False
    if a["layers"] and b["layers"] and a["layers"] != b["layers"]:
        return False
    return True


def _track_move_pair_cost(tb, ta, max_move_nm):
    a0, a1 = tb["start"], tb["end"]
    b0, b1 = ta["start"], ta["end"]
    d_direct = 0.5 * (math.hypot(a0[0] - b0[0], a0[1] - b0[1]) + math.hypot(a1[0] - b1[0], a1[1] - b1[1]))
    d_rev = 0.5 * (math.hypot(a0[0] - b1[0], a0[1] - b1[1]) + math.hypot(a1[0] - b0[0], a1[1] - b0[1]))
    ep_dist = min(d_direct, d_rev)
    shares_ep = _near(a0, b0) or _near(a0, b1) or _near(a1, b0) or _near(a1, b1)
    if ep_dist > max_move_nm and not shares_ep:
        return None
    layer_pen = 0.0 if tb["layer"] == ta["layer"] else 500_000.0
    width_pen = 0.0 if _close(tb["width"], ta["width"]) else 50_000.0
    return ep_dist + layer_pen + width_pen, ep_dist


def _via_move_pair_cost(vb, va, max_move_nm):
    dist = math.hypot(vb["pos"][0] - va["pos"][0], vb["pos"][1] - va["pos"][1])
    if dist > max_move_nm:
        return None
    same_dia = vb["diameter"] is None or va["diameter"] is None or _close(vb["diameter"], va["diameter"])
    same_drill = vb["drill"] is None or va["drill"] is None or _close(vb["drill"], va["drill"])
    size_pen = 0.0 if (same_dia and same_drill) else 50_000.0
    return dist + size_pen, dist


def classify_net_copper_diff(net, before_items, after_items, *, max_move_nm=DEFAULT_MAX_MOVE_NM):
    """Classify one net's tracks and vias into `unchanged`, `added`, `moved`, and `removed`.

    Guarantees exact conservation on both kinds:
      before_count == unchanged + moved + removed
      after_count  == unchanged + moved + added
    """
    b_tracks = sorted((it for it in before_items if it["kind"] == "track"), key=_item_sort_key)
    a_tracks = sorted((it for it in after_items if it["kind"] == "track"), key=_item_sort_key)
    b_vias = sorted((it for it in before_items if it["kind"] == "via"), key=_item_sort_key)
    a_vias = sorted((it for it in after_items if it["kind"] == "via"), key=_item_sort_key)

    def _partition(b_list, a_list, same_fn, pair_cost_fn):
        unchanged = []
        used_a = set()
        rem_b_idx = []
        for bi, b_it in enumerate(b_list):
            matched_ai = None
            for ai, a_it in enumerate(a_list):
                if ai not in used_a and same_fn(b_it, a_it):
                    matched_ai = ai
                    break
            if matched_ai is not None:
                used_a.add(matched_ai)
                unchanged.append({"kind": b_it["kind"], "status": "unchanged", "net": net,
                                  "before": b_it, "after": a_list[matched_ai]})
            else:
                rem_b_idx.append(bi)
        rem_a_idx = [ai for ai in range(len(a_list)) if ai not in used_a]

        candidates = []
        for bi in rem_b_idx:
            for ai in rem_a_idx:
                res = pair_cost_fn(b_list[bi], a_list[ai], max_move_nm)
                if res is not None:
                    score, disp_nm = res
                    candidates.append((score, disp_nm, bi, ai))
        candidates.sort(key=lambda c: (c[0], c[1], c[2], c[3]))

        moved = []
        paired_b, paired_a = set(), set()
        for _, disp_nm, bi, ai in candidates:
            if bi in paired_b or ai in paired_a:
                continue
            paired_b.add(bi)
            paired_a.add(ai)
            b_it, a_it = b_list[bi], a_list[ai]
            entry = {
                "kind": b_it["kind"],
                "status": "moved",
                "net": net,
                "before": b_it,
                "after": a_it,
                "displacement_mm": _clean_zero(round(disp_nm / 1e6, 3)),
            }
            if b_it["kind"] == "track":
                entry["layer_changed"] = b_it["layer"] != a_it["layer"]
                entry["width_changed"] = not _close(b_it["width"], a_it["width"])
            else:
                entry["size_changed"] = (
                    (b_it["diameter"] != a_it["diameter"]) or (b_it["drill"] != a_it["drill"])
                )
            moved.append(entry)

        removed = [
            {"kind": b_list[bi]["kind"], "status": "removed", "net": net, "before": b_list[bi], "after": None}
            for bi in rem_b_idx if bi not in paired_b
        ]
        added = [
            {"kind": a_list[ai]["kind"], "status": "added", "net": net, "before": None, "after": a_list[ai]}
            for ai in rem_a_idx if ai not in paired_a
        ]
        return unchanged, moved, removed, added

    t_unc, t_mov, t_rem, t_add = _partition(b_tracks, a_tracks, _track_same, _track_move_pair_cost)
    v_unc, v_mov, v_rem, v_add = _partition(b_vias, a_vias, _via_same, _via_move_pair_cost)

    counts = {
        "before_tracks": len(b_tracks),
        "after_tracks": len(a_tracks),
        "before_vias": len(b_vias),
        "after_vias": len(a_vias),
        "before_track_mm": round(sum(t["length_mm"] for t in b_tracks), 3),
        "after_track_mm": round(sum(t["length_mm"] for t in a_tracks), 3),
        "unchanged_tracks": len(t_unc),
        "moved_tracks": len(t_mov),
        "removed_tracks": len(t_rem),
        "added_tracks": len(t_add),
        "unchanged_vias": len(v_unc),
        "moved_vias": len(v_mov),
        "removed_vias": len(v_rem),
        "added_vias": len(v_add),
    }
    return {
        "net": net,
        "original_items": b_tracks + b_vias,
        "proposed_items": a_tracks + a_vias,
        "unchanged": t_unc + v_unc,
        "moved": t_mov + v_mov,
        "removed": t_rem + v_rem,
        "added": t_add + v_add,
        "has_changes": bool(t_mov or t_rem or t_add or v_mov or v_rem or v_add),
        "counts": counts,
    }


def build_copper_diff_by_net(before_copper_items, after_copper_items, *, max_move_nm=DEFAULT_MAX_MOVE_NM):
    """Build per-net copper diffs (`unchanged`, `added`, `moved`, `removed`) and board totals."""
    before_by_net = defaultdict(list)
    after_by_net = defaultdict(list)
    for raw in (before_copper_items or ()):
        it = _norm_copper_item(raw)
        if it is not None:
            before_by_net[it["net"]].append(it)
    for raw in (after_copper_items or ()):
        it = _norm_copper_item(raw)
        if it is not None:
            after_by_net[it["net"]].append(it)

    all_nets = sorted(set(before_by_net) | set(after_by_net))
    per_net = {}
    totals = {
        "before_tracks": 0, "after_tracks": 0,
        "before_vias": 0, "after_vias": 0,
        "before_track_mm": 0.0, "after_track_mm": 0.0,
        "unchanged_tracks": 0, "moved_tracks": 0, "removed_tracks": 0, "added_tracks": 0,
        "unchanged_vias": 0, "moved_vias": 0, "removed_vias": 0, "added_vias": 0,
    }
    changed_nets = []
    for net in all_nets:
        entry = classify_net_copper_diff(net, before_by_net.get(net, ()), after_by_net.get(net, ()),
                                         max_move_nm=max_move_nm)
        per_net[net] = entry
        if entry["has_changes"] and net:
            changed_nets.append(net)
        for k in totals:
            totals[k] += entry["counts"][k]

    totals["before_track_mm"] = round(totals["before_track_mm"], 3)
    totals["after_track_mm"] = round(totals["after_track_mm"], 3)
    totals["tracks_delta"] = totals["after_tracks"] - totals["before_tracks"]
    totals["vias_delta"] = totals["after_vias"] - totals["before_vias"]
    totals["track_mm_delta"] = round(totals["after_track_mm"] - totals["before_track_mm"], 3)
    return {
        "totals": totals,
        "changed_nets": changed_nets,
        "per_net": per_net,
    }


# ---------------------------------------------------------------------------
# Pure-Python preview builder (combining E1, E3, DRC separation, copper diff)
# ---------------------------------------------------------------------------

def _index_pads_by_net(pads):
    by_net = defaultdict(list)
    for p in sorted(pads or (), key=lambda x: x["pad_id"]):
        net = _norm_net(p.get("net") or "")
        if not net or p.get("off_board"):
            continue
        by_net[net].append({
            "pad_id": p["pad_id"],
            "uuid": p.get("uuid", ""),
            "ref": p.get("ref", ""),
            "pad_number": p.get("pad_number", ""),
            "label": p.get("label") or ("%s-%s" % (p.get("ref", ""), p.get("pad_number", ""))),
            "layers": sorted(p.get("layers") or ()),
            "x_nm": p.get("x_nm"),
            "y_nm": p.get("y_nm"),
            "x_mm": _nm_to_mm(p.get("x_nm")),
            "y_mm": _nm_to_mm(p.get("y_nm")),
            "net": net,
        })
    return dict(sorted(by_net.items()))


def _items_bounds_mm(copper_items, pads, drc_findings):
    xs, ys = [], []
    for it in copper_items:
        if it["kind"] == "track":
            xs.extend((it["start_mm"][0], it["end_mm"][0]))
            ys.extend((it["start_mm"][1], it["end_mm"][1]))
        elif it["kind"] == "via":
            xs.append(it["pos_mm"][0])
            ys.append(it["pos_mm"][1])
    for p in pads:
        if p.get("x_mm") is not None and p.get("y_mm") is not None:
            xs.append(p["x_mm"])
            ys.append(p["y_mm"])
    for f in drc_findings:
        loc = f.get("location_mm")
        if loc is not None:
            xs.append(loc["x_mm"])
            ys.append(loc["y_mm"])
    if not xs:
        return None
    return {
        "x_min_mm": min(xs),
        "y_min_mm": min(ys),
        "x_max_mm": max(xs),
        "y_max_mm": max(ys),
    }


def conflict_scene(draft):
    """Project a verified display payload into KiCad mm. No changes or editor handles."""
    if (draft.get("apply_allowed") is not False or not draft.get("path") or
            not isinstance(draft.get("markers"), list) or draft.get("conflict_count") != len(draft["markers"])):
        raise ValueError("Invalid read-only conflict preview")

    def point(p):
        return {"x_mm": _clean_zero(p["x_um"] / 1000), "y_mm": _clean_zero(-p["y_um"] / 1000),
                "layer": p["layer"]}

    path = [point(p) for p in draft["path"]]
    markers = [dict(m, **point(m)) for m in draft["markers"]]
    rows = [(str(i), m["kind"], m["object"], m["id"], m.get("net") or "", m["layer"],
             "%.6f" % m["x_mm"], "%.6f" % m["y_mm"]) for i, m in enumerate(markers, 1)]
    return {
        "apply_allowed": False,
        "title": "Read-only draft for %s (%s to %s), %d conflict%s" % (
            draft["net"], draft["source"], draft["target"], len(markers), "" if len(markers) == 1 else "s"),
        "bounds_mm": _items_bounds_mm([], path + markers, []),
        "conflict_path": path,
        "markers": markers,
        "columns": ("#", "Conflict", "Object", "ID", "Net", "Layer", "X (mm)", "Y (mm)"),
        "rows": rows,
    }


def is_conflict_preview(report):
    return isinstance(report, dict) and ("conflict_preview" in report or report.get("apply_allowed") is False)


def _route_refusal(report):
    """Only an explicit refusal invalidates saved output. Older reports omit the status."""
    if is_conflict_preview(report):
        return "conflict previews are read-only"
    if isinstance(report, dict) and report.get("ok") is False:
        return "route refused (%s, %s)" % (report.get("code") or "unknown error",
                                           report.get("object") or "unknown object")
    return None


def build_route_preview(
    board_name,
    action,
    before_snapshot,
    after_snapshot,
    *,
    before_drc=None,
    after_drc=None,
    reviewed_changes=None,
    board_revision="",
    route_report=None,
    before_report=None,
    dsn_text=None,
    ses_text=None,
    verification_errors=(),
    zones_refilled=True,
    zone_count_before=0,
    zone_count_after=0,
    pour_count=0,
    before_board_path=None,
    after_board_path=None,
    max_move_nm=DEFAULT_MAX_MOVE_NM,
):
    """Build the complete immutable preview model comparing `before_snapshot` and `after_snapshot`.

    Uses `connectivity_score` (item 50) and `connectivity_diff` (item 52) so joined and split
    pad groups are always reported by net with exact affected physical pads even when total
    routed / open connection counts are unchanged.
    """
    raw_before_pads = list(before_snapshot.get("pads") or ())
    if raw_before_pads and "pad_id" in raw_before_pads[0]:
        base_pads = sorted(raw_before_pads, key=lambda p: p["pad_id"])
    else:
        base_pads, _, _ = cs.assign_physical_pad_ids(raw_before_pads)

    unrouted_ref = {
        "board": board_name,
        "pads": base_pads,
        "pad_groups_by_net": {},
        "off_board_connections_excluded": before_snapshot.get("off_board_connections_excluded", 0),
        "kicad_unconnected": None,
    }

    empty_base_drc = {
        "coordinate_units": "mm",
        "included_severities": ["error", "warning"],
        "violations": [],
        "unconnected_items": [],
    }
    if isinstance(before_drc, dict):
        if "coordinate_units" in before_drc:
            empty_base_drc["coordinate_units"] = before_drc["coordinate_units"]
        if "kicad_version" in before_drc:
            empty_base_drc["kicad_version"] = before_drc["kicad_version"]

    before_score = cs.score_board_snapshot(
        board_name,
        unrouted_ref,
        before_snapshot,
        baseline_drc=empty_base_drc,
        routed_drc=before_drc,
        include_pads=True,
        require_drc=True,
    )
    after_score = cs.score_board_snapshot(
        board_name,
        unrouted_ref,
        after_snapshot,
        baseline_drc=before_drc,
        routed_drc=after_drc,
        include_pads=True,
        require_drc=True,
    )

    before_cu = list(before_snapshot.get("copper_items") or ())
    after_cu = list(after_snapshot.get("copper_items") or ())

    conn_diff = cd.compare_board_scores(
        before_score,
        after_score,
        baseline_report=before_report,
        candidate_report=route_report,
        baseline_copper_items=before_cu,
        candidate_copper_items=after_cu,
        baseline_drc=before_drc,
        candidate_drc=after_drc,
        dsn_text=dsn_text,
        witnesses_meta={
            "board_revision": board_revision or None,
            "baseline_board_path": before_board_path,
            "candidate_board_path": after_board_path,
        },
    )

    merged_item_nets = dict(before_snapshot.get("item_nets") or {})
    merged_item_nets.update(after_snapshot.get("item_nets") or {})
    drc = classify_drc_findings(
        before_drc,
        after_drc,
        item_nets=merged_item_nets or None,
        pad_records=after_score.get("pads") or base_pads,
    )
    copper_diff = build_copper_diff_by_net(before_cu, after_cu, max_move_nm=max_move_nm)

    # Supplement totals from snapshot copper stats if copper_items were omitted in a minimal test.
    if not before_cu and before_snapshot.get("copper"):
        c = before_snapshot["copper"]
        copper_diff["totals"]["before_tracks"] = int(c.get("tracks", 0))
        copper_diff["totals"]["before_vias"] = int(c.get("vias", 0))
        copper_diff["totals"]["before_track_mm"] = round(float(c.get("track_mm", 0.0)), 3)
    if not after_cu and after_snapshot.get("copper"):
        c = after_snapshot["copper"]
        copper_diff["totals"]["after_tracks"] = int(c.get("tracks", 0))
        copper_diff["totals"]["after_vias"] = int(c.get("vias", 0))
        copper_diff["totals"]["after_track_mm"] = round(float(c.get("track_mm", 0.0)), 3)
    copper_diff["totals"]["tracks_delta"] = (
        copper_diff["totals"]["after_tracks"] - copper_diff["totals"]["before_tracks"]
    )
    copper_diff["totals"]["vias_delta"] = (
        copper_diff["totals"]["after_vias"] - copper_diff["totals"]["before_vias"]
    )
    copper_diff["totals"]["track_mm_delta"] = round(
        copper_diff["totals"]["after_track_mm"] - copper_diff["totals"]["before_track_mm"], 3
    )

    pads_by_net = _index_pads_by_net(before_score.get("pads") or base_pads)
    all_nets = sorted(
        set(pads_by_net)
        | set(copper_diff["per_net"])
        | {g["net"] for g in conn_diff["changed_groups"]}
        | {n for n in drc["new_by_net"] if n}
        | {n for n in drc["existing_by_net"] if n}
    )
    # Ensure every known net has an entry in copper_diff["per_net"] for clean overlay lookup.
    for net in all_nets:
        if net not in copper_diff["per_net"]:
            copper_diff["per_net"][net] = classify_net_copper_diff(net, (), (), max_move_nm=max_move_nm)

    # Verification gate checks.
    ver_errors = [str(e) for e in (verification_errors or ()) if e]
    refusal = _route_refusal(route_report)
    if refusal:
        ver_errors.append(refusal)
    after_rec = after_score.get("reconciliation") or {}
    before_rec = before_score.get("reconciliation") or {}
    pad_id_issues = []
    if not before_rec.get("pad_identities_preserved", True):
        pad_id_issues.extend(before_rec.get("pad_identity_issues") or ())
    if not after_rec.get("pad_identities_preserved", True):
        pad_id_issues.extend(after_rec.get("pad_identity_issues") or ())
    if not conn_diff["pad_identities_match"]:
        pad_id_issues.extend(conn_diff["pad_identity_issues"])
    pad_ids_ok = (len(pad_id_issues) == 0)
    if not pad_ids_ok:
        ver_errors.extend("pad identity mismatch: " + issue for issue in dict.fromkeys(pad_id_issues))
    if before_drc is None or after_drc is None:
        ver_errors.append("KiCad DRC results are missing for one or both comparison copies")
    elif not drc["complete"]:
        ver_errors.append("KiCad DRC evidence is incomplete: " + "; ".join(drc["reasons"]))
    if reviewed_changes is None:
        ver_errors.append("reviewed copper changes are missing")

    before_opens = before_snapshot.get("kicad_unconnected")
    if before_opens is None:
        before_opens = before_score["native_metrics"]["opens"]
    after_opens = after_snapshot.get("kicad_unconnected")
    if after_opens is None:
        after_opens = after_score["native_metrics"]["opens"]

    all_cu_norm = [it for entry in copper_diff["per_net"].values()
                   for it in (entry["original_items"] + entry["proposed_items"])]
    all_pads_flat = [p for plist in pads_by_net.values() for p in plist]
    board_bounds_mm = _items_bounds_mm(all_cu_norm, all_pads_flat, drc["existing"] + drc["new"])

    totals = conn_diff["totals"]
    connectivity_summary = {
        "opens_before": int(before_opens),
        "opens_after": int(after_opens),
        "opens_delta": int(after_opens) - int(before_opens),
        "connected_before": int(totals["baseline_raw_independent_connections"]),
        "connected_after": int(totals["candidate_raw_independent_connections"]),
        "connected_delta": int(totals["delta_raw_independent_connections"]),
        "clean_connected_after": int(totals["candidate_clean_independent_connections"]),
        "total_independent_connections": int(totals["candidate_total_independent_connections"]),
        "complete_nets_before": int(before_score["whole_nets"]["raw_complete"]),
        "complete_nets_after": int(after_score["whole_nets"]["raw_complete"]),
        "clean_complete_nets_after": int(after_score["whole_nets"]["clean_complete"]),
        "routable_nets": int(after_score["whole_nets"]["routable"]),
        "joined_group_events": int(totals["joined_group_events"]),
        "split_group_events": int(totals["split_group_events"]),
        "total_joined_connections": int(totals["total_joined_connections"]),
        "total_split_connections": int(totals["total_split_connections"]),
        "equal_total_with_offsetting_changes": bool(totals["equal_total_with_offsetting_changes"]),
    }

    return {
        "schema_version": SCHEMA_VERSION,
        "coord_frame": COORD_FRAME,
        "board": board_name,
        "action": action,
        "board_revision": board_revision,
        "changes_digest": _digest(reviewed_changes),
        "comparison_copies": {
            "before_board_path": before_board_path,
            "after_board_path": after_board_path,
            "zones_refilled": bool(zones_refilled),
            "zone_count_before": int(zone_count_before),
            "zone_count_after": int(zone_count_after),
            "pour_count": int(pour_count),
        },
        "copper": copper_diff,
        "connectivity": connectivity_summary,
        "changed_pad_groups": conn_diff["changed_groups"],
        "drc": drc,
        "pads_by_net": pads_by_net,
        "all_nets": all_nets,
        "board_bounds_mm": board_bounds_mm,
        "verification": {
            "ok": len(ver_errors) == 0,
            "errors": ver_errors,
            "pad_identities_match": pad_ids_ok,
            "skipped_session_items": list((reviewed_changes or {}).get("skipped") or ()),
        },
        "can_apply_static": (len(ver_errors) == 0 and drc["verdict"] == "clean" and len(drc["new"]) == 0),
        "route_report": route_report,
    }


# ---------------------------------------------------------------------------
# 2D overlay scene & deterministic SVG renderer
# ---------------------------------------------------------------------------

def compute_canvas_scene(
    preview,
    *,
    selected_net=None,
    highlighted_pads=(),
    highlighted_drc=None,
    show_existing_drc=True,
    show_drc_warnings=True,
):
    """Build 2D drawing primitives in KiCad mm (Y-down) for the preview canvas and SVG view."""
    norm_sel = _norm_net(selected_net) if selected_net else None
    per_net = preview["copper"]["per_net"]
    pads_by_net = preview["pads_by_net"]

    if norm_sel is not None:
        focus_nets = [norm_sel] if norm_sel in per_net else []
        context_nets = [n for n in preview["all_nets"] if n != norm_sel]
    else:
        changed = list(preview["copper"]["changed_nets"])
        changed_groups_nets = [g["net"] for g in preview["changed_pad_groups"]]
        focus_set = set(changed) | set(changed_groups_nets)
        focus_nets = sorted(focus_set) if focus_set else list(preview["all_nets"])
        context_nets = [n for n in preview["all_nets"] if n not in focus_set]

    context_tracks, context_vias = [], []
    for net in context_nets:
        entry = per_net.get(net)
        if not entry:
            continue
        for it in entry["original_items"]:
            if it["kind"] == "track":
                context_tracks.append(it)
            else:
                context_vias.append(it)

    buckets = {
        "unchanged_tracks": [], "unchanged_vias": [],
        "removed_tracks": [], "removed_vias": [],
        "moved_before_tracks": [], "moved_after_tracks": [],
        "moved_before_vias": [], "moved_after_vias": [],
        "move_arrows": [],
        "added_tracks": [], "added_vias": [],
    }
    focus_items = []

    for net in focus_nets:
        entry = per_net.get(net)
        if not entry:
            continue
        for rec in entry["unchanged"]:
            it = rec["after"]
            focus_items.append(it)
            buckets["unchanged_tracks" if it["kind"] == "track" else "unchanged_vias"].append(it)
        for rec in entry["removed"]:
            it = rec["before"]
            focus_items.append(it)
            buckets["removed_tracks" if it["kind"] == "track" else "removed_vias"].append(it)
        for rec in entry["moved"]:
            b_it, a_it = rec["before"], rec["after"]
            focus_items.extend((b_it, a_it))
            if b_it["kind"] == "track":
                buckets["moved_before_tracks"].append(b_it)
                buckets["moved_after_tracks"].append(a_it)
                mx0 = 0.5 * (b_it["start_mm"][0] + b_it["end_mm"][0])
                my0 = 0.5 * (b_it["start_mm"][1] + b_it["end_mm"][1])
                mx1 = 0.5 * (a_it["start_mm"][0] + a_it["end_mm"][0])
                my1 = 0.5 * (a_it["start_mm"][1] + a_it["end_mm"][1])
                buckets["move_arrows"].append({"from_mm": [round(mx0, 3), round(my0, 3)],
                                               "to_mm": [round(mx1, 3), round(my1, 3)], "net": net})
            else:
                buckets["moved_before_vias"].append(b_it)
                buckets["moved_after_vias"].append(a_it)
                buckets["move_arrows"].append({"from_mm": list(b_it["pos_mm"]),
                                               "to_mm": list(a_it["pos_mm"]), "net": net})
        for rec in entry["added"]:
            it = rec["after"]
            focus_items.append(it)
            buckets["added_tracks" if it["kind"] == "track" else "added_vias"].append(it)

    all_pads = [p for plist in pads_by_net.values() for p in plist]
    focus_pads = [p for net in focus_nets for p in pads_by_net.get(net, ())]
    hi_ids = {p["pad_id"] for p in (highlighted_pads or ()) if p.get("pad_id")}
    hi_pads = [p for p in (highlighted_pads or ()) if p.get("x_mm") is not None and p.get("y_mm") is not None]

    def _drc_visible(finding):
        if show_drc_warnings:
            return True
        return str(finding.get("severity") or "error").lower() != "warning"

    new_drc = [f for f in preview["drc"]["new"] if _drc_visible(f)]
    existing_drc = [f for f in preview["drc"]["existing"] if _drc_visible(f)] if show_existing_drc else []
    hi_drc_id = highlighted_drc.get("id") if isinstance(highlighted_drc, dict) else None

    drc_markers = []
    for f in existing_drc:
        if f.get("location_mm") is not None:
            drc_markers.append({
                "id": f["id"], "status": "existing", "type": f["type"], "nets": f["nets"],
                "description": f["description"], "location_mm": f["location_mm"],
                "focused": (f["id"] == hi_drc_id),
            })
    for f in new_drc:
        if f.get("location_mm") is not None:
            drc_markers.append({
                "id": f["id"], "status": "new", "type": f["type"], "nets": f["nets"],
                "description": f["description"], "location_mm": f["location_mm"],
                "focused": (f["id"] == hi_drc_id),
            })

    bounds = preview.get("board_bounds_mm") or _items_bounds_mm(focus_items, focus_pads or all_pads, drc_markers)
    if bounds is None:
        bounds = {"x_min_mm": 0.0, "y_min_mm": 0.0, "x_max_mm": 10.0, "y_max_mm": 10.0}

    return {
        "coord_frame": COORD_FRAME,
        "selected_net": norm_sel,
        "focus_nets": focus_nets,
        "bounds_mm": bounds,
        "context_tracks": context_tracks,
        "context_vias": context_vias,
        "pads": all_pads,
        "highlighted_pad_ids": sorted(hi_ids),
        "highlighted_pads": hi_pads,
        "drc_markers": drc_markers,
        **buckets,
    }


def render_overlay_svg(
    preview,
    *,
    selected_net=None,
    highlighted_pads=(),
    highlighted_drc=None,
    show_existing_drc=True,
    show_drc_warnings=True,
    width=800,
    height=600,
):
    """Render a deterministic SVG showing original vs proposed copper, pads, and DRC markers."""
    scene = compute_canvas_scene(
        preview,
        selected_net=selected_net,
        highlighted_pads=highlighted_pads,
        highlighted_drc=highlighted_drc,
        show_existing_drc=show_existing_drc,
        show_drc_warnings=show_drc_warnings,
    )
    b = scene["bounds_mm"]
    span_x = max(b["x_max_mm"] - b["x_min_mm"], 2.0)
    span_y = max(b["y_max_mm"] - b["y_min_mm"], 2.0)
    margin = 0.1 * max(span_x, span_y)
    vx0, vy0 = b["x_min_mm"] - margin, b["y_min_mm"] - margin
    vw, vh = span_x + 2 * margin, span_y + 2 * margin
    pad_r = max(0.25, min(span_x, span_y) * 0.018)
    drc_r = max(0.4, min(span_x, span_y) * 0.03)

    lines = [
        '<svg xmlns="http://www.w3.org/2000/svg" width="%d" height="%d" '
        'viewBox="%.3f %.3f %.3f %.3f" data-selected-net="%s">'
        % (width, height, vx0, vy0, vw, vh, html.escape(scene["selected_net"] or "ALL")),
        '<rect x="%.3f" y="%.3f" width="%.3f" height="%.3f" fill="#16181d"/>' % (vx0, vy0, vw, vh),
    ]

    def _seg(it, cls, color, dash="", opacity="1"):
        w = max(it.get("width_mm") or 0.2, 0.15)
        extra = (' stroke-dasharray="%s"' % dash) if dash else ""
        lines.append(
            '<line class="%s" x1="%.3f" y1="%.3f" x2="%.3f" y2="%.3f" '
            'stroke="%s" stroke-width="%.3f" stroke-linecap="round" opacity="%s"%s/>'
            % (cls, it["start_mm"][0], it["start_mm"][1], it["end_mm"][0], it["end_mm"][1],
               color, w, opacity, extra)
        )

    def _via(it, cls, color, dash="", opacity="1"):
        r = max((it.get("diameter_mm") or 0.6) * 0.5, 0.25)
        extra = (' stroke-dasharray="%s"' % dash) if dash else ""
        lines.append(
            '<circle class="%s" cx="%.3f" cy="%.3f" r="%.3f" fill="none" '
            'stroke="%s" stroke-width="%.3f" opacity="%s"%s/>'
            % (cls, it["pos_mm"][0], it["pos_mm"][1], r, color, max(r * 0.45, 0.1), opacity, extra)
        )

    for it in scene["context_tracks"]:
        _seg(it, "context-track", "#3b4252", opacity="0.45")
    for it in scene["context_vias"]:
        _via(it, "context-via", "#3b4252", opacity="0.45")
    for it in scene["unchanged_tracks"]:
        _seg(it, "unchanged-track", "#7c8ca3", opacity="0.8")
    for it in scene["unchanged_vias"]:
        _via(it, "unchanged-via", "#7c8ca3", opacity="0.8")
    for it in scene["removed_tracks"]:
        _seg(it, "removed-track", "#ef4444", dash="0.6,0.4", opacity="0.9")
    for it in scene["removed_vias"]:
        _via(it, "removed-via", "#ef4444", dash="0.4,0.3", opacity="0.9")
    for it in scene["moved_before_tracks"]:
        _seg(it, "moved-before-track", "#f59e0b", dash="0.5,0.4", opacity="0.65")
    for it in scene["moved_before_vias"]:
        _via(it, "moved-before-via", "#f59e0b", dash="0.4,0.3", opacity="0.65")
    for it in scene["moved_after_tracks"]:
        _seg(it, "moved-after-track", "#fb923c", opacity="0.95")
    for it in scene["moved_after_vias"]:
        _via(it, "moved-after-via", "#fb923c", opacity="0.95")
    for it in scene["added_tracks"]:
        _seg(it, "added-track", "#22c55e", opacity="0.95")
    for it in scene["added_vias"]:
        _via(it, "added-via", "#22c55e", opacity="0.95")

    hi_set = set(scene["highlighted_pad_ids"])
    for p in scene["pads"]:
        if p.get("x_mm") is None or p.get("y_mm") is None:
            continue
        is_hi = p["pad_id"] in hi_set
        cls = "highlighted-pad" if is_hi else "pad"
        fill = "#38bdf8" if is_hi else "#cbd5e1"
        r = pad_r * (1.7 if is_hi else 1.0)
        lines.append(
            '<circle class="%s" data-pad-id="%s" data-label="%s" cx="%.3f" cy="%.3f" r="%.3f" fill="%s"/>'
            % (cls, html.escape(p["pad_id"]), html.escape(p["label"]), p["x_mm"], p["y_mm"], r, fill)
        )

    for m in scene["drc_markers"]:
        loc = m["location_mm"]
        is_new = m["status"] == "new"
        color = "#ff2d55" if is_new else "#eab308"
        cls = ("drc-new" if is_new else "drc-existing") + (" drc-focus" if m["focused"] else "")
        r = drc_r * (1.45 if m["focused"] else 1.0)
        lines.append(
            '<circle class="%s" data-drc-id="%s" data-drc-type="%s" cx="%.3f" cy="%.3f" r="%.3f" '
            'fill="none" stroke="%s" stroke-width="%.3f"/>'
            % (cls, html.escape(m["id"]), html.escape(m["type"]), loc["x_mm"], loc["y_mm"],
               r, color, max(r * 0.25, 0.12))
        )

    lines.append("</svg>")
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Stateful headless preview controller (Apply / Discard / selection / recheck)
# ---------------------------------------------------------------------------

class RoutePreviewController:
    """Interactive controller for one route preview session (UI-independent)."""

    def __init__(
        self,
        preview,
        *,
        live,
        action,
        initial_state,
        reviewed_changes,
        action_label=None,
        original_path=None,
        workdir=None,
        report=None,
        recheck_editor_rules=True,
    ):
        self.preview = preview
        self.live = live
        self.action = action
        self.action_label = action_label or action
        self.initial_state = copy.deepcopy(initial_state)
        self.reviewed_changes = copy.deepcopy(reviewed_changes or {})
        self.original_path = original_path
        self.workdir = workdir
        self.report = report
        # A worker can send its status separately from the comparison copies.
        # Cancel this request before a late result can use its saved copper.
        refusal = self._refusal()
        if refusal:
            cancel_preview(live, self.initial_state)
            if "verification" not in preview:
                raise ValueError(refusal)
            verification = preview["verification"]
            if refusal not in verification["errors"]:
                verification = dict(verification, ok=False, errors=[*verification["errors"], refusal])
                self.preview = dict(preview, verification=verification, can_apply_static=False)
        self.recheck_editor_rules = bool(recheck_editor_rules)

        self.status = "open"  # Other states are "applied", "discarded" and "rollback uncertain".
        self.selected_group_index = None
        self.selected_net = None
        self.highlighted_pads = []
        self.highlighted_drc = None
        self.apply_result = None
        self.job_provenance = None
        self._stale_reasons = []
        self._changes_digest = preview.get("changes_digest")
        self.last_block_reasons = []
        self.viewport_zoom = 1.0
        self.viewport_pan_mm = [0.0, 0.0]
        # Display-only UI filters: never affect Apply permission or verification checks.
        self.show_drc_warnings = True
        self.show_existing_drc = True

    def set_drc_display_filter(self, *, show_warnings=None, show_existing=None):
        """Update display-only DRC visibility filters. Never changes Apply permission."""
        if show_warnings is not None:
            self.show_drc_warnings = bool(show_warnings)
        if show_existing is not None:
            self.show_existing_drc = bool(show_existing)
        return {
            "show_warnings": self.show_drc_warnings,
            "show_existing": self.show_existing_drc,
        }

    def visible_drc_findings(self, kind):
        """Return display-filtered 'new' or 'existing' findings for UI tables and canvas."""
        if kind not in ("new", "existing"):
            raise ValueError("kind must be 'new' or 'existing', got %r" % (kind,))
        if kind == "existing" and not self.show_existing_drc:
            return []
        findings = self.preview["drc"][kind]
        if self.show_drc_warnings:
            return list(findings)
        return [f for f in findings if str(f.get("severity") or "error").lower() != "warning"]

    def set_viewport(self, *, zoom=None, pan_mm=None):
        """Update preview canvas zoom factor (clamped to [0.25, 16.0]) and pan offset (mm)."""
        if zoom is not None:
            z = float(zoom)
            self.viewport_zoom = max(0.25, min(16.0, z))
        if pan_mm is not None:
            self.viewport_pan_mm = [float(pan_mm[0]), float(pan_mm[1])]
        return {"zoom": self.viewport_zoom, "pan_mm": list(self.viewport_pan_mm)}

    def reset_viewport(self):
        self.viewport_zoom = 1.0
        self.viewport_pan_mm = [0.0, 0.0]
        return {"zoom": self.viewport_zoom, "pan_mm": list(self.viewport_pan_mm)}

    def focus_selected_in_kicad(self):
        """Focus the active pad group or DRC finding in the live KiCad editor when supported."""
        if self.highlighted_pads:
            pad = self.highlighted_pads[0]
            target = None
            if pad.get("x_mm") is not None and pad.get("y_mm") is not None:
                x_mm, y_mm = float(pad["x_mm"]), float(pad["y_mm"])
                target = {
                    "layer": (pad.get("layers") or [None])[0],
                    "center_mm": {"x_mm": x_mm, "y_mm": y_mm},
                    "zoom_bbox_mm": {
                        "x_min_mm": x_mm - 3.0,
                        "y_min_mm": y_mm - 3.0,
                        "x_max_mm": x_mm + 3.0,
                        "y_max_mm": y_mm + 3.0,
                    },
                }
            if callable(getattr(self.live, "focus_finding", None)):
                return bool(self.live.focus_finding(pad, viewport_target=target))
            if callable(getattr(self.live, "select_pad_by_uuid", None)) and pad.get("pad_uuid"):
                return bool(self.live.select_pad_by_uuid(pad["pad_uuid"]))
            if callable(getattr(self.live, "select_pad", None)) and pad.get("label"):
                return bool(self.live.select_pad(pad["label"]))
            return False
        if self.highlighted_drc and self.highlighted_drc.get("location_mm"):
            loc = self.highlighted_drc["location_mm"]
            x_mm, y_mm = float(loc["x_mm"]), float(loc["y_mm"])
            target = {
                "layer": self.highlighted_drc.get("layer"),
                "center_mm": {"x_mm": x_mm, "y_mm": y_mm},
                "zoom_bbox_mm": {
                    "x_min_mm": x_mm - 3.0,
                    "y_min_mm": y_mm - 3.0,
                    "x_max_mm": x_mm + 3.0,
                    "y_max_mm": y_mm + 3.0,
                },
            }
            if callable(getattr(self.live, "pan_and_zoom", None)):
                res = self.live.pan_and_zoom(target)
                return bool(res.get("supported"))
        return False

    def select_pad_group(self, index):
        """Select row `index` in changed_pad_groups; highlights its exact affected pads."""
        groups = self.preview["changed_pad_groups"]
        if index < 0 or index >= len(groups):
            raise IndexError("changed_pad_groups index %d out of range (0..%d)" % (index, len(groups) - 1))
        group = groups[index]
        self.selected_group_index = index
        self.selected_net = group["net"]
        self.highlighted_pads = [dict(p) for p in group["affected_pads"]]
        self.highlighted_drc = None
        return {
            "index": index,
            "group": group,
            "net": group["net"],
            "highlighted_pads": list(self.highlighted_pads),
            "net_overlay": self.net_overlay(group["net"]),
        }

    def select_net(self, net_name):
        """Select a net (or None for all changed nets) and return its copper diff overlay."""
        self.selected_net = _norm_net(net_name) if net_name else None
        self.selected_group_index = None
        self.highlighted_pads = []
        self.highlighted_drc = None
        return self.net_overlay(self.selected_net)

    def net_overlay(self, net_name=None):
        """Return the per-net (or board-wide when None) copper diff overlay and DRC findings."""
        norm = _norm_net(net_name) if net_name else None
        if norm is None:
            per_net = self.preview["copper"]["per_net"]
            nets = list(self.preview["copper"]["changed_nets"]) or list(self.preview["all_nets"])
            orig = [it for n in nets for it in per_net.get(n, {}).get("original_items", ())]
            prop = [it for n in nets for it in per_net.get(n, {}).get("proposed_items", ())]
            unc = [it for n in nets for it in per_net.get(n, {}).get("unchanged", ())]
            mov = [it for n in nets for it in per_net.get(n, {}).get("moved", ())]
            rem = [it for n in nets for it in per_net.get(n, {}).get("removed", ())]
            add = [it for n in nets for it in per_net.get(n, {}).get("added", ())]
            pads = [p for n in nets for p in self.preview["pads_by_net"].get(n, ())]
            return {
                "net": None,
                "nets": nets,
                "original_items": orig,
                "proposed_items": prop,
                "unchanged": unc,
                "moved": mov,
                "removed": rem,
                "added": add,
                "counts": dict(self.preview["copper"]["totals"]),
                "pads": pads,
                "drc_new": list(self.preview["drc"]["new"]),
                "drc_existing": list(self.preview["drc"]["existing"]),
                "bounds_mm": self.preview["board_bounds_mm"],
            }
        entry = self.preview["copper"]["per_net"].get(norm) or classify_net_copper_diff(norm, (), ())
        pads = list(self.preview["pads_by_net"].get(norm, ()))
        drc_new = list(self.preview["drc"]["new_by_net"].get(norm, ()))
        drc_existing = list(self.preview["drc"]["existing_by_net"].get(norm, ()))
        return {
            "net": norm,
            "original_items": list(entry["original_items"]),
            "proposed_items": list(entry["proposed_items"]),
            "unchanged": list(entry["unchanged"]),
            "moved": list(entry["moved"]),
            "removed": list(entry["removed"]),
            "added": list(entry["added"]),
            "counts": dict(entry["counts"]),
            "pads": pads,
            "drc_new": drc_new,
            "drc_existing": drc_existing,
            "bounds_mm": _items_bounds_mm(entry["original_items"] + entry["proposed_items"], pads,
                                          drc_new + drc_existing),
        }

    def select_drc_finding(self, kind, index):
        """Select a 'new' or 'existing' DRC finding and highlight its board location."""
        if kind not in ("new", "existing"):
            raise ValueError("kind must be 'new' or 'existing', got %r" % (kind,))
        findings = self.preview["drc"][kind]
        if index < 0 or index >= len(findings):
            raise IndexError("%s DRC index %d out of range" % (kind, index))
        finding = findings[index]
        self.highlighted_drc = dict(finding)
        self.selected_group_index = None
        self.highlighted_pads = []
        if finding["nets"]:
            self.selected_net = finding["nets"][0]
        return dict(finding)

    def canvas_scene(self):
        scene = compute_canvas_scene(
            self.preview,
            selected_net=self.selected_net,
            highlighted_pads=self.highlighted_pads,
            highlighted_drc=self.highlighted_drc,
            show_existing_drc=self.show_existing_drc,
            show_drc_warnings=self.show_drc_warnings,
        )
        scene["viewport"] = {
            "zoom": self.viewport_zoom,
            "pan_mm": list(self.viewport_pan_mm),
        }
        return scene

    def render_svg(self, width=800, height=600):
        return render_overlay_svg(
            self.preview,
            selected_net=self.selected_net,
            highlighted_pads=self.highlighted_pads,
            highlighted_drc=self.highlighted_drc,
            show_existing_drc=self.show_existing_drc,
            show_drc_warnings=self.show_drc_warnings,
            width=width,
            height=height,
        )

    def recheck_live_state(self):
        """Re-read live board fingerprint and rules (including unsaved editor Board Setup rules)."""
        try:
            fresh, reasons, current = self._read_live_state()
        except Exception as e:
            reason = "could not recheck live board state: %s: %s" % (type(e).__name__, e)
            fresh, reasons, current = False, [reason], None
        if not fresh:
            # Undo must not restore approval after a failed check.
            self._stale_reasons = list(reasons)
            cancel_preview(self.live, self.initial_state)
        return not self._stale_reasons, list(self._stale_reasons), current

    def _read_live_state(self):
        state = self.initial_state
        if "generation" in state:
            owner = state.get("owner")
            if owner is None or owner != getattr(self.live, "_preview_owner", None):
                return False, ["request belongs to another plugin instance"], None
            if state["generation"] != getattr(self.live, "_preview_generation", None):
                return False, ["request cancelled or replaced"], None
            if state["inputs"] != self.live._preview_inputs():
                return False, ["preview inputs changed"], None
        result = _recheck_live_state(
            self.live, state, self.original_path, self.workdir, self.recheck_editor_rules
        )
        if "generation" in state and (
            state.get("owner") != getattr(self.live, "_preview_owner", None)
            or state["generation"] != getattr(self.live, "_preview_generation", None)
        ):
            return False, ["request cancelled or replaced"], None
        return result

    def _refusal(self):
        return (_route_refusal(self.report) or _route_refusal(self.preview.get("route_report")) or
                _route_refusal(self.preview))

    def check_apply_readiness(self, *, recheck_live=True):
        """Evaluate every precondition for Apply and return explicit blocking reasons."""
        reasons = []
        stale = False
        stale_reasons = []

        if self.status != "open":
            reasons.append("preview is already %s" % self.status)

        ver = self.preview["verification"]
        ver_errors = list(ver["errors"])
        refusal = self._refusal()
        if refusal and refusal not in ver_errors:
            ver_errors.append(refusal)
        if not self.reviewed_changes.get("add") and not self.reviewed_changes.get("remove"):
            ver_errors.append("no copper changes to apply")
        if any(item["kind"] == "zone" for key in ("add", "remove")
               for item in self.reviewed_changes.get(key, ())):
            supports = getattr(self.live, "supports_native_zone_commit", None)
            if not callable(supports) or not supports():
                ver_errors.append("this host cannot commit native zones in one undo step")
            if not self.preview["comparison_copies"]["zones_refilled"]:
                ver_errors.append("the comparison copies need a zone refill")
        if not ver["ok"] and not ver_errors:
            ver_errors.append("verification did not pass")
        if "generation" in self.initial_state and self.preview["board_revision"] != self.initial_state["board_revision"]:
            ver_errors.append("result belongs to another request")
        if self._changes_digest != _digest(self.reviewed_changes):
            ver_errors.append("copper differs from the reviewed changes")
        for err in ver_errors:
            reasons.append("verification failed: %s" % err)

        # Always gate Apply on the complete unfiltered physical DRC evidence, regardless of
        # UI display filters (e.g. hiding warnings or existing findings in the dialog).
        drc_section = self.preview["drc"]
        drc_complete = drc_section.get("complete") is True and drc_section.get("verdict") != "unknown"
        new_drc = drc_section["new"]
        if not drc_complete:
            drc_reasons = "; ".join(drc_section.get("reasons") or ()) or "DRC completeness could not be verified"
            msg = "KiCad DRC evidence is incomplete: %s" % drc_reasons
            if not any(msg in r for r in reasons):
                reasons.append(msg)
        if new_drc:
            details = []
            for f in new_drc[:5]:
                loc = f.get("location_mm")
                where = " at (%.3f, %.3f) mm" % (loc["x_mm"], loc["y_mm"]) if loc else ""
                nets = (" [%s]" % ", ".join(f["nets"])) if f["nets"] else ""
                sev = str(f.get("severity") or "error")
                details.append("%s (%s)%s%s" % (f["type"], sev, nets, where))
            extra = (" (+%d more)" % (len(new_drc) - 5)) if len(new_drc) > 5 else ""
            reasons.append("proposal introduces %d new DRC violation(s): %s%s"
                           % (len(new_drc), "; ".join(details), extra))
        elif drc_complete and drc_section.get("verdict") != "clean":
            reasons.append("proposal physical DRC verdict is %s" % drc_section.get("verdict"))

        if recheck_live and self.status == "open":
            self.recheck_live_state()
        if self._stale_reasons:
            stale = True
            stale_reasons = list(self._stale_reasons)
            for sr in stale_reasons:
                reasons.append("stale preview: %s" % sr)

        return {
            "can_apply": len(reasons) == 0,
            "reasons": reasons,
            "stale": stale,
            "stale_reasons": stale_reasons,
            "verification_errors": ver_errors,
            "new_drc_count": len(new_drc) if drc_complete else None,
        }

    def _commit_failure(self, detail, rollback_error=None):
        if rollback_error is not None:
            cancel_preview(self.live, self.initial_state)
            self.status = "rollback uncertain"
            msg = ("KiCad did not confirm rollback. Check the board and undo history.\n"
                   "%s\n%s" % (detail, rollback_error))
        else:
            msg = "KiCad could not apply the route. Check that the board is unchanged.\n" + detail
        self.last_block_reasons = [msg]
        return {"applied": False, "stale": False, "reasons": [msg], "message": msg,
                "rollback_error": rollback_error}

    def apply(self):
        """Recheck the live board and rules, then commit exact reviewed copper in one undo step."""
        readiness = self.check_apply_readiness(recheck_live=True)
        if not readiness["can_apply"]:
            self.last_block_reasons = list(readiness["reasons"])
            msg = "Cannot apply route preview:\n  - " + "\n  - ".join(readiness["reasons"])
            return {
                "applied": False,
                "stale": readiness["stale"],
                "reasons": list(readiness["reasons"]),
                "message": msg,
            }

        commit_msg = "HyperRoute: " + self.action_label
        try:
            create, remove, notes = self.live.plan(copy.deepcopy(self.reviewed_changes))
        except Exception as e:
            reason = "verification failed while planning live commit: %s: %s" % (type(e).__name__, e)
            self.last_block_reasons = [reason]
            return {
                "applied": False,
                "stale": False,
                "reasons": [reason],
                "message": "Cannot apply route preview:\n  - " + reason,
            }

        # A callback from the editor can cancel or replace the request before the first write.
        readiness = self.check_apply_readiness(recheck_live=True)
        if not readiness["can_apply"]:
            self.last_block_reasons = readiness["reasons"]
            return {"applied": False, "stale": readiness["stale"], "reasons": self.last_block_reasons,
                    "message": "Cannot apply route preview. " + ". ".join(self.last_block_reasons)}

        expected = (len(self.reviewed_changes.get("add", [])), len(self.reviewed_changes.get("remove", [])))
        try:
            created, removed = self.live.apply(create, remove, commit_msg)
        except Exception as e:
            undone = getattr(e, "rollback_error", None)
            if undone is None:
                fresh, reasons, _ = self.recheck_live_state()
                if not fresh:
                    undone = RuntimeError("Possible partial write. " + ". ".join(reasons))
            return self._commit_failure("%s: %s" % (type(e).__name__, e), undone)

        if (created, removed) != expected:
            return self._commit_failure(
                "Partial write. Expected %s changes. KiCad reported %s." % (expected, (created, removed)),
                RuntimeError("The commit returned without a rollback."),
            )

        cancel_preview(self.live, self.initial_state)
        self.status = "applied"
        self.last_block_reasons = []
        self.job_provenance = None
        if (callable(getattr(self.live, "last_created_records", None))
                and callable(getattr(self.live, "board_identity", None))):
            rec_info = self.live.last_created_records() or {}
            self.job_provenance = build_job_provenance_record(
                self.live.board_identity(),
                rec_info.get("items") or (),
                action=self.action,
                board_revision_before=self.initial_state.get("board_revision", ""),
                board_fingerprint_before=self.initial_state.get("board_fingerprint", ""),
                commit_message=commit_msg,
                expected_added_count=created - sum(
                    item["kind"] == "zone" for item in self.reviewed_changes.get("add", ())
                ),
                removed_items=self.reviewed_changes.get("remove") or (),
                id_source=rec_info.get("id_source", "kicad_ipc_create_items"),
                ids_complete=rec_info.get("ids_complete"),
            )
        self.apply_result = {
            "applied": True,
            "created": created,
            "removed": removed,
            "notes": list(notes),
            "commit_message": commit_msg,
        }
        if self.job_provenance is not None:
            self.apply_result["job_provenance"] = copy.deepcopy(self.job_provenance)
        return dict(self.apply_result)

    def discard(self):
        """Close the preview without editing or saving the live board."""
        if self.status == "open":
            cancel_preview(self.live, self.initial_state)
            self.status = "discarded"
        return {"discarded": True, "status": self.status}

    def format_summary(self, *, recheck_live=False):
        """Plain-text summary of copper, connectivity, pad-group diffs, DRC, and Apply status."""
        cu = self.preview["copper"]["totals"]
        conn = self.preview["connectivity"]
        drc_c = self.preview["drc"]["counts"]
        lines = [
            "Route Preview: %s (%s)" % (self.action_label, self.preview["board"]),
            "Copper: tracks %d -> %d (%+d; +%d added, %d moved, -%d removed, %d unchanged), "
            "vias %d -> %d (%+d; +%d added, %d moved, -%d removed, %d unchanged), "
            "length %.1f -> %.1f mm (%+.1f mm)"
            % (
                cu["before_tracks"], cu["after_tracks"], cu["tracks_delta"],
                cu["added_tracks"], cu["moved_tracks"], cu["removed_tracks"], cu["unchanged_tracks"],
                cu["before_vias"], cu["after_vias"], cu["vias_delta"],
                cu["added_vias"], cu["moved_vias"], cu["removed_vias"], cu["unchanged_vias"],
                cu["before_track_mm"], cu["after_track_mm"], cu["track_mm_delta"],
            ),
            "KiCad open connections: %d -> %d (%+d) | Complete nets: %d -> %d of %d"
            % (
                conn["opens_before"], conn["opens_after"], conn["opens_delta"],
                conn["complete_nets_before"], conn["complete_nets_after"], conn["routable_nets"],
            ),
            "DRC violations: %s new, %s existing (%s resolved) | Zones refilled on both copies: %s"
            % (
                "unknown" if drc_c["new"] is None else str(drc_c["new"]),
                "unknown" if drc_c["existing"] is None else str(drc_c["existing"]),
                "unknown" if drc_c["resolved"] is None else str(drc_c["resolved"]),
                "yes" if self.preview["comparison_copies"]["zones_refilled"] else "no",
            ),
        ]
        for key in ("add", "remove"):
            for item in self.reviewed_changes.get(key, ()):
                if item["kind"] == "zone":
                    lines.append("Native zone %s: %s on %s" %
                                 (key, item["net"], ", ".join(item.get("layers") or [item.get("layer", "?")])))
        if conn["equal_total_with_offsetting_changes"]:
            lines.append(
                "Note: Total connections are unchanged, but %d pad group(s) joined and %d split."
                % (conn["joined_group_events"], conn["split_group_events"])
            )
        groups = self.preview["changed_pad_groups"]
        if groups:
            lines.append("Changed pad groups (%d):" % len(groups))
            for g in groups:
                pads_str = ", ".join(p["label"] for p in g["affected_pads"])
                lines.append("  [%s %+d] %s: %s (layers: %s)" % (
                    g["change_kind"],
                    g["magnitude"] if g["change_kind"] == "joined" else -g["magnitude"],
                    g["net"],
                    pads_str,
                    ", ".join(g["layers"]) or "none",
                ))
        if self.preview["drc"]["new"]:
            lines.append("New DRC violations (block Apply):")
            for f in self.preview["drc"]["new"]:
                loc = f["location_mm"]
                where = " at (%.3f, %.3f) mm" % (loc["x_mm"], loc["y_mm"]) if loc else ""
                lines.append("  [NEW] %s [%s]%s: %s" % (f["type"], ", ".join(f["nets"]), where, f["description"]))
        if self.preview["drc"]["existing"]:
            lines.append("Existing DRC violations (already on board):")
            for f in self.preview["drc"]["existing"]:
                loc = f["location_mm"]
                where = " at (%.3f, %.3f) mm" % (loc["x_mm"], loc["y_mm"]) if loc else ""
                lines.append("  [EXISTING] %s [%s]%s: %s" % (f["type"], ", ".join(f["nets"]), where, f["description"]))
        readiness = self.check_apply_readiness(recheck_live=recheck_live)
        reasons = list(readiness["reasons"])
        if not recheck_live and self.last_block_reasons:
            for r in self.last_block_reasons:
                if r not in reasons:
                    reasons.append(r)
        if not reasons:
            lines.append("Status: Ready to apply (commits in one KiCad undo step).")
        else:
            lines.append("Status: Apply blocked — " + "; ".join(reasons))
        return "\n".join(lines)


PAD_GROUP_COLUMNS = ("Change", "Net", "Pads", "Layers", "Where (mm)", "Evidence")
NET_COPPER_COLUMNS = ("Net", "Before (T/V)", "After (T/V)", "Added", "Moved", "Removed", "Unchanged", "New DRC")
DRC_COLUMNS = ("Type", "Nets", "Where (mm)", "Description")


def pad_group_table_rows(preview):
    """Formatted rows for the Joined / Split Pad Groups table."""
    rows = []
    for g in preview["changed_pad_groups"]:
        sign = "+" if g["change_kind"] == "joined" else "-"
        kind_text = "%s (%s%d)" % (g["change_kind"].capitalize(), sign, g["magnitude"])
        pads_text = ", ".join(p["label"] for p in g["affected_pads"])
        layers_text = ", ".join(g["layers"])
        cent = (g.get("location_mm") or {}).get("centroid_mm")
        where_text = "%.3f, %.3f" % (cent["x_mm"], cent["y_mm"]) if cent else ""
        ev = g.get("evidence") or {}
        ev_text = ev.get("status", "")
        blockers = ev.get("blockers") or []
        if blockers and blockers[0].get("net"):
            ev_text += ": " + blockers[0]["net"]
        elif ev.get("reason"):
            ev_text += ": " + ev["reason"]
        rows.append((kind_text, g["net"], pads_text, layers_text, where_text, ev_text))
    return rows


def net_copper_table_rows(preview):
    """(rows, net_names) for the Per-Net Copper Diff table (changed nets first, then rest)."""
    per_net = preview["copper"]["per_net"]
    new_drc_by_net = preview["drc"]["new_by_net"]
    ordered_nets = sorted(
        preview["all_nets"],
        key=lambda n: (
            0 if (per_net.get(n, {}).get("has_changes") or new_drc_by_net.get(n)) else 1,
            n,
        ),
    )
    rows = []
    for net in ordered_nets:
        c = per_net[net]["counts"]
        rows.append((
            net,
            "%d / %d" % (c["before_tracks"], c["before_vias"]),
            "%d / %d" % (c["after_tracks"], c["after_vias"]),
            "%d / %d" % (c["added_tracks"], c["added_vias"]),
            "%d / %d" % (c["moved_tracks"], c["moved_vias"]),
            "%d / %d" % (c["removed_tracks"], c["removed_vias"]),
            "%d / %d" % (c["unchanged_tracks"], c["unchanged_vias"]),
            str(len(new_drc_by_net.get(net, ()))),
        ))
    return rows, ordered_nets


def drc_table_rows(findings):
    """Formatted rows for the New DRC or Existing DRC findings table."""
    rows = []
    for f in findings:
        loc = f.get("location_mm")
        where = "%.3f, %.3f" % (loc["x_mm"], loc["y_mm"]) if loc else ""
        rows.append((f["type"], ", ".join(f["nets"]), where, f["description"]))
    return rows


# ---------------------------------------------------------------------------
# KiCad pcbnew + kicad-cli comparison copy builder (lazy pcbnew)
# ---------------------------------------------------------------------------

def _run_kicad_drc(board_path, report_path, *, refill=True, kicad_cli=None, save=False):
    """Run kicad-cli DRC on `board_path` (with --refill-zones when refill=True) and return JSON."""
    if os.path.exists(report_path):
        os.remove(report_path)
    cmd = [kicad_cli or "kicad-cli", "pcb", "drc", "--format", "json",
           "--severity-error", "--severity-warning", "--output", report_path]
    if refill:
        cmd.append("--refill-zones")
        if save:
            cmd.append("--save-board")
    proc = rt.run_hidden(cmd + [board_path], check=False, capture_output=True, text=True)
    if proc.returncode != 0 or not os.path.exists(report_path):
        raise RuntimeError("kicad-cli drc failed (%d): %s" % (proc.returncode, (proc.stderr or "").strip()[-500:]))
    return cs.load_drc_report(report_path)


def _pcbnew_layer_map(board):
    cu_layers = list(board.GetEnabledLayers().CuStack())
    exact = {board.GetLayerName(l): l for l in cu_layers}
    folded = {name.casefold(): layer for name, layer in exact.items()}
    return exact, folded, cu_layers


def _pcbnew_net_map(board):
    nets = {}
    for raw_name, netinfo in board.GetNetsByName().items():
        name = str(raw_name)
        if not name:
            continue
        code = int(netinfo.GetNetCode())
        nets[name] = code
        nets[_norm_net(name)] = code
    return nets


def apply_changes_to_pcbnew_board(pcbnew, board, changes, *, created_out=None):
    """Apply `session_copper.changes()` directly to an in-memory `pcbnew.BOARD`.

    Mirrors `hr_kicad.LiveBoard.plan` + `LiveBoard.apply`: preserves untouched items and their
    UUIDs verbatim, validates every addition and removal before mutating, and returns
    `(added_count, removed_count, errors)`. When `created_out` is a list, appends normalized
    provenance records with the actual KiCad UUID of each created track and via.
    """
    exact_layers, folded_layers, cu_layers = _pcbnew_layer_map(board)
    nets = _pcbnew_net_map(board)
    pad_connections = {
        "thermal": pcbnew.ZONE_CONNECTION_THERMAL,
        "solid": pcbnew.ZONE_CONNECTION_FULL,
        "none": pcbnew.ZONE_CONNECTION_NONE,
        "thru_hole_only": pcbnew.ZONE_CONNECTION_THT_THERMAL,
    }

    def layer_of(name):
        return exact_layers.get(name, folded_layers.get(str(name).casefold()))

    def zone_layer_ids(item):
        raw = item.get("layers") or ([item["layer"]] if item.get("layer") else [])
        return [layer_of(name) for name in raw]

    def net_code_of(name):
        if name in nets:
            return nets[name]
        return nets.get(_norm_net(name))

    errors = []
    planned_adds = []
    for item in (changes.get("add") or ()):
        ncode = net_code_of(item["net"])
        if ncode is None:
            errors.append("net %s is not on the board" % item["net"])
            continue
        if item["kind"] == "zone":
            layers = zone_layer_ids(item)
            outline = item.get("outline") or ()
            if not layers or None in layers or len(outline) < 3:
                errors.append("invalid zone layers or outline for %s" % item["net"])
                continue
            connection = item.get("pad_connection", "thermal")
            if not isinstance(connection, str) or connection not in pad_connections:
                errors.append("invalid zone pad connection for %s" % item["net"])
                continue
            planned_adds.append(("zone", ncode, layers, item))
        elif item["kind"] == "track":
            layer = layer_of(item["layer"])
            if layer is None:
                errors.append("a track of %s on unknown layer %s" % (item["net"], item["layer"]))
                continue
            planned_adds.append(("track", ncode, layer, item))
        else:
            if item.get("diameter") is None or item.get("drill") is None:
                errors.append("a via of %s whose size the session does not give (%s)"
                              % (item["net"], item.get("padstack", "")))
                continue
            planned_adds.append(("via", ncode, None, item))

    to_delete = []
    removals = list(changes.get("remove") or ())
    if removals:
        tracks = [t for t in board.GetTracks() if t.GetClass() == "PCB_TRACK"]
        vias = [t for t in board.GetTracks() if t.GetClass() == "PCB_VIA"]
        taken = set()
        for item in removals:
            item_net = _norm_net(item["net"])
            if item["kind"] == "zone":
                if "pad_connection" in item:
                    connection = item["pad_connection"]
                    if not isinstance(connection, str) or connection not in pad_connections:
                        errors.append("invalid zone pad connection for %s" % item["net"])
                        continue
                raw_layers = zone_layer_ids(item)
                if not raw_layers or None in raw_layers:
                    errors.append("invalid zone layers for %s" % item["net"])
                    continue
                layers = set(raw_layers)
                want_outline = [[int(pt[0]), int(pt[1])] for pt in (item.get("outline") or ())]
                if len(want_outline) < 3:
                    errors.append("invalid zone outline for %s" % item["net"])
                    continue
                found = []
                for zone in board.Zones():
                    if (zone.GetIsRuleArea() or zone.m_Uuid.AsString() in taken
                            or _norm_net(zone.GetNetname()) != item_net
                            or set(zone.GetLayerSet().Seq()) != layers):
                        continue
                    rules = {
                        "priority": int(zone.GetAssignedPriority()),
                        "clearance": int(zone.GetLocalClearance()),
                        "min_thickness": int(zone.GetMinThickness()),
                    }
                    if any(item.get(key) is not None and int(item[key]) != value for key, value in rules.items()):
                        continue
                    if item.get("name") is not None and str(item["name"]) != str(zone.GetZoneName()):
                        continue
                    if "pad_connection" in item and pad_connections[item["pad_connection"]] != zone.GetPadConnection():
                        continue
                    outline = zone.Outline()
                    if outline.OutlineCount() != 1 or outline.HoleCount(0):
                        continue
                    ring = outline.Outline(0)
                    points = [[ring.CPoint(i).x, ring.CPoint(i).y] for i in range(ring.PointCount())]
                    if points == want_outline:
                        found.append(zone)
                if len(found) != 1:
                    errors.append("expected one matching zone for %s" % item["net"])
                    continue
                taken.add(found[0].m_Uuid.AsString())
                to_delete.append(found[0])
                continue
            if item["kind"] == "track":
                layer = layer_of(item["layer"])
                a, b = tuple(item["start"]), tuple(item["end"])
                found = []
                for t in tracks:
                    uid = t.m_Uuid.AsString()
                    if uid in taken or t.GetLayer() != layer:
                        continue
                    if _norm_net(t.GetNetname()) != item_net:
                        continue
                    if item.get("width") is not None and not _close(int(t.GetWidth()), int(item["width"])):
                        continue
                    s, e = t.GetStart(), t.GetEnd()
                    sp, ep = (int(s.x), int(s.y)), (int(e.x), int(e.y))
                    if (_near(sp, a) and _near(ep, b)) or (_near(sp, b) and _near(ep, a)):
                        found.append(t)
                kinds = {
                    (int(t.GetWidth()), frozenset(((int(t.GetStart().x), int(t.GetStart().y)),
                                                   (int(t.GetEnd().x), int(t.GetEnd().y)))))
                    for t in found
                }
                where = item["start"]
            else:
                pos = tuple(item["pos"])
                found = []
                for v in vias:
                    uid = v.m_Uuid.AsString()
                    if uid in taken or _norm_net(v.GetNetname()) != item_net:
                        continue
                    vp = v.GetPosition()
                    if not _near((int(vp.x), int(vp.y)), pos):
                        continue
                    v_dia = int(v.GetWidth(cu_layers[0])) if cu_layers else 0
                    v_drill = int(v.GetDrillValue())
                    if item.get("diameter") is not None and not _close(v_dia, int(item["diameter"])):
                        continue
                    if item.get("drill") is not None and not _close(v_drill, int(item["drill"])):
                        continue
                    found.append(v)
                kinds = {
                    (int(v.GetWidth(cu_layers[0])) if cu_layers else 0,
                     int(v.GetDrillValue()),
                     (int(v.TopLayer()), int(v.BottomLayer())))
                    for v in found
                }
                where = item["pos"]
            if not found:
                errors.append("no %s of %s found at (%.3f, %.3f) mm"
                              % (item["kind"], item["net"], where[0] / 1e6, where[1] / 1e6))
            elif len(kinds) > 1:
                errors.append("%d different %ss of %s at (%.3f, %.3f) mm match"
                              % (len(kinds), item["kind"], item["net"], where[0] / 1e6, where[1] / 1e6))
            else:
                taken.add(found[0].m_Uuid.AsString())
                to_delete.append(found[0])

    if errors:
        return 0, 0, errors

    for item in to_delete:
        board.Delete(item)

    top_layer = cu_layers[0] if cu_layers else pcbnew.F_Cu
    bot_layer = cu_layers[-1] if cu_layers else pcbnew.B_Cu
    created_objects = []
    for kind, ncode, layer, item in planned_adds:
        if kind == "zone":
            zone = pcbnew.ZONE(board)
            layers = pcbnew.LSET()
            for lid in layer:
                layers.AddLayer(lid)
            zone.SetLayerSet(layers)
            zone.SetNetCode(ncode)
            zone.SetZoneName(str(item.get("name") or ""))
            zone.SetAssignedPriority(int(0 if item.get("priority") is None else item["priority"]))
            if item.get("min_thickness") is not None:
                zone.SetMinThickness(int(item["min_thickness"]))
            if item.get("clearance") is not None:
                zone.SetLocalClearance(int(item["clearance"]))
            zone.SetPadConnection(pad_connections[item.get("pad_connection", "thermal")])
            outline = zone.Outline()
            outline.NewOutline()
            for x, y in item["outline"]:
                outline.Append(int(x), int(y))
            board.Add(zone)
        elif kind == "track":
            t = pcbnew.PCB_TRACK(board)
            t.SetStart(pcbnew.VECTOR2I(int(item["start"][0]), int(item["start"][1])))
            t.SetEnd(pcbnew.VECTOR2I(int(item["end"][0]), int(item["end"][1])))
            t.SetWidth(int(item["width"]))
            t.SetLayer(layer)
            t.SetNetCode(ncode)
            board.Add(t)
            created_objects.append(t)
        else:
            v = pcbnew.PCB_VIA(board)
            v.SetPosition(pcbnew.VECTOR2I(int(item["pos"][0]), int(item["pos"][1])))
            v.SetViaType(pcbnew.VIATYPE_THROUGH)
            v.SetLayerPair(top_layer, bot_layer)
            v.SetDrill(int(item["drill"]))
            v.SetWidth(int(item["diameter"]))
            v.SetNetCode(ncode)
            board.Add(v)
            created_objects.append(v)

    if created_out is not None:
        cu_order = [_pcbnew_std_layer_name(pcbnew, board, l) for l in cu_layers]
        for obj in created_objects:
            rec = _provenance_item_from_pcbnew(pcbnew, board, obj, cu_layers, cu_order)
            if rec is not None:
                created_out.append(rec)

    return len(planned_adds), len(to_delete), []


def _native_changes(board, changes):
    """Apply the reviewed delta to a private copy. Keep all other UUIDs and copper intact."""
    ns = rt._noswig()
    mm, quote = ns._nm_to_mm, ns._quote_kicad_str
    layers = {name.casefold(): layer for name, layer in board["dsn_to_canonical"].items()}
    nets = set(board["nets_by_name"])
    for group in ("pads", "tracks", "vias", "zones"):
        nets.update(it["net"] for it in board[group])

    def layer(name):
        if name.casefold() not in layers:
            raise ValueError("Unknown copper layer %s" % name)
        return layers[name.casefold()]

    def xy(pt):
        return mm(pt[0]) + " " + mm(pt[1])

    def zone_layers(item):
        raw = item.get("layers") or ([item["layer"]] if item.get("layer") else [])
        if not raw:
            raise ValueError("Missing zone layers on %s" % item["net"])
        return [layer(name) for name in raw]

    def pad_mode(item):
        modes = {"thermal": "", "solid": "yes", "none": "no", "thru_hole_only": "thru_hole_only"}
        connection = item.get("pad_connection", "thermal")
        if not isinstance(connection, str) or connection not in modes:
            raise ValueError("Invalid zone pad connection on %s" % item["net"])
        return modes[connection]

    def zone_rules_match(node, item):
        priority = node.find("priority")
        thickness = node.find("min_thickness")
        pads = node.find("connect_pads")
        clearance = pads.find("clearance") if pads else None
        name_node = node.find("name")
        rules = {
            "priority": int(priority.atom(1)) if priority else 0,
            "clearance": ns._mm_to_nm(clearance.atom(1)) if clearance else None,
            "min_thickness": ns._mm_to_nm(thickness.atom(1)) if thickness else None,
        }
        if any(item.get(key) is not None and item[key] != value for key, value in rules.items()):
            return False
        if item.get("name") is not None and item["name"] != (name_node.atom(1) if name_node else ""):
            return False
        return "pad_connection" not in item or pad_mode(item) == (pads.atom(1) if pads else "")

    def matching(item):
        if item["kind"] == "track":
            a, b = item["start"], item["end"]
            for t in board["tracks"]:
                if t["kind"] != "segment" or t["layer"] != layer(item["layer"]):
                    continue
                if item.get("width") is not None and not _close(t["width_nm"], item["width"]):
                    continue
                s, e = t["start_nm"], t["end_nm"]
                if (_near(s, a) and _near(e, b)) or (_near(s, b) and _near(e, a)):
                    yield t, (t["width_nm"], frozenset((s, e)))
        elif item["kind"] == "via":
            for v in board["vias"]:
                if not _near(v["pos_nm"], item["pos"]):
                    continue
                if item.get("diameter") is not None and not _close(v["size_nm"], item["diameter"]):
                    continue
                if item.get("drill") is not None and not _close(v["drill_nm"], item["drill"]):
                    continue
                yield v, (v["size_nm"], v["drill_nm"], tuple(v["layers"]))
        elif item["kind"] == "zone":
            if "pad_connection" in item:
                pad_mode(item)
            want_layers = set(zone_layers(item))
            want_outline = list(map(tuple, item.get("outline") or ()))
            if len(want_outline) < 3:
                raise ValueError("Incomplete zone outline on %s" % item["net"])
            for z in board["zones"]:
                if z["is_rule_area"] or set(z["layers"]) != want_layers:
                    continue
                if want_outline == z["outline"] and zone_rules_match(z["node"], item):
                    yield z, z["node"].start

    edits = []
    taken = set()
    for item in changes.get("remove", ()):
        found = [(obj["node"], key) for obj, key in matching(item)
                 if obj["node"] not in taken and _norm_net(obj["net"]) == _norm_net(item["net"])]
        if len({key for _, key in found}) != 1:
            raise ValueError("Missing or ambiguous %s on %s" % (item["kind"], item["net"]))
        node = found[0][0]
        taken.add(node)
        edits.append((node.start, node.end, ""))

    additions = []
    for item in changes.get("add", ()):
        name = ns._resolve_board_net_name(board, item["net"])
        if not name or name not in nets:
            raise ValueError("Unknown net %s" % name)
        net = ns._net_expr_for_board(board, name)
        if item["kind"] == "track":
            expr = (f'segment (start {xy(item["start"])}) (end {xy(item["end"])}) '
                    f'(width {mm(item["width"])}) (layer {quote(layer(item["layer"]))})')
        elif item["kind"] == "via":
            if item.get("diameter") is None or item.get("drill") is None:
                raise ValueError("Missing via size on %s" % name)
            stack = board["copper_canonical"]
            expr = (f'via (at {xy(item["pos"])}) (size {mm(item["diameter"])}) (drill {mm(item["drill"])}) '
                    f'(layers {quote(stack[0])} {quote(stack[-1])})')
        elif item["kind"] == "zone":
            if len(item.get("outline") or ()) < 3:
                raise ValueError("Incomplete zone outline on %s" % name)
            names = zone_layers(item)
            clause = "layer" if len(names) == 1 else "layers"
            pts = " ".join("(xy %s)" % xy(p) for p in item["outline"])
            mode = pad_mode(item)
            clearance = "" if item.get("clearance") is None else "(clearance %s)" % mm(item["clearance"])
            thickness = "" if item.get("min_thickness") is None else "(min_thickness %s)" % mm(item["min_thickness"])
            zone_name = "(name %s)" % quote(item["name"]) if item.get("name") else ""
            prio = int(0 if item.get("priority") is None else item["priority"])
            expr = (f'zone {zone_name} ({clause} {" ".join(map(quote, names))}) (priority {prio}) '
                    f'(connect_pads {mode} {clearance}) {thickness} (fill yes) (polygon (pts {pts}))')
        else:
            raise ValueError("Unknown copper type %s" % item["kind"])
        uid = ns._deterministic_uuid("preview/%d/%s/%s" % (len(additions), net, expr))
        additions.append(f'({expr} {net} (uuid "{uid}"))')
    end = board["root"].end - 1
    edits.append((end, end, "\n".join(additions)))
    return ns._apply_span_edits(board["text"], edits)


def prepare_kicad_preview_artifacts(
    before_src_path,
    outdir,
    *,
    changes=None,
    ses_path=None,
    after_src_path=None,
    kicad_cli=None,
    refill_zones=True,
):
    """Build two KiCad comparison copies, refill zones on both under identical project rules,
    extract snapshots, and run KiCad DRC on both copies. Never modifies `before_src_path`."""
    ns = rt._noswig()
    os.makedirs(outdir, exist_ok=True)
    stem = os.path.splitext(os.path.basename(before_src_path))[0]
    before_copy = os.path.join(outdir, stem + ".before.kicad_pcb")
    after_copy = os.path.join(outdir, stem + ".after.kicad_pcb")
    before_drc_path = os.path.join(outdir, stem + ".before.drc.json")
    after_drc_path = os.path.join(outdir, stem + ".after.drc.json")

    shutil.copyfile(before_src_path, before_copy)
    rt.copy_project_rules(before_src_path, before_copy)

    ver_errors = []

    with open(before_copy, encoding="utf-8") as f:
        board = ns.parse_board(f.read(), before_copy)
    zones_b = board["zones"]
    pour_count = sum(not z["is_rule_area"] for z in zones_b)
    if after_src_path is not None:
        shutil.copyfile(after_src_path, after_copy)
    elif changes is not None:
        try:
            proposed = _native_changes(board, changes)
        except ValueError as e:
            ver_errors.append(str(e))
            proposed = board["text"]  # Keep the error visible and block Apply.
        with open(after_copy, "w", encoding="utf-8") as f:
            f.write(proposed)
    elif ses_path is not None:
        ns.import_ses(before_src_path, ses_path, after_copy, same_file_fn=rt.same_file,
                      copy_rules_fn=rt.copy_project_rules)
    else:
        raise ValueError("one of changes, ses_path, or after_src_path is required")
    rt.copy_project_rules(before_src_path, after_copy)
    with open(after_copy, encoding="utf-8") as f:
        zones_a = ns.parse_board(f.read(), after_copy)["zones"]

    # Save fills only on the two private copies. Score exactly the copper that KiCad checked.
    def check(path, report):
        drc = _run_kicad_drc(path, report, refill=refill_zones, kicad_cli=kicad_cli, save=True)
        return drc, cs.extract_kicad_board_snapshot(path, kicad_cli=kicad_cli, checked_drc=drc)

    before_drc, before_snapshot = check(before_copy, before_drc_path)
    after_drc, after_snapshot = check(after_copy, after_drc_path)

    return {
        "before_board_path": before_copy,
        "after_board_path": after_copy,
        "before_snapshot": before_snapshot,
        "after_snapshot": after_snapshot,
        "before_drc": before_drc,
        "after_drc": after_drc,
        "zones_refilled": bool(refill_zones),
        "zone_count_before": len(zones_b),
        "zone_count_after": len(zones_a),
        "pour_count": pour_count,
        "verification_errors": ver_errors,
    }


def prepare_preview_via_bridge(
    board_copy,
    changes,
    outdir,
    kicad_python,
    *,
    kicad_cli=None,
    runner=None,
    bridge=None,
):
    """Run `hr_bridge.py preview` in the export interpreter and return artifacts dict."""
    runner = rt.run_hidden if runner is None else runner
    bridge = os.path.join(HERE, "hr_bridge.py") if bridge is None else bridge
    os.makedirs(outdir, exist_ok=True)
    changes_json = os.path.join(outdir, "changes.json")
    artifacts_json = os.path.join(outdir, "artifacts.json")
    if os.path.lexists(artifacts_json):
        os.remove(artifacts_json)
    with open(changes_json, "w", encoding="utf-8") as f:
        json.dump(changes, f)
    cmd = [kicad_python, bridge, "preview", board_copy, changes_json, outdir, "--out-json", artifacts_json]
    if kicad_cli:
        cmd += ["--kicad-cli", kicad_cli]
    try:
        done = runner(cmd, capture_output=True, text=True, timeout=600)
    except (OSError, subprocess.SubprocessError) as e:
        raise RuntimeError("Preview preparation failed to launch (%s): %s" % (kicad_python, e))
    if done.returncode != 0:
        raise RuntimeError("Preview preparation failed (%s, exit %d):\n%s"
                           % (kicad_python, done.returncode, (done.stderr or done.stdout or "")[-1500:]))
    if not os.path.isfile(artifacts_json):
        raise RuntimeError("Preview bridge did not write %s" % artifacts_json)
    with open(artifacts_json, encoding="utf-8") as f:
        return json.load(f)


# ---------------------------------------------------------------------------
# Previous-job copper provenance across board reload (Plan item 320, read-only)
# ---------------------------------------------------------------------------

PROVENANCE_SCHEMA_VERSION = 1
PROVENANCE_KIND = "hyperroute_job_copper_provenance"
RELOAD_REPORT_KIND = "hyperroute_reload_copper_report"
PROVENANCE_BUCKETS = ("unchanged", "changed", "locked", "absent", "uncertain")

_PROVENANCE_LIMITS = (
    "KiCad 10.0.9 does not persist a board-level UUID; board identity uses persisted footprint, pad, and Edge.Cuts UUIDs.",
    "Shape alone proves nothing after a session import or track replacement.",
    "This report is read-only and grants no right to remove or modify copper.",
)


def compute_board_identity(board_name, footprint_uuids, pad_uuids, edge_cut_uuids):
    """Build a deterministic board identity from persisted non-copper KiCad UUIDs."""
    payload = {
        "edge_cuts": sorted({str(u) for u in (edge_cut_uuids or ()) if u}),
        "footprints": sorted({str(u) for u in (footprint_uuids or ()) if u}),
        "pads": sorted({str(u) for u in (pad_uuids or ()) if u}),
    }
    raw = json.dumps(payload, sort_keys=True, separators=(",", ":")).encode("utf-8")
    digest = hashlib.sha256(raw).hexdigest()
    anchor_count = len(payload["footprints"]) + len(payload["pads"]) + len(payload["edge_cuts"])
    return {
        "scheme": "kicad_anchor_uuids_v1",
        "board_name": str(board_name or ""),
        "footprint_count": len(payload["footprints"]),
        "pad_count": len(payload["pads"]),
        "edge_cut_count": len(payload["edge_cuts"]),
        "anchor_count": anchor_count,
        "anchor_digest": digest,
        "native_board_uuid_stable": False,
        "stable": anchor_count > 0,
    }


def _norm_via_span(layers, copper_order=None):
    """Return a canonical two-layer via span list [start_layer, end_layer]."""
    clean = [str(l) for l in (layers or ()) if l]
    if not clean:
        return []
    if len(clean) == 1:
        return [clean[0], clean[0]]
    ends = [clean[0], clean[-1]]
    if copper_order:
        rank = {name: idx for idx, name in enumerate(copper_order)}
        if ends[0] in rank and ends[1] in rank and rank[ends[0]] > rank[ends[1]]:
            ends = [ends[1], ends[0]]
    return ends


def _norm_via_type_from_node(via_node):
    """Extract via type ('through', 'blind', 'buried', 'micro') from a parsed S-expr via node."""
    for child in via_node.items[1:]:
        if not child.is_list and child.value in ("blind", "buried", "micro"):
            return child.value
    return "through"


def _pcbnew_std_layer_name(pcbnew, board, layer_id):
    """Return the canonical KiCad layer name for a pcbnew layer id."""
    std = pcbnew.BOARD.GetStandardLayerName(layer_id)
    return str(std) if std else str(board.GetLayerName(layer_id))


def _pcbnew_via_type_name(pcbnew, via):
    """Return the via type name for a pcbnew PCB_VIA."""
    mapping = {
        getattr(pcbnew, "VIATYPE_THROUGH", 4): "through",
        getattr(pcbnew, "VIATYPE_BLIND", 2): "blind",
        getattr(pcbnew, "VIATYPE_BURIED", 3): "buried",
        getattr(pcbnew, "VIATYPE_MICROVIA", 1): "micro",
    }
    return mapping.get(via.GetViaType(), "unknown")


def _provenance_item_from_pcbnew(pcbnew, board, item, cu_layers, cu_order):
    """Convert one pcbnew PCB_TRACK or PCB_VIA into a normalized provenance dict."""
    cls = item.GetClass()
    uid = str(item.m_Uuid.AsString() or "")
    net = _norm_net(item.GetNetname())
    locked = bool(item.IsLocked())
    if cls == "PCB_TRACK":
        s, e = item.GetStart(), item.GetEnd()
        sx, sy = int(s.x), int(s.y)
        ex, ey = int(e.x), int(e.y)
        if (sx, sy) > (ex, ey):
            sx, sy, ex, ey = ex, ey, sx, sy
        return {
            "kind": "track",
            "id": uid,
            "net": net,
            "layer": _pcbnew_std_layer_name(pcbnew, board, item.GetLayer()),
            "start": [sx, sy],
            "end": [ex, ey],
            "width": int(item.GetWidth()),
            "locked": locked,
        }
    if cls == "PCB_VIA":
        pos = item.GetPosition()
        top_l = _pcbnew_std_layer_name(pcbnew, board, item.TopLayer())
        bot_l = _pcbnew_std_layer_name(pcbnew, board, item.BottomLayer())
        ref_layer = item.TopLayer() if cu_layers else pcbnew.F_Cu
        dia = int(item.GetWidth(ref_layer))
        drill = int(item.GetDrillValue())
        return {
            "kind": "via",
            "id": uid,
            "net": net,
            "pos": [int(pos.x), int(pos.y)],
            "diameter": dia,
            "drill": drill,
            "layer_span": _norm_via_span([top_l, bot_l], cu_order),
            "via_type": _pcbnew_via_type_name(pcbnew, item),
            "locked": locked,
        }
    return None


def _norm_provenance_item(raw, *, copper_order=None, lock_field="locked"):
    """Normalize a raw track or via provenance dict with exact integer nanometre fields."""
    if not isinstance(raw, dict):
        return None
    kind = raw.get("kind")
    uid = str(raw.get("id") or "")
    net = _norm_net(raw.get("net") or "")
    locked = bool(raw.get(lock_field, raw.get("locked", False)))
    if kind == "track":
        sx, sy = int(raw["start"][0]), int(raw["start"][1])
        ex, ey = int(raw["end"][0]), int(raw["end"][1])
        if (sx, sy) > (ex, ey):
            sx, sy, ex, ey = ex, ey, sx, sy
        return {
            "kind": "track",
            "id": uid,
            "net": net,
            "layer": str(raw.get("layer") or ""),
            "start": [sx, sy],
            "end": [ex, ey],
            "width": int(raw["width"]),
            "locked": locked,
        }
    if kind == "via":
        px, py = int(raw["pos"][0]), int(raw["pos"][1])
        dia = None if raw.get("diameter") is None else int(raw["diameter"])
        drill = None if raw.get("drill") is None else int(raw["drill"])
        span = _norm_via_span(raw.get("layer_span") or raw.get("layers") or (), copper_order)
        via_type = str(raw.get("via_type") or "through")
        return {
            "kind": "via",
            "id": uid,
            "net": net,
            "pos": [px, py],
            "diameter": dia,
            "drill": drill,
            "layer_span": span,
            "via_type": via_type,
            "locked": locked,
        }
    return None


def _prov_sort_key(it):
    if it["kind"] == "track":
        return (0, it["id"], it["net"], it["layer"], it["start"][0], it["start"][1],
                it["end"][0], it["end"][1], it["width"])
    return (1, it["id"], it["net"], it["pos"][0], it["pos"][1],
            it["diameter"] or 0, it["drill"] or 0, tuple(it["layer_span"]), it["via_type"])


def read_provenance_snapshot_from_file(board_path):
    """Read board identity and copper provenance records from a .kicad_pcb file without modifying it."""
    if not board_path or not os.path.isfile(board_path):
        raise FileNotFoundError("board file not found: %s" % board_path)
    board_sha = _sha256_file(board_path)
    with open(board_path, encoding="utf-8") as f:
        text = f.read()
    ns = rt._noswig()
    board = ns.parse_board(text, board_path)
    cu_order = list(board["copper_canonical"])

    def _node_uuid(node):
        u = node.find("uuid") or node.find("tstamp")
        return u.atom(1) if u is not None else ""

    fp_ids = [_node_uuid(fp["node"]) for fp in board["footprints"]]
    pad_ids = [p.get("uuid") or "" for p in board["pads"]]
    edge_ids = []
    for child in board["root"].items[1:]:
        if not child.is_list or not (child.head or "").startswith("gr_"):
            continue
        ln = child.find("layer")
        if ln is not None and ln.atom(1) == "Edge.Cuts":
            uid = _node_uuid(child)
            if uid:
                edge_ids.append(uid)

    identity = compute_board_identity(os.path.basename(board_path), fp_ids, pad_ids, edge_ids)

    copper_items = []
    for tr in board["tracks"]:
        if tr["kind"] != "segment":
            continue
        rec = _norm_provenance_item({
            "kind": "track",
            "id": _node_uuid(tr["node"]),
            "net": tr["net"],
            "layer": tr["layer"],
            "start": list(tr["start_nm"]),
            "end": list(tr["end_nm"]),
            "width": tr["width_nm"],
            "locked": tr["locked"],
        }, copper_order=cu_order)
        if rec is not None:
            copper_items.append(rec)

    for v in board["vias"]:
        rec = _norm_provenance_item({
            "kind": "via",
            "id": _node_uuid(v["node"]),
            "net": v["net"],
            "pos": list(v["pos_nm"]),
            "diameter": v["size_nm"],
            "drill": v["drill_nm"],
            "layer_span": v["layers"],
            "via_type": _norm_via_type_from_node(v["node"]),
            "locked": v["locked"],
        }, copper_order=cu_order)
        if rec is not None:
            copper_items.append(rec)

    copper_items.sort(key=_prov_sort_key)
    return {
        "board_identity": identity,
        "copper_items": copper_items,
        "board_sha256": board_sha,
        "source": "kicad_pcb_file",
    }


def read_provenance_snapshot_from_pcbnew(board, *, board_name=""):
    """Read board identity and copper provenance records from an in-memory pcbnew.BOARD (read-only)."""
    pcbnew = rt._pcbnew()
    cu_layers = list(board.GetEnabledLayers().CuStack())
    cu_order = [_pcbnew_std_layer_name(pcbnew, board, l) for l in cu_layers]

    fp_ids = []
    pad_ids = []
    for fp in board.GetFootprints():
        fp_ids.append(str(fp.m_Uuid.AsString() or ""))
        for pad in fp.Pads():
            pad_ids.append(str(pad.m_Uuid.AsString() or ""))

    edge_ids = []
    for item in board.GetDrawings():
        if item.GetLayer() == pcbnew.Edge_Cuts:
            uid = str(item.m_Uuid.AsString() or "")
            if uid:
                edge_ids.append(uid)

    name = board_name or os.path.basename(str(board.GetFileName() or ""))
    identity = compute_board_identity(name, fp_ids, pad_ids, edge_ids)

    copper_items = []
    for item in board.GetTracks():
        rec = _provenance_item_from_pcbnew(pcbnew, board, item, cu_layers, cu_order)
        if rec is not None:
            copper_items.append(rec)
    copper_items.sort(key=_prov_sort_key)
    return {
        "board_identity": identity,
        "copper_items": copper_items,
        "source": "kicad_pcbnew",
    }


def read_provenance_snapshot_from_live(live):
    """Read a read-only provenance snapshot from a LiveBoard IPC adapter."""
    snap = live.provenance_snapshot()
    items = []
    for raw in (snap.get("copper_items") or ()):
        rec = _norm_provenance_item(raw)
        if rec is not None:
            items.append(rec)
    items.sort(key=_prov_sort_key)
    return {
        "board_identity": copy.deepcopy(snap.get("board_identity")),
        "copper_items": items,
        "source": str(snap.get("source") or "kicad_ipc_live"),
    }


def build_job_provenance_record(
    board_identity,
    created_items,
    *,
    action="",
    board_revision_before="",
    board_fingerprint_before="",
    commit_message="",
    expected_added_count=None,
    removed_items=(),
    id_source="kicad_ipc_create_items",
    ids_complete=None,
):
    """Build a deterministic, read-only job provenance record scoped to board identity and job."""
    added = []
    seen_ids = set()
    all_have_unique_ids = True
    for raw in (created_items or ()):
        rec = _norm_provenance_item(raw, lock_field="locked")
        if rec is None:
            continue
        locked_at_apply = rec.pop("locked")
        rec["locked_at_apply"] = locked_at_apply
        if not rec["id"] or rec["id"] in seen_ids:
            all_have_unique_ids = False
        else:
            seen_ids.add(rec["id"])
        added.append(rec)
    added.sort(key=_prov_sort_key)

    expected = len(added) if expected_added_count is None else int(expected_added_count)
    complete = (len(added) == expected) and all_have_unique_ids
    if ids_complete is not None:
        complete = bool(ids_complete) and complete

    norm_removed = []
    for raw in (removed_items or ()):
        it = _norm_copper_item(raw)
        if it is not None:
            norm_removed.append(it)

    identity_copy = copy.deepcopy(board_identity) if isinstance(board_identity, dict) else None
    anchor_digest = (identity_copy or {}).get("anchor_digest") or ""
    job_seed = json.dumps(
        {
            "anchor_digest": anchor_digest,
            "action": str(action or ""),
            "board_revision_before": str(board_revision_before or ""),
            "board_fingerprint_before": str(board_fingerprint_before or ""),
            "added_items": added,
        },
        sort_keys=True,
        separators=(",", ":"),
    ).encode("utf-8")
    job_id = hashlib.sha256(job_seed).hexdigest()[:16]

    return {
        "schema_version": PROVENANCE_SCHEMA_VERSION,
        "kind": PROVENANCE_KIND,
        "read_only": True,
        "grants_removal_right": False,
        "board_identity": identity_copy,
        "job": {
            "job_id": job_id,
            "action": str(action or ""),
            "board_revision_before": str(board_revision_before or ""),
            "board_fingerprint_before": str(board_fingerprint_before or ""),
            "commit_message": str(commit_message or ""),
            "expected_added_count": expected,
            "recorded_added_count": len(added),
            "removed_count": len(norm_removed),
            "ids_complete": bool(complete),
            "id_source": str(id_source or ""),
        },
        "added_items": added,
        "removed_items": norm_removed,
        "limits": list(_PROVENANCE_LIMITS),
    }


def save_job_provenance_record(record, path):
    """Write a job provenance record to a sidecar JSON file (never into .kicad_pcb)."""
    parent = os.path.dirname(os.path.abspath(path))
    if parent:
        os.makedirs(parent, exist_ok=True)
    with open(path, "w", encoding="utf-8") as f:
        json.dump(record, f, indent=2, sort_keys=True)
        f.write("\n")
    return path


def load_job_provenance_record(path):
    """Load a job provenance record JSON file, or return None if the file does not exist."""
    if not path or not os.path.isfile(path):
        return None
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def _exact_item_differences(recorded, current):
    """Return sorted names of exact attributes that differ between a recorded and current item."""
    diffs = []
    if recorded["kind"] != current["kind"]:
        return ["kind"]
    if _norm_net(recorded["net"]) != _norm_net(current["net"]):
        diffs.append("net")
    if recorded["kind"] == "track":
        if recorded["layer"] != current["layer"]:
            diffs.append("layer")
        if list(recorded["start"]) != list(current["start"]) or list(recorded["end"]) != list(current["end"]):
            diffs.append("endpoints")
        if int(recorded["width"]) != int(current["width"]):
            diffs.append("width")
    else:
        if list(recorded["pos"]) != list(current["pos"]):
            diffs.append("pos")
        if recorded["diameter"] != current["diameter"]:
            diffs.append("diameter")
        if recorded["drill"] != current["drill"]:
            diffs.append("drill")
        if list(recorded["layer_span"]) != list(current["layer_span"]):
            diffs.append("layer_span")
        if recorded["via_type"] != current["via_type"]:
            diffs.append("via_type")
    return diffs


def _track_collinear_overlap_match(recorded, candidate):
    """True when `candidate` on the same net and layer overlaps `recorded` collinearly.

    Used only to detect recreated tracks, split tracks with new UUIDs, or session-imported copper
    after the recorded UUID disappears. Never promotes any item to `unchanged`.
    """
    if candidate["kind"] != "track":
        return False
    if _norm_net(recorded["net"]) != _norm_net(candidate["net"]) or recorded["layer"] != candidate["layer"]:
        return False
    ax, ay = recorded["start"]
    bx, by = recorded["end"]
    cx, cy = candidate["start"]
    dx2, dy2 = candidate["end"]
    tol = _tol(max(abs(ax), abs(ay), abs(bx), abs(by), abs(cx), abs(cy), abs(dx2), abs(dy2)))
    vx, vy = bx - ax, by - ay
    seg_len = math.hypot(vx, vy)
    if seg_len == 0.0:
        return _near((ax, ay), (cx, cy)) and _near((ax, ay), (dx2, dy2))
    ux, uy = vx / seg_len, vy / seg_len
    perp_c = abs((cx - ax) * uy - (cy - ay) * ux)
    perp_d = abs((dx2 - ax) * uy - (dy2 - ay) * ux)
    if perp_c > tol or perp_d > tol:
        return False
    tc = (cx - ax) * ux + (cy - ay) * uy
    td = (dx2 - ax) * ux + (dy2 - ay) * uy
    lo = max(0.0, min(tc, td))
    hi = min(seg_len, max(tc, td))
    return (hi - lo) > tol


def _via_same_place_match(recorded, candidate):
    """True when `candidate` is a via on the same net at the same position within DSN rounding."""
    if candidate["kind"] != "via":
        return False
    if _norm_net(recorded["net"]) != _norm_net(candidate["net"]):
        return False
    return _near(recorded["pos"], candidate["pos"])


def _different_uuid_candidates(recorded, current_items):
    """Find copper items with a different UUID that match or overlap `recorded` in geometry."""
    matches = []
    for cur in current_items:
        if cur["id"] and cur["id"] == recorded["id"]:
            continue
        if recorded["kind"] == "track" and _track_collinear_overlap_match(recorded, cur):
            matches.append(cur)
        elif recorded["kind"] == "via" and _via_same_place_match(recorded, cur):
            matches.append(cur)
    return matches


def _make_reload_entry(bucket, *, recorded, current, reason, differences=(), candidates=()):
    is_unchanged_unlocked = (bucket == "unchanged")
    return {
        "bucket": bucket,
        "kind": (recorded or current)["kind"],
        "id": (recorded or current)["id"],
        "net": (recorded or current)["net"],
        "locked": bool(current["locked"]) if current is not None else None,
        "protected": not is_unchanged_unlocked,
        "eligible_unchanged_unlocked": is_unchanged_unlocked,
        "reason": reason,
        "differences": list(differences),
        "recorded": copy.deepcopy(recorded) if recorded is not None else None,
        "current": copy.deepcopy(current) if current is not None else None,
        "different_uuid_candidates": [
            {"id": c["id"], "kind": c["kind"], "net": c["net"], "locked": bool(c["locked"])}
            for c in candidates
        ],
    }


def _valid_provenance_record(record):
    return (
        isinstance(record, dict)
        and record.get("schema_version") == PROVENANCE_SCHEMA_VERSION
        and record.get("kind") == PROVENANCE_KIND
        and isinstance(record.get("board_identity"), dict)
        and isinstance(record.get("added_items"), list)
        and isinstance(record.get("job"), dict)
    )


def identify_previous_job_copper(provenance_record, current_snapshot, *, session_imported=False):
    """Identify copper from a previous job after a board reload (read-only report).

    Matches each recorded addition by board identity, KiCad item UUID, net, exact integer nm
    geometry, layer span, and dimensions. Checks the current lock state separately.
    Classifies items into `unchanged`, `changed`, `locked`, `absent`, and `uncertain`.
    Protects all uncertain, changed, locked, and absent items. Never matches by shape alone.
    Grants no right to remove or modify copper.
    """
    cur_identity = (current_snapshot or {}).get("board_identity")
    cur_items = []
    for raw in ((current_snapshot or {}).get("copper_items") or ()):
        norm = _norm_provenance_item(raw)
        if norm is not None:
            cur_items.append(norm)
    cur_items.sort(key=_prov_sort_key)

    buckets = {name: [] for name in PROVENANCE_BUCKETS}
    notes = list(_PROVENANCE_LIMITS)

    def _finish(status, *, provenance_available, board_match, job_id="", rec_identity=None, tracked_count=0,
                untracked_ids=()):
        protected_count = sum(len(buckets[b]) for b in ("changed", "locked", "absent", "uncertain"))
        return {
            "schema_version": PROVENANCE_SCHEMA_VERSION,
            "kind": RELOAD_REPORT_KIND,
            "read_only": True,
            "grants_removal_right": False,
            "status": status,
            "provenance_available": bool(provenance_available),
            "board_match": bool(board_match),
            "job_id": str(job_id or ""),
            "board_identity_recorded": copy.deepcopy(rec_identity) if isinstance(rec_identity, dict) else None,
            "board_identity_current": copy.deepcopy(cur_identity) if isinstance(cur_identity, dict) else None,
            "buckets": buckets,
            "counts": {
                "tracked": int(tracked_count),
                "unchanged": len(buckets["unchanged"]),
                "changed": len(buckets["changed"]),
                "locked": len(buckets["locked"]),
                "absent": len(buckets["absent"]),
                "uncertain": len(buckets["uncertain"]),
                "protected": int(protected_count),
                "untracked_board_copper": len(untracked_ids),
            },
            "untracked_board_copper_ids": sorted(untracked_ids),
            "notes": notes,
        }

    # 1. Missing or invalid provenance record: protect all current board copper as uncertain.
    if provenance_record is None:
        for cur in cur_items:
            buckets["uncertain"].append(_make_reload_entry(
                "uncertain",
                recorded=None,
                current=cur,
                reason="provenance record is missing; copper origin is unknown",
            ))
        notes.append("No provenance record was supplied. All board copper stays protected as uncertain.")
        return _finish("record_missing", provenance_available=False, board_match=False)

    if not _valid_provenance_record(provenance_record):
        for cur in cur_items:
            buckets["uncertain"].append(_make_reload_entry(
                "uncertain",
                recorded=None,
                current=cur,
                reason="provenance record is invalid; copper origin is unknown",
            ))
        notes.append("The provenance record is not valid. All board copper stays protected as uncertain.")
        return _finish("record_invalid", provenance_available=False, board_match=False)

    rec_identity = provenance_record["board_identity"]
    job_id = provenance_record["job"].get("job_id", "")
    tracked = []
    for raw in provenance_record["added_items"]:
        norm = _norm_provenance_item(raw, lock_field="locked_at_apply")
        if norm is not None:
            tracked.append(norm)
    tracked.sort(key=_prov_sort_key)

    # 2. Board identity stability check (Kill criterion: no persisted anchors -> uncertain).
    rec_stable = bool(rec_identity.get("stable")) and int(rec_identity.get("anchor_count", 0)) > 0
    cur_stable = (
        isinstance(cur_identity, dict)
        and bool(cur_identity.get("stable"))
        and int(cur_identity.get("anchor_count", 0)) > 0
    )
    if not rec_stable or not cur_stable:
        for rec in tracked:
            buckets["uncertain"].append(_make_reload_entry(
                "uncertain",
                recorded=rec,
                current=None,
                reason="board lacks stable persisted identity anchors across reload",
            ))
        notes.append("Board identity cannot be confirmed across reload because persisted anchor UUIDs are absent.")
        return _finish(
            "board_identity_unavailable",
            provenance_available=True,
            board_match=False,
            job_id=job_id,
            rec_identity=rec_identity,
            tracked_count=len(tracked),
            untracked_ids=[c["id"] for c in cur_items if c["id"]],
        )

    # 3. Board identity match check (record from another board -> reject all as uncertain).
    if rec_identity.get("anchor_digest") != cur_identity.get("anchor_digest"):
        for rec in tracked:
            buckets["uncertain"].append(_make_reload_entry(
                "uncertain",
                recorded=rec,
                current=None,
                reason="provenance record belongs to another board (board identity mismatch)",
            ))
        notes.append("Board identity mismatch: the provenance record belongs to a different board.")
        return _finish(
            "board_identity_mismatch",
            provenance_available=True,
            board_match=False,
            job_id=job_id,
            rec_identity=rec_identity,
            tracked_count=len(tracked),
            untracked_ids=[c["id"] for c in cur_items if c["id"]],
        )

    # 4. Index reloaded copper strictly by KiCad item UUID.
    by_id = defaultdict(list)
    for cur in cur_items:
        if cur["id"]:
            by_id[cur["id"]].append(cur)
    rec_id_counts = Counter(r["id"] for r in tracked if r["id"])
    matched_ids = set()

    for rec in tracked:
        uid = rec["id"]
        if not uid:
            buckets["uncertain"].append(_make_reload_entry(
                "uncertain",
                recorded=rec,
                current=None,
                reason="item UUID was not supplied at Apply time",
            ))
            continue
        if rec_id_counts[uid] > 1:
            buckets["uncertain"].append(_make_reload_entry(
                "uncertain",
                recorded=rec,
                current=None,
                reason="duplicate item UUID in provenance record",
            ))
            continue

        cur_matches = by_id.get(uid, [])
        if len(cur_matches) > 1:
            buckets["uncertain"].append(_make_reload_entry(
                "uncertain",
                recorded=rec,
                current=None,
                reason="duplicate item UUID on reloaded board",
            ))
            continue

        if len(cur_matches) == 1:
            cur = cur_matches[0]
            matched_ids.add(uid)
            diffs = _exact_item_differences(rec, cur)
            if session_imported:
                buckets["uncertain"].append(_make_reload_entry(
                    "uncertain",
                    recorded=rec,
                    current=cur,
                    reason="session import invalidates item provenance; shape alone proves nothing",
                    differences=diffs,
                ))
            elif cur["locked"]:
                reason = (
                    "item is locked on the reloaded board"
                    if not diffs
                    else "item is locked and also changed (%s)" % ", ".join(diffs)
                )
                buckets["locked"].append(_make_reload_entry(
                    "locked",
                    recorded=rec,
                    current=cur,
                    reason=reason,
                    differences=diffs,
                ))
            elif diffs:
                buckets["changed"].append(_make_reload_entry(
                    "changed",
                    recorded=rec,
                    current=cur,
                    reason="item changed after Apply (%s)" % ", ".join(diffs),
                    differences=diffs,
                ))
            else:
                buckets["unchanged"].append(_make_reload_entry(
                    "unchanged",
                    recorded=rec,
                    current=cur,
                    reason="exact match on ID, net, geometry, layer span, and dimensions (unlocked)",
                ))
            continue

        # UUID is not present on the reloaded board.
        # Check for same-geometry or collinearly overlapping copper under a different UUID.
        diff_uuid_cands = _different_uuid_candidates(rec, cur_items)
        if session_imported or diff_uuid_cands:
            reason = (
                "item UUID is absent after session import; shape alone proves nothing"
                if session_imported
                else "item UUID is absent, but overlapping or identical copper exists under a different UUID; shape alone proves nothing"
            )
            buckets["uncertain"].append(_make_reload_entry(
                "uncertain",
                recorded=rec,
                current=None,
                reason=reason,
                candidates=diff_uuid_cands,
            ))
        else:
            buckets["absent"].append(_make_reload_entry(
                "absent",
                recorded=rec,
                current=None,
                reason="item UUID is absent from the reloaded board",
            ))

    untracked_ids = [c["id"] for c in cur_items if c["id"] and c["id"] not in matched_ids]
    status = "session_imported" if session_imported else "ok"
    return _finish(
        status,
        provenance_available=True,
        board_match=True,
        job_id=job_id,
        rec_identity=rec_identity,
        tracked_count=len(tracked),
        untracked_ids=untracked_ids,
    )


def _resolve_provenance_record(provenance_record_or_path):
    """Accept a provenance dict, a JSON file path, or None. Returns (record_or_None, invalid_flag)."""
    if provenance_record_or_path is None:
        return None, False
    if isinstance(provenance_record_or_path, dict):
        return provenance_record_or_path, False
    path = str(provenance_record_or_path)
    if not os.path.isfile(path):
        return None, False
    try:
        loaded = load_job_provenance_record(path)
    except (OSError, ValueError):
        return {"invalid": True}, True
    return loaded, False


def identify_previous_job_copper_on_file(provenance_record_or_path, board_path, *, session_imported=False):
    """Read `board_path` in read-only mode and identify copper from a previous job."""
    record, _ = _resolve_provenance_record(provenance_record_or_path)
    snapshot = read_provenance_snapshot_from_file(board_path)
    report = identify_previous_job_copper(record, snapshot, session_imported=session_imported)
    report["board_sha256"] = snapshot["board_sha256"]
    return report


def identify_previous_job_copper_on_live(provenance_record_or_path, live, *, session_imported=False):
    """Read an open KiCad board through LiveBoard and identify copper from a previous job."""
    record, _ = _resolve_provenance_record(provenance_record_or_path)
    snapshot = read_provenance_snapshot_from_live(live)
    return identify_previous_job_copper(record, snapshot, session_imported=session_imported)


def format_reload_provenance_report(report):
    """Format a read-only reload provenance report in plain ASD-STE100 text."""
    c = report["counts"]
    lines = [
        "Previous-job copper check (read-only; grants no right to remove copper)",
        "Status: %s | Board match: %s | Job: %s"
        % (report["status"], "yes" if report["board_match"] else "no", report["job_id"] or "none"),
        "Tracked: %d | Unchanged (unlocked): %d | Changed: %d | Locked: %d | Absent: %d | Uncertain: %d | Untracked board copper: %d"
        % (c["tracked"], c["unchanged"], c["changed"], c["locked"], c["absent"], c["uncertain"], c["untracked_board_copper"]),
    ]
    for bucket_name in PROVENANCE_BUCKETS:
        entries = report["buckets"][bucket_name]
        if not entries:
            continue
        lines.append("%s (%d):" % (bucket_name.capitalize(), len(entries)))
        for e in entries:
            lines.append("  [%s] %s %s (%s): %s" % (
                bucket_name.upper(), e["kind"], e["id"] or "<no-id>", e["net"], e["reason"]
            ))
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# Multi-Candidate Route-Preview Comparison (Plan item 92)
# ---------------------------------------------------------------------------

CANDIDATE_COLUMNS = ("Candidate", "New DRC", "Opens", "Vias", "Length (mm)", "Ready")


class MultiCandidatePreviewController:
    """Compare multiple route candidates side-by-side before applying one in a single undo step."""

    def __init__(self, candidates):
        if not candidates:
            raise ValueError("MultiCandidatePreviewController requires at least one candidate")
        self.candidates = []
        for idx, entry in enumerate(candidates):
            if isinstance(entry, dict):
                label = str(entry.get("label") or ("Candidate %d" % (idx + 1)))
                ctrl = entry["controller"]
            else:
                label = "Candidate %d" % (idx + 1)
                ctrl = entry
            self.candidates.append({"label": label, "controller": ctrl})
        self.active_index = 0
        self.status = "open"
        self.apply_result = None

    @property
    def active_label(self):
        return self.candidates[self.active_index]["label"]

    @property
    def active_controller(self):
        return self.candidates[self.active_index]["controller"]

    @property
    def preview(self):
        return self.active_controller.preview

    @property
    def action(self):
        return self.active_controller.action

    @property
    def action_label(self):
        return "%s [%s]" % (self.active_controller.action_label, self.active_label)

    @property
    def candidate_labels(self):
        return [c["label"] for c in self.candidates]

    def _candidate_metrics(self, entry):
        prev = entry["controller"].preview
        cu = prev["copper"]["totals"]
        conn = prev["connectivity"]
        drc = prev["drc"]["counts"]
        ready = entry["controller"].check_apply_readiness(recheck_live=False)["can_apply"]
        new_drc = drc["new"]
        return {
            "label": entry["label"],
            "new_drc": None if new_drc is None else int(new_drc),
            "opens_after": int(conn["opens_after"]),
            "vias_after": int(cu["after_vias"]),
            "track_mm_after": float(cu["after_track_mm"]),
            "can_apply_static": bool(ready),
        }

    def ranked_candidates(self):
        """Return candidate indices sorted deterministically: fewest new DRC, opens, vias, length."""
        scored = []
        for idx, entry in enumerate(self.candidates):
            m = self._candidate_metrics(entry)
            drc_rank = (1, 0) if m["new_drc"] is None else (0, m["new_drc"])
            key = (drc_rank, m["opens_after"], m["vias_after"], round(m["track_mm_after"], 3), m["label"], idx)
            scored.append((key, idx, m))
        scored.sort(key=lambda item: item[0])
        return [{"index": idx, **m} for _, idx, m in scored]

    def comparison_rows(self):
        rows = []
        for idx, entry in enumerate(self.candidates):
            m = self._candidate_metrics(entry)
            marker = "* " if idx == self.active_index else ""
            rows.append((
                marker + m["label"],
                "unknown" if m["new_drc"] is None else str(m["new_drc"]),
                str(m["opens_after"]),
                str(m["vias_after"]),
                "%.2f" % m["track_mm_after"],
                "yes" if m["can_apply_static"] else "blocked",
            ))
        return rows

    def select_candidate(self, index_or_label):
        if isinstance(index_or_label, str):
            matches = [i for i, c in enumerate(self.candidates) if c["label"] == index_or_label]
            if not matches:
                raise KeyError("unknown candidate %r" % (index_or_label,))
            idx = matches[0]
        else:
            idx = int(index_or_label)
            if idx < 0 or idx >= len(self.candidates):
                raise IndexError("candidate index %d out of range" % idx)
        self.active_index = idx
        base = self._candidate_metrics(self.candidates[0])
        cur = self._candidate_metrics(self.candidates[idx])
        drc_delta = (None if (cur["new_drc"] is None or base["new_drc"] is None)
                     else cur["new_drc"] - base["new_drc"])
        return {
            "index": idx,
            "label": cur["label"],
            "metrics": cur,
            "delta_vs_first": {
                "new_drc": drc_delta,
                "opens_after": cur["opens_after"] - base["opens_after"],
                "vias_after": cur["vias_after"] - base["vias_after"],
                "track_mm_after": round(cur["track_mm_after"] - base["track_mm_after"], 3),
            },
        }

    def set_drc_display_filter(self, *, show_warnings=None, show_existing=None):
        return self.active_controller.set_drc_display_filter(
            show_warnings=show_warnings, show_existing=show_existing
        )

    def visible_drc_findings(self, kind):
        return self.active_controller.visible_drc_findings(kind)

    def select_net(self, net_name):
        return self.active_controller.select_net(net_name)

    def select_pad_group(self, index):
        return self.active_controller.select_pad_group(index)

    def select_drc_finding(self, kind, index):
        return self.active_controller.select_drc_finding(kind, index)

    def canvas_scene(self):
        return self.active_controller.canvas_scene()

    def render_svg(self, width=800, height=600):
        return self.active_controller.render_svg(width=width, height=height)

    def set_viewport(self, *, zoom=None, pan_mm=None):
        return self.active_controller.set_viewport(zoom=zoom, pan_mm=pan_mm)

    def reset_viewport(self):
        return self.active_controller.reset_viewport()

    def focus_selected_in_kicad(self):
        return self.active_controller.focus_selected_in_kicad()

    def check_apply_readiness(self, *, recheck_live=True):
        return self.active_controller.check_apply_readiness(recheck_live=recheck_live)

    def format_summary(self, *, recheck_live=False):
        ranked = self.ranked_candidates()
        header = (
            "Candidate %d/%d: %s (best ranked: %s)"
            % (self.active_index + 1, len(self.candidates), self.active_label, ranked[0]["label"])
        )
        return header + "\n" + self.active_controller.format_summary(recheck_live=recheck_live)

    def apply(self):
        res = self.active_controller.apply()
        if res.get("applied"):
            self.status = "applied"
            self.apply_result = dict(res, candidate=self.active_label)
            for idx, entry in enumerate(self.candidates):
                if idx != self.active_index:
                    entry["controller"].discard()
            return dict(self.apply_result)
        return res

    def discard(self):
        for entry in self.candidates:
            entry["controller"].discard()
        self.status = "discarded"
        return {"discarded": True, "status": self.status}


# ---------------------------------------------------------------------------
# Item 58 Differential-Pair Inspector + Item 60 Skew Tuner Preview (Item 92)
# ---------------------------------------------------------------------------

PAIR_FINDING_COLUMNS = ("Check", "Status", "Where (mm)", "Detail")
TUNE_CANDIDATE_COLUMNS = ("Candidate", "Legal", "Selected", "Residual Skew (ps)", "Area (mm^2)", "Notes")


def infer_pair_name_from_nets(nets):
    """Infer a declared differential pair base name from selected net names, or None."""
    cleaned = sorted({str(n).strip() for n in (nets or ()) if str(n).strip()})
    if not cleaned:
        return None
    suffix_pairs = (
        ("_P", "_N"),
        ("_DP", "_DM"),
        ("+", "-"),
        ("_POS", "_NEG"),
        ("P", "N"),
    )
    for pos_s, neg_s in suffix_pairs:
        pos_bases = {n[:-len(pos_s)] for n in cleaned if n.endswith(pos_s) and len(n) > len(pos_s)}
        neg_bases = {n[:-len(neg_s)] for n in cleaned if n.endswith(neg_s) and len(n) > len(neg_s)}
        shared = sorted(pos_bases & neg_bases)
        if shared:
            return shared[0]
    if len(cleaned) == 1:
        for suf in ("_P", "_N", "_DP", "_DM", "+", "-", "_POS", "_NEG"):
            if cleaned[0].endswith(suf) and len(cleaned[0]) > len(suf):
                return cleaned[0][:-len(suf)]
    return None


class DiffPairTunePreviewController:
    """Headless preview controller combining Item 58 pair inspection and Item 60 skew tuning
    before Apply, Discard, and single-step Undo."""

    def __init__(
        self,
        pair_name,
        inspect_report,
        tune_report,
        reviewed_changes,
        *,
        live,
        initial_state,
        original_path=None,
        workdir=None,
        new_drc_findings=(),
    ):
        self.pair_name = str(pair_name)
        self.inspect_report = copy.deepcopy(inspect_report or {})
        self.tune_report = copy.deepcopy(tune_report or {})
        self.reviewed_changes = copy.deepcopy(reviewed_changes or {"add": [], "remove": [], "skipped": []})
        self.live = live
        self.initial_state = copy.deepcopy(initial_state)
        self.original_path = original_path
        self.workdir = workdir
        self.new_drc_findings = None if new_drc_findings is None else list(new_drc_findings)
        self.status = "open"
        self.selected_finding_index = None
        self.selected_finding = None
        self.apply_result = None
        self.last_block_reasons = []
        self._findings = self._collect_findings()

    def _collect_findings(self):
        findings = []
        insp = self.inspect_report
        checks = insp.get("checks") or {}
        if isinstance(checks, dict):
            for name in sorted(checks):
                ck = checks[name] or {}
                findings.append({
                    "check": str(name),
                    "status": str(ck.get("status", "unknown")),
                    "location_mm": ck.get("location_mm"),
                    "layer": ck.get("layer"),
                    "detail": str(ck.get("summary") or ck.get("unavailable_reason") or ""),
                })
        peak = insp.get("peak_mismatch") or insp.get("peak_local_mismatch")
        if isinstance(peak, dict) and (peak.get("x_mm") is not None or peak.get("location_mm")):
            loc = peak.get("location_mm") or {"x_mm": peak.get("x_mm", 0.0), "y_mm": peak.get("y_mm", 0.0)}
            findings.append({
                "check": "peak_local_mismatch",
                "status": "info",
                "location_mm": loc,
                "layer": peak.get("layer"),
                "detail": "signed mismatch %.3f mm (%.2f ps)" % (
                    float(peak.get("mismatch_mm", 0.0)),
                    float(peak.get("mismatch_ps", 0.0)),
                ),
            })
        for run in (insp.get("geometry", {}).get("uncoupled_runs") or insp.get("uncoupled_runs") or ()):
            loc = run.get("location_mm") or (
                {"x_mm": run["x_mm"], "y_mm": run["y_mm"]} if "x_mm" in run and "y_mm" in run else None
            )
            findings.append({
                "check": "uncoupled_run",
                "status": "warn",
                "location_mm": loc,
                "layer": run.get("layer"),
                "detail": "leg %s uncoupled %.3f mm" % (run.get("leg", "?"), float(run.get("length_mm", 0.0))),
            })
        return findings

    def finding_rows(self):
        rows = []
        for f in self._findings:
            loc = f.get("location_mm")
            where = "(%.3f, %.3f)" % (float(loc["x_mm"]), float(loc["y_mm"])) if isinstance(loc, dict) else "-"
            rows.append((f["check"], f["status"], where, f["detail"]))
        return rows

    def select_finding(self, index):
        if index < 0 or index >= len(self._findings):
            raise IndexError("pair finding index %d out of range" % index)
        self.selected_finding_index = index
        f = dict(self._findings[index])
        self.selected_finding = f
        loc = f.get("location_mm")
        if isinstance(loc, dict) and self.live is not None and callable(getattr(self.live, "pan_and_zoom", None)):
            x_mm, y_mm = float(loc["x_mm"]), float(loc["y_mm"])
            self.live.pan_and_zoom({
                "layer": f.get("layer"),
                "center_mm": {"x_mm": x_mm, "y_mm": y_mm},
                "zoom_bbox_mm": {
                    "x_min_mm": x_mm - 3.0,
                    "y_min_mm": y_mm - 3.0,
                    "x_max_mm": x_mm + 3.0,
                    "y_max_mm": y_mm + 3.0,
                },
            })
        return f

    def candidate_rows(self):
        selected = str(self.tune_report.get("selected_kind") or self.tune_report.get("selected_candidate") or self.tune_report.get("selected") or "")
        rows = []
        for cand in (self.tune_report.get("candidates") or ()):
            kind = str(cand.get("kind") or cand.get("name") or "unknown")
            legal = "yes" if cand.get("legal", cand.get("ok", True)) else "no"
            is_sel = "yes" if (cand.get("selected") or (selected and kind == selected)) else "no"
            skew_ps = cand.get("metrics", {}).get("end_to_end_delay_skew_ps",
                                                  cand.get("residual_skew_ps", cand.get("after_skew_ps")))
            skew_str = ("%.2f" % float(skew_ps)) if skew_ps is not None else "-"
            area = cand.get("geometry", {}).get("excursion_area_mm2",
                                                cand.get("excursion_area_mm2", cand.get("area_mm2")))
            area_str = ("%.3f" % float(area)) if area is not None else "0.000"
            note = str(cand.get("note") or cand.get("reason") or "")
            rows.append((kind, legal, is_sel, skew_str, area_str, note))
        return rows

    def format_summary(self):
        insp = self.inspect_report
        tune = self.tune_report
        skew_mm = insp.get("geometry", {}).get("end_to_end_length_mismatch_mm",
                                               insp.get("signed_mismatch_mm", insp.get("skew_mm")))
        delay = insp.get("delay", {})
        skew_ps = delay.get("end_to_end_delay_skew_ps", insp.get("delay_skew_ps", insp.get("skew_ps")))
        cal = delay.get("calibration_status", insp.get("delay_calibration_status", "estimated"))
        selected = tune.get("selected_kind") or tune.get("selected_candidate") or tune.get("selected") or "NoChange"
        added = len(self.reviewed_changes.get("add") or ())
        removed = len(self.reviewed_changes.get("remove") or ())
        lines = [
            "Differential Pair Inspector & Skew Tuner Preview: %s" % self.pair_name,
            "Inspector (Item 58): signed skew = %s mm / %s ps (%s) | findings = %d"
            % (
                ("%.3f" % float(skew_mm)) if skew_mm is not None else "n/a",
                ("%.2f" % float(skew_ps)) if skew_ps is not None else "n/a",
                cal,
                len(self._findings),
            ),
            "Tuner (Item 60): selected = %s | copper diff = +%d / -%d segments | new DRC = %s"
            % (selected, added, removed,
               "unknown" if self.new_drc_findings is None else str(len(self.new_drc_findings))),
        ]
        return "\n".join(lines)

    def check_apply_readiness(self, *, recheck_live=True):
        reasons = []
        stale = False
        if self.status != "open":
            reasons.append("pair tuning preview is already %s" % self.status)
        if not self.tune_report.get("ok", True):
            reasons.append("skew tuner failed: %s" % (self.tune_report.get("error") or "no legal candidate"))
        if self.new_drc_findings is None:
            reasons.append("KiCad DRC evidence for pair tuning is incomplete or unknown")
        elif self.new_drc_findings:
            reasons.append("tuning introduces %d new DRC violation(s)" % len(self.new_drc_findings))
        if recheck_live and self.status == "open" and self.live is not None and self.initial_state is not None:
            is_fresh, stale_reasons, _ = _recheck_live_state(
                self.live, self.initial_state, self.original_path, self.workdir
            )
            if not is_fresh:
                stale = True
                for sr in stale_reasons:
                    reasons.append("stale preview: %s" % sr)
        return {"can_apply": len(reasons) == 0, "reasons": reasons, "stale": stale}

    def apply(self):
        readiness = self.check_apply_readiness(recheck_live=True)
        if not readiness["can_apply"]:
            self.last_block_reasons = list(readiness["reasons"])
            return {
                "applied": False,
                "stale": readiness["stale"],
                "reasons": list(readiness["reasons"]),
                "message": "Cannot apply pair tuning:\n  - " + "\n  - ".join(readiness["reasons"]),
            }
        commit_msg = "HyperRoute: Tune differential pair %s" % self.pair_name
        add_list = list(self.reviewed_changes.get("add") or ())
        rem_list = list(self.reviewed_changes.get("remove") or ())
        if not add_list and not rem_list:
            self.status = "applied"
            self.apply_result = {"applied": True, "created": 0, "removed": 0, "notes": [], "commit_message": commit_msg}
            return dict(self.apply_result)
        try:
            create, remove, notes = self.live.plan(copy.deepcopy(self.reviewed_changes))
            created, removed = self.live.apply(create, remove, commit_msg)
        except Exception as e:
            rollback_error = getattr(e, "rollback_error", None)
            if rollback_error is not None:
                self.status = "rollback uncertain"
                msg = ("KiCad could not apply the pair adjustment and did not confirm rollback. "
                       "Check the board before you continue.\n%s\nRollback error: %s" % (e, rollback_error))
            else:
                msg = "KiCad could not apply the pair adjustment. The board is unchanged.\n%s: %s" % (type(e).__name__, e)
            self.last_block_reasons = [msg]
            return {"applied": False, "stale": False, "reasons": [msg], "message": msg,
                    "rollback_error": rollback_error}
        self.status = "applied"
        self.last_block_reasons = []
        self.apply_result = {
            "applied": True,
            "created": created,
            "removed": removed,
            "notes": list(notes),
            "commit_message": commit_msg,
        }
        return dict(self.apply_result)

    def discard(self):
        if self.status == "open":
            self.status = "discarded"
        return {"discarded": True, "status": self.status}
