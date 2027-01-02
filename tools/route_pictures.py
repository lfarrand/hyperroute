#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Make offline before and after route pictures for two HyperRoute commits.

Plan item 323. Builds or accepts two HyperRoute binaries (merge base and head),
prepares each of the five small demo boards of the `kicad-roundtrip` job once
with KiCad, routes the same exported DSN with both binaries, imports and runs
KiCad DRC plus `tools/visual_report.py` for each board whose Specctra session
differs, names every unchanged board, and writes an offline HTML index, JSON
summary, Markdown summary, and per-board diff pages with commit SHAs and
input/session SHA-256 hashes.

Sub-commands:
  prepare-worktrees  Resolve merge base and head commits and create detached worktrees.
  run-prepared       Build both prepared worktrees, route boards, and make pictures.
  compare            Route boards with two existing router binaries and make pictures.
"""
import argparse
from dataclasses import dataclass
import hashlib
import html
import json
import os
import re
import shutil
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
if HERE not in sys.path:
    sys.path.insert(0, HERE)

import kicad_roundtrip as kr  # noqa: E402
import visual_report as vr  # noqa: E402

SCHEMA_VERSION = 1

# Exact five small demo boards from `.github/workflows/ci.yml`'s `kicad-roundtrip` job.
SMALL_DEMOS = (
    "ecc83/ecc83-pp.kicad_pcb",
    "complex_hierarchy/complex_hierarchy.kicad_pcb",
    "pic_programmer/pic_programmer.kicad_pcb",
    "stickhub/StickHub.kicad_pcb",
    "interf_u/interf_u.kicad_pcb",
)

DEMO_SEARCH_ROOTS = (
    "/usr/share/kicad/demos",
    "/usr/local/share/kicad/demos",
    "C:/Program Files/KiCad/10.0/share/kicad/demos",
    "/Applications/KiCad/KiCad.app/Contents/SharedSupport/demos",
)

_PR_RE = re.compile(r"^[1-9][0-9]*$")
_REF_RE = re.compile(r"^[A-Za-z0-9._/@+-]+$")


class RoutePicturesError(Exception):
    """Error raised when commit resolution, build, routing, or comparison fails."""


@dataclass(frozen=True)
class CommitPair:
    base_commit: str
    head_commit: str
    base_ref: str
    head_ref: str
    pr_number: str = ""


def _esc(text):
    return html.escape(str(text), quote=True)


def _short_sha(commit):
    text = str(commit or "").strip()
    return text[:12] if len(text) >= 12 else (text or "unknown")


def _file_sha256(path):
    if not path or not os.path.isfile(path):
        return None
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while True:
            chunk = f.read(65536)
            if not chunk:
                break
            h.update(chunk)
    return h.hexdigest()


def _file_info(path):
    digest = _file_sha256(path)
    if digest is None:
        return None
    return {"name": os.path.basename(path), "sha256": digest}


def validate_pr_number(value):
    """Validate an optional pull request number string. Returns normalized digits or ''."""
    text = (value or "").strip()
    if not text:
        return ""
    if not _PR_RE.fullmatch(text):
        raise RoutePicturesError(f"invalid pull request number: {text!r}")
    return text


def validate_git_ref(value, label="git ref"):
    """Validate a git branch, tag, or commit SHA string against option/shell injection."""
    text = (value or "").strip()
    if not text:
        raise RoutePicturesError(f"{label} must not be empty")
    if (text.startswith("-") or ".." in text or "@{" in text
            or text.endswith("/") or text.endswith(".lock")
            or not _REF_RE.fullmatch(text)):
        raise RoutePicturesError(f"invalid {label}: {text!r}")
    return text


def _run_cmd(cmd, *, cwd=None, label="command"):
    proc = kr.run_hidden(cmd, cwd=cwd, capture_output=True, text=True)
    if proc.returncode != 0:
        detail = (proc.stderr or proc.stdout or "").strip()
        tail = "\n".join(detail.splitlines()[-20:]) if detail else f"exit code {proc.returncode}"
        raise RoutePicturesError(f"{label} failed (exit {proc.returncode}): {tail}")
    return proc.stdout.strip()


def _resolve_local_commit(repo_dir, ref, label):
    return _run_cmd(
        ["git", "rev-parse", "--verify", "--quiet", f"{ref}^{{commit}}"],
        cwd=repo_dir,
        label=f"resolve {label} ({ref})",
    )


def _fetch_ref_commit(repo_dir, remote, ref, label):
    _run_cmd(
        ["git", "fetch", "--no-tags", remote, ref],
        cwd=repo_dir,
        label=f"fetch {label} ({ref})",
    )
    return _run_cmd(
        ["git", "rev-parse", "--verify", "FETCH_HEAD^{commit}"],
        cwd=repo_dir,
        label=f"resolve fetched {label} ({ref})",
    )


def resolve_commits(
    repo_dir,
    *,
    base_ref="main",
    head_ref="",
    pr_number="",
    default_head="",
    remote="origin",
    fetch=False,
):
    """Resolve the merge-base commit and head commit for a PR or two refs."""
    pr = validate_pr_number(pr_number)
    base = validate_git_ref(base_ref or "main", "base_ref")
    head_in = (head_ref or "").strip()
    if pr and head_in:
        raise RoutePicturesError("specify either pr_number or head_ref, not both")
    if not pr:
        chosen_head = head_in or (default_head or "").strip()
        if not chosen_head:
            raise RoutePicturesError("specify pr_number or head_ref")
        head = validate_git_ref(chosen_head, "head_ref")
    else:
        head = f"refs/pull/{pr}/head"

    if fetch:
        try:
            base_tip = _fetch_ref_commit(repo_dir, remote, base, "base_ref")
        except RoutePicturesError:
            base_tip = _resolve_local_commit(repo_dir, base, "base_ref")
        if pr:
            head_commit = _fetch_ref_commit(repo_dir, remote, head, f"PR #{pr}")
        else:
            try:
                head_commit = _fetch_ref_commit(repo_dir, remote, head, "head_ref")
            except RoutePicturesError:
                head_commit = _resolve_local_commit(repo_dir, head, "head_ref")
    else:
        base_tip = _resolve_local_commit(repo_dir, base, "base_ref")
        head_commit = _resolve_local_commit(repo_dir, head, "head_ref")

    merge_base = _run_cmd(
        ["git", "merge-base", base_tip, head_commit],
        cwd=repo_dir,
        label=f"compute merge-base for {base} and {head}",
    )
    return CommitPair(
        base_commit=merge_base,
        head_commit=head_commit,
        base_ref=base,
        head_ref=f"PR #{pr}" if pr else head,
        pr_number=pr,
    )


def prepare_worktrees(repo_dir, commits, work_dir):
    """Create detached git worktrees for base and head commits and save commits.json."""
    os.makedirs(work_dir, exist_ok=True)
    paths = {}
    for side, commit in (("base", commits.base_commit), ("head", commits.head_commit)):
        wt = os.path.join(work_dir, f"src-{side}")
        if os.path.exists(wt):
            kr.run_hidden(["git", "worktree", "remove", "--force", wt], cwd=repo_dir, capture_output=True, text=True)
            if os.path.exists(wt):
                shutil.rmtree(wt)
        _run_cmd(
            ["git", "worktree", "add", "--detach", wt, commit],
            cwd=repo_dir,
            label=f"checkout {side} worktree ({commit})",
        )
        paths[side] = wt

    meta = {
        "schema_version": SCHEMA_VERSION,
        "base_commit": commits.base_commit,
        "head_commit": commits.head_commit,
        "base_ref": commits.base_ref,
        "head_ref": commits.head_ref,
        "pr_number": commits.pr_number or None,
        "base_src": paths["base"],
        "head_src": paths["head"],
    }
    meta_path = os.path.join(work_dir, "commits.json")
    with open(meta_path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(meta, f, indent=2, sort_keys=True)
        f.write("\n")
    return meta_path, meta


def remove_worktrees(repo_dir, work_dir):
    """Remove prepared detached worktrees cleanly."""
    for side in ("base", "head"):
        wt = os.path.join(work_dir, f"src-{side}")
        if os.path.exists(wt):
            kr.run_hidden(["git", "worktree", "remove", "--force", wt], cwd=repo_dir, capture_output=True, text=True)
            if os.path.exists(wt):
                shutil.rmtree(wt, ignore_errors=True)


def build_router(src_dir, build_dir, *, side, commit, jobs=4, use_ccache=False):
    """Configure and build the `hyperroute` executable for one commit."""
    configure_cmd = [
        "cmake",
        "-S", src_dir,
        "-B", build_dir,
        "-DCMAKE_BUILD_TYPE=Release",
        "-DKR_BUILD_TESTS=OFF",
    ]
    has_ninja = shutil.which("ninja") is not None
    if has_ninja:
        configure_cmd.extend(["-G", "Ninja"])
    if use_ccache and shutil.which("ccache") is not None:
        configure_cmd.extend([
            "-DCMAKE_C_COMPILER_LAUNCHER=ccache",
            "-DCMAKE_CXX_COMPILER_LAUNCHER=ccache",
        ])
    _run_cmd(configure_cmd, label=f"configure {side} build ({_short_sha(commit)})")

    build_cmd = [
        "cmake",
        "--build", build_dir,
        "--target", "hyperroute",
        "--parallel", str(max(1, int(jobs))),
    ]
    if not has_ninja:
        build_cmd.extend(["--config", "Release"])
    _run_cmd(build_cmd, label=f"build {side} hyperroute ({_short_sha(commit)})")

    candidates = [
        os.path.join(build_dir, "hyperroute"),
        os.path.join(build_dir, "hyperroute.exe"),
        os.path.join(build_dir, "Release", "hyperroute.exe"),
    ]
    for path in candidates:
        if os.path.isfile(path):
            return path
    raise RoutePicturesError(
        f"build {side} hyperroute ({_short_sha(commit)}) produced no router binary in {build_dir}"
    )


def find_demo_root(explicit=None):
    """Return the KiCad demo boards root directory."""
    if explicit:
        if os.path.isdir(explicit):
            return explicit
        raise RoutePicturesError(f"demos directory not found: {explicit}")
    for root in DEMO_SEARCH_ROOTS:
        if os.path.isdir(root):
            return root
    raise RoutePicturesError("KiCad demos directory not found; pass --demos-dir or --boards")


def resolve_small_demo_boards(demos_dir=None):
    """Resolve the five small demo boards of the `kicad-roundtrip` job."""
    root = find_demo_root(demos_dir)
    boards = []
    missing = []
    for rel in SMALL_DEMOS:
        full = os.path.join(root, *rel.split("/"))
        if os.path.isfile(full):
            boards.append(full)
        else:
            missing.append(rel)
    if missing:
        raise RoutePicturesError(f"missing small demo board(s) under {root}: {', '.join(missing)}")
    return boards


def detect_kicad_version():
    """Return the installed `kicad-cli` version string, or 'unknown' if unavailable."""
    exe = shutil.which("kicad-cli")
    if not exe:
        return "unknown"
    proc = kr.run_hidden([exe, "--version"], capture_output=True, text=True)
    if proc.returncode != 0:
        return "unknown"
    line = (proc.stdout or proc.stderr or "").strip().splitlines()
    return line[0].strip() if line else "unknown"


def collect_input_hashes(board_path, dsn_path):
    """Compute SHA-256 hashes of the source board, companion rule files, and exported DSN."""
    stem_path = os.path.splitext(board_path)[0]
    return {
        "board": _file_info(board_path),
        "project": _file_info(stem_path + ".kicad_pro"),
        "custom_rules": _file_info(stem_path + ".kicad_dru"),
        "dsn": _file_info(dsn_path),
    }


def _default_prepare(board_path, shared_dir, reader):
    stripped, dsn = kr.prepare(board_path, shared_dir, reader=reader)
    rule_options = kr.project_rules(board_path)
    return stripped, dsn, rule_options


def _default_route_side(dsn_path, side_dir, router, rule_options, router_args, route_timeout, board_name, side):
    os.makedirs(side_dir, exist_ok=True)
    ses = os.path.join(side_dir, board_name + ".ses")
    report = os.path.join(side_dir, board_name + ".route.json")
    for stale in (ses, report):
        if os.path.exists(stale):
            os.remove(stale)
    _kind, cmd = kr.router_command(router, dsn_path, ses, report, rule_options, list(router_args))
    t0 = time.perf_counter()
    code, _out, err = kr.run_tree(cmd, route_timeout)
    elapsed = round(time.perf_counter() - t0, 3)
    if code is None:
        raise RoutePicturesError(f"route failed on {board_name} ({side}): router timed out")
    if code not in (0, 2) or not kr.session_usable(ses):
        detail = (err or "").strip().splitlines()[-5:]
        suffix = f": {' | '.join(detail)}" if detail else ""
        raise RoutePicturesError(
            f"route failed on {board_name} ({side}): router exited with {code}{suffix}"
        )
    route_data = None
    if os.path.isfile(report):
        with open(report, encoding="utf-8") as f:
            route_data = json.load(f)
    return {
        "ses": ses,
        "route_json": report if os.path.isfile(report) else None,
        "route_data": route_data,
        "router_exit": code,
        "route_seconds": elapsed,
    }


def _default_materialize_changed(stripped_pcb, shared_dir, base_route, head_route, board_name, reader):
    baseline = kr.drc(stripped_pcb, os.path.join(shared_dir, board_name + ".unrouted.drc.json"), refill=False)
    out = {}
    for side, rinfo in (("base", base_route), ("head", head_route)):
        side_dir = os.path.dirname(rinfo["ses"])
        routed = os.path.join(side_dir, board_name + ".routed.kicad_pcb")
        drc_path = os.path.join(side_dir, board_name + ".routed.drc.json")
        kr.import_ses(stripped_pcb, rinfo["ses"], routed, reader=reader)
        drc_res = kr.drc(routed, drc_path, refill=False)
        new_viols, drc_audit = kr.drc_comparison({"drc": drc_res, "unrouted_baseline": baseline})
        score, _off = kr.scored(stripped_pcb, routed, False, False, rinfo.get("route_data"), reader=reader)
        copper = kr.copper_stats(routed, reader=reader)
        out[side] = {
            "routed_pcb": routed,
            "drc_json": drc_res.get("report") or drc_path,
            "metrics": {
                "routed": score.get("routed"),
                "connections": score.get("connections"),
                "unconnected": score.get("unconnected"),
                "off_board": score.get("off_board", 0),
                "vias": copper.get("vias"),
                "track_mm": copper.get("track_mm"),
                "new_drc_violations": None if new_viols is None else len(new_viols),
                "drc_comparison": drc_audit,
                "route_seconds": rinfo.get("route_seconds"),
            },
        }
    return out


def _metrics_from_route(rinfo):
    rdata = rinfo.get("route_data") or {}
    return {
        "routed": rdata.get("connections_routed"),
        "connections": rdata.get("connections"),
        "unconnected": (
            rdata["connections"] - rdata["connections_routed"]
            if "connections" in rdata and "connections_routed" in rdata else None
        ),
        "off_board": rdata.get("connections_off_board", 0),
        "vias": None,
        "track_mm": None,
        "new_drc_violations": None,
        "route_seconds": rinfo.get("route_seconds"),
    }


def _fmt_metric(value):
    return "—" if value is None else str(value)


def _build_provenance_section_html(entry, *, base_commit, head_commit, pr_number, kicad_version):
    """Build an offline HTML provenance block for insertion into a board diff page."""
    pr_pill = (
        f'<span class="meta-pill">Pull Request: <strong>#{_esc(pr_number)}</strong></span>'
        if pr_number else ""
    )
    rows = []
    inputs = entry["inputs"]
    for label, key in (
        ("Source board", "board"),
        ("Project rules", "project"),
        ("Custom rules", "custom_rules"),
        ("Exported DSN", "dsn"),
    ):
        info = inputs.get(key)
        if info:
            rows.append(
                f'<tr><td>{_esc(label)}</td><td class="mono">{_esc(info["name"])}</td>'
                f'<td class="mono">{_esc(info["sha256"])}</td></tr>'
            )
    sessions = entry["sessions"]
    rows.append(
        f'<tr><td>Base session</td><td class="mono">{_esc(entry["board"])}.ses (base)</td>'
        f'<td class="mono">{_esc(sessions["base_sha256"])}</td></tr>'
    )
    rows.append(
        f'<tr><td>Head session</td><td class="mono">{_esc(entry["board"])}.ses (head)</td>'
        f'<td class="mono">{_esc(sessions["head_sha256"])}</td></tr>'
    )

    bm = entry.get("base") or {}
    hm = entry.get("head") or {}
    metric_pills = (
        f'<span class="meta-pill">Base routed: <strong>{_esc(_fmt_metric(bm.get("routed")))}/'
        f'{_esc(_fmt_metric(bm.get("connections")))}</strong> '
        f'&middot; Vias: <strong>{_esc(_fmt_metric(bm.get("vias")))}</strong> &middot; '
        f'New DRC: <strong>{_esc(_fmt_metric(bm.get("new_drc_violations")))}</strong></span>'
        f'<span class="meta-pill">Head routed: <strong>{_esc(_fmt_metric(hm.get("routed")))}/'
        f'{_esc(_fmt_metric(hm.get("connections")))}</strong> '
        f'&middot; Vias: <strong>{_esc(_fmt_metric(hm.get("vias")))}</strong> &middot; '
        f'New DRC: <strong>{_esc(_fmt_metric(hm.get("new_drc_violations")))}</strong></span>'
    )

    return (
        '<section class="panel" id="panel-route-provenance">\n'
        '<h2>Route Comparison Provenance</h2>\n'
        '<p class="panel-sub"><a href="index.html">&larr; Back to all boards</a>. '
        'Commits and SHA-256 hashes of inputs and sessions for this comparison.</p>\n'
        '<div class="meta-row" style="margin-bottom:10px;">'
        f'{pr_pill}'
        f'<span class="meta-pill">Base commit: <strong class="mono">{_esc(base_commit)}</strong></span>'
        f'<span class="meta-pill">Head commit: <strong class="mono">{_esc(head_commit)}</strong></span>'
        f'<span class="meta-pill">KiCad: <strong class="mono">{_esc(kicad_version)}</strong></span>'
        f'{metric_pills}'
        '</div>\n'
        '<table style="width:100%;border-collapse:collapse;font-size:12.5px;">'
        '<thead><tr style="text-align:left;border-bottom:1px solid #d5dbe3;">'
        '<th style="padding:6px 8px;">Item</th>'
        '<th style="padding:6px 8px;">File</th>'
        '<th style="padding:6px 8px;">SHA-256</th>'
        '</tr></thead>\n'
        '<tbody>'
        + "".join(
            r.replace("<td>", '<td style="padding:5px 8px;border-bottom:1px solid #eef2f6;">')
            .replace(
                '<td class="mono">',
                '<td class="mono" style="padding:5px 8px;border-bottom:1px solid #eef2f6;word-break:break-all;">',
            )
            for r in rows
        )
        + '</tbody></table>\n'
        '</section>\n'
    )


def inject_provenance_panel(html_path, entry, *, base_commit, head_commit, pr_number, kicad_version):
    """Insert the provenance section after `</header>` in a visual_report HTML page."""
    with open(html_path, encoding="utf-8") as f:
        doc = f.read()
    section = _build_provenance_section_html(
        entry,
        base_commit=base_commit,
        head_commit=head_commit,
        pr_number=pr_number,
        kicad_version=kicad_version,
    )
    marker = "</header>"
    idx = doc.find(marker)
    if idx == -1:
        raise RoutePicturesError(f"comparison failed on {entry['board']}: report HTML has no </header>")
    pos = idx + len(marker)
    updated = doc[:pos] + "\n" + section + doc[pos:]
    with open(html_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(updated)


def _sync_diff_json_provenance(
    json_path,
    html_path,
    entry,
    *,
    base_commit,
    head_commit,
    pr_number,
    kicad_version,
):
    """Update diff JSON with final HTML SHA-256 and commit/input/session provenance."""
    with open(json_path, encoding="utf-8") as f:
        data = json.load(f)
    data["html_sha256"] = _file_sha256(html_path)
    data["route_pictures"] = {
        "schema_version": SCHEMA_VERSION,
        "pr_number": pr_number or None,
        "base_commit": base_commit,
        "head_commit": head_commit,
        "kicad_version": kicad_version,
        "inputs": entry["inputs"],
        "sessions": entry["sessions"],
    }
    with open(json_path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(data, f, indent=2, sort_keys=True)
        f.write("\n")


_INDEX_CSS = """
:root {
  --bg: #f8fafc;
  --card: #ffffff;
  --border: #d5dbe3;
  --text: #0f172a;
  --muted: #475569;
  --changed-bg: #eff6ff;
  --changed-fg: #1d4ed8;
  --same-bg: #f0fdf4;
  --same-fg: #166534;
  --fail-bg: #fef2f2;
  --fail-fg: #b91c1c;
}
* { box-sizing: border-box; }
body {
  margin: 0;
  padding: 20px 24px 40px;
  font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, Helvetica, Arial, sans-serif;
  background: var(--bg);
  color: var(--text);
  line-height: 1.45;
}
.container { max-width: 1280px; margin: 0 auto; }
header {
  background: var(--card);
  border: 1px solid var(--border);
  border-radius: 10px;
  padding: 18px 22px;
  margin-bottom: 18px;
}
header h1 { margin: 0 0 8px; font-size: 22px; }
.meta-row { display: flex; flex-wrap: wrap; gap: 8px 14px; font-size: 13px; color: var(--muted); }
.pill {
  background: #f1f5f9;
  border: 1px solid var(--border);
  border-radius: 999px;
  padding: 3px 10px;
}
.panel {
  background: var(--card);
  border: 1px solid var(--border);
  border-radius: 10px;
  padding: 16px 20px 20px;
  margin-bottom: 18px;
}
.panel h2 { margin: 0 0 6px; font-size: 17px; }
.panel-sub { margin: 0 0 12px; font-size: 13px; color: var(--muted); }
table { width: 100%; border-collapse: collapse; font-size: 13px; }
th, td { text-align: left; padding: 7px 9px; border-bottom: 1px solid #e2e8f0; vertical-align: top; }
th { background: #f8fafc; font-weight: 600; color: #334155; }
.mono { font-family: ui-monospace, SFMono-Regular, Consolas, monospace; word-break: break-all; }
.badge {
  display: inline-block;
  padding: 2px 8px;
  border-radius: 999px;
  font-size: 11.5px;
  font-weight: 700;
  text-transform: uppercase;
}
.status-changed { background: var(--changed-bg); color: var(--changed-fg); }
.status-unchanged { background: var(--same-bg); color: var(--same-fg); }
.status-failed { background: var(--fail-bg); color: var(--fail-fg); }
.notice {
  border: 1px solid #bbf7d0;
  background: var(--same-bg);
  color: var(--same-fg);
  border-radius: 8px;
  padding: 11px 14px;
  font-weight: 600;
  font-size: 13.5px;
}
.error-box {
  border: 1px solid #fecaca;
  background: var(--fail-bg);
  color: var(--fail-fg);
  border-radius: 8px;
  padding: 11px 14px;
  font-size: 13.5px;
}
a { color: #1d4ed8; text-decoration: none; font-weight: 600; }
a:hover { text-decoration: underline; }
"""


def build_index_html(index_data):
    """Build the offline self-contained HTML index page for all compared boards."""
    pr = index_data.get("pr_number")
    base_commit = index_data["base_commit"]
    head_commit = index_data["head_commit"]
    kicad_version = index_data["kicad_version"]
    counts = index_data["counts"]
    boards = index_data["boards"]

    title_prefix = f"PR #{pr} — " if pr else ""
    title = f"{title_prefix}Route Pictures ({_short_sha(base_commit)} to {_short_sha(head_commit)})"

    pills = []
    if pr:
        pills.append(f'<span class="pill">Pull Request: <strong>#{_esc(pr)}</strong></span>')
    pills.extend([
        f'<span class="pill">Base commit: <strong class="mono">{_esc(base_commit)}</strong></span>',
        f'<span class="pill">Head commit: <strong class="mono">{_esc(head_commit)}</strong></span>',
        f'<span class="pill">KiCad: <strong class="mono">{_esc(kicad_version)}</strong></span>',
        f'<span class="pill">Boards: <strong>{counts["total"]}</strong> '
        f'({counts["changed"]} changed, {counts["unchanged"]} unchanged, {counts["failed"]} failed)</span>',
    ])

    changed = [b for b in boards if b["status"] == "changed"]
    unchanged = [b for b in boards if b["status"] == "unchanged"]
    failed = [b for b in boards if b["status"] == "failed"]

    if changed:
        rows = []
        for b in changed:
            diff = b.get("diff") or {}
            nets = diff.get("net_names") or []
            nets_preview = ", ".join(nets[:8]) + (" ..." if len(nets) > 8 else "")
            if not nets_preview:
                nets_preview = "session differs (no net copper delta)"
            bm, hm = b.get("base") or {}, b.get("head") or {}
            rows.append(
                "<tr>"
                f'<td><a href="{_esc(b["report_html"])}">{_esc(b["board"])}</a></td>'
                f'<td><span class="badge status-changed">changed</span></td>'
                f'<td>{diff.get("changed_nets", 0)} ({_esc(nets_preview)})</td>'
                f'<td class="mono">{_esc(_fmt_metric(bm.get("routed")))}/{_esc(_fmt_metric(bm.get("connections")))} '
                f'&rarr; {_esc(_fmt_metric(hm.get("routed")))}/{_esc(_fmt_metric(hm.get("connections")))}</td>'
                f'<td class="mono">{_esc(_fmt_metric(bm.get("vias")))} &rarr; {_esc(_fmt_metric(hm.get("vias")))}</td>'
                f'<td class="mono">{_esc(_fmt_metric(bm.get("new_drc_violations")))} '
                f'&rarr; {_esc(_fmt_metric(hm.get("new_drc_violations")))}</td>'
                "</tr>"
            )
        changed_body = (
            "<table><thead><tr>"
            "<th>Board</th><th>Status</th><th>Changed nets</th>"
            "<th>Routed</th><th>Vias</th><th>New DRC</th>"
            "</tr></thead><tbody>" + "".join(rows) + "</tbody></table>"
        )
    else:
        changed_body = (
            '<div class="notice" data-all-unchanged="true">'
            'No board changed its Specctra session between base and head.'
            '</div>'
        )

    if unchanged:
        u_rows = []
        for b in unchanged:
            bm = b.get("base") or {}
            u_rows.append(
                "<tr>"
                f'<td class="mono">{_esc(b["board"])}</td>'
                '<td><span class="badge status-unchanged">unchanged</span></td>'
                f'<td class="mono">{_esc(_fmt_metric(bm.get("routed")))}/{_esc(_fmt_metric(bm.get("connections")))}</td>'
                f'<td class="mono">{_esc(b["sessions"]["base_sha256"])}</td>'
                "</tr>"
            )
        unchanged_body = (
            "<table><thead><tr>"
            "<th>Board</th><th>Status</th><th>Routed</th><th>Session SHA-256 (identical)</th>"
            "</tr></thead><tbody>" + "".join(u_rows) + "</tbody></table>"
        )
    else:
        unchanged_body = '<p class="panel-sub">No boards were unchanged.</p>'

    failed_section = ""
    if failed:
        f_rows = [
            f'<li><strong class="mono">{_esc(b["board"])}</strong>: {_esc(b["error"])}</li>'
            for b in failed
        ]
        failed_section = (
            '<section class="panel" id="panel-failed">\n'
            '<h2>Failed Boards</h2>\n'
            f'<div class="error-box"><ul>{"".join(f_rows)}</ul></div>\n'
            '</section>\n'
        )

    hash_rows = []
    for b in boards:
        inp = b.get("inputs") or {}
        ses = b.get("sessions") or {}
        extra_inputs = []
        for key in ("project", "custom_rules"):
            info = inp.get(key)
            if info:
                extra_inputs.append(f'{info["name"]}: {info["sha256"]}')
        extra_html = "<br/>".join(_esc(line) for line in extra_inputs) if extra_inputs else "—"
        board_info = inp.get("board") or {}
        dsn_info = inp.get("dsn") or {}
        hash_rows.append(
            "<tr>"
            f'<td class="mono">{_esc(b["board"])}</td>'
            f'<td><span class="badge status-{_esc(b["status"])}">{_esc(b["status"])}</span></td>'
            f'<td class="mono">{_esc(board_info.get("sha256") or "—")}</td>'
            f'<td class="mono">{extra_html}</td>'
            f'<td class="mono">{_esc(dsn_info.get("sha256") or "—")}</td>'
            f'<td class="mono">{_esc(ses.get("base_sha256") or "—")}</td>'
            f'<td class="mono">{_esc(ses.get("head_sha256") or "—")}</td>'
            "</tr>"
        )

    return (
        "<!DOCTYPE html>\n"
        '<html lang="en">\n'
        "<head>\n"
        '<meta charset="utf-8"/>\n'
        '<meta name="viewport" content="width=device-width, initial-scale=1"/>\n'
        f"<title>{_esc(title)}</title>\n"
        f"<style>\n{_INDEX_CSS}</style>\n"
        "</head>\n"
        "<body>\n"
        '<div class="container">\n'
        "<header>\n"
        f"<h1>{_esc(title)}</h1>\n"
        f'<div class="meta-row">{"".join(pills)}</div>\n'
        "</header>\n"
        '<section class="panel" id="panel-changed">\n'
        "<h2>Changed Boards</h2>\n"
        '<p class="panel-sub">Boards whose Specctra session differed between base and head. '
        "Open a board name to inspect its before and after copper diff page.</p>\n"
        f"{changed_body}\n"
        "</section>\n"
        '<section class="panel" id="panel-unchanged">\n'
        "<h2>Unchanged Boards</h2>\n"
        '<p class="panel-sub">Boards whose Specctra session matched byte for byte.</p>\n'
        f"{unchanged_body}\n"
        "</section>\n"
        f"{failed_section}"
        '<section class="panel" id="panel-hashes">\n'
        "<h2>Input and Session SHA-256 Hashes</h2>\n"
        "<table><thead><tr>"
        "<th>Board</th><th>Status</th><th>Board .kicad_pcb</th><th>Companion rules</th>"
        "<th>Exported .dsn</th><th>Base .ses</th><th>Head .ses</th>"
        "</tr></thead><tbody>"
        + "".join(hash_rows)
        + "</tbody></table>\n"
        "</section>\n"
        "</div>\n"
        "</body>\n"
        "</html>\n"
    )


def build_summary_markdown(index_data):
    """Build a Markdown summary suitable for `$GITHUB_STEP_SUMMARY`."""
    pr = index_data.get("pr_number")
    lines = ["## Route pictures"]
    if pr:
        lines.append(f"- Pull request: `#{pr}`")
    lines.extend([
        f"- Base commit: `{index_data['base_commit']}`",
        f"- Head commit: `{index_data['head_commit']}`",
        f"- KiCad: `{index_data['kicad_version']}`",
        f"- Boards: {index_data['counts']['changed']} changed, "
        f"{index_data['counts']['unchanged']} unchanged, "
        f"{index_data['counts']['failed']} failed "
        f"(of {index_data['counts']['total']})",
        f"- Elapsed time: {index_data['elapsed_seconds']:.2f} s",
        "",
        "| Board | Status | Changed nets | Base `.ses` SHA-256 | Head `.ses` SHA-256 | Page |",
        "|---|---|---|---|---|---|",
    ])
    for b in index_data["boards"]:
        ses = b.get("sessions") or {}
        base_s = (ses.get("base_sha256") or "")[:12] or "—"
        head_s = (ses.get("head_sha256") or "")[:12] or "—"
        diff = b.get("diff") or {}
        changed_nets = str(diff.get("changed_nets", 0)) if b["status"] == "changed" else "—"
        page = f"`{b['report_html']}`" if b.get("report_html") else (b.get("error") or "unchanged")
        lines.append(
            f"| `{b['board']}` | {b['status']} | {changed_nets} | `{base_s}` | `{head_s}` | {page} |"
        )
    if index_data["unchanged_boards"]:
        lines.append("")
        lines.append("Unchanged boards: " + ", ".join(f"`{name}`" for name in index_data["unchanged_boards"]))
    if index_data["failed_boards"]:
        lines.append("")
        lines.append("Failed boards: " + ", ".join(f"`{name}`" for name in index_data["failed_boards"]))
    return "\n".join(lines) + "\n"


def route_and_compare_boards(
    boards,
    *,
    base_router,
    head_router,
    base_commit,
    head_commit,
    out_dir,
    work_dir=None,
    base_ref="",
    head_ref="",
    pr_number="",
    base_args=(),
    head_args=(),
    route_timeout=600,
    max_diffs=6,
    max_cards=6,
    no_swig=False,
    kicad_version=None,
    prepare_fn=None,
    route_fn=None,
    materialize_fn=None,
    report_generator=None,
):
    """Prepare each board once, route the same DSN with base and head, and make diff pages."""
    if not boards:
        raise RoutePicturesError("no boards specified")
    seen_stems = set()
    for path in boards:
        stem = os.path.splitext(os.path.basename(path))[0]
        if stem in seen_stems:
            raise RoutePicturesError(f"duplicate board name: {stem}")
        seen_stems.add(stem)

    os.makedirs(out_dir, exist_ok=True)
    own_temp = work_dir is None
    active_work = tempfile.mkdtemp(prefix="route-pictures-") if own_temp else work_dir
    os.makedirs(active_work, exist_ok=True)

    reader = kr.BoardReader(True if no_swig else None) if (prepare_fn is None or materialize_fn is None) else None
    prep = prepare_fn or (lambda bp, sd: _default_prepare(bp, sd, reader))
    route_side = route_fn or _default_route_side
    materialize = materialize_fn or (lambda sp, sd, br, hr, bn: _default_materialize_changed(sp, sd, br, hr, bn, reader))
    report_fn = report_generator or vr.generate_visual_report
    kc_ver = kicad_version or detect_kicad_version()

    t_start = time.perf_counter()
    entries = []
    try:
        for board_path in boards:
            board_name = os.path.splitext(os.path.basename(board_path))[0]
            shared_dir = os.path.join(active_work, "shared", board_name)
            base_dir = os.path.join(active_work, "base", board_name)
            head_dir = os.path.join(active_work, "head", board_name)
            os.makedirs(shared_dir, exist_ok=True)
            os.makedirs(base_dir, exist_ok=True)
            os.makedirs(head_dir, exist_ok=True)

            entry = {
                "board": board_name,
                "source_file": os.path.basename(board_path),
                "status": "failed",
                "inputs": {
                    "board": _file_info(board_path),
                    "project": _file_info(os.path.splitext(board_path)[0] + ".kicad_pro"),
                    "custom_rules": _file_info(os.path.splitext(board_path)[0] + ".kicad_dru"),
                    "dsn": None,
                },
                "sessions": {
                    "base_sha256": None,
                    "head_sha256": None,
                    "same": None,
                },
                "base": None,
                "head": None,
                "report_html": None,
                "report_json": None,
                "diff": None,
                "error": None,
            }

            try:
                if not os.path.isfile(board_path):
                    raise RoutePicturesError(f"board file not found for {board_name}")

                try:
                    stripped_pcb, dsn_path, rule_options = prep(board_path, shared_dir)
                except RoutePicturesError:
                    raise
                except Exception as exc:
                    raise RoutePicturesError(f"prepare failed on {board_name}: {exc}") from exc

                if not dsn_path or not os.path.isfile(dsn_path):
                    raise RoutePicturesError(f"prepare failed on {board_name}: missing exported DSN")
                entry["inputs"] = collect_input_hashes(board_path, dsn_path)

                try:
                    base_route = route_side(
                        dsn_path, base_dir, base_router, rule_options, list(base_args),
                        route_timeout, board_name, "base",
                    )
                except RoutePicturesError:
                    raise
                except Exception as exc:
                    raise RoutePicturesError(f"route failed on {board_name} (base): {exc}") from exc

                try:
                    head_route = route_side(
                        dsn_path, head_dir, head_router, rule_options, list(head_args),
                        route_timeout, board_name, "head",
                    )
                except RoutePicturesError:
                    raise
                except Exception as exc:
                    raise RoutePicturesError(f"route failed on {board_name} (head): {exc}") from exc

                base_ses_sha = _file_sha256((base_route or {}).get("ses"))
                head_ses_sha = _file_sha256((head_route or {}).get("ses"))
                if not base_ses_sha:
                    raise RoutePicturesError(f"route failed on {board_name} (base): missing session file")
                if not head_ses_sha:
                    raise RoutePicturesError(f"route failed on {board_name} (head): missing session file")

                same_session = base_ses_sha == head_ses_sha
                entry["sessions"] = {
                    "base_sha256": base_ses_sha,
                    "head_sha256": head_ses_sha,
                    "same": same_session,
                }
                entry["base"] = _metrics_from_route(base_route)
                entry["head"] = _metrics_from_route(head_route)

                if same_session:
                    entry["status"] = "unchanged"
                else:
                    try:
                        mat = materialize(stripped_pcb, shared_dir, base_route, head_route, board_name)
                    except RoutePicturesError:
                        raise
                    except Exception as exc:
                        raise RoutePicturesError(f"import or DRC failed on {board_name}: {exc}") from exc

                    base_mat = mat["base"]
                    head_mat = mat["head"]
                    entry["base"] = base_mat["metrics"]
                    entry["head"] = head_mat["metrics"]

                    rel_html = f"{board_name}.diff.html"
                    rel_json = f"{board_name}.diff.json"
                    out_html = os.path.join(out_dir, rel_html)
                    out_json = os.path.join(out_dir, rel_json)
                    title = (
                        f"{board_name} — Before ({_short_sha(base_commit)}) "
                        f"and After ({_short_sha(head_commit)})"
                    )
                    try:
                        summary = report_fn(
                            head_mat["routed_pcb"],
                            out_html,
                            before_path=base_mat["routed_pcb"],
                            drc_json_path=head_mat.get("drc_json"),
                            before_drc_json_path=base_mat.get("drc_json"),
                            route_json_path=head_route.get("route_json"),
                            max_cards=max_cards,
                            max_diffs=max_diffs,
                            title=title,
                            json_summary_path=out_json,
                        )
                    except Exception as exc:
                        raise RoutePicturesError(f"comparison failed on {board_name}: {exc}") from exc

                    if not os.path.isfile(out_html) or not os.path.isfile(out_json):
                        raise RoutePicturesError(
                            f"comparison failed on {board_name}: visual_report produced no output"
                        )

                    inject_provenance_panel(
                        out_html,
                        entry,
                        base_commit=base_commit,
                        head_commit=head_commit,
                        pr_number=pr_number,
                        kicad_version=kc_ver,
                    )
                    _sync_diff_json_provenance(
                        out_json,
                        out_html,
                        entry,
                        base_commit=base_commit,
                        head_commit=head_commit,
                        pr_number=pr_number,
                        kicad_version=kc_ver,
                    )

                    diff_obj = (summary or {}).get("diff") or {}
                    totals = diff_obj.get("totals") or {}
                    net_changes = totals.get("net_changes") or {}
                    item_nets = [it["net"] for it in diff_obj.get("items") or [] if it.get("net")]
                    net_names = sorted(net_changes.keys()) if net_changes else item_nets
                    entry["diff"] = {
                        "changed_nets": totals.get("changed_nets", len(net_names)),
                        "net_names": net_names,
                        "other_board_data": list(totals.get("other_board_data") or []),
                    }
                    entry["report_html"] = rel_html
                    entry["report_json"] = rel_json
                    entry["status"] = "changed"
            except RoutePicturesError as exc:
                entry["status"] = "failed"
                entry["error"] = str(exc)

            entries.append(entry)
    finally:
        if own_temp:
            shutil.rmtree(active_work, ignore_errors=True)

    elapsed = round(time.perf_counter() - t_start, 3)
    changed_boards = [e["board"] for e in entries if e["status"] == "changed"]
    unchanged_boards = [e["board"] for e in entries if e["status"] == "unchanged"]
    failed_boards = [e["board"] for e in entries if e["status"] == "failed"]

    index_data = {
        "schema_version": SCHEMA_VERSION,
        "pr_number": pr_number or None,
        "base_ref": base_ref or "",
        "head_ref": head_ref or "",
        "base_commit": base_commit,
        "head_commit": head_commit,
        "kicad_version": kc_ver,
        "elapsed_seconds": elapsed,
        "counts": {
            "total": len(entries),
            "changed": len(changed_boards),
            "unchanged": len(unchanged_boards),
            "failed": len(failed_boards),
        },
        "changed_boards": changed_boards,
        "unchanged_boards": unchanged_boards,
        "failed_boards": failed_boards,
        "boards": entries,
    }

    with open(os.path.join(out_dir, "index.json"), "w", encoding="utf-8", newline="\n") as f:
        json.dump(index_data, f, indent=2, sort_keys=True)
        f.write("\n")
    with open(os.path.join(out_dir, "index.html"), "w", encoding="utf-8", newline="\n") as f:
        f.write(build_index_html(index_data))
    with open(os.path.join(out_dir, "summary.md"), "w", encoding="utf-8", newline="\n") as f:
        f.write(build_summary_markdown(index_data))

    return index_data


def _resolve_boards_arg(boards, demos_dir):
    if boards:
        return list(boards)
    return resolve_small_demo_boards(demos_dir)


def _cmd_prepare_worktrees(args):
    pr_number = args.pr_number if args.pr_number is not None else os.environ.get("INPUT_PR_NUMBER", "")
    base_ref = args.base_ref if args.base_ref is not None else os.environ.get("INPUT_BASE_REF", "main")
    head_ref = args.head_ref if args.head_ref is not None else os.environ.get("INPUT_HEAD_REF", "")
    default_head = args.default_head if args.default_head is not None else os.environ.get("DEFAULT_HEAD_SHA", "")

    commits = resolve_commits(
        args.repo,
        base_ref=base_ref or "main",
        head_ref=head_ref,
        pr_number=pr_number,
        default_head=default_head,
        remote=args.remote,
        fetch=args.fetch,
    )
    meta_path, meta = prepare_worktrees(args.repo, commits, args.work_dir)
    print(json.dumps({
        "commits_json": os.path.basename(meta_path),
        "base_commit": meta["base_commit"],
        "head_commit": meta["head_commit"],
        "pr_number": meta["pr_number"],
    }, sort_keys=True))
    return 0


def _cmd_run_prepared(args):
    meta_path = os.path.join(args.work_dir, "commits.json")
    if not os.path.isfile(meta_path):
        raise RoutePicturesError(f"commits metadata not found in {args.work_dir}")
    with open(meta_path, encoding="utf-8") as f:
        meta = json.load(f)

    base_router = build_router(
        meta["base_src"],
        os.path.join(args.work_dir, "build-base"),
        side="base",
        commit=meta["base_commit"],
        jobs=args.jobs,
        use_ccache=args.ccache,
    )
    head_router = build_router(
        meta["head_src"],
        os.path.join(args.work_dir, "build-head"),
        side="head",
        commit=meta["head_commit"],
        jobs=args.jobs,
        use_ccache=args.ccache,
    )
    boards = _resolve_boards_arg(args.boards, args.demos_dir)
    index_data = route_and_compare_boards(
        boards,
        base_router=base_router,
        head_router=head_router,
        base_commit=meta["base_commit"],
        head_commit=meta["head_commit"],
        out_dir=args.out,
        work_dir=os.path.join(args.work_dir, "route-work"),
        base_ref=meta.get("base_ref") or "",
        head_ref=meta.get("head_ref") or "",
        pr_number=meta.get("pr_number") or "",
        route_timeout=args.route_timeout,
        max_diffs=args.max_diffs,
        max_cards=args.max_cards,
        no_swig=args.no_swig,
    )
    return _finish_index(index_data)


def _cmd_compare(args):
    boards = _resolve_boards_arg(args.boards, args.demos_dir)
    index_data = route_and_compare_boards(
        boards,
        base_router=args.base_router,
        head_router=args.head_router,
        base_commit=args.base_commit,
        head_commit=args.head_commit,
        out_dir=args.out,
        work_dir=args.work_dir,
        base_ref=args.base_ref,
        head_ref=args.head_ref,
        pr_number=validate_pr_number(args.pr_number),
        base_args=args.base_arg,
        head_args=args.head_arg,
        route_timeout=args.route_timeout,
        max_diffs=args.max_diffs,
        max_cards=args.max_cards,
        no_swig=args.no_swig,
    )
    return _finish_index(index_data)


def _finish_index(index_data):
    print(json.dumps({
        "base_commit": index_data["base_commit"],
        "head_commit": index_data["head_commit"],
        "counts": index_data["counts"],
        "changed_boards": index_data["changed_boards"],
        "unchanged_boards": index_data["unchanged_boards"],
        "failed_boards": index_data["failed_boards"],
        "elapsed_seconds": index_data["elapsed_seconds"],
    }, sort_keys=True))
    if index_data["counts"]["failed"] > 0:
        for entry in index_data["boards"]:
            if entry["status"] == "failed":
                print(f"route_pictures.py: error: {entry['board']}: {entry['error']}", file=sys.stderr)
        return 1
    return 0


def build_parser():
    p = argparse.ArgumentParser(
        description="Make offline before and after route pictures for two HyperRoute commits.",
    )
    sub = p.add_subparsers(dest="command", required=True)

    p_prep = sub.add_parser("prepare-worktrees", help="Resolve merge base and head commits and create detached worktrees.")
    p_prep.add_argument("--repo", default=".", help="Git repository path (default: current directory).")
    p_prep.add_argument("--work-dir", required=True, help="Directory for detached base/head worktrees and commits.json.")
    p_prep.add_argument("--base-ref", default=None, help="Base branch or commit (defaults to INPUT_BASE_REF or main).")
    p_prep.add_argument("--head-ref", default=None, help="Head branch or commit (defaults to INPUT_HEAD_REF).")
    p_prep.add_argument("--pr-number", default=None, help="Pull request number (defaults to INPUT_PR_NUMBER).")
    p_prep.add_argument("--default-head", default=None, help="Fallback head SHA when pr-number and head-ref are empty.")
    p_prep.add_argument("--remote", default="origin", help="Git remote name (default: origin).")
    p_prep.add_argument("--fetch", action="store_true", help="Fetch refs from remote before resolving.")

    p_run = sub.add_parser("run-prepared", help="Build both prepared worktrees, route boards, and make pictures.")
    p_run.add_argument("--work-dir", required=True, help="Work directory created by prepare-worktrees.")
    p_run.add_argument("--out", required=True, help="Output directory for index.html, index.json, summary.md, and diff pages.")
    p_run.add_argument("--demos-dir", default=None, help="Explicit KiCad demos root directory.")
    p_run.add_argument("--boards", nargs="*", default=None, help="Explicit .kicad_pcb files (defaults to the 5 small demos).")
    p_run.add_argument("--route-timeout", type=float, default=600.0, help="Per-board router timeout in seconds (default: 600).")
    p_run.add_argument("--jobs", type=int, default=4, help="Parallel build jobs for CMake (default: 4).")
    p_run.add_argument("--ccache", action="store_true", help="Use ccache compiler launcher when available.")
    p_run.add_argument("--max-diffs", type=int, default=6, help="Maximum changed-net crops per board (default: 6).")
    p_run.add_argument("--max-cards", type=int, default=6, help="Maximum finding cards per board (default: 6).")
    p_run.add_argument("--no-swig", action="store_true", help="Use SWIG-free board export/import.")

    p_cmp = sub.add_parser("compare", help="Route boards with two existing router binaries and make pictures.")
    p_cmp.add_argument("--base-router", required=True, help="Path to the base HyperRoute executable.")
    p_cmp.add_argument("--head-router", required=True, help="Path to the head HyperRoute executable.")
    p_cmp.add_argument("--base-commit", required=True, help="Base commit SHA or identifier to record.")
    p_cmp.add_argument("--head-commit", required=True, help="Head commit SHA or identifier to record.")
    p_cmp.add_argument("--out", required=True, help="Output directory for index.html, index.json, summary.md, and diff pages.")
    p_cmp.add_argument("--work-dir", default=None, help="Optional scratch directory for routed intermediates.")
    p_cmp.add_argument("--demos-dir", default=None, help="Explicit KiCad demos root directory.")
    p_cmp.add_argument("--boards", nargs="*", default=None, help="Explicit .kicad_pcb files (defaults to the 5 small demos).")
    p_cmp.add_argument("--base-ref", default="", help="Optional base ref label.")
    p_cmp.add_argument("--head-ref", default="", help="Optional head ref label.")
    p_cmp.add_argument("--pr-number", default="", help="Optional pull request number.")
    p_cmp.add_argument("--base-arg", action="append", default=[], help="Extra router option for the base side (repeatable).")
    p_cmp.add_argument("--head-arg", action="append", default=[], help="Extra router option for the head side (repeatable).")
    p_cmp.add_argument("--route-timeout", type=float, default=600.0, help="Per-board router timeout in seconds (default: 600).")
    p_cmp.add_argument("--max-diffs", type=int, default=6, help="Maximum changed-net crops per board (default: 6).")
    p_cmp.add_argument("--max-cards", type=int, default=6, help="Maximum finding cards per board (default: 6).")
    p_cmp.add_argument("--no-swig", action="store_true", help="Use SWIG-free board export/import.")

    return p


def main(argv=None):
    parser = build_parser()
    args = parser.parse_args(argv)
    try:
        if args.command == "prepare-worktrees":
            return _cmd_prepare_worktrees(args)
        if args.command == "run-prepared":
            return _cmd_run_prepared(args)
        if args.command == "compare":
            return _cmd_compare(args)
    except RoutePicturesError as exc:
        print(f"route_pictures.py: error: {exc}", file=sys.stderr)
        return 1
    return 2


if __name__ == "__main__":
    sys.exit(main())
