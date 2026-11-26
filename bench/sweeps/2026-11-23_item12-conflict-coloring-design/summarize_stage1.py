#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Aggregate and validate Stage 1 GitHub Actions results for plan item 12.

Consumes the real producer schemas emitted by:
  - tools/bench.py / tools/kicad_roundtrip.py (`stage1-<label>.json` list of rows, inline `router`
    report + separate `*.route.json`, `score`, `drc`, `new_violations`, `off_board`,
    `open_not_reported`, `class_width_issues`)
  - tools/determinism.py (`determinism-<label>.json`: `{"rows": [...], "failures": [...]}`)
  - `.github/workflows/item12-stage1-screen.yml` (`meta-<label>.json`: provenance, matched options,
    board/project/DRU hashes and project rules)

Fail-closed contract:
  - Exit code 1 (`status == "INVALID_EVIDENCE"`): missing/duplicate artifacts or boards, provenance
    or option/denominator mismatch, timed_out/stopped_early, off-board disagreement, unreported open
    nets, class-width issues, determinism failures or count mismatches, missing `--profile-nets` or
    bad tally invariants. Both `--md` and `--json` reports are ALWAYS written before returning 1.
  - Exit code 0 (`status in ("PASS_ADVANCE", "SCREEN_NO_ADVANCE")`): all evidence is valid and
    complete; per-candidate scientific triage decisions (`ADVANCE_TO_PC_TIMING` vs `DO_NOT_ADVANCE`)
    are reported with exact DRC signatures, per-net losses (router `unrouted_details[].missing` and
    KiCad `drc.unconnected_nets`), expansion ratios, and separate same-candidate (8w vs 1w) vs
    candidate-vs-default Amdahl sensitivity tables.

Usage:
  python3 summarize_stage1.py --in parts --context run-context.json --md stage1-summary.md --json stage1-summary.json
  In Actions the validator derives this identity from the event, checkout and independent build job.
"""
import argparse
import collections
import glob
import hashlib
from pathlib import Path
import heapq
import json
import os
import re
import sys
import subprocess

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools"))
import kicad_roundtrip as kr


VARIANTS = [
    ("default", -1),
    ("cc0", 0),
    ("cc1", 1),
    ("cc2", 2),
    ("cc3", 3),
    ("cc4", 4),
]
BOARDS = [
    "pic_programmer",
    "StickHub",
    "interf_u",
    "kit-dev-coldfire-xilinx_5213",
    "video",
]
DETERMINISM_BOARDS = [
    "pic_programmer",
    "StickHub",
    "interf_u",
]
SHORT = {
    "kit-dev-coldfire-xilinx_5213": "coldfire",
}
_NET_ESCAPES = {
    "{slash}": "/",
    "{space}": " ",
    "{colon}": ":",
    "{backslash}": "\\",
    "{dblquote}": '"',
    "{quote}": "'",
    "{lt}": "<",
    "{gt}": ">",
    "{tab}": "\t",
    "{return}": "\n",
    "{brace}": "{",
}
_SHA256_RE = re.compile(r"^[0-9a-fA-F]{64}$")
SCREENING_HEURISTIC_E8 = 5.5
CANONICAL_TARGET_WALL = 5.0
MAX_EXP_RATIO = 1.10


def plain_net_name(name):
    """Normalize KiCad {slash}-style escapes, matching tools/kicad_roundtrip.plain_net_name."""
    return re.sub(r"\{[a-z]+\}", lambda m: _NET_ESCAPES.get(m.group(0), m.group(0)), str(name))


def load_json(path):
    with open(path, encoding="utf-8") as f:
        return json.load(f)


def makespan(xs, workers, lpt=False):
    if not xs:
        return 0
    if lpt:
        xs = sorted(xs, reverse=True)
    if workers <= 0 or len(xs) <= workers:
        return max(xs)
    loads = [0] * workers
    heapq.heapify(loads)
    for c in xs:
        heapq.heappush(loads, heapq.heappop(loads) + c)
    return max(loads)


def router_unrouted_map(router_rep):
    """{plain_net_name: missing_count} from router report's unrouted_details[]."""
    out = {}
    for item in router_rep.get("unrouted_details") or []:
        if not isinstance(item, dict) or "net" not in item or "missing" not in item:
            continue
        name = plain_net_name(item["net"])
        out[name] = out.get(name, 0) + int(item["missing"])
    return out


def kicad_unconnected_map(drc_obj):
    """{plain_net_name: open_count} from KiCad DRC's unconnected_nets dict."""
    out = {}
    for k, v in (drc_obj.get("unconnected_nets") or {}).items():
        name = plain_net_name(k)
        out[name] = out.get(name, 0) + int(v)
    return out


def count(obj, key):
    value = obj[key]
    if type(value) is not int or value < 0:
        raise ValueError(f"{key} must be a nonnegative integer")
    return value


def baseline_violation(v):
    # Stripped-board pads retain their identities. Generated items can acquire fresh UUIDs
    # between exports. Use KiCad's description and location where it provides both.
    items = []
    for item in v["items"]:
        pos = item.get("pos")
        if isinstance(pos, dict) and item.get("description"):
            items.append(("location", item["description"], pos["x"], pos["y"]))
        else:
            items.append(("id", item["uuid"]))
    return v["type"], tuple(sorted(items))


def artifact_path(value, directory, filename):
    # The producer can write an absolute path or a path relative to its checkout.
    parts = Path(value.replace("\\", "/")).parts
    expected = directory.parts[-2:] + (filename,)
    if parts[-len(expected):] != expected:
        raise ValueError(f"producer path {value!r} does not identify {expected}")


