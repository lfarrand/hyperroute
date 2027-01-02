#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Benchmark history: record each version's results and render the progress page.

Usage:
  python3 tools/bench_history.py record RESULTS.json --label "PR #5" --commit abc1234 \\
      [--date 2026-11-18] [--settings "..."] [--notes "..."] [--machine "..."] [--kicad 10.0.8] \\
      [--rename kr-v9=hyperroute] [--version freerouting=2.6.0]
  python3 tools/bench_history.py record RESULTS.json --series lee-boards --label ... --commit ...
  python3 tools/bench_history.py repeat [RECORD.json] --router build/hyperroute [--series pc]
  python3 tools/bench_history.py report            # rewrite docs/BENCHMARK_HISTORY.md
  python3 tools/bench_history.py check             # fail if the page is out of date

RESULTS.json is what `tools/bench.py --json` writes. `record` keeps a condensed copy in
bench/history/ (one file per recorded run, every router in it), so the history stays small
and diffable. Rows without a router label (runs from before labels existed) are filed under
hyperroute. Routed connections come from the row's KiCad score, or for old rows from the
router's own report.

Schema 2 (plan item 3) adds, per hyperroute row, the router's work and its per-phase profile
(`expansions`, `router_seconds`, `phases`) and the round-trip stages (`stages`); the page
shows them as a phase table and a stage table. Schema 1 records have neither and render as
before.

Plan item 88 adds three fields to a row, with no new schema number: a record without them reads
and renders as it did. `router_routed` is the router's own count of routed connections, kept
beside KiCad's (`routed`), so that the `routed` floor of tools/ci_regression.py can be checked
against a record. `gap_groups` and `gap_stripped_pours` are tools/gap_report.py's open
connections by group and the nets whose copper pour the run stripped; each is a column of a
run's table when a row of that table has it.

