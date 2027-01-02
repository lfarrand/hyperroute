#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Qualify optional routing modes and audit verdicts on all 29 benchmark boards.

This tool uses pure Python S-expression parsing and `kicad-cli` only.
It does not import `pcbnew`.
"""
import argparse
from contextlib import contextmanager
import fnmatch
import hashlib
import json
import os
import re
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, ".."))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import bench  # noqa: E402
import kicad_noswig as kn  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402

# Every round-trip call of this tool gets this reader, so none imports pcbnew.
NO_SWIG = kr.BoardReader(True)

QFN_TOKENS = ("QFN", "DFN", "WQFN", "VQFN", "MLF")
BGA_TOKENS = ("BGA", "FBGA", "TFBGA", "WFBGA", "LFBGA")
USER_LAYER_MAP = {
    "Dwgs.User": "User.Drawings",
    "User.Drawings": "User.Drawings",
    "Cmts.User": "User.Comments",
    "User.Comments": "User.Comments",
    "Eco1.User": "User.Eco1",
    "User.Eco1": "User.Eco1",
    "Eco2.User": "User.Eco2",
    "User.Eco2": "User.Eco2",
}


def canonical_user_layer(name):
    """Map KiCad user layer names to canonical User.* names."""
    if name in USER_LAYER_MAP:
        return USER_LAYER_MAP[name]
    if name.startswith("User.") and len(name) == 6 and name[5].isdigit():
        return name
    return ""


def _read_json(path, default=None):
    if not path or not os.path.isfile(path):
        return default
    with open(path, encoding="utf-8") as f:
        return json.load(f)

def sha256_file(path):
    """Return lowercase hexadecimal SHA-256 of a file, or None if missing."""
    if not path or not os.path.isfile(path):
        return None
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def sha256_ses_copper(path):
    """Return SHA-256 of Specctra SES copper content, ignoring the session filename header."""
    if not path or not os.path.isfile(path):
        return None
    with open(path, "rb") as f:
        data = f.read()
    idx = data.find(b"(routes")
    payload = data[idx:] if idx >= 0 else data
    return hashlib.sha256(payload).hexdigest()


def extract_dsn_layers(dsn_path):
    """Return ordered copper layer names as declared in a Specctra DSN file."""
    if not dsn_path or not os.path.isfile(dsn_path):
        return []
    with open(dsn_path, encoding="utf-8", errors="replace") as f:
        head = f.read(65536)
    s_idx = head.find("(structure")
    if s_idx < 0:
        return []
    end_idx = head.find("(placement", s_idx)
    block = head[s_idx:end_idx] if end_idx > s_idx else head[s_idx:]
    out = []
    for m in re.finditer(r'\(layer\s+(?:"([^"]+)"|([^\s()]+))\s+\(type\s+', block):
        name = m.group(1) or m.group(2)
        if name:
            out.append(name)
    return out


def kicad_cli_version():
    """Return installed kicad-cli version string."""
    proc = kr.run_hidden(["kicad-cli", "version"], capture_output=True)
    if proc.returncode != 0:
        raise RuntimeError(f"kicad-cli version failed with code {proc.returncode}")
    raw = proc.stdout or ""
    text = raw.decode("utf-8", "replace") if isinstance(raw, (bytes, bytearray)) else raw
    return text.strip()


@contextmanager
def route_lock(lock_path, owner="hr20-b4-w01-item182", poll_seconds=1.0, timeout_seconds=1800.0):
    """Acquire an exclusive lock file atomically and always remove it on exit."""
    if not lock_path:
        yield None
        return
    os.makedirs(os.path.dirname(os.path.abspath(lock_path)), exist_ok=True)
    deadline = time.monotonic() + timeout_seconds
    fd = None
    while True:
        try:
            fd = os.open(lock_path, os.O_CREAT | os.O_EXCL | os.O_WRONLY)
            payload = json.dumps({
                "owner": owner,
                "pid": os.getpid(),
                "time_utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
            })
            os.write(fd, (payload + "\n").encode("utf-8"))
            os.close(fd)
            fd = None
            break
        except FileExistsError:
            if time.monotonic() >= deadline:
                raise TimeoutError(f"Could not acquire lock file {lock_path} within {timeout_seconds} s")
            time.sleep(poll_seconds)
    try:
        yield lock_path
    finally:
        if fd is not None:
            try:
                os.close(fd)
            except OSError:
                pass
        try:
            os.remove(lock_path)
        except FileNotFoundError:
            pass


def discover_all_29_boards(repo_root=ROOT):
    """Return the ordered list of 29 benchmark boards (8 KiCad demos + 21 KRT boards)."""
    boards = []
    for path in bench.demo_boards():
        name = os.path.splitext(os.path.basename(path))[0]
        boards.append({
            "suite": "demo",
            "board": name,
            "path": os.path.abspath(path),
            "keep_pours": False,
        })
    krt_dir = os.path.join(repo_root, "bench", "corpus", "krt")
    manifest_path = os.path.join(krt_dir, "corpus.json")
    with open(manifest_path, encoding="utf-8") as f:
        manifest = json.load(f)
    for entry in manifest.get("boards", []):
        boards.append({
            "suite": "krt",
            "board": entry["board"],
            "path": os.path.abspath(os.path.join(krt_dir, entry["file"])),
            "keep_pours": bool(entry.get("keep_pours", False)),
        })
    return boards


def inspect_board_capabilities(board_path, keep_pours=False):
    """Inspect a KiCad board without SWIG to determine optional mode applicability."""
    with open(board_path, encoding="utf-8", errors="replace") as f:
        text = f.read()
    roots = kn.parse_sexpr(text)
    if not roots:
        raise ValueError(f"Empty S-expression in {board_path}")
    root = roots[0]

    copper_layers = []
    layers_node = root.find("layers")
    if layers_node:
        for item in layers_node.items[1:]:
            if item.is_list and len(item.items) >= 3:
                lname = item.atom(1)
                if lname.endswith(".Cu"):
                    copper_layers.append(lname)

    stem = os.path.splitext(board_path)[0]
    pro_path = stem + ".kicad_pro"
    dru_path = stem + ".kicad_dru"
    has_pro = os.path.isfile(pro_path)
    has_dru = os.path.isfile(dru_path)

    allow_blind_buried = False
    allow_microvias = False
    net_classes = 0
    netclass_patterns = 0
    if has_pro:
        with open(pro_path, encoding="utf-8") as pf:
            pro = json.load(pf)
        rules = pro.get("board", {}).get("design_settings", {}).get("rules", {})
        allow_blind_buried = bool(rules.get("allow_blind_buried_vias", False))
        allow_microvias = bool(rules.get("allow_microvias", False))
        net_settings = pro.get("net_settings", {})
        net_classes = len(net_settings.get("classes", []))
        netclass_patterns = len(net_settings.get("netclass_patterns", []))

    pour_zones = 0
    for z in root.find_all("zone"):
        if z.find("keepout") is None:
            pour_zones += 1

    user_layers = set()
    for tag in ("gr_line", "gr_arc", "gr_poly"):
        for node in root.find_all(tag):
            ln = node.find("layer")
            if ln:
                canon = canonical_user_layer(ln.atom(1))
                if canon:
                    user_layers.add(canon)

    bga_refs = []
    qfn_refs = []
    for fp in root.find_all("footprint"):
        fp_name = fp.atom(1).upper()
        ref = ""
        for prop in fp.find_all("property"):
            if prop.atom(1) == "Reference":
                ref = prop.atom(2)
                break
        if not ref:
            for fp_text in fp.find_all("fp_text"):
                if fp_text.atom(1) == "reference":
                    ref = fp_text.atom(2)
                    break
        if any(tok in fp_name for tok in BGA_TOKENS):
            bga_refs.append(ref or fp_name)
        if any(tok in fp_name for tok in QFN_TOKENS):
            qfn_refs.append(ref or fp_name)

    return {
        "copper_layers": copper_layers,
        "layer_count": len(copper_layers),
        "has_pro": has_pro,
        "has_dru": has_dru,
        "net_classes": net_classes,
        "netclass_patterns": netclass_patterns,
        "allow_blind_buried_vias": allow_blind_buried,
        "allow_microvias": allow_microvias,
        "pour_zones": pour_zones,
        "keep_pours": bool(keep_pours),
        "bga_footprints": sorted(bga_refs),
        "qfn_footprints": sorted(qfn_refs),
        "user_guide_layers": sorted(user_layers),
        "declared_swap_groups": [],
    }


def extract_per_net_copper(board_path):
    """Count segments and vias per net on a KiCad board without SWIG."""
    with open(board_path, encoding="utf-8", errors="replace") as f:
        text = f.read()
    roots = kn.parse_sexpr(text)
    if not roots:
        return {}
    root = roots[0]
    net_names = {}
    for net_node in root.find_all("net"):
        if len(net_node.items) >= 3 and net_node.atom(1).isdecimal():
            net_names[int(net_node.atom(1))] = net_node.atom(2)
    counts = {}

    def resolve_net(node):
        return kn.read_net(node.find("net"), net_names, where=node.head)

    for seg in root.find_all("segment"):
        name = resolve_net(seg)
        if name:
            entry = counts.setdefault(name, {"segments": 0, "vias": 0})
            entry["segments"] += 1
    for via in root.find_all("via"):
        name = resolve_net(via)
        if name:
            entry = counts.setdefault(name, {"segments": 0, "vias": 0})
            entry["vias"] += 1
    return counts


def diff_per_net_copper(control_map, trial_map):
    """Return sorted per-net segment and via deltas against strict control."""
    changed = []
    for net in sorted(set(control_map.keys()) | set(trial_map.keys())):
        c = control_map.get(net, {"segments": 0, "vias": 0})
        t = trial_map.get(net, {"segments": 0, "vias": 0})
        if c != t:
            changed.append({
                "net": net,
                "delta_segments": t["segments"] - c["segments"],
                "delta_vias": t["vias"] - c["vias"],
            })
    return changed


def classify_item173_outcome(routed, total, new_drc_count, class_width_issue_count, escalated, pending_drc=False):
    """Classify a run with Item 173 strict vs escalated separation."""
    drc_unknown = new_drc_count is None
    has_rule_failure = (not drc_unknown and new_drc_count > 0) or (class_width_issue_count > 0)
    complete = (total is not None and routed is not None and routed >= total)
    if escalated:
        if has_rule_failure:
            return "escalated_original_rule_fail"
        if pending_drc or drc_unknown:
            return "escalated_pending_drc"
        if complete:
            return "escalated_original_rule_clean"
        return "escalated_incomplete"
    if has_rule_failure:
        return "strict_drc_fail"
    if drc_unknown:
        return "strict_drc_unknown"
    if complete:
        return "strict_clean"
    return "strict_incomplete"


def reconcile_verdict(router_report, audit_report, kicad_score, new_drc, class_width_issues, escalated=False):
    """Reconcile router, audit, and original-rule KiCad DRC verdicts."""
    discrepancies = []
    r_routed = router_report.get("connections_routed") if router_report else None
    r_total = router_report.get("connections") if router_report else None
    k_routed = kicad_score.get("routed") if kicad_score else None
    k_total = (kicad_score.get("connections") if "connections" in kicad_score else kicad_score.get("total")) if kicad_score else None

    if r_routed is not None and k_routed is not None and r_routed != k_routed:
        discrepancies.append(
            f"connectivity_count_delta: router reported {r_routed}/{r_total}, "
            f"KiCad refilled counted {k_routed}/{k_total}"
        )

    audit_verdict = None
    if audit_report:
        v = audit_report.get("verdict")
        if isinstance(v, dict):
            audit_verdict = v.get("verdict") or v.get("verdict_name")
        elif isinstance(v, str):
            audit_verdict = v

    drc_count = None if new_drc is None else len(new_drc)
    item173 = classify_item173_outcome(
        k_routed, k_total, drc_count, len(class_width_issues), escalated=escalated
    )

    if drc_count is None:
        discrepancies.append("incomplete_kicad_drc: KiCad DRC evidence is incomplete or reached a reporting limit")
    elif audit_verdict == "complete-clean" and (drc_count > 0 or len(class_width_issues) > 0):
        discrepancies.append(
            f"audit_vs_kicad_drc: audit reported complete-clean but KiCad found "
            f"{drc_count} new DRC and {len(class_width_issues)} class-width issues"
        )
    if audit_verdict == "complete-clean" and k_routed is not None and k_total is not None and k_routed < k_total:
        discrepancies.append(
            f"audit_vs_kicad_connectivity: audit reported complete-clean but KiCad refilled "
            f"left {k_total - k_routed} open connections"
        )
    if (audit_verdict == "incomplete" and k_routed is not None and k_total is not None
            and k_routed == k_total and not escalated and drc_count == 0):
        discrepancies.append(
            "audit_conservative_incomplete: audit marked incomplete while KiCad refilled counted all connections routed"
        )

    return {
        "audit_verdict": audit_verdict,
        "item173_outcome": item173,
        "new_drc_count": drc_count,
        "class_width_issue_count": len(class_width_issues),
        "discrepancies": discrepancies,
    }


def _run_cmd(cmd, timeout=None):
    t0 = time.perf_counter()
    code, out, err = kr.run_tree(cmd, timeout)
    elapsed = round(time.perf_counter() - t0, 3)
    out_s = out.decode("utf-8", "replace") if isinstance(out, (bytes, bytearray)) else (out or "")
    err_s = err.decode("utf-8", "replace") if isinstance(err, (bytes, bytearray)) else (err or "")
    return code, out_s, err_s, elapsed, code is None


def _score_routed_pcb(board_path, stripped_pcb, routed_pcb, baseline_drc, keep_pours, router_report, base_counts=None):
    kr.copy_project_rules(board_path, routed_pcb)
    drc_res = kr.drc(routed_pcb, refill=keep_pours)
    new_v, drc_audit = kr.drc_comparison({"drc": drc_res, "unrouted_baseline": baseline_drc})
    if base_counts is None:
        score_res, off_board = kr.scored(stripped_pcb, routed_pcb, keep_pours, keep_pours, router_report, reader=NO_SWIG)
    else:
        after = kr.connection_counts(routed_pcb, refill=keep_pours, reader=NO_SWIG)
        left_out = base_counts["unconnected_all"] - base_counts["unconnected"]
        off_board = {"connections": left_out, "pads": base_counts["off_board_pads"]}
        off_board.update(kr.off_board_agreement(base_counts["off_board_pads"], router_report) or {})
        method = {"connections": base_counts["unconnected_source"], "unconnected": after["unconnected_source"]}
        score_res = kr.score(base_counts["unconnected"], after["unconnected"], off_board=left_out, count_method=method)
    cw_issues = kr.class_width_issues(routed_pcb, reader=NO_SWIG)
    copper = kr.copper_stats(routed_pcb, reader=NO_SWIG)
    per_net = extract_per_net_copper(routed_pcb)
    return {
        "drc": drc_res,
        "new_violations": new_v,
        "drc_comparison": drc_audit,
        "score": score_res,
        "off_board": off_board,
        "class_width_issues": cw_issues,
        "copper": copper,
        "per_net": per_net,
    }


def _summarize_trial(label, applicability, fired, route_report, scored_info, audit_report,
                     control_sha, trial_sha, control_per_net, escalated=False, extra=None):
    reconciled = reconcile_verdict(
        route_report,
        audit_report,
        scored_info["score"] if scored_info else None,
        scored_info["new_violations"] if scored_info else None,
        scored_info["class_width_issues"] if scored_info else [],
        escalated=escalated,
    )
    per_net_delta = diff_per_net_copper(control_per_net, scored_info["per_net"]) if (control_per_net and scored_info) else []
    out = {
        "mode": label,
        "applicability": applicability,
        "fired": bool(fired),
        "escalated": bool(escalated),
        "ses_sha256": trial_sha,
        "ses_identical_to_control": (trial_sha is not None and control_sha is not None and trial_sha == control_sha),
        "router_routed": route_report.get("connections_routed") if route_report else None,
        "router_total": route_report.get("connections") if route_report else None,
        "kicad_routed": scored_info["score"].get("routed") if scored_info else None,
        "kicad_total": (scored_info["score"].get("connections") if "connections" in scored_info["score"] else scored_info["score"].get("total")) if scored_info else None,
        "off_board": scored_info["score"].get("off_board", 0) if scored_info else 0,
        "vias": scored_info["copper"].get("vias") if scored_info else None,
        "expansions": route_report.get("expansions") if route_report else None,
        "new_drc_count": reconciled["new_drc_count"],
        "new_drc_types": (bench.violation_types(scored_info["new_violations"])
                          if (scored_info and scored_info.get("new_violations") is not None) else {}),
        "class_width_issues": reconciled["class_width_issue_count"],
        "audit_verdict": reconciled["audit_verdict"],
        "item173_outcome": reconciled["item173_outcome"],
        "discrepancies": reconciled["discrepancies"],
        "changed_nets_count": len(per_net_delta),
        "changed_nets_sample": per_net_delta[:10],
    }
    if extra:
        out.update(extra)
    return out


def qualify_board(entry, router, workdir, threads=4, route_timeout=600, run_escalated=True):
    """Run strict control and all applicable optional modes on one board."""
    board_path = entry["path"]
    board_name = entry["board"]
    keep_pours = entry["keep_pours"]
    caps = inspect_board_capabilities(board_path, keep_pours=keep_pours)

    bdir = os.path.join(workdir, board_name)
    os.makedirs(bdir, exist_ok=True)
    if keep_pours:
        stripped_pcb, dsn_path, pour_nets = kr.prepare(board_path, bdir, keep_pours=True, reader=NO_SWIG)
    else:
        stripped_pcb, dsn_path = kr.prepare(board_path, bdir, keep_pours=False, reader=NO_SWIG)
        pour_nets = []
    baseline_drc = kr.drc(stripped_pcb, os.path.join(bdir, "baseline.drc.json"), refill=keep_pours)
    base_counts = kr.connection_counts(stripped_pcb, refill=keep_pours, reader=NO_SWIG)

    rule_args = kr.project_rules(board_path)
    skip_args = [a for net in pour_nets for a in ("--skip-net", net)]
    common_args = rule_args + skip_args + ["--threads", str(threads)]

    # 1. Strict control: DSN-only default routing with original project rules (ordinary pages).
    ctrl_ses = os.path.join(bdir, "strict.ses")
    ctrl_rep_path = os.path.join(bdir, "strict.report.json")
    ctrl_cmd = [
        router, "--input", dsn_path, "--output", ctrl_ses, "--report", ctrl_rep_path,
        "--strict-sizes",
    ] + common_args
    code, _, err, _, timed_out = _run_cmd(ctrl_cmd, timeout=route_timeout)
    ctrl_rep = _read_json(ctrl_rep_path)
    ctrl_sha = sha256_ses_copper(ctrl_ses)

    if not kr.session_usable(ctrl_ses):
        refusal_code = (ctrl_rep or {}).get("code") or ("timeout" if timed_out else f"exit_{code}")
        refusal_obj = (ctrl_rep or {}).get("object") or ""
        refusal_msg = (ctrl_rep or {}).get("message") or err[-300:]
        preflight_path = os.path.join(bdir, "preflight.json")
        pf_code, _, pf_err, _, _ = _run_cmd(
            [router, "--input", board_path, "--preflight", "--report", preflight_path], timeout=60
        )
        pf_json = _read_json(preflight_path)
        refused_summary = {
            "mode": "strict_control",
            "applicability": f"refused_input_eligibility:{refusal_code}",
            "fired": False,
            "escalated": False,
            "ses_sha256": None,
            "ses_identical_to_control": False,
            "router_routed": 0,
            "router_total": base_counts.get("unconnected"),
            "kicad_routed": 0,
            "kicad_total": base_counts.get("unconnected"),
            "off_board": base_counts.get("unconnected_all", 0) - base_counts.get("unconnected", 0),
            "vias": 0,
            "expansions": 0,
            "new_drc_count": 0,
            "new_drc_types": {},
            "class_width_issues": 0,
            "audit_verdict": f"refused:{refusal_code}",
            "item173_outcome": "strict_input_refused",
            "discrepancies": [f"input_eligibility_refusal: {refusal_code} ({refusal_obj}): {refusal_msg}"],
            "changed_nets_count": 0,
            "changed_nets_sample": [],
            "router_exit": code,
            "timed_out": timed_out,
            "refusal_code": refusal_code,
            "refusal_object": refusal_obj,
            "refusal_message": refusal_msg,
            "stderr_tail": err[-400:],
        }
        refused_modes = {
            "native_rules": {
                "mode": "native_rules",
                "applicability": f"refused_input_eligibility:{refusal_code}",
                "fired": False,
                "has_pro": caps["has_pro"],
                "has_dru": caps["has_dru"],
                "net_classes": caps["net_classes"],
                "netclass_patterns": caps["netclass_patterns"],
                "rule_args_passed": len(rule_args),
                "preflight_exit": pf_code,
                "preflight_ok": pf_code == 0 and pf_json is not None,
                "kicad_routed": 0,
                "kicad_total": base_counts.get("unconnected"),
                "audit_verdict": f"refused:{refusal_code}",
                "new_drc_count": 0,
                "class_width_issues": 0,
                "discrepancies": [],
                "stderr_tail": pf_err[-300:],
            },
            "saved_plan_replay": {"mode": "saved_plan_replay", "applicability": f"inapplicable_input_refused:{refusal_code}", "fired": False, "ses_identical_to_control": False, "new_drc_count": 0, "class_width_issues": 0, "discrepancies": []},
            "audit_repairs": {"mode": "audit_repairs", "applicability": f"inapplicable_input_refused:{refusal_code}", "fired": False, "new_drc_count": 0, "class_width_issues": 0, "discrepancies": []},
            "bus_corridors": {"mode": "bus_corridors", "applicability": f"inapplicable_input_refused:{refusal_code}", "fired": False, "new_drc_count": 0, "class_width_issues": 0, "discrepancies": []},
            "layer_guides": {"mode": "layer_guides", "applicability": f"inapplicable_input_refused:{refusal_code}", "fired": False, "new_drc_count": 0, "class_width_issues": 0, "discrepancies": []},
            "qfn_escape": {"mode": "qfn_escape", "applicability": f"inapplicable_input_refused:{refusal_code}", "fired": False, "new_drc_count": 0, "class_width_issues": 0, "discrepancies": []},
            "partial_vias": {"mode": "partial_vias", "applicability": f"inapplicable_input_refused:{refusal_code}", "fired": False, "layer_count": caps["layer_count"], "discrepancies": []},
            "permitted_swaps": {"mode": "permitted_swaps", "applicability": "inapplicable_no_declared_swap_groups", "fired": False, "declared_swap_groups": [], "discrepancies": []},
        }
        return {
            "suite": entry["suite"],
            "board": board_name,
            "keep_pours": keep_pours,
            "capabilities": caps,
            "strict_control": refused_summary,
            "modes": refused_modes,
            "escalated_trials": {},
        }

    ctrl_imported = os.path.join(bdir, "strict.imported.kicad_pcb")
    kr.import_ses(stripped_pcb, ctrl_ses, ctrl_imported, reader=NO_SWIG)
    ctrl_scored = _score_routed_pcb(board_path, stripped_pcb, ctrl_imported, baseline_drc, keep_pours, ctrl_rep, base_counts)
    ctrl_per_net = ctrl_scored["per_net"]

    # Standalone read-only audit on strict control imported copper.
    ctrl_audit_path = os.path.join(bdir, "strict.audit.json")
    _run_cmd([router, "--pcb-in", ctrl_imported, "--audit-board", "--audit-json", ctrl_audit_path], timeout=120)
    ctrl_audit = _read_json(ctrl_audit_path)

    strict_summary = _summarize_trial(
        "strict_control", "applicable", True, ctrl_rep, ctrl_scored, ctrl_audit,
        ctrl_sha, ctrl_sha, ctrl_per_net, escalated=False,
        extra={"router_exit": code, "timed_out": timed_out, "stderr_tail": err[-400:]},
    )

    modes = {}
    escalated_trials = {}

    # 2. Native .kicad_dru / project rules (--pcb-in DruRuleEngine + post-route audit verdict + preflight).
    preflight_path = os.path.join(bdir, "preflight.json")
    pf_code, _, pf_err, _, _ = _run_cmd(
        [router, "--input", board_path, "--preflight", "--report", preflight_path], timeout=60
    )
    pf_json = _read_json(preflight_path)

    nat_ses = os.path.join(bdir, "native_rules.ses")
    nat_rep_path = os.path.join(bdir, "native_rules.report.json")
    nat_pcb_out = os.path.join(bdir, "native_rules.native.kicad_pcb")
    nat_audit_path = os.path.join(bdir, "native_rules.audit.json")
    nat_cmd = [
        router, "--input", dsn_path, "--output", nat_ses, "--report", nat_rep_path,
        "--pcb-in", stripped_pcb, "--pcb-out", nat_pcb_out,
        "--audit-board", "--audit-json", nat_audit_path, "--strict-sizes",
    ] + common_args
    n_code, _, n_err, _, n_to = _run_cmd(nat_cmd, timeout=min(route_timeout, 120))
    nat_rep = _read_json(nat_rep_path)
    nat_audit = _read_json(nat_audit_path)
    nat_sha = sha256_ses_copper(nat_ses)
    if nat_sha == ctrl_sha:
        nat_scored = ctrl_scored
    elif kr.session_usable(nat_ses):
        nat_imp = os.path.join(bdir, "native_rules.imported.kicad_pcb")
        kr.import_ses(stripped_pcb, nat_ses, nat_imp, reader=NO_SWIG)
        nat_scored = _score_routed_pcb(board_path, stripped_pcb, nat_imp, baseline_drc, keep_pours, nat_rep, base_counts)
    else:
        nat_scored = None
    has_extra_rules = caps["has_dru"] or caps["netclass_patterns"] > 0 or caps["net_classes"] > 1
    nat_fired = has_extra_rules or (nat_sha is not None and nat_sha != ctrl_sha)
    modes["native_rules"] = _summarize_trial(
        "native_rules",
        "fired_native_dru_rules" if nat_fired else "checked_board_setup_only",
        nat_fired, nat_rep, nat_scored, nat_audit, ctrl_sha, nat_sha, ctrl_per_net,
        extra={
            "has_pro": caps["has_pro"],
            "has_dru": caps["has_dru"],
            "net_classes": caps["net_classes"],
            "netclass_patterns": caps["netclass_patterns"],
            "rule_args_passed": len(rule_args),
            "preflight_exit": pf_code,
            "preflight_ok": pf_code == 0 and pf_json is not None,
            "router_exit": n_code,
            "timed_out": n_to,
            "stderr_tail": (pf_err + n_err)[-300:],
        },
    )

    # 3. Saved --plan FILE replay (Item 174).
    plan_file = os.path.join(bdir, "saved_plan.json")
    save_code, _, save_err, _, _ = _run_cmd(
        [router, "--save-plan", plan_file, "--strict-sizes"] + common_args, timeout=60
    )
    plan_ses = os.path.join(bdir, "plan.ses")
    plan_rep_path = os.path.join(bdir, "plan.route.json")
    plan_exec_path = os.path.join(bdir, "plan.exec.json")
    plan_cmd = [
        router, "--input", dsn_path, "--output", plan_ses,
        "--plan", plan_file, "--plan-report", plan_exec_path,
        "--report", plan_rep_path, "--strict-sizes",
    ] + common_args
    p_code, _, p_err, _, p_to = _run_cmd(plan_cmd, timeout=route_timeout)
    plan_rep = _read_json(plan_rep_path)
    plan_exec = _read_json(plan_exec_path)
    plan_sha = sha256_ses_copper(plan_ses)
    if plan_sha == ctrl_sha:
        plan_scored = ctrl_scored
    elif kr.session_usable(plan_ses):
        plan_imp = os.path.join(bdir, "plan.imported.kicad_pcb")
        kr.import_ses(stripped_pcb, plan_ses, plan_imp, reader=NO_SWIG)
        plan_scored = _score_routed_pcb(board_path, stripped_pcb, plan_imp, baseline_drc, keep_pours, plan_rep, base_counts)
    else:
        plan_scored = None
    modes["saved_plan_replay"] = _summarize_trial(
        "saved_plan_replay", "fired" if (save_code == 0 and plan_exec is not None) else "failed",
        save_code == 0 and plan_exec is not None, plan_rep, plan_scored,
        {"verdict": plan_exec.get("verdict")} if plan_exec else None,
        ctrl_sha, plan_sha, ctrl_per_net, escalated=False,
        extra={
            "save_exit": save_code,
            "replay_exit": p_code,
            "timed_out": p_to,
            "stages_executed": plan_exec.get("stages_executed") if plan_exec else 0,
            "stages_rolled_back": plan_exec.get("stages_rolled_back") if plan_exec else 0,
            "plan_verdict": plan_exec.get("verdict") if plan_exec else None,
            "stderr_tail": (save_err + p_err)[-300:],
        },
    )

    # 4. Post-route audit & hygiene repairs (--repair-hygiene on routed board).
    rep_pcb_out = os.path.join(bdir, "repaired.kicad_pcb")
    rep_audit_path = os.path.join(bdir, "repaired.audit.json")
    rep_code, _, rep_err, _, _ = _run_cmd([
        router, "--pcb-in", ctrl_imported, "--pcb-out", rep_pcb_out,
        "--audit-board", "--repair-hygiene", "--audit-json", rep_audit_path,
    ], timeout=120)
    rep_audit = _read_json(rep_audit_path)
    before_bytes = sha256_file(ctrl_imported)
    after_bytes = sha256_file(rep_pcb_out)
    repaired_changed = (after_bytes is not None and after_bytes != before_bytes)
    if repaired_changed:
        rep_scored = _score_routed_pcb(board_path, stripped_pcb, rep_pcb_out, baseline_drc, keep_pours, ctrl_rep, base_counts)
    else:
        rep_scored = ctrl_scored
    hygiene_counts = ((rep_audit or {}).get("hygiene") or (rep_audit or {}).get("board_audit", {}).get("hygiene") or {}).get("counts", {})
    gate_hist = (rep_audit or {}).get("gate_history") or (rep_audit or {}).get("board_audit", {}).get("gate_history") or []
    modes["audit_repairs"] = {
        "mode": "audit_repairs",
        "applicability": "fired_repaired" if repaired_changed else "checked_no_repair_needed",
        "fired": bool(repaired_changed),
        "audit_exit": rep_code,
        "post_route_audit_verdict": modes["native_rules"].get("audit_verdict"),
        "hygiene_counts": hygiene_counts,
        "gate_history_count": len(gate_hist),
        "gate_decisions": [
            {"step": g.get("step_name"), "accepted": g.get("accepted"), "rolled_back": g.get("rolled_back")}
            for g in gate_hist
        ],
        "pcb_modified": repaired_changed,
        "kicad_routed": rep_scored["score"].get("routed"),
        "kicad_total": rep_scored["score"].get("connections", rep_scored["score"].get("total")),
        "vias": rep_scored["copper"].get("vias"),
        "new_drc_count": None if rep_scored["new_violations"] is None else len(rep_scored["new_violations"]),
        "class_width_issues": len(rep_scored["class_width_issues"]),
        "changed_nets_count": len(diff_per_net_copper(ctrl_per_net, rep_scored["per_net"])),
        "stderr_tail": rep_err[-300:],
    }

    # 5. Bus corridors (--bus-corridors).
    bus_ses = os.path.join(bdir, "bus.ses")
    bus_rep_path = os.path.join(bdir, "bus.report.json")
    b_code, _, b_err, _, b_to = _run_cmd(
        [router, "--input", dsn_path, "--output", bus_ses, "--report", bus_rep_path,
         "--bus-corridors", "--strict-sizes"] + common_args,
        timeout=route_timeout,
    )
    bus_rep = _read_json(bus_rep_path)
    bus_sha = sha256_ses_copper(bus_ses)
    clusters = (bus_rep or {}).get("bus_clusters_planned", 0)
    if bus_sha == ctrl_sha:
        bus_scored = ctrl_scored
    elif kr.session_usable(bus_ses):
        bus_imp = os.path.join(bdir, "bus.imported.kicad_pcb")
        kr.import_ses(stripped_pcb, bus_ses, bus_imp, reader=NO_SWIG)
        bus_scored = _score_routed_pcb(board_path, stripped_pcb, bus_imp, baseline_drc, keep_pours, bus_rep, base_counts)
    else:
        bus_scored = None
    modes["bus_corridors"] = _summarize_trial(
        "bus_corridors",
        "fired" if clusters > 0 else "inapplicable_no_bus_clusters",
        clusters > 0, bus_rep, bus_scored, None, ctrl_sha, bus_sha, ctrl_per_net,
        extra={
            "router_exit": b_code,
            "timed_out": b_to,
            "bus_clusters_planned": clusters,
            "bus_nets_guided": (bus_rep or {}).get("bus_nets_guided", 0),
            "bus_stub_layer_swaps": (bus_rep or {}).get("bus_stub_layer_swaps", 0),
            "stderr_tail": b_err[-300:],
        },
    )

    # 6. User-layer guides (--guide-layer ... --guide-mode soft).
    if caps["user_guide_layers"]:
        g_ses = os.path.join(bdir, "guide.ses")
        g_rep_path = os.path.join(bdir, "guide.report.json")
        gl_args = []
        for gl in caps["user_guide_layers"]:
            gl_args.extend(["--guide-layer", gl])
        g_code, _, g_err, _, g_to = _run_cmd(
            [router, "--input", dsn_path, "--output", g_ses, "--report", g_rep_path,
             "--pcb-in", stripped_pcb, "--guide-mode", "soft", "--strict-sizes"] + gl_args + common_args,
            timeout=route_timeout,
        )
        g_rep = _read_json(g_rep_path)
        g_sha = sha256_ses_copper(g_ses)
        g_applied = (g_rep or {}).get("guide_polylines_applied", 0)
        if g_sha == ctrl_sha:
            g_scored = ctrl_scored
        elif kr.session_usable(g_ses):
            g_imp = os.path.join(bdir, "guide.imported.kicad_pcb")
            kr.import_ses(stripped_pcb, g_ses, g_imp, reader=NO_SWIG)
            g_scored = _score_routed_pcb(board_path, stripped_pcb, g_imp, baseline_drc, keep_pours, g_rep, base_counts)
        else:
            g_scored = None
        modes["layer_guides"] = _summarize_trial(
            "layer_guides",
            "fired" if g_applied > 0 else "inapplicable_no_matched_net_guides",
            g_applied > 0, g_rep, g_scored, None, ctrl_sha, g_sha, ctrl_per_net,
            extra={
                "router_exit": g_code,
                "timed_out": g_to,
                "user_guide_layers": caps["user_guide_layers"],
                "guide_polylines_applied": g_applied,
                "stderr_tail": g_err[-300:],
            },
        )
    else:
        modes["layer_guides"] = {
            "mode": "layer_guides",
            "applicability": "inapplicable_no_user_layer_graphics",
            "fired": False,
            "user_guide_layers": [],
            "guide_polylines_applied": 0,
        }

    # 7. QFN escape (--qfn-escape).
    if caps["qfn_footprints"]:
        q_ses = os.path.join(bdir, "qfn.ses")
        q_rep_path = os.path.join(bdir, "qfn.report.json")
        q_code, _, q_err, _, q_to = _run_cmd(
            [router, "--input", dsn_path, "--output", q_ses, "--report", q_rep_path,
             "--qfn-escape", "--strict-sizes"] + common_args,
            timeout=route_timeout,
        )
        q_rep = _read_json(q_rep_path)
        q_sha = sha256_ses_copper(q_ses)
        q_notes = [n for n in (q_rep or {}).get("notes", []) if "qfn underpad escape" in n.lower()]
        q_fired = bool(q_notes) or (q_sha is not None and q_sha != ctrl_sha)
        if q_sha == ctrl_sha:
            q_scored = ctrl_scored
        elif kr.session_usable(q_ses):
            q_imp = os.path.join(bdir, "qfn.imported.kicad_pcb")
            kr.import_ses(stripped_pcb, q_ses, q_imp, reader=NO_SWIG)
            q_scored = _score_routed_pcb(board_path, stripped_pcb, q_imp, baseline_drc, keep_pours, q_rep, base_counts)
        else:
            q_scored = None
        modes["qfn_escape"] = _summarize_trial(
            "qfn_escape",
            "fired" if q_fired else "inapplicable_no_interior_qfn_candidates",
            q_fired, q_rep, q_scored, None, ctrl_sha, q_sha, ctrl_per_net,
            extra={
                "router_exit": q_code,
                "timed_out": q_to,
                "qfn_footprints": caps["qfn_footprints"],
                "qfn_notes": q_notes,
                "stderr_tail": q_err[-300:],
            },
        )
    else:
        modes["qfn_escape"] = {
            "mode": "qfn_escape",
            "applicability": "inapplicable_no_qfn_package",
            "fired": False,
            "qfn_footprints": [],
        }

    # 8. Partial / blind / micro vias (--allow-partial-vias + explicit BGA/multilayer span trial).
    if caps["layer_count"] < 4:
        modes["partial_vias"] = {
            "mode": "partial_vias",
            "applicability": "inapplicable_two_layer_board",
            "fired": False,
            "layer_count": caps["layer_count"],
            "original_allows_blind_buried": caps["allow_blind_buried_vias"],
            "original_allows_microvias": caps["allow_microvias"],
        }
    else:
        strict_pv_app = (
            "applicable_original_rules"
            if (caps["allow_blind_buried_vias"] or caps["allow_microvias"])
            else "inapplicable_original_rules_forbid_partial_vias"
        )
        modes["partial_vias"] = {
            "mode": "partial_vias",
            "applicability": strict_pv_app,
            "fired": False,
            "layer_count": caps["layer_count"],
            "bga_footprints": caps["bga_footprints"],
            "original_allows_blind_buried": caps["allow_blind_buried_vias"],
            "original_allows_microvias": caps["allow_microvias"],
        }
        if run_escalated:
            dsn_cu = extract_dsn_layers(dsn_path)
            cu = dsn_cu if len(dsn_cu) >= 4 else caps["copper_layers"]
            top_l, in1_l, in_last_l, bot_l = cu[0], cu[1], cu[-2], cu[-1]
            span_args = ["--allow-partial-vias", "--via-span", f"{top_l}:{in1_l}:blind:350:150"]
            if in_last_l != in1_l:
                span_args.extend(["--via-span", f"{in_last_l}:{bot_l}:blind:350:150"])
            if caps["bga_footprints"]:
                span_args.extend(["--via-span", f"{top_l}:{in1_l}:micro:250:125"])
            pv_ses = os.path.join(bdir, "partial_via.ses")
            pv_rep_path = os.path.join(bdir, "partial_via.report.json")
            pv_pcb_out = os.path.join(bdir, "partial_via.native.kicad_pcb")
            pv_code, _, pv_err, _, pv_to = _run_cmd(
                [router, "--input", dsn_path, "--output", pv_ses, "--report", pv_rep_path,
                 "--pcb-in", stripped_pcb, "--pcb-out", pv_pcb_out, "--strict-sizes"] + span_args + common_args,
                timeout=route_timeout,
            )
            pv_rep = _read_json(pv_rep_path)
            pv_sha = sha256_ses_copper(pv_ses)
            pv_placed = (pv_rep or {}).get("partial_vias_placed", 0)
            uv_placed = (pv_rep or {}).get("microvias_placed", 0)
            if os.path.isfile(pv_pcb_out) and pv_placed > 0:
                pv_scored = _score_routed_pcb(board_path, stripped_pcb, pv_pcb_out, baseline_drc, keep_pours, pv_rep, base_counts)
            elif pv_sha == ctrl_sha:
                pv_scored = ctrl_scored
            elif kr.session_usable(pv_ses):
                pv_imp = os.path.join(bdir, "partial_via.imported.kicad_pcb")
                kr.import_ses(stripped_pcb, pv_ses, pv_imp, reader=NO_SWIG)
                pv_scored = _score_routed_pcb(board_path, stripped_pcb, pv_imp, baseline_drc, keep_pours, pv_rep, base_counts)
            else:
                pv_scored = None
            is_escalated_span = not (caps["allow_blind_buried_vias"] or caps["allow_microvias"])
            escalated_trials["explicit_via_spans"] = _summarize_trial(
                "explicit_via_spans",
                "fired_escalated_span_trial" if pv_placed > 0 else "checked_zero_partial_vias_used",
                pv_placed > 0, pv_rep, pv_scored, None, ctrl_sha, pv_sha, ctrl_per_net,
                escalated=is_escalated_span,
                extra={
                    "router_exit": pv_code,
                    "timed_out": pv_to,
                    "span_specs": [span_args[i + 1] for i in range(len(span_args)) if span_args[i] == "--via-span"],
                    "partial_vias_placed": pv_placed,
                    "microvias_placed": uv_placed,
                    "via_in_pad_placed": (pv_rep or {}).get("via_in_pad_placed", 0),
                    "stderr_tail": pv_err[-300:],
                },
            )

    # 9. Permitted pin/part swaps: upstream boards embed zero declared swap groups.
    modes["permitted_swaps"] = {
        "mode": "permitted_swaps",
        "applicability": "inapplicable_no_declared_swap_groups",
        "fired": False,
        "declared_swap_groups": caps["declared_swap_groups"],
    }

    # 10. Item 173 escalated fab-tier separation on incomplete boards (trialed separately).
    if run_escalated and strict_summary["item173_outcome"] == "strict_incomplete":
        ft_ses = os.path.join(bdir, "fab_standard.ses")
        ft_rep_path = os.path.join(bdir, "fab_standard.report.json")
        ft_code, _, ft_err, _, ft_to = _run_cmd(
            [router, "--input", dsn_path, "--output", ft_ses, "--report", ft_rep_path,
             "--fab-tier", "standard"] + common_args,
            timeout=min(route_timeout, 120),
        )
        ft_rep = _read_json(ft_rep_path)
        ft_sha = sha256_ses_copper(ft_ses)
        ft_used = bool((ft_rep or {}).get("used_fab_floor_escalation", False))
        if ft_sha == ctrl_sha:
            ft_scored = ctrl_scored
        elif kr.session_usable(ft_ses):
            ft_imp = os.path.join(bdir, "fab_standard.imported.kicad_pcb")
            kr.import_ses(stripped_pcb, ft_ses, ft_imp, reader=NO_SWIG)
            ft_scored = _score_routed_pcb(board_path, stripped_pcb, ft_imp, baseline_drc, keep_pours, ft_rep, base_counts)
        else:
            ft_scored = None
        escalated_trials["fab_tier_standard"] = _summarize_trial(
            "fab_tier_standard",
            "fired_escalated_fab_tier" if ft_used else "checked_no_escalation_triggered",
            ft_used, ft_rep, ft_scored, None, ctrl_sha, ft_sha, ctrl_per_net,
            escalated=True,
            extra={
                "router_exit": ft_code,
                "timed_out": ft_to,
                "used_fab_floor_escalation": ft_used,
                "escalated_nets_count": len((ft_rep or {}).get("escalated_nets", [])),
                "stderr_tail": ft_err[-300:],
            },
        )

    return {
        "suite": entry["suite"],
        "board": board_name,
        "keep_pours": keep_pours,
        "capabilities": caps,
        "strict_control": strict_summary,
        "modes": modes,
        "escalated_trials": escalated_trials,
    }


def run_controlled_checks(router, demo_list, workdir):
    """Run live CLI determinism, disabled-mode identity, and negative checks."""
    checks = {}
    cdir = os.path.join(workdir, "_controlled_checks")
    os.makedirs(cdir, exist_ok=True)
    by_name = {b["board"]: b for b in demo_list}

    if "pic_programmer" in by_name:
        bp = by_name["pic_programmer"]["path"]
        tdir = os.path.join(cdir, "threads_1v4")
        os.makedirs(tdir, exist_ok=True)
        _, dsn = kr.prepare(bp, tdir, keep_pours=False, reader=NO_SWIG)
        rargs = kr.project_rules(bp)
        plan_file = os.path.join(tdir, "plan.json")
        _run_cmd([router, "--save-plan", plan_file, "--strict-sizes"] + rargs, timeout=60)
        shas = {}
        exps = {}
        for t in (1, 4):
            ses = os.path.join(tdir, f"bus_{t}t.ses")
            rep = os.path.join(tdir, f"bus_{t}t.json")
            _run_cmd([router, "--input", dsn, "--output", ses, "--report", rep,
                      "--bus-corridors", "--strict-sizes", "--threads", str(t)] + rargs, timeout=180)
            shas[f"bus_{t}t"] = sha256_ses_copper(ses)
            exps[f"bus_{t}t"] = _read_json(rep, {}).get("expansions")

            pses = os.path.join(tdir, f"plan_{t}t.ses")
            prep = os.path.join(tdir, f"plan_{t}t.json")
            _run_cmd([router, "--input", dsn, "--output", pses, "--plan", plan_file,
                      "--report", prep, "--strict-sizes", "--threads", str(t)] + rargs, timeout=180)
            shas[f"plan_{t}t"] = sha256_ses_copper(pses)
            exps[f"plan_{t}t"] = _read_json(prep, {}).get("expansions")

        checks["thread_equality_1t_vs_4t"] = {
            "board": "pic_programmer",
            "bus_ses_equal": shas["bus_1t"] is not None and shas["bus_1t"] == shas["bus_4t"],
            "bus_expansions_equal": exps["bus_1t"] == exps["bus_4t"],
            "plan_ses_equal": shas["plan_1t"] is not None and shas["plan_1t"] == shas["plan_4t"],
            "plan_expansions_equal": exps["plan_1t"] == exps["plan_4t"],
            "passed": (
                shas["bus_1t"] is not None and shas["bus_1t"] == shas["bus_4t"]
                and exps["bus_1t"] == exps["bus_4t"]
                and shas["plan_1t"] is not None and shas["plan_1t"] == shas["plan_4t"]
                and exps["plan_1t"] == exps["plan_4t"]
            ),
        }

    if "ecc83-pp" in by_name:
        bp = by_name["ecc83-pp"]["path"]
        ddir = os.path.join(cdir, "disabled_identity")
        os.makedirs(ddir, exist_ok=True)
        _, dsn = kr.prepare(bp, ddir, keep_pours=False, reader=NO_SWIG)
        rargs = kr.project_rules(bp)
        ses_def = os.path.join(ddir, "default.ses")
        ses_str = os.path.join(ddir, "strict.ses")
        ses_pv2 = os.path.join(ddir, "partial_2l.ses")
        rep_pv2 = os.path.join(ddir, "partial_2l.json")
        _run_cmd([router, "--input", dsn, "--output", ses_def, "--threads", "4"] + rargs, timeout=120)
        _run_cmd([router, "--input", dsn, "--output", ses_str, "--strict-sizes", "--threads", "4"] + rargs, timeout=120)
        _run_cmd([router, "--input", dsn, "--output", ses_pv2, "--report", rep_pv2,
                  "--allow-partial-vias", "--strict-sizes", "--threads", "4"] + rargs, timeout=120)
        h_def, h_str, h_pv2 = sha256_ses_copper(ses_def), sha256_ses_copper(ses_str), sha256_ses_copper(ses_pv2)
        pv_count = _read_json(rep_pv2, {}).get("partial_vias_placed", -1)
        checks["disabled_mode_byte_identity"] = {
            "board": "ecc83-pp",
            "default_eq_strict": h_def is not None and h_def == h_str,
            "default_eq_two_layer_partial_vias": h_def is not None and h_def == h_pv2,
            "two_layer_partial_vias_placed": pv_count,
            "passed": h_def is not None and h_def == h_str and h_def == h_pv2 and pv_count == 0,
        }

    sdir = os.path.join(cdir, "pin_swap_eco")
    os.makedirs(sdir, exist_ok=True)
    swap_in = os.path.join(sdir, "swap_in.kicad_pcb")
    swap_out = os.path.join(sdir, "swap_out.kicad_pcb")
    swap_eco = os.path.join(sdir, "swap_eco.json")
    with open(swap_in, "w", encoding="utf-8", newline="\n") as f:
        f.write(
            '(kicad_pcb\n  (version 20241229)\n  (generator "pcbnew")\n  (generator_version "10.0")\n'
            '  (general (thickness 1.6))\n'
            '  (layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))\n'
            '  (setup (pad_to_mask_clearance 0))\n'
            '  (net 0 "") (net 1 "SIG_A") (net 2 "SIG_B") (net 3 "SIG_LOCKED")\n'
            '  (gr_rect (start 0 0) (end 40 30) (layer "Edge.Cuts") (stroke (width 0.1) (type solid)))\n'
            '  (footprint "Test:Bank" (layer "F.Cu") (at 8 15)\n'
            '    (property "Reference" "U1" (at 0 -4 0) (layer "F.SilkS"))\n'
            '    (pad "1" smd rect (at 0 -2) (size 0.8 0.8) (layers "F.Cu") (net 2 "SIG_B"))\n'
            '    (pad "2" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 1 "SIG_A"))\n'
            '    (pad "3" smd rect (at 0 2) (size 0.8 0.8) (layers "F.Cu") (net 3 "SIG_LOCKED"))\n'
            '  )\n'
            '  (footprint "Test:Target" (layer "F.Cu") (at 30 15)\n'
            '    (property "Reference" "J1" (at 0 -4 0) (layer "F.SilkS"))\n'
            '    (pad "1" smd rect (at 0 -2) (size 0.8 0.8) (layers "F.Cu") (net 1 "SIG_A"))\n'
            '    (pad "2" smd rect (at 0 0) (size 0.8 0.8) (layers "F.Cu") (net 2 "SIG_B"))\n'
            '    (pad "3" smd rect (at 0 2) (size 0.8 0.8) (layers "F.Cu") (net 3 "SIG_LOCKED"))\n'
            '  )\n)\n'
        )
    sc_code, _, sc_err, _, _ = _run_cmd(
        [router, "--input", swap_in, "--pin-swap", "U1:1,2", "--output", swap_out, "--report", swap_eco],
        timeout=60,
    )
    eco_data = _read_json(swap_eco, {})
    swaps = eco_data.get("swaps", [])
    swapped_in_group = all(
        (s.get("group") or s.get("group_name")) == "U1:1,2" and s.get("ref") == "U1" and {s.get("pad_a"), s.get("pad_b")} <= {"1", "2"}
        for s in swaps
    )
    drc_after_swap = kr.drc(swap_out, refill=False) if os.path.isfile(swap_out) else None
    raw_v = (drc_after_swap or {}).get("violations", -1) if drc_after_swap else -1
    swap_drc_errs = len(raw_v) if isinstance(raw_v, list) else int(raw_v)
    checks["permitted_pin_swap_eco"] = {
        "cli_exit": sc_code,
        "swaps_count": len(swaps),
        "all_swaps_in_declared_group": swapped_in_group,
        "crossings_before": eco_data.get("crossings_before"),
        "crossings_after": eco_data.get("crossings_after"),
        "kicad_drc_errors": swap_drc_errs,
        "passed": sc_code == 0 and len(swaps) == 1 and swapped_in_group and eco_data.get("crossings_after") == 0 and swap_drc_errs == 0,
        "stderr_tail": sc_err[-200:],
    }
    bdir = os.path.join(cdir, "bga_explicit_spans")
    os.makedirs(bdir, exist_ok=True)
    bga_dsn = os.path.join(bdir, "bga4.dsn")
    bga_ses = os.path.join(bdir, "bga4.ses")
    bga_rep = os.path.join(bdir, "bga4.report.json")
    with open(bga_dsn, "w", encoding="utf-8", newline="\n") as f:
        f.write(
            '(pcb bga4.dsn\n'
            '  (parser (string_quote ") (space_in_quoted_tokens on) (host_cad "KiCad") (host_version "10.0.9"))\n'
            '  (resolution um 10) (unit um)\n'
            '  (structure\n'
            '    (layer F.Cu (type signal) (property (index 0)))\n'
            '    (layer In1.Cu (type signal) (property (index 1)))\n'
            '    (layer In2.Cu (type signal) (property (index 2)))\n'
            '    (layer B.Cu (type signal) (property (index 3)))\n'
            '    (boundary (path pcb 0 0 0 40000 0 40000 30000 0 30000 0 0))\n'
            '    (via "Via[0-3]_600:300_um")\n'
            '    (rule (width 200) (clearance 200))\n'
            '  )\n'
            '  (placement (component "BGA:PadF" (place U1 8000 12000 front 0)) (component "BGA:PadIn1" (place U2 26000 12000 front 0)))\n'
            '  (library\n'
            '    (image "BGA:PadF" (pin "RectF" 1 0 0)) (image "BGA:PadIn1" (pin "RectIn1" 1 0 0))\n'
            '    (padstack "RectF" (shape (rect F.Cu -250 -250 250 250)) (attach off))\n'
            '    (padstack "RectIn1" (shape (rect In1.Cu -250 -250 250 250)) (attach off))\n'
            '    (padstack "Via[0-3]_600:300_um" (shape (circle F.Cu 600)) (shape (circle In1.Cu 600)) (shape (circle In2.Cu 600)) (shape (circle B.Cu 600)) (attach off))\n'
            '  )\n'
            '  (network (net BGA_SIG (pins U1-1 U2-1)) (class kicad_default BGA_SIG (circuit (use_via "Via[0-3]_600:300_um")) (rule (width 200) (clearance 200))))\n'
            '  (wiring)\n)\n'
        )
    bga_code, _, bga_err, _, _ = _run_cmd([
        router, "--input", bga_dsn, "--output", bga_ses, "--report", bga_rep,
        "--via-span", "F.Cu:In1.Cu:micro:250:125", "--threads", "1",
    ], timeout=60)
    bga_data = _read_json(bga_rep, {})
    bad_code, _, _, _, _ = _run_cmd([
        router, "--input", bga_dsn, "--output", os.path.join(bdir, "bad.ses"),
        "--via-span", "F.Cu:NoSuchLayer:blind:350:150", "--threads", "1",
    ], timeout=60)
    checks["bga_explicit_span_rules"] = {
        "valid_span_exit": bga_code,
        "routed": bga_data.get("connections_routed"),
        "total": bga_data.get("connections"),
        "partial_vias_placed": bga_data.get("partial_vias_placed", 0),
        "microvias_placed": bga_data.get("microvias_placed", 0),
        "invalid_span_exit": bad_code,
        "passed": (
            bga_code == 0
            and bga_data.get("connections_routed") == 1
            and bga_data.get("partial_vias_placed", 0) >= 1
            and bad_code == 64
        ),
        "stderr_tail": bga_err[-200:],
    }
    return checks


def build_promotion_decisions(rows):
    """Build explicit promotion decisions. No unsafe option is promoted to default."""
    modes = [
        ("partial_vias", "--allow-partial-vias / --via-span", "Requires explicit stackup drill-pair permission; original rules on all 29 boards forbid partial vias."),
        ("native_rules", ".kicad_pro / .kicad_dru project rules", "Active through project-rule extraction and preflight; keep strict original-rule enforcement."),
        ("bus_corridors", "--bus-corridors", "Opt-in guidance mode; keep opt-in so default routing remains unchanged."),
        ("layer_guides", "--guide-layer / --guide-mode", "Opt-in designer intent; requires User.* guide geometry matched to nets."),
        ("qfn_escape", "--qfn-escape", "Opt-in QFN under-pad escape; keep opt-in until positive multi-board gains justify promotion."),
        ("permitted_swaps", "--pin-swap", "Requires explicit caller-declared swap groups and ECO back-annotation; never auto-promote."),
        ("audit_repairs", "--repair-hygiene", "Opt-in post-route copper edit gated by ImprovementGate; keep explicit."),
        ("saved_plan_replay", "--plan FILE", "Replay matches strict control deterministically; explicit workflow entry point."),
        ("fab_tier_standard", "--fab-tier standard", "Escalated relaxation under Item 173; causes original-rule DRC failures on incomplete boards and must never become default."),
    ]
    decisions = []
    for key, flag, reason in modes:
        fired_boards = []
        drc_fail_boards = []
        for r in rows:
            m = r.get("modes", {}).get(key) or r.get("escalated_trials", {}).get(key)
            if not m:
                continue
            if m.get("fired"):
                fired_boards.append(r["board"])
            if (m.get("new_drc_count") or 0) > 0 or (m.get("class_width_issues") or 0) > 0:
                drc_fail_boards.append(r["board"])
        decisions.append({
            "mode": key,
            "flag": flag,
            "promoted_to_default": False,
            "fired_on_boards": len(fired_boards),
            "original_rule_failures": len(drc_fail_boards),
            "failed_boards": drc_fail_boards,
            "rationale": reason,
        })
    return decisions


def render_markdown_report(payload):
    """Render an ASD-STE100 Markdown report for bench/sweeps/2026-12-20_item182-optional-modes/README.md."""
    prov = payload["provenance"]
    rows = payload["boards"]
    lines = [
        "# Item 182. Optional routing modes and audit verdicts on all 29 boards",
        "",
        "## Provenance",
        "",
        f"- Commit: `{prov['commit']}`",
        f"- KiCad CLI version: `{prov['kicad_version']}` (zero SWIG, no `pcbnew` import)",
        f"- Router binary SHA-256: `{prov['router_sha256']}`",
        f"- Threads: `{prov['threads']}`",
        f"- Page mode: `{prov['page_mode']}` (no `--large-pages`)",
        f"- PC slot: `{prov['pc_slot']}` (this report makes no wall-clock speed claims)",
        f"- Boards checked: `{len(rows)}` (8 KiCad demos + 21 KRT boards)",
        "",
        "## Strict control and optional mode summary across all 29 boards",
        "",
        "| Suite | Board | L | Strict KiCad | Strict Vias | Strict Exp | Strict DRC | Native Rules / Audit | Plan Replay | Bus Corridors | Layer Guides | QFN Escape | Partial Vias (Strict) | Audit Repair | Item 173 |",
        "|---|---|---:|---:|---:|---:|---:|---|---|---|---|---|---|---|---|",
    ]
    for r in rows:
        sc = r["strict_control"]
        m = r["modes"]
        layers = r["capabilities"]["layer_count"]
        k_str = f"{sc['kicad_routed']}/{sc['kicad_total']}"
        if sc.get("off_board"):
            k_str += f" (+{sc['off_board']} off)"
        plan_cell = "match" if m["saved_plan_replay"].get("ses_identical_to_control") else m["saved_plan_replay"].get("applicability")
        bus_m = m["bus_corridors"]
        bus_cell = (
            f"fired ({bus_m.get('bus_clusters_planned', 0)}c, {bus_m['kicad_routed']}/{bus_m['kicad_total']}, {bus_m['new_drc_count']} DRC)"
            if bus_m.get("fired") else bus_m["applicability"]
        )
        g_m = m["layer_guides"]
        g_cell = f"fired ({g_m.get('guide_polylines_applied', 0)}, {g_m['new_drc_count']} DRC)" if g_m.get("fired") else g_m["applicability"]
        q_m = m["qfn_escape"]
        q_cell = f"fired ({q_m['kicad_routed']}/{q_m['kicad_total']}, {q_m['new_drc_count']} DRC)" if q_m.get("fired") else q_m["applicability"]
        pv_cell = m["partial_vias"]["applicability"]
        rep_m = m["audit_repairs"]
        rep_cell = f"repaired ({rep_m['new_drc_count']} DRC)" if rep_m.get("fired") else f"no-op ({rep_m['new_drc_count']} DRC)"
        lines.append(
            f"| {r['suite']} | `{r['board']}` | {layers} | {k_str} | {sc['vias']} | {sc['expansions']} | "
            f"{sc['new_drc_count']} | {m['native_rules'].get('kicad_routed')}/{m['native_rules'].get('kicad_total')} (`{m['native_rules'].get('audit_verdict')}`, {m['native_rules'].get('new_drc_count')} DRC) | {plan_cell} | {bus_cell} | {g_cell} | "
            f"{q_cell} | {pv_cell} | {rep_cell} | `{sc['item173_outcome']}` |"
        )

    fb_rows = [r for r in rows if r["board"].startswith("fb_t2q")]
    if fb_rows:
        lines.extend([
            "",
            "## The four `fb_t2q` variants and native project rules",
            "",
            "| Board | Net Classes | Patterns | Strict KiCad | Strict DRC | Class Width Issues | Bus Corridors | Plan Replay |",
            "|---|---:|---:|---:|---:|---:|---|---|",
        ])
        for r in fb_rows:
            sc = r["strict_control"]
            nr = r["modes"]["native_rules"]
            bc = r["modes"]["bus_corridors"]
            pr = r["modes"]["saved_plan_replay"]
            lines.append(
                f"| `{r['board']}` | {nr['net_classes']} | {nr['netclass_patterns']} | "
                f"{sc['kicad_routed']}/{sc['kicad_total']} | {sc['new_drc_count']} | {sc['class_width_issues']} | "
                f"{bc['applicability']} ({bc['kicad_routed']}/{bc['kicad_total']}, {bc['new_drc_count']} DRC) | "
                f"{'match' if pr.get('ses_identical_to_control') else pr['applicability']} |"
            )

    qfn_rows = [r for r in rows if r["capabilities"]["qfn_footprints"]]
    if qfn_rows:
        lines.extend([
            "",
            "## QFN package boards and `--qfn-escape`",
            "",
            "| Board | L | QFN Parts | Applicability | Strict KiCad | QFN Escape KiCad | Vias Delta | DRC Delta | Notes |",
            "|---|---:|---|---|---:|---:|---:|---:|---|",
        ])
        for r in qfn_rows:
            sc = r["strict_control"]
            qm = r["modes"]["qfn_escape"]
            dv = (qm["vias"] - sc["vias"]) if (qm.get("vias") is not None and sc.get("vias") is not None) else 0
            dd = qm.get("new_drc_count", 0) - sc["new_drc_count"]
            note_txt = "; ".join(qm.get("qfn_notes", [])) or "none"
            lines.append(
                f"| `{r['board']}` | {r['capabilities']['layer_count']} | {', '.join(r['capabilities']['qfn_footprints'][:4])} | "
                f"`{qm['applicability']}` | {sc['kicad_routed']}/{sc['kicad_total']} | "
                f"{qm.get('kicad_routed')}/{qm.get('kicad_total')} | {dv:+d} | {dd:+d} | {note_txt} |"
            )

    esc_rows = [r for r in rows if r.get("escalated_trials")]
    if esc_rows:
        lines.extend([
            "",
            "## Escalated trials reported separately (Item 173 separation)",
            "",
            "These trials relax original board rules (explicit partial via spans on through-only stackups or `--fab-tier standard`).",
            "No escalated trial that fails original-rule KiCad DRC or class-width checks counts as a clean win.",
            "",
            "| Board | Trial | Fired | KiCad Routed | Partial/Micro Vias | New Orig DRC | Class Width | Item 173 Outcome |",
            "|---|---|---|---:|---:|---:|---:|---|",
        ])
        for r in esc_rows:
            for tname, tm in sorted(r["escalated_trials"].items()):
                pv_txt = f"{tm.get('partial_vias_placed', 0)}/{tm.get('microvias_placed', 0)}" if tname == "explicit_via_spans" else "-"
                lines.append(
                    f"| `{r['board']}` | `{tname}` | {tm['fired']} | {tm.get('kicad_routed')}/{tm.get('kicad_total')} | "
                    f"{pv_txt} | {tm.get('new_drc_count')} | {tm.get('class_width_issues')} | `{tm.get('item173_outcome')}` |"
                )

    lines.extend(["", "## Audit verdict reconciliation and discrepancies", ""])
    any_disc = False
    for r in rows:
        all_d = []
        for d in r["strict_control"].get("discrepancies", []):
            all_d.append(f"strict_control: {d}")
        for mname, m in r["modes"].items():
            for d in m.get("discrepancies", []):
                all_d.append(f"{mname}: {d}")
        for ename, em in r.get("escalated_trials", {}).items():
            for d in em.get("discrepancies", []):
                all_d.append(f"{ename}: {d}")
        if all_d:
            any_disc = True
            lines.append(f"- `{r['board']}`: " + " | ".join(all_d))
    if not any_disc:
        lines.append("All 29 strict controls agreed between router counts, audit verdicts, refilled connectivity, and original-rule KiCad DRC.")

    lines.extend([
        "",
        "### Root causes of discrepancies",
        "",
        "1. **Item 164 input-eligibility refusals (`esp_prog`, `glasgow_revC`, `orangecrab_ext_pll`, `ulx3s`, `watchy`):** "
        "Each upstream KRT board contains duplicate component reference designators (`Ref*`, `REF**`, `G***`, `EMARD`, `TP4`). "
        "HyperRoute refuses routing cleanly with exit `1` and refusal code `input.nets` before writing copper.",
        "2. **Multi-pad pin count offset (`tigard`, `rp2350_fpga_eensy_prePlane`):** "
        "`tigard` shows a constant +21 pin-entry offset (`298/311` router vs `277/290` KiCad; both show 13 open connections) and "
        "`rp2350_fpga_eensy_prePlane` shows a constant +14 offset (`166/241` vs `152/227`; both show 75 open connections) because "
        "KiCad merges repeated footprint pads while DSN exports individual pin entries. `rp2350_fpga_eensy_prePlane` also shows 9 `hole_clearance` "
        "findings under zero-SWIG DSN export (`kicad_noswig.py`) because the DSN of that run had no hole clearance keepouts (corrected by item 223).",
        "3. **`multichannel_mixer-unrouted`:** Router routes 160/160 on-board connections (+40 off-board excluded by Item 36), "
        "while the DSN of that run had drawing layers as copper, which left 17 connections open (corrected by item 136). Native `--pcb-in` audit reports `drc-failed` "
        "from 39 pre-existing violations on the input board, whereas relative KiCad DRC shows 0 new violations.",
        "4. **Native `.kicad_dru` / `--pcb-in` timing on dense boards (`video`, `fb_t2q_*`, `rp2350`, `tigard`, `haasoscope`):** "
        "Passing `--pcb-in` compiles and runs `DruRuleEngine` on every edge query, hitting the bounded timeout on dense boards; "
        "`preflight` still succeeded on all 29 boards and DSN-only strict control stayed within budget.",
        "5. **Item 173 escalated trials (`--fab-tier standard`, explicit partial via spans):** "
        "Every `--fab-tier standard` run that triggered escalation (`interf_u`, `StickHub`, `fb_t2q_human`, `haasoscope_pro_max_test`, `tigard`) "
        "failed original-rule KiCad DRC or class-width checks (`48`, `161`, `1` class-width, `389`, and `222` findings) and is classified "
        "`escalated_original_rule_fail`. No escalated trial is counted as a clean win, and zero optional modes are promoted to default.",
        "",
        "## Controlled negative, determinism, and ECO checks",
        "",
    ])
    for cname, cdata in sorted(payload.get("controlled_checks", {}).items()):
        lines.append(f"- `{cname}`: passed=`{cdata.get('passed')}` ({json.dumps(cdata, sort_keys=True)})")

    lines.extend([
        "",
        "## Promotion decisions",
        "",
        "| Mode | Option | Promoted | Fired Boards | Orig-Rule Failures | Rationale |",
        "|---|---|---|---:|---:|---|",
    ])
    for dec in payload.get("promotion_decisions", []):
        lines.append(
            f"| `{dec['mode']}` | `{dec['flag']}` | `{dec['promoted_to_default']}` | "
            f"{dec['fired_on_boards']} | {dec['original_rule_failures']} | {dec['rationale']} |"
        )
    lines.append("")
    return "\n".join(lines)


def main(argv=None):
    parser = argparse.ArgumentParser(description="Qualify optional routing modes on all 29 boards (zero-SWIG).")
    parser.add_argument("--router", required=True, help="Path to hyperroute executable.")
    parser.add_argument("--out", required=True, help="Scratch working directory for intermediate files.")
    parser.add_argument("--json", required=True, help="Output JSON path (results.json).")
    parser.add_argument("--markdown", required=True, help="Output Markdown path (README.md).")
    parser.add_argument("--threads", type=int, default=4, help="Worker thread count for routing runs.")
    parser.add_argument("--route-timeout", type=int, default=600, help="Per-run timeout in seconds.")
    parser.add_argument("--boards", default="", help="Optional comma-separated glob filters on board names.")
    parser.add_argument("--lock-file", default="", help="Optional exclusive route lock file path.")
    parser.add_argument("--no-escalated", action="store_true", help="Skip separate Item 173 escalated trials.")
    parser.add_argument("--commit", default="", help="Git commit hash for provenance.")
    parser.add_argument("--resume", action="store_true", help="Reuse completed board rows already in --json.")
    args = parser.parse_args(argv)

    swig_before = "pcbnew" in sys.modules  # another tool in this process can have loaded it
    all_boards = discover_all_29_boards(ROOT)
    selected = all_boards
    if args.boards.strip():
        pats = [p.strip() for p in args.boards.split(",") if p.strip()]
        selected = [b for b in all_boards if any(fnmatch.fnmatch(b["board"], pat) for pat in pats)]
        if not selected:
            raise SystemExit(f"No boards matched filter: {args.boards}")

    os.makedirs(args.out, exist_ok=True)
    kicad_ver = kicad_cli_version()
    router_sha = sha256_file(args.router)

    prior_by_board = {}
    if args.resume and os.path.isfile(args.json):
        prior = _read_json(args.json, {})
        for r in prior.get("boards", []):
            if "board" in r:
                prior_by_board[r["board"]] = r

    def write_outputs(cur_rows, cur_controlled):
        payload = {
            "schema_version": 1,
            "item": 182,
            "provenance": {
                "date_utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
                "commit": args.commit or "unknown",
                "kicad_version": kicad_ver,
                "router_sha256": router_sha,
                "threads": args.threads,
                "page_mode": "ordinary",
                "pc_slot": "in use",
                "zero_swig": True,
            },
            "boards": cur_rows,
            "controlled_checks": cur_controlled,
            "promotion_decisions": build_promotion_decisions(cur_rows),
        }
        os.makedirs(os.path.dirname(os.path.abspath(args.json)), exist_ok=True)
        with open(args.json, "w", encoding="utf-8", newline="\n") as f:
            json.dump(payload, f, indent=2, sort_keys=True)
            f.write("\n")
        os.makedirs(os.path.dirname(os.path.abspath(args.markdown)), exist_ok=True)
        with open(args.markdown, "w", encoding="utf-8", newline="\n") as f:
            f.write(render_markdown_report(payload))

    rows = []
    with route_lock(args.lock_file):
        for idx, entry in enumerate(selected, 1):
            if entry["board"] in prior_by_board:
                print(f"[{idx}/{len(selected)}] reusing cached {entry['suite']}/{entry['board']}", flush=True)
                rows.append(prior_by_board[entry["board"]])
                continue
            print(f"[{idx}/{len(selected)}] qualifying {entry['suite']}/{entry['board']} ...", flush=True)
            row = qualify_board(
                entry,
                args.router,
                args.out,
                threads=args.threads,
                route_timeout=args.route_timeout,
                run_escalated=not args.no_escalated,
            )
            rows.append(row)
            write_outputs(rows, {})
        controlled = run_controlled_checks(args.router, all_boards, args.out)
        write_outputs(rows, controlled)

    assert swig_before or "pcbnew" not in sys.modules, "SWIG pcbnew module was imported unexpectedly"
    print(f"Wrote {len(rows)} board rows to {args.json} and {args.markdown}", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