def validate_board_evidence(row, directory, board, det_row, session_hashes, *, kicad_version="10.0.8"):
    """Reconcile each derived record with the independent artifact named by the workflow."""
    if row["router_kind"] != "hyperroute":
        raise ValueError("unexpected router kind")
    router = row["router"]
    artifact_path(router["input"], directory, board + ".dsn")
    artifact_path(router["output"], directory, board + ".ses")
    for key, suffix in (("unrouted_baseline", ".unrouted.drc.json"), ("drc", ".routed.drc.json")):
        filename = board + suffix
        raw = load_json(directory / filename)
        source = board + (".kicad_pcb" if key == "unrouted_baseline" else ".routed.kicad_pcb")
        if (raw["source"] != source or raw["kicad_version"] != kicad_version
                or raw["included_severities"] != ["error"] or raw["coordinate_units"] != "mm"):
            raise ValueError(f"{filename}: native DRC board, version, severity or units mismatch")
        artifact_path(row[key]["report"], directory, filename)
        violations, opens = raw["violations"], raw["unconnected_items"]
        if not isinstance(violations, list) or not isinstance(opens, list):
            raise ValueError(f"{filename}: invalid native DRC lists")
        summary = row[key]
        if not isinstance(summary["signatures"], list):
            raise ValueError(f"{key}: invalid DRC signatures")
        signatures = [kr.violation_signature(v) for v in violations]
        if (count(summary, "violations") != len(violations)
                or collections.Counter(summary["signatures"]) != collections.Counter(signatures)
                or summary["violation_types"] != dict(collections.Counter(v["type"] for v in violations))
                or count(summary, "unconnected") != len(opens)
                or summary["unconnected_nets"] != kr.open_nets(opens)):
            raise ValueError(f"{filename}: native DRC differs from {key}")
        if key == "unrouted_baseline":
            stripped_violations = collections.Counter(baseline_violation(v) for v in violations)
    if not isinstance(row["new_violations"], list):
        raise ValueError("invalid new_violations list")
    if collections.Counter(row["new_violations"]) != collections.Counter(
            kr.new_violations(row["drc"], row["unrouted_baseline"])):
        raise ValueError("new_violations differs from routed minus baseline DRC signatures")

    score = row["score"]
    missing = count(score, "connections") - count(score, "routed")
    excluded = count(row["off_board"], "connections")
    if (count(score, "unconnected") != missing or count(score, "off_board") != excluded
            or row["drc"]["unconnected"] != missing + excluded or "" in row["drc"]["unconnected_nets"]):
        raise ValueError("incomplete KiCad per-net evidence or inconsistent connection denominator")
    # Native DRC may cap the stripped board at 499 opens, notably on video and coldfire.
    # The connectivity score is counted independently. Only complete routed lists can be scored.
    stripped = row["unrouted_baseline"]
    total = score["connections"] + excluded
    if stripped["unconnected"] not in (total, min(499, total)):
        raise ValueError("stripped DRC disagrees with KiCad connection denominator")
    stripped_open_nets = stripped["unconnected_nets"] if stripped["unconnected"] == total else None

    # A DSN and the native board have independent denominators. The producer accounts for
    # each native open by net, including explicitly reported missing pins and off-board pads.
    for key, identifier in (("pins_not_found", "pin"), ("off_board_pads", "pad")):
        records = router[key]
        if not isinstance(records, list) or not all(isinstance(r.get("net"), str) and r["net"]
                                                   and isinstance(r.get(identifier), str) and r[identifier]
                                                   for r in records):
            raise ValueError(f"invalid {key} records")
    if row["pour_nets"] != []:
        raise ValueError("matched screen strips pours")
    off = row["off_board"]
    agreement = kr.off_board_agreement(off["pads"], router)
    if not agreement["router_agrees"] or any(off[k] != v for k, v in agreement.items()):
        raise ValueError("off-board pad reconciliation failed")
    native_pads = sorted((kr._pad_key(p["pad"]), p["net"]) for p in off["pads"])
    router_pads = sorted((kr._pad_key(p["pad"]), kr.plain_net_name(p["net"]))
                         for p in router["off_board_pads"])
    if native_pads != router_pads:
        raise ValueError("off-board pad/net inventory differs between KiCad and router")

    native_opens = row["drc"]["unconnected_nets"]
    off_nets = {net for _, net in native_pads}
    opens_on_off_nets = sum(n for net, n in native_opens.items() if net in off_nets)
    if excluded and opens_on_off_nets != excluded:
        # Only the board-wide exclusion count is available. On a mixed net it cannot
        # tell us which native opens the router still needs to explain.
        raise ValueError("cannot separate excluded and on-board native gaps by net")
    on_board = {net: n for net, n in native_opens.items() if not excluded or net not in off_nets}
    unexplained = kr.open_not_reported(on_board, {**router, "off_board_pads": []}, row["pour_nets"])
    if unexplained or row["open_not_reported"] != unexplained:
        raise ValueError(f"open_not_reported disagrees with native/router evidence: {unexplained}")

    details = router["unrouted_details"]
    if not isinstance(details, list) or not isinstance(router["unrouted_nets"], list):
        raise ValueError("missing router per-net lists")
    names = [d["net"] for d in details]
    if (any(not isinstance(n, str) or not n for n in names) or len(set(names)) != len(names)
            or sorted(names) != sorted(router["unrouted_nets"])
            or any(count(d, "missing") == 0 for d in details)
            or sum(d["missing"] for d in details) != count(router, "connections") - count(router, "connections_routed")):
        raise ValueError("incomplete router unrouted_details")
    expected_exit = 2 if details or router["pins_not_found"] else 0
    if type(row["router_exit"]) is not int or row["router_exit"] != expected_exit:
        raise ValueError("router_exit disagrees with unrouted connections and missing pins")
    session = (directory / (board + ".ses")).read_bytes()
    if session[:512].split(None, 4)[:4] != [b"(session", (board + ".ses").encode(), b"(base_design", (board + ".dsn)").encode()]:
        raise ValueError("saved SES names a different session or base design")
    digest = hashlib.sha256(session).hexdigest()
    if digest != session_hashes[board]:
        raise ValueError("saved SES differs from the session recorded after scoring")
    if det_row is not None and digest != det_row["sha256"]:
        raise ValueError("saved SES hash differs from determinism report")
    return stripped_violations, stripped["unconnected"], stripped_open_nets, native_pads, excluded


def diff_loss_maps(base_map, cand_map):
    """Return (lost_nets, gained_nets) dicts where cand has more/fewer missing connections."""
    lost = {}
    gained = {}
    for net in sorted(set(base_map) | set(cand_map)):
        b = base_map.get(net, 0)
        c = cand_map.get(net, 0)
        if c > b:
            lost[net] = c - b
        elif c < b:
            gained[net] = b - c
    return lost, gained


def validate_phase_totals(rep):
    for field in ("expansions", "searches"):
        total = sum(count(phase, field) for phase in rep["phases"])
        if total != count(rep, field):
            raise ValueError(f"sum of phase {field} ({total}) differs from router total ({rep[field]})")