Series (plan item 25). The records in bench/history/ itself are the KiCad demos. A run of
another corpus (`tools/bench.py --boards DIR`) is recorded with `--series NAME` into
bench/history/NAME/, numbered on its own, and shown in its own section of the page with the
corpus manifest its rows carry; the demo tables never include it. `record` refuses corpus
results without `--series`. A series whose boards are synthetic says so in its record
(`"synthetic": true`), in its section, in each record's heading and on each board's row. A
series is all synthetic or all real: `record` refuses a run that would mix them.
"""
import argparse
import datetime
import json
import os
import platform
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bench_repeat  # noqa: E402
import corpus  # noqa: E402
import route_quality  # noqa: E402
from gap_report import GROUP_ORDER, counts_text  # noqa: E402
from kicad_roundtrip import DRC_TYPE_CAP, drc_comparison, drc_limit, evaluate_saved_drc, run_hidden  # noqa: E402

ROOT = os.path.dirname(HERE)
HISTORY = os.path.join(ROOT, "bench", "history")
PAGE = os.path.join(ROOT, "docs", "BENCHMARK_HISTORY.md")
OURS = "hyperroute"
PC_SERIES = "pc"
MAC_SERIES = "mac"
SCHEMA = 2
# Phase groups of the profile table: (column, phase name test).
PHASE_GROUPS = [
    ("setup", lambda n: n in ("setup", "static build", "escape planning", "escape lanes")),
    ("negotiation", lambda n: n.startswith("negotiate ") or n in ("global route", "global replan")),
    ("endgame", lambda n: n == "endgame"),
    ("second chance", lambda n: n in ("second chance", "cleanup second chance", "post-via recovery")),
    ("repair", lambda n: n == "repair"),
    ("cleanup", lambda n: n in ("cleanup", "via pair removal", "layer-change reroute", "smoothing")),
]
PHASE_KEYS = ("expansions", "searches", "coarse_expansions", "batches", "batched_nets", "solo_reroutes",
              "parallel_expansions")
STAGE_KEYS = ("export", "route", "import", "drc", "baseline_drc", "score")
# Short names for the KiCad demo boards, in the order of the tables.
BOARDS = ["ecc83-pp", "complex_hierarchy", "pic_programmer", "multichannel_mixer-unrouted", "StickHub",
          "interf_u", "kit-dev-coldfire-xilinx_5213", "video"]
SHORT = {"multichannel_mixer-unrouted": "multichannel", "kit-dev-coldfire-xilinx_5213": "coldfire"}


def condense_phase(p):
    """Keep phase measurements. Omit zero work and repeat counts as in older records."""
    out = dict([("phase", p.get("phase", "?")), ("seconds", round(p.get("seconds", 0.0), 3))] +
               [(k, p[k]) for k in PHASE_KEYS if p.get(k)])
    # Keep measured zeros and empty worker lists. Older reports omit these fields.
    for key in ("pool_tasks", "pool_stolen", "worker_busy_seconds", "conflict_nets",
                "memory", "connection_attempts", "wave_columns", "waves"):
        if key in p:
            out[key] = p[key]
    rep = {k: v for k, v in (p.get("repeats") or {}).items() if v}
    if rep:
        out["repeats"] = rep
    return out


def condense(row):
    """The figures worth keeping from one bench.py row."""
    out = {"board": row.get("board", "?")}
    if "fab_check" in row:
        check = row["fab_check"]
        out["fab_check"] = {k: check[k] for k in ("requested_tier", "original_kicad_drc", "verdict", "exit_code")}
    if "error" in row:
        out["error"] = str(row["error"])[:200]
        if "route_seconds" in row:
            out["seconds"] = round(row["route_seconds"], 2)
        for field in ("command", "inputs", "kicad_version"):
            if field in row and row[field] is not None:
                out[field] = row[field]
        return out
    sc = row.get("score")
    for field in ("gap_counts", "gap_excluded", "gap_congestion", "gap_after_exclusion",
                  "gap_groups", "gap_stripped_pours"):
        if field in row:
            out[field] = row[field]
    rep = row.get("router") or {}
    if sc:
        out["routed"], out["connections"] = sc["routed"], sc["connections"]
        out["measure"] = "kicad"
        # Plan item 36: the connections left out because they end on a pad off the board. The
        # field is kept even when 0: a row without it was counted the old way, every pad included.
        if "off_board" in sc:
            out["off_board"] = sc["off_board"]
        # Plan item 222: the method of each count. An older row does not have the field.
        if "count_method" in sc:
            out["count_method"] = sc["count_method"]
    else:
        out["routed"], out["connections"] = rep.get("connections_routed"), rep.get("connections")
        out["measure"] = "router"
        if "connections_off_board" in rep:
            out["off_board"] = rep["connections_off_board"]
    # Plan item 88: the router's own count, kept whichever count `routed` is. The `routed` floor
    # of a baseline in tools/ci_regression.py is of this count, not of KiCad's.
    if rep.get("connections_routed") is not None:
        out["router_routed"] = rep["connections_routed"]
    secs = rep.get("seconds") if not sc and rep.get("seconds") is not None else row.get("route_seconds")
    out["seconds"] = round(secs or 0.0, 2)
    if row.get("timed_out"):
        out["timed_out"] = True
    if rep.get("stopped_early"):  # the router's own time limit (or a cancel): a result, cut short
        out["stopped_early"] = True
    if rep.get("time_limit_phase"):
        out["time_limit_phase"] = rep["time_limit_phase"]
    ev = evaluate_saved_drc(row)
    audit = ev.audit or {"old_uuid_verdict": "unknown", "new_physical_verdict": ev.verdict.value,
                         "reasons": list(ev.reasons), "capped_types": list(ev.capped_types)}
    out["drc_comparison"] = audit
    out["new_violations"] = None if ev.unknown else ev.count
    if row.get("checker_comparison") is not None:
        out["checker_comparison"] = row["checker_comparison"]
    if ev.capped_types:
        out["drc_truncated"] = list(ev.capped_types)
    types = {}
    for sig in (ev.new_violations if not ev.unknown and ev.new_violations else ()):
        t = sig.split("|", 1)[0]
        types[t] = types.get(t, 0) + 1
    if types:
        out["violation_types"] = types
    for k in ("vias", "tracks", "track_mm"):
        if k in row.get("copper", {}):
            out[k] = row["copper"][k]
    if "designer_parity" in row:
        out["designer_parity"] = row["designer_parity"]
    if row.get("original"):  # the routing the board came with (plan item 5); not rendered on the page
        out["original"] = {k: row["original"][k] for k in ("vias", "tracks", "track_mm", "unconnected", "unconnected_source")
                           if k in row["original"]}
    if rep.get("expansions") is not None:
        out["expansions"] = rep["expansions"]
    if rep.get("seconds") is not None:
        out["router_seconds"] = round(rep["seconds"], 2)
    if rep.get("phases"):
        # Zero counts are left out: most phases run no batches.
        out["phases"] = [condense_phase(p) for p in rep["phases"]]
    # Keep both scopes. Older records have no measurement.
    if isinstance(rep.get("quality"), dict):
        out["quality"] = rep["quality"]
    if isinstance(row.get("designer_quality"), dict):
        out["designer_quality"] = row["designer_quality"]
    aud = rep.get("copper_audit")
    if isinstance(aud, dict):
        keep = {}
        for k in ("vias", "segments", "right_angle_corners", "acute_corners", "stubs",
                  "vias_in_smd_pads", "width_changes_neckdown", "width_changes_other"):
            if k in aud:
                keep[k] = int(aud[k])
        for k in ("track_mm", "close_run_mm"):
            if k in aud:
                keep[k] = round(float(aud[k]), 3)
        if keep:
            out["audit"] = keep
    for key in ("clearance_min_ratio", "tight_segment_share"):
        if key in rep:
            out[key] = rep[key]
    st = row.get("stages")
    if st:
        out["stages"] = {k: round(st[k], 2) for k in STAGE_KEYS if k in st}
    for field in ("command", "inputs", "kicad_version", "session_sha256", "nets"):
        if field in row and row[field] is not None:
            out[field] = row[field]
    return out


def phase_groups(phases):
    """{group: {"seconds", "expansions"}} for a condensed phase list, plus "other" for the
    phases no group takes (export, finish escapes, verify), and the negotiation's parallel
    share of expansions under "parallel"."""
    out = {g: {"seconds": 0.0, "expansions": 0} for g, _ in PHASE_GROUPS}
    out["other"] = {"seconds": 0.0, "expansions": 0}
    par = 0
    for p in phases:
        name = p.get("phase", "")
        g = next((g for g, test in PHASE_GROUPS if test(name)), "other")
        out[g]["seconds"] += p.get("seconds", 0.0)
        out[g]["expansions"] += p.get("expansions", 0)
        if g == "negotiation":
            par += p.get("parallel_expansions", 0)
    neg = out["negotiation"]["expansions"]
    out["parallel"] = par / neg if neg else None
    return out


def phase_table(rows, boards, synthetic=False):
    """Markdown table of where the router's time and work went, per board (schema 2 rows). The
    boards of a synthetic run say so, as in every table of it."""
    rows = [r for r in sorted(rows, key=lambda r: boards.index(r["board"]) if r["board"] in boards else len(boards))
            if r.get("phases")]
    if not rows:
        return []
    cols = [g for g, _ in PHASE_GROUPS] + ["other"]
    out = ["Phase profile: each cell is the phase's wall time in seconds and its share of the run's A* "
           "expansions; *parallel* is the share of negotiation's expansions that ran in batches of "
           "several nets (the same for any thread count).", "",
           "| board | router (s) | " + " | ".join(cols) + " | parallel |",
           "|---" * (len(cols) + 3) + "|"]
    for r in rows:
        g = phase_groups(r["phases"])
        total = sum(g[c]["expansions"] for c in cols)
        cells = []
        for c in cols:
            share = f" ({100.0 * g[c]['expansions'] / total:.0f}%)" if total else ""
            cells.append(f"{g[c]['seconds']:.1f}{share}")
        par = "" if g["parallel"] is None else f"{100.0 * g['parallel']:.0f}%"
        secs = r.get("router_seconds")
        out.append(f"| {corpus.board_label(SHORT.get(r['board'], r['board']), synthetic)} | "
                   f"{'' if secs is None else f'{secs:.1f}'} | " +
                   " | ".join(cells) + f" | {par} |")
    return out


def stage_table(rows, boards, synthetic=False):
    """Markdown table of the round-trip stages per board (schema 2 rows); synthetic as for
    phase_table."""
    rows = [r for r in sorted(rows, key=lambda r: boards.index(r["board"]) if r["board"] in boards else len(boards))
            if r.get("stages")]
    if not rows:
        return []
    out = ["Round trip: KiCad's DSN export, the router (process wall time), the session import and "
           "KiCad's DRC of the routed board, in seconds; *outside* is the share of that end-to-end run "
           "spent in KiCad.", "",
           "| board | export | route | import | DRC | outside |", "|---|---|---|---|---|---|"]
    for r in rows:
        st = r["stages"]
        keys = ("export", "route", "import", "drc")
        cells = [f"{st[k]:.2f}" if k in st else "–" for k in keys]
        total = sum(st.get(k, 0.0) for k in keys)
        share = f"{100.0 * (total - st.get('route', 0.0)) / total:.0f}%" if total and all(k in st for k in keys) else "–"
        out.append(f"| {corpus.board_label(SHORT.get(r['board'], r['board']), synthetic)} | " + " | ".join(cells) +
                   f" | {share} |")
    return out


def checker_table(rows, boards, synthetic=False, *, latest=False):
    """Only rows from a run with verifier and KiCad results can have a count."""
    if not latest and not any("checker_comparison" in r for r in rows):
        return []
    out = ["| board | clearance disagreements | within tolerance | unresolved groups | DRC at limit |",
           "|---|---|---|---|---|"]
    for r in sorted(rows, key=lambda r: boards.index(r["board"]) if r["board"] in boards else len(boards)):
        board = corpus.board_label(SHORT.get(r["board"], r["board"]), synthetic)
        c = r.get("checker_comparison")
        if c is None:
            out.append(f"| {board} | unavailable | | | |")
            continue
        count = len(c["disagreements"])
        unresolved = len(c["uncompared"])
        limit = "yes" if c["truncated"] else "no"
        out.append(f"| {board} | {count} | {c['matched']} | {unresolved} | {limit} |")
    return out


def quality_table(rows, boards, synthetic=False):
    """Markdown table of final-copper audit counts per board (plan item 16 / #144). Report-only;
    rendered only for records whose rows carry `audit`."""
    rows = [r for r in sorted(rows, key=lambda r: boards.index(r["board"]) if r["board"] in boards else len(boards))
            if r.get("audit")]
    if not rows:
        return []
    out = ["Copper audit (final copper, report-only): *90°* and *acute* are degree-2 90° turns and "
           "acute (<85°) same-layer joints, *stubs* are loose track ends, *via-in-SMD* are vias whose "
           "hole centre lies inside a single-layer pad of their net, *width Δ* is neck-down / other "
           "width-change joints, and *close-run* is millimetres of track hugging a parallel foreign "
           "track while shifting opposite by min(w/4, clearance/2) stays clear.", "",
           "| board | vias | segments | track (mm) | 90° | acute | stubs | via-in-SMD | width Δ (neck/other) | close-run (mm) |",
           "|---|---|---|---|---|---|---|---|---|---|"]
    for r in rows:
        a = r["audit"]
        w_neck = a.get("width_changes_neckdown", 0)
        w_other = a.get("width_changes_other", 0)
        tr = a.get("track_mm", r.get("track_mm", 0.0))
        cr = a.get("close_run_mm", 0.0)
        out.append(f"| {corpus.board_label(SHORT.get(r['board'], r['board']), synthetic)} | "
                   f"{a.get('vias', r.get('vias', ''))} | {a.get('segments', '')} | {tr:.1f} | "
                   f"{a.get('right_angle_corners', 0)} | {a.get('acute_corners', 0)} | "
                   f"{a.get('stubs', 0)} | {a.get('vias_in_smd_pads', 0)} | "
                   f"{w_neck}/{w_other} | {cr:.2f} |")
    return out


def parity_table(rows, shown, supplement=None):
    """Start a table only for runs that measured designer copper."""
    if not supplement and not any("designer_parity" in row for row in rows):
        return []
    out = ["Designer parity (item 112). Each pair gives the original first and the result second.",
           "Widths are the minimum, median and maximum across segments and arcs in mm.",
           "Wide and inner are shares of track length. Wide means at least 0.4 mm.",
           "Narrower counts nets with a lower median width among named nets with track on both boards.",
           "The via ratio divides result vias by original vias. Connection counts can differ.",
           "A dash means the measurement or its denominator is absent."]
    if supplement:
        out.append("This offline survey uses the saved boards from this run.")
    out += ["", "| board | original widths | result widths | wide | inner | narrower / common | vias | via ratio |",
            "|---|---|---|---|---|---|---|---|"]

    def widths(side):
        values = side["width_mm"]
        return " / ".join(str(w) for w in values) if values else "-"

    def share(value):
        return f"{value:.2%}" if value is not None else "-"

    for row in rows:
        name = row["board"]
        data = supplement[name]["designer_parity"] if supplement else row.get("designer_parity")
        if data is None:
            out.append(f"| {shown(name)} | - | - | - | - | - | - | - |")
            continue
        a, b = data["designer"], data["routed"]
        count = data["narrower_nets"]
        narrower = f"{count} / {data['common_nets']}" if count is not None else "- / 0"
        ratio = f"{data['via_ratio']:.3f}" if data["via_ratio"] is not None else "-"
        out.append(f"| {shown(name)} | {widths(a)} | {widths(b)} | "
                   f"{share(a['wide_share'])} / {share(b['wide_share'])} | "
                   f"{share(a['inner_share'])} / {share(b['inner_share'])} | "
                   f"{narrower} | {a['vias']} / {b['vias']} | {ratio} |")
    return out


def history_label(row, rename):
    """Keep tier results separate from the default record for the same board."""
    label = row.get("label") or OURS
    label = rename.get(label, label)
    check = row.get("fab_check")
    return f"{label} ({check['requested_tier']})" if check else label


def condense_run(rows, rename=None):
    """{router label: [condensed rows]} for a bench.py result list; rename maps old labels."""
    rename = rename or {}
    routers = {}
    for row in rows:
        routers.setdefault(history_label(row, rename), []).append(condense(row))
    return routers


def machine_description():
    cpu = platform.processor() or platform.machine()
    if os.name == "nt":
        try:
            import winreg
            with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE,
                                r"HARDWARE\DESCRIPTION\System\CentralProcessor\0") as key:
                name, _ = winreg.QueryValueEx(key, "ProcessorNameString")
                if name and name.strip():
                    cpu = name.strip()
        except OSError:
            pass
    elif sys.platform == "darwin":
        try:
            out = run_hidden(["sysctl", "-n", "machdep.cpu.brand_string"],
                             capture_output=True, text=True, timeout=15).stdout.strip()
            if out:
                cpu = out
        except (OSError, subprocess.SubprocessError):
            pass
    else:
        try:
            with open("/proc/cpuinfo") as f:
                m = re.search(r"model name\s*:\s*(.+)", f.read())
                if m:
                    cpu = m.group(1).strip()
        except OSError:
            pass
    return f"{platform.system()} {platform.machine()}, {os.cpu_count()} logical CPUs, {cpu}"


def kicad_version():
    try:
        return run_hidden(["kicad-cli", "version"], capture_output=True, text=True, timeout=60).stdout.strip() or None
    except (OSError, subprocess.SubprocessError):
        return None


def slug(text):
    return re.sub(r"[^A-Za-z0-9]+", "-", text).strip("-").lower() or "run"


SERIES_NAME = re.compile(r"^[a-z0-9][a-z0-9-]*$")


def corpus_of(rows):
    """What a run's rows say about the corpus they came from (bench.py --boards), or None for
    a run of plain boards: {"name", "source", "synthetic", "boards": [manifest entries]}.
    A record is of one corpus: rows of two corpora, or of a real and a synthetic one, raise
    ValueError, because the record's one name and one synthetic mark would be put on all of them."""
    tagged = [r for r in rows if r.get("corpus")]
    if not tagged:
        return None
    names = sorted({r["corpus"] for r in tagged})
    sources = sorted({r["corpus_source"] for r in tagged if r.get("corpus_source")})
    if len(names) > 1 or len(sources) > 1:
        raise ValueError("these rows come from more than one corpus (%s): record each corpus apart"
                         % ", ".join(names if len(names) > 1 else sources))
    if len({bool(r.get("synthetic")) for r in tagged}) > 1:
        raise ValueError("some rows of the corpus %s are synthetic and some are not: record them apart" % names[0])
    boards, seen = [], set()
    for r in tagged:
        entry = r.get("manifest")
        if entry and entry.get("board") not in seen:
            seen.add(entry.get("board"))
            boards.append(entry)
    return {"name": tagged[0]["corpus"], "source": next((r["corpus_source"] for r in tagged if r.get("corpus_source")), ""),
            "synthetic": any(r.get("synthetic") for r in tagged), "boards": boards}


def record(results_path, label, commit, date=None, settings="", notes="", machine=None, kicad=None, history=HISTORY,
           rename=None, versions=None, series=None, compiler=None):
    with open(results_path, encoding="utf-8") as f:
        rows = json.load(f)
    about = corpus_of(rows)
    if series is not None and not SERIES_NAME.match(series):
        raise ValueError("a series name is lower-case letters, digits and hyphens, not %r" % series)
    if about and series is None:
        raise ValueError("these results are of the corpus %r%s: record them with --series NAME, "
                         "not among the demos" % (about["name"], " (synthetic)" if about["synthetic"] else ""))
    if about and len(about["boards"]) != len({r.get("board") for r in rows}):
        raise ValueError("some rows come from a corpus and some do not: record them apart")
    date = date or datetime.date.today().isoformat()
    rename = rename or {}
    router_versions = {}
    for row in rows:
        if row.get("router_version"):
            router_versions[history_label(row, rename)] = row["router_version"]
    router_versions.update(versions or {})
    row_kicad = next((row["kicad_version"] for row in rows if row.get("kicad_version")), None)
    entry = {"schema": SCHEMA, "label": label, "commit": commit, "date": date,
             "machine": machine or machine_description(), "kicad": kicad or row_kicad or kicad_version(),
             "settings": settings, "notes": notes, "versions": router_versions,
             "routers": condense_run(rows, rename)}
    if compiler:
        entry["compiler"] = compiler
    if series is not None:
        entry["series"] = series
        entry["synthetic"] = bool(about and about["synthetic"])
        if about:
            entry["corpus"] = about
        history = os.path.join(history, series)
        mixed = [e["label"] for e in load(history) if bool(e.get("synthetic")) != entry["synthetic"]]
        if mixed:  # a series is all synthetic or all real: its section and tables say which
            raise ValueError("the series %s holds %s runs (%s); these results are %s: record them in a "
                             "series of their own" % (series, "real-board" if entry["synthetic"] else "synthetic",
                                                       ", ".join(mixed), "synthetic" if entry["synthetic"] else "of real boards"))
    os.makedirs(history, exist_ok=True)
    seq = 1 + max([int(n[:4]) for n in os.listdir(history) if re.match(r"^\d{4}_.*\.json$", n)] or [0])
    path = os.path.join(history, f"{seq:04d}_{date}_{slug(label)}_{commit[:7]}.json")
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(entry, f, indent=1)
        f.write("\n")
    return path


def load(history=HISTORY):
    """Recorded runs, oldest first."""
    entries = []
    if os.path.isdir(history):
        for name in sorted(os.listdir(history)):
            if name.endswith(".json"):
                with open(os.path.join(history, name), encoding="utf-8") as f:
                    e = json.load(f)
                e["_file"] = name
                # Offline measurements supplement a specific run. Never rewrite the record.
                path = os.path.join(history, "designer-parity", name)
                if os.path.isfile(path):
                    with open(path, encoding="utf-8") as f:
                        survey = json.load(f)
                    rows = e["routers"][OURS]
                    if (survey["commit"] != e["commit"] or set(survey["boards"]) != {r["board"] for r in rows}
                            or any("designer_parity" in r for r in rows)):
                        raise ValueError(f"Designer survey does not match {name}")
                    e["_designer_survey"] = survey["boards"]
                entries.append(e)
    entries.sort(key=lambda e: e["_file"])  # files are numbered in the order they were recorded
    return entries


def load_series(history=HISTORY):
    """{series name: its recorded runs, oldest first} for the folders under history."""
    out = {}
    if os.path.isdir(history):
        for name in sorted(os.listdir(history)):
            if os.path.isdir(os.path.join(history, name)):
                entries = load(os.path.join(history, name))
                if entries:
                    out[name] = entries
    return out


def by_board(rows):
    return {r["board"]: r for r in rows}


def capped(r):
    """Use the shared KiCad 10.0.9 limits from both reports (or archived records)."""
    if not isinstance(r, dict):
        return False
    ev = evaluate_saved_drc(r, allow_legacy=True)
    if ev.capped:
        return True
    return bool(r.get("drc_truncated"))


def violations_text(n, is_capped):
    if n is None:
        return "unknown"
    return f"{n}+" if is_capped else f"{n}"


def off_board(r):
    """Connections a row's count leaves out because they end on a pad off the board (plan item
    36): 0 for none, and for a row recorded before the rule, which counted every pad."""
    return (r or {}).get("off_board") or 0


def off_text(n):
    """" (N off-board)" beside a count that left N connections out; "" for none. A count is
    never shown without it, so no board reads as complete with something unnamed."""
    return f" ({n} off-board)" if n else ""


# The page's words for tools/gap_report.py's groups: the headings of its own grouped table.
GROUP_LABELS = {"stripped_pour": "stripped pour", "pad_access": "pad access", "congestion": "congestion",
                "cap_timeout": "cap / limit", "other": "other"}


def groups_text(groups):
    """A row's open connections by group, in gap_report's order and without the groups that
    hold none; a group this file has no word for keeps its own name, after the others."""
    names = [g for g in GROUP_ORDER if g in groups] + sorted(g for g in groups if g not in GROUP_ORDER)
    return ", ".join(f"{GROUP_LABELS.get(g, g)} {groups[g]}" for g in names if groups[g]) or "none"


def pours_text(nets):
    """The nets whose copper pour a run stripped, each as a code span in a table cell: a `|` is
    escaped for the table, and the span's fence is longer than any run of ` in the name."""
    spans = []
    for net in nets:
        name = str(net).replace("|", "\\|")
        fence = "`" * (1 + max((len(run) for run in re.findall("`+", name)), default=0))
        pad = " " if name.startswith("`") or name.endswith("`") else ""
        spans.append(f"{fence}{pad}{name}{pad}{fence}")
    return ", ".join(spans) or "none"


def fab_note(row):
    check = row.get("fab_check")
    if not check:
        return ""
    return f" ({check['requested_tier']}, original KiCad DRC {check['original_kicad_drc']}, {check['verdict']})"


def _row_violation_count(r):
    ev = evaluate_saved_drc(r, allow_legacy=True)
    if not ev.unknown:
        return ev.count
    if ev.legacy_signature_only and ev.legacy_floor is not None:
        return ev.legacy_floor
    return None


def cell(r):
    if r is None:
        return "–"
    if "error" in r:
        return ("error" if r["error"] != "timeout" else "timeout") + fab_note(r)
    count = _row_violation_count(r)
    mark = "" if count == 0 else f" ⚠{violations_text(count, capped(r))}"
    return f"{r['routed']}/{r['connections']}{off_text(off_board(r))}{mark}{fab_note(r)}"


def time_cell(r):
    if r is None or "seconds" not in r:
        return "–"
    if r.get("error") == "timeout":
        return f"{r['seconds']:.1f} (timeout)"
    return f"{r['seconds']:.1f}" + (" (cap)" if r.get("timed_out") else " (limit)" if r.get("stopped_early") else "")


def boards_of(entries):
    seen = [b for b in BOARDS]
    for e in entries:
        for rows in e["routers"].values():
            for r in rows:
                if r["board"] not in seen:
                    seen.append(r["board"])
    return seen


def totals(rows, boards):
    routed = conns = 0
    secs = 0.0
    viol = 0
    for b in boards:
        r = rows.get(b)
        if r and "error" not in r:
            routed += r["routed"] or 0
            conns += r["connections"] or 0
            secs += r.get("seconds", 0.0)
            count = _row_violation_count(r)
            viol = None if count is None or viol is None else viol + count
    return routed, conns, secs, viol


def entry_board_conns(e):
    """Connections per board in one recorded run, from whichever router got a result there."""
    out = {}
    for rows in e["routers"].values():
        for r in rows:
            if r.get("connections"):
                out[r["board"]] = max(out.get(r["board"], 0), r["connections"])
    return out


def entry_board_off(e):
    """Off-board connections per board in one recorded run (the same for every router: it is a
    property of the board), from whichever router got a result there."""
    out = {}
    for rows in e["routers"].values():
        for r in rows:
            if off_board(r):
                out[r["board"]] = max(out.get(r["board"], 0), off_board(r))
    return out


def version_block(e, boards, previous, synthetic=False, level="###", *, latest=False):
    """The lines of one recorded run: a table per router, with the change against that router's
    rows in `previous` (label -> (run label, rows)), which this run then replaces. A synthetic
    run says so in its heading and on every board."""
    def shown(b):
        return corpus.board_label(SHORT.get(b, b), synthetic)
    block = [f"{level} {e['label']}{' (synthetic)' if synthetic else ''}: {e['date']}, `{e['commit'][:7]}`", ""]
    comp = f"; {e['compiler']}" if e.get("compiler") else ""
    block.append(f"{e.get('machine') or 'unknown machine'}{comp}; KiCad {e.get('kicad') or '?'}." +
                 (f" Settings: {e['settings']}." if e.get("settings") else "") +
                 (f" {e['notes']}" if e.get("notes") else ""))
    if e.get("corpus"):
        block += [""] + corpus.table(dict(e["corpus"], synthetic=synthetic))
    labels = sorted(e["routers"], key=lambda l: (l != OURS, list(e["routers"]).index(l)))
    for label in labels:
        rows = e["routers"][label]
        before = previous.get(label)
        ver = e.get("versions", {}).get(label)
        block += ["", f"**{label}**" + (f" {ver}" if ver else "") +
                  (f" (change against {before[0]})" if before else ""), ""]
        gaps = any("gap_counts" in r for r in rows)
        # Plan item 88: the open connections by group, and the nets whose pour the run stripped,
        # each a column only where a row of this table has it.
        grouped = any("gap_groups" in r for r in rows)
        pours = any("gap_stripped_pours" in r for r in rows)
        gap_heading = (" open by cause (other edges) | off-board edges / excluded |" if gaps else "") + \
            (" open by group |" if grouped else "") + (" stripped pours |" if pours else "")
        block.append(f"| board | routed |{gap_heading} % | change | time (s) | change | vias | track (mm) | new DRC violations |")
        block.append("|" + "---|" * (9 + 2 * gaps + grouped + pours))
        prev_rows = by_board(before[1]) if before else {}
        for r in sorted(rows, key=lambda r: boards.index(r["board"]) if r["board"] in boards else len(boards)):
            b = r["board"]
            causes = ""
            if gaps:
                causes = " unknown | unknown |"
                if "gap_counts" in r:
                    counts = r["gap_counts"]
                    text = counts_text(counts, r.get("gap_congestion"), r.get("gap_after_exclusion", 0))
                    causes = f" {text} | {counts.get('off-board', 0)} / {r.get('gap_excluded', '?')} |"
            if grouped:
                causes += f" {groups_text(r['gap_groups'])} |" if "gap_groups" in r else " unknown |"
            if pours:
                # gap_report leaves the list out of a row whose run stripped no pour, so a row
                # with its groups and no list stripped none; a row with neither was not analysed.
                analysed = "gap_groups" in r or "gap_stripped_pours" in r
                causes += f" {pours_text(r.get('gap_stripped_pours', ()))} |" if analysed else " unknown |"
            if "error" in r:
                block.append(f"| {shown(b)} | {r['error'][:60]}{fab_note(r)} |{causes} | | {time_cell(r)} | | | | |")
                continue
            pct = f"{100.0 * r['routed'] / r['connections']:.1f}" if r.get("connections") else ""
            p = prev_rows.get(b)
            d_routed = d_time = ""
            if p and "error" not in p and p.get("routed") is not None and r.get("routed") is not None:
                d = r["routed"] - p["routed"]
                d_routed = f"{d:+d}" if d else "="
                d_time = f"{r.get('seconds', 0) - p.get('seconds', 0):+.1f}"
            types = r.get("violation_types")
            count = _row_violation_count(r)
            viol = violations_text(count, capped(r)) + \
                (" (" + ", ".join(f"{k} {v}" for k, v in types.items()) + ")" if types and count is not None else "")
            block.append(f"| {shown(b)} | {r['routed']}/{r['connections']}{off_text(off_board(r))} |{causes} {pct} | {d_routed} | "
                         f"{time_cell(r)} | {d_time} | {r.get('vias', '')} | {r.get('track_mm', '')} | {viol}{fab_note(r)} |")
        routed, _, secs, viol = totals(by_board(rows), [r["board"] for r in rows])
        conns = sum(entry_board_conns(e).get(r["board"], 0) for r in rows)  # a failed board routed nothing
        pct = f"{100.0 * routed / conns:.1f}" if conns else ""
        off = sum(entry_board_off(e).get(r["board"], 0) for r in rows)
        block.append(f"| **total** | **{routed}/{conns}**{off_text(off)} |{' |' * (2 * gaps + grouped + pours)} {pct} | | {secs:.1f} | | | | "
                     f"{violations_text(viol, any(capped(r) for r in rows))} |")
        paired = route_quality.table(
            (f"{shown(row['board'])} {source}", row.get(key))
            for row in rows for source, key in (("router", "quality"), ("designer", "designer_quality")))
        for extra in (checker_table(rows, boards, synthetic, latest=latest and label == OURS),
                      quality_table(rows, boards, synthetic),
                      paired,
                      phase_table(rows, boards, synthetic),
                      stage_table(rows, boards, synthetic)):
            if extra:
                block += [""] + extra
        survey = parity_table(rows, shown, e.get("_designer_survey") if label == OURS else None)
        if survey:
            block += [""] + survey
        previous[label] = (e["label"], rows)
    block.append("")
    return block


def series_section(name, runs):
    """The page's section for one series: its runs, newest first, each with its corpus table.
    The change columns compare a run with the series' run before it."""
    synthetic = any(e.get("synthetic") for e in runs)
    mixed = synthetic and not all(e.get("synthetic") for e in runs)  # recorded before that was refused
    if name == PC_SERIES:
        boards = boards_of(runs)
    else:
        boards = []
        for e in runs:
            for rows in e["routers"].values():
                boards += [r["board"] for r in rows if r["board"] not in boards]
    lines = [f"## Series `{name}`" + (" (some runs synthetic)" if mixed else " (synthetic)" if synthetic else ""), ""]
    if synthetic:
        lines += [f"**{corpus.SYNTHETIC_NOTE}** They stand in for boards with wide power classes and "
                  "clearances in millimetres until real ones are recorded; nothing here says how a real "
                  "board routes.", ""]
    if name == PC_SERIES:
        lines += ["Benchmarks of the KiCad demos measured on Lee's PC (plan decision 29). "
                  "Times here are never compared with the cloud records above; `FULL_BASELINES` follows "
                  "the newest default-settings record in this series.", ""]
        ours = [e for e in runs if OURS in e["routers"]]
        if ours:
            lines += ["### hyperroute by version (pc)", ""]
            lines.append("| version | date | commit | " + " | ".join(SHORT.get(b, b) for b in boards) + " | total | time (s) |")
            lines.append("|---" * (len(boards) + 5) + "|")
            for e in ours:
                rows = by_board(e["routers"][OURS])
                routed, _, secs, viol = totals(rows, boards)
                conns = sum(entry_board_conns(e).get(b, 0) for b in boards if b in rows)
                off = sum(entry_board_off(e).get(b, 0) for b in boards if b in rows)
                tot = f"{routed}/{conns}{off_text(off)}" + (f" ⚠{violations_text(viol, False)}" if viol != 0 else "")
                lines.append(f"| {e['label']} | {e['date']} | {e['commit'][:7]} | " +
                             " | ".join(cell(rows.get(b)) for b in boards) + f" | {tot} | {secs:.1f} |")
            lines += ["", "### Router time per board (s) (pc)", ""]
            lines.append("| version | " + " | ".join(SHORT.get(b, b) for b in boards) + " |")
            lines.append("|---" * (len(boards) + 1) + "|")
            for e in ours:
                rows = by_board(e["routers"][OURS])
                lines.append(f"| {e['label']} | " + " | ".join(time_cell(rows.get(b)) for b in boards) + " |")
            lines.append("")
    elif name == MAC_SERIES:
        lines += ["Benchmarks measured on Apple hardware under the Apple timing protocol (plan item 296). "
                  "Never compare seconds here with PC or cloud records. "
                  "Check the record notes for the result of the full session comparison with the PC.", ""]
    else:
        lines += ["Recorded apart from the demos above and never counted in their tables. Times marked (limit) "
                  "are runs the router's own `--time-limit-s` cut short: the result is what it had by then, not "
                  "a failure to route. (cap) and (timeout) are runs the harness stopped.", ""]
    previous = {}
    sections = [version_block(e, boards, previous, synthetic=bool(e.get("synthetic")),
                              latest=e is runs[-1] and name in (PC_SERIES, "krt-boards")) for e in runs]
    for block in reversed(sections):
        lines += block
    return lines


def render(entries, series=None):
    lines = ["# Benchmark history", "",
             "Generated by `tools/bench_history.py report` from the runs recorded in `bench/history/`;",
             "do not edit by hand. How to add a run: see [BENCHMARKS.md](BENCHMARKS.md#tracking-progress).",
             "",
             "Each cell is connections routed / connections to route on one KiCad demo board, as counted",
             "by KiCad on the routed board (older runs: as counted by the router). ⚠n marks n new KiCad",
             "DRC violations. Times are the router's wall-clock time in seconds.",
             "",
             "**Clearance disagreements (item 108).** Each table counts different measurements and",
             "findings from one checker only. The count excludes unresolved groups. See the JSON record",
             "for the items and distances. If the table is absent, all board counts are unavailable.",
             "",
             "**Pads off the board (plan item 36, Lee 2026-11-22).** A pad that is not wholly inside the",
             "board outline is off the board: nothing is routed to it and its connections are not counted,",
             "for any router. A count that left connections out says so beside it, as in",
             "`160/160 (40 off-board)`; a count with nothing beside it left nothing out, or was recorded",
             "before the rule. **Records filed before the rule counted every pad and were not rewritten:**",
             "multichannel_mixer reads 160/200 in them (its 40 open connections all end on parts placed",
             "outside the outline) and 160/160 (40 off-board) in a record made since, for the same pads",
             "joined. Routed counts compare across that change; percentages and the totals' denominators",
             "do not. No other demo has such a pad. The other routers' rows of those records cannot be",
             "re-scored, because their routed boards were not kept: where one reads above 160 on",
             "multichannel_mixer, the rest is copper run to pads off the board.", ""]
    ours = [e for e in entries if OURS in e["routers"]]
    boards = boards_of(entries)
    if ours:
        lines += ["## hyperroute by version", ""]
        lines.append("| version | date | commit | " + " | ".join(SHORT.get(b, b) for b in boards) + " | total | time (s) |")
        lines.append("|---" * (len(boards) + 5) + "|")
        for e in ours:
            rows = by_board(e["routers"][OURS])
            routed, _, secs, viol = totals(rows, boards)
            conns = sum(entry_board_conns(e).get(b, 0) for b in boards if b in rows)  # a failed board routed nothing
            off = sum(entry_board_off(e).get(b, 0) for b in boards if b in rows)
            tot = f"{routed}/{conns}{off_text(off)}" + (f" ⚠{violations_text(viol, False)}" if viol != 0 else "")
            lines.append(f"| {e['label']} | {e['date']} | {e['commit'][:7]} | " +
                         " | ".join(cell(rows.get(b)) for b in boards) + f" | {tot} | {secs:.1f} |")
        lines += ["", "### Router time per board (s)", ""]
        lines.append("| version | " + " | ".join(SHORT.get(b, b) for b in boards) + " |")
        lines.append("|---" * (len(boards) + 1) + "|")
        for e in ours:
            rows = by_board(e["routers"][OURS])
            lines.append(f"| {e['label']} | " + " | ".join(time_cell(rows.get(b)) for b in boards) + " |")
        lines.append("")
    comparisons = [e for e in entries if len(e["routers"]) > 1]
    if comparisons:
        e = comparisons[-1]
        lines += [f"## Latest comparison with other routers: {e['label']} ({e['date']})", ""]
        lines.append("| router | " + " | ".join(SHORT.get(b, b) for b in boards) + " | total | time (s) | new DRC violations |")
        lines.append("|---" * (len(boards) + 4) + "|")
        board_conns = entry_board_conns(e)
        for label, rows in e["routers"].items():
            rows = by_board(rows)
            routed, _, secs, viol = totals(rows, boards)
            conns = sum(board_conns.get(b, 0) for b in boards if b in rows)
            failed = sum(1 for b in boards if b in rows and "error" in rows[b])
            pct = f" ({100.0 * routed / conns:.1f}%)" if conns else ""
            note = f", {failed} without a result" if failed else ""
            any_capped = any(capped(r) for r in rows.values())
            ver = e.get("versions", {}).get(label)
            name = f"{label} {ver}" if ver else label
            off = sum(entry_board_off(e).get(b, 0) for b in boards if b in rows)
            lines.append(f"| {name} | " + " | ".join(cell(rows.get(b)) for b in boards) +
                         f" | {routed}/{conns}{off_text(off)}{pct}{note} | {secs:.1f} | "
                         f"{violations_text(viol, any_capped)} |")
        lines += ["", "A board without a result (timeout or error) counts as nothing routed in the totals; "
                  "times count only the boards with a result. Violation counts marked + reached kicad-cli's "
                  f"limit of {DRC_TYPE_CAP} listed per type and are lower bounds."]
        lines += ["", "Router time per board (s):", ""]
        lines.append("| router | " + " | ".join(SHORT.get(b, b) for b in boards) + " |")
        lines.append("|---" * (len(boards) + 1) + "|")
        for label, rows in e["routers"].items():
            rows = by_board(rows)
            lines.append(f"| {label} | " + " | ".join(time_cell(rows.get(b)) for b in boards) + " |")
        lines.append("")
    if entries:
        lines += ["## Results by version (newest first)", ""]
    previous = {}  # label -> rows of the version before, for the change columns
    sections = [version_block(e, boards, previous) for e in entries]
    for block in reversed(sections):
        lines += block
    for name, runs in sorted((series or {}).items()):
        lines += series_section(name, runs)
    return "\n".join(lines).rstrip("\n") + "\n"


def report(history=HISTORY):
    """Keep the live comparison separate from the numbered runs and their offline surveys."""
    text = render(load(history), load_series(history))
    sweep = "sweeps/2026-12-21_item112-29boards"
    path = os.path.join(history, "..", sweep, "results.json")
    if not os.path.isfile(path):
        return text
    with open(path, encoding="utf-8") as f:
        run = json.load(f)
    rows = run["boards"]
    names = [row["board"] for row in rows]
    lines = ["", "## Live comparison on 21 December 2026", "",
             f"[Item 112](../bench/{sweep}/README.md) used KiCad {run['environment']['kicad']} "
             f"and HyperRoute `{run['commit'][:8]}`.",
             run["environment"]["slot"] + ".", "",
             *checker_table(rows, names), "", *parity_table(rows, lambda b: SHORT.get(b, b))]
    return text + "\n".join(lines) + "\n"


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    rec = sub.add_parser("record")
    rec.add_argument("results")
    rec.add_argument("--label", required=True)
    rec.add_argument("--commit", required=True)
    rec.add_argument("--date")
    rec.add_argument("--settings", default="")
    rec.add_argument("--notes", default="")
    rec.add_argument("--machine")
    rec.add_argument("--compiler")
    rec.add_argument("--kicad")
    rec.add_argument("--rename", action="append", default=[], metavar="OLD=NEW",
                     help="file the results labelled OLD under NEW, e.g. kr-v9=hyperroute")
    rec.add_argument("--version", action="append", default=[], metavar="LABEL=VERSION",
                     help="the version a router ran at, when the results don't say (bench.py --others records it)")
    rec.add_argument("--series", metavar="NAME",
                     help="file the run in bench/history/NAME/, a series apart from the demos (needed for "
                          "results of bench.py --boards)")
    rep = sub.add_parser("repeat")
    bench_repeat.add_repeat_arguments(rep)
    for name in ("report", "check"):
        sub.add_parser(name)
    for p in sub.choices.values():
        p.add_argument("--history", default=HISTORY)
        p.add_argument("--page", default=PAGE)
    args = ap.parse_args(argv)
    if args.cmd == "repeat":
        try:
            return bench_repeat.run_repeat_args(args)
        except (OSError, ValueError) as e:
            print(f"FAIL: {e}", file=sys.stderr)
            return 1
    if args.cmd == "record":
        rename = {}
        for pair in args.rename:
            old, sep, new = pair.partition("=")
            if not sep or not old or not new:
                ap.error(f"--rename wants OLD=NEW, not {pair!r}")
            rename[old] = new
        versions = {}
        for pair in args.version:
            lab, sep, ver = pair.partition("=")
            if not sep or not lab or not ver:
                ap.error(f"--version wants LABEL=VERSION, not {pair!r}")
            versions[lab] = ver
        try:
            path = record(args.results, args.label, args.commit, args.date, args.settings, args.notes,
                          args.machine, args.kicad, history=args.history, rename=rename, versions=versions,
                          series=args.series, compiler=args.compiler)
        except ValueError as e:
            ap.error(str(e))
        print(path)
        args.cmd = "report"
    text = report(args.history)
    if args.cmd == "check":
        current = ""
        if os.path.exists(args.page):
            with open(args.page, encoding="utf-8", newline="") as f:
                current = f.read()
        if current != text:
            print(f"{args.page} is out of date: run tools/bench_history.py report", file=sys.stderr)
            return 1
        return 0
    with open(args.page, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    print(args.page)
    return 0


if __name__ == "__main__":
    sys.exit(main())
