#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Optional external adapter for comparing Kelvin against the other routers (Plan item 495).

Kelvin is kept completely outside the HyperRoute engine and KiCad plugins. This adapter:
  - Operates exclusively on private temporary copies of stripped boards and original rules.
  - Verifies source files and directories are byte-identical before and after every run.
  - Rejects any output whose board or project design rules were altered.
  - Blocks network access during Kelvin execution (unshare -rn + isolated HOME + KELVIN_OFFLINE=1).
  - Records exact Kelvin version, commit, binary SHA-256, CLI options, and input file SHA-256 hashes.
  - Scores open pad groups and new DRC violations with KiCad 10.0.9.
  - Reports complete, partial, failed, and unavailable runs separately (never counting a failed,
    partial, rule-changed, source-mutated, or unavailable run as complete).
"""
from collections import Counter
import argparse
import datetime
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import kicad_noswig  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402

STATUS_COMPLETE = "complete"
STATUS_PARTIAL = "partial"
STATUS_FAILED = "failed"
STATUS_UNAVAILABLE = "unavailable"
KNOWN_STATUSES = (STATUS_COMPLETE, STATUS_PARTIAL, STATUS_FAILED, STATUS_UNAVAILABLE)

OUTCOME_OK = "ok"
OUTCOME_PARTIAL = "partial"
OUTCOME_BUILD_FAILURE = "build_failure"
OUTCOME_UNAVAILABLE = "unavailable"
OUTCOME_NETWORK_BLOCK_UNAVAILABLE = "network_block_unavailable"
OUTCOME_CRASH = "crash"
OUTCOME_TIME_LIMIT = "time_limit"
OUTCOME_NO_OUTPUT = "no_output"
OUTCOME_RULE_CHANGED = "rule_changed"
OUTCOME_SOURCE_MUTATED = "source_mutated"
OUTCOME_DRC_FAILED = "drc_failed"

KELVIN_OUTCOMES = (
    OUTCOME_OK,
    OUTCOME_PARTIAL,
    OUTCOME_BUILD_FAILURE,
    OUTCOME_UNAVAILABLE,
    OUTCOME_NETWORK_BLOCK_UNAVAILABLE,
    OUTCOME_CRASH,
    OUTCOME_TIME_LIMIT,
    OUTCOME_NO_OUTPUT,
    OUTCOME_RULE_CHANGED,
    OUTCOME_SOURCE_MUTATED,
    OUTCOME_DRC_FAILED,
)

_PCB_UUID_RE = re.compile(r'\((?:uuid|tstamp)\s+"?[^()"\s]+"?\)')

# Preserve all setup fields except display, plotting and origin preferences.
_NON_RULE_SETUP = {"pcbplotparams", "aux_axis_origin", "grid_origin"}

_PROXY_ENV_KEYS = (
    "http_proxy", "https_proxy", "HTTP_PROXY", "HTTPS_PROXY",
    "all_proxy", "ALL_PROXY", "no_proxy", "NO_PROXY",
)


def _write_json_atomic(path, payload):
    parent = os.path.dirname(os.path.abspath(path))
    os.makedirs(parent, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=parent) as work:
        tmp = os.path.join(work, "report.json")
        with open(tmp, "w", encoding="utf-8", newline="\n") as f:
            json.dump(payload, f, indent=2)
            f.write("\n")
        os.replace(tmp, path)


def _check_destinations(sources, destinations):
    """Refuse aliases, including hard links and paths to project companions."""
    protected = [p for board in sources if board for p in _companion_paths(board)]
    for dest in destinations:
        if dest:
            if any(kr.same_file(dest, path) for path in protected):
                raise ValueError("The output path must differ from each input and other output.")
            protected.append(dest)


def canonical_pcb_sha256(path):
    """SHA-256 of a .kicad_pcb with volatile UUID/tstamp tokens removed."""
    if not path or not os.path.isfile(path):
        return None
    with open(path, encoding="utf-8", errors="surrogateescape") as f:
        text = f.read()
    norm = _PCB_UUID_RE.sub("", text).replace("\r\n", "\n")
    return hashlib.sha256(norm.encode("utf-8", errors="surrogateescape")).hexdigest()


def kelvin_binary_path(kelvin_dir):
    """Expected compiled binary path for kelvin-cli inside `kelvin_dir`."""
    exe = ".exe" if os.name == "nt" else ""
    return os.path.join(os.path.abspath(kelvin_dir), "target", "release", "kelvin" + exe)


def _companion_paths(board_path):
    stem = os.path.splitext(board_path)[0]
    return [board_path, stem + ".kicad_pro", stem + ".kicad_dru"]


def snapshot_source_files(*board_paths):
    """Snapshot file hashes and parent directory listings for source immutability checks."""
    files = {}
    dirs = {}
    for bp in board_paths:
        if not bp:
            continue
        for p in _companion_paths(os.path.abspath(bp)):
            files[p] = kr.file_sha256(p) if os.path.isfile(p) else None
        parent = os.path.dirname(os.path.abspath(bp))
        if os.path.isdir(parent) and parent not in dirs:
            dirs[parent] = sorted(os.listdir(parent))
    return {"files": files, "dirs": dirs}


def verify_source_unchanged(snapshot):
    """Return a list of source mutation descriptions; empty means byte-identical and clean."""
    diffs = []
    for path, before_sha in sorted(snapshot["files"].items()):
        after_sha = kr.file_sha256(path) if os.path.isfile(path) else None
        if before_sha != after_sha:
            name = os.path.basename(path)
            if before_sha is None:
                diffs.append(f"unexpected file created: {name}")
            elif after_sha is None:
                diffs.append(f"source file deleted: {name}")
            else:
                diffs.append(f"source file modified: {name} ({before_sha[:12]} -> {after_sha[:12]})")
    for parent, before_entries in sorted(snapshot["dirs"].items()):
        after_entries = sorted(os.listdir(parent)) if os.path.isdir(parent) else []
        added = sorted(set(after_entries) - set(before_entries))
        removed = sorted(set(before_entries) - set(after_entries))
        if added:
            diffs.append(f"sidecar created in source directory: {', '.join(added)}")
        if removed:
            diffs.append(f"entry removed from source directory: {', '.join(removed)}")
    return diffs


def _normalize_atom(value):
    try:
        fval = float(value)
    except (TypeError, ValueError):
        return str(value)
    return fval


def _normalize_sexpr(node):
    if not node.is_list:
        return node.value if node.quoted else _normalize_atom(node.value)
    return tuple(_normalize_sexpr(ch) for ch in node.items)


def _extract_setup_rules(setup_node):
    rules = {}
    for child in setup_node.items[1:]:
        if child.is_list and child.head not in _NON_RULE_SETUP:
            rules.setdefault(child.head, []).append(_normalize_sexpr(child))
    return rules


def _extract_keepout_zone(zone_node):
    if zone_node.find("keepout") is None or kicad_noswig._zone_is_temporary_keepout(zone_node):
        return None
    # A custom rule can refer to the area by name. Keep each contour and its arcs.
    return tuple(_normalize_sexpr(child) for child in zone_node.items[1:]
                 if child.head in ("name", "layer", "layers", "keepout", "polygon", "placement"))


def _local_rules(node):
    return tuple(_normalize_sexpr(child) for child in node.items[1:] if child.head in (
        "clearance", "solder_mask_margin", "solder_paste_margin", "solder_paste_margin_ratio",
        "zone_connect", "thermal_width", "thermal_gap", "thermal_bridge_width", "net_tie_pad_groups",
    ))


def _extract_footprint_pad_nets(fp_node):
    ref = ""
    pads = []
    for child in fp_node.items[1:]:
        if not child.is_list or not child.items:
            continue
        key = child.atom(0, "")
        if key == "property" and child.atom(1, "") == "Reference":
            ref = child.atom(2, "")
        elif key == "fp_text" and child.atom(1, "") == "reference":
            ref = child.atom(2, "")
        elif key == "pad":
            pad_num = child.atom(1, "")
            pad_net = ""
            for psub in child.items[4:]:
                if psub.is_list and psub.atom(0, "") == "net":
                    pad_net = psub.atom(2, "") if len(psub.items) >= 3 else psub.atom(1, "")
            pads.append((pad_num, pad_net, _local_rules(child)))
    return ref, _local_rules(fp_node), Counter(pads)


def _extract_pro_rules(pro_path):
    if not os.path.isfile(pro_path):
        return None
    with open(pro_path, "rb") as f:
        raw = f.read()
    digest = hashlib.sha256(raw).hexdigest()
    data = json.loads(raw)
    if not isinstance(data, dict):
        raise ValueError("The KiCad project must be a JSON object.")
    return digest


def extract_board_rules(pcb_path):
    """Extract canonical design rules from a .kicad_pcb and its companion .kicad_pro/.kicad_dru."""
    with open(pcb_path, encoding="utf-8") as f:
        text = f.read()
    roots = kicad_noswig.parse_sexpr(text)
    if len(roots) != 1 or not roots[0].is_list or roots[0].atom(0, "") != "kicad_pcb":
        raise ValueError(f"not a KiCad board S-expression: {pcb_path}")
    board = roots[0]

    layers = {}
    thickness = None
    setup_rules = {}
    net_classes = {}
    named_nets = Counter()
    keepouts = []
    pad_nets = Counter()

    for child in board.items[1:]:
        if not child.is_list or not child.items:
            continue
        key = child.atom(0, "")
        if key == "layers":
            for lnode in child.items[1:]:
                if lnode.is_list and len(lnode.items) >= 3:
                    lid = lnode.atom(0, "")
                    lname = lnode.atom(1, "")
                    ltype = lnode.atom(2, "")
                    if lname.endswith(".Cu") or lname == "Edge.Cuts":
                        layers[lid] = (lname, ltype)
        elif key == "general":
            for sub in child.items[1:]:
                if sub.is_list and sub.atom(0, "") == "thickness":
                    thickness = _normalize_atom(sub.atom(1, ""))
        elif key == "setup":
            if setup_rules:
                raise ValueError("Duplicate board setup.")
            setup_rules = _extract_setup_rules(child)
        elif key == "net_class":
            cname = child.atom(1, "")
            cprops = {}
            cnets = []
            for sub in child.items[3:]:
                if sub.is_list and sub.items:
                    skey = sub.atom(0, "")
                    if skey == "add_net":
                        cnets.append(sub.atom(1, ""))
                    else:
                        cprops[skey] = [_normalize_sexpr(x) for x in sub.items[1:]]
            net_classes[cname] = {"props": cprops, "nets": sorted(cnets)}
        elif key == "net":
            named_nets[tuple(n.value for n in child.items[1:])] += 1
        elif key == "zone":
            ko = _extract_keepout_zone(child)
            if ko is not None:
                keepouts.append(ko)
        elif key in ("footprint", "module"):
            ref, rules, pads = _extract_footprint_pad_nets(child)
            pad_nets[(ref, rules, frozenset(pads.items()))] += 1
            for zone in child.find_all("zone"):
                ko = _extract_keepout_zone(zone)
                if ko is not None:
                    keepouts.append((ref, ko))

    stem = os.path.splitext(pcb_path)[0]
    dru_path = stem + ".kicad_dru"
    return {
        "layers": layers,
        "thickness": thickness,
        "setup": setup_rules,
        "net_classes": net_classes,
        "named_nets": named_nets,
        "keepouts": Counter(keepouts),
        "pad_nets": pad_nets,
        "pro": _extract_pro_rules(stem + ".kicad_pro"),
        "dru_sha256": kr.file_sha256(dru_path) if os.path.isfile(dru_path) else None,
        "project_rules_cli": kr.project_rules(pcb_path),
    }


def compare_board_rules(before, after, *, output_dir_companions=None):
    """Compare original board/project rules against routed output rules. Returns list of diffs."""
    diffs = []
    if before["layers"] != after["layers"]:
        diffs.append("copper or Edge.Cuts layers changed")
    if before["thickness"] != after["thickness"]:
        diffs.append(f"board thickness changed ({before['thickness']} -> {after['thickness']})")
    if before["setup"] != after["setup"]:
        all_keys = sorted(set(before["setup"]) | set(after["setup"]))
        changed = [k for k in all_keys if before["setup"].get(k) != after["setup"].get(k)]
        diffs.append(f"board setup rules changed: {', '.join(changed)}")
    if before["net_classes"] != after["net_classes"]:
        diffs.append("embedded net_class rules changed")
    if before["named_nets"] != after["named_nets"]:
        diffs.append("board net table changed")
    if before["keepouts"] != after["keepouts"]:
        diffs.append("keepout rule areas changed")
    if before["pad_nets"] != after["pad_nets"]:
        diffs.append("footprint rules or pad-to-net assignments changed")
    if before["pro"] != after["pro"]:
        diffs.append("companion .kicad_pro rules changed")
    if before["dru_sha256"] != after["dru_sha256"]:
        diffs.append("companion .kicad_dru rules changed")
    if before["project_rules_cli"] != after["project_rules_cli"]:
        diffs.append("effective project_rules() minimums changed")
    if output_dir_companions:
        for ext, orig_sha, out_sha in output_dir_companions:
            if out_sha is not None and out_sha != orig_sha:
                diffs.append(f"router wrote altered companion {ext}")
    return diffs


def probe_network_isolation(runner=None):
    """Check whether unprivileged kernel network namespace isolation (`unshare -rn`) works."""
    if os.name == "nt":
        return False, None, "unshare -rn is unavailable on Windows"
    unshare = shutil.which("unshare")
    if not unshare:
        return False, None, "unshare executable not found on PATH"
    exec_fn = runner or kr.run_tree
    try:
        code, _out, err = exec_fn([unshare, "-rn", "--", "true"], 10)
    except OSError as exc:
        return False, None, f"unshare -rn probe failed: {exc}"
    if code == 0:
        return True, unshare, None
    detail = (err or f"exit {code}").strip()[-200:]
    return False, None, f"unshare -rn unavailable: {detail}"


def build_isolated_env(env_home):
    """Create a sanitized offline environment inside a private temporary directory."""
    os.makedirs(env_home, exist_ok=True)
    cfg = os.path.join(env_home, "config")
    data = os.path.join(env_home, "data")
    cache = os.path.join(env_home, "cache")
    tmp = os.path.join(env_home, "tmp")
    for d in (cfg, data, cache, tmp):
        os.makedirs(d, exist_ok=True)
    env = dict(os.environ)
    for k in _PROXY_ENV_KEYS:
        env.pop(k, None)
    env.update({
        "KELVIN_OFFLINE": "1",
        "HOME": env_home,
        "XDG_CONFIG_HOME": cfg,
        "XDG_DATA_HOME": data,
        "XDG_CACHE_HOME": cache,
        "KICAD_CONFIG_HOME": os.path.join(cfg, "kicad"),
        "TMPDIR": tmp,
    })
    return env


def probe_kelvin_version(binary_path, kelvin_dir=None, *, unshare_bin, env, stage_runner=None):
    """Collect exact Kelvin CLI version string, git commit, and describe label."""
    info = {
        "cli_version": None,
        "commit": None,
        "describe": None,
        "binary_sha256": kr.file_sha256(binary_path),
    }
    runner = stage_runner or kr.run_tree
    cmd = [unshare_bin, "-rn", "--", binary_path, "--version"]
    code, out, err = runner(cmd, 15, env=env, cwd=env["HOME"])
    text = (out or err or "").strip()
    if code != 0 or not text:
        raise ValueError(f"Kelvin version check failed (exit {code}): {text[-200:]}")
    info["cli_version"] = text.splitlines()[0].strip()
    if kelvin_dir and os.path.exists(os.path.join(kelvin_dir, ".git")):
        for key, git_args in (
            ("commit", ["git", "-C", kelvin_dir, "rev-parse", "HEAD"]),
            ("describe", ["git", "-C", kelvin_dir, "describe", "--tags", "--always"]),
        ):
            proc = kr.run_hidden(git_args, capture_output=True, text=True, timeout=10)
            if proc.returncode or not proc.stdout.strip():
                raise ValueError(f"Cannot read Kelvin {key}: {proc.stderr.strip()}")
            info[key] = proc.stdout.strip()
    return info


def _parse_kelvin_json(stdout_text):
    if not stdout_text:
        return None
    for line in reversed(stdout_text.splitlines()):
        s = line.strip()
        if s.startswith("{") and s.endswith("}"):
            try:
                data = json.loads(s)
                if isinstance(data, dict):
                    return data
            except ValueError:
                continue
    return None


def _summarize_kelvin_report(data):
    if not isinstance(data, dict):
        return None
    out = {}
    for key in ("routed", "of", "open_count", "board_opens", "net_opens",
                "stopped", "vias", "length_mm", "seconds"):
        if key in data:
            out[key] = data[key]
    if isinstance(data.get("skipped"), list):
        out["skipped_count"] = len(data["skipped"])
    if isinstance(data.get("warnings"), list):
        out["warning_count"] = len(data["warnings"])
    if isinstance(data.get("written"), list):
        out["written_count"] = len(data["written"])
    return out


def _collect_input_hashes(pcb, source_board=None):
    inputs = {}
    for bp, outdir in ((source_board, None), (pcb, os.path.dirname(os.path.abspath(pcb)) if pcb else None)):
        if not bp:
            continue
        for path in _companion_paths(bp):
            digest = kr.file_sha256(path)
            if digest:
                key = kr.portable_input_path(path, outdir=outdir)
                inputs[key] = digest
    return {k: inputs[k] for k in sorted(inputs)}


def run_kelvin(kelvin_dir, pcb, pcb_out, *, time_limit=None, provenance_path=None,
               source_board=None, kelvin_bin=None, extra_args=(),
               stage_runner=None, network_probe=None, version_probe=None):
    """Run Kelvin headlessly on a private copy with blocked network and strict rule/source guards.

    Returns 0 on clean exit, 2 on time-limit/partial output, or non-zero on refusal/failure.
    Never modifies `pcb`, its companion rule files, or `source_board`.
    """
    kelvin_dir = os.path.abspath(kelvin_dir) if kelvin_dir else None
    binary_path = os.path.abspath(kelvin_bin) if kelvin_bin else (
        kelvin_binary_path(kelvin_dir) if kelvin_dir else None
    )
    _check_destinations((pcb, source_board), (pcb_out, provenance_path))
    if any(arg.startswith(("-o", "--out", "--max-seconds")) for arg in extra_args):
        raise ValueError("The adapter sets the output path and the time limit.")
    runner = stage_runner or kr.run_tree
    input_hashes = _collect_input_hashes(pcb, source_board)
    replacements = ((binary_path, "<kelvin>/target/release/kelvin"),) if not kelvin_bin else (
        (binary_path, "<kelvin-bin>"),)
    options_record = {
        "max_seconds": max(1, int(time_limit)) if time_limit is not None else None,
        "json": True,
        "extra_args": kr.sanitize_provenance_command(extra_args),
        "block_network": True,
    }

    def write_prov(status, outcome, stages, failed_stage, *, exit_code=None, signal_num=None,
                   timed_out=False, output_sha256=None, copper_sha256=None,
                   refusal_reason=None, error=None, version_info=None,
                   source_unchanged=None, rules_preserved=None, rule_diffs=None,
                   kelvin_report=None, net_info=None):
        if not provenance_path:
            return
        vinfo = version_info or {}
        payload = {
            "router": "kelvin",
            "backend": "cpu",
            "status": status,
            "outcome": outcome,
            "binary_path": kr.sanitize_provenance_path(binary_path, replacements),
            "binary_sha256": vinfo.get("binary_sha256") or kr.file_sha256(binary_path),
            "kelvin_version": vinfo.get("cli_version"),
            "kelvin_commit": vinfo.get("commit"),
            "kelvin_describe": vinfo.get("describe"),
            "options": options_record,
            "inputs": input_hashes,
            "source_unchanged": source_unchanged,
            "rules_preserved": rules_preserved,
            "rule_diffs": list(rule_diffs or []),
            "network_isolation": net_info or {
                "blocked": False,
                "method": None,
                "kelvin_offline_env": True,
                "isolated_home": True,
            },
            "exit_code": exit_code,
            "signal": signal_num,
            "timed_out": bool(timed_out),
            "output_sha256": output_sha256,
            "copper_sha256": copper_sha256,
            "kelvin_report": kelvin_report,
            "stages": stages,
            "failed_stage": failed_stage,
            "shims": [],
            "format_downgrade": None,
            "zone_refill": "bench_kicad_pipeline",
        }
        if refusal_reason:
            payload["refusal_reason"] = refusal_reason
        if error:
            payload["error"] = error
        _write_json_atomic(provenance_path, payload)

    # 1. Missing board check -> unavailable, never complete.
    if not pcb or not os.path.isfile(pcb):
        msg = f"missing board: {kr.sanitize_provenance_path(pcb)}"
        stage = {
            "stage": "input",
            "outcome": OUTCOME_UNAVAILABLE,
            "command": [],
            "exit_code": 2,
            "timed_out": False,
            "seconds": 0.0,
            "shims": [],
            "error": msg,
        }
        write_prov(
            STATUS_UNAVAILABLE, OUTCOME_UNAVAILABLE, [stage], "input",
            exit_code=2, refusal_reason=msg, error=msg,
        )
        return 2

    if source_board and not os.path.isfile(source_board):
        msg = f"missing source board: {kr.sanitize_provenance_path(source_board)}"
        stage = {
            "stage": "input",
            "outcome": OUTCOME_UNAVAILABLE,
            "command": [],
            "exit_code": 2,
            "timed_out": False,
            "seconds": 0.0,
            "shims": [],
            "error": msg,
        }
        write_prov(
            STATUS_UNAVAILABLE, OUTCOME_UNAVAILABLE, [stage], "input",
            exit_code=2, refusal_reason=msg, error=msg,
        )
        return 2

    # 2. Binary availability check -> unavailable.
    if not binary_path or not os.path.isfile(binary_path):
        msg = f"missing kelvin binary: {kr.sanitize_provenance_path(binary_path)}"
        stage = {
            "stage": "build",
            "outcome": OUTCOME_BUILD_FAILURE,
            "command": [],
            "exit_code": 127,
            "timed_out": False,
            "seconds": 0.0,
            "shims": [],
            "error": msg,
        }
        write_prov(
            STATUS_UNAVAILABLE, OUTCOME_BUILD_FAILURE, [stage], "build",
            exit_code=127, refusal_reason=msg, error=msg,
        )
        return 127

    # Refuse before any Kelvin process starts if isolation is unavailable.
    probe_fn = network_probe or probe_network_isolation
    net_ok, unshare_bin, net_err = probe_fn()
    if not net_ok or not unshare_bin:
        msg = net_err or "network blocking unavailable"
        stage = {
            "stage": "isolation",
            "outcome": OUTCOME_NETWORK_BLOCK_UNAVAILABLE,
            "command": [],
            "exit_code": 126,
            "timed_out": False,
            "seconds": 0.0,
            "shims": [],
            "error": msg,
        }
        write_prov(
            STATUS_UNAVAILABLE, OUTCOME_NETWORK_BLOCK_UNAVAILABLE, [stage], "isolation",
            exit_code=126, refusal_reason=msg, error=msg,
            net_info={
                "blocked": False,
                "method": None,
                "kelvin_offline_env": True,
                "isolated_home": True,
                "error": msg,
            },
        )
        return 126
    net_info = {
        "blocked": True,
        "method": "unshare -rn",
        "kelvin_offline_env": True,
        "isolated_home": True,
    }

    # 4. Snapshot source files & private workspace setup.
    source_snap = snapshot_source_files(pcb, source_board)
    work = tempfile.mkdtemp(prefix="kr-kelvin-")
    replacements += ((work, "<work>"), (unshare_bin, "unshare"))
    try:
        in_dir = os.path.join(work, "input")
        out_dir = os.path.join(work, "output")
        env_home = os.path.join(work, "env_home")
        os.makedirs(in_dir, exist_ok=True)
        os.makedirs(out_dir, exist_ok=True)
        iso_env = build_isolated_env(env_home)

        try:
            if version_probe is not None:
                version_info = version_probe(binary_path, kelvin_dir)
            else:
                version_info = probe_kelvin_version(
                    binary_path, kelvin_dir, unshare_bin=unshare_bin,
                    env=iso_env, stage_runner=stage_runner,
                )

        except (OSError, ValueError, subprocess.TimeoutExpired) as exc:
            msg = str(exc)
            write_prov(STATUS_UNAVAILABLE, OUTCOME_UNAVAILABLE, [], "version",
                       exit_code=127, refusal_reason=msg, error=msg, net_info=net_info)
            return 127

        base_name = os.path.basename(pcb)
        work_pcb = os.path.join(in_dir, base_name)
        shutil.copyfile(pcb, work_pcb)
        kr.copy_project_rules(pcb, work_pcb)
        staged_pcb = os.path.join(out_dir, base_name)
        input_sha = kr.file_sha256(work_pcb)

        # Capture original rules before Kelvin runs.
        try:
            if source_board and not kr.same_project_rules(source_board, work_pcb):
                raise ValueError("The stripped board has different project rules.")
            before_rules = extract_board_rules(work_pcb)
        except (OSError, ValueError, TypeError) as exc:
            msg = f"invalid input board rules: {exc}"
            stage = {
                "stage": "rules_before",
                "outcome": OUTCOME_CRASH,
                "command": [],
                "exit_code": 1,
                "timed_out": False,
                "seconds": 0.0,
                "shims": [],
                "error": msg,
            }
            write_prov(
                STATUS_FAILED, OUTCOME_CRASH, [stage], "rules_before",
                exit_code=1, refusal_reason=msg, error=msg,
                version_info=version_info, source_unchanged=True,
                rules_preserved=False, net_info=net_info,
            )
            return 1

        raw_cmd = [binary_path, "pcb", "autoroute", work_pcb, "-o", staged_pcb, "--json"]
        if time_limit is not None:
            raw_cmd += ["--max-seconds", str(max(1, int(time_limit)))]
        if extra_args:
            raw_cmd += list(extra_args)
        run_cmd = [unshare_bin, "-rn", "--", *raw_cmd]
        outer_timeout = (float(time_limit) + 15.0) if time_limit is not None else None

        t0 = time.perf_counter()
        try:
            code, out, err = runner(run_cmd, outer_timeout, env=iso_env, cwd=work)
        except OSError as exc:
            dt = round(time.perf_counter() - t0, 3)
            msg = f"cannot execute kelvin binary: {exc}"
            stage = {
                "stage": "build",
                "outcome": OUTCOME_BUILD_FAILURE,
                "command": kr.sanitize_provenance_command(run_cmd, replacements),
                "exit_code": 127,
                "timed_out": False,
                "seconds": dt,
                "shims": [],
                "error": msg,
            }
            write_prov(
                STATUS_UNAVAILABLE, OUTCOME_BUILD_FAILURE, [stage], "build",
                exit_code=127, refusal_reason=msg, error=msg,
                version_info=version_info, source_unchanged=True, net_info=net_info,
            )
            return 127
        dt = round(time.perf_counter() - t0, 3)

        # 5. Kill criterion: verify source files and source directories are untouched.
        source_diffs = verify_source_unchanged(source_snap)
        if source_diffs:
            msg = "source mutated during kelvin run: " + "; ".join(source_diffs)
            stage = {
                "stage": "source_guard",
                "outcome": OUTCOME_SOURCE_MUTATED,
                "command": kr.sanitize_provenance_command(run_cmd, replacements),
                "exit_code": code,
                "timed_out": code is None,
                "seconds": dt,
                "shims": [],
                "error": msg,
            }
            write_prov(
                STATUS_FAILED, OUTCOME_SOURCE_MUTATED, [stage], "source_guard",
                exit_code=code, timed_out=(code is None), refusal_reason=msg, error=msg,
                version_info=version_info, source_unchanged=False,
                rules_preserved=False, net_info=net_info,
            )
            return 1

        kelvin_json = _parse_kelvin_json(out)
        kelvin_report = _summarize_kelvin_report(kelvin_json)
        stopped_reason = (kelvin_report or {}).get("stopped")
        staged_ok = os.path.isfile(staged_pcb) and os.path.getsize(staged_pcb) > 0
        hit_time_limit = (code is None) or (stopped_reason == "time_limit")

        # Hard timeout with no usable output -> failed (time_limit).
        if code is None and not staged_ok:
            msg = "time limit reached without usable output"
            stage = {
                "stage": "route",
                "outcome": OUTCOME_TIME_LIMIT,
                "command": kr.sanitize_provenance_command(run_cmd, replacements),
                "exit_code": None,
                "timed_out": True,
                "seconds": dt,
                "shims": [],
                "error": msg,
            }
            write_prov(
                STATUS_FAILED, OUTCOME_TIME_LIMIT, [stage], "route",
                exit_code=None, timed_out=True, refusal_reason=msg, error=msg,
                version_info=version_info, source_unchanged=True,
                kelvin_report=kelvin_report, net_info=net_info,
            )
            return 124

        # Non-zero exit other than 2 (Kelvin partial/time-limit exit) -> crash/refusal failure.
        if code not in (0, 2) and not (code is None and staged_ok):
            sig = -code if (code is not None and code < 0) else None
            msg = ((err or out) or (f"terminated by signal {sig}" if sig else f"exit {code}"))[-500:].strip()
            stage = {
                "stage": "route",
                "outcome": OUTCOME_CRASH,
                "command": kr.sanitize_provenance_command(run_cmd, replacements),
                "exit_code": code,
                "signal": sig,
                "timed_out": False,
                "seconds": dt,
                "shims": [],
                "error": msg,
            }
            write_prov(
                STATUS_FAILED, OUTCOME_CRASH, [stage], "route",
                exit_code=code, signal_num=sig, timed_out=False,
                refusal_reason=msg, error=msg,
                version_info=version_info, source_unchanged=True,
                kelvin_report=kelvin_report, net_info=net_info,
            )
            return (128 + sig) if sig is not None else (code or 1)

        # Exit 0 or 2 without output file -> failed (no_output).
        if not staged_ok:
            msg = ((err or out) or f"kelvin exited {code} without writing output")[-500:].strip()
            outcome = OUTCOME_TIME_LIMIT if hit_time_limit else OUTCOME_NO_OUTPUT
            stage = {
                "stage": "route",
                "outcome": outcome,
                "command": kr.sanitize_provenance_command(run_cmd, replacements),
                "exit_code": code,
                "timed_out": hit_time_limit,
                "seconds": dt,
                "shims": [],
                "error": msg,
            }
            write_prov(
                STATUS_FAILED, outcome, [stage], "route",
                exit_code=code, timed_out=hit_time_limit,
                refusal_reason=msg, error=msg,
                version_info=version_info, source_unchanged=True,
                kelvin_report=kelvin_report, net_info=net_info,
            )
            return 124 if hit_time_limit else 1

        # 6. Kill criterion: verify Kelvin did NOT alter companion or embedded design rules.
        out_stem = os.path.splitext(staged_pcb)[0]
        in_stem = os.path.splitext(work_pcb)[0]
        src_stem = os.path.splitext(pcb)[0]
        output_dir_companions = []
        rule_diffs = []
        if kr.file_sha256(work_pcb) != input_sha:
            rule_diffs.append("private input board modified by router")
        for ext in (".kicad_pro", ".kicad_dru"):
            orig_sha = kr.file_sha256(src_stem + ext) if os.path.isfile(src_stem + ext) else None
            work_in_sha = kr.file_sha256(in_stem + ext) if os.path.isfile(in_stem + ext) else None
            if work_in_sha != orig_sha:
                rule_diffs.append(f"private input companion {ext} modified by router")
            out_comp = out_stem + ext
            out_sha = kr.file_sha256(out_comp) if os.path.isfile(out_comp) else None
            output_dir_companions.append((ext, orig_sha, out_sha))
            # Stage original companion rules beside output for extract_board_rules / project_rules
            # only when router did not write a differing one.
            if orig_sha is not None and out_sha is None:
                shutil.copyfile(src_stem + ext, out_comp)

        try:
            after_rules = extract_board_rules(staged_pcb)
        except (OSError, ValueError, TypeError) as exc:
            rule_diffs.append(f"output board parse error: {exc}")
            after_rules = None

        if after_rules is not None:
            rule_diffs.extend(
                compare_board_rules(before_rules, after_rules, output_dir_companions=output_dir_companions)
            )

        if rule_diffs:
            msg = "altered design rules: " + "; ".join(rule_diffs)
            stage = {
                "stage": "rule_guard",
                "outcome": OUTCOME_RULE_CHANGED,
                "command": kr.sanitize_provenance_command(run_cmd, replacements),
                "exit_code": code,
                "timed_out": hit_time_limit,
                "seconds": dt,
                "shims": [],
                "error": msg,
            }
            write_prov(
                STATUS_FAILED, OUTCOME_RULE_CHANGED, [stage], "rule_guard",
                exit_code=code, timed_out=hit_time_limit,
                refusal_reason=msg, error=msg,
                version_info=version_info, source_unchanged=True,
                rules_preserved=False, rule_diffs=rule_diffs,
                kelvin_report=kelvin_report, net_info=net_info,
            )
            return 1

        # 7. Output passed source and rule guards: promote to pcb_out for KiCad 10.0.9 scoring.
        os.makedirs(os.path.dirname(os.path.abspath(pcb_out)), exist_ok=True)
        with tempfile.TemporaryDirectory(dir=os.path.dirname(os.path.abspath(pcb_out))) as staging:
            tmp = os.path.join(staging, base_name)
            shutil.copyfile(staged_pcb, tmp)
            os.replace(tmp, pcb_out)
        raw_sha = kr.file_sha256(pcb_out)
        cu_sha = canonical_pcb_sha256(pcb_out)
        is_partial_exit = (code == 2 or hit_time_limit)
        outcome = OUTCOME_TIME_LIMIT if hit_time_limit else (OUTCOME_PARTIAL if is_partial_exit else OUTCOME_OK)
        status = STATUS_PARTIAL if is_partial_exit else STATUS_COMPLETE
        stage = {
            "stage": "route",
            "outcome": outcome,
            "command": kr.sanitize_provenance_command(run_cmd, replacements),
            "exit_code": code,
            "timed_out": hit_time_limit,
            "seconds": dt,
            "shims": [],
        }
        write_prov(
            status, outcome, [stage], None,
            exit_code=code, timed_out=hit_time_limit,
            output_sha256=raw_sha, copper_sha256=cu_sha,
            version_info=version_info, source_unchanged=True,
            rules_preserved=True, rule_diffs=[],
            kelvin_report=kelvin_report, net_info=net_info,
        )
        return 2 if is_partial_exit else 0
    finally:
        shutil.rmtree(work)


def drc_is_truncated(drc_report):
    """True if KiCad's DRC violation or open list reached any measured KiCad 10.0.9 limit
    (499 for clearance and unconnected_items, 199 for other violation types).
    """
    return bool(kr._physical().capped_types_for_report(drc_report, check_unconnected=True))


def verified_output(prov):
    """Permit KiCad to read only a staged result that passed the adapter checks."""
    return (prov.get("status") in (STATUS_COMPLETE, STATUS_PARTIAL)
            and prov.get("outcome") in (OUTCOME_OK, OUTCOME_PARTIAL, OUTCOME_TIME_LIMIT)
            and not prov.get("failed_stage") and prov.get("exit_code") in (0, 2, None)
            and prov.get("source_unchanged") is True and prov.get("rules_preserved") is True
            and (prov.get("network_isolation") or {}).get("blocked") is True)


def _verdict(row, *, require_physical=False):
    """Return status, reason and whether KiCad produced a usable score.

    Kill criterion guarantees:
      - A source mutation or rule change is ALWAYS failed, never complete.
      - An unavailable board/binary/network blocker is ALWAYS unavailable, never complete.
      - Open pad groups with no violations give a partial result.
      - A failed run, truncated DRC, or route with new DRC violations is NEVER complete.
    """
    prov = row.get("provenance") or {}
    prov_status = prov.get("status")
    prov_outcome = prov.get("outcome")

    if prov_outcome in (OUTCOME_UNAVAILABLE, OUTCOME_BUILD_FAILURE, OUTCOME_NETWORK_BLOCK_UNAVAILABLE):
        return STATUS_UNAVAILABLE, prov.get("refusal_reason") or row.get("error") or prov_outcome, False
    if prov_status == STATUS_UNAVAILABLE:
        return STATUS_UNAVAILABLE, prov.get("refusal_reason") or row.get("error") or "unavailable", False

    if prov.get("source_unchanged") is False or prov_outcome == OUTCOME_SOURCE_MUTATED:
        return STATUS_FAILED, prov.get("refusal_reason") or "source file mutated", False
    if prov.get("rules_preserved") is False or prov_outcome == OUTCOME_RULE_CHANGED:
        return STATUS_FAILED, prov.get("refusal_reason") or "design rules altered", False

    if "error" in row or row.get("router_exit") not in (0, 2) or not verified_output(prov):
        return STATUS_FAILED, prov.get("refusal_reason") or row.get("error") or "unverified Kelvin output", False

    if (row.get("drc_truncated") or drc_is_truncated(row.get("drc"))
            or drc_is_truncated(row.get("unrouted_baseline"))):
        return STATUS_FAILED, "KiCad truncated the DRC violation list", False
    versions = [row.get("kicad_version")]
    versions.extend((row.get(key) or {}).get("kicad_version") for key in ("drc", "unrouted_baseline"))
    if {v for v in versions if v} != {"10.0.9"}:
        return STATUS_FAILED, "KiCad 10.0.9 is necessary for this comparison", False

    score = row.get("score")
    ev = kr.evaluate_saved_drc(row, allow_legacy=not require_physical)
    if ev.unknown:
        if ev.capped:
            return STATUS_FAILED, "KiCad truncated the DRC violation list", False
        return STATUS_FAILED, "incomplete or missing KiCad DRC evidence: " + "; ".join(ev.reasons), False
    if not isinstance(score, dict):
        return STATUS_FAILED, "missing KiCad connectivity or DRC count", False
    open_groups = score.get("unconnected")
    total = score.get("connections")
    routed = score.get("routed")
    if (any(type(n) is not int for n in (open_groups, total, routed))
            or open_groups < 0 or total < 0 or routed != total - open_groups):
        return STATUS_FAILED, "invalid KiCad connectivity count", False
    if ev.count > 0:
        return STATUS_FAILED, f"{ev.count} new KiCad DRC violations", True

    timed_out = row.get("timed_out") or prov.get("timed_out") or prov_outcome == OUTCOME_TIME_LIMIT
    if open_groups:
        reason = "time limit reached with open pad groups" if timed_out else f"{open_groups} open pad groups remaining"
        return STATUS_PARTIAL, reason, True
    if (timed_out or prov_status == STATUS_PARTIAL or prov_outcome == OUTCOME_PARTIAL
            or row["router_exit"] == 2 or prov.get("exit_code") == 2):
        return STATUS_PARTIAL, "router did not finish cleanly before exit", True
    return STATUS_COMPLETE, None, True


def classify_kelvin_row(row, *, require_physical=False):
    """Return the final status and refusal reason for one board."""
    status, reason, _ = _verdict(row, require_physical=require_physical)
    return status, reason


def classify_result(row, *, require_physical=False):
    """Use the same KiCad verdict in the benchmark and in standalone evaluations."""
    status, detail, scored = _verdict(row, require_physical=require_physical)
    row["status"] = status
    row["clean"] = status == STATUS_COMPLETE
    if detail:
        row["refusal_reason"] = detail
    # Keep a valid DRC score visible even if the board has new violations.
    if not scored:
        row.setdefault("error", detail)
    score = row.get("score") or {}
    row["open_pad_groups"] = score.get("unconnected") if isinstance(score, dict) else None
    ev = kr.evaluate_saved_drc(row, allow_legacy=not require_physical)
    row["new_violation_count"] = None if ev.unknown else ev.count
    row["drc_truncated"] = (
        bool(row.get("drc_truncated")) or ev.capped
        or drc_is_truncated(row.get("drc")) or drc_is_truncated(row.get("unrouted_baseline"))
    )
    return row


def evaluate_board(board_path, outdir, *, kelvin_dir=None, kelvin_bin=None,
                   time_limit=120, keep_pours=False,
                   extra_args=(), no_swig=False, run_fn=None):
    """Run Kelvin on one board through KiCad 10.0.9 round-trip and return a classified row."""
    name = os.path.splitext(os.path.basename(board_path))[0] if board_path else "unknown"
    if not board_path or not os.path.isfile(board_path):
        reason = f"missing board: {kr.sanitize_provenance_path(board_path)}"
        row = {
            "board": name,
            "label": "kelvin",
            "status": STATUS_UNAVAILABLE,
            "clean": False,
            "refusal_reason": reason,
            "error": reason,
            "route_seconds": 0.0,
            "open_pad_groups": None,
            "new_violation_count": None,
            "provenance": {
                "router": "kelvin",
                "backend": "cpu",
                "status": STATUS_UNAVAILABLE,
                "outcome": OUTCOME_UNAVAILABLE,
                "refusal_reason": reason,
                "source_unchanged": True,
                "rules_preserved": None,
                "stages": [],
                "failed_stage": "input",
            },
        }
        return row

    os.makedirs(outdir, exist_ok=True)
    source_snap = snapshot_source_files(board_path)
    cmd_parts = [
        kr.quote_arg(sys.executable),
        kr.quote_arg(os.path.join(HERE, "other_routers.py")),
        "run-kelvin",
    ]
    if kelvin_dir:
        cmd_parts += ["--kelvin-dir", kr.quote_arg(os.path.abspath(kelvin_dir))]
    if kelvin_bin:
        cmd_parts += ["--kelvin-bin", kr.quote_arg(os.path.abspath(kelvin_bin))]
    if time_limit is not None:
        cmd_parts += ["--time-limit", str(int(time_limit))]
    cmd_parts += ["--source-board", kr.quote_arg(os.path.abspath(board_path))]
    for arg in extra_args:
        cmd_parts.append("--extra-arg=" + kr.quote_arg(arg))
    cmd_parts += ["--provenance", "{report}", "{pcb}", "{pcb_out}"]
    template = " ".join(cmd_parts)

    reader = kr.BoardReader(True if no_swig else None)
    runner = run_fn or kr.run
    outer_timeout = (float(time_limit) + 30.0) if time_limit is not None else None
    try:
        row = runner(
            board_path, outdir, template, [],
            keep_pours=keep_pours, route_timeout=outer_timeout, reader=reader,
        )
    except (OSError, ValueError, SystemExit) as exc:
        # KiCad errors must leave a refusal for this board, then allow the next board to run.
        row = {"board": name, "error": str(exc)}
    row["label"] = "kelvin"

    # Outer immutability guard over the original unstripped source board and directory.
    outer_diffs = verify_source_unchanged(source_snap)
    if outer_diffs:
        reason = "source mutated during evaluation: " + "; ".join(outer_diffs)
        prov = dict(row.get("provenance") or {})
        prov.update(status=STATUS_FAILED, outcome=OUTCOME_SOURCE_MUTATED,
                    source_unchanged=False, refusal_reason=reason)
        row["provenance"] = prov
        row["error"] = reason

    return classify_result(row)


def summarize_suite(rows, *, require_physical=False):
    """Aggregate suite counts with complete, partial, failed, and unavailable kept strictly separate."""
    counts = {s: 0 for s in KNOWN_STATUSES}
    routed = 0
    total_conns = 0
    off_board = 0
    open_groups = 0
    new_drc = 0
    scored = 0
    refusals = {}
    for row in rows:
        st, reason, has_score = _verdict(row, require_physical=require_physical)
        counts[st] += 1
        sc = row.get("score")
        if has_score:
            scored += 1
            routed += int(sc.get("routed") or 0)
            total_conns += int(sc.get("connections") or 0)
            off_board += int(sc.get("off_board") or 0)
            open_groups += int(sc.get("unconnected") or 0)
            ev = kr.evaluate_saved_drc(row, allow_legacy=not require_physical)
            if not ev.unknown:
                new_drc += ev.count
        if st != STATUS_COMPLETE:
            refusals[row.get("board", "unknown")] = {
                "status": st,
                "reason": row.get("refusal_reason") or row.get("error") or reason or st,
            }
    return {
        "total_boards": len(rows),
        "complete": counts[STATUS_COMPLETE],
        "partial": counts[STATUS_PARTIAL],
        "failed": counts[STATUS_FAILED],
        "unavailable": counts[STATUS_UNAVAILABLE],
        "scored": scored,
        "routed_connections": routed,
        "total_connections": total_conns,
        "off_board_connections": off_board,
        "open_pad_groups": open_groups,
        "new_drc_violations": new_drc,
        "refusals": refusals,
    }


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)

    rk = sub.add_parser("run", help="Run Kelvin on one stripped .kicad_pcb file")
    rk.add_argument("--kelvin-dir", default=None)
    rk.add_argument("--kelvin-bin", default=None)
    rk.add_argument("--time-limit", type=float, default=None)
    rk.add_argument("--provenance", default=None)
    rk.add_argument("--source-board", default=None)
    rk.add_argument("--extra-arg", action="append", default=[])
    rk.add_argument("pcb")
    rk.add_argument("pcb_out")

    ev = sub.add_parser("evaluate", help="Run Kelvin through KiCad 10.0.9 on one or more boards")
    ev.add_argument("--kelvin-dir", default=None)
    ev.add_argument("--kelvin-bin", default=None)
    ev.add_argument("--time-limit", type=float, default=120.0)
    ev.add_argument("--out", default="kelvin-out")
    ev.add_argument("--json", dest="json_out", required=True)
    ev.add_argument("--demos", action="store_true")
    ev.add_argument("--boards", dest="corpus_dir", default=None)
    ev.add_argument("--keep-pours", action="store_true")
    ev.add_argument("--no-swig", action="store_true")
    ev.add_argument("--extra-arg", action="append", default=[])
    ev.add_argument("board_paths", nargs="*")

    args = ap.parse_args(argv)
    if args.cmd == "run":
        return run_kelvin(
            args.kelvin_dir, args.pcb, args.pcb_out,
            time_limit=args.time_limit, provenance_path=args.provenance,
            source_board=args.source_board, kelvin_bin=args.kelvin_bin,
            extra_args=args.extra_arg,
        )

    import bench
    board_specs = [(p, "custom", False) for p in args.board_paths]
    if args.demos:
        demos = {os.path.splitext(os.path.basename(p))[0]: p for p in bench.demo_boards()}
        for name in bench.DEMOS:
            path = demos.get(os.path.basename(name), os.path.join("{kicad_demos}", name + ".kicad_pcb"))
            board_specs.append((path, "demos", False))
    if args.corpus_dir:
        _manifest, found = bench.corpus_boards(args.corpus_dir, args.keep_pours)
        for p, entry in found:
            board_specs.append((p, "krt-boards", bool(entry.get("keep_pours"))))
    if not board_specs:
        ap.error("no boards given (pass board paths, --demos, or --boards DIR)")

    _check_destinations((p for p, _, _ in board_specs), (args.json_out,))
    rows = []
    for board_path, suite_name, entry_keep_pours in board_specs:
        keep_p = bool(args.keep_pours or entry_keep_pours)
        suite_out = os.path.join(args.out, suite_name)
        row = evaluate_board(
            board_path, suite_out,
            kelvin_dir=args.kelvin_dir, kelvin_bin=args.kelvin_bin,
            time_limit=args.time_limit, keep_pours=keep_p,
            extra_args=args.extra_arg, no_swig=args.no_swig,
        )
        row["suite"] = suite_name
        rows.append(row)
        payload = {
            "generated_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="seconds"),
            "summary": summarize_suite(rows),
            "by_suite": {
                s: summarize_suite([r for r in rows if r.get("suite") == s])
                for s in sorted({r.get("suite") for r in rows})
            },
            "rows": rows,
        }
        _write_json_atomic(args.json_out, payload)
        print(
            f"[{suite_name}] {row.get('board')}: status={row['status']} "
            f"open={row.get('open_pad_groups')} new_drc={row.get('new_violation_count')} "
            f"t={row.get('route_seconds', 0):.2f}s"
            + (f" ({row.get('refusal_reason')})" if row.get("refusal_reason") else ""),
            file=sys.stderr, flush=True,
        )
    return 0


if __name__ == "__main__":
    sys.exit(main())