def analyze_route_report(rep, mode):
    """Extract negotiation totals, conflict-graph stats, 8w LPT makespan (separating solo
    reroutes sequentially from parallel batch work), and strict tally invariants."""
    errors = []
    if not isinstance(rep, dict):
        return None, ["router report is not a JSON object"]
    phases = rep.get("phases")
    if not isinstance(phases, list):
        return None, ["router report missing 'phases' list"]

    validate_phase_totals(rep)
    neg = [p for p in phases if isinstance(p, dict) and str(p.get("phase", "")).startswith("negotiate ")]
    if not neg:
        errors.append("no negotiation phases recorded")

    if type(rep.get("stopped_early")) is not bool:
        raise ValueError("missing or malformed stopped_early flag")
    for key in ("expansions", "searches", "workers"):
        count(rep, key)
    neg_exp = sum(count(p, "expansions") for p in neg)
    tot_exp = int(rep.get("expansions", 0))
    tot_batches = sum(count(p, "batches") for p in neg)
    tot_batched_nets = sum(count(p, "batched_nets") for p in neg)
    tot_solo_exp = 0
    span_8_ord = 0
    span_8_lag = 0
    span_8_lpt = 0
    span_inf = 0
    sum_edges = 0
    sum_cut = 0
    max_edges = 0
    max_colors = 0
    fallback_passes = 0
    p2_colors = []
    prev_exp = {}
    stopped_early = bool(rep.get("stopped_early", False))

    for pi, p in enumerate(neg):
        pname = p.get("phase", f"negotiate {pi + 1}")
        cg = p.get("conflict_graph")
        if not isinstance(cg, dict):
            errors.append(f"{pname}: missing conflict_graph object")
            cg = {}
        edges = count(cg, "edges")
        cut = count(cg, "cut")
        colors = count(cg, "colors")
        fallback = cg["fallback"]
        if type(fallback) is not bool:
            raise ValueError(f"{pname}: malformed fallback flag")
        sum_edges += edges
        sum_cut += cut
        max_edges = max(max_edges, edges)
        max_colors = max(max_colors, colors)
        if fallback:
            fallback_passes += 1
        if pi > 0 and colors > 0:
            p2_colors.append(colors)

        if mode < 0:
            if edges != 0 or cut != 0 or colors != 0 or fallback:
                errors.append(f"{pname}: default mode had non-zero conflict_graph {cg}")
        else:
            if fallback:
                if edges != 0 or cut != 0 or colors != 0:
                    errors.append(f"{pname}: fallback pass had non-zero conflict_graph counts {cg}")
            else:
                if cut < 0 or cut > edges:
                    errors.append(f"{pname}: invalid cut {cut} vs edges {edges}")
                if pi == 0 and (edges != 0 or cut != 0 or (not stopped_early and colors != 1)):
                    errors.append(f"{pname}: pass 1 expected edges=0 cut=0 colors=1, got {cg}")
                if pi > 0 and mode == 0 and cut != edges:
                    errors.append(f"{pname}: DSATUR cut {cut} != edges {edges}")
                if pi > 0 and mode == 1 and (colors != 1 or cut != 0):
                    errors.append(f"{pname}: K=1 expected colors=1 cut=0, got {cg}")
                if pi > 0 and mode >= 2 and colors > mode:
                    errors.append(f"{pname}: colors {colors} > K={mode}")
                if not stopped_early and colors != int(p.get("batches", 0)):
                    errors.append(f"{pname}: colors {colors} != batches {p.get('batches')}")

        cols = p.get("net_columns")
        nets = p.get("nets")
        batched_nets = int(p.get("batched_nets", 0))
        if count(p, "at_once_nets") != 0:
            errors.append(f"{pname}: first-pass-at-once was active outside the matched options")
        if count(p, "pool_tasks") != count(p, "batched_nets") or count(p, "pool_stolen") > batched_nets:
            errors.append(f"{pname}: pool task counts disagree with batched_nets={batched_nets}")
        if batched_nets > 0 and (not isinstance(cols, list) or not isinstance(nets, list) or not cols or not nets):
            errors.append(f"{pname}: missing --profile-nets records (batched_nets={batched_nets})")
            e = int(p.get("expansions", 0))
            span_8_ord += e
            span_8_lag += e
            span_8_lpt += e
            span_inf += e
            continue

        if (nets or []) and not isinstance(nets, list):
            raise ValueError(f"{pname}: invalid net profile")
        if batched_nets == 0 and (nets or count(p, "batches") or count(p, "expansions")):
            errors.append(f"{pname}: empty batch has work or profiles")
        if cols and nets:
            required_cols = ("order", "net", "batch", "x0", "y0", "x1", "y1", "expansions", "solo_expansions")
            missing_cols = [c for c in required_cols if c not in cols]
            if len(cols) != len(set(cols)) or any(not isinstance(row, list) or len(row) != len(cols) for row in nets):
                raise ValueError(f"{pname}: duplicate columns or malformed net profile row")
            if missing_cols:
                errors.append(f"{pname}: net_columns missing {missing_cols}")
                continue
            ci = {c: i for i, c in enumerate(cols)}
            if len(nets) != batched_nets:
                errors.append(f"{pname}: len(nets)={len(nets)} != batched_nets={batched_nets}")
            by_batch = collections.defaultdict(list)
            net_exp_sum = 0
            for row in sorted(nets, key=lambda r: r[ci["order"]]):
                for key in ("order", "net", "batch", "expansions", "solo_expansions"):
                    if type(row[ci[key]]) is not int or row[ci[key]] < 0:
                        raise ValueError(f"{pname}: invalid {key} in net profile")
                par_e = row[ci["expansions"]]
                solo_e = int(row[ci["solo_expansions"]])
                nid = row[ci["net"]]
                # Note: --profile-nets records search window box, not pads/HPWL; pass-1 fallback
                # uses window box area as a proxy for the runtime's pads * round(hpwl).
                win_a = max(1, (row[ci["x1"]] - row[ci["x0"]] + 1) * (row[ci["y1"]] - row[ci["y0"]] + 1))
                if row[ci["order"]] >= batched_nets:
                    errors.append(f"{pname}: profile order outside the started batch range")
                est = prev_exp.get(nid, win_a)
                net_exp_sum += par_e + solo_e
                tot_solo_exp += solo_e
                by_batch[row[ci["batch"]]].append((row[ci["order"]], nid, par_e, solo_e, est))
            if net_exp_sum != int(p.get("expansions", 0)):
                errors.append(f"{pname}: sum(net exp)={net_exp_sum} != phase exp={p.get('expansions')}")
            batch_count = count(p, "batches")
            if (len(by_batch) != batch_count or any(b >= batch_count for b in by_batch)
                    or len({row[ci["net"]] for row in nets}) != len(nets)
                    or len({row[ci["order"]] for row in nets}) != len(nets)):
                errors.append(f"{pname}: profile batch, net or order identities disagree with started tasks")
            for g in by_batch.values():
                # Parallel batch work runs concurrently; deferred solo reroutes run sequentially
                # on worker 0 after the batch commits.
                g_par_ord = [par_e for _, _, par_e, _, _ in g]
                g_par_lag = [par_e for _, _, par_e, _, _ in sorted(g, key=lambda t: (-t[4], t[0]))]
                g_solo_seq = sum(solo_e for _, _, _, solo_e, _ in g)
                span_8_ord += makespan(g_par_ord, 8, lpt=False) + g_solo_seq
                span_8_lag += makespan(g_par_lag, 8, lpt=False) + g_solo_seq
                span_8_lpt += makespan(g_par_ord, 8, lpt=True) + g_solo_seq
                span_inf += (max(g_par_ord) if g_par_ord else 0) + g_solo_seq
            for row in nets:
                prev_exp[row[ci["net"]]] = int(row[ci["expansions"]]) + int(row[ci["solo_expansions"]])

    pred_8w_ord_raw = (neg_exp / span_8_ord) if span_8_ord else 0.0
    pred_8w_lag_raw = (neg_exp / span_8_lag) if span_8_lag else 0.0
    pred_8w_lpt_raw = (neg_exp / span_8_lpt) if span_8_lpt else 0.0
    pred_inf_raw = (neg_exp / span_inf) if span_inf else 0.0
    cut_pct_raw = (100.0 * sum_cut / sum_edges) if sum_edges else None

    info = {
        "passes": len(neg),
        "tot_exp": tot_exp,
        "neg_exp": neg_exp,
        "solo_exp": tot_solo_exp,
        "neg_batches": tot_batches,
        "avg_batch_size": round(tot_batched_nets / tot_batches, 2) if tot_batches else 0.0,
        "cg_edges_sum": sum_edges,
        "cg_cut_sum": sum_cut,
        "cg_cut_pct": round(cut_pct_raw, 1) if cut_pct_raw is not None else None,
        "cg_max_edges": max_edges,
        "cg_max_colors": max_colors,
        "cg_fallback_passes": fallback_passes,
        "cg_p2_colors": p2_colors,
        "pred_8w_ord_raw": pred_8w_ord_raw,
        "pred_8w_lag_raw": pred_8w_lag_raw,
        "pred_8w_lpt_raw": pred_8w_lpt_raw,
        "pred_inf_raw": pred_inf_raw,
        "pred_8w_ord": round(pred_8w_ord_raw, 2),
        "pred_8w_lag": round(pred_8w_lag_raw, 2),
        "pred_8w_lpt": round(pred_8w_lpt_raw, 2),
        "pred_inf": round(pred_inf_raw, 2),
        "stopped_early": stopped_early,
        "workers": rep.get("workers"),
        "connections": rep.get("connections"),
        "connections_routed": rep.get("connections_routed"),
        "searches": rep.get("searches"),
        "unrouted_map": router_unrouted_map(rep),
    }
    return info, errors


