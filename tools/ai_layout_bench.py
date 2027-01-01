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
    drc_parsed = _try_parse_json(drc_proc.stdout)
    combined = (drc_proc.stdout or "") + "\n" + (drc_proc.stderr or "")
    if drc_parsed is not None:
        filtered_count = drc_parsed.get("filtered_violations", drc_parsed.get("violations"))
        raw_count = drc_parsed.get("raw_violations")
        excluded = drc_parsed.get("excluded_categories", drc_parsed.get("excluded", []))
        unconn = drc_parsed.get("unconnected")
    else:
        filtered_count = _extract_int_match(combined, [
            r"filtered[_\s]+violations?\s*[:=]\s*(\d+)",
            r"violations?\s*[:=]\s*(\d+)",
        ])
        raw_count = _extract_int_match(combined, [r"raw[_\s]+violations?\s*[:=]\s*(\d+)"])
        excluded = []
        unconn = _extract_int_match(combined, [r"unconnected\s*[:=]\s*(\d+)"])
    results["same_rules_drc"] = {
        "script": _rel_posix(drc_script, checkout_dir),
        "exit_code": drc_proc.returncode,
        "passed": drc_proc.returncode == 0,
        "filtered_violations": filtered_count,
        "raw_violations": raw_count,
        "excluded_categories": sorted(excluded) if isinstance(excluded, list) else excluded,
        "unconnected": unconn,
        "parsed": drc_parsed,
        "stdout_tail": (drc_proc.stdout or "").strip()[-1000:],
        "stderr_tail": (drc_proc.stderr or "").strip()[-1000:],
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
    new_v = rt.new_violations(
        {
            "signatures": routed_err_drc["signatures"],
            "violations": routed_err_drc["violations"],
            "violation_types": routed_err_drc["violation_types"],
        },
        {
            "signatures": baseline_drc["signatures"],
            "violations": baseline_drc["violations"],
            "violation_types": baseline_drc["violation_types"],
        },
    )
    if new_v is None:
        raise AdapterError("KiCad DRC comparison could not verify violation identity")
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
            "new_drc_violations": len(new_v),
            "raw_drc_violations": raw_all_drc["violations"],
            "filtered_drc_violations": judges["same_rules_drc"]["filtered_violations"],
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

    referee_passed = sum(1 for r in runs if r["judges"]["referee"]["passed"])
    zero_new_drc = sum(1 for r in runs if r["drc"]["new_violations_by_identity"]["count"] == 0)
    same_rules_passed = sum(1 for r in runs if r["judges"]["same_rules_drc"]["passed"])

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
        "summary": {
            "total_runs": len(runs),
            "referee_passed": referee_passed,
            "same_rules_passed": same_rules_passed,
            "zero_new_drc": zero_new_drc,
            "all_passed": (
                len(runs) > 0
                and referee_passed == len(runs)
                and same_rules_passed == len(runs)
                and zero_new_drc == len(runs)
            ),
        },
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
