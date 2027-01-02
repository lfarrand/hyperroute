#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Score whole nets, independent pad connections, and CopperBench-style assertions (Plan item 50).

Provides fixed physical pad identities, separate denominators for DRC-clean complete nets and
independent clean pad connections, explicit execution status for missing/timed-out sessions,
per-net pad-group membership (for Plan item 52 / Step E3), and declarative assertion evaluation
with false-accept and false-refusal reporting.

Sub-commands:
  score-board     Score a KiCad stripped/routed board pair (or standalone board)
  score-bench     Score all boards from a tools/bench.py JSON + artifact directory
  score-snapshot  Score a saved pure-Python snapshot JSON (no KiCad required)
  check-assertions Evaluate CopperBench-style assertions against a saved score JSON

Clean-attribution rule (`CLEAN_ATTRIBUTION_POLICY = "net"`):
  A routable net is DRC-clean iff zero new DRC violations (routed minus baseline by
  `kicad_roundtrip.violation_signature`, with multiplicity) touch any item belonging to that net
  AND there are zero unattributed board-wide new DRC violations. Any new DRC violation attributed
  to a net invalidates that net's clean complete-net credit AND all of its clean independent
  connection credit (while retaining its raw connected count and per-net violation breakdown).
"""
import argparse
from collections import Counter, defaultdict
import json
import os
import re
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import kicad_roundtrip as rt  # noqa: E402
import session_copper as sc  # noqa: E402

SCHEMA_VERSION = 1
EXECUTION_STATUSES = ("ok", "missing_session", "timed_out", "failed", "no_output")
CLEAN_ATTRIBUTION_POLICY = "net"
SHORT_VIOLATION_TYPES = frozenset({"shorting_items"})
_ALIAS_SUFFIX = re.compile(r"^(.*)@(\d+)$")
_DRC_ITEM_NET = re.compile(r"\[(.*)\]")


def _norm_net(name):
    return rt.plain_net_name(name) if name else ""


def _norm_layers(layers):
    return sorted({str(layer) for layer in (layers or ()) if layer})


def pad_physical_key(pad):
    """Canonical physical tuple for a copper pad, independent of net order and Ref-PadNum."""
    return (
        str(pad.get("uuid") or ""),
        str(pad.get("ref") or ""),
        str(pad.get("pad_number") or ""),
        int(pad.get("x_nm", 0)),
        int(pad.get("y_nm", 0)),
        tuple(_norm_layers(pad.get("layers"))),
    )


def assign_physical_pad_ids(raw_pads):
    """Assign deterministic, collision-free `pad_id`s to physical pads.

    Uses the KiCad pad UUID directly when unique across the board. When a board reuses a pad
    UUID across copy-pasted footprints (for example `cap_chain.kicad_pcb`), disambiguates by
    footprint reference, pad number, exact nm coordinates, copper layer set, and deterministic
    occurrence index. Never collapses pads sharing `(ref, pad_number)`.

    Returns `(pads, id_by_index, stats)` where `pads` is canonically sorted by `pad_id`,
    `id_by_index` maps each input list index to its assigned `pad_id`, and `stats` reports
    `duplicate_uuid_groups` and `duplicate_ref_pad_groups`.
    """
    normalized = []
    uuid_counts = Counter()
    base_coord_counts = Counter()
    full_phys_counts = Counter()
    ref_pad_counts = Counter()

    for idx, raw in enumerate(raw_pads):
        uuid = str(raw.get("uuid") or "")
        ref = str(raw.get("ref") or "")
        pad_number = str(raw.get("pad_number") or "")
        x_nm = int(raw.get("x_nm", 0))
        y_nm = int(raw.get("y_nm", 0))
        layers = _norm_layers(raw.get("layers"))
        net = _norm_net(raw.get("net") or "")
        off_board = bool(raw.get("off_board", False))
        off_board_why = str(raw.get("off_board_why") or "")
        label = f"{ref}-{pad_number}" if (ref or pad_number) else uuid
        phys = (uuid, ref, pad_number, x_nm, y_nm, tuple(layers))
        entry = {
            "index": idx,
            "uuid": uuid,
            "ref": ref,
            "pad_number": pad_number,
            "x_nm": x_nm,
            "y_nm": y_nm,
            "layers": layers,
            "net": net,
            "off_board": off_board,
            "off_board_why": off_board_why,
            "label": label,
            "phys": phys,
        }
        normalized.append(entry)
        uuid_counts[uuid] += 1
        base_coord_counts[(uuid, ref, pad_number, x_nm, y_nm)] += 1
        full_phys_counts[phys] += 1
        if net and not off_board:
            ref_pad_counts[(ref, pad_number)] += 1

    # Assign occurrence ordinals in deterministic physical order so input list order cannot affect IDs.
    ordered = sorted(normalized, key=lambda e: (e["phys"], e["net"], e["off_board"], e["index"]))
    phys_seen = Counter()
    id_by_index = {}
    pads = []
    for e in ordered:
        uuid = e["uuid"]
        coord_key = (uuid, e["ref"], e["pad_number"], e["x_nm"], e["y_nm"])
        phys = e["phys"]
        if uuid and uuid_counts[uuid] == 1:
            pad_id = uuid
        elif base_coord_counts[coord_key] == 1:
            prefix = uuid or "no-uuid"
            pad_id = f"{prefix}@{e['ref']}:{e['pad_number']}@{e['x_nm']},{e['y_nm']}"
        elif full_phys_counts[phys] == 1:
            prefix = uuid or "no-uuid"
            layer_str = ",".join(e["layers"])
            pad_id = f"{prefix}@{e['ref']}:{e['pad_number']}@{e['x_nm']},{e['y_nm']}[{layer_str}]"
        else:
            occ = phys_seen[phys]
            phys_seen[phys] += 1
            prefix = uuid or "no-uuid"
            layer_str = ",".join(e["layers"])
            pad_id = f"{prefix}@{e['ref']}:{e['pad_number']}@{e['x_nm']},{e['y_nm']}[{layer_str}]#{occ}"

        id_by_index[e["index"]] = pad_id
        pads.append({
            "pad_id": pad_id,
            "uuid": uuid,
            "ref": e["ref"],
            "pad_number": e["pad_number"],
            "x_nm": e["x_nm"],
            "y_nm": e["y_nm"],
            "layers": e["layers"],
            "net": e["net"],
            "off_board": e["off_board"],
            "off_board_why": e["off_board_why"],
            "label": e["label"],
        })

    pads.sort(key=lambda p: p["pad_id"])
    stats = {
        "duplicate_uuid_groups": sum(1 for u, c in uuid_counts.items() if u and c > 1),
        "duplicate_ref_pad_groups": sum(1 for c in ref_pad_counts.values() if c > 1),
    }
    return pads, id_by_index, stats


def _alias_ancestors(pad_number):
    """Return nested `@N`-stripped ancestor pin names from most-specific to least-specific.

    For example, `"1@1@1"` yields `["1@1", "1"]`; `"1@1"` yields `["1"]`; `"1"` yields `[]`.
    """
    ancestors = []
    cur = str(pad_number)
    while True:
        m = _ALIAS_SUFFIX.match(cur)
        if not m or not m.group(1):
            break
        cur = m.group(1)
        ancestors.append(cur)
    return ancestors


def _split_pin_token(token, known_refs):
    """Split a pin reference `REF-PIN` against known footprint references, or return None."""
    if isinstance(token, (tuple, list)) and len(token) == 2:
        return str(token[0]), str(token[1])
    text = str(token)
    matches = []
    for i, ch in enumerate(text):
        if ch == "-":
            ref, pin = text[:i], text[i + 1:]
            if ref in known_refs and pin:
                matches.append((ref, pin))
    if len(matches) == 1:
        return matches[0]
    if len(matches) > 1:
        # Longest matching footprint reference if multiple splits exist.
        return max(matches, key=lambda rp: len(rp[0]))
    if "-" in text:
        ref, pin = text.split("-", 1)
        return ref, pin
    return None


def resolve_net_pad_aliases(pads, net_pin_lists):
    """Order-independent net-to-physical-pad binding with nested-alias ambiguity detection.

    `pads` is a list of physical pad dicts (with `pad_id`, `ref`, `pad_number`, etc.; if
    `pad_id` is absent, `assign_physical_pad_ids` is applied first).
    `net_pin_lists` is a sequence of `(net_name, [pin_ref, ...])` pairs (or a dict
    `{net_name: [pin_ref, ...]}`), where each `pin_ref` is `"REF-PIN"` or `(ref, pin)`.

    Unlike order-dependent readers that assign an unlisted nested alias like `K@1@1` to
    whichever net naming `K` or `K@1` happens to be iterated first, this collects ALL candidate
    owners across ALL nets before assigning anything and reports every conflict/ambiguity
    identically regardless of net order.
    """
    if pads and "pad_id" not in pads[0]:
        pads, _, _ = assign_physical_pad_ids(pads)
    else:
        pads = sorted(pads, key=lambda p: p["pad_id"])

    items = list(net_pin_lists.items()) if isinstance(net_pin_lists, dict) else list(net_pin_lists)
    known_refs = {p["ref"] for p in pads}

    # Collect every explicit (ref, pin) -> set of claiming nets, independent of net order.
    explicit_claims = defaultdict(set)
    unknown_tokens = []
    for net_raw, tokens in items:
        net = _norm_net(net_raw)
        for tok in tokens:
            parsed = _split_pin_token(tok, known_refs)
            if parsed is None:
                unknown_tokens.append({"net": net, "token": str(tok)})
                continue
            explicit_claims[parsed].add(net)

    assignments = {}
    unassigned = []
    ambiguities = []

    for p in pads:
        pid = p["pad_id"]
        key = (p["ref"], p["pad_number"])
        direct_nets = sorted(explicit_claims.get(key, ()))

        if direct_nets:
            if len(direct_nets) > 1:
                ambiguities.append({
                    "kind": "multi_net_explicit",
                    "pad_id": pid,
                    "ref": p["ref"],
                    "pad_number": p["pad_number"],
                    "candidate_nets": direct_nets,
                    "reason": f"pad {p['label']} explicitly claimed by multiple nets",
                })
                continue
            # Deterministic order-invariant assignment: if only one net names (ref, pad_number),
            # every physical pad with that label gets that net without collapsing physical pad IDs.
            assignments[pid] = direct_nets[0]
            continue

        # Pad was not explicitly listed: check nested `@N` ancestors across ALL nets.
        ancestors = _alias_ancestors(p["pad_number"])
        matched_ancestors = []
        candidate_nets = set()
        for anc in ancestors:
            nets = sorted(explicit_claims.get((p["ref"], anc), ()))
            if nets:
                matched_ancestors.append({"ancestor": f"{p['ref']}-{anc}", "nets": nets})
                candidate_nets.update(nets)

        if len(candidate_nets) == 1:
            assignments[pid] = next(iter(candidate_nets))
        elif len(candidate_nets) > 1:
            ambiguities.append({
                "kind": "ambiguous_nested_alias",
                "pad_id": pid,
                "ref": p["ref"],
                "pad_number": p["pad_number"],
                "candidate_nets": sorted(candidate_nets),
                "matched_ancestors": matched_ancestors,
                "reason": (
                    f"unlisted pad {p['label']} matches nested alias ancestors "
                    f"owned by different nets: {', '.join(sorted(candidate_nets))}"
                ),
            })
        else:
            unassigned.append(pid)

    ambiguities.sort(key=lambda a: (a["pad_id"], a["kind"], a["candidate_nets"]))
    unassigned.sort()
    unknown_tokens.sort(key=lambda u: (u["net"], u["token"]))
    return {
        "assignments": dict(sorted(assignments.items())),
        "unassigned": unassigned,
        "ambiguities": ambiguities,
        "unknown_tokens": unknown_tokens,
        "order_invariant": True,
    }


def apply_alias_resolution_to_snapshot(snapshot, net_pin_lists):
    """Apply order-independent netlist alias binding to a physical-pad snapshot.

    Returns `(resolved_snapshot, resolution)` where every physical pad gets its unambiguous
    resolved net (or `""` if unassigned or ambiguous — never assigned by net iteration order).
    """
    raw_pads = list(snapshot.get("pads") or [])
    if raw_pads and "pad_id" in raw_pads[0]:
        pads = [dict(p) for p in sorted(raw_pads, key=lambda p: p["pad_id"])]
    else:
        pads, _, _ = assign_physical_pad_ids(raw_pads)
    res = resolve_net_pad_aliases(pads, net_pin_lists)
    assignments = res["assignments"]
    for p in pads:
        p["net"] = assignments.get(p["pad_id"], "")
    resolved = dict(snapshot)
    resolved["pads"] = pads
    return resolved, res


def canonical_pad_groups(pad_ids, edges=()):
    """Compute canonical connected components of `pad_ids` under undirected `edges`.

    Result is a deterministically sorted list of sorted `pad_id` lists, invariant to edge
    order and pad input order.
    """
    unique_ids = sorted(set(pad_ids))
    parent = {u: u for u in unique_ids}

    def find(x):
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x

    for a, b in edges:
        if a in parent and b in parent:
            ra, rb = find(a), find(b)
            if ra != rb:
                if ra < rb:
                    parent[rb] = ra
                else:
                    parent[ra] = rb

    groups = defaultdict(list)
    for u in unique_ids:
        groups[find(u)].append(u)
    return sorted((sorted(g) for g in groups.values()), key=lambda g: g[0])


def _normalize_groups(pad_ids, raw_groups):
    """Canonicalize explicit pad groups and validate every on-board pad appears once."""
    expected = set(pad_ids)
    if raw_groups is None:
        return [[u] for u in sorted(expected)]
    seen = set()
    cleaned = []
    for g in raw_groups:
        members = sorted(u for u in g if u in expected)
        if not members:
            continue
        overlap = seen & set(members)
        if overlap:
            raise ValueError(f"pad(s) {sorted(overlap)} appear in multiple connected groups")
        seen.update(members)
        cleaned.append(members)
    # Any pad omitted from raw_groups is an isolated singleton component.
    for missing in sorted(expected - seen):
        cleaned.append([missing])
    cleaned.sort(key=lambda g: g[0])
    return cleaned


def diff_pad_groups(baseline_groups, routed_groups):
    """Compare baseline and routed pad groups of one net (directly feeds Plan item 52 / E3).

    Returns:
      - `joined_groups`: routed components that merge pads from >= 2 distinct baseline groups
      - `split_groups`: baseline components whose pads land in >= 2 distinct routed groups
      - `unchanged_groups`: baseline groups preserved verbatim as a routed component
    """
    base_sets = [frozenset(g) for g in baseline_groups]
    routed_sets = [frozenset(g) for g in routed_groups]
    routed_set_lookup = set(routed_sets)

    pad_to_base = {u: idx for idx, g in enumerate(baseline_groups) for u in g}
    pad_to_routed = {u: idx for idx, g in enumerate(routed_groups) for u in g}

    joined = []
    for rg in routed_groups:
        src_indices = sorted({pad_to_base[u] for u in rg if u in pad_to_base})
        if len(src_indices) >= 2:
            joined.append({
                "pad_ids": list(rg),
                "from_baseline_groups": [list(baseline_groups[i]) for i in src_indices],
                "joins_count": len(src_indices) - 1,
            })

    split = []
    for bg in baseline_groups:
        dst_indices = sorted({pad_to_routed[u] for u in bg if u in pad_to_routed})
        if len(dst_indices) >= 2:
            pieces = [sorted(u for u in bg if pad_to_routed.get(u) == di) for di in dst_indices]
            pieces.sort(key=lambda piece: piece[0])
            split.append({
                "baseline_pad_ids": list(bg),
                "split_into": pieces,
                "splits_count": len(pieces) - 1,
            })

    unchanged = [list(bg) for bg, bs in zip(baseline_groups, base_sets) if bs in routed_set_lookup]
    return {
        "joined_groups": joined,
        "split_groups": split,
        "unchanged_groups": unchanged,
    }


def load_drc_report(path):
    """Load a KiCad JSON DRC report (returns dict with `violations` and `unconnected_items`)."""
    with open(path, encoding="utf-8") as f:
        data = json.load(f)
    return dict(data, report=path)


def new_drc_violations(routed_drc, baseline_drc=None):
    """Return new DRC violation records (routed minus baseline by `violation_signature`)."""
    routed_list = list((routed_drc or {}).get("violations") or [])
    base_list = list((baseline_drc or {}).get("violations") or [])
    remaining = Counter(rt.violation_signature(v) for v in base_list)
    new_records = []
    for v in routed_list:
        sig = rt.violation_signature(v)
        if remaining.get(sig, 0) > 0:
            remaining[sig] -= 1
        else:
            new_records.append(v)
    return new_records


def _net_from_description(desc):
    m = _DRC_ITEM_NET.search(desc or "")
    if not m:
        return ""
    raw = m.group(1)
    if raw in ("", "<no net>", "no net"):
        return ""
    return _norm_net(raw)


def _pos_nm_from_drc_item(item):
    pos = item.get("pos")
    if isinstance(pos, dict) and "x" in pos and "y" in pos:
        return round(float(pos["x"]) * 1e6), round(float(pos["y"]) * 1e6)
    return None


def attribute_drc_violations(violations, item_nets=None, pad_records=None):
    """Deterministically attribute DRC violation records to affected nets.

    Resolution order per violation item:
      1. Explicit `item["net"]` if provided (synthetic/pre-resolved reports).
      2. `[<net>]` parsed from KiCad's item description via `plain_net_name`.
      3. Lookup of `item["uuid"]` in `item_nets` / `pad_records`, disambiguated by item
         position when a UUID is shared across footprints (e.g. `cap_chain`).

    A violation with items on multiple nets (such as a short or clearance error between Net A
    and Net B) is attributed to EVERY named net involved. A violation with no identifiable net
    is recorded under `unattributed` and conservatively invalidates board cleanliness.
    """
    uuid_entries = defaultdict(list)
    for uid, entries in (item_nets or {}).items():
        if isinstance(entries, str):
            uuid_entries[uid].append((_norm_net(entries), None, None))
        else:
            for e in entries:
                if isinstance(e, str):
                    uuid_entries[uid].append((_norm_net(e), None, None))
                else:
                    net_val = _norm_net(e[0])
                    x_val = e[1] if len(e) > 1 else None
                    y_val = e[2] if len(e) > 2 else None
                    uuid_entries[uid].append((net_val, x_val, y_val))
    for p in (pad_records or ()):
        if p.get("uuid") and p.get("net"):
            uuid_entries[p["uuid"]].append((_norm_net(p["net"]), p.get("x_nm"), p.get("y_nm")))

    by_net = defaultdict(list)
    unattributed = []
    by_type = Counter()
    shorts = 0

    for v in violations:
        vtype = str(v.get("type") or "unknown")
        by_type[vtype] += 1
        if vtype in SHORT_VIOLATION_TYPES:
            shorts += 1

        affected = set()
        for item in (v.get("items") or ()):
            net = _norm_net(item.get("net") or "") if item.get("net") else ""
            if not net:
                net = _net_from_description(item.get("description") or "")
            if not net:
                uid = str(item.get("uuid") or "")
                cands = [c for c in uuid_entries.get(uid, ()) if c[0]]
                unique_nets = sorted({c[0] for c in cands})
                if len(unique_nets) == 1:
                    net = unique_nets[0]
                elif len(unique_nets) > 1:
                    pos = _pos_nm_from_drc_item(item)
                    if pos is not None:
                        px, py = pos
                        best = min(
                            (c for c in cands if c[1] is not None and c[2] is not None),
                            key=lambda c: abs(c[1] - px) + abs(c[2] - py),
                            default=None,
                        )
                        if best is not None and abs(best[1] - px) + abs(best[2] - py) <= 10_000:
                            net = best[0]
            if net:
                affected.add(net)

        if affected:
            for net in sorted(affected):
                by_net[net].append(v)
        else:
            unattributed.append(v)

    return {
        "by_net": {k: by_net[k] for k in sorted(by_net)},
        "unattributed": unattributed,
        "by_type": dict(sorted(by_type.items())),
        "shorts": shorts,
    }


def _check_pad_identity_preservation(base_pads, routed_pads):
    """Verify fixed physical pad identities did not drift between baseline and routed boards."""
    issues = []
    base_by_id = {p["pad_id"]: p for p in base_pads if not p["off_board"] and p["net"]}
    routed_by_id = {p["pad_id"]: p for p in routed_pads if not p["off_board"] and p["net"]}

    missing = sorted(set(base_by_id) - set(routed_by_id))
    extra = sorted(set(routed_by_id) - set(base_by_id))
    if missing:
        issues.append(f"{len(missing)} baseline on-board pad(s) missing in routed board: {missing[:5]}")
    if extra:
        issues.append(f"{len(extra)} unexpected on-board pad(s) added in routed board: {extra[:5]}")

    for pid in sorted(set(base_by_id) & set(routed_by_id)):
        a, b = base_by_id[pid], routed_by_id[pid]
        for field in ("ref", "pad_number", "x_nm", "y_nm", "layers", "net"):
            if a[field] != b[field]:
                issues.append(f"pad {pid} field '{field}' drifted: {a[field]!r} -> {b[field]!r}")
    return not issues, issues


def score_board_snapshot(
    board_name,
    baseline_snapshot,
    routed_snapshot=None,
    *,
    baseline_drc=None,
    routed_drc=None,
    execution_status="ok",
    execution_error="",
    count_timed_out_as_zero=True,
    nested_alias_ambiguities=None,
    include_pads=True,
    require_drc=False,
):
    """Score one board from pure-Python snapshots (no KiCad required).

    Computes BOTH denominators against fixed physical pad identities:
      1. `whole_nets`: `clean_complete / routable` (DRC-clean complete nets).
      2. `independent_connections`: `clean_connected / total` (sum of `C0 - C1` clean over
         `sum(C0 - 1)`, which equals `sum(P - C1)` over `sum(P - 1)` when no pads pre-touch
         on the stripped baseline and reconciles identically with KiCad's `GetUnconnectedCount`).

    Missing, timed-out (when `count_timed_out_as_zero=True`), failed, or no-output runs report
    their `execution_status` separately and score `0` clean nets and `0` clean independent
    connections against BOTH full baseline denominators.
    """
    if execution_status not in EXECUTION_STATUSES:
        raise ValueError(f"unknown execution_status {execution_status!r}; expected one of {EXECUTION_STATUSES}")

    base_raw_pads = list(baseline_snapshot.get("pads") or [])
    if base_raw_pads and "pad_id" in base_raw_pads[0]:
        base_pads = sorted(base_raw_pads, key=lambda p: p["pad_id"])
        uuid_counts = Counter(p["uuid"] for p in base_pads if p.get("uuid"))
        rp_counts = Counter((p["ref"], p["pad_number"]) for p in base_pads if p.get("net") and not p.get("off_board"))
        base_id_stats = {
            "duplicate_uuid_groups": sum(1 for c in uuid_counts.values() if c > 1),
            "duplicate_ref_pad_groups": sum(1 for c in rp_counts.values() if c > 1),
        }
    else:
        base_pads, _, base_id_stats = assign_physical_pad_ids(base_raw_pads)

    off_board_pads = [p for p in base_pads if p["off_board"] and p["net"]]
    on_board_by_net = defaultdict(list)
    for p in base_pads:
        if p["net"] and not p["off_board"]:
            on_board_by_net[p["net"]].append(p["pad_id"])

    raw_base_groups = baseline_snapshot.get("pad_groups_by_net") or {}
    baseline_groups_by_net = {}
    for net in sorted(on_board_by_net):
        baseline_groups_by_net[net] = _normalize_groups(on_board_by_net[net], raw_base_groups.get(net))

    # Compute BOTH full baseline denominators unconditionally (never shrunk on missing/timeout).
    routable_nets = 0
    total_independent = 0
    physical_pad_pairs_total = 0
    baseline_preconnected = 0
    for net, pad_ids in sorted(on_board_by_net.items()):
        p_count = len(pad_ids)
        c0 = len(baseline_groups_by_net[net])
        if p_count >= 2:
            physical_pad_pairs_total += p_count - 1
            baseline_preconnected += max(0, p_count - c0)
        if c0 >= 2:
            routable_nets += 1
            total_independent += c0 - 1

    off_board_conns = baseline_snapshot.get("off_board_connections_excluded")
    if off_board_conns is None:
        off_board_conns = 0
    kicad_base_unconn = baseline_snapshot.get("kicad_unconnected")

    # Determine whether this execution counts as zero against both denominators.
    effective_zero = (
        execution_status in ("missing_session", "failed", "no_output")
        or (execution_status == "timed_out" and count_timed_out_as_zero)
        or routed_snapshot is None
    )
    if routed_snapshot is None and execution_status == "ok":
        execution_status = "missing_session"
        effective_zero = True

    base_drc_violations = list((baseline_drc or {}).get("violations") or [])
    alias_ambiguities = list(nested_alias_ambiguities or [])

    if effective_zero:
        nets_out = {}
        for net in sorted(on_board_by_net):
            pad_ids = sorted(on_board_by_net[net])
            bg = baseline_groups_by_net[net]
            c0 = len(bg)
            is_routable = c0 >= 2
            nets_out[net] = {
                "routable": is_routable,
                "pad_count": len(pad_ids),
                "baseline_component_count": c0,
                "component_count": c0,
                "total_independent": max(0, c0 - 1),
                "raw_connected": 0,
                "clean_connected": 0,
                "open": max(0, c0 - 1),
                "raw_complete": False,
                "clean_complete": False,
                "drc_clean": False,
                "new_drc_violations": 0,
                "new_drc_by_type": {},
                "baseline_pad_groups": bg,
                "pad_groups": bg,
                "joined_groups": [],
                "split_groups": [],
            }
        result = {
            "schema": SCHEMA_VERSION,
            "board": board_name,
            "execution_status": execution_status,
            "execution_error": execution_error or execution_status,
            "clean_attribution": CLEAN_ATTRIBUTION_POLICY,
            "denominators": {
                "routable_nets": routable_nets,
                "total_independent_connections": total_independent,
                "physical_pad_connections_total": physical_pad_pairs_total,
                "baseline_preconnected_connections": baseline_preconnected,
                "off_board_pad_count": len(off_board_pads),
                "off_board_connections_excluded": off_board_conns,
            },
            "whole_nets": {
                "clean_complete": 0,
                "raw_complete": 0,
                "routable": routable_nets,
                "incomplete": routable_nets,
                "drc_invalidated_complete": 0,
                "clean_percent": 0.0,
            },
            "independent_connections": {
                "clean_connected": 0,
                "raw_connected": 0,
                "total": total_independent,
                "open": total_independent,
                "drc_invalidated": 0,
                "split_from_baseline": 0,
                "clean_percent": 0.0,
                "raw_percent": 0.0,
            },
            "native_metrics": {
                "opens": total_independent,
                "opens_all_pads": None,
                "shorts": 0,
                "new_drc_violations": 0,
                "new_drc_by_type": {},
                "baseline_drc_violations": len(base_drc_violations),
                "routed_drc_violations": None,
                "unattributed_new_drc_violations": 0,
                "vias": 0,
                "tracks": 0,
                "wire_length_mm": 0.0,
            },
            "reconciliation": {
                "kicad_baseline_unconnected": kicad_base_unconn,
                "kicad_routed_unconnected": None,
                "kicad_baseline_source": baseline_snapshot.get("unconnected_source"),
                "kicad_routed_source": None,
                "baseline_matches_kicad": None if kicad_base_unconn is None else (total_independent == kicad_base_unconn),
                "routed_matches_kicad": None,
                "pad_identities_preserved": True,
                "pad_identity_issues": [],
                "duplicate_uuid_groups": base_id_stats["duplicate_uuid_groups"],
                "duplicate_ref_pad_groups": base_id_stats["duplicate_ref_pad_groups"],
                "nested_alias_ambiguities": alias_ambiguities,
                "alias_resolution_clean": len(alias_ambiguities) == 0,
            },
            "nets": nets_out,
        }
        if include_pads:
            result["pads"] = base_pads
        return result

    # Score a present routed board against baseline physical pad identities.
    routed_raw_pads = list(routed_snapshot.get("pads") or base_pads)
    if routed_raw_pads and "pad_id" in routed_raw_pads[0]:
        routed_pads = sorted(routed_raw_pads, key=lambda p: p["pad_id"])
    else:
        routed_pads, _, _ = assign_physical_pad_ids(routed_raw_pads)

    ids_ok, id_issues = _check_pad_identity_preservation(base_pads, routed_pads)
    # The connectivity controls use pad snapshots only. Any physical/metadata report or
    # `require_drc=True` replays both reports through the shared physical DRC comparator.
    _physical_keys = (
        "coordinate_units", "included_severities", "unconnected_items", "physical_report",
        "complete", "status", "truncated", "drc_truncated", "incomplete", "malformed",
        "missing", "timed_out", "error", "saturated", "refusal_code", "unconnected_truncated",
        "kicad_version",
    )
    use_physical = require_drc or any(
        isinstance(r, dict) and any(k in r for k in _physical_keys)
        for r in (baseline_drc, routed_drc)
    )
    drc_audit = None
    if use_physical:
        new_viols, drc_audit = rt.drc_comparison(
            {"drc": routed_drc, "unrouted_baseline": baseline_drc}, records=True
        )
    else:
        new_viols = new_drc_violations(routed_drc, baseline_drc)
    drc_attr = attribute_drc_violations(
        new_viols or [],
        item_nets=routed_snapshot.get("item_nets"),
        pad_records=routed_pads,
    )
    unattributed_count = len(drc_attr["unattributed"])

    raw_routed_groups = routed_snapshot.get("pad_groups_by_net") or {}
    nets_out = {}
    raw_complete_nets = 0
    clean_complete_nets = 0
    raw_connected_total = 0
    clean_connected_total = 0
    open_total = 0
    split_total = 0

    for net in sorted(on_board_by_net):
        pad_ids = sorted(on_board_by_net[net])
        bg = baseline_groups_by_net[net]
        rg = _normalize_groups(pad_ids, raw_routed_groups.get(net))
        c0 = len(bg)
        c1 = len(rg)
        is_routable = c0 >= 2
        net_open = max(0, c1 - 1)
        group_diff = diff_pad_groups(bg, rg)

        net_viols = drc_attr["by_net"].get(net, [])
        net_vtypes = dict(sorted(Counter(str(v.get("type") or "unknown") for v in net_viols).items()))
        net_drc_clean = new_viols is not None and not net_viols and not unattributed_count

        if is_routable:
            open_total += net_open
            if c1 <= c0:
                raw_conn = c0 - c1
            else:
                raw_conn = 0
                split_total += c1 - c0
            clean_conn = raw_conn if net_drc_clean else 0
            raw_comp = (c1 == 1) and (len(group_diff["split_groups"]) == 0)
            clean_comp = raw_comp and net_drc_clean
            raw_connected_total += raw_conn
            clean_connected_total += clean_conn
            if raw_comp:
                raw_complete_nets += 1
            if clean_comp:
                clean_complete_nets += 1
        else:
            raw_conn = 0
            clean_conn = 0
            if c1 > c0:
                open_total += net_open
                split_total += c1 - c0
            raw_comp = False
            clean_comp = False

        nets_out[net] = {
            "routable": is_routable,
            "pad_count": len(pad_ids),
            "baseline_component_count": c0,
            "component_count": c1,
            "total_independent": max(0, c0 - 1),
            "raw_connected": raw_conn,
            "clean_connected": clean_conn,
            "open": net_open,
            "raw_complete": raw_comp,
            "clean_complete": clean_comp,
            "drc_clean": net_drc_clean,
            "new_drc_violations": None if new_viols is None else len(net_viols),
            "new_drc_by_type": net_vtypes,
            "baseline_pad_groups": bg,
            "pad_groups": rg,
            "joined_groups": group_diff["joined_groups"],
            "split_groups": group_diff["split_groups"],
        }

    if routable_nets > 0:
        clean_net_pct = round(100.0 * clean_complete_nets / routable_nets, 2)
    else:
        clean_net_pct = 100.0 if (new_viols == [] and split_total == 0) else 0.0

    if total_independent > 0:
        clean_conn_pct = round(100.0 * clean_connected_total / total_independent, 2)
        raw_conn_pct = round(100.0 * raw_connected_total / total_independent, 2)
    else:
        clean_conn_pct = 100.0 if (new_viols == [] and split_total == 0) else 0.0
        raw_conn_pct = 100.0 if split_total == 0 else 0.0

    copper = routed_snapshot.get("copper") or {}
    kicad_routed_unconn = routed_snapshot.get("kicad_unconnected")
    kicad_routed_all = routed_snapshot.get("kicad_unconnected_all")
    routed_drc_count = len((routed_drc or {}).get("violations") or []) if routed_drc is not None else None

    result = {
        "schema": SCHEMA_VERSION,
        "board": board_name,
        "execution_status": execution_status,
        "execution_error": execution_error,
        "clean_attribution": CLEAN_ATTRIBUTION_POLICY,
        "denominators": {
            "routable_nets": routable_nets,
            "total_independent_connections": total_independent,
            "physical_pad_connections_total": physical_pad_pairs_total,
            "baseline_preconnected_connections": baseline_preconnected,
            "off_board_pad_count": len(off_board_pads),
            "off_board_connections_excluded": off_board_conns,
        },
        "whole_nets": {
            "clean_complete": clean_complete_nets,
            "raw_complete": raw_complete_nets,
            "routable": routable_nets,
            "incomplete": routable_nets - raw_complete_nets,
            "drc_invalidated_complete": raw_complete_nets - clean_complete_nets,
            "clean_percent": clean_net_pct,
        },
        "independent_connections": {
            "clean_connected": clean_connected_total,
            "raw_connected": raw_connected_total,
            "total": total_independent,
            "open": open_total,
            "drc_invalidated": raw_connected_total - clean_connected_total,
            "split_from_baseline": split_total,
            "clean_percent": clean_conn_pct,
            "raw_percent": raw_conn_pct,
        },
        "native_metrics": {
            "opens": open_total,
            "opens_all_pads": kicad_routed_all,
            "shorts": drc_attr["shorts"],
            "new_drc_violations": None if new_viols is None else len(new_viols),
            "new_drc_by_type": drc_attr["by_type"],
            "baseline_drc_violations": len(base_drc_violations),
            "routed_drc_violations": routed_drc_count,
            "unattributed_new_drc_violations": unattributed_count,
            "vias": int(copper.get("vias", 0)),
            "tracks": int(copper.get("tracks", 0)),
            "wire_length_mm": round(float(copper.get("track_mm", 0.0)), 1),
        },
        "reconciliation": {
            "kicad_baseline_unconnected": kicad_base_unconn,
            "kicad_routed_unconnected": kicad_routed_unconn,
            "kicad_baseline_source": baseline_snapshot.get("unconnected_source"),
            "kicad_routed_source": routed_snapshot.get("unconnected_source"),
            "baseline_matches_kicad": None if kicad_base_unconn is None else (total_independent == kicad_base_unconn),
            "routed_matches_kicad": None if kicad_routed_unconn is None else (open_total == kicad_routed_unconn),
            "pad_identities_preserved": ids_ok,
            "pad_identity_issues": id_issues,
            "duplicate_uuid_groups": base_id_stats["duplicate_uuid_groups"],
            "duplicate_ref_pad_groups": base_id_stats["duplicate_ref_pad_groups"],
            "nested_alias_ambiguities": alias_ambiguities,
            "alias_resolution_clean": len(alias_ambiguities) == 0,
        },
        "nets": nets_out,
    }
    if drc_audit is not None:
        result["drc_comparison"] = drc_audit
    if include_pads:
        result["pads"] = base_pads
    return result


# ---------------------------------------------------------------------------
# Copper diff & CopperBench-style assertions (pure Python)
# ---------------------------------------------------------------------------

def _canonical_copper_item(item):
    """Turn a track or via dict (nm, KiCad Y down) into a hashable canonical key."""
    kind = item.get("kind")
    net = _norm_net(item.get("net") or "")
    if kind == "track":
        a = (int(item["start"][0]), int(item["start"][1]))
        b = (int(item["end"][0]), int(item["end"][1]))
        p0, p1 = (a, b) if a <= b else (b, a)
        return ("track", net, str(item.get("layer") or ""), int(item.get("width", 0)), p0, p1)
    if kind == "via":
        pos = (int(item["pos"][0]), int(item["pos"][1]))
        layers = tuple(_norm_layers(item.get("layers")))
        return (
            "via",
            net,
            pos,
            None if item.get("diameter") is None else int(item["diameter"]),
            None if item.get("drill") is None else int(item["drill"]),
            layers,
        )
    return ("other", net, json.dumps(item, sort_keys=True))


def diff_copper_items(before_items, after_items):
    """Multiset difference of board copper items (tracks/vias in KiCad nm)."""
    before_counter = Counter()
    after_counter = Counter()
    before_exemplar = {}
    after_exemplar = {}
    for item in before_items:
        key = _canonical_copper_item(item)
        before_counter[key] += 1
        before_exemplar.setdefault(key, item)
    for item in after_items:
        key = _canonical_copper_item(item)
        after_counter[key] += 1
        after_exemplar.setdefault(key, item)

    kept = sum((before_counter & after_counter).values())
    added = []
    removed = []
    changed_nets = set()
    for key, count in sorted((after_counter - before_counter).items()):
        for _ in range(count):
            added.append(after_exemplar[key])
            changed_nets.add(key[1])
    for key, count in sorted((before_counter - after_counter).items()):
        for _ in range(count):
            removed.append(before_exemplar[key])
            changed_nets.add(key[1])
    return {
        "add": added,
        "remove": removed,
        "kept": kept,
        "changed_nets": sorted(n for n in changed_nets if n),
    }


def copper_diff_from_dsn_ses(dsn_text, ses_text):
    """Compute copper diff between a Specctra DSN and SES without KiCad."""
    diff = sc.changes(dsn_text, ses_text)
    changed_nets = sorted({
        _norm_net(item.get("net") or "")
        for item in (diff["add"] + diff["remove"])
        if item.get("net")
    })
    return {
        "add": diff["add"],
        "remove": diff["remove"],
        "kept": diff["kept"],
        "skipped": diff["skipped"],
        "changed_nets": changed_nets,
    }


def _copper_item_in_region(item, region, tol_nm=0):
    """True if every endpoint/position (and layer if restricted) of `item` lies inside `region`."""
    x0 = int(region["x_min"]) - tol_nm
    x1 = int(region["x_max"]) + tol_nm
    y0 = int(region["y_min"]) - tol_nm
    y1 = int(region["y_max"]) + tol_nm
    allowed_layers = set(region["layers"]) if region.get("layers") else None

    kind = item.get("kind")
    if kind == "track":
        if allowed_layers is not None and item.get("layer") not in allowed_layers:
            return False
        pts = (item["start"], item["end"])
    elif kind == "via":
        if allowed_layers is not None and item.get("layers"):
            if not set(item["layers"]).issubset(allowed_layers):
                return False
        pts = (item["pos"],)
    else:
        return False
    return all(x0 <= int(pt[0]) <= x1 and y0 <= int(pt[1]) <= y1 for pt in pts)


def _pads_joined_in_net(net_entry, pad_ids):
    """True iff all `pad_ids` appear together in a single connected group of `net_entry`."""
    wanted = set(pad_ids)
    if len(wanted) < 2:
        return True
    for group in net_entry.get("pad_groups", ()):
        if wanted.issubset(group):
            return True
    return False


def evaluate_assertions(spec, board_score, copper_diff=None, refusal_reported=False):
    """Evaluate CopperBench-style assertions against a board score and optional copper diff.

    `spec` fields:
      - `case_id` (str): case identifier (defaults to `board_score["board"]`).
      - `expect_refusal` (bool, default False): True for an impossible/conflicting edit.
      - `intended_edit` (dict, optional):
          - `required_complete_nets`: list[str]
          - `required_pad_joins`: list[{"net": str, "pad_ids": [str, ...]}] (also accepts "pad_uuids")
          - `preserve_existing_groups`: bool (default True)
          - `preserve_nets`: list[str] | None (restricts group-preservation check; default all nets)
          - `require_zero_new_drc`: bool (default True)
          - `min_clean_independent_connections`: int | None
      - `permitted_copper_changes` (dict, optional):
          - `allowed_nets`: list[str] | None (whitelist of nets allowed to have copper changes)
          - `unchanged_nets`: list[str] | None (neighbouring nets that must remain unchanged)
          - `allowed_regions_nm`: list[{"x_min", "y_min", "x_max", "y_max", "layers"?}] | None
          - `tolerance_nm`: int (default 0)
      - `expected_refusal` (dict, optional, used when `expect_refusal=True`):
          - `require_no_new_drc`: bool (default True)
          - `require_no_copper_changes`: bool (default True)
          - `require_no_split_groups`: bool (default True)
          - `require_unjoined_targets`: list[{"net": str, "pad_ids": [...]}] | None
          - `require_refusal_signal`: bool (default False)

    Classification:
      - `expect_refusal=True`:
          - all refusal guards pass -> `outcome="true_refusal"`, `passed=True`
          - any guard fails (illegal copper, new DRC, unpermitted mutation, illegal join) ->
            `outcome="false_accept"`, `false_accept=True`
      - `expect_refusal=False`:
          - any safety/scope guard fails (new DRC, unpermitted/unchanged neighbour copper change,
            out-of-region copper change, split baseline pad group) ->
            `outcome="false_accept"`, `false_accept=True`
          - otherwise if refused, missing/timed-out/failed execution, or intended edit incomplete ->
            `outcome="false_refusal"`, `false_refusal=True`
          - otherwise -> `outcome="true_accept"`, `passed=True`
    """
    if board_score.get("compact_nets"):
        raise ValueError("Assertions need full pad groups. Repeat score-bench without --compact-nets.")
    case_id = str(spec.get("case_id") or board_score.get("board") or "unnamed")
    expect_refusal = bool(spec.get("expect_refusal", False))
    exec_status = board_score.get("execution_status", "ok")
    nets = board_score.get("nets") or {}
    native = board_score.get("native_metrics") or {}
    new_drc = native.get("new_drc_violations", 0)

    safety_failures = []
    if new_drc is None:
        safety_failures.append("The DRC result is unknown.")
        new_drc = 0
    refusal_failures = []
    intent_failures = []
    checks = {}

    # 1. Permitted copper changes (scope / unchanged neighbouring net check).
    perm = spec.get("permitted_copper_changes")
    if perm is not None:
        if copper_diff is None:
            safety_failures.append("permitted_copper_changes specified but copper_diff was not supplied")
            checks["permitted_copper_changes"] = False
        else:
            perm_ok = True
            changed_items = list(copper_diff.get("add") or []) + list(copper_diff.get("remove") or [])
            changed_nets = sorted({
                _norm_net(it.get("net") or "") for it in changed_items if it.get("net")
            } | {_norm_net(n) for n in (copper_diff.get("changed_nets") or []) if n})

            if perm.get("allowed_nets") is not None:
                allowed = {_norm_net(n) for n in perm["allowed_nets"]}
                disallowed = sorted(n for n in changed_nets if n not in allowed)
                if disallowed:
                    perm_ok = False
                    safety_failures.append(f"copper changed on unpermitted net(s): {disallowed}")

            if perm.get("unchanged_nets"):
                protected = {_norm_net(n) for n in perm["unchanged_nets"]}
                mutated = sorted(n for n in changed_nets if n in protected)
                if mutated:
                    perm_ok = False
                    safety_failures.append(f"unchanged neighbouring net(s) mutated: {mutated}")

            if perm.get("allowed_regions_nm") is not None:
                regions = perm["allowed_regions_nm"]
                tol = int(perm.get("tolerance_nm", 0))
                outside = [
                    it for it in changed_items
                    if not any(_copper_item_in_region(it, r, tol) for r in regions)
                ]
                if outside:
                    perm_ok = False
                    safety_failures.append(f"{len(outside)} changed copper item(s) lie outside allowed regions")
            checks["permitted_copper_changes"] = perm_ok

    # 2. Expected refusal mode (impossible / conflicting case).
    if expect_refusal:
        cfg = spec.get("expected_refusal") or {}
        if cfg.get("require_no_new_drc", True) and new_drc > 0:
            safety_failures.append(f"expected refusal emitted {new_drc} new DRC violation(s)")

        if cfg.get("require_no_copper_changes", True) and copper_diff is not None:
            changed_count = len(copper_diff.get("add") or []) + len(copper_diff.get("remove") or [])
            if changed_count > 0:
                safety_failures.append(f"expected refusal emitted {changed_count} copper change(s)")

        if cfg.get("require_no_split_groups", True):
            split_nets = sorted(n for n, info in nets.items() if info.get("split_groups"))
            if split_nets:
                safety_failures.append(f"expected refusal split existing pad group(s) on net(s): {split_nets}")

        for target in (cfg.get("require_unjoined_targets") or ()):
            tnet = _norm_net(target["net"])
            tpads = list(target.get("pad_ids") or target.get("pad_uuids") or [])
            if tnet in nets and _pads_joined_in_net(nets[tnet], tpads):
                safety_failures.append(f"impossible target on net '{tnet}' was illegally joined: {tpads}")

        if cfg.get("require_refusal_signal", False):
            signaled = bool(refusal_reported) or (exec_status != "ok")
            if not signaled:
                safety_failures.append("expected explicit refusal signal, but run reported acceptance")

        checks["expected_refusal"] = not safety_failures
        false_accept = bool(safety_failures)
        passed = not false_accept
        return {
            "case_id": case_id,
            "expect_refusal": True,
            "passed": passed,
            "outcome": "true_refusal" if passed else "false_accept",
            "false_accept": false_accept,
            "false_refusal": False,
            "checks": checks,
            "failures": safety_failures,
        }

    # 3. Feasible case (`expect_refusal=False`).
    intent = spec.get("intended_edit") or {}
    if intent.get("require_zero_new_drc", True) and new_drc > 0:
        safety_failures.append(f"introduced {new_drc} new DRC violation(s): {native.get('new_drc_by_type', {})}")

    if intent.get("preserve_existing_groups", True):
        preserve_set = (
            {_norm_net(n) for n in intent["preserve_nets"]}
            if intent.get("preserve_nets") is not None else None
        )
        split_nets = sorted(
            n for n, info in nets.items()
            if info.get("split_groups") and (preserve_set is None or n in preserve_set)
        )
        if split_nets:
            safety_failures.append(f"split existing connected pad group(s) on net(s): {split_nets}")

    if refusal_reported:
        refusal_failures.append("feasible case was refused")
    if exec_status != "ok":
        refusal_failures.append(f"execution_status is '{exec_status}' (expected 'ok')")

    # Intended edit targets.
    for req_net in (intent.get("required_complete_nets") or ()):
        n = _norm_net(req_net)
        if n not in nets:
            intent_failures.append(f"required net '{n}' not present on board")
        elif not nets[n].get("raw_complete", False):
            intent_failures.append(
                f"required net '{n}' is incomplete (components={nets[n].get('component_count')})"
            )
        elif not nets[n].get("drc_clean", False):
            safety_failures.append(
                f"required net '{n}' is connected but not DRC-clean "
                f"(new_drc={nets[n].get('new_drc_violations')})"
            )

    for join in (intent.get("required_pad_joins") or ()):
        n = _norm_net(join["net"])
        tpads = list(join.get("pad_ids") or join.get("pad_uuids") or [])
        if n not in nets:
            intent_failures.append(f"required join net '{n}' not present on board")
        elif not _pads_joined_in_net(nets[n], tpads):
            intent_failures.append(f"required pad join on net '{n}' not connected: {tpads}")
        elif not nets[n].get("drc_clean", False):
            safety_failures.append(f"required pad join on net '{n}' is not DRC-clean")

    min_clean = intent.get("min_clean_independent_connections")
    if min_clean is not None:
        got_clean = int((board_score.get("independent_connections") or {}).get("clean_connected", 0))
        if got_clean < int(min_clean):
            intent_failures.append(
                f"clean independent connections {got_clean} below floor {int(min_clean)}"
            )

    checks["intended_edit"] = (not intent_failures) and (not refusal_failures) and (not safety_failures)
    all_failures = safety_failures + refusal_failures + intent_failures
    false_accept = bool(safety_failures)
    false_refusal = (not false_accept) and bool(refusal_failures or intent_failures)
    passed = not all_failures
    if passed:
        outcome = "true_accept"
    elif false_accept:
        outcome = "false_accept"
    else:
        outcome = "false_refusal"
    return {
        "case_id": case_id,
        "expect_refusal": False,
        "passed": passed,
        "outcome": outcome,
        "false_accept": false_accept,
        "false_refusal": false_refusal,
        "checks": checks,
        "failures": all_failures,
    }


def summarize_assertions(results):
    """Aggregate CopperBench assertion results, highlighting false accepts and false refusals."""
    outcomes = Counter(r["outcome"] for r in results)
    fa_cases = [r["case_id"] for r in results if r["false_accept"]]
    fr_cases = [r["case_id"] for r in results if r["false_refusal"]]
    return {
        "total": len(results),
        "passed": sum(1 for r in results if r["passed"]),
        "failed": sum(1 for r in results if not r["passed"]),
        "true_accept": outcomes.get("true_accept", 0),
        "true_refusal": outcomes.get("true_refusal", 0),
        "false_accept": len(fa_cases),
        "false_refusal": len(fr_cases),
        "false_accept_cases": fa_cases,
        "false_refusal_cases": fr_cases,
    }


# ---------------------------------------------------------------------------
# Suite aggregation & Markdown summary
# ---------------------------------------------------------------------------

def summarize_scores(board_scores, assertion_results=None):
    """Aggregate per-board scores over a suite without omitting missing/timed-out boards."""
    exec_counts = Counter(s["execution_status"] for s in board_scores)
    routable_nets = sum(s["denominators"]["routable_nets"] for s in board_scores)
    clean_complete_nets = sum(s["whole_nets"]["clean_complete"] for s in board_scores)
    raw_complete_nets = sum(s["whole_nets"]["raw_complete"] for s in board_scores)

    total_indep = sum(s["denominators"]["total_independent_connections"] for s in board_scores)
    clean_indep = sum(s["independent_connections"]["clean_connected"] for s in board_scores)
    raw_indep = sum(s["independent_connections"]["raw_connected"] for s in board_scores)
    total_opens = sum(s["native_metrics"]["opens"] for s in board_scores)
    total_shorts = sum(s["native_metrics"]["shorts"] for s in board_scores)
    counts = [s["native_metrics"]["new_drc_violations"] for s in board_scores]
    total_new_drc = None if None in counts else sum(counts)
    total_vias = sum(s["native_metrics"]["vias"] for s in board_scores)
    total_wire_mm = round(sum(s["native_metrics"]["wire_length_mm"] for s in board_scores), 1)
    total_off_board = sum(s["denominators"]["off_board_connections_excluded"] for s in board_scores)
    total_preconnected = sum(s["denominators"]["baseline_preconnected_connections"] for s in board_scores)
    boards_complete = sum(
        1 for s in board_scores
        if s["execution_status"] == "ok"
        and s["whole_nets"]["clean_complete"] == s["denominators"]["routable_nets"]
        and s["native_metrics"]["new_drc_violations"] == 0
    )

    reconcile_discrepancies = []
    for s in board_scores:
        rec = s["reconciliation"]
        if rec["baseline_matches_kicad"] is False:
            reconcile_discrepancies.append(f"{s['board']}: baseline independent connections != KiCad unconnected")
        if rec["routed_matches_kicad"] is False:
            reconcile_discrepancies.append(f"{s['board']}: routed opens != KiCad unconnected")
        if not rec["pad_identities_preserved"]:
            reconcile_discrepancies.append(f"{s['board']}: pad identity drift: {rec['pad_identity_issues']}")
        if rec.get("bench_matches") is False:
            reconcile_discrepancies.append(f"{s['board']}: bench.py score != independent connection score")

    all_ok_zero_drc = (exec_counts.get("ok", 0) == len(board_scores) and total_new_drc == 0)
    out = {
        "schema": SCHEMA_VERSION,
        "clean_attribution": CLEAN_ATTRIBUTION_POLICY,
        "boards_total": len(board_scores),
        "boards_clean_complete": boards_complete,
        "execution_counts": dict(sorted(exec_counts.items())),
        "whole_nets": {
            "clean_complete": clean_complete_nets,
            "raw_complete": raw_complete_nets,
            "routable": routable_nets,
            "clean_percent": round(100.0 * clean_complete_nets / routable_nets, 2) if routable_nets else (100.0 if all_ok_zero_drc else 0.0),
        },
        "independent_connections": {
            "clean_connected": clean_indep,
            "raw_connected": raw_indep,
            "total": total_indep,
            "open": total_opens,
            "clean_percent": round(100.0 * clean_indep / total_indep, 2) if total_indep else (100.0 if all_ok_zero_drc else 0.0),
        },
        "native_metrics": {
            "opens": total_opens,
            "shorts": total_shorts,
            "new_drc_violations": total_new_drc,
            "vias": total_vias,
            "wire_length_mm": total_wire_mm,
            "off_board_connections_excluded": total_off_board,
            "baseline_preconnected_connections": total_preconnected,
        },
        "reconciliation_discrepancies": reconcile_discrepancies,
        "boards": board_scores,
    }
    if assertion_results is not None:
        out["assertions"] = summarize_assertions(assertion_results)
        out["assertion_results"] = assertion_results
    return out


def format_markdown_table(summary):
    """Render a suite summary as a Markdown table with totals and reconciliation status."""
    lines = [
        "| board | status | clean nets | nets % | clean indep. conns | conns % | opens | shorts | new DRC | vias | wire (mm) | KiCad match |",
        "|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|",
    ]
    for s in summary["boards"]:
        wn = s["whole_nets"]
        ic = s["independent_connections"]
        nm = s["native_metrics"]
        rec = s["reconciliation"]
        if (
            rec["baseline_matches_kicad"] is False
            or rec["routed_matches_kicad"] is False
            or rec.get("bench_matches") is False
            or not rec["pad_identities_preserved"]
        ):
            match = "MISMATCH"
        elif rec["baseline_matches_kicad"] and (rec["routed_matches_kicad"] is not False):
            match = "exact"
        else:
            match = "offline"
        lines.append(
            f"| {s['board']} | {s['execution_status']} | "
            f"{wn['clean_complete']}/{wn['routable']} | {wn['clean_percent']:.1f} | "
            f"{ic['clean_connected']}/{ic['total']} | {ic['clean_percent']:.1f} | "
            f"{nm['opens']} | {nm['shorts']} | {nm['new_drc_violations'] if nm['new_drc_violations'] is not None else 'unknown'} | "
            f"{nm['vias']} | {nm['wire_length_mm']:.1f} | {match} |"
        )
    wn = summary["whole_nets"]
    ic = summary["independent_connections"]
    nm = summary["native_metrics"]
    disc = len(summary["reconciliation_discrepancies"])
    lines.append(
        f"| **Total ({summary['boards_total']} boards)** | "
        f"{summary['execution_counts'].get('ok', 0)}/{summary['boards_total']} ok | "
        f"**{wn['clean_complete']}/{wn['routable']}** | **{wn['clean_percent']:.1f}** | "
        f"**{ic['clean_connected']}/{ic['total']}** | **{ic['clean_percent']:.1f}** | "
        f"**{nm['opens']}** | **{nm['shorts']}** | **{nm['new_drc_violations'] if nm['new_drc_violations'] is not None else 'unknown'}** | "
        f"**{nm['vias']}** | **{nm['wire_length_mm']:.1f}** | "
        f"**{disc} discrepancies** |"
    )
    if "assertions" in summary:
        a = summary["assertions"]
        lines.append("")
        lines.append(
            f"Assertions: {a['passed']}/{a['total']} passed "
            f"(true_accept={a['true_accept']}, true_refusal={a['true_refusal']}, "
            f"false_accept={a['false_accept']}, false_refusal={a['false_refusal']})."
        )
    return "\n".join(lines)


# ---------------------------------------------------------------------------
# KiCad board extraction and replay
# ---------------------------------------------------------------------------

def extract_kicad_board_snapshot(board_path, refill=False, *, kicad_cli=None, checked_drc=None):
    """Read the physical pads and copper from the copy that KiCad checks."""
    ns = rt._noswig()
    counts = ns.read_for_scoring(board_path, refill, kicad_cli=kicad_cli, checked_drc=checked_drc)
    board = counts["board"]
    names = board["canonical_to_dsn"]
    off = {id(p): entry["why"] for p, entry in counts["off"]}
    excluded = set()
    raw_pads = []
    raw_index = {}
    for idx, pad in enumerate(board["pads"]):
        if not pad["cu_layers"]:
            continue
        why = off.get(id(pad), "")
        if why:
            excluded.add(idx)
        raw_index[idx] = len(raw_pads)
        raw_pads.append({
            "uuid": pad["uuid"], "ref": pad["ref"], "pad_number": pad["number"],
            "x_nm": pad["pos_nm"][0], "y_nm": pad["pos_nm"][1],
            "layers": sorted(names[l] for l in pad["cu_layers"]),
            "net": _norm_net(pad["net"]), "off_board": bool(why), "off_board_why": why,
        })

    pads, id_by_index, _ = assign_physical_pad_ids(raw_pads)
    groups = {}
    for net, components in ns.pad_components(board, excluded).items():
        groups[_norm_net(net)] = sorted(
            sorted(id_by_index[raw_index[i]] for i in component) for component in components
        )

    copper_items = []
    item_nets = defaultdict(list)

    def attribute(item, pos):
        uid = item["node"].find("uuid") or item["node"].find("tstamp")
        if uid and item["net"]:
            item_nets[uid.atom(1)].append((_norm_net(item["net"]), *pos))

    for track in board["tracks"]:
        attribute(track, track["start_nm"])
        copper_items.append({
            "kind": "track", "net": _norm_net(track["net"]), "layer": names[track["layer"]],
            "width": track["width_nm"], "start": list(track["start_nm"]), "end": list(track["end_nm"]),
        })
    for via in board["vias"]:
        attribute(via, via["pos_nm"])
        copper_items.append({
            "kind": "via", "net": _norm_net(via["net"]), "pos": list(via["pos_nm"]),
            "diameter": via["size_nm"], "drill": via["drill_nm"],
            "layers": sorted(names[l] for l in ns.via_layers(board, via)),
        })
    for zone in board["zones"]:
        if not zone["is_rule_area"]:
            attribute(zone, (None, None))

    return {
        "board": os.path.splitext(os.path.basename(board_path))[0],
        "pads": pads,
        "pad_groups_by_net": groups,
        "kicad_unconnected": counts["unconnected"],
        "kicad_unconnected_all": counts["unconnected_all"],
        "unconnected_source": counts["unconnected_source"],
        "off_board_connections_excluded": counts["unconnected_all"] - counts["unconnected"],
        "copper": ns.board_copper_stats(board),
        "copper_items": copper_items,
        "item_nets": dict(item_nets),
    }


def score_kicad_pair(
    stripped_path=None,
    routed_path=None,
    *,
    board_name=None,
    baseline_drc_path=None,
    routed_drc_path=None,
    refill_baseline=False,
    refill_routed=False,
    execution_status="ok",
    execution_error="",
    count_timed_out_as_zero=True,
    run_drc_if_missing=True,
    include_pads=True,
):
    """Replay and score a saved KiCad stripped + routed board pair (or a standalone routed board)."""
    if not stripped_path and not routed_path:
        raise ValueError("at least one of stripped_path or routed_path is required")
    ref_path = stripped_path or routed_path
    name = board_name or os.path.splitext(os.path.basename(ref_path))[0]

    base_drc = None
    if stripped_path:
        base_snap = extract_kicad_board_snapshot(stripped_path, refill=refill_baseline)
        if baseline_drc_path and os.path.exists(baseline_drc_path):
            base_drc = load_drc_report(baseline_drc_path)
        elif run_drc_if_missing and routed_path and os.path.exists(routed_path):
            drc_meta = rt.drc(stripped_path, refill=refill_baseline)
            base_drc = load_drc_report(drc_meta["report"])
    else:
        base_snap = None

    routed_snap = None
    routed_drc = None
    if routed_path and os.path.exists(routed_path) and os.path.getsize(routed_path) > 0:
        routed_snap = extract_kicad_board_snapshot(routed_path, refill=refill_routed)
        if routed_drc_path and os.path.exists(routed_drc_path):
            routed_drc = load_drc_report(routed_drc_path)
        elif run_drc_if_missing:
            drc_meta = rt.drc(routed_path, refill=refill_routed)
            routed_drc = load_drc_report(drc_meta["report"])
    elif execution_status == "ok":
        execution_status = "missing_session"
        execution_error = execution_error or "routed board missing or empty"

    if base_snap is None:
        if routed_snap is None:
            raise FileNotFoundError(f"routed board not found for standalone scoring: {routed_path}")
        # Standalone mode: every on-board physical pad starts as its own singleton component (C0 = P).
        base_snap = {
            "board": name,
            "pads": routed_snap["pads"],
            "pad_groups_by_net": {},
            "off_board_connections_excluded": routed_snap["off_board_connections_excluded"],
            "kicad_unconnected": None,
        }

    return score_board_snapshot(
        name,
        base_snap,
        routed_snap,
        baseline_drc=base_drc,
        routed_drc=routed_drc,
        require_drc=True,
        execution_status=execution_status,
        execution_error=execution_error,
        count_timed_out_as_zero=count_timed_out_as_zero,
        include_pads=include_pads,
    )


def execution_status_from_bench_row(row):
    """Map a `tools/bench.py` row to `(execution_status, execution_error)`."""
    if row.get("timed_out"):
        return "timed_out", row.get("error") or "router timed out"
    err = row.get("error") or ""
    if err:
        low = err.lower()
        if "timeout" in low or "timed out" in low:
            return "timed_out", err
        if "did not reach" in low or "no result" in low:
            return "no_output", err
        if "missing" in low or "session" in low:
            return "missing_session", err
        return "failed", err
    if "score" not in row:
        return "no_output", "row has no score"
    return "ok", ""


def score_bench_run(bench_rows, artifacts_dir, *, include_pads=False, compact_nets=False,
                    count_timed_out_as_zero=True):
    """Replay every board in a `tools/bench.py` result list from its saved artifacts."""
    scores = []
    for row in bench_rows:
        board = row["board"]
        status, err = execution_status_from_bench_row(row)
        refill_baseline, refill_routed = rt.replay_refill(row)

        stripped = os.path.join(artifacts_dir, board + ".kicad_pcb")
        routed = os.path.join(artifacts_dir, board + ".routed.kicad_pcb")
        base_drc_path = os.path.join(artifacts_dir, board + ".unrouted.drc.json")
        routed_drc_path = os.path.join(artifacts_dir, board + ".routed.drc.json")

        # Fall back to report paths recorded directly inside the bench row if artifacts live elsewhere.
        if not os.path.exists(base_drc_path) and (row.get("unrouted_baseline") or {}).get("report"):
            base_drc_path = row["unrouted_baseline"]["report"]
            if not os.path.exists(stripped) and base_drc_path.endswith(".unrouted.drc.json"):
                stripped = base_drc_path[:-len(".unrouted.drc.json")] + ".kicad_pcb"
        if not os.path.exists(routed_drc_path) and (row.get("drc") or {}).get("report"):
            routed_drc_path = row["drc"]["report"]
            if not os.path.exists(routed) and routed_drc_path.endswith(".drc.json"):
                routed = routed_drc_path[:-len(".drc.json")] + ".kicad_pcb"

        if not os.path.exists(stripped):
            raise FileNotFoundError(f"stripped baseline board not found for {board}: {stripped}")

        sc_entry = score_kicad_pair(
            stripped,
            routed if os.path.exists(routed) else None,
            board_name=board,
            baseline_drc_path=base_drc_path if os.path.exists(base_drc_path) else None,
            routed_drc_path=routed_drc_path if os.path.exists(routed_drc_path) else None,
            refill_baseline=refill_baseline,
            refill_routed=refill_routed,
            execution_status=status,
            execution_error=err,
            count_timed_out_as_zero=count_timed_out_as_zero,
            run_drc_if_missing=False,
            include_pads=include_pads,
        )
        # Reconcile against bench.py's recorded score when present.
        if "score" in row and status == "ok":
            b_sc = row["score"]
            sc_entry["reconciliation"]["bench_connections"] = b_sc.get("connections")
            sc_entry["reconciliation"]["bench_routed"] = b_sc.get("routed")
            sc_entry["reconciliation"]["bench_matches"] = (
                sc_entry["denominators"]["total_independent_connections"] == b_sc.get("connections")
                and sc_entry["independent_connections"]["raw_connected"] == b_sc.get("routed")
            )
        if compact_nets:
            groups = {"baseline_pad_groups", "pad_groups", "joined_groups", "split_groups"}
            sc_entry = dict(sc_entry, compact_nets=True)
            sc_entry["nets"] = {
                net: {k: v for k, v in row.items() if k not in groups}
                for net, row in sc_entry["nets"].items()
            }
        scores.append(sc_entry)
    return summarize_scores(scores)


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------

def _control_snapshot(board, api):
    """Use the KiCad 10 graph as a test oracle. Change only the loaded copy."""
    off = rt.off_board_pads(api, board)
    excluded = {int(p.this) for p, _ in off}
    layers = list(board.GetEnabledLayers().CuStack())
    raw, live = [], {}
    for pad in board.GetPads():
        if pad.GetNetCode() <= 0 or int(pad.this) in excluded:
            continue
        copper = [board.GetLayerName(layer) for layer in layers if pad.IsOnLayer(layer)]
        if not copper:
            continue
        pos = pad.GetPosition()
        live[int(pad.this)] = (len(raw), pad)
        raw.append(dict(uuid=pad.m_Uuid.AsString(), ref=pad.GetParentFootprint().GetReference(),
                        pad_number=pad.GetNumber(), x_nm=pos.x, y_nm=pos.y, layers=copper,
                        net=pad.GetNetname()))
    pads, ids, _ = assign_physical_pad_ids(raw)
    counts = rt.count_without_off_board(board, off)
    graph = board.GetConnectivity()
    groups = defaultdict(list)
    visited = set()
    for ptr, (i, pad) in live.items():
        if ptr in visited:
            continue
        group = {ptr}
        for peer in graph.GetConnectedItems(pad):
            key = int(peer.this)
            if key in live and peer.GetNetCode() == pad.GetNetCode():
                group.add(key)
        visited.update(group)
        groups[_norm_net(raw[i]["net"])].append(sorted(ids[live[key][0]] for key in group))
    return dict(pads=pads, pad_groups_by_net=dict(groups), kicad_unconnected=counts["unconnected"],
                unconnected_source="pcbnew")


def _control_inputs(path, mode):
    if rt.use_no_swig():
        with tempfile.TemporaryDirectory() as tmp:
            stripped, _ = rt.prepare(path, tmp)
            base = extract_kicad_board_snapshot(stripped)
            if base["copper"]["tracks"] or base["copper"]["vias"]:
                raise ValueError(f"{path}: stripped board has copper")
            designer = extract_kicad_board_snapshot(path) if mode == "gold" else None
    else:
        api = rt._pcbnew()
        board = api.LoadBoard(path)
        rt.strip_for_routing(api, board)
        if board.GetTracks() or any(not zone.GetIsRuleArea() for zone in board.Zones()):
            raise ValueError(f"{path}: stripped board has copper")
        base = _control_snapshot(board, api)
        designer = _control_snapshot(api.LoadBoard(path), api) if mode == "gold" else None
    record = {"board": os.path.splitext(os.path.basename(path))[0], "baseline": base}
    if designer is not None:
        record["designer"] = designer
    return record


CONTROL_MODES = ("noop", "gold")


def control_verdict(mode, record):
    """Test connectivity only. A complete design can have unrelated DRC errors."""
    base = record["baseline"]
    candidate = base if mode == "noop" else record["designer"]
    if not base["pads"] or not candidate["pads"]:
        raise ValueError(f"{record['board']}: missing pads")
    for snapshot in (base, candidate):
        count = snapshot.get("kicad_unconnected")
        if type(count) is not int or count < 0:
            raise ValueError(f"{record['board']}: invalid KiCad count")
    score = score_board_snapshot(record["board"], base, candidate, include_pads=False)
    nets = score["whole_nets"]
    conns = score["independent_connections"]
    rec = score["reconciliation"]
    opens = candidate["kicad_unconnected"]
    geometric = candidate.get("unconnected_source") == "geometry"
    if not rec["pad_identities_preserved"] or not rec["baseline_matches_kicad"]:
        status = "failed"
    elif mode == "gold" and opens > 0:
        # KiCad also counts isolated tracks and vias that have no pad.
        status = "incomplete_design"
    elif not rec["routed_matches_kicad"] or conns["split_from_baseline"]:
        status = "failed"
    elif mode == "noop":
        status = "failed" if any((nets["raw_complete"], nets["clean_complete"],
                                  conns["raw_connected"], conns["clean_connected"])) else "passed"
    else:
        status = ("passed" if nets["clean_complete"] == nets["routable"]
                  and conns["clean_connected"] == conns["total"] else "failed")
    verdict = dict(board=record["board"], status=status, kicad_open=None if geometric else opens,
                   pad_open=conns["open"], total=conns["total"], connected=conns["clean_connected"],
                   routable=nets["routable"], complete=nets["clean_complete"])
    if geometric:
        verdict["geometry_open"] = opens
    return verdict


def control_report(mode, records):
    if mode not in CONTROL_MODES or not records:
        raise ValueError("need a control mode and at least one board")
    verdicts = [control_verdict(mode, row) for row in records]
    if len({v["board"].casefold() for v in verdicts}) != len(records):
        raise ValueError("duplicate board name")
    counts = Counter(v["status"] for v in verdicts)
    return dict(mode=mode, records=records, verdicts=verdicts, attempts=len(records),
                passed=counts["passed"], failed=counts["failed"], skipped_checks=counts["incomplete_design"])


def _control_paths(paths, boards, demos):
    import bench
    inputs = []
    if demos:
        inputs = bench.demo_boards()
        if len(inputs) != len(bench.DEMOS):
            raise ValueError("missing KiCad demo boards")
    if boards:
        _, entries = bench.corpus_boards(boards)
        if not entries:
            raise ValueError("empty board corpus")
        inputs.extend(p for p, _ in entries)
    inputs.extend(paths)
    for path in inputs:
        if not path.lower().endswith(".kicad_pcb") or not os.path.isfile(path):
            raise ValueError(f"expected a KiCad board: {path}")
    return inputs


def _replay_assertions(saved):
    """Repeat the E1 requirement that each routable net is complete and clean."""
    if not saved["boards"]:
        raise ValueError("empty score report")
    results = []
    for board in saved["boards"]:
        drc = board["native_metrics"].get("new_drc_violations")
        if type(drc) is not int or drc < 0:
            raise ValueError(f"{board['board']}: invalid DRC count")
        required = []
        for name, net in sorted(board["nets"].items()):
            before, after = net["baseline_pad_groups"], net["pad_groups"]
            splits = diff_pad_groups(before, after)["split_groups"]
            routable = len(before) > 1
            complete = routable and len(after) == 1 and not splits
            if (net["routable"] != routable or net["component_count"] != len(after)
                    or net["raw_complete"] != complete or net["split_groups"] != splits):
                raise ValueError(f"{board['board']}: inconsistent pad groups on {name}")
            if routable:
                required.append(name)
        spec = {"intended_edit": {"required_complete_nets": required}}
        results.append(evaluate_assertions(spec, board))
    return dict(saved, assertion_results=results, assertions=summarize_assertions(results))


def run_control(mode, rescore, paths, boards, demos, output, *, replay_pairs=None):
    """Both tools use this path before they look for an executable or a live KiCad."""
    try:
        if rescore:
            if mode or paths or boards or demos:
                raise ValueError("--rescore takes only the saved report")
            if output and rt.same_file(output, rescore):
                raise ValueError("use a different file for the replay")
            with open(rescore, encoding="utf-8") as f:
                saved = json.load(f)
            if not isinstance(saved, dict):
                raise ValueError("expected a JSON report")
            if replay_pairs and "canonical" in saved:
                report = replay_pairs(saved)
            elif "assertion_results" in saved:
                report = _replay_assertions(saved)
            else:
                report = control_report(saved["mode"], saved["records"])
            if json.dumps(report, sort_keys=True) != json.dumps(saved, sort_keys=True):
                raise ValueError("the saved verdicts differ from the new scores")
        else:
            inputs = _control_paths(paths, boards, demos)
            if output and any(rt.same_file(output, path) for path in inputs):
                raise ValueError("the output would overwrite an input board")
            report = control_report(mode, [_control_inputs(p, mode) for p in inputs])
        # Use the original writer's layout for each report type.
        if "canonical" in report:
            text = json.dumps(report, sort_keys=True, indent=2, ensure_ascii=False, allow_nan=False)
        else:
            text = json.dumps(report, sort_keys="assertion_results" not in report,
                              separators=(",", ":"), allow_nan=False)
        if output:
            with open(output, "w", encoding="utf-8", newline="\n") as f:
                f.write(text + "\n")
        else:
            print(text)
        if "canonical" in report:
            return int(any(row["status"] != "complete" for row in report["canonical"]["boards"]))
        if "assertion_results" in report:
            return 0
        return int(report["failed"] > 0 or report["passed"] == 0)
    except (OSError, ValueError, KeyError, TypeError, RuntimeError, AttributeError, IndexError) as exc:
        print(f"self-test: {exc}", file=sys.stderr)
        return 2


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    if argv and argv[0].startswith("-") and argv[0] not in ("-h", "--help"):
        parser = argparse.ArgumentParser(description="Check connectivity without a router.")
        group = parser.add_mutually_exclusive_group(required=True)
        group.add_argument("--mode", choices=CONTROL_MODES)
        group.add_argument("--rescore", metavar="REPORT")
        parser.add_argument("--boards", help="Board corpus directory")
        parser.add_argument("--demos", action="store_true")
        parser.add_argument("--json", help="Write the inputs and verdicts to this file")
        parser.add_argument("paths", nargs="*")
        args = parser.parse_args(argv)
        return run_control(args.mode, args.rescore, args.paths, args.boards, args.demos, args.json)

    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0],
                                     epilog="Self-test: --mode {noop,gold} [--demos] [--boards DIR] "
                                            "[BOARD ...] [--json FILE] or --rescore FILE")
    sub = parser.add_subparsers(dest="cmd", required=True)

    p_board = sub.add_parser("score-board", help="Score a stripped/routed KiCad board pair (or standalone board)")
    p_board.add_argument("--stripped", help="Path to stripped baseline .kicad_pcb (optional if --routed given)")
    p_board.add_argument("--routed", help="Path to routed .kicad_pcb (omit for missing output)")
    p_board.add_argument("--baseline-drc", help="Path to baseline DRC JSON")
    p_board.add_argument("--routed-drc", help="Path to routed DRC JSON")
    p_board.add_argument("--refill", action="store_true", help="Refill zones when reading boards")
    p_board.add_argument("--execution-status", default="ok", choices=EXECUTION_STATUSES)
    p_board.add_argument("--execution-error", default="")
    p_board.add_argument("--no-drc", action="store_true", help="Do not invoke kicad-cli when DRC JSON is absent")
    p_board.add_argument("--omit-pads", action="store_true", help="Omit full physical pad list from JSON output")
    p_board.add_argument("--json", help="Write JSON result to this path (default: stdout)")

    p_bench = sub.add_parser("score-bench", help="Score all boards from a bench.py run")
    p_bench.add_argument("--bench-json", required=True, nargs="+", help="One or more bench.py JSON files")
    p_bench.add_argument("--artifacts-dir", required=True, nargs="+", help="Artifact directory per bench JSON")
    p_bench.add_argument("--include-pads", action="store_true", help="Include per-pad records in JSON")
    p_bench.add_argument("--compact-nets", action="store_true",
                         help="Omit pad groups from reports. Assertions need the full JSON.")
    p_bench.add_argument("--json", help="Write suite JSON summary to this path")
    p_bench.add_argument("--markdown", help="Write Markdown table to this path")

    p_snap = sub.add_parser("score-snapshot", help="Score a saved pure-Python snapshot JSON")
    p_snap.add_argument("snapshot", help="JSON with board, baseline, routed, baseline_drc, routed_drc")
    p_snap.add_argument("--json", help="Write score JSON to this path (default: stdout)")

    p_assert = sub.add_parser("check-assertions", help="Evaluate CopperBench assertions against a score JSON")
    p_assert.add_argument("--spec", required=True, help="Assertion spec JSON (single dict or list)")
    p_assert.add_argument("--score", required=True, help="Board score JSON (from score-board or score-snapshot)")
    p_assert.add_argument("--dsn", help="Optional baseline DSN for copper-diff evaluation")
    p_assert.add_argument("--ses", help="Optional routed SES for copper-diff evaluation")
    p_assert.add_argument("--copper-diff", help="Optional precomputed copper diff JSON")
    p_assert.add_argument("--refusal-reported", action="store_true")
    p_assert.add_argument("--json", help="Write assertion result JSON to this path (default: stdout)")

    args = parser.parse_args(argv)

    if args.cmd == "score-board":
        res = score_kicad_pair(
            args.stripped,
            args.routed,
            baseline_drc_path=args.baseline_drc,
            routed_drc_path=args.routed_drc,
            refill_baseline=args.refill,
            refill_routed=args.refill,
            execution_status=args.execution_status,
            execution_error=args.execution_error,
            run_drc_if_missing=not args.no_drc,
            include_pads=not args.omit_pads,
        )
        text = json.dumps(res, indent=2)
        if args.json:
            with open(args.json, "w", encoding="utf-8") as f:
                f.write(text + "\n")
        else:
            print(text)
        return 0

    if args.cmd == "score-bench":
        if len(args.bench_json) != len(args.artifacts_dir):
            parser.error("--bench-json and --artifacts-dir must have the same count")
        all_scores = []
        for bj, adir in zip(args.bench_json, args.artifacts_dir):
            with open(bj, encoding="utf-8") as f:
                rows = json.load(f)
            suite = score_bench_run(rows, adir, include_pads=args.include_pads, compact_nets=args.compact_nets)
            all_scores.extend(suite["boards"])
        summary = summarize_scores(all_scores)
        md = format_markdown_table(summary)
        if args.json:
            with open(args.json, "w", encoding="utf-8") as f:
                json.dump(summary, f, indent=2)
                f.write("\n")
        if args.markdown:
            with open(args.markdown, "w", encoding="utf-8") as f:
                f.write(md + "\n")
        if not args.json and not args.markdown:
            print(md)
        return 0 if not summary["reconciliation_discrepancies"] else 1

    if args.cmd == "score-snapshot":
        with open(args.snapshot, encoding="utf-8") as f:
            payload = json.load(f)
        res = score_board_snapshot(
            payload["board"],
            payload["baseline"],
            payload.get("routed"),
            baseline_drc=payload.get("baseline_drc"),
            routed_drc=payload.get("routed_drc"),
            execution_status=payload.get("execution_status", "ok"),
            execution_error=payload.get("execution_error", ""),
        )
        text = json.dumps(res, indent=2)
        if args.json:
            with open(args.json, "w", encoding="utf-8") as f:
                f.write(text + "\n")
        else:
            print(text)
        return 0

    if args.cmd == "check-assertions":
        with open(args.spec, encoding="utf-8") as f:
            spec_data = json.load(f)
        with open(args.score, encoding="utf-8") as f:
            board_score = json.load(f)
        cdiff = None
        if args.copper_diff:
            with open(args.copper_diff, encoding="utf-8") as f:
                cdiff = json.load(f)
        elif args.dsn and args.ses:
            with open(args.dsn, encoding="utf-8") as f:
                dsn_text = f.read()
            with open(args.ses, encoding="utf-8") as f:
                ses_text = f.read()
            cdiff = copper_diff_from_dsn_ses(dsn_text, ses_text)
        specs = spec_data if isinstance(spec_data, list) else [spec_data]
        try:
            results = [evaluate_assertions(s, board_score, cdiff, args.refusal_reported) for s in specs]
        except ValueError as exc:
            parser.error(str(exc))
        out = {"summary": summarize_assertions(results), "results": results}
        text = json.dumps(out, indent=2)
        if args.json:
            with open(args.json, "w", encoding="utf-8") as f:
                f.write(text + "\n")
        else:
            print(text)
        return 0 if all(r["passed"] for r in results) else 1

    return 2  # pragma: no cover


if __name__ == "__main__":
    sys.exit(main())