def cross_check_route_reports(inline_rep, file_rep, ctx):
    """Cross-check inline row['router'] against separate <board>.route.json artifact."""
    return [] if inline_rep == file_rep else [f"{ctx}: inline report differs from route.json"]


def find_variant_dir(root, label):
    for cand in (
        os.path.join(root, f"item12-stage1-{label}"),
        os.path.join(root, label),
        root,
    ):
        if os.path.isfile(os.path.join(cand, f"stage1-{label}.json")) or os.path.isfile(
            os.path.join(cand, f"meta-{label}.json")
        ):
            return cand
    return None


def validate_determinism(label, det, bench_rows_by_board):
    """Validate tools/determinism.py's real schema (`rows[]`, `failures`) and cross-check
    counts against the matched bench router reports."""
    errors = []
    parsed_rows = {}
    if not isinstance(det, dict):
        return parsed_rows, [f"{label}: determinism report is not a JSON object"]
    rows = det.get("rows")
    failures = det.get("failures")
    if not isinstance(rows, list) or not isinstance(failures, list):
        return parsed_rows, [f"{label}: determinism report missing 'rows' or 'failures' list"]
    if failures:
        errors.append(f"{label}: determinism failures: {'; '.join(str(x) for x in failures)}")

    seen = []
    for r in rows:
        if not isinstance(r, dict) or not isinstance(r.get("board"), str):
            errors.append(f"{label}: malformed determinism row {r!r}")
            continue
        b = r["board"]
        seen.append(b)
        if b in parsed_rows:
            errors.append(f"{label}: duplicate determinism row for {b}")
            continue
        parsed_rows[b] = r
        if r.get("ok") is not True:
            errors.append(f"{label}/{SHORT.get(b, b)}: determinism row ok={r.get('ok')!r}")
        sha = r.get("sha256")
        if not isinstance(sha, str) or not _SHA256_RE.match(sha):
            errors.append(f"{label}/{SHORT.get(b, b)}: determinism invalid sha256={sha!r}")
        for f in ("connections_routed", "expansions", "searches"):
            if not isinstance(r.get(f), int) or isinstance(r.get(f), bool):
                errors.append(f"{label}/{SHORT.get(b, b)}: determinism missing int '{f}'")
        bench_r = (bench_rows_by_board or {}).get(b)
        bench_rep = bench_r.get("router") if isinstance(bench_r, dict) else None
        if isinstance(bench_rep, dict):
            for f in ("connections_routed", "expansions", "searches"):
                if r.get(f) != bench_rep.get(f):
                    errors.append(
                        f"{label}/{SHORT.get(b, b)}: determinism {f}={r.get(f)} != bench router {bench_rep.get(f)}"
                    )

    expected = set(DETERMINISM_BOARDS)
    actual = set(parsed_rows)
    if actual != expected:
        missing = sorted(expected - actual)
        extra = sorted(actual - expected)
        if missing:
            errors.append(f"{label}: determinism missing boards {missing}")
        if extra:
            errors.append(f"{label}: determinism unexpected boards {extra}")
    return parsed_rows, errors


PINNED_PACKAGES = "ae141b87213936c3b8d472889a5ad0f48c2a652a"
PROVENANCE = ("checked_out_sha", "pr_head_sha", "pr_base_sha", "event_name", "ref",
              "run_id", "compiler", "binary_sha256")


def board_manifest(demos):
    """Read the five ordered screen inputs from the pinned demo package."""
    manifest = {}
    for name in BOARDS:
        stem = Path(demos, "stickhub" if name == "StickHub" else name, name)
        pcb = stem.with_suffix(".kicad_pcb")
        entry = {"board_sha256": hashlib.sha256(pcb.read_bytes()).hexdigest(),
                 "project_rules": kr.project_rules(str(pcb))}
        for key, suffix in (("project_sha256", ".kicad_pro"), ("dru_sha256", ".kicad_dru")):
            path = stem.with_suffix(suffix)
            entry[key] = hashlib.sha256(path.read_bytes()).hexdigest() if path.is_file() else None
        manifest[name] = entry
    return manifest


def manifest_digest(manifest):
    data = json.dumps(manifest, sort_keys=True, separators=(",", ":")).encode()
    return hashlib.sha256(data).hexdigest()


def validate_provenance(meta, expected):
    def sha(key, size):
        return re.fullmatch(rf"[0-9a-f]{{{size}}}", str(meta.get(key, ""))) is not None

    if (not sha("checked_out_sha", 40) or not sha("binary_sha256", 64)
            or not isinstance(meta.get("compiler"), str) or not meta["compiler"].strip()
            or not re.fullmatch(r"[1-9][0-9]*", str(meta.get("run_id", "")))
            or meta.get("kicad_version") != "10.0.8" or meta.get("kicad_packages_sha") != PINNED_PACKAGES):
        raise ValueError("invalid source, build, run or KiCad provenance")
    event = meta.get("event_name")
    ref = meta.get("ref", "")
    if event == "pull_request":
        if (not sha("pr_head_sha", 40) or not sha("pr_base_sha", 40)
                or meta["pr_head_sha"] != meta["checked_out_sha"] or not re.fullmatch(r"refs/pull/[0-9]+/merge", ref)):
            raise ValueError("invalid PR head/base/ref provenance")
    elif (event != "workflow_dispatch" or meta.get("pr_head_sha") != "" or meta.get("pr_base_sha") != ""
          or not re.fullmatch(r"refs/(heads|tags)/.+", ref)):
        raise ValueError("invalid dispatch provenance")
    if manifest_digest(meta.get("boards")) != expected.get("boards_sha256"):
        raise ValueError("board/project/rules provenance differs from the independent pinned demo manifest")
    for key in PROVENANCE:
        if key not in expected or meta[key] != expected[key]:
            raise ValueError(f"provenance mismatch on {key} against independent run context")


def hosted_context():
    # GitHub supplies the event, ref and run ID independently of the downloaded artifacts.
    # The producer and validator check out the immutable PR head (or the dispatch SHA).
    source = os.environ["STAGE1_SOURCE_SHA"]
    checkout = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=Path(__file__).resolve().parents[3],
                                       text=True).strip()
    if source != checkout:
        raise ValueError(f"summarizer checkout {checkout} differs from requested source {source}")
    event = os.environ["GITHUB_EVENT_NAME"]
    return {"checked_out_sha": source, "pr_head_sha": source if event == "pull_request" else "",
            "pr_base_sha": os.environ["STAGE1_BASE_SHA"], "event_name": event, "ref": os.environ["GITHUB_REF"],
            "run_id": os.environ["GITHUB_RUN_ID"], "compiler": os.environ["STAGE1_COMPILER"],
            "binary_sha256": os.environ["STAGE1_BINARY_SHA256"], "boards_sha256": os.environ["STAGE1_BOARDS_SHA256"]}


def summarize(indir, expected=None):
    """Load, validate, and summarize all Stage 1 variant artifacts. Returns (summary_dict, md_text, exit_code)."""
    evidence_errors = []
    if not isinstance(expected, dict) or not expected:
        evidence_errors.append("missing independent workflow context for source/build identity")
        expected = {}
    dirs = {}
    meta_by_var = {}
    rows_by_var = {}
    det_by_var = {}
    det_rows_by_var = {}
    file_rep_by_var = {}
    prof_by_var = {}
    stripped_baselines = {}

    for label, mode in VARIANTS:
        vdir = find_variant_dir(indir, label)
        if not vdir:
            evidence_errors.append(f"{label}: missing variant artifact directory")
            continue

        dirs[label] = Path(vdir) / "stage1-out" / label
        # 1. Provenance metadata
        meta_path = os.path.join(vdir, f"meta-{label}.json")
        if not os.path.isfile(meta_path):
            evidence_errors.append(f"{label}: missing meta-{label}.json")
        else:
            try:
                meta = load_json(meta_path)
            except (OSError, ValueError) as exc:
                evidence_errors.append(f"{label}: unreadable meta-{label}.json ({exc})")
                meta = None
            if isinstance(meta, dict):
                meta_by_var[label] = meta
                try:
                    validate_provenance(meta, expected)
                except (ValueError, TypeError, KeyError) as exc:
                    evidence_errors.append(f"{label}: {exc}")
                if meta.get("label") != label:
                    evidence_errors.append(f"{label}: meta.label={meta.get('label')!r} != {label!r}")
                if type(meta.get("conflict_color")) is not int or meta["conflict_color"] != mode:
                    evidence_errors.append(f"{label}: meta.conflict_color={meta.get('conflict_color')!r} != {mode}")
                if not meta.get("checked_out_sha"):
                    evidence_errors.append(f"{label}: meta.checked_out_sha missing")
                if not meta.get("kicad_version"):
                    evidence_errors.append(f"{label}: meta.kicad_version missing")
                want_opts = ["--profile-nets", "--max-scratch-mb", "8192", "--conflict-color", str(mode)]
                if meta.get("matched_options") != want_opts:
                    evidence_errors.append(f"{label}: meta.matched_options={meta.get('matched_options')!r} != {want_opts!r}")
                if meta.get("determinism_options") != want_opts:
                    evidence_errors.append(
                        f"{label}: meta.determinism_options={meta.get('determinism_options')!r} != {want_opts!r}"
                    )
                bmeta = meta.get("boards")
                if not isinstance(bmeta, dict) or set(bmeta) != set(BOARDS):
                    evidence_errors.append(f"{label}: meta.boards must list exact 5 boards")
                else:
                    for b in BOARDS:
                        bm = bmeta[b] if isinstance(bmeta[b], dict) else {}
                        if (not isinstance(bm.get("project_rules"), list)
                                or not all(isinstance(arg, str) for arg in bm["project_rules"])
                                or any(key not in bm or (bm[key] is not None and not _SHA256_RE.fullmatch(str(bm[key])))
                                       for key in ("project_sha256", "dru_sha256"))):
                            evidence_errors.append(f"{label}/{b}: incomplete project/DRU/rules provenance")
                        if not isinstance(bm.get("board_sha256"), str) or not _SHA256_RE.match(bm["board_sha256"]):
                            evidence_errors.append(f"{label}/{SHORT.get(b, b)}: invalid meta board_sha256")
            else:
                evidence_errors.append(f"{label}: meta-{label}.json is not a JSON object")

        # 2. Bench results (exact 5 boards, no silent duplicate overwrite)
        stage_path = os.path.join(vdir, f"stage1-{label}.json")
        if not os.path.isfile(stage_path):
            evidence_errors.append(f"{label}: missing stage1-{label}.json")
        else:
            try:
                bench_rows = load_json(stage_path)
            except (OSError, ValueError) as exc:
                evidence_errors.append(f"{label}: unreadable stage1-{label}.json ({exc})")
                bench_rows = None
            if not isinstance(bench_rows, list):
                evidence_errors.append(f"{label}: stage1-{label}.json must be a list of board rows")
            else:
                by_b = {}
                for r in bench_rows:
                    if not isinstance(r, dict) or not isinstance(r.get("board"), str):
                        evidence_errors.append(f"{label}: malformed bench row")
                        continue
                    b = r["board"]
                    if r.get("label") != label:
                        evidence_errors.append(f"{label}/{b}: bench row label {r.get('label')!r} differs from arm")
                    if b in by_b:
                        evidence_errors.append(f"{label}: duplicate bench row for board {b}")
                        continue
                    by_b[b] = r
                rows_by_var[label] = by_b
                missing_b = sorted(set(BOARDS) - set(by_b))
                extra_b = sorted(set(by_b) - set(BOARDS))
                if missing_b:
                    evidence_errors.append(f"{label}: stage1-{label}.json missing boards {missing_b}")
                if extra_b:
                    evidence_errors.append(f"{label}: stage1-{label}.json unexpected boards {extra_b}")

        # 3. Separate *.route.json files (detect duplicates, cross-check against inline router)
        file_rep_by_var[label] = {}
        route_paths = sorted(glob.glob(os.path.join(vdir, "**", "*.route.json"), recursive=True))
        for rpath in route_paths:
            bname = os.path.basename(rpath)[:-len(".route.json")]
            if bname not in BOARDS or Path(rpath).parent != dirs[label]:
                evidence_errors.append(f"{label}: unexpected route.json path for {bname}")
                continue
            if bname in file_rep_by_var[label]:
                evidence_errors.append(f"{label}: duplicate route.json for board {bname}")
                continue
            try:
                file_rep_by_var[label][bname] = load_json(rpath)
            except (OSError, ValueError) as exc:
                evidence_errors.append(f"{label}/{SHORT.get(bname, bname)}: unreadable route.json ({exc})")

        # 4. Determinism report (real producer schema)
        det_path = os.path.join(vdir, f"determinism-{label}.json")
        if not os.path.isfile(det_path):
            evidence_errors.append(f"{label}: missing determinism-{label}.json")
        else:
            try:
                det = load_json(det_path)
            except (OSError, ValueError) as exc:
                evidence_errors.append(f"{label}: unreadable determinism-{label}.json ({exc})")
                det = None
            drows, derrs = validate_determinism(label, det, rows_by_var.get(label))
            evidence_errors.extend(derrs)
            if isinstance(det, dict):
                det_by_var[label] = det
                if not derrs:
                    det_rows_by_var[label] = drows

    # Cross-variant provenance identity check (all 6 variants must test identical code/KiCad/boards)
    if "default" in meta_by_var:
        ref_m = meta_by_var["default"]
        for label, _ in VARIANTS:
            if label == "default" or label not in meta_by_var:
                continue
            m = meta_by_var[label]
            for field in (*PROVENANCE, "kicad_version", "kicad_packages_sha"):
                if m.get(field) != ref_m.get(field):
                    evidence_errors.append(
                        f"{label}: provenance mismatch on {field} ({m.get(field)!r} != default {ref_m.get(field)!r})"
                    )
            ref_boards = ref_m["boards"] if isinstance(ref_m.get("boards"), dict) else {}
            cand_boards = m["boards"] if isinstance(m.get("boards"), dict) else {}
            for b in BOARDS:
                if cand_boards.get(b) != ref_boards.get(b):
                    evidence_errors.append(f"{label}/{SHORT.get(b, b)}: board hash/project_rules mismatch vs default")

    # Analyze every variant/board row and cross-check inline router vs route.json
    for label, mode in VARIANTS:
        prof_by_var[label] = {}
        for board in BOARDS:
            short = SHORT.get(board, board)
            r = (rows_by_var.get(label) or {}).get(board)
            frep = (file_rep_by_var.get(label) or {}).get(board)
            if not r:
                continue
            if "error" in r:
                evidence_errors.append(f"{label}/{short}: bench row error: {r['error']}")
                continue
            if r.get("timed_out") is not False:
                evidence_errors.append(f"{label}/{short}: timed_out=true")
            if r.get("router_exit") not in (0, 2):
                evidence_errors.append(f"{label}/{short}: unexpected router_exit={r.get('router_exit')!r}")
            sc = r.get("score")
            if not isinstance(sc, dict) or not isinstance(sc.get("routed"), int) or not isinstance(sc.get("connections"), int):
                evidence_errors.append(f"{label}/{short}: missing/malformed score")
            drc_obj = r.get("drc")
            if (
                not isinstance(drc_obj, dict)
                or not isinstance(drc_obj.get("violations"), int)
                or not isinstance(drc_obj.get("unconnected"), int)
                or not isinstance(drc_obj.get("unconnected_nets"), dict)
            ):
                evidence_errors.append(f"{label}/{short}: missing/malformed drc object")
            if not isinstance(r.get("new_violations"), list):
                evidence_errors.append(f"{label}/{short}: missing new_violations list")
            ob = r.get("off_board")
            if not isinstance(ob, dict) or ob.get("router_agrees") is not True:
                evidence_errors.append(
                    f"{label}/{short}: off_board.router_agrees={ob.get('router_agrees') if isinstance(ob, dict) else None!r}"
                )
            if r.get("open_not_reported") != []:
                evidence_errors.append(f"{label}/{short}: open_not_reported={r.get('open_not_reported')}")
            if r.get("class_width_issues") != []:
                evidence_errors.append(f"{label}/{short}: class_width_issues={r.get('class_width_issues')}")

            inline_rep = r.get("router")
            if not isinstance(inline_rep, dict):
                evidence_errors.append(f"{label}/{short}: missing inline router report")
                rep_to_use = frep
            else:
                rep_to_use = inline_rep
                if frep is None:
                    evidence_errors.append(f"{label}/{short}: missing separate {board}.route.json artifact")
                else:
                    evidence_errors.extend(cross_check_route_reports(inline_rep, frep, f"{label}/{short}"))

            try:
                baseline = validate_board_evidence(r, dirs[label], board, det_rows_by_var.get(label, {}).get(board),
                                                   meta_by_var[label]["session_sha256"],
                                                   kicad_version=meta_by_var[label]["kicad_version"])
                if label == "default":
                    stripped_baselines[board] = baseline
                elif board in stripped_baselines and baseline != stripped_baselines[board]:
                    raise ValueError("stripped native DRC baseline differs from default")
                pinfo, perrs = analyze_route_report(rep_to_use, mode)
            except (OSError, KeyError, IndexError, TypeError, ValueError, AttributeError, OverflowError) as exc:
                evidence_errors.append(f"{label}/{short}: invalid board evidence ({exc})")
                # Keep every other row available to both reports.
                rows_by_var[label][board] = {"error": str(exc)}
                continue
            else:
                if pinfo is not None:
                    prof_by_var[label][board] = pinfo
                    if pinfo["stopped_early"]:
                        evidence_errors.append(f"{label}/{short}: stopped_early=true")
                for e in perrs:
                    evidence_errors.append(f"{label}/{short}: {e}")

    base_rows = rows_by_var.get("default", {})
    base_prof = prof_by_var.get("default", {})

    summary = {
        "status": "INVALID_EVIDENCE",
        "meta": meta_by_var,
        "expected_run": expected,
        "determinism": det_by_var,
        "results": {},
        "sensitivity_video": {},
        "candidate_verdicts": {},
        "evidence_errors": evidence_errors,
    }

    md = []
    md.append("# Item 12 Stage 1 Screen: Exact Copper Stamp-Overlap K-Coloring")
    md.append("")
    md.append(
        "> **Scope note:** This GitHub Actions run is a **5-board functional, stamp-overlap coloring, "
        "and expansion screen** (matched options: `--profile-nets --max-scratch-mb 8192 --conflict-color N`). "
        "Wall-clock speed verdicts are **not** claimed from a 5-board cloud subset; PC wall-clock timing "
        "across all 8 demos and all 21 KRT boards runs only after the coordinator grants the PC slot."
    )
    md.append("")

    if meta_by_var:
        sample = meta_by_var.get("default") or next(iter(meta_by_var.values()))
        md.append(
            f"- **Checked-out commit:** `{sample.get('checked_out_sha', '?')}` "
            f"(PR head `{sample.get('pr_head_sha') or 'n/a'}`, PR base `{sample.get('pr_base_sha') or 'n/a'}`)"
        )
        md.append(
            f"- **KiCad:** `{sample.get('kicad_version', '?')}` "
            f"(`lfarrand/kicad-packages@{sample.get('kicad_packages_sha', '?')}`)"
        )
        md.append(f"- **Compiler:** `{sample.get('compiler', '?')}`")
        md.append("")

    # Table 1: Per-board functional, per-net preservation, and expansion comparison
    md.append("## 1. Five-Board Functional, Per-Net Preservation, Stamp-Overlap Coloring, and Expansion Screen")
    md.append("")
    md.append(
        "| Board | Variant | Routed (KiCad) | Δ KiCad | Δ Router | Lost Nets (Router / KiCad) | New DRC | "
        "Passes | Total Exp | Exp vs Default | Neg Exp Ratio | Avg Batch | Max Colors | Cut % | Fallback | "
        "Pred 8w Lag-LPT | Pred 8w Ora-LPT |"
    )
    md.append("|---|---|---:|---:|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|")

    for board in BOARDS:
        short = SHORT.get(board, board)
        b_def = base_rows.get(board)
        p_def = base_prof.get(board)
        def_sc = b_def.get("score") if (isinstance(b_def, dict) and "error" not in b_def) else None
        def_drc = b_def.get("drc") if (isinstance(b_def, dict) and "error" not in b_def) else None
        def_routed_k = def_sc.get("routed") if isinstance(def_sc, dict) else None
        def_conns_k = def_sc.get("connections") if isinstance(def_sc, dict) else None
        def_routed_r = p_def.get("connections_routed") if p_def else None
        def_conns_r = p_def.get("connections") if p_def else None
        def_tot_exp = p_def.get("tot_exp") if p_def else None
        def_neg_exp = p_def.get("neg_exp") if p_def else None
        def_unr_r = p_def.get("unrouted_map", {}) if p_def else {}
        def_unr_k = kicad_unconnected_map(def_drc) if isinstance(def_drc, dict) else {}

        for label, mode in VARIANTS:
            r = (rows_by_var.get(label) or {}).get(board)
            p = (prof_by_var.get(label) or {}).get(board)
            if not r:
                md.append(f"| {short} | `{label}` | *missing* | | | | | | | | | | | | | | |")
                continue
            if "error" in r or not isinstance(r.get("score"), dict) or not isinstance(r.get("drc"), dict):
                err = r.get("error", "incomplete row")
                md.append(f"| {short} | `{label}` | ERROR: {str(err)[:35]} | | | | | | | | | | | | | | |")
                continue

            sc = r["score"]
            drc_obj = r["drc"]
            routed_k = sc["routed"]
            conns_k = sc["connections"]
            routed_r = p["connections_routed"] if p else None
            conns_r = p["connections"] if p else None

            if label != "default":
                if def_conns_k is not None and conns_k != def_conns_k:
                    evidence_errors.append(
                        f"{label}/{short}: KiCad connection denominator {conns_k} != default {def_conns_k}"
                    )
                if def_conns_r is not None and conns_r is not None and conns_r != def_conns_r:
                    evidence_errors.append(
                        f"{label}/{short}: router connection denominator {conns_r} != default {def_conns_r}"
                    )

            d_routed_k = (routed_k - def_routed_k) if def_routed_k is not None else 0
            d_routed_r = (routed_r - def_routed_r) if (routed_r is not None and def_routed_r is not None) else 0
            new_viols = r.get("new_violations") or []
            drc_n = len(new_viols)

            cand_unr_r = p["unrouted_map"] if p else {}
            cand_unr_k = kicad_unconnected_map(drc_obj)
            # Detect KiCad's capped unconnected_items list (e.g. 499 cap on heavily unrouted boards).
            expected_open_k = max(0, conns_k - routed_k)
            kicad_unc_count = int(drc_obj.get("unconnected", 0))
            kicad_capped = sum(cand_unr_k.values()) < kicad_unc_count or kicad_unc_count < expected_open_k

            r_lost, r_gained = diff_loss_maps(def_unr_r, cand_unr_r) if label != "default" else ({}, {})
            k_lost, k_gained = diff_loss_maps(def_unr_k, cand_unr_k) if label != "default" else ({}, {})

            tot_exp = p["tot_exp"] if p else 0
            neg_exp = p["neg_exp"] if p else 0
            exp_ratio_raw = (tot_exp / def_tot_exp) if (def_tot_exp and tot_exp) else None
            neg_ratio_raw = (neg_exp / def_neg_exp) if (def_neg_exp and neg_exp) else None
            passes = p["passes"] if p else 0
            avg_b = p["avg_batch_size"] if p else 0.0
            max_c = p["cg_max_colors"] if p else 0
            fb_p = p["cg_fallback_passes"] if p else 0
            cut_pct = f"{p['cg_cut_pct']:.1f}%" if (p and p["cg_cut_pct"] is not None) else "-"
            pred_lag_raw = p["pred_8w_lag_raw"] if p else 0.0
            pred_lpt_raw = p["pred_8w_lpt_raw"] if p else 0.0
            pred_ord_raw = p["pred_8w_ord_raw"] if p else 0.0

            summary["results"].setdefault(label, {})[board] = {
                "routed_kicad": routed_k,
                "connections_kicad": conns_k,
                "delta_routed_kicad": d_routed_k,
                "routed_router": routed_r,
                "connections_router": conns_r,
                "delta_routed_router": d_routed_r,
                "router_lost_nets": r_lost,
                "router_gained_nets": r_gained,
                "kicad_lost_nets": k_lost,
                "kicad_gained_nets": k_gained,
                "kicad_unconnected_capped": kicad_capped,
                "new_drc": drc_n,
                "new_drc_signatures": new_viols,
                "passes": passes,
                "tot_exp": tot_exp,
                "exp_vs_default_raw": exp_ratio_raw,
                "exp_vs_default": round(exp_ratio_raw, 4) if exp_ratio_raw is not None else None,
                "neg_exp": neg_exp,
                "solo_exp": p["solo_exp"] if p else 0,
                "neg_exp_vs_default_raw": neg_ratio_raw,
                "neg_exp_vs_default": round(neg_ratio_raw, 4) if neg_ratio_raw is not None else None,
                "avg_batch_size": avg_b,
                "max_colors": max_c,
                "cg_fallback_passes": fb_p,
                "cut_pct": p["cg_cut_pct"] if p else None,
                "pred_8w_lag_raw": pred_lag_raw,
                "pred_8w_lpt_raw": pred_lpt_raw,
                "pred_8w_ord_raw": pred_ord_raw,
                "pred_8w_lag": round(pred_lag_raw, 2),
                "pred_8w_lpt": round(pred_lpt_raw, 2),
                "pred_8w_ord": round(pred_ord_raw, 2),
            }

            dk_str = f"{d_routed_k:+d}" if label != "default" else "0"
            dr_str = f"{d_routed_r:+d}" if label != "default" else "0"
            if label == "default":
                lost_str = "0 / 0" + (" (capped)" if kicad_capped else "")
            else:
                lost_str = f"{len(r_lost)} / {len(k_lost)}" + (" (capped)" if kicad_capped else "")
            er_str = f"{exp_ratio_raw:.3f}x" if exp_ratio_raw is not None else "-"
            nr_str = f"{neg_ratio_raw:.3f}x" if neg_ratio_raw is not None else "-"
            md.append(
                f"| {short} | `{label}` | {routed_k}/{conns_k} | {dk_str} | {dr_str} | {lost_str} | {drc_n} | "
                f"{passes} | {tot_exp:,} | {er_str} | {nr_str} | {avg_b:.1f} | {max_c} | {cut_pct} | {fb_p} | "
                f"{pred_lag_raw:.2f}x | {pred_lpt_raw:.2f}x |"
            )

    # Table 2: video Speedup Sensitivity (SEPARATING same-candidate 8w vs 1w from candidate vs default!)
    md.append("")
    md.append("## 2. `video` Negotiation Speedup Sensitivity (Same-Candidate 8w vs 1w, and Candidate vs Default)")
    md.append("")
    md.append(
        "Item 12's canonical speed bar is **>= 5.0x measured negotiation wall-clock speedup of the same "
        "candidate at 8 threads vs 1 thread on `video` on Lee's PC** (with total expansions `<= 1.10x`, "
        "no fewer routed connections, `0` new DRC). The tables below separate the two distinct comparisons "
        "(using unrounded floats for all threshold checks; deferred solo reroutes are modeled sequentially "
        "on worker 0 after each parallel batch, and pass-1 lagged-LPT uses search-window area as a proxy "
        "for the runtime's `pads * round(hpwl)` fallback):"
    )
    md.append("")
    md.append("### 2a. Same-candidate 8-worker vs 1-worker scaling: `W_same(s) = 1 / (s + (1 - s) / E_8)`")
    md.append("")
    md.append("| Variant | `E_8` (lag-LPT) | Heuristic (`E_8 >= 5.5x`) | `W_same` `s=0%` | `W_same` `s=3%` | `W_same` `s=5%` | `W_same` `s=8%` | Same-cand clears `5.0x` at `s=3%..5%`? |")
    md.append("|---|---:|---|---:|---:|---:|---:|---|")
    for label, _ in VARIANTS:
        v = (summary["results"].get(label) or {}).get("video")
        if not v or not v.get("pred_8w_lag_raw"):
            md.append(f"| `{label}` | - | - | - | - | - | - | - |")
            continue
        e8 = v["pred_8w_lag_raw"]
        rneg = v.get("neg_exp_vs_default_raw")
        ws_same = {s: 1.0 / (s + (1.0 - s) / e8) for s in (0.0, 0.03, 0.05, 0.08)}
        ws_def = (
            {s: 1.0 / (s + rneg * (1.0 - s) / e8) for s in (0.0, 0.03, 0.05, 0.08)}
            if rneg is not None
            else None
        )
        heur = e8 >= SCREENING_HEURISTIC_E8
        clears = (
            "both"
            if ws_same[0.05] >= CANONICAL_TARGET_WALL
            else ("s=3% only" if ws_same[0.03] >= CANONICAL_TARGET_WALL else "no")
        )
        summary["sensitivity_video"][label] = {
            "e8_lag_raw": e8,
            "r_neg_vs_default_raw": rneg,
            "passes_heuristic_5_5x": heur,
            "same_candidate_8w_vs_1w": {f"s{int(s*100)}": ws_same[s] for s in (0.0, 0.03, 0.05, 0.08)},
            "candidate_8w_vs_default_1w": (
                {f"s{int(s*100)}": ws_def[s] for s in (0.0, 0.03, 0.05, 0.08)} if ws_def else None
            ),
        }
        md.append(
            f"| `{label}` | {e8:.2f}x | {'yes' if heur else 'no'} | "
            f"{ws_same[0.0]:.2f}x | {ws_same[0.03]:.2f}x | {ws_same[0.05]:.2f}x | {ws_same[0.08]:.2f}x | {clears} |"
        )

    md.append("")
    md.append("### 2b. Candidate 8-worker vs `default` 1-worker net estimate: `W_vs_def(s) = 1 / (s + R_neg * (1 - s) / E_8)`")
    md.append("")
    md.append("| Variant | `R_neg` vs default | `E_8` (lag-LPT) | `W_vs_def` `s=0%` | `W_vs_def` `s=3%` | `W_vs_def` `s=5%` | `W_vs_def` `s=8%` |")
    md.append("|---|---:|---:|---:|---:|---:|---:|")
    for label, _ in VARIANTS:
        sv = summary["sensitivity_video"].get(label)
        if not sv or not sv.get("candidate_8w_vs_default_1w"):
            md.append(f"| `{label}` | - | - | - | - | - | - |")
            continue
        wd = sv["candidate_8w_vs_default_1w"]
        md.append(
            f"| `{label}` | {sv['r_neg_vs_default_raw']:.3f}x | {sv['e8_lag_raw']:.2f}x | "
            f"{wd['s0']:.2f}x | {wd['s3']:.2f}x | {wd['s5']:.2f}x | {wd['s8']:.2f}x |"
        )

    # Table 3: Determinism results (real producer schema)
    md.append("")
    md.append("## 3. Determinism (`pic_programmer`, `StickHub`, `interf_u`, 1 vs 8 workers)")
    md.append("")
    for label, _ in VARIANTS:
        drows = det_rows_by_var.get(label)
        det = det_by_var.get(label)
        if not det:
            md.append(f"- `{label}`: *missing determinism report*")
            continue
        fails = det.get("failures")
        if not isinstance(fails, list):
            fails = ["malformed determinism failures"]
        all_ok = (
            not fails
            and drows is not None
            and set(drows) == set(DETERMINISM_BOARDS)
            and all(drows[b].get("ok") is True for b in DETERMINISM_BOARDS)
        )
        if all_ok:
            parts = [
                f"{b}={drows[b]['sha256'][:10]} (routed {drows[b]['connections_routed']}, exp {drows[b]['expansions']:,})"
                for b in DETERMINISM_BOARDS
            ]
            md.append(f"- `{label}`: PASS ({'; '.join(parts)})")
        else:
            md.append(f"- `{label}`: FAIL ({'; '.join(str(x) for x in fails) or 'invalid/incomplete rows'})")

    # Section 4: Per-candidate triage verdicts (scientific screen, separate from evidence validity)
    md.append("")
    md.append("## 4. Per-Candidate Stage 1 Triage Decision")
    md.append("")
    advancing = []
    for label, _ in VARIANTS:
        if label == "default":
            continue
        reasons = []
        vres = summary["results"].get(label) or {}
        if set(vres) != set(BOARDS):
            reasons.append("incomplete board results")
        else:
            for board in BOARDS:
                short = SHORT.get(board, board)
                bv = vres[board]
                if bv["new_drc"] > 0:
                    sigs = ", ".join(str(s) for s in bv["new_drc_signatures"][:5])
                    reasons.append(f"{short}: {bv['new_drc']} new KiCad DRC ({sigs})")
                if bv["delta_routed_kicad"] < 0:
                    reasons.append(f"{short}: KiCad routed {bv['delta_routed_kicad']:+d} vs default")
                if bv["delta_routed_router"] < 0:
                    reasons.append(f"{short}: router routed {bv['delta_routed_router']:+d} vs default")
                if bv["router_lost_nets"]:
                    nets_s = ", ".join(f"{k}(+{v})" for k, v in sorted(bv["router_lost_nets"].items())[:6])
                    reasons.append(f"{short}: router per-net loss on {nets_s}")
                if bv["kicad_lost_nets"]:
                    nets_s = ", ".join(f"{k}(+{v})" for k, v in sorted(bv["kicad_lost_nets"].items())[:6])
                    reasons.append(f"{short}: KiCad per-net loss on {nets_s}")
                if bv["cg_fallback_passes"] > 0:
                    reasons.append(f"{short}: conflict-graph budget fallback on {bv['cg_fallback_passes']} passes")
            for big in ("video", "kit-dev-coldfire-xilinx_5213"):
                short = SHORT.get(big, big)
                er = vres[big]["exp_vs_default_raw"]
                if er is None or er > MAX_EXP_RATIO:
                    er_s = f"{er:.4f}x" if er is not None else "n/a"
                    reasons.append(f"{short}: total expansions {er_s} > {MAX_EXP_RATIO:.2f}x cap")
            vid_e8 = vres["video"]["pred_8w_lag_raw"]
            if vid_e8 < SCREENING_HEURISTIC_E8:
                reasons.append(f"video: predicted 8w lagged-LPT E_8={vid_e8:.3f}x < {SCREENING_HEURISTIC_E8:.1f}x heuristic")

        if evidence_errors:
            decision = "BLOCKED_INVALID_EVIDENCE"
        elif not reasons:
            decision = "ADVANCE_TO_PC_TIMING"
            advancing.append(label)
        else:
            decision = "DO_NOT_ADVANCE"
        summary["candidate_verdicts"][label] = {"decision": decision, "reasons": reasons}
        detail = "all Stage 1 functional, per-net, expansion, and heuristic bars cleared" if not reasons else "; ".join(reasons)
        md.append(f"- `{label}`: **{decision}** — {detail}")

    if evidence_errors:
        summary["status"] = "INVALID_EVIDENCE"
        exit_code = 1
        md.append("")
        md.append("## 5. Evidence / Harness Errors (Fail Closed -> Exit 1)")
        md.append("")
        for err in evidence_errors:
            md.append(f"- {err}")
    else:
        summary["status"] = "PASS_ADVANCE" if advancing else "SCREEN_NO_ADVANCE"
        exit_code = 0
        md.append("")
        md.append("## 5. Evidence Validation")
        md.append("")
        md.append(
            f"All provenance, option, denominator, KiCad DRC, determinism, inline-vs-file cross-check, "
            f"and `--profile-nets` / `conflict_graph` tally checks passed. Status: **`{summary['status']}`**."
        )

    return summary, "\n".join(md) + "\n", exit_code


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--in", dest="indir", required=True, help="Directory holding downloaded variant artifacts")
    ap.add_argument("--context", help="Independent run identity JSON for offline replay (hosted runs use Actions context)")
    ap.add_argument("--md", help="Write Markdown report here")
    ap.add_argument("--json", dest="out_json", help="Write combined JSON summary here")
    args = ap.parse_args(argv)

    try:
        expected = None
        if os.environ.get("STAGE1_SOURCE_SHA"):
            expected = hosted_context()
        elif args.context:
            expected = load_json(args.context)
    except (OSError, KeyError, ValueError, subprocess.CalledProcessError) as exc:
        expected = None
        print(f"Cannot establish independent workflow identity: {exc}", file=sys.stderr)
    summary, text, exit_code = summarize(args.indir, expected)
    print(text)
    if args.md:
        with open(args.md, "w", encoding="utf-8") as f:
            f.write(text)
    if args.out_json:
        with open(args.out_json, "w", encoding="utf-8") as f:
            json.dump(summary, f, indent=2)
            f.write("\n")
    return exit_code


if __name__ == "__main__":
    sys.exit(main())
